// Synthetic two-client contract. Run --core with a rebuilt CPU bridge or
// --headless against a matching hardware WebGPU / DX12 pair. Add --with-d0
// for the integrated scene.update schemas and bound owner results. No Hub required.
import {checkCollaborationClaims,checkOldEpoch,checkOwnerActivity,checkRollbackReplay,checkUnknownCommand} from './collaboration-inputs.mjs';
import assert from 'node:assert/strict';
import {resolve} from 'node:path';
import {connectNativeBridge,repoRoot,option} from './native-test-harness.mjs';

async function exercise(host,call) {
  const start=performance.now();
  await call('scene.new');
  const join=async name=>(await call('collab.join',{name})).participant.id;
  const a=await join('A'), b=await join('B');
  const state=()=>call('collab.participants');
  const stamp=({epoch,revision})=>({epoch,revision});
  const history=action=>call('edit.history',{action});
  const inspect=async()=>(await call('scene.inspect')).objects.map(({hash,name})=>[hash,name]);
  const run=request=>call('collab.run',request);
  const receipt=({session,requestId})=>call('collab.request',{session,requestId});
  const refused=(promise,code)=>assert.rejects(promise,e=>e.code===code);
  const events=async({cursor,stream},expected)=>{
    const page=await call('collab.events',{session:b,stream,after:cursor,limit:100});
    assert.equal(page.reset,false);
    assert.equal(page.truncated,false);
    assert.equal(page.hasMore,false);
    assert.equal(page.nextCursor,cursor+expected.length);
    assert.deepEqual(page.events.map(e=>e.type),expected);
    page.events.forEach((e,i)=>assert.equal(e.cursor,cursor+i+1));
    return page.events;
  };
  await checkCollaborationClaims(call,a);
  await checkUnknownCommand(call,a);
  // The command itself deliberately fails. An identical retry replays the
  // admitted error, even when the nested dictionary is ordered differently.
  const once=args=>run({session:a,requestId:'typed-key',name:'unregistered.owner',args});
  const value=await once({x:[1,2,3],options:{p:'🧭',q:false}});
  assert.equal(value.state,'failed');
  assert.deepEqual(await once({options:{q:false,p:'🧭'},x:[1,2,3]}),value);
  await refused(once({x:[1,3,2],options:{p:'🧭',q:false}}),'REQUEST_ID_REUSED');
  await refused(once({x:[1,2,3],options:{p:'🧭'}}),'REQUEST_ID_REUSED');
  const missingOwner='f'.repeat(32),beforeOwner=await state();
  await refused(call('scene.ungroup',{ids:[missingOwner]}),'NOT_FOUND');
  const rejectedOwner=await events(beforeOwner,['command.started','command.failed']);
  assert.equal(rejectedOwner[1].code,'NOT_FOUND');
  for(const e of rejectedOwner)assert.deepEqual(e.targets,[missingOwner]);
  assert.deepEqual((await state()).document,beforeOwner.document);
  if(process.argv.includes('--with-d0')){
    const fixture=await call('scene.create',{type:'group',name:'Owner'});
    await checkOwnerActivity(call,a,fixture.hash);
    assert.deepEqual(await inspect(),[[fixture.hash,'Last']]);
    await call('scene.new');
    await checkOldEpoch(call,a,beforeOwner.document,'prior-document');
  }
  const initial=await state();
  const make={session:a,requestId:'once',name:'scene.create',args:{type:'group',name:'Before'},
    document:initial.document.id,expected:stamp(initial.document)};
  const made=await run(make);
  assert.equal(made.state,'complete');
  const id=made.result.hash;
  assert.match(id,/^[a-f0-9]{32}$/);
  const after=await state();
  assert.equal(after.document.revision,initial.document.revision+1);
  const changes=await events(initial,['request.queued','command.started','scene.observed','command.completed','request.complete']);
  assert.equal(changes[2].revision,after.document.revision);
  assert.ok(changes.filter(e=>e.type!=='scene.observed').every(e=>e.session===a&&e.requestId==='once'));
  assert.deepEqual(await run({...make,args:{name:'Before',type:'group'}}),made);
  assert.deepEqual(await receipt(make),made);
  await refused(run({...make,args:{type:'group',name:'Wrong'}}),'REQUEST_ID_REUSED');
  await events(after,[]);
  assert.deepEqual(await inspect(),[[id,'Before']]);

  // G18: malformed stamps are rejected without admission. Well-formed stale
  // stamps yield a failed, replayable receipt with no command event.
  const edit={session:b,requestId:'once',name:'scene.update',args:{id,name:'After'}};
  for(const expected of [{...stamp(after.document),extra:true},{epoch:after.document.epoch,revision:1.5},
    {revision:0},{},null]) {
    await refused(run({...edit,expected}),'INVALID_ARGUMENT');
    await refused(receipt(edit),'NOT_FOUND');
  }
  for(const invalid of [{args:'{}'},{args:null},{args:[]},{expected:'{}'},{document:null},{extra:true},{requestId:'\u3000'}])
    await refused(run({...edit,...invalid}),'INVALID_ARGUMENT');
  await events(after,[]);
  const emptyPin={session:b,requestId:'empty'.repeat(35),name:'fields.read',args:{owner:id,field:'name'}};
  assert.equal((await run({...emptyPin,document:''})).state,'complete');
  await refused(run(emptyPin),'REQUEST_ID_REUSED');
  const admitted=await state();
  const conflict={...edit,requestId:'stale',expected:stamp(initial.document)};
  const stale=await run(conflict);
  assert.equal(stale.state,'failed');
  assert.equal(stale.error.code,'CONFLICT');
  assert.deepEqual(await run(conflict),stale);
  assert.deepEqual(await receipt(conflict),stale);
  await refused(run({...conflict,expected:stamp(after.document)}),'REQUEST_ID_REUSED');
  const errors=await events(admitted,['request.queued','request.failed']);
  assert.equal(errors[1].error.code,'CONFLICT');
  assert.deepEqual(await inspect(),[[id,'Before']]);
  const read=await call('fields.read',{owner:id,field:'name'});
  assert.equal(read.value,'Before');
  assert.deepEqual((await state()).document,after.document);
  const rename={...edit,expected:stamp(after.document)};
  assert.equal((await run(rename)).state,'complete');
  assert.deepEqual(await inspect(),[[id,'After']]);
  const renamed=await state();
  assert.equal(renamed.document.revision,after.document.revision+1);
  assert.equal((await history('undo')).changed,true);
  const undone=await state();
  assert.equal(undone.document.id,renamed.document.id);
  assert.notEqual(undone.document.epoch,renamed.document.epoch);
  await events(renamed,['command.started','scene.observed','command.completed']);
  assert.deepEqual(await inspect(),[[id,'Before']]);
  const held=await history('status');
  assert.equal(held.redoDepth,1);
  const marker=await state();
  const noop={...edit,requestId:'\u{1F4A1}'.repeat(64),expected:stamp(marker.document),args:{id,name:'Before'}};
  const unchanged=await run(noop);
  assert.equal(unchanged.state,'complete');
  assert.deepEqual(await run(noop),unchanged);
  assert.equal((await run(rename)).state,'complete');
  assert.deepEqual((await state()).document,marker.document);
  await events(marker,['request.queued','command.started','command.completed','request.complete']);
  assert.equal((await run({...edit,requestId:'old',expected:stamp(renamed.document)})).error.code,'CONFLICT');
  if(process.argv.includes('--with-d0')){
    await checkOldEpoch(call,b,initial.document,'prior-undo');
    await checkRollbackReplay(call,a,id);
    assert.deepEqual(await inspect(),[[id,'Before']]);
  }
  const status=await history('status');
  assert.deepEqual([status.undoDepth,status.redoDepth],[held.undoDepth,held.redoDepth]);
  assert.equal((await history('redo')).changed,true);
  assert.deepEqual(await inspect(),[[id,'After']]);
  assert.notEqual((await state()).document.epoch,undone.document.epoch);
  assert.deepEqual(await run(noop),unchanged);
  assert.deepEqual(await inspect(),[[id,'After']]);

  const batch={session:a,requestId:'rollback',name:'api.batch',args:{atomic:true,commands:[
    {name:'scene.create',args:{type:'group',name:'Temporary'}},
    {name:'scene.ungroup',args:{ids:['f'.repeat(32)]}}
  ]}};
  const rolled=await run(batch);
  assert.equal(rolled.state,'complete');
  assert.equal(rolled.result.ok,false);
  assert.equal(rolled.result.rolledBack,true);
  assert.equal(rolled.result.failedIndex,1);
  assert.deepEqual(await run(batch),rolled);
  assert.deepEqual(await inspect(),[[id,'After']]);

  // G23: separate a missing document event from an observation or cursor gap.
  const saved=await call('scene.export',{format:'hash',includeData:true});
  for(const [name,args] of [['scene.new',{}],['scene.open',{name:'generated.hash',base64:saved.base64}]]) {
    await call('collab.claim',{session:a,ids:['scene']});
    const before=await state();
    const replaced=await run({session:b,requestId:name,name,args});
    const current=await state();
    assert.equal(replaced.state,'complete');
    assert.equal(replaced.document,before.document.id);
    assert.equal(replaced.finalDocument,current.document.id);
    assert.notEqual(current.document.id,before.document.id);
    const log=await events(before,['request.queued','command.started','document.changed','command.completed','request.complete']);
    assert.equal(log[2].releasedClaims,1);
    assert.equal(log[2].document,current.document.id);
    assert.equal((await call('collab.claims')).total,0);
    assert.equal(current.total,2);
    assert.deepEqual(await run(make),made);
    await refused(run({...make,requestId:'wrong-document'}),'CONFLICT');
    await refused(receipt({...make,requestId:'wrong-document'}),'NOT_FOUND');
    assert.deepEqual(await inspect(),name==='scene.new'?[]:[[id,'After']]);
  }

  // Eviction applies across participants. Even after 512 newer IDs a retry
  // must not re-execute the original mutation, including after New/Open.
  const later={...edit,requestId:'later',args:{id,name:'Final'}};
  assert.equal((await run(later)).state,'complete');
  const fill=async(session,prefix,count)=>{
    for(let i=0;i<count;i++)
      assert.equal((await run({session,requestId:prefix+i,name:'fields.read',args:{owner:id,field:'name'}})).state,'complete');
  };
  await fill(a,'first-',129);
  assert.equal((await receipt(later)).resultAvailable,true);
  // Evict by real payload weight. Return to the same authoring state.
  const heavy='record'.repeat(20000);
  await call('scene.update',{id,name:heavy});
  await fill(a,'evict-',40);
  assert.equal((await receipt(later)).resultAvailable,false);
  assert.equal((await history('undo')).changed,true);
  await fill(a,'more-',344);
  const now=await state();
  assert.equal((await run(make)).resultAvailable,false);
  await events(now,[]);
  assert.deepEqual(await inspect(),[[id,'Final']]);
  await call('collab.leave',{session:a});
  await refused(run(make),'SESSION_EXPIRED');
  await refused(receipt(make),'SESSION_EXPIRED');
  assert.equal((await history('undo')).changed,true);
  assert.deepEqual(await inspect(),[[id,'After']]);
  await call('collab.leave',{session:b});
  assert.equal((await state()).total,0);
  const elapsed=performance.now()-start;
  assert.ok(elapsed<60000,host+' collaboration contract exceeded 60 seconds');
  console.log('PASS',host,'G18-01..05 G23-01..02',Math.round(elapsed),'ms');
}

