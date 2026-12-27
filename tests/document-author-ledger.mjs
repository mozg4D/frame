// G21-01. A committed Duplicate keeps its identities through Undo. A failed
// batch cannot claim those identities. Reopening the saved document
// can forget the now absent clone. No need to create 65536 history entries.
import assert from 'node:assert/strict';
import {address,checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,retiredIds,sourceRecord} from './document-author-fixtures.mjs';
import {budgetCases,budgetInput} from './document-author-budget.mjs';
import {browserInput} from './document-input.mjs';

const source=guid(12016),witness=guid(12000);
const data=owner=>envelope(2,[sourceRecord(8501,[address(owner,guid(8501))])]);
const empty=envelope(0,[]),full=envelope(1,[sourceRecord(8502,[address(source,guid(8501))])]);
const reserved=envelope(0,[],[guid(8502)]);
const pair=(web,desktop)=>[['Web',web],['EXE',desktop]];
const duplicate={name:'scene.duplicate',args:{ids:[source]}};

export function ledgerSeed(free){
  assert.ok(free===0||free===1||free===2);
  const groups=Array.from({length:16},(_,i)=>({hash:guid(12000+i),name:'Holder '+i,
    authorData:envelope(1,[],retiredIds(i===15?4095-free:4096))}));
  groups.push({hash:source,name:'Source',authorData:data(source)});
  return {groups};
}

async function inspect(call,seed,depth,label,{focus=source,root=empty,renamed=false,holders=false}={}){
  const rows=seed.groups.map(o=>[o.hash,renamed&&o.hash===focus?'Changed':o.name,null]);
  await checkDocument(call,{rows,selected:focus?[focus]:[],depth},label);
  if(holders)for(const o of seed.groups.slice(0,-1))await checkAuthor(call,o.hash,o.authorData,label+' '+o.name);
  await checkAuthor(call,source,data(source),label+' source');
  return checkAuthor(call,'scene',root,label+' root');
}

async function start(call,seed,focus,label){
  await call('scene.open',await authorFile(seed));
  await call('scene.select',{ids:[focus]});
  await inspect(call,seed,[0,0],label,{focus,holders:true});
  await call('scene.update',{id:focus,name:'Changed'});
  await history(call,'undo');
  return inspect(call,seed,[0,1],label+' pending',{focus});
}

async function limit(action){
  await assert.rejects(action,{code:'LIMIT_EXCEEDED'});
}

// Unlike empty or stale requests, this one has valid input and a real source.
// A ledger refusal must not choose the source over the existing witness.
export async function authorDuplicateRefusal(web,desktop){
  const seed=ledgerSeed(0),results=[];
  for(const [host,call] of pair(web,desktop)){
    const label='G21-01-full '+host,focus=witness;
    const pending=await start(call,seed,focus,label);
    await limit(()=>call(duplicate.name,duplicate.args));
    assert.deepEqual(await inspect(call,seed,[0,1],label+' refused',{focus}),pending);
    await history(call,'redo');
    await inspect(call,seed,[1,0],label+' replay',{focus,renamed:true});
    await call('scene.update',{id:focus,name:'Another'});
    await history(call,'undo');
    await inspect(call,seed,[1,1],label+' next Undo',{focus,renamed:true});
    results.push({host});
    await call('scene.new');
    console.log('PASS',label,'selection and Redo');
  }
  return results;
}

// Use the documentHash adapters so desktop returns failed batch receipts.
export async function authorDuplicateRollback(web,desktop){
  const seed=ledgerSeed(1),results=[];
  for(const [host,call] of pair(web,desktop)){
    const label='G21-01-cancel '+host;
    await start(call,seed,source,label);
    const batch=await call('api.batch',{atomic:true,commands:[duplicate,
      {name:'scene.update',args:{id:'f'.repeat(32),name:'Missing'}}]});
    assert.equal(batch.results[0].ok,true,label+' ran Duplicate');
    assert.equal(batch.failedIndex,1);
    assert.equal(batch.rolledBack,true);
    await inspect(call,seed,[0,1],label+' rollback');
    await history(call,'redo');
    const prior=await inspect(call,seed,[1,0],label+' replay',{renamed:true});
    await replace(call,'scene',full.records,prior);
    await inspect(call,seed,[2,0],label+' last ID',{root:full,renamed:true});
    await history(call,'undo');
    await inspect(call,seed,[1,1],label+' inverse',{root:reserved,renamed:true});
    await history(call,'redo');
    await inspect(call,seed,[2,0],label+' replay ID',{root:full,renamed:true});
    results.push({host});
    await call('scene.new');
    console.log('PASS',label,'cancelled copy released the final slot');
  }
  return results;
}

