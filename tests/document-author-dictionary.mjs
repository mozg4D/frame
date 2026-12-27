// G11-06 / G21-01. A live ID sort changes the position of a repeated
// string in the dictionary. This must not strand a valid document after a
// save. Keep the admitted sequence, including on a permutation-only no-op.
import assert from 'node:assert/strict';
import {isMainModule,runCPUSuite} from './test-policy.mjs';
import {FrameValue} from './hash-codec-fixture.mjs';
import {checkDocument,conflict,guid,history,replace,save,stamp} from './document-author-checks.mjs';
import {authorFile,envelope,retiredIds} from './document-author-fixtures.mjs';

const owner=guid(9199),retired=[...retiredIds(127),guid(9104)];
const record=(n,data)=>({id:guid(n),revision:0,name:'Payload '+n,kind:'opaque',refs:[],
  payload:{format:'frame.test',version:1,data}});

// First intern the metadata in a small record. Now the order of object
// keys cannot move one of those names across dictionary index 128.
// The second "echo" alone costs one extra byte after an ID sort.
export function dictionaryInput(offset=0,nested=false){
  assert.ok(offset===-1||offset===0);
  const seed=record(9100,'seed'),a=record(9101,Array.from({length:128},(_,i)=>'tag'+i));
  const b=record(9102,['echo','echo']);
  const c=record(9103,['字'.repeat(698000),'語'.repeat(698197)+'z'.repeat(3+offset)]);
  if(nested){
    // A locale-based key sort inside opaque data has the same effect as an
    // ID sort. Leave the rest of the records and their metadata unchanged.
    b.payload.data={z:b.payload.data,a:a.payload.data};
    a.payload.data='unused';
    c.payload.data[1]='語'.repeat(698000)+'x'.repeat(578+offset);
  }
  const large=envelope(7,[seed,b,a,c],retired);
  const small=envelope(8,large.records.map((r,i)=>({...r,revision:1,payload:{...r.payload,data:'Small '+i}})),retired);
  // The retired IDs are already in the document, so the complete request
  // still fits when a one-byte edit pushes the resulting envelope over.
  const oneMore=envelope(8,[{...seed,revision:1,name:seed.name+'!'},b,a,c],retired);
  return {large,small,oneMore};
}
function reordered(value,nested){
  const copy=structuredClone(value);
  if(nested){
    const p=copy.records[1].payload,{a,z}=p.data;
    p.data={a,z};
  }else copy.records.sort((a,b)=>a.id.localeCompare(b.id));
  return copy;
}
async function observe(call,value,name,selected,depth,label){
  await checkDocument(call,{rows:[[owner,name,null]],selected,depth},label);
  const {data,epoch,owner:actual,runtime,references}=await call('authorData.inspect',{owner:'scene'});
  assert.equal(actual,'scene');assert.equal(runtime,'managed');
  assert.ok(typeof epoch==='string'&&epoch.length);
  assert.deepEqual(references,[]);
  assert.deepEqual(data.records.map(r=>r.id),value.records.map(r=>r.id),label+' record order');
  const payload=value.records[1].payload.data;
  if(payload?.z)assert.deepEqual(Object.keys(data.records[1].payload.data),['z','a'],label+' opaque key order');
  assert.deepEqual({...data,retired:[...data.retired].sort()},value,label+' records');
  return stamp({epoch,data});
}

async function write(call,large,oneMore,offset,label){
  await call('scene.open',await authorFile({root:large,groups:[{hash:owner,name:'Before'}]}));
  await call('scene.select',{ids:[owner]});
  await call('scene.update',{id:owner,name:'Pending'});
  await history(call,'undo');
  const inspect=()=>observe(call,large,'Before',[owner],[0,1],label);
  const pending=await inspect();
  await replace(call,'scene',[...large.records].reverse(),pending);
  assert.deepEqual(await inspect(),pending,label+' reordered no-op');
  if(offset===0){
    const request={owner:'scene',expected:pending,records:oneMore.records};
    assert.ok(FrameValue.encode(request).byteLength<4194304);
    await assert.rejects(call('authorData.replace',request),{code:'INVALID_ARGUMENT'});
    assert.deepEqual(await inspect(),pending,label+' over-limit refusal');
  }
  const file=await save(call);
  await history(call,'redo');
  await observe(call,large,'Pending',[owner],[1,0],label+' pending Redo');
  console.log('PASS',label,'save and Redo with input order');
  return file;
}