const core=process.argv.includes('--core');
if(!core&&!process.argv.includes('--headless'))throw Error('Choose --core or --headless');
const executable=resolve(repoRoot,option('binary',core?
  process.env.FRAME_NATIVE_CORE_BRIDGE||'native/build/cpu/frame_core_bridge'+(process.platform==='win32'?'.exe':''):'Frame.exe'));
let native,web,adapter;
try {
  if(!core){
    const {launch,ready}=await import('../tools/browser.mjs');
    web=await launch({headless:true});
    await ready(web.page);
    const gpu=await web.page.evaluate(()=>[frameEngine.renderer.device.adapterInfo.vendor,
      frameEngine.renderer.device.adapterInfo.isFallbackAdapter,devicePixelRatio]);
    assert.ok(gpu[0]&&!gpu[1]&&gpu[2]===1);
    await exercise('PWA',async(name,args={})=>{
      const reply=await web.page.evaluate(async([n,a])=>{
        try{return {value:await frameAI.call(n,a)};}catch({code,message}){return {code,message};}
      },[name,args]);
      if(reply.code)throw Object.assign(Error(reply.message),{code:reply.code});
      return reply.value;
    });
  }
  native=await connectNativeBridge({executable,mode:core?'cpu-core':'desktop',
    onDiagnostic:s=>{if(s.includes('[DX12] Adapter:'))adapter=s;}});
  if(!core){
    assert.ok(adapter&&!/warp|software/i.test(adapter));
    const descriptors=await web.page.evaluate(()=>frameAI.listTools().filter(t=>t.name.startsWith('collab.')));
    const desktop=native.listTools().filter(t=>t.name.startsWith('collab.'));
    assert.deepEqual(desktop.map(t=>t.name).sort(),descriptors.map(t=>t.name).sort());
    for(const {name,description,inputSchema} of descriptors){
      const entry=desktop.find(t=>t.name===name);
      assert.equal(entry.description,description);
      assert.deepEqual(entry.inputSchema,inputSchema);
      assert.deepEqual((await native.request({op:'getSchema',tool:name})).inputSchema,inputSchema);
    }
    const source=await web.page.evaluate(async()=>(await frameAI.call('diagnostics.frame')).coreSourceId);
    assert.ok(source);
    assert.equal((await native.call('diagnostics.frame')).coreSourceId,source);
  }
  for(const params of [{},{tool:''},{name:''}]){
    const missing=await native.request({op:'call',...params});
    assert.equal(missing.ok,false);
    assert.equal(missing.message,"Missing string field 'tool'");
    assert.equal(missing.code,undefined);
  }
  await exercise(core?'C++':'EXE',native.call);
} finally {
  const exit=await native?.close();
  await web?.close();
  if(exit){assert.equal(exit.code,0);assert.ok(!exit.protocolError&&(core||exit.quitAcknowledged));}
}
