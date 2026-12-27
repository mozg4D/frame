// Shared by the extracted browser coordinator and the paired host contract.
import assert from 'node:assert/strict';

export async function checkCollaborationClaims(call,session) {
  const participants=()=>call('collab.participants');
  const initial=await participants();
  const invalid=(command,args)=>assert.rejects(call('collab.'+command,args),{code:'INVALID_ARGUMENT'});
  for(const ids of [[],['scene',1],['scene',null],{key:'scene'},'["scene"]',false,null,Array(1001).fill('scene')]){
    await invalid('claim',{session,ids});
    await invalid('claims',{ids});
  }
  await invalid('claim',{session,ids:['scene','scene']});
  await invalid('claim',{session,ids:['scene'],task:'x'.repeat(4097)});
  await invalid('join',{name:'\u3000'});
  await invalid('join',{name:'\u{1f4a1}'.repeat(129)});
  await invalid('update',{session,name:'bad',task:'x'.repeat(4097)});
  await invalid('update',{session,name:'\u00a0'});
  await invalid('message',{session,text:'\u3000'});
  await invalid('message',{session,text:'\u{1f4a1}'.repeat(2049)});
  await invalid('events',{after:-1});
  await invalid('participants',{limit:0});
  for(const method of ['participants','claims','events']){
    const page=await call('collab.'+method,{limit:1000});
    assert.equal(page.cursor,initial.cursor);
    await invalid(method,{limit:1001});
  }
  await invalid('update',{session,ttlSeconds:86401});
  await invalid('request',{session,requestId:'x'.repeat(129)});
  assert.equal((await call('collab.claims')).total,0);
  const after=await participants();
  assert.equal(after.cursor,initial.cursor);
  assert.equal(after.total,initial.total);
  const participant=state=>state.items.find(x=>x.id===session);
  assert.equal(participant(after).name,participant(initial).name);
  const name='\u{1f4a1}'.repeat(128),task='Work',text='\u00e9'.repeat(4096);
  assert.equal((await call('collab.update',{session,name,task})).participant.name,name);
  const {claim}=await call('collab.claim',{session,ids:['scene'],task:''});
  assert.equal(claim.task,task);
  assert.deepEqual((await call('collab.claims',{session,ids:['scene']})).items,[claim]);
  assert.deepEqual(await call('collab.release',{session,claim:claim.id}),{released:[claim.id]});
  assert.equal((await call('collab.message',{session,text})).delivered,true);
  const {events}=await call('collab.events',{session,stream:after.stream,after:after.cursor});
  assert.deepEqual(events.map(e=>e.type),['participant.updated','claim.created','claim.released','message']);
  assert.deepEqual(events[1].roots,['scene']);
  assert.equal(events[1].rootCount,1);
  assert.deepEqual(events[2].claims,[claim.id]);
  assert.equal(events[2].count,1);
  assert.equal(events[3].text,text);
  assert.deepEqual((await participants()).document,initial.document);
}

export async function checkUnknownCommand(call,session) {
  // Bad options fail before the batch starts. An unknown step fails inside
  // preflight. Replaying either receipt must leave the event cursor alone.
  const name='scene.createGroup',state=()=>call('collab.participants');
  const start=await state();
  await assert.rejects(call(name,{}),{code:'UNKNOWN_TOOL'});
  assert.equal((await state()).cursor,start.cursor);
  for(const [requestId,input,code,started] of [
    ['unknown-command',{name},'UNKNOWN_TOOL',false],
    ['empty-command',{name:''},'UNKNOWN_TOOL',false],
    ['bad-flags',{name:'api.batch',args:{atomic:true,continueOnError:true,commands:[{name:'scene.inspect'}]}},'INVALID_ARGUMENT',false],
    ['unknown-step',{name:'api.batch',args:{commands:[{name:'scene.new'},{name}]}},'INVALID_ARGUMENT',true]
  ]){
    const before=await state();
    const run=()=>call('collab.run',{session,requestId,...input});
    const failed=await run();
    assert.equal(failed.state,'failed');
    assert.equal(failed.error.code,code);
    assert.deepEqual(await run(),failed);
    assert.deepEqual(await call('collab.request',{session,requestId}),failed);
    const page=await call('collab.events',{session,after:before.cursor,stream:before.stream});
    assert.equal(page.truncated,false);
    assert.equal(page.reset,false);
    assert.deepEqual(page.events.map(e=>e.type),started?
      ['request.queued','command.started','command.failed','request.failed']:
      ['request.queued','request.failed']);
    if(started){
      assert.equal(page.events[1].name,'api.batch');
      assert.equal(page.events[2].code,code);
    }
    assert.equal(page.events.at(-1).error.code,code);
    assert.deepEqual(page.document,start.document);
  }
}