export async function authorDictionaryInterchange(web,desktop,offsets=[-1,0]){
  const hosts=[['Web',web],['EXE',desktop]],results=[];
  for(const nested of [false,true])for(const offset of offsets){
    const {large,small,oneMore}=dictionaryInput(offset,nested),id='G11-06-'+(nested?'key':'id')+'-order-'+(4194304+offset);
    for(const [writer,from] of hosts){
      console.log('START',id,writer);
      const file=await write(from,large,oneMore,offset,id+' '+writer);
      for(const [reader,to] of hosts){
        const label=id+' '+writer+' to '+reader;
        console.log('START',label);
        await to('scene.open',file);
        const inspect=(value,depth)=>observe(to,value,'Before',[],depth,label);
        const initial=await inspect(large,[0,0]);
        await replace(to,'scene',small.records,initial);
        await inspect(small,[1,0]);
        await history(to,'undo');
        const inverse=await inspect(large,[0,1]);
        assert.notEqual(inverse.epoch,initial.epoch);
        await conflict(()=>replace(to,'scene',small.records,initial));
        assert.deepEqual(await inspect(large,[0,1]),inverse,label+' stale edit');
        const returned=await save(to);
        await history(to,'redo');
        await inspect(small,[1,0]);
        await to('scene.update',{id:owner,name:'Next'});
        await history(to,'undo');
        await inspect(small,[1,1]);
        await from('scene.open',returned);
        const reopened=await observe(from,large,'Before',[],[0,0],label+' return');
        if(offset===-1){
          await replace(from,'scene',oneMore.records,reopened);
          await observe(from,oneMore,'Before',[],[1,0],label+' exact edit');
          await to('scene.open',await save(from));
          await observe(to,oneMore,'Before',[],[0,0],label+' exact save');
        }
        results.push({id,writer,reader});
        console.log('PASS',label,'ordered inverse and return save');
      }
    }
  }
  for(const [,call] of hosts)await call('scene.new');
  return results;
}

async function controls(){
  const {authorRuntime}=await import('./scene-data-runtime.mjs');
  for(const nested of [false,true])for(const offset of [-1,0]){
    const {large,small,oneMore}=dictionaryInput(offset,nested);
    // Length only. No production decoder provides an expected value.
    assert.equal(FrameValue.encode(large).byteLength,4194304+offset);
    assert.equal(FrameValue.encode(reordered(large,nested)).byteLength,4194305+offset);
    assert.equal(FrameValue.encode(oneMore).byteLength,4194305+offset);
    let root=large,commits=0;
    const {FrameAuthorData:data}=authorRuntime({commit:fn=>{fn();commits++;data.changed();}});
    data.attach(()=>root,v=>root=v);
    data.installed();
    const before=data.get('scene');
    assert.deepEqual(before.data,large);
    if(nested)assert.deepEqual(Object.keys(before.data.records[1].payload.data),['z','a']);
    assert.deepEqual(data.replace('scene',stamp(before),[...large.records].reverse()),before);
    if(offset===0)assert.throws(()=>data.replace('scene',stamp(before),oneMore.records),{code:'INVALID_ARGUMENT'});
    assert.equal(commits,0);
    assert.deepEqual(data.replace('scene',stamp(before),small.records).data,small);
    assert.equal(commits,1);
    data.reset();
    root=data.history(large,root);
    assert.deepEqual(root,large);
    assert.notEqual(data.get('scene').epoch,before.epoch);
    assert.throws(()=>data.replace('scene',stamp(before),small.records),{code:'CONFLICT'});
    assert.equal(commits,1);
  }
  return {checks:['encoded 4194303 and 4194304','sorted IDs and keys 4194304 and 4194305','one-byte edit','reordered no-op','edit and inverse','stale CAS']};
}
if(isMainModule(import.meta.url))await runCPUSuite('document-author-dictionary',[{id:'G11-06-id-order',run:controls}],{cli:true});