async function dormant(call,seed,label){
  await start(call,seed,source,label);
  await call(duplicate.name,duplicate.args);
  const {objects}=await call('scene.inspect');
  assert.equal(objects.length,seed.groups.length+1);
  const copy=objects.find(o=>!seed.groups.some(s=>s.hash===o.hash));
  assert.ok(copy,label+' new owner');
  assert.equal(copy.name,'Source');
  const rows=objects.map(o=>[o.hash,o.name,o.parent]);
  const checkCopy=async()=>{
    await checkDocument(call,{rows,selected:[copy.hash],depth:[1,0]},label);
    await checkAuthor(call,copy.hash,data(copy.hash),label+' cloned self reference');
  };
  await checkCopy();
  await history(call,'undo');
  const pending=await inspect(call,seed,[0,1],label+' hidden');
  await limit(()=>call(duplicate.name,duplicate.args));
  assert.deepEqual(await inspect(call,seed,[0,1],label+' second copy'),pending);
  await limit(()=>replace(call,'scene',full.records,pending));
  assert.deepEqual(await inspect(call,seed,[0,1],label+' root refusal'),pending);
  const file=await save(call);
  await history(call,'redo');
  await checkCopy();
  await history(call,'undo');
  await history(call,'clear');
  const cleared=await inspect(call,seed,[0,0],label+' clear');
  await limit(()=>replace(call,'scene',full.records,cleared));
  assert.deepEqual(await inspect(call,seed,[0,0],label+' still reserved'),cleared);
  return file;
}

export async function authorLedgerInterchange(web,desktop){
  const seed=ledgerSeed(1),hosts=pair(web,desktop),results=[];
  for(const [writer,from] of hosts){
    const file=await dormant(from,seed,'G21-01-ledger '+writer);
    for(const [reader,to] of hosts){
      const label='G21-01-ledger '+writer+' to '+reader;
      await to('scene.open',file);
      const current=await inspect(to,seed,[0,0],label+' replaced',{focus:null,holders:true});
      await replace(to,'scene',full.records,current);
      await inspect(to,seed,[1,0],label+' final slot',{focus:null,root:full});
      await history(to,'undo');
      const pending=await inspect(to,seed,[0,1],label+' inverse',{focus:null,root:reserved});
      await conflict(()=>replace(to,'scene',full.records,pending));
      assert.deepEqual(await inspect(to,seed,[0,1],label+' cannot recycle',{focus:null,root:reserved}),pending);
      await history(to,'redo');
      await from('scene.open',await save(to));
      await inspect(from,seed,[0,0],label+' return',{focus:null,root:full,holders:true});
      results.push({writer,reader});
      console.log('PASS',label,'65536 identities, dormant and replaced owners');
    }
  }
  for(const [,call] of hosts)await call('scene.new');
  return results;
}

// Group rollback restores prior Redo and releases only provisional copies.
// Avoid relying on a particular shape for a successful Duplicate reply.
// Both hosts expose the resulting owners through scene.inspect.
const missing={name:'scene.update',args:{id:'f'.repeat(32),name:'Missing'}};
const renameSource=name=>({name:'scene.update',args:{id:source,name}});
const grouped={
  double:[2,[duplicate,duplicate,duplicate],'LIMIT_EXCEEDED'],
  remove:[1,[duplicate,{name:'scene.delete',args:{ids:[source]}},missing],'NOT_FOUND'],
  later:[1,[renameSource('Transient'),duplicate,duplicate],'LIMIT_EXCEEDED']
};
async function rejectedGroup(call,commands,code,label){
  const reply=await call('api.batch',{atomic:true,commands});
  assert.deepEqual([reply.ok,reply.completed,reply.failedIndex,reply.rolledBack],
    [false,0,commands.length-1,true],label+' rollback');
  assert.deepEqual(reply.results.map(r=>[r.index,r.name,r.ok]),
    commands.map((c,i)=>[i,c.name,i!==commands.length-1]),label+' actual steps');
  assert.equal(reply.results.at(-1).error.code,code,label+' failing step');
}
const claims=count=>count===1?full.records:[...full.records,sourceRecord(8503)];

async function fillSlots(call,seed,count,renamed,label){
  const base=renamed?1:0,records=claims(count);
  const prior=await inspect(call,seed,renamed?[1,0]:[0,1],label,{renamed});
  const live={renamed,root:envelope(1,records)};
  const inactive={renamed,root:envelope(0,[],records.map(r=>r.id))};
  await replace(call,'scene',records,prior);
  await inspect(call,seed,[base+1,0],label+' admitted',live);
  await history(call,'undo');
  const pending=await inspect(call,seed,[base,1],label+' retired',inactive);
  await conflict(()=>replace(call,'scene',records,pending));
  assert.deepEqual(await inspect(call,seed,[base,1],label+' cannot reuse',inactive),pending);
  await history(call,'redo');
  await inspect(call,seed,[base+1,0],label+' replay',live);
}