function activityProbe(call,session) {
  return async(requestId,name,args,expected)=>{
    const before=await call('collab.participants');
    const invoke=()=>call('collab.run',{session,requestId,name,args,...expected&&{expected}});
    const receipt=await invoke();
    const {cursor}=await call('collab.participants');
    assert.deepEqual(await invoke(),receipt);
    assert.deepEqual(await call('collab.request',{session,requestId}),receipt);
    const page=await call('collab.events',{session,after:before.cursor,stream:before.stream});
    assert.ok(!page.reset&&!page.truncated&&!page.hasMore);
    assert.equal(page.nextCursor,cursor);
    assert.equal(page.nextCursor,before.cursor+page.events.length);
    for(const entry of page.events.filter(e=>e.type!=='scene.observed')){
      assert.equal(entry.session,session);
      assert.equal(entry.requestId,requestId);
    }
    return {receipt,events:page.events,before:before.document,after:page.document};
  };
}

export async function checkOldEpoch(call,session,prior,requestId) {
  const {epoch,revision}=prior;
  const rejected=await activityProbe(call,session)(requestId,'scene.create',
    {type:'group',name:'Stale'},{epoch,revision});
  assert.equal(rejected.before.revision,revision);
  assert.notEqual(rejected.before.epoch,epoch);
  assert.equal(rejected.receipt.error.code,'CONFLICT');
  assert.deepEqual(rejected.events.map(e=>e.type),['request.queued','request.failed']);
  assert.deepEqual(rejected.after,rejected.before);
}

// Run with a pending Redo. A missing result path fails before the second
// update. Cancellation invalidates field observations without a public Undo.
export async function checkRollbackReplay(call,session,id) {
  const run=activityProbe(call,session);
  const {epoch,revision}=(await call('collab.participants')).document;
  const expected={epoch,revision};
  const {receipt,events,before,after}=await run('rollback-ref','api.batch',{atomic:true,commands:[
    {name:'scene.update',as:'first',args:{id,name:'Temporary'}},
    {name:'scene.update',args:{id:{$ref:'first.missing'},name:'Unreachable'}}
  ]},expected);
  assert.equal(receipt.state,'complete');
  const {ok,rolledBack,completed,failedIndex,results}=receipt.result;
  assert.deepEqual([ok,rolledBack,completed,failedIndex],[false,true,0,1]);
  assert.equal(results[0].result.hash,id);
  assert.equal(results[1].error.code,'INVALID_ARGUMENT');
  assert.deepEqual(events.filter(e=>e.type!=='scene.observed').map(e=>[e.type,e.name]),[
    ['request.queued','api.batch'],['command.started','api.batch'],
    ['command.started','scene.update'],['command.completed','scene.update'],
    ['command.completed','api.batch'],['request.complete','api.batch']
  ]);
  assert.equal(after.id,before.id);
  assert.equal(after.epoch,before.epoch);
  assert.ok(after.revision>before.revision);
  const stale=await run('before-rollback','scene.update',{id,name:'Stale'},expected);
  assert.equal(stale.receipt.error.code,'CONFLICT');
  assert.deepEqual(stale.events.map(e=>e.type),['request.queued','request.failed']);
  assert.deepEqual(stale.after,after);
}

export async function checkOwnerActivity(call,session,id) {
  const run=activityProbe(call,session);
  const missing='f'.repeat(32);
  const rejected=await run('bad-name','scene.update',{id:missing,name:12});
  assert.equal(rejected.receipt.error.code,'INVALID_ARGUMENT');
  assert.deepEqual(rejected.events.map(e=>e.type),['request.queued','request.failed']);
  assert.deepEqual(rejected.after,rejected.before);
  const stale=await run('bad-owner','scene.update',{name:'Bad',id:missing});
  assert.equal(stale.receipt.state,'failed');
  assert.equal(stale.receipt.error.code,'NOT_FOUND');
  assert.deepEqual(stale.events.map(e=>e.type),
    ['request.queued','command.started','command.failed','request.failed']);
  for(const e of stale.events.slice(1,3)){
    assert.equal(e.name,'scene.update');
    assert.deepEqual(e.targets,[missing]);
  }
  assert.equal(stale.events[2].code,'NOT_FOUND');
  assert.deepEqual(stale.after,stale.before);

  // The owner hint must be the bound hash. A missing reference fails before
  // the second handler, so there is no second command pair in that case.
  for(const bound of [true,false]){
    const step=bound?'first.hash':'first.missing';
    const result=await run('owner-'+step,'api.batch',{commands:[
      {name:'scene.update',as:'first',args:{id,name:bound?'First':'Last'}},
      {name:'scene.update',args:{id:{$ref:step},name:'Second'}}
    ]});
    assert.equal(result.receipt.state,'complete');
    const {ok,completed,results}=result.receipt.result;
    assert.equal(ok,bound);
    assert.equal(completed,bound?2:1);
    if(bound)assert.equal(results[1].result.hash,id);
    else assert.equal(results[1].error.code,'INVALID_ARGUMENT');
    const updates=result.events.filter(e=>e.name==='scene.update');
    const pair=['command.started','command.completed'];
    assert.deepEqual(updates.map(e=>e.type),bound?[...pair,...pair]:pair);
    for(const e of updates)assert.deepEqual(e.targets,[id]);
  }
}
