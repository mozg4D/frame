// G21-01 / WG21-01. An edit must preserve the capacity of every retained
// inverse, including the step *behind* the immediate Undo.
import assert from 'node:assert/strict';
import {address,checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,retiredIds,sourceRecord} from './document-author-fixtures.mjs';

const anchor=guid(20000),selected=[anchor];
const field={owner:anchor,field:'name'},read=call=>call('fields.read',field);
async function rename(call,value,token){
  const {epoch,revision}=token??await read(call);
  return call('fields.write',{writes:[{...field,value,epoch,revision}]});
}

export function capacityInput(count,object){
  const owner=object?anchor:'scene';
  const active=sourceRecord(5001,[{kind:'field',...field}]);
  const changed={...active,name:'Edited',revision:1};
  const first=sourceRecord(5002,[address(owner,active.id)]);
  const second=sourceRecord(5003,[address(owner,first.id)]);
  const original=envelope(9,[active],retiredIds(count));
  const seed={groups:[{hash:anchor,name:'Anchor',...object?{authorData:original}:{}}],
    ...object?{}:{root:original}};
  return {owner,active,changed,first,second,original,seed};
}

async function check(call,owner,data,name,depth,label,selection=selected){
  await checkDocument(call,{rows:[[anchor,name,null]],selected:selection,depth},label);
  const values=await read(call);
  assert.equal(values.value,name,label+' field value');
  const token=await checkAuthor(call,owner,data,label);
  assert.equal(values.epoch,token.epoch,label+' shared epoch');
  return {token,values};
}

const exhausted=e=>e.code?e.code==='LIMIT_EXCEEDED':/author.*(?:limit|capacity)|retired.*(?:limit|capacity)/i.test(e.message);

async function exercise(call,input,label){
  const {owner,active,changed,first,second,original,seed}=input;
  await call('scene.open',await authorFile(seed));
  await check(call,owner,original,'Anchor',[0,0],label+' fresh',[]);
  await call('scene.select',{ids:selected});
  await rename(call,'Renamed');
  const before=await check(call,owner,original,'Renamed',[1,0],label+' field change');
  const updated=envelope(10,[changed],original.retired);
  await replace(call,owner,[changed],before.token);
  await check(call,owner,updated,'Renamed',[2,0],label+' existing record');
  await history(call,'undo');
  const pending=await check(call,owner,original,'Renamed',[1,1],label+' first inverse');
  assert.notEqual(pending.token.epoch,before.token.epoch);
  const unchanged=async step=>assert.deepEqual(
    await check(call,owner,original,'Renamed',[1,1],label+' '+step),pending);
  await conflict(()=>replace(call,owner,[changed],before.token));
  await unchanged('stale author');
  await assert.rejects(()=>rename(call,'Stale',before.values),
    e=>e.code?e.code==='CONFLICT':/Native field changed/i.test(e.message));
  await unchanged('stale field');
  await rename(call,'Renamed',pending.values);
  await unchanged('field no-op');
  await replace(call,owner,[active],pending.token);
  await unchanged('author no-op');

  let after=updated,inverse=original;
  if(original.retired.length===4095){
    after=envelope(10,[active,first],original.retired);
    inverse=envelope(9,[active],[...original.retired,first.id]);
    await replace(call,owner,after.records,pending.token);
    await check(call,owner,after,'Renamed',[2,0],label+' legal addition');
    // Y would leave the first Undo at 4096, the earlier one at 4097.
    // Stage a spare Redo and verify the refusal leaves it usable.
    await rename(call,'Temporary');
    await history(call,'undo');
    const spare=await check(call,owner,after,'Renamed',[2,1],label+' older inverse');
    await assert.rejects(()=>replace(call,owner,[active,first,second],spare.token),exhausted);
    assert.deepEqual(await check(call,owner,after,'Renamed',[2,1],label+' older inverse refused'),spare);
    await history(call,'redo');
    await check(call,owner,after,'Temporary',[3,0],label+' preserved Redo');
    await history(call,'undo');
    await history(call,'undo');
    await check(call,owner,inverse,'Renamed',[1,2],label+' addition undone');
  }else{
    await assert.rejects(()=>replace(call,owner,[active,first],pending.token),exhausted);
    await unchanged('immediate inverse refused');
  }

  const remaining=original.retired.length===4095?2:1;
  const file=await save(call);
  await check(call,owner,inverse,'Renamed',[1,remaining],label+' saved with Redo');
  await history(call,'undo');
  await check(call,owner,inverse,'Anchor',[0,remaining+1],label+' earlier field inverse');
  await history(call,'redo');
  await check(call,owner,inverse,'Renamed',[1,remaining],label+' replay field');
  await history(call,'redo');
  await check(call,owner,after,'Renamed',[2,remaining-1],label+' replay record');
  return {file,inverse};
}

async function continueAfterOpen(call,{owner,active,changed},{file,inverse},label){
  await call('scene.open',file);
  await check(call,owner,inverse,'Renamed',[0,0],label+' reopen',[]);
  await call('scene.select',{ids:selected});
  const next=envelope(10,[changed],inverse.retired);
  await replace(call,owner,[changed]);
  await check(call,owner,next,'Renamed',[1,0],label+' legal edit');
  await history(call,'undo');
  const restored=await check(call,owner,inverse,'Renamed',[0,1],label+' legal edit inverse');
  const retired={...sourceRecord(5002),id:inverse.retired.at(-1)};
  await conflict(()=>replace(call,owner,[active,retired],restored.token));
  assert.deepEqual(await check(call,owner,inverse,'Renamed',[0,1],label+' retired ID refused'),restored);
  await history(call,'redo');
  await check(call,owner,next,'Renamed',[1,0],label+' legal edit replay');
  return {file:await save(call),next};
}

export async function authorCapacityInterchange(web,desktop){
  const hosts=[['Web',web],['EXE',desktop]],results=[];
  for(const object of [false,true])for(const count of [4095,4096])for(const [writer,from] of hosts){
    const id='G21-01-'+(object?'object':'scene')+'-'+count,input=capacityInput(count,object);
    console.log('START',id,writer);
    const saved=await exercise(from,input,id+' '+writer);
    for(const [reader,to] of hosts){
      const label=id+' '+writer+' to '+reader;
      const {file,next}=await continueAfterOpen(to,input,saved,label);
      await from('scene.open',file);
      await check(from,input.owner,next,'Renamed',[0,0],label+' return',[]);
      results.push({id,writer,reader});
      console.log('PASS',label,'mixed chronology and inverse capacity');
    }
  }
  for(const [,call] of hosts)await call('scene.new');
  return results;
}