async function copied(call,seed,count,label){
  const {objects,selection}=await call('scene.inspect');
  const rows=objects.map(o=>[o.hash,o.name,o.parent]);
  const original=new Set(seed.groups.map(o=>o.hash));
  assert.deepEqual(rows.filter(([id])=>original.has(id)),seed.groups.map(o=>[o.hash,o.name,null]));
  const copies=rows.filter(([id])=>!original.has(id));
  assert.equal(copies.length,count,label+' copy count');
  const owners=new Set(copies.map(([id])=>id));
  assert.equal(owners.size,count);
  assert.ok(owners.has(selection.primary),label+' copy focused');
  const expected={rows,selected:[selection.primary],depth:[1,0]};
  await checkDocument(call,expected,label);
  for(const [id,name,parent] of copies){
    assert.deepEqual([name,parent],['Source',null]);
    await checkAuthor(call,id,data(id),label+' copied reference');
  }
  await checkAuthor(call,source,data(source),label+' source');
  await checkAuthor(call,'scene',empty,label+' root');
  return expected;
}

async function retained(call,seed,both,label){
  if(both){
    const reply=await call('api.batch',{atomic:true,commands:[duplicate,duplicate]});
    assert.deepEqual([reply.ok,reply.completed,reply.rolledBack],[true,2,false]);
  }else await call(duplicate.name,duplicate.args);
  const count=both?2:1,prior=await copied(call,seed,count,label);
  await history(call,'undo');
  await inspect(call,seed,[0,1],label+' dormant');
  // The first provisional copy fits alongside the dormant owner. The
  // second cannot fit. The failed transaction must not remove either the
  // old owner or its reservation, even while it is absent from the scene.
  if(!both)await rejectedGroup(call,[duplicate,duplicate],'LIMIT_EXCEEDED',label);
  const pending=await inspect(call,seed,[0,1],label+' before replay');
  await limit(()=>replace(call,'scene',claims(both?1:2),pending));
  assert.deepEqual(await inspect(call,seed,[0,1],label+' still held'),pending);
  await history(call,'redo');
  assert.deepEqual(await copied(call,seed,count,label),prior,label+' same owners');
  await history(call,'undo');
  if(!both)return fillSlots(call,seed,1,false,label);
  await inspect(call,seed,[0,1],label+' second Undo');
  await history(call,'redo');
  assert.deepEqual(await copied(call,seed,count,label),prior,label+' second replay');
}

export async function authorDuplicateGroups(web,desktop,modes=[...Object.keys(grouped),'dormant','commit']){
  const results=[];
  for(const mode of modes)for(const [host,call] of pair(web,desktop)){
    const label='G21-01-group-'+mode+' '+host;
    const [free,commands,code]=grouped[mode]??[2],seed=ledgerSeed(free);
    console.log('START',label);
    const token=await start(call,seed,source,label);
    if(commands){
      await rejectedGroup(call,commands,code,label);
      const restored=await inspect(call,seed,[0,1],label+' restored',{holders:true});
      assert.deepEqual(restored,token,label+' original author token after rollback');
      await replace(call,'scene',[],token);
      await history(call,'redo');
      await fillSlots(call,seed,free,true,label);
    }else{
      assert.ok(mode==='dormant'||mode==='commit');
      await retained(call,seed,mode==='commit',label);
    }
    results.push({host,mode});
    await call('scene.new');
    console.log('PASS',label);
  }
  return results;
}

