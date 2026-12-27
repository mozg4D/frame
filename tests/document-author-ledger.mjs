// G21-01. A committed Duplicate keeps its identities through Undo. A failed
// batch cannot claim those identities. Reopening the saved document
// can forget the now absent clone. No need to create 65536 history entries.
import assert from 'node:assert/strict';
import {address,checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,retiredIds,sourceRecord} from './document-author-fixtures.mjs';

const source=guid(12016),witness=guid(12000);
const data=owner=>envelope(2,[sourceRecord(8501,[address(owner,guid(8501))])]);
const empty=envelope(0,[]),full=envelope(1,[sourceRecord(8502,[address(source,guid(8501))])]);
const reserved=envelope(0,[],[guid(8502)]);
const pair=(web,desktop)=>[['Web',web],['EXE',desktop]];
const duplicate={name:'scene.duplicate',args:{ids:[source]}};

export function ledgerSeed(free){
  assert.ok(free===0||free===1);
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
  await assert.rejects(action,e=>e.code?e.code==='LIMIT_EXCEEDED':/author identity reservation document limit/i.test(e.message));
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
