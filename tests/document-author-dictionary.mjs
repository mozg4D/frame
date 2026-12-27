// G11-06 / G21-01. A live ID sort changes the position of a repeated
// string in the dictionary. This must not strand a valid document after a
// save. Observe the order separately from preservation of the records.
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
export function dictionaryInput(offset=0){
  assert.ok(offset===-1||offset===0);
  const seed=record(9100,'seed'),a=record(9101,Array.from({length:128},(_,i)=>'tag'+i));
  const b=record(9102,['echo','echo']);
  const c=record(9103,['字'.repeat(698000),'語'.repeat(698197)+'z'.repeat(3+offset)]);
  const large=envelope(7,[seed,b,a,c],retired);
  const small=envelope(8,large.records.map((r,i)=>({...r,revision:1,payload:{...r.payload,data:'Small '+i}})),retired);
  return {large,small};
}
const byId=value=>({...value,records:[...value.records].sort((a,b)=>a.id.localeCompare(b.id))});
async function observe(call,value,name,selected,depth,label){
  await checkDocument(call,{rows:[[owner,name,null]],selected,depth},label);
  const {data,epoch,owner:actual,runtime,references}=await call('authorData.inspect',{owner:'scene'});
  assert.equal(actual,'scene');assert.equal(runtime,'managed');
  assert.ok(typeof epoch==='string'&&epoch.length);
  assert.deepEqual(references,[]);
  const sorted=data.records[1]?.id===guid(9101);
  assert.deepEqual({...data,retired:[...data.retired].sort()},sorted?byId(value):value,label+' records');
  return {order:sorted?'by ID':'input',token:stamp({epoch,data})};
}

async function write(call,large,label){
  await call('scene.open',await authorFile({root:large,groups:[{hash:owner,name:'Before'}]}));
  await call('scene.select',{ids:[owner]});
  await call('scene.update',{id:owner,name:'Pending'});
  await history(call,'undo');
  const inspect=()=>observe(call,large,'Before',[owner],[0,1],label);
  const pending=await inspect();
  await replace(call,'scene',[...large.records].reverse(),pending.token);
  assert.deepEqual(await inspect(),pending,label+' reordered no-op');
  const file=await save(call);
  await history(call,'redo');
  await observe(call,large,'Pending',[owner],[1,0],label+' pending Redo');
  console.log('PASS',label,'save and Redo, record order',pending.order);
  return file;
}

export async function authorDictionaryInterchange(web,desktop,offsets=[-1,0]){
  const hosts=[['Web',web],['EXE',desktop]],results=[];
  for(const offset of offsets){
    const {large,small}=dictionaryInput(offset),id='G11-06-id-order-'+(4194304+offset);
    for(const [writer,from] of hosts){
      console.log('START',id,writer);
      const file=await write(from,large,id+' '+writer);
      for(const [reader,to] of hosts){
        const label=id+' '+writer+' to '+reader;
        console.log('START',label);
        await to('scene.open',file);
        const inspect=(value,depth)=>observe(to,value,'Before',[],depth,label);
        const initial=await inspect(large,[0,0]);
        await replace(to,'scene',small.records,initial.token);
        await inspect(small,[1,0]);
        await history(to,'undo');
        const inverse=await inspect(large,[0,1]);
        assert.equal(inverse.order,initial.order,label+' inverse');
        assert.notEqual(inverse.token.epoch,initial.token.epoch);
        await conflict(()=>replace(to,'scene',small.records,initial.token));
        assert.deepEqual(await inspect(large,[0,1]),inverse,label+' stale edit');
        const returned=await save(to);
        await history(to,'redo');
        await inspect(small,[1,0]);
        await to('scene.update',{id:owner,name:'Next'});
        await history(to,'undo');
        await inspect(small,[1,1]);
        await from('scene.open',returned);
        const reopened=await observe(from,large,'Before',[],[0,0],label+' return');
        results.push({id,writer,reader,read:initial.order,returned:reopened.order});
        console.log('PASS',label,'reader and return order',initial.order,reopened.order);
      }
    }
  }
  for(const [,call] of hosts)await call('scene.new');
  return results;
}

async function controls(){
  const {authorRuntime}=await import('./scene-data-runtime.mjs');
  for(const offset of [-1,0]){
    const {large,small}=dictionaryInput(offset);
    // Length only. No production decoder provides an expected value.
    assert.equal(FrameValue.encode(large).byteLength,4194304+offset);
    assert.equal(FrameValue.encode(byId(large)).byteLength,4194305+offset);
    let root=large,commits=0;
    const {FrameAuthorData:data}=authorRuntime({commit:fn=>{fn();commits++;data.changed();}});
    data.attach(()=>root,v=>root=v);
    data.installed();
    const before=data.get('scene');
    assert.deepEqual(before.data,large);
    assert.deepEqual(data.replace('scene',stamp(before),[...large.records].reverse()),before);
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
  return {checks:['encoded 4194303 and 4194304','sorted 4194304 and 4194305','reordered no-op','edit and inverse','stale CAS']};
}
if(isMainModule(import.meta.url))await runCPUSuite('document-author-dictionary',[{id:'G11-06-id-order',run:controls}],{cli:true});