// Keep 500 small edits separate from the ledger fixtures. The Web history
// tier can be 150, 300 or 500 steps. EXE supports 500 steps.
export async function authorFullHistoryRollback(web,desktop){
  const results=[];
  const {original,edited,added}=budgetInput(budgetCases.find(c=>c.id==='G21-01-wire-over'));
  for(const [host,call] of pair(web,desktop)){
    const label='G21-01-full-history '+host;
    await call('scene.open',await authorFile({root:original,groups:[{hash:source,name:'Source',authorData:data(source)}]}));
    await call('scene.select',{ids:[source]});
    // The large envelope leaves no room for a new retired ID. Once the
    // step owning it expires, only the small state needs to be reversible.
    await replace(call,'scene',edited.records);
    const add=()=>replace(call,'scene',added.records);
    await limit(add);
    const commands=Array.from({length:500},(_,i)=>renameSource('Step '+(i+1)));
    const fill=await call('api.batch',{commands});
    assert.equal(fill.completed,500,label);
    const {undoDepth:n}=await history(call,'status');
    assert.ok((host==='Web'?[150,300,500]:[500]).includes(n),label+' retained steps');
    const check=async(step,depth)=>{
      await checkDocument(call,{rows:[[source,'Step '+step,null]],selected:[source],depth},label);
      await checkAuthor(call,source,data(source),label);
    };
    await check(500,[n,0]);
    await checkAuthor(call,'scene',edited,label+' smaller state');
    await rejectedGroup(call,[renameSource('Transient'),duplicate,missing],'NOT_FOUND',label);
    await check(500,[n,0]);
    await history(call,'undo');
    await check(499,[n-1,1]);
    await history(call,'redo');
    await check(500,[n,0]);
    await add();
    await history(call,'undo');
    const retired=[...edited.retired,added.records.at(-1).id];
    const pending=await checkAuthor(call,'scene',{...edited,retired},label+' inverse after eviction');
    await conflict(()=>replace(call,'scene',added.records,pending));
    await history(call,'redo');
    await checkAuthor(call,'scene',{...added,revision:edited.revision+1},label+' replay after eviction');
    results.push({host,n});
    await call('scene.new');
    console.log('PASS',label,n);
  }
  return results;
}

async function dragCopy(page,lateCtrl){
  const input=browserInput(page);
  const [from,to]=await page.evaluate(hashes=>{
    delete document.getElementById('frame-engine-canvas').dataset.operationError;
    return hashes.map(hash=>({id:frameNodeByHash(hash).id}));
  },[source,witness]);
  try{
    if(!lateCtrl)await page.keyboard.down('Control');
    await input.drag(from,to);
    assert.equal(await page.evaluate(()=>treeGesture?.drop?.mode),'child');
    if(lateCtrl)await page.keyboard.down('Control');
    else await page.keyboard.up('Control');
  }finally{
    await input.release();
    await page.keyboard.up('Control');
  }
  const result=await page.waitForFunction(async()=>{
    const error=document.getElementById('frame-engine-canvas').dataset.operationError;
    if(error)return error;
    const status=await frameAI.call('edit.history',{action:'status'}).catch(()=>null);
    return status?.undoDepth===1 && 'ok';
  });
  try{return await result.jsonValue();}finally{await result.dispose();}
}

// Exercise the engine entry and the complete gesture. The pointer must
// not select an unselected source before the copy captures its inverse.
export async function authorBrowserCopy(web,page){
  const results=[];
  for(const pointer of [false,true])for(const full of [false,true]){
    const seed=full?ledgerSeed(0):{groups:[
      {hash:witness,name:'Witness'},{hash:source,name:'Source',authorData:data(source)},
      {hash:guid(12017),name:'Child',parent:source}
    ]};
    if(pointer&&full)seed.groups.splice(1,0,seed.groups.pop()); // Both rows in view.
    await web('scene.open',await authorFile(seed));
    await web('scene.select',{ids:[witness]});
    await web('scene.update',{id:witness,name:'Pending'});
    await history(web,'undo');
    const rows=seed.groups.map(o=>[o.hash,o.name,o.parent??null]);
    const original={rows,selected:[witness],depth:[0,1]};
    const label='G21-01-Browser-'+(pointer?'drag-':'')+(full?'refuse':'copy');
    await checkDocument(web,original,label);
    const status=pointer?await dragCopy(page,full):await page.evaluate(async ([source,target])=>{
      try{
        await frameEngine.duplicateRows([frameNodeByHash(source).id],frameNodeByHash(target).id,'child');
        return 'ok';
      }catch(e){return e.code||e.message;}
    },[source,witness]);
    if(full){
      assert.equal(status,pointer?'Author identity reservation document limit':'LIMIT_EXCEEDED');
      await checkDocument(web,original,label+' unchanged');
      await history(web,'redo');
      rows[0][1]='Pending';
      await checkDocument(web,{...original,depth:[1,0]},label+' replay');
    }else{
      assert.equal(status,'ok');
      const {objects}=await web('scene.inspect');
      const [copy,child]=objects.slice(1,3).map(o=>o.hash);
      assert.ok(!rows.some(r=>r[0]===copy||r[0]===child)&&copy!==child);
      const copied={rows:[rows[0],[copy,'Source',witness],[child,'Child',copy],...rows.slice(1)],
        selected:[copy],depth:[1,0]};
      await checkDocument(web,copied,label+' target and order');
      await checkAuthor(web,copy,data(copy),label+' remap');
      await history(web,'undo');
      await checkDocument(web,original,label+' undo');
      await history(web,'redo');
      await checkDocument(web,copied,label+' redo');
      await checkAuthor(web,copy,data(copy),label+' replay remap');
    }
    results.push({label,status});
    console.log('PASS',label);
  }
  await web('scene.new');
  return results;
}
