import {commandSessionSource,uiHistorySource} from './command-session-fixture.mjs';
import {isMainModule, runCPUSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import {checkCollaborationClaims,checkOwnerActivity,checkUnknownCommand} from './collaboration-inputs.mjs';
import assert from "node:assert/strict";
import {webcrypto, createHash} from "node:crypto";
import {readFile, writeFile, mkdir} from "node:fs/promises";
import {keySource, H as nativeCodec, codecSource} from "./hash-codec-fixture.mjs";
import {extractBetween, extractFunction, extractStatement, extractScript, extractValue, hasCode, findCode, countCode, extractEntry} from "./source-extract.mjs";
import {html, fragment, authorRuntime, createSessionFields} from "./scene-data-runtime.mjs";
import {checkDataWriteRoute} from "./author-field-routes.mjs";
import vm from "node:vm";
import {sceneDataStartupDiagnostics, sceneDataStartupStatus} from "./scene-control-ai-browser.mjs";
import {Worker as NodeWorker} from "node:worker_threads";
import {performance as _imp1_performance} from "node:perf_hooks";
import fs from "node:fs";

import {sceneCommandPlan} from './scene-command-plan.mjs';
import {loadActualBrowserFrameWasmCore, freshBrowserCore} from './wasm-browser-core.mjs';

// AI collaboration
const {collaborationChecks} = await (async () => {
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const aiSource=extractFunction(html,'initializeFrameAI');
const fragment=(a,b='\n',src=aiSource)=>b==='\n'?extractStatement(src,a):extractBetween(src,a,b);
const A='a'.repeat(32),B='b'.repeat(32),C='c'.repeat(32);
const deferred=()=>{let resolve;return {promise:new Promise(r=>resolve=r),resolve:()=>resolve()};};
async function waitForAdmission(editor,session,requestId){
 const deadline=performance.now()+1500;
 for(;;){
  try{
   const receipt=await editor.call('collab.request',{session,requestId});
   assert.equal(receipt.state,'pending');
   return receipt;
  }catch(error){
   if(error.code!=='NOT_FOUND'||performance.now()>=deadline)throw error;
  }
  await new Promise(resolve=>setImmediate(resolve));
 }
}
async function environment(){
 const commandCore=await freshBrowserCore();
 const hooks={time:1000,wait:null,effects:0};
 const code=`
 const nodes=[{id:'a',nativeHash:input.A,parent:null},{id:'b',nativeHash:input.B,parent:'a'},{id:'c',nativeHash:input.C,parent:null}],tools=new Map(),copy=structuredClone;
 const FrameAuthorData={documentToken:'document-1',epoch:'epoch-1',generation:0,ready:true};
 let frameBatchContext=null,tail=Promise.resolve(),sequence=0,nativeIOBusy=false,undoBusy=false,frameUITransaction=0,numericSession=null,treeGesture=null;
 const frameHostLeases=new Map(),frameApplySessionEvictions=()=>{},syncHostReservations=()=>{},frameTrimHistory=()=>{},frameRefreshProperties=()=>{},reportUndo=()=>{};
 const frameSessionHistory=(op,opts)=>FrameWasmCore.editorSessionHistory(FrameWasmCore.editorSession(),op,opts);
 const api={ready:Promise.resolve(),transforming:false},scene={},heldPointers=new Set(),boxDrag=null,drag=null,window={dispatchEvent(){}},CustomEvent=class{},docs={get:()=>({version:'doc:0'})};
 const settle=async()=>{},settleDocument=settle,anyParams={type:'object',properties:{},additionalProperties:true};
 ${fragment('let documentationWindow=null;', 'async function settleDocument')}
 ${commandSessionSource(html,`
    'scene.update':async a=>{
      if(hooks.wait)await hooks.wait;
      const n=nodes.find(n=>n.nativeHash===a.id);
      if(!n)fail('NOT_FOUND','Missing fixture owner');
      if(a.name==='fail')fail('FIXTURE','fixture failure');
      hooks.effects++;
      if(a.name==='large')return 'x'.repeat(600000);
      n.name=a.name;FrameAuthorData.generation++;return {hash:n.nativeHash,name:n.name};
    },
    'scene.new':()=>{FrameAuthorData.documentToken='document-'+crypto.randomUUID();FrameAuthorData.epoch=crypto.randomUUID();FrameAuthorData.generation=0;return {new:true};}
 `,'()=>hooks.time')}
 return {call,nodes,data:FrameAuthorData,block:v=>nativeIOBusy=v,descriptor:tools.get('collab.run'),hints:collaboration.wrap('scene.hints',false,()=>{})};
 `;
 return {...new Function('input','hooks','crypto','FrameWasmCore','FrameValue',code)({A,B,C},hooks,webcrypto,commandCore,nativeCodec.values),hooks};
}

async function collaborationChecks(){
 const checks=[];
 async function check(name,fn,budgetMs=2000){const start=performance.now();try{await fn();const elapsedMs=performance.now()-start;assert.ok(elapsedMs<budgetMs,`${elapsedMs} >= ${budgetMs}`);checks.push({name,pass:true,elapsedMs,budgetMs});}catch(error){checks.push({name,pass:false,error:error.stack});}}
 const join=async(e,name='Chat',ttlSeconds=1800)=>(await e.call('collab.join',{name,ttlSeconds})).participant.id;
 const run=(e,session,id,name='scene.update',args={id:A,name:id},extra={})=>e.call('collab.run',{session,requestId:id,name,args,...extra});

 await check('Session receives local mesh bounds once, follows edited poses and retires deleted slots',async()=>{
  const core=await freshBrowserCore(), h=core.editorSession(), bodies=[], updates=[];
  const wasm={...core, editorSessionHost(h,op,opts,fv) {
    if(op===10) bodies.push(opts);
    return core.editorSessionHost(h,op,opts,fv);
  },editorSessionMeshMeta(h,op,packets){
    if(op===0)updates.push(...packets);
    return core.editorSessionMeshMeta(h,op,packets);
  }};
  const scene={records:new Map(),meshes:[]}, nodes=[A,B].map(nativeHash=>({nativeHash,type:'mesh',tags:[]}));
  const records=new Map(nodes.map(n=>[n.nativeHash,{hash:n.nativeHash}]));
  const origin=[10_000_000.125,-124,564];
  const m={hashId:A,vertexCount:3,triangleCount:1,localOrigin:origin,
   localBoundsMin:[-5,-3,1],localBoundsMax:[6,8,7],boundsMin:[10000001,123,11],boundsMax:[10000007,141,17]};
  scene.meshes=[{hashId:A,frameSourceHidden:true},m,{...m,localOrigin:null,hashId:B}];
  const make=Function('FrameWasmCore','FrameValue','scene','nodes','records',`
   const framePolygonCreaseAngle=()=>44, importedUV=m=>m.uvSource||m.replicaSource?.uvSource;
   const ${extractBetween(aiSource,'meshOf=',';')};
   const replicaPublicationIndex=()=>({meshes:Map.groupBy(scene.meshes,m=>m.hashId)});
   const poseObjects=()=>null, poseIndex=()=>records;
   ${extractFunction(html,'authoredPolygon')}
   ${extractFunction(html,'createFrameSessionBridge')}
   ${extractStatement(aiSource,'const HostMeshMetaFlags=')}
   return createFrameSessionBridge({
     commandCatalog:{},hostOps:{},nodeByRef:id=>nodes.find(n=>n.nativeHash===id),
     onApplyLocalTransforms:slots=>{for(const s of slots)records.get(s.guid).matrix=s.local;},
     ${extractBetween(aiSource,'getNodes: () => nodes,','getViewState: () => {')}
   })`);
  const session=make(wasm,nativeCodec.values,scene,nodes,records);
  const sync=(extra={})=>session.syncWebToSession(h,{entities:true,...extra});
  sync();assert.equal(bodies.length,1);assert.equal(updates.length,2);
  assert.deepEqual(updates[0].localOrigin,origin.map(x=>x*.001));
  assert.deepEqual(updates[0].localBounds,[-5,-3,1,6,8,7].map(x=>x*.001));
  assert.equal(updates[0].vertexCount,3);
  const first=bodies[0].entities[0].meshIndex;
  const command=core.editorSessionExec(h,0,{name:'transform.setLiveBatch',args:{items:[{id:A,position:[1029,336,533]}]}},nativeCodec.values);
  assert.equal(command.ok,true);
  await session.applyDocumentDirtyDiff(h,command.diff,command.postEffects,'transform.setLiveBatch');
  assert.deepEqual([...records.get(A).matrix].slice(9),[1029,336,533]);
  m.boundsMax=[50,30,17];m.boundsMin=[40,25,11];
  sync();assert.equal(bodies.length,1);assert.equal(updates.length,2);
  records.get(A).matrix=records.get(A).matrix.slice();
  sync();assert.equal(bodies.length,1);
  records.get(A).matrix=records.get(A).matrix.with(9,1.125);
  sync();assert.equal(bodies[1].entities.length,1);
  assert.equal(core.editorSessionHost(h,9,{flags:1,slots:[],domainMask:0},nativeCodec.values).slots.find(s=>s.guid===A).local[9],1.125);
  origin[0]+=.25;
  sync();assert.equal(updates.length,3);assert.equal(updates[2].localOrigin[0],origin[0]*.001);
  nodes.shift();scene.meshes=scene.meshes.slice(2);records.delete(A);
  sync({deferDeletes:true});session.flushDeferredDeletes(h);
  assert.deepEqual(bodies.at(-1).deletedGuids,[A]);
  nodes.push({type:'mesh',nativeHash:C,tags:[]});
  records.set(C,{hash:C});scene.meshes.push({...m,hashId:C});sync();
  assert.equal(bodies.at(-1).entities[0].meshIndex,first);
  assert.equal(updates.at(-1).meshIndex,first);
  assert.equal(core.editorSessionViews(h).entityCount,2);
  const copy=scene.meshes.at(-1);
  copy.uvSource={};nodes[1].tags.push({kind:'uv'});
  sync();assert.ok(updates.at(-1).flags & 2);
  nodes[1].tags.length=0;delete copy.uvSource;
  sync();assert.equal(updates.at(-1).flags & 2,0);
  copy.replicaSource={uvSource:{}};
  sync();assert.ok(updates.at(-1).flags & 2);
 });
 await check('FrameValue request bytes match the native command decoder and preserve dictionary order',async()=>{
  const input={'\u{10000}':-0,'\ue000':'op',a:[1,1.25,Number.MIN_VALUE]};
  const bytes=v=>nativeCodec.values.encode(['op',v,null,undefined],null,true);
  assert.deepEqual([...bytes(input)],[9,4,7,2,111,112,10,3,7,1,97,13,3,0,0,0,0,0,0,240,63,0,0,0,0,0,0,244,63,
   1,0,0,0,0,0,0,0,7,3,238,128,128,8,0,7,4,240,144,128,128,6,0,0,0,0,0,0,0,128,0,1]);
  assert.deepEqual(bytes({a:input.a,'\ue000':'op','\u{10000}':-0}),bytes(input));
  assert.notDeepEqual(bytes({...input,'\u{10000}':0}),bytes(input));
  assert.deepEqual(Object.keys(input),['\u{10000}','\ue000','a']);
  const cycle={};cycle.cycle=cycle;
  for(const bad of [cycle,{x:undefined},{x:Infinity},{x:[1,2,NaN]},{f:()=>{}},new Uint8Array()])assert.throws(()=>bytes(bad));
 });
 await check('G18 shared collab.run schema preserves coordination and strict optional preconditions',async()=>{
  const e=await environment(),a=await join(e),d=e.descriptor;
  const text={type:'string'};
  assert.equal(d.coordination,true);
  assert.deepEqual(d.inputSchema,{type:'object',additionalProperties:false,required:['session','requestId','name'],
   properties:{session:text,requestId:text,name:text,document:text,
    args:{type:'object',properties:{},additionalProperties:true},
    expected:{type:'object',properties:{epoch:text,revision:{type:'integer',minimum:0}},
     required:['epoch','revision'],additionalProperties:false}}});
  const good={session:a,requestId:'x',name:'scene.update',args:{id:A,name:'Changed'}};
  for(const bad of [{args:'{}'},{args:null},{args:[]},{expected:'{}'},{expected:{}},{document:null},{extra:1},{requestId:'\u3000'},
   {expected:{epoch:'x',revision:-1}},{expected:{epoch:'x',revision:2**53}}])
   await assert.rejects(e.call('collab.run',{...good,...bad}),{code:'INVALID_ARGUMENT'});
  assert.equal(e.hooks.effects,0);
  const pin={...good,requestId:'\u{1F4A1}'.repeat(129)};
  assert.equal((await e.call('collab.run',{...pin,document:''})).state,'complete');
  await assert.rejects(e.call('collab.run',pin),{code:'REQUEST_ID_REUSED'});
  assert.equal(e.hooks.effects,1);
 });
 await check('Command activity preserves distinct owners beyond 32 in request order',async()=>{
  const e=await environment(),a=await join(e);
  function* ids(){
   yield A; yield 'x'.repeat(4097);
   for(let i=0;i<30;i++)yield 'owner-'+i;
   yield 'last';
  }
  await e.hints({id:A,owner:B,ids:ids()});
  const activity=(await e.call('collab.events',{session:a})).events.filter(x=>x.name==='scene.hints');
  assert.deepEqual(activity.map(x=>x.type),['command.started','command.completed']);
  for(const event of activity)assert.deepEqual(event.targets,[A,B,'x'.repeat(4097),...Array.from({length:30},(_,i)=>'owner-'+i),'last']);
 });
 await check('Unknown commands and batch steps preserve distinct replayable failure codes',async()=>{
  const e=await environment();
  await checkUnknownCommand(e.call,await join(e));
 });
 await check('Owner resolution is observable after schema and reference validation',async()=>{
  const e=await environment();
  await checkOwnerActivity(e.call,await join(e),A);
  assert.equal(e.hooks.effects,3);
  assert.equal(e.nodes[0].name,'Last');
 });
 await check('Typed collaboration inputs reject malformed scopes and preserve long Unicode strings',async()=>{
  const e=await environment();
  await checkCollaborationClaims(e.call,await join(e));
 });
 await check('Advisory scopes overlap through ancestors and live reparenting; native writes stay unrestricted',async()=>{
  const e=await environment(),a=await join(e,'A'),b=await join(e,'B');const first=await e.call('collab.claim',{session:a,ids:[A],task:'Assembly'}),second=await e.call('collab.claim',{session:b,ids:[B]});assert.equal(second.advisory,true);assert.equal(second.overlapCount,1);
  await run(e,b,'free-write');assert.equal(e.nodes[0].name,'free-write');assert.equal((await e.call('collab.claims',{ids:[B]})).total,2);
  e.nodes[1].parent='c';assert.equal((await e.call('collab.claims',{ids:[B]})).total,1);assert.equal((await e.call('collab.claims',{ids:[A]})).total,1);
  await assert.rejects(e.call('collab.release',{session:b,claim:first.claim.id}),x=>x.code==='NOT_OWNER');await e.call('collab.release',{session:a});assert.equal((await e.call('collab.claims')).total,1);
 });
 await check('Invalid scopes and names reject before publishing notes; pagination has no participant cap',async()=>{
  const e=await environment();await assert.rejects(e.call('collab.join',{name:' '}));const a=await join(e);await assert.rejects(e.call('collab.claim',{session:a,ids:[A,'missing']}));assert.equal((await e.call('collab.claims')).total,0);
  for(let i=0;i<130;i++)await join(e,'Chat '+i);const first=await e.call('collab.participants',{limit:100}),last=await e.call('collab.participants',{offset:first.nextOffset});assert.equal(first.total,131);assert.equal(last.items.length,31);
 });
 await check('Heartbeat, idle expiry, leave and pending work cleanup use no background timer',async()=>{
  const e=await environment(),a=await join(e,'A',1);await e.call('collab.claim',{session:a,ids:[A]});e.hooks.time+=900;await e.call('collab.update',{session:a});e.hooks.time+=900;assert.equal((await e.call('collab.participants')).total,1);
  const gate=deferred();e.hooks.wait=gate.promise;const pending=run(e,a,'pending');await waitForAdmission(e,a,'pending');e.hooks.time+=3000;assert.equal((await e.call('collab.participants')).total,1);gate.resolve();await pending;e.hooks.time+=1001;assert.equal((await e.call('collab.participants')).total,0);assert.equal((await e.call('collab.claims')).total,0);await assert.rejects(run(e,a,'expired'),x=>x.code==='SESSION_EXPIRED');assert.equal((await e.call('collab.leave',{session:a})).left,false);
 });
 await check('In-flight duplicate requests share one execution; changed arguments cannot reuse an ID',async()=>{
  const e=await environment(),a=await join(e),gate=deferred();e.hooks.wait=gate.promise;const one=run(e,a,'same'),two=run(e,a,'same');const status=await waitForAdmission(e,a,'same');assert.equal(status.state,'pending');gate.resolve();const [x,y]=await Promise.all([one,two]);assert.deepEqual(x,y);assert.equal(e.hooks.effects,1);await run(e,a,'same');assert.equal(e.hooks.effects,1);
  await assert.rejects(run(e,a,'same','scene.update',{id:A,name:'different'}),x=>x.code==='REQUEST_ID_REUSED');
  await run(e,a,'same','scene.update',{name:'same',id:A});assert.equal(e.hooks.effects,1);
  await assert.rejects(run(e,a,'binary','scene.update',{id:A,name:new Date()}),x=>x.code==='INVALID_ARGUMENT');
 });
 await check('Status and coordination messages bypass native IO/FIFO, with resumable addressed event cursors',async()=>{
  const e=await environment(),a=await join(e,'A'),b=await join(e,'B'),c=await join(e,'C'),start=await e.call('collab.events');e.block(true);await e.call('collab.message',{session:a,to:b,text:'Please keep mounting holes'});await e.call('collab.update',{session:b,task:'Fasteners'});
  const toB=await e.call('collab.events',{session:b,stream:start.stream,after:start.cursor}),toC=await e.call('collab.events',{session:c,stream:start.stream,after:start.cursor});assert.ok(toB.events.some(e=>e.type==='message'));assert.ok(!toC.events.some(e=>e.type==='message'));assert.equal(toC.nextCursor,toB.nextCursor);e.block(false);
 });
 await check('Queued old-document work is fenced; receipts survive replacement and claims do not',async()=>{
  const e=await environment(),a=await join(e),gate=deferred();await e.call('collab.claim',{session:a,ids:[A]});e.hooks.wait=gate.promise;const busy=run(e,a,'busy');await waitForAdmission(e,a,'busy');const replace=e.call('scene.new'),stale=run(e,a,'stale');await waitForAdmission(e,a,'stale');gate.resolve();await busy;await replace;assert.equal((await stale).error.code,'CONFLICT');assert.equal(e.hooks.effects,1);assert.equal((await e.call('collab.claims')).total,0);assert.equal((await run(e,a,'busy')).state,'complete');
 });
 await check('Optional scene CAS rejects stale edits while independent unguarded work remains allowed',async()=>{
  const e=await environment(),a=await join(e),observed=(await e.call('collab.participants')).document;await e.call('scene.update',{id:C,name:'Other edit'});const stale=await run(e,a,'cas','scene.update',{id:A,name:'Stale'},{document:observed.id,expected:{epoch:observed.epoch,revision:observed.revision}});assert.equal(stale.error.code,'CONFLICT');assert.equal(e.nodes[0].name,undefined);assert.equal((await run(e,a,'allowed')).state,'complete');
 });
 await check('G18/G23 malformed CAS, failed receipt, replacement and ID retention across 513 newer requests',async()=>{
  const e=await environment(),a=await join(e,'A'),b=await join(e,'B');
  const state=()=>e.call('collab.participants');
  const events=async({stream,cursor})=>{
   const page=await e.call('collab.events',{stream,after:cursor,session:b});
   assert.ok(!page.reset&&!page.truncated&&!page.hasMore);
   assert.equal(page.nextCursor,cursor+page.events.length);
   return page.events;
  };
  const first=await state(),{epoch,revision}=first.document;
  const edit={session:a,requestId:'write',name:'scene.update',args:{id:A,name:'Saved'},expected:{epoch,revision}};
  await assert.rejects(e.call('collab.run',{...edit,expected:{epoch,revision,extra:true}}),{code:'INVALID_ARGUMENT'});
  assert.deepEqual(await events(first),[]);
  const done=await e.call('collab.run',edit);
  assert.equal(done.state,'complete');
  assert.deepEqual((await events(first)).map(x=>x.type),
   ['request.queued','command.started','scene.observed','command.completed','request.complete']);
  const before=await state(),stale={...edit,session:b};
  const failed=await e.call('collab.run',stale);
  assert.equal(failed.state,'failed');assert.equal(failed.error.code,'CONFLICT');
  assert.deepEqual(await e.call('collab.run',stale),failed);
  assert.deepEqual((await events(before)).map(x=>x.type),['request.queued','request.failed']);
  assert.equal(e.hooks.effects,1);
  await e.call('collab.claim',{session:b,ids:['scene']});
  const marker=await state(),opened=await run(e,b,'new','scene.new',{});
  const log=await events(marker);
  assert.deepEqual(log.map(x=>x.type),['request.queued','command.started','document.changed','command.completed','request.complete']);
  assert.equal(log[2].releasedClaims,1);assert.equal(log[2].document,opened.finalDocument);
  for(let i=0;i<513;i++)await run(e,a,'fill-'+i);
  const replay=await e.call('collab.run',edit);
  assert.equal(replay.resultAvailable,true);assert.equal(replay.document,first.document.id);
  assert.equal(e.hooks.effects,514);
 },4000);
 await check('Attributed batches keep native FIFO and partial receipts; coordination nesting rejects before mutation',async()=>{
  const e=await environment(),a=await join(e),commands=[{name:'scene.update',args:{id:A,name:'one'}},{name:'scene.update',args:{id:A,name:'fail'}},{name:'scene.update',args:{id:A,name:'skipped'}}];const receipt=await run(e,a,'batch','api.batch',{commands});assert.equal(receipt.state,'complete');assert.equal(receipt.result.ok,false);assert.equal(receipt.result.completed,1);assert.equal(e.nodes[0].name,'one');await run(e,a,'batch','api.batch',{commands});assert.equal(e.hooks.effects,1);
  const bad=await run(e,a,'nest','api.batch',{commands:[{name:'scene.update',args:{id:A,name:'bad'}},{name:'collab.participants'}]});assert.equal(bad.state,'failed');assert.equal(e.hooks.effects,1);const log=await e.call('collab.events');assert.ok(log.events.some(x=>x.type==='command.completed'&&x.name==='scene.update'&&x.session===a&&x.requestId==='batch'));
 });
 await check('Intentional replacement within a batch advances only that request document fence',async()=>{
  const e=await environment(),a=await join(e);const r=await run(e,a,'replace-batch','api.batch',{commands:[{name:'scene.new'},{name:'scene.update',args:{id:A,name:'new document'}}]});assert.equal(r.result.completed,2);assert.notEqual(r.document,r.finalDocument);assert.equal(e.nodes[0].name,'new document');
 });
 await check('Leaving fences queued commands without claiming rollback of admitted work',async()=>{
  const e=await environment(),a=await join(e),b=await join(e),gate=deferred();e.hooks.wait=gate.promise;const active=run(e,b,'hold');await waitForAdmission(e,b,'hold');const queued=run(e,a,'queued');await waitForAdmission(e,a,'queued');await e.call('collab.leave',{session:a});gate.resolve();await active;assert.equal((await queued).error.code,'SESSION_EXPIRED');assert.equal(e.hooks.effects,1);
 });
 await check('Large and evicted results retain ID tombstones and never execute again',async()=>{
  const e=await environment(),a=await join(e);
  const large=await run(e,a,'large','scene.update',{id:A,name:'large'});
  assert.equal(large.result.length,600000);
  assert.equal((await run(e,a,'large','scene.update',{id:A,name:'large'})).resultAvailable,true);
  for(let i=0;i<130;i++)await run(e,a,'small-'+i);
  assert.equal((await run(e,a,'large','scene.update',{id:A,name:'large'})).resultAvailable,true);
  for(let i=0;i<8;i++)await run(e,a,'heavy-'+i,'scene.update',{id:A,name:'large'});
  const old=await run(e,a,'large','scene.update',{id:A,name:'large'});
  assert.equal(old.state,'complete');assert.equal(old.resultAvailable,false);assert.equal(e.hooks.effects,139);
  assert.equal((await e.call('collab.request',{session:a,requestId:'heavy-7',includeResult:false})).resultAvailable,true);
 },4000);
 await check('Event history explicitly reports gaps and reload cursors; no silent loss',async()=>{
  const e=await environment(),a=await join(e);
  for(let i=0;i<2050;i++)await e.call('collab.message',{session:a,text:'message '+i});
  const full=await e.call('collab.events',{after:0,limit:10000});
  assert.equal(full.truncated,false);assert.equal(full.events.length,2051);
  for(let i=0;i<20;i++)await e.call('collab.message',{session:a,text:'x'.repeat(180000)});
  const events=await e.call('collab.events',{after:0,limit:3});
  assert.equal(events.truncated,true);assert.equal(events.events.length,3);assert.equal(events.hasMore,true);
  const reset=await e.call('collab.events',{stream:'another-page',after:9000});
  assert.equal(reset.reset,true);assert.ok(reset.nextCursor>0);
 });
 return {pass:checks.every(c=>c.pass),checks,sourceSHA256:createHash('sha256').update(html).digest('hex'),scope:'Actual coordination factory, registry, request admission and FIFO; native scene handlers are fixtures. No browser/GPU qualification.'};
}
  return {collaborationChecks};
})();
export {collaborationChecks};

// Creation sanity
export async function creationSanityCPUChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];
 const check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
  const kernelSource=extractScript(html,'frame-spline-kernel');
  const K=Function('return ('+kernelSource+')')()();
  // Reference flank handles from the last working catalogue before the text fitter was removed.
  const flanks={GT2:[.170912322608,.137184018241,-.066731016709],GT3:[.291404400392,.202727689542,-.085288995661],GT5:[.549893187533,.399630604923,-.185752152822],H3M:[.327103268490,.220075309013,-.080043011169],H5M:[.603756502856,.392293008188,-.142576267574]};
  for(const [profile,expected] of Object.entries(flanks))check(profile+' pulley retains its fitted tooth flank',()=>{
   const cage=frameWasm.splinePrimitive('pulley',{profile,teeth:20},true).data,edge=Object.values(cage.segments)[0];
   const actual=[edge.ha[1],edge.hb[0],edge.hb[1]];
   assert.ok(edge.soft&&actual.every((value,i)=>Math.abs(value-expected[i])<1e-9),profile);
  });
  const FM=Function('FrameWasmCore','return ('+extractValue(html,'const FM=')+')')(globalThis.frameWasm);
  const functions=extractBetween(html,'function splinePlacement(','function splinePlanePoint(');
  const make=view=>Function('FM','frameViewKind','activeView','FrameWasmCore',functions+';return {initialize:initializeSplineCreation};')(FM,x=>x,view,globalThis.frameWasm);
  const expected=[FM.unpack([1,0,0,0,0,1,0,-1,0,0,0,0]),FM.unpack([1,0,0,0,0,1,0,-1,0,0,0,0]),FM.I(),FM.unpack([0,0,-1,0,1,0,1,0,0,0,0,0])];
  for(const view of [0,1,2,3])check('View '+view+' keeps authored geometry plane and neutral origin',()=>{
   const api=make(view),n={};api.initialize(n);const frame=FM.unpack(n.creationFrame),pivot=FM.unpack(n.creationPivot),axis=FM.mul(frame,pivot);
   assert.deepEqual(Array.from(frame),Array.from(expected[view]));assert.deepEqual(Array.from(axis.slice(12,15)),[0,0,0]);
   assert.deepEqual(FM.euler(axis),view===0?[0,0,0]:FM.euler(expected[view]));
   for(const p of [[0,0,0],[30,-50,7],[-12,40,0]])assert.deepEqual(FM.point(frame,p),FM.point(expected[view],p));
   const moved=FM.mul(FM.translation([12,23,34]),frame);assert.deepEqual(Array.from(FM.mul(moved,pivot).slice(12,15)),[12,23,34]);
   const turned=FM.mul(FM.rotation([1,0,0],.3),frame);assert.ok(Math.abs(FM.euler(FM.mul(turned,pivot))[0]-(view===0?.3:FM.euler(FM.mul(FM.rotation([1,0,0],.3),expected[view]))[0]))<1e-9);
  });
  for(const type of ['spline','square','circle','polyhedron','text','helix','gear','pulley','cube','cylinder','tube','sphere','capsule','nut','washer','bolt'])check(type+' uses the authored local origin, including asymmetric parameters',()=>assert.deepEqual(K.primitivePivot(type,{text:'Hg\nH',sides:5,'start diameter':24,pitch:12,turns:2.5}),[0,0,0]));
  const bounds=data=>{const p=Object.values(data.vertices);return {min:[0,1,2].map(k=>Math.min(...p.map(v=>v[k]))),max:[0,1,2].map(k=>Math.max(...p.map(v=>v[k])))};};
  const close=(a,b)=>assert.ok(a.every((v,k)=>Math.abs(v-b[k])<1e-9),JSON.stringify({actual:a,expected:b}));
  const anchored=[
   ['square',{'side 1':100,'side 2':100},[0,0,0],[100,100,0]],
   ['square',{'side 1':37.25,'side 2':12.5},[0,0,0],[37.25,12.5,0]],
   ['square',{'side 1':0,'side 2':19},[0,0,0],[0,19,0]],
   ['cube',{'size x':100,'size y':100,'size z':100},[0,0,0],[100,100,100]],
   ['cube',{'size x':37.25,'size y':12.5,'size z':19},[0,0,0],[37.25,12.5,19]],
   ['cube',{'size x':0,'size y':12.5,'size z':19},[0,0,0],[0,12.5,19]],
   ...['cylinder','tube'].flatMap(type=>[100,37.25,0].map(height=>[type,{diameter:42.5,'outer diameter':42.5,'inner diameter':17.5,height,'angle approximation':17},[-21.25,0,-21.25],[21.25,height,21.25]]))
  ];
  for(const [type,params,min,max]of anchored)check(type+' dimensions '+JSON.stringify(params)+' retain the corner/bottom origin',()=>{
   const data=frameWasm.splinePrimitive(type,params,true).data,b=bounds(data);close(b.min,min);close(b.max,max);assert.deepEqual(K.primitivePivot(type,params),[0,0,0]);
   if(type==='square'||type==='cube')assert.ok(Object.values(data.vertices).some(p=>p.every(v=>v===0)));
   else {const bottom=Object.values(data.vertices).filter(p=>p[1]===0);assert.ok(bottom.length>=4);close([0,1,2].map(k=>bottom.reduce((n,p)=>n+p[k],0)/bottom.length),[0,0,0]);}
  });
  // Compare authored geometry with the same core's unmounted cage.
  const centered=(type,params)=>frameWasm.splinePrimitive(type,params,false).data;
  for(const [type,params,min,max]of anchored)check(type+' mounting preserves exact cage topology and cubic shape '+JSON.stringify(params),()=>{
   const current=frameWasm.splinePrimitive(type,params,true).data,old=centered(type,params),offset=type==='square'||type==='cube'?max.map(v=>v/2):[0,max[1]/2,0];
   assert.deepEqual(current.segments,old.segments);assert.deepEqual(current.sequences,old.sequences);assert.deepEqual(current.approximation,old.approximation);
   for(const id of Object.keys(old.vertices))close(current.vertices[id],old.vertices[id].map((v,k)=>v+offset[k]));
   for(const id of Object.keys(old.segments))for(const t of [0,.125,.5,.875,1])close(K.cubicPoint(K.segmentPoints(current,id),t),K.cubicPoint(K.segmentPoints(old,id),t).map((v,k)=>v+offset[k]));
   if(offset.some(v=>v>0)){const before=bounds(old);assert.ok(before.min.some((v,k)=>Math.abs(v-min[k])>1e-9),'Pre-fix geometry must fail the mounting oracle');}
  });
  check('Other primitive families keep their exact authored cages',()=>{for(const [type,params]of [['circle',{diameter:100}],['polyhedron',{faces:5,diameter:100}],['sphere',{diameter:100}],['capsule',{diameter:100,'cylinder height':100,'total height':200}],['helix',{'start diameter':30,'end diameter':50,pitch:12,turns:2.5}]])assert.deepEqual(frameWasm.splinePrimitive(type,params,true).data,centered(type,params));});
  const definitionSource=extractBetween(html,'const approximation =','const generatorTypes');
  const {definitions,defaults}=Function('boltLabels',definitionSource+'\n'+extractStatement(html,'const defaults = (type,')+
   ';return {definitions,defaults};')(globalThis.frameWasm.hardwareCatalogue().boltLabels);
  const types=['spline','square','circle','polyhedron','text','helix','gear','pulley','spline_patch','extrude','sweep','lathe','boolean','cube','cylinder','tube','sphere','capsule','nut','washer','bolt','render','instance','cloner','symmetry','target'];
  const lifeSource=extractBetween(html,'function shape(n){','const isEditing=');
  const life=Function('supported','special','defaults','definitions','bakedHashes',lifeSource+';return {shape,restore};')(new Set(types),new Set(),defaults,definitions,new Set());
  for(const [type,params]of anchored.slice(0,2).concat(anchored.slice(3,5),anchored.slice(6,8),anchored.slice(9,11)))check(type+' single origin contract survives native typed serialization',()=>{
   const accepted=Object.fromEntries(Object.entries(params).filter(([key])=>Object.hasOwn(definitions[type][2],key))),shape=life.shape({type,params:accepted}),bytes=frameWasm.encodeSplineShape(shape),decoded=frameWasm.decodeSplineShape(bytes.slice()),n={};life.restore(n,decoded);assert.deepEqual(frameWasm.splinePrimitive(type,n.params,true).data,frameWasm.splinePrimitive(type,params,true).data);assert.deepEqual(Array.from(frameWasm.encodeSplineShape(life.shape(n))),Array.from(bytes));assert.deepEqual(Object.keys(shape).sort(),['params','type']);
  });
  for(const [family,size,length] of [['DIN 912','M20',30],['DIN 912','M6',75],['ISO 7380-1','M6',30]])
   check(family+' '+size+' keeps its family and exact typed bytes on reopen',()=>{
    const params={...defaults('bolt'),type:family,size,length};
    const bytes=frameWasm.encodeSplineShape(life.shape({type:'bolt',params})),decoded=frameWasm.decodeSplineShape(bytes.slice()),n={};
    assert.equal(Object.hasOwn(decoded.params,'type'),family!=='DIN 912');
    life.restore(n,decoded);
    assert.deepEqual(n.params,params);
    assert.deepEqual(frameWasm.encodeSplineShape(life.shape(n)),bytes);
   });
  check('Primitive codec safely ignores trailing future SPL1 bytes without mutating params',()=>{for(const type of ['square','cube','cylinder','tube','circle']){const bytes=frameWasm.encodeSplineShape({type,params:{}}),base=frameWasm.decodeSplineShape(bytes.slice());for(const suffix of [[0],[1],[2],[1,1]])assert.deepEqual(frameWasm.decodeSplineShape(Uint8Array.from([...bytes,...suffix])),base);}});
  check('Runtime has one primitive contract without an opt-in origin property',()=>assert.ok(!html.includes('mountingOrigin')));
  const anchorAt=performance.now();for(let i=0;i<2000;i++){const [type,params]=anchored[i%anchored.length];frameWasm.splinePrimitive(type,params,true).data;}const anchorMs=performance.now()-anchorAt;timings.push({name:'2000 complete anchored primitive cage builds',ms:anchorMs,budget:2000});check('Anchored primitive cage builds bounded latency',()=>assert.ok(anchorMs<2000));
  const pentagon=frameWasm.splinePrimitive('polyhedron',{faces:5,diameter:100},true).data,vertices=Object.values(pentagon.vertices),center=[0,1,2].map(k=>(Math.min(...vertices.map(p=>p[k]))+Math.max(...vertices.map(p=>p[k])))/2);
  check('Odd polygon exposes the original bounds-center offset',()=>assert.ok(Math.abs(center[1]-4.774575140626315)<1e-10));
  const pivotSource=extractBetween(html,'function createFrameNodeLookup(','let frameLoadNodeIndex=')+'\n'+extractFunction(html,'objectPivot');
  for(const type of ['polyhedron','cylinder','text','helix','lathe'])check('Actual native '+type+' pivot avoids measured-bounds drift and honors explicit edits',()=>{
   let saved,boundsReads=0;const pivot=Function('FM','nativeValue','nodes','FrameSpline','pluginViewport','objectWorld','nodeBounds',pivotSource+';return objectPivot;')(FM,()=>saved,[{nativeHash:'p',type,params:{}}],{K:()=>K},()=>null,()=>FM.I(),()=>{boundsReads++;return {center};});
   assert.deepEqual(Array.from(pivot('p').slice(12,15)),[0,0,0]);assert.equal(boundsReads,0);
   saved=FM.pack(FM.translation([12,23,34]));assert.deepEqual(Array.from(pivot('p').slice(12,15)),[12,23,34]);
  });
  check('Imported mesh and generator pivots retain measured behavior',()=>{for(const type of ['mesh','extrude','sweep','spline_patch','group'])assert.equal(K.primitivePivot(type,{}),null);});
  check('Native crease uniforms preserve strict polygon thresholds and route Patch seams independently',()=>{
   const creaseKernels=html.split('${PATCH_HARD_WGSL}').slice(1);
   assert.equal(creaseKernels.length,3);
   for(const kernel of creaseKernels)assert.match(kernel.split('`')[0],/\bclassifyEdgeCrease\(/);
   assert.match(html,/if\(creaseSettings\.y==2\.0\)\{return select\(0u,1u,patchHard\(u,v\)\);\}return select\(0u,1u,dot\(a\.xyz,select\(b\.xyz,-b\.xyz,reversed\)\)<creaseSettings\.x\);/);
   assert.ok(!html.includes('0.7193398')&&!html.includes('0.6946584'));
   assert.ok(html.includes('writeCreaseSettings(gpu,proxy)'));
   const write=Function('FrameWasmCore','frameDefaultCreaseAngle',extractFunction(html,'writeCreaseSettings')+';return writeCreaseSettings;')(globalThis.frameWasm,44);
   const payload=(policy,creaseAngle,patchHardEdges)=>{
    let words;
    const buffer={},gpu={device:{queue:{writeBuffer:(target,offset,values)=>{assert.equal(target,buffer);assert.equal(offset,0);words=values;}}}};
    write(gpu,{creaseSettings:buffer,creasePolicy:policy,creaseAngle,patchHardEdges});
    assert.equal(words.length,4);assert.equal(words[1],policy);
    return {cos:words[0],edges:new Uint32Array(words.buffer)[2]};
   };
   const defaultCos=Math.fround(Math.cos(44*Math.PI/180));
   assert.equal(payload(0,90).cos,defaultCos);
   assert.equal(payload(1,NaN).cos,defaultCos);
   assert.equal(payload(1,-1).cos,1);
   assert.equal(payload(1,181).cos,-1);
   for(const angle of [40,44,50,90]){
    const {cos,edges}=payload(1,angle);
    assert.equal(cos,angle===90?0:Math.fround(Math.cos(angle*Math.PI/180)));
    assert.equal(edges,0);
    for(const degrees of [angle-1,angle,angle+1])assert.equal(Math.fround(Math.cos(degrees*Math.PI/180))<cos,degrees>angle);
   }
   // Feed the same Float32 face geometry and angle to the browser threshold and the shared CPU kernel.
   for (const [fold, ...near] of [[0], [44, 43.999996, 44.000004], [90, 89.99999999999999, 90.00000000000001], [180]]) {
    const rad = fold * Math.PI / 180;
    const y = Math.fround(fold === 90 ? 0 : -2 * Math.cos(rad));
    const z = Math.fround(fold === 180 ? 0 : 2 * Math.sin(rad));
    const vertices = new Float32Array([0,0,0, 1,0,0, 0,1,0, 0,y,z]), indices = new Uint32Array([0,1,2, 1,0,3]);
    const dot = Math.fround(-y / Math.hypot(y, z));
    for (const angle of [fold, ...near]) {
     const hard = dot < payload(1, angle).cos;
     assert.equal(hard, fold > angle);
     const r = globalThis.frameWasm.polygonKernel({op: 'creaseNormals', vertices, indices, angle});
     assert.equal(r.creaseCos, payload(1, angle).cos);
     assert.equal(r.vertexCount, hard ? 6 : 4, 'Crease Angle ' + angle + ' on ' + fold + ' degree fold');
    }
   }
   assert.deepEqual(payload(2,44,Uint32Array.of(0,1,2,3)),{cos:0,edges:2});
  });
  check('Boolean worker uses unified C++23 WASM kernel and strict 44-degree polygon crease threshold',()=>{
   const bw=extractScript(html,'frame-boolean-worker');
   assert.ok(bw.includes('frame_wasm_boolean_begin')&&bw.includes('frame_wasm_boolean_finish')&&bw.includes('frame_wasm_boolean_planar'));
   assert.ok(html.includes('frame_wasm_poly_crease_normals'));
  });
  for(const degrees of [43,43.9,44.1,45,46,47])check('Actual WASM crease normal aliases at '+degrees+' degrees',()=>{
   const rad=degrees*Math.PI/180,r=globalThis.frameWasm.polygonKernel({op:'creaseNormals',vertices:new Float32Array([0,-30,0,0,30,0,-60,0,0,60*Math.cos(rad),0,60*Math.sin(rad)]),indices:new Uint32Array([0,1,2,1,0,3])});
   assert.equal(r.positions.length/3,degrees>44?6:4);assert.equal(r.creaseCos,Math.fround(Math.cos(44*Math.PI/180)));assert.equal(r.indices.length,6);
  });
  const at=performance.now();for(let i=0;i<100000;i++){K.primitivePivot('polyhedron',{});const n={};make(i%4).initialize(n);}const ms=performance.now()-at;timings.push({name:'100000 complete placement+origin calculations',ms,budget:2000});check('Placement calculation bounded latency',()=>assert.ok(ms<2000));
  return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}

// Scene create name
const {sceneCreateNameCPUChecks} = (() => {
  // Execute the actual API schema/validator, handler, native factory, defaults and catalogue. Only
// unrelated editor/rendering ownership is inert; no replacement naming algorithm.
function harness(html){
 const kernel=Function('return ('+extractScript(html,'frame-spline-kernel')+')')()();
 const ai=extractFunction(html,'initializeFrameAI');
 const definitionSource=extractStatement(html,'const boltLabels =')+'\n'+extractBetween(html,'const approximation =','const generatorTypes')+'\n'+extractStatement(html,'const defaults = (type,');
 const factorySource=extractBetween(html,'function hardwareName(','function snapshot()');
 const parameterSource=extractBetween(ai,'function pluginParameters(','FrameAuthorData.attach(');
 const handlerSource=extractStatement(ai,'const runSceneCreate =');
 const schemaSource=extractStatement(ai,'const fail = (code, message) =>')+'\n'+extractStatement(ai,'const commandCatalog=');
 const code=`${definitionSource}
 let handler,inputSchema,nodes=[],serial=0,selected,focusId,anchorId,selectedTag;const selectedTags=new Set();
 const FramePlugins={ensureType:async()=>{},owner:()=>null,dispatch:()=>{},parameterPatch:(_n,params)=>({...params})},FrameParameters=authorRuntime({definitions,FramePlugins}).FrameParameters;
 const FrameSpline={supported:['nut','bolt','washer','cube'],generators:new Set(),dependencyValid:()=>true,K:()=>kernel};
 const refs=()=>[],resolve=()=>null;
 const setViewerMode=()=>{},commit=fn=>fn(),isSplineObject=()=>false,settle=async()=>{},choose=async()=>{},describe=n=>structuredClone(n);
 ${extractFunction(ai,'describesBranch')}
 const inspectSceneObjects=list=>list.map(describe);
 ${schemaSource}

 ${parameterSource}\n${factorySource}\n${extractFunction(html,'createOwner')}\n${extractFunction(html,'applyHierarchy')}
 const frameLookupNode=()=>undefined,frameNodeByHash=h=>nodes.find(n=>n.nativeHash===h);
 ${extractFunction(html,'frameGroupJournal')}\n${extractFunction(html,'frameProjectOwners')}
 ${handlerSource}
 return {call:async a=>{const [op,,schema]=commandCatalog['scene.create'];globalThis.frameWasm.commandAdmission(op,schema,a);return runSceneCreate(plan.create(a));},ui:type=>structuredClone(create(type)),reset:()=>{nodes=[];},count:()=>nodes.length};`;
 return Function('kernel','FrameHash','FrameFields','authorRuntime','plan',code)(kernel,nativeCodec,authorRuntime().FrameFields,authorRuntime,sceneCommandPlan(globalThis.frameWasm));
}

async function sceneCreateNameCPUChecks(){
 globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];
 const check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const h=harness(html),cases=[
   {type:'nut',params:{type:'high',size:'M10'},label:'Nut',auto:'high M10'},
   {type:'washer',params:{type:'DIN 9021',size:'M10'},label:'Washer',auto:'DIN 9021 M10'},
   {type:'bolt',params:{type:'DIN 912',size:'M10',length:40},label:'Bolt',auto:'DIN 912 M10*40'},
   {type:'tree',params:{type:'poplar'},label:'Tree',auto:'Poplar'},
   {type:'group',params:{},label:'Group',auto:'Group'},
   {type:'cube',params:{'size x':17},label:'Cube',auto:'Cube'}
  ];
  for(const c of cases){
   for(const name of [c.label,'Custom name','', ' гайка 🔩 ']){
    const n=await h.call({type:c.type,name,params:c.params});
    check(c.type+' preserves exact explicit name '+JSON.stringify(name),()=>{assert.equal(n.name,name);for(const [key,value]of Object.entries(c.params))assert.equal(n.params[key],value);});
   }
   const n=await h.call({type:c.type,params:c.params});check(c.type+' omitted name follows final parameters',()=>assert.equal(n.name,c.auto));
  }
  for(const [type,expected]of [['nut','regular M6'],['washer','DIN 125 M6'],['bolt','DIN 912 M6*20'],['tree','Oak']])check('Native UI '+type+' default name is unchanged',()=>assert.equal(h.ui(type).name,expected));
  for(const params of [{size:'M20',length:30},{size:'M6',length:75},{type:'ISO 7380-1',size:'M6',length:30}]){
   const made=await h.call({type:'bolt',params});
   const family=params.type||'DIN 912';
   check('Create resolves '+family+' before size and length admission',()=>{
    assert.equal(made.params.type,family);
    assert.equal(made.name,family+' '+params.size+'*'+params.length);
   });
  }
  const before=h.count();await assert.rejects(h.call({type:'nut',name:'Nut',params:{type:'high',size:'M999'}}),/not listed/);check('Invalid hardware parameters reject before creation',()=>assert.equal(h.count(),before));
  const defaults=await h.call({type:'nut',name:'Nut'}),automatic=await h.call({type:'nut'});
  check('Explicit label without parameters overrides only the name',()=>{assert.equal(defaults.name,'Nut');assert.deepEqual(defaults.params,automatic.params);assert.equal(automatic.name,'regular M6');});
  const fullName='N'.repeat(4097),boundary=await h.call({type:'nut',name:fullName});
  check('A 4097-character name is preserved',()=>assert.equal(boundary.name,fullName));
  for(const [label,args]of [
   ['null name',{type:'nut',name:null}],['number name',{type:'nut',name:7}],['boolean name',{type:'nut',name:false}],
   ['object name',{type:'nut',name:{}}],['array name',{type:'nut',name:[]}],
   ['embedded NUL',{type:'nut',name:'A\0B'}],['unpaired surrogate',{type:'nut',name:'\ud800'}],
   ['unknown argument',{type:'nut',name:'Nut',unexpected:true}],['null parameters',{type:'nut',name:'Nut',params:null}],
   ['missing type',{name:'Nut'}],['unknown parameter',{type:'nut',name:'Nut',params:{unexpected:1}}],
   ['invalid family',{type:'nut',name:'Nut',params:{type:'unknown'}}],['invalid size type',{type:'nut',name:'Nut',params:{size:10}}]
  ]){
   const count=h.count();await assert.rejects(h.call(args),error=>error.code==='INVALID_ARGUMENT');
   check(label+' rejects before creation through the shipped schema/parameter validation',()=>assert.equal(h.count(),count));
  }
  const repeated=[];for(let i=0;i<3;i++)repeated.push(await h.call({type:'nut',name:'Nut',params:{type:'high',size:'M10'}}));
  check('Repeated explicit names remain exact on distinct metadata owners',()=>{assert.ok(repeated.every(n=>n.name==='Nut'));assert.equal(new Set(repeated.map(n=>n.id)).size,3);});
  for(const c of cases){
   const name = c.label;
   const plan = sceneCommandPlan(globalThis.frameWasm).create({type:c.type,name,params:c.params});
   check(c.type+' exact name is already bound by the shared command',()=>assert.equal(plan.name,name));
  }
  const at=performance.now();for(let i=0;i<2000;i++){h.reset();const n=await h.call({type:'nut',name:'Nut',params:{type:'high',size:'M10'}});assert.equal(n.name,'Nut');}const ms=performance.now()-at;
  timings.push({name:'2000 completed native create metadata transactions, rendering adapters inert',ms,budget:1500});check('Completed metadata transactions meet latency budget',()=>assert.ok(ms<1500));
  return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}
  return {sceneCreateNameCPUChecks};
})();
export {sceneCreateNameCPUChecks};

// Scene control data
const {sceneControlDataChecks,recordHost} = (() => {
  /** Native-runtime extraction tests. Browser, GPU, UI event delivery are not qualified. */

const aiSource=extractFunction(html,'initializeFrameAI');
const aiFragment=(a,b)=>b?extractBetween(aiSource,a,b):extractStatement(aiSource,a);
const H=c=>c.repeat(32),A=H('a'),B=H('b'),C=H('c'),R=H('1'),S=H('2'),U=H('3');
const plain=x=>JSON.parse(JSON.stringify(x));
const source=(id=R,text='// 😀 Привет\nthrow new Error("must stay inert");\nimport("data:text/javascript,not-run");')=>({id,revision:0,name:'Source',kind:'source',refs:[],payload:{language:'javascript',text}});
const envelope=records=>({version:1,revision:0,records});
const codec=new Function(fragment('function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+';return createFrameHashCodec();')();
const block=fragment('const FrameAuthorData=','const FrameDocumentation=');
function environment(wasm=globalThis.frameWasm){
 const sess=wasm.editorSession();
 wasm.editorSessionHistory(sess,8);
 wasm.editorSessionHistory(sess,0,{totalLimit:1024*1024*1024,uiLimit:256*1024*1024,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
 const body=`
 ${keySource}
 const frameChangedMaterials=new Set(),framePruneRemovedMaterials=()=>{},framePruneTextureCards=()=>{};
 const frameHostLeases=new Map(),frameHistoryPins=new Set();
 const frameRetainedUiBytes=()=>{let n=0;for(const l of frameHostLeases.values())if(l.kind===1)n+=l.uiBytes||0;return n;};
 const frameSessionHistory=(op,opts)=>{const r=FrameWasmCore.editorSessionHistory(input.sess,op,opts);for(const id of r.evicted||[])frameHostLeases.delete(id);return r;};
 let nodes=[{id:'n1',nativeHash:input.A,type:'group',name:'Same',visible:true,enabled:true,tags:[],params:{},parent:null},{id:'n2',nativeHash:input.B,type:'group',name:'Same',visible:true,enabled:true,tags:[],params:{},parent:null}];
 let rootWrites=0,settles=0,frameBatchContext=null,frameUITransaction=0,numericSession=null,frameBatchDepth=0,sceneFrameDirty=false;
 let selected=new Set(['n2']),focusId='n2',selectedTag=null,selectedTags=new Set(),anchorTag=null,activeMaterial=0,materialAnchor=0,selectedMaterials=new Set([0]),timelineFrame=0,timelineTotal=120;
 const frameCurves={},frameHistoryBudget={bytes:1024*1024*1024,uiBytes:256*1024*1024,uiSlot:192},FrameDocumentation={normalize:x=>x},materials=[],FramePluginRecords={bytes:()=>0,replacer:(k,v)=>v},FrameMorph={historyState:()=>null,sceneChannels:()=>new Map(),restoreEditor:()=>{},request:()=>{}},frameSerializeChannels=()=>[],frameSnapshotContent=v=>v,frameTrimHistory=()=>{},frameSyncMaterials=()=>{},render=()=>{},frameSyncEngineVisibility=()=>{};
 const FrameHash=input.codec,FrameValue=FrameHash.values,scene={records:new Map(),meshes:[]},poseRecordCache=null,FM={equal:()=>false,I:()=>[],unpack:x=>x},syncPoseWorld=()=>{};
 let frameChannels=new Map(),frameChannelSelection=[];const materialThumbnails=new Map(),frameRestoreChannels=()=>{},frameIsPLAPath=()=>false,frameGetTrack=()=>{},frameWriteAttribute=()=>{},frameTarget=()=>true,renderMaterials=()=>{},syncMaterial=()=>{},frameEvaluateAnimation=()=>{},frameRefreshAnimationUI=()=>{},definitions={},FramePlugins={dispatch:()=>{},owner:()=>null,referenceField:()=>false},$=()=>({dataset:{elementMode:'none'}});
 const window={frameEngine:{requestLibrary:()=>{},draw:()=>{}},dispatchEvent:()=>{}},CustomEvent=class {};
 ${block}
 ${fragment('function snapshot(){')}
 ${fragment('function checkpoint(before){')}
 ${fragment('function commit(action, refresh=true){')}
 ${extractFunction(html,'setMaterialRows')}
 ${fragment('function restore(value,heldAnimation=null){')}
 ${fragment('const frameTextureRemovalHistory=')}
 ${fragment('const frameHierarchySnapshots=')}
 ${fragment('async function frameApplyUiLease(')}
 ${uiHistorySource(html)}
 ${fragment('function nativeRecord(id,type,value){')}
 ${fragment('function poseIndex(){')}
 ${fragment('function nativePut(map,id,field,type,value){')}
 ${fragment('function installNativeRecords(','    function deformationRevision(')}
 const version='test',tools=new Map();let tail=Promise.resolve(),sequence=0,nativeIOBusy=false,undoBusy=false,treeGesture=null;const api={ready:Promise.resolve(),transforming:false},heldPointers=new Set(),boxDrag=null,drag=null,copy=v=>structuredClone(v);
 ${aiFragment('let documentationWindow=null;', 'async function settleDocument')}
 const settle=async()=>{settles++;};
 ${aiFragment('FrameAuthorData.attach(', 'const runFieldsList =')}
 FrameAuthorData.installed();
 const docs={get:()=>({version:'fixture:0'})};
 ${commandSessionSource(html)}
 return {FrameAuthorData,FrameFields,wasm:FrameWasmCore,call,tools,get nodes(){return nodes;},scene,installNativeRecords,frameUndoUI:back=>replayUiFixture(back),commit,snapshot,get undo(){return {length:frameSessionHistory(2).undoDepth};},get settles(){return settles;},block(v){nativeIOBusy=v;},restoreData(s){const value=FrameHash.openSnapshot(s);nodes.splice(0,nodes.length,...value.nodes);FrameAuthorData.reset();FrameAuthorData.setRoot(value.authorData);},setValue(owner,field,value){commit(()=>{nodes.find(n=>n.nativeHash===owner)[field]=value;},false);}};
 `;
 const globals=Object.create(globalThis,{frameWasm:{value:wasm}});
 return new Function('input','crypto','globalThis','FrameWasmCore',body)({A,B,codec,sess},webcrypto,globals,wasm);
}
async function sceneControlDataChecks(){
 globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
const results=[],timings=[];
async function check(name,fn,budgetMs=1000){const start=performance.now();try{await fn();const elapsedMs=performance.now()-start;assert.ok(elapsedMs<budgetMs,`${name}: ${elapsedMs} >= ${budgetMs}`);results.push({name,pass:true,elapsedMs,budgetMs});}catch(e){results.push({name,pass:false,error:e.stack,elapsedMs:performance.now()-start,budgetMs});}}
const e=environment(await freshBrowserCore()),D=e.FrameAuthorData,F=e.FrameFields,fields=createSessionFields({FrameFields:F,nodes:()=>e.nodes,wasm:e.wasm});
for (const operation of ['fields.write','authorData.replace']) {
  await check('B3-01 '+operation+' consumes the WASM verdict before commit and retains Redo on no-op',
    async () => checkDataWriteRoute(environment, await freshBrowserCore(), A, source(), operation));
}
const get=owner=>e.call('authorData.get',{owner}),put=async(owner,records)=>{const s=await get(owner);return e.call('authorData.replace',{owner,expected:{epoch:s.epoch,revision:s.data.revision},records});};
await check('Registry data-only reads bypass both settle calls; ordinary writes retain native settlement',async()=>{const n=e.settles;await get('scene');await e.call('fields.list',{owner:A});await e.call('authorData.inspect',{owner:A});assert.equal(e.settles,n);await put(A,[source()]);assert.equal(e.settles,n+2);assert.equal(e.undo.length,1);});
await check('Native source CAS, independent record revision, Unicode and no-op Undo',async()=>{const s=await get(A),count=e.undo.length;await e.call('authorData.replace',{owner:A,expected:{epoch:s.epoch,revision:s.data.revision},records:s.data.records});assert.equal(e.undo.length,count);assert.deepEqual(await get(A),s);const rows=plain(s.data.records);rows[0].payload.text+='\nconst literal="'+A+'";';rows[0].revision++;const v=await put(A,rows);assert.equal(v.data.revision,2);assert.equal(v.data.records[0].revision,1);await assert.rejects(e.call('authorData.replace',{owner:A,expected:{epoch:s.epoch,revision:s.data.revision},records:s.data.records}),x=>x.code==='CONFLICT');assert.equal(e.undo.length,count+1);});
await check('Invalid duplicate/revision/schema/binding/text reject before native mutation',async()=>{const before=await get(A),undo=e.undo.length;for(const records of [[source(),source()], [{...source(S),revision:1}], [{...source(),kind:'schema',payload:{format:'json-schema',definition:null}}], [{...source(),kind:'binding',payload:{target:0}}], [source(S,'bad\ud800')]])await assert.rejects(e.call('authorData.replace',{owner:A,expected:{epoch:before.epoch,revision:before.data.revision},records}));assert.deepEqual(await get(A),before);assert.equal(e.undo.length,undo);});
await check('Getters/toJSON/functions/prototype poison/sparse/cyclic input are not evaluated',async()=>{let calls=0;for(const bad of [{get owner(){calls++;return A;}},{owner:A,toJSON(){calls++;return {owner:A};}},Object.assign(Object.create({hidden:1}),{owner:A}),JSON.parse('{"owner":"'+A+'","__proto__":{}}')])await assert.rejects(e.call('authorData.get',bad));assert.equal(calls,0);const cycle={};cycle.self=cycle;assert.throws(()=>D.json(cycle));assert.throws(()=>D.json([,1]));assert.throws(()=>D.json({x:Infinity}));assert.throws(()=>D.json({x:()=>1}));assert.throws(()=>D.json(Object.defineProperty({},'x',{value:1})));});
await check('Fields share exact native hashes, validation, one transaction and conservative generation',async()=>{const read=await e.call('fields.read',{owner:A,field:'name'});assert.equal(read.unit,null);const sel=e.snapshot();await assert.rejects(e.call('fields.read',{owner:'Same',field:'name'}));const invalid=[{owner:A,field:'name',value:'changed',epoch:read.epoch,revision:read.revision},{owner:B,field:'visible',value:'bad',epoch:read.epoch,revision:read.revision}],undo=e.undo.length;await assert.rejects(e.call('fields.write',{writes:invalid}));assert.equal(e.nodes[0].name,'Same');assert.equal(e.undo.length,undo);const output=await e.call('fields.write',{writes:[invalid[0],{...invalid[1],value:false}]});assert.equal(e.undo.length,undo+1);assert.equal(output[0].value,'changed');assert.equal(output[1].value,false);assert.deepEqual(codec.openSnapshot(e.snapshot()).selection,codec.openSnapshot(sel).selection);});
await check('UI/native checkpoint A→B→A rejects old field CAS even when value repeats',async()=>{const old=fields.read(A,'name');e.setValue(A,'name','other');e.setValue(A,'name',old.value);assert.ok(fields.read(A,'name').revision>old.revision);assert.throws(()=>fields.write([{owner:A,field:'name',value:'stale',epoch:old.epoch,revision:old.revision}]),x=>x.code==='CONFLICT');});
await check('History restores persisted exact data but old epoch cannot become valid',async()=>{const before=e.snapshot(),old=await get(A);await put(A,[]);assert.equal((await get(A)).data.records.length,0);await e.frameUndoUI(true);assert.deepEqual((await get(A)).data,old.data);assert.notEqual((await get(A)).epoch,old.epoch);await assert.rejects(e.call('authorData.replace',{owner:A,expected:{epoch:old.epoch,revision:old.data.revision},records:[]}),x=>x.code==='CONFLICT');});
await check('Owner deletion keeps binding data unresolved, same name cannot retarget, restore exact owner',async()=>{await put('scene',[{id:S,revision:0,name:'Binding',kind:'binding',refs:[{kind:'field',owner:B,field:'visible'}],payload:{target:0}}]);const removed=e.nodes.pop();let status=(await e.call('authorData.inspect',{owner:'scene'})).references[0].status;assert.equal(status,'missing-owner');e.nodes.push({...removed,nativeHash:C});status=(await e.call('authorData.inspect',{owner:'scene'})).references[0].status;assert.equal(status,'missing-owner');e.nodes.pop();e.nodes.push(removed);assert.equal((await e.call('authorData.inspect',{owner:'scene'})).references[0].status,'available');});
await check('Native object codec serializes/restores actual records without editing literal source',async()=>{const FramePlugins={owner:()=>null},FrameMorph={sceneChannels:()=>new Map(),serializedTags:(n,t)=>t},tags={},defaults=()=>({}),restoreChannels=()=>{};const author=new Function('FrameAuthorData','FramePlugins','FrameMorph','frameCurves',fragment('const framePolygonCreaseType=')+';'+fragment('function frameAuthoring(n){')+';return frameAuthoring;')(D,FramePlugins,FrameMorph,{});const restore=new Function('FrameAuthorData','FramePlugins','FramePluginRecords','definitions','tagDefinitions','defaults','frameRestoreChannels',fragment('function frameRestoreAuthoring(')+';return frameRestoreAuthoring;')(D,FramePlugins,{}, {},tags,defaults,restoreChannels);const a=author(e.nodes[0]);assert.deepEqual(a.authorData,(await get(A)).data);const node={id:'restored',type:'group',tags:[],params:{}};restore(node,a);assert.deepEqual(node.authorData,a.authorData);restore(node,null);assert.equal(node.authorData,undefined);});
await check('Actual native HASH pack/index/preflight and root reconstruction preserve source and opaque envelope',async()=>{const opaque={id:U,revision:0,name:'Future',kind:'opaque',refs:[{kind:'record',owner:'scene',id:S}],payload:{format:'vendor.future',version:9,data:{literal:A,nested:[1,'😀',true]}}};await put('scene',[...(await get('scene')).data.records,opaque]);const root=D.root();e.installNativeRecords([]);assert.deepEqual(e.scene.records.get(codec.K.parameters).value.authorData,root);const objectData=(await get(A)).data;const parts=[{id:codec.K.version,type:3,value:new Uint32Array([1])},{id:codec.K.all,type:4,value:[A,B]},{id:codec.address(A,'type'),type:0,value:new Uint8Array([0])},{id:codec.address(B,'type'),type:0,value:new Uint8Array([0])},{id:codec.address(A,'parameters'),type:8,value:{version:1,tags:[],animation:[],authorData:objectData}},{id:codec.K.parameters,type:8,value:{version:1,frame:0,total:120,materials:[],authorData:root}}];const blob=new Blob((await Promise.all(parts.map(r=>codec.pack(r)))).map(r=>r.blob));const validate=new Function('FrameAuthorData','definitions','FramePlugins','tagDefinitions',fragment('function frameValidateAuthoring(value){')+';return frameValidateAuthoring;')(D,{},{owner:()=>null},{});const decode=new Function('FrameAuthorData','FrameHash','FrameValue','nativePut','frameValidateAuthoring','FramePlugins','tagDefinitions','nativeRecord','FrameSpline','FM','decodeAppearancePlan',fragment('    function nativePlanningYield(){','    async function nativeDecodeMesh(file,o){')+';return nativeDecodePlan;')(D,codec,codec.values,(map,id,field,type,value)=>map.set(codec.address(id,field),{id:codec.address(id,field),type,value}),validate,{owner:()=>null,prepareAuthoring:async()=>{}},{},(id,type,value)=>({id,type,value}),{}, {},async()=>({ids:new Set(),faces:[],uvs:[]}));const plan=await decode(blob);assert.deepEqual(plan.objects[0].authoring.authorData,objectData);assert.deepEqual(plan.records.get(codec.K.parameters).value.authorData,root);});
await check('Typed native remap never rewrites source/schema/opaque literals and owner-scoped IDs stay stable',async()=>{const input=envelope([{...source(),refs:[{kind:'object',owner:A},{kind:'field',owner:B,field:'visible'},{kind:'record',owner:A,id:R},{kind:'record',owner:'scene',id:S},{kind:'record',owner:'scene',id:U}]}]);const mapping=new Map([[A,C]]),rootMap=new Map([[S,R]]),out=D.remap(input,mapping,rootMap);assert.equal(out.records[0].id,R);assert.equal(out.records[0].payload.text,input.records[0].payload.text);assert.equal(out.records[0].refs[0].owner,C);assert.equal(out.records[0].refs[1].owner,B);assert.equal(out.records[0].refs[2].id,R);assert.equal(out.records[0].refs[3].id,R);assert.equal(out.records[0].refs[4].unresolved,true);assert.equal(D.availability(out.records[0].refs[4]).status,'unresolved-reference');});
await check('Clipboard closure transitive only, cyclic dependencies terminate, two Merges allocate disjoint root IDs',()=>{const one={...source(R),refs:[{kind:'record',owner:'scene',id:S}]},two={...source(S),refs:[{kind:'record',owner:'scene',id:R}]},root=envelope([one,two,source(U)]),objects=[{authoring:{authorData:envelope([{...source(),refs:[{kind:'record',owner:'scene',id:R}]}])}}];const closure=D.closure(root,objects);assert.deepEqual(closure.records.map(r=>r.id),[R,S]);const first=D.merge(null,root,new Map(),new Map([[R,H('4')],[S,H('5')],[U,H('6')]])),second=D.merge(first,root,new Map(),new Map([[R,H('7')],[S,H('8')],[U,H('9')]]));assert.equal(second.records.length,6);assert.equal(new Set(second.records.map(r=>r.id)).size,6);assert.throws(()=>D.merge(first,root,new Map(),new Map([[R,H('4')],[S,H('5')],[U,H('6')]])),/Duplicate/);});
await check('Source text is never evaluated or imported by any author API/native codec branch',()=>{const area=fragment('const FrameAuthorData=','const FrameDocumentation=');assert.doesNotMatch(area,/\beval\s*\(|\bFunction\s*\(|\bimport\s*\(|new\s+Worker\s*\(/);assert.ok((D.get(A).data.records[0].payload.text).includes('throw new Error'));});
await check('Native IO and active authoring prevent data reads without activating settle',async()=>{const n=e.settles;e.block(true);await assert.rejects(get(A),x=>x.code==='BUSY');e.block(false);const finish=D.begin();await assert.rejects(get(A),x=>x.code==='BUSY');finish();await get(A);assert.equal(e.settles,n);});
await check('Old absent author data roundtrips absent; last deletion remains versioned empty tombstone for CAS',async()=>{const old=environment(await freshBrowserCore());old.installNativeRecords([]);assert.equal(old.scene.records.has(codec.K.parameters),false);const v=await get(A);await e.call('authorData.replace',{owner:A,expected:{epoch:v.epoch,revision:v.data.revision},records:[]});const empty=await get(A);assert.equal(empty.data.records.length,0);assert.equal(empty.data.revision,v.data.revision+1);const n=e.undo.length;await put(A,[]);assert.equal(e.undo.length,n);});
await check('Completed-operation CPU budgets: 100 bounded envelope validations, remaps and field reads',()=>{for(const [operation,run,budgetMs] of [['validate',()=>D.envelope(envelope([source(R,'x'.repeat(65536))])),1000],['remap',()=>D.remap(envelope([source()]),new Map([[A,B]])),250],['read',()=>fields.read(A,'visible'),250]]){const start=performance.now();for(let i=0;i<100;i++)run();const elapsedMs=performance.now()-start;timings.push({operation,completed:100,elapsedMs,budgetMs});assert.ok(elapsedMs<budgetMs);}},2000);
await check('Deleted record IDs cannot silently retarget existing binding; Undo restores exact identity',async()=>{const fresh=environment(await freshBrowserCore()),d=fresh.FrameAuthorData;let v=d.get('scene');d.replace('scene',{epoch:v.epoch,revision:v.data.revision},[source()]);v=d.get('scene');d.replace('scene',{epoch:v.epoch,revision:v.data.revision},[]);v=d.get('scene');assert.deepEqual(v.data.retired,[R]);assert.throws(()=>d.replace('scene',{epoch:v.epoch,revision:v.data.revision},[source()]),/retired|retired author/);await fresh.frameUndoUI(true);assert.equal(d.get('scene').data.records[0].id,R);});
await check('Inspection builds transient indexes once for 100k owners and 500 references',async()=>{const fresh=environment(await freshBrowserCore()),d=fresh.FrameAuthorData;fresh.nodes.splice(0,fresh.nodes.length,...Array.from({length:100000},(_,i)=>({nativeHash:i.toString(16).padStart(32,'0'),name:'Owner',visible:true})));const rows=Array.from({length:2},(_,i)=>({...source((i+10).toString(16).padStart(32,'0')),refs:Array.from({length:250},(_,j)=>({kind:'field',owner:(99999-j).toString(16).padStart(32,'0'),field:'visible'}))}));let root=envelope(rows);d.attach(()=>root,v=>root=v);const start=performance.now(),out=await fresh.call('authorData.inspect',{owner:'scene'}),elapsedMs=performance.now()-start;assert.equal(out.references.length,500);assert.ok(out.references.every(r=>r.status==='available'));timings.push({operation:'inspect 500 refs / 100000 owners',completed:1,elapsedMs,budgetMs:500});assert.ok(elapsedMs<500);},1500);
await check('Native rename Enter/blur/Escape validates before mutation and handles bad input without uncaught error',()=>{for(const [value,event,valid] of [['x'.repeat(4097),'Enter',true],['bad\0name','blur',false],['bad\ud800','Enter',false],['Changed','Escape',false],['Changed','Enter',true]]){const owner={id:'rename',name:'Original'},input={style:{},isConnected:true,addEventListener(){},removeEventListener(){},focus(){},select(){},remove(){this.isConnected=false;},setCustomValidity(message){this.validationMessage=message;},reportValidity(){errors.push(this.validationMessage);return false;}},label={style:{}},errors=[],rect=()=>({left:0,top:0,width:100}),row={querySelector:()=>({getBoundingClientRect:rect,querySelector:()=>label})};let history=0,rendered=0;const rename=new Function('document','node','$','FrameFields','commit','renderTree','fileOperationError','let frameBrowserWindow=null,frameBrowserRename=null;const FrameUI={queue(){}},frameDrawBrowser=()=>{};function frameBrowserReveal(){}'+fragment('function frameBindNameEdit(','// The same logarithmic')+';return rename;')({getElementById:()=>row,createElement:()=>input},()=>owner,()=>({getBoundingClientRect:rect,append(){},querySelector:()=>label}),F,fn=>{history++;fn();},()=>rendered++,e=>errors.push(e));rename('rename');input.value=value;assert.doesNotThrow(()=>event==='blur'?input.onblur():input.onkeydown({key:event,stopPropagation(){},preventDefault(){}}));if(!valid&&event!=='Escape')input.onkeydown({key:'Escape',stopPropagation(){},preventDefault(){}});assert.equal(input.onblur,null);assert.equal(owner.name,valid?value:'Original');assert.equal(history,valid?1:0);assert.equal(errors.length,!valid&&event!=='Escape'?1:0);}});
const report={pass:results.every(r=>r.pass),checks:results,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};return report;
}
  return {sceneControlDataChecks,recordHost:()=>({host:environment(),K:codec.K})};
})();
export {sceneControlDataChecks};

// Scene control data review
  /** Independent reviewer regressions. Verbatim native helpers + synthetic inert fixtures only.
 * No browser, GPU, installation, document-supplied program execution, or live scene access.
 * Generic native render/GPU effects are inert test adapters, not hardware qualification.
 */

export async function sceneControlDataReviewChecks({html:providedHtml}={}){
const frozenHTML=providedHtml??await readFile(new URL('../index.html',import.meta.url),'utf8');
const readIndex=async()=>frozenHTML,sha=source=>createHash('sha256').update(source).digest('hex');
const slice=(source,start,end)=>extractBetween(source,start,end);
const line=(source,start)=>extractStatement(source,start),plain=value=>JSON.parse(JSON.stringify(value));
const defer=()=>{let resolve,reject;const promise=new Promise((a,b)=>{resolve=a;reject=b;});return {promise,resolve,reject};};
const groups=[],checks=[],started=performance.now();
async function suite(label,html,run){assert.equal(html,frozenHTML);const rows=[],t=performance.now();const check=async(name,fn)=>{const at=performance.now();try{await fn();rows.push({name,pass:true,elapsedMs:performance.now()-at});}catch(error){rows.push({name,pass:false,error:error.stack,elapsedMs:performance.now()-at});}};await run(check);checks.push(...rows);groups.push({label,passed:rows.filter(r=>r.pass).length,failed:rows.filter(r=>!r.pass).length,elapsedMs:performance.now()-t});}

{
const html=await readIndex(),service=codecSource+'const FrameValue=createFrameHashCodec().values;'+keySource+slice(html,'const FrameAuthorData=(()=>{','const FrameDocumentation=');
const A='a'.repeat(32),B='b'.repeat(32),C='c'.repeat(32),D='d'.repeat(32),E='e'.repeat(32),Z='f'.repeat(32);
const source=(id=A,text='/* inert α 😀 */\r\nconst literal="'+B+'";')=>({id,revision:0,name:'Source',kind:'source',refs:[],payload:{language:'javascript',text}});
const env=(records=[],list=[{nativeHash:A,name:'Same',visible:true},{nativeHash:B,name:'Same',visible:false}])=>{let root={version:1,revision:0,records},commits=0,syncs=0;const nodes=list;let api;const commit=fn=>{fn();commits++;api.FrameAuthorData.changed();};api=new Function('FrameHash','nodes','commit','frameSyncEngineVisibility','crypto','definitions','FramePlugins','timelineFrame',service+';return {FrameAuthorData,FrameFields};')(nativeCodec,nodes,commit,()=>syncs++,webcrypto,{}, {owner:()=>null,referenceField:()=>false},0);api.FrameAuthorData.attach(()=>root,v=>root=v);return {...api,fields:createSessionFields({FrameFields:api.FrameFields,nodes}),nodes,state:()=>({root:plain(root),nodes:plain(nodes),commits,syncs}),setRoot:v=>root=v};};
await suite('independent-data-probes',html,async check=>{
 await check('Accessor and toJSON rejection happens without invoking either',()=>{const {FrameAuthorData:F}=env();let calls=0;for(const x of [Object.defineProperty({},'evil',{enumerable:true,get(){calls++;throw Error('getter');}}),{toJSON(){calls++;throw Error('toJSON');}}])assert.throws(()=>F.json(x));assert.equal(calls,0);});
 await check('Malformed JSON forms reject atomically',()=>{const e=env(),F=e.FrameAuthorData,before=e.state(),v=F.get('scene');const circular={};circular.x=circular;const values=[NaN,Infinity,undefined,()=>{},new Date(),Object.create({x:1}),[1,,2],new Uint8Array([1]),circular,'\ud800','\udfff',{['__proto__']:1},Object.defineProperty({},'x',{value:1}),{[Symbol()]:1}];for(const x of values)assert.throws(()=>F.replace('scene',{epoch:v.epoch,revision:0},[{...source(),payload:{language:'text',text:x}}]));assert.deepEqual(e.state(),before);});
 await check('Record ID collision is owner-scoped and duplicate local IDs reject',()=>{const {FrameAuthorData:F}=env();assert.throws(()=>F.envelope({version:1,revision:0,records:[source(),source()]}),/Duplicate/);assert.ok(F.envelope({version:1,revision:0,records:[source()]}));});
 await check('Unicode source, CRLF and literal hashes survive typed remapping untouched',()=>{const {FrameAuthorData:F}=env(),r=source(C);r.refs=[{kind:'object',owner:A},{kind:'field',owner:B,field:'future.α'},{kind:'record',owner:'scene',id:D}];const input={version:1,revision:3,records:[r]},out=F.remap(input,new Map([[A,E]]),new Map([[D,Z]]));assert.equal(out.records[0].payload.text,r.payload.text);assert.equal(out.records[0].refs[0].owner,E);assert.equal(out.records[0].refs[1].owner,B);assert.equal(input.records[0].refs[0].owner,A);});
 await check('Missing imported root reference is fenced against same-ID resident record',()=>{const {FrameAuthorData:F}=env([source(D)]),r=source(C);r.refs=[{kind:'record',owner:'scene',id:D}];const copy=F.remap({version:1,revision:0,records:[r]},new Map(),new Map([[C,E]]));assert.equal(copy.records[0].refs[0].unresolved,true);assert.equal(F.availability(copy.records[0].refs[0]).status,'unresolved-reference');});
 await check('Two merges keep root namespaces independent and external refs exact',()=>{const {FrameAuthorData:F}=env(),r=source(C);r.refs=[{kind:'record',owner:'scene',id:C},{kind:'object',owner:B}];const incoming={version:1,revision:0,records:[r]},once=F.merge(null,incoming,new Map([[A,D]]),new Map([[C,E]])),twice=F.merge(once,incoming,new Map([[A,E]]),new Map([[C,Z]]));assert.deepEqual(twice.records.map(r=>r.id),[E,Z]);assert.deepEqual(twice.records.map(r=>r.refs[0].id),[E,Z]);assert.ok(twice.records.every(r=>JSON.stringify(r.refs[1])===JSON.stringify(incoming.records[0].refs[1])));});
 await check('Source CAS rejects stale envelope and record revisions without state/history changes',()=>{const e=env([source(C)]),F=e.FrameAuthorData,v=F.get('scene'),edit=source(C,'new inert source');edit.revision=1;F.replace('scene',{epoch:v.epoch,revision:0},[edit]);const after=e.state();assert.throws(()=>F.replace('scene',{epoch:v.epoch,revision:0},[edit]),e=>e.code==='CONFLICT');assert.deepEqual(e.state(),after);const invalid={...edit,revision:1,payload:{language:'text',text:'another'}};assert.throws(()=>F.replace('scene',{epoch:F.epoch,revision:1},[invalid]),e=>e.code==='CONFLICT');assert.deepEqual(e.state(),after);});
 await check('History/reopen epoch cannot make old source CAS valid again',()=>{const e=env([source(C)]),F=e.FrameAuthorData,v=F.get('scene');F.reset();e.setRoot(v.data);assert.throws(()=>F.replace('scene',{epoch:v.epoch,revision:v.data.revision},[]),e=>e.code==='CONFLICT');});
 await check('Exact hash field access never falls back to equal labels',()=>{const e=env(),F=e.fields;assert.throws(()=>F.read('Same','name'));assert.equal(F.read(A,'name').owner,A);e.nodes.splice(0,1);e.nodes[0].name=A;assert.throws(()=>F.read(A,'name'),e=>e.code==='NOT_FOUND');});
 await check('Mixed valid/invalid field batch changes no field/history',()=>{const e=env(),F=e.fields,row=(r,value)=>({owner:r.owner,field:r.field,value,epoch:r.epoch,revision:r.revision}),one=F.read(A,'name'),two=F.read(B,'visible'),before=e.state();assert.throws(()=>F.write([row(one,'Changed'),row(two,'not boolean')]));assert.deepEqual(e.state(),before);});
 await check('Field generation rejects A-to-B-to-A ABA and lifecycle resets',()=>{const e=env(),F=e.fields,row=(r,value)=>({owner:r.owner,field:r.field,value,epoch:r.epoch,revision:r.revision}),one=F.read(A,'name');F.write([row(one,'B')]);F.write([row(F.read(A,'name'),one.value)]);const before=e.state();assert.throws(()=>F.write([row(one,'stale')]),e=>e.code==='CONFLICT');assert.deepEqual(e.state(),before);const latest=F.read(A,'name');e.FrameAuthorData.reset();assert.throws(()=>F.write([row(latest,'stale')]),e=>e.code==='CONFLICT');});
 await check('Unresolved root refs do not pull unrelated same-ID root content into clipboard closure',()=>{const {FrameAuthorData:F}=env(),r=source(C);r.refs=[{kind:'record',owner:'scene',id:D,unresolved:true}];const root={version:1,revision:0,records:[source(D,'Unrelated private root source')]},objects=[{authoring:{authorData:{version:1,revision:0,records:[r]}}}];assert.equal(F.closure(root,objects),null);});
 await check('Cross-realm plain inputs are explicitly unsupported, rather than claimed panel compatibility',()=>{const {FrameAuthorData:F}=env();const foreign=vm.runInNewContext('({owner:"scene"})');assert.throws(()=>F.json(foreign),/plain JSON/);});
 await check('Duplicate field batch target rejects without mutation/history',()=>{const e=env(),F=e.fields,row=(r,value)=>({owner:r.owner,field:r.field,value,epoch:r.epoch,revision:r.revision}),w=F.read(A,'name'),before=e.state();assert.throws(()=>F.write([row(w,'One'),row(w,'Two')]),/Duplicate/);assert.deepEqual(e.state(),before);});
 await check('Declared missing owner returns unavailable and explicit rebinding works',()=>{const e=env([source(C)]),F=e.FrameAuthorData,missing={kind:'field',owner:D,field:'name'};assert.equal(F.availability(missing).status,'missing-owner');const unresolved={kind:'record',owner:'scene',id:C,unresolved:true};assert.equal(F.availability(unresolved).status,'unresolved-reference');assert.equal(F.availability({kind:'record',owner:'scene',id:C}).status,'available');});
 await check('Deleted owner-local record ID is tombstoned and cannot silently rebind',()=>{const e=env([source(C)]),F=e.FrameAuthorData,first=F.get('scene');F.replace('scene',{epoch:first.epoch,revision:0},[]);const deleted=F.get('scene'),before=e.state();assert.ok(deleted.data.retired.includes(C));assert.equal(F.availability({kind:'record',owner:'scene',id:C}).status,'missing-record');assert.throws(()=>F.replace('scene',{epoch:deleted.epoch,revision:deleted.data.revision},[source(C,'unrelated')]),/retired|reuse/i);assert.deepEqual(e.state(),before);F.reset();e.setRoot(first.data);assert.equal(F.availability({kind:'record',owner:'scene',id:C}).status,'available');assert.throws(()=>F.replace('scene',{epoch:first.epoch,revision:0},[]),e=>e.code==='CONFLICT');});
 await check('Completed public inspect scales to 100000 owners and 1000 typed references within 750 ms',()=>{const nodes=Array.from({length:100000},(_,i)=>({nativeHash:(i+1).toString(16).padStart(32,'0'),name:'N',visible:true})),records=Array.from({length:4},(_,i)=>({...source((i+1).toString(16).padStart(32,'0')),refs:Array.from({length:250},()=>({kind:'object',owner:Z}))})),e=env(records,nodes),started=performance.now(),result=e.FrameAuthorData.inspect('scene'),elapsedMs=performance.now()-started;assert.equal(result.references.length,1000);assert.ok(result.references.every(r=>r.status==='missing-owner'));assert.ok(elapsedMs<750,`Completed inspect took ${elapsedMs} ms`);});
 await check('Native authoring preserves repeated non-ASCII source payloads',()=>{const {FrameAuthorData:F}=env(),data={version:1,revision:0,records:[source(C,'界'.repeat(800000)),source(D,'界'.repeat(800000)),source(E,'界'.repeat(800000))]};assert.deepEqual(F.envelope(data).records,data.records);});
 await check('Actual native rename rejects invalid text without uncaught event error or partial commit',()=>{for(const value of ['bad\0name','bad\ud800']){const e=env(),n=e.nodes[0],errors=[],input={style:{},isConnected:true,addEventListener(){},removeEventListener(){},value:n.name,focus(){},select(){},remove(){this.removed=true;},setCustomValidity(message){this.validationMessage=message;},reportValidity(){return false;}},label={style:{}},wrap={getBoundingClientRect:()=>({left:0,top:0}),append:()=>{},querySelector:()=>label},row={querySelector:()=>({getBoundingClientRect:()=>({left:0,top:0,width:100}),querySelector:()=>label})};let commits=0;const run=new Function('document','node','$','FrameFields','frameWriteProperties','renderTree','fileOperationError','frameBrowserReveal','frameBrowserWindow','frameBrowserRename','const FrameUI={queue(){}},frameDrawBrowser=()=>{};'+slice(html,'function frameBindNameEdit(','\n\n// The same logarithmic')+';return rename;')({getElementById:()=>row,createElement:()=>input},()=>n,()=>wrap,e.FrameFields,rows=>{assert.equal(rows.length,1);assert.equal(rows[0][0],n);Object.assign(n,rows[0][1]);commits++;},()=>{},error=>errors.push(error),()=>{},null,null);run('n');input.value=value;assert.doesNotThrow(()=>input.onkeydown({key:'Enter',stopPropagation(){},preventDefault(){}}));assert.equal(n.name,'Same');assert.equal(commits,0);assert.equal(input.removed,undefined);assert.ok(input.validationMessage);input.value='Corrected';input.onkeydown({key:'Enter',stopPropagation(){},preventDefault(){}});assert.equal(n.name,'Corrected');assert.equal(commits,1);assert.equal(input.onblur,null);assert.equal(commits,1);}});
});
}

{
const html=await readIndex(),service=codecSource+'const FrameValue=createFrameHashCodec().values;'+keySource+slice(html,'const FrameAuthorData=(()=>{','const FrameDocumentation='),duplicate=slice(html,'async function duplicateGizmoObjects(g){','    let nativeClipboard='),remapper=line(html,'function remapAuthoring(');
const A='a'.repeat(32), B='b'.repeat(32), C='c'.repeat(32), D='d'.repeat(32), Z='f'.repeat(32);
const rec=(id,text,refs=[])=>({id,revision:0,name:'Inert',kind:'source',refs,payload:{language:'text',text}}),envelope=records=>({version:1,revision:0,records});
function env(currentRoot,clipRoot){let root=currentRoot,objects=[],selection=[],count=0;const scene={meshes:[],records:new Map()},renderer={},nodes=[],c={scene,renderer,nodes,objectSelection:selection,FrameHash:{K:{parameters:'root',camera:'camera'},newId:()=>String(++count).padStart(32,'0')},snapshotFrames:()=>[],restoreFrames:()=>{},poseObjects:()=>objects,selectedRoots:()=>selection,objectDescendants:(h,list=objects)=>[h],copyAppearanceTags:()=>[],selectionFrame:()=>null,FrameAuthorData:null,FramePlugins:null,FrameWasmCore:globalThis.frameWasm,cameraConfig:()=>null,frameBatchDepth:0,undoBusy:false,installNativeRecords:specs=>{objects=specs;},publishTopology:()=>{},notifyObjects:()=>{},syncReplicas:()=>{},selectObjects:async(_indices,{objectHashes})=>{selection=objectHashes;},draw:()=>{},undoBytes:0,undoReservedBytes:0,RAM_UNDO_LIMIT:100,window:{},morphStates:new Map(),discardRecord:()=>{},releaseMetadataAction:()=>{},disposeMesh:()=>{},releaseMorphState:()=>{},crypto:webcrypto};
 const services=new Function('FrameHash','nodes','commit','frameSyncEngineVisibility','crypto','definitions','FramePlugins','timelineFrame',service+';return {FrameAuthorData,FrameFields};')(nativeCodec,nodes,fn=>fn(),()=>{},webcrypto,{}, {owner:()=>null,referenceField:()=>false},0);c.FrameAuthorData=services.FrameAuthorData;c.FrameAuthorData.attach(()=>root,v=>root=v);
 c.FramePlugins={flush:async()=>{},dispatch:async()=>{},remapAuthoring:new Function('FrameAuthorData','tagDefinitions','owner','referenceField',remapper+';return remapAuthoring;')(c.FrameAuthorData,{},()=>null,()=>false)};
 const nativeDuplicate=new Function(...Object.keys(c),line(html,'function canonicalMeshIndices(){')+'\n'+slice(html,'async function restoreStructure(objects,selection,','    async function duplicateGizmoObjects(g){')+duplicate+slice(html,'async function undoObjectCopy(','    let capturingRedo=')+';return {duplicateGizmoObjects,undoObjectCopy,redoObjectCopy};')(...Object.values(c));
 const ownerRecord=rec(C,'owner-local literal '+A,[{kind:'record',owner:'scene',id:D}]),clip={objects:[{hash:A,type:0,parent:null,name:'Copied',tags:[],authoring:{version:1,tags:[],animation:[],authorData:envelope([ownerRecord])}}],roots:[A],records:new Map([['root',{value:{version:1,frame:0,total:120,materials:[],authorData:clipRoot}}]]),resources:new Map()};
 let g;return {run:()=>nativeDuplicate.duplicateGizmoObjects(g={space:scene,clipboard:clip}),get:()=>({root,objects}),clip,data:c.FrameAuthorData,undo:()=>{const action={before:g.copyBefore,after:{objects:structuredClone(objects),selection:[...selection],frames:[],authorData:structuredClone(root)},created:[],archive:[]};return nativeDuplicate.undoObjectCopy(action).then(()=>action);},redo:action=>nativeDuplicate.redoObjectCopy(action)};
}
await suite('independent-copy-probes',html,async check=>{
 for(const current of [null,envelope([rec(D,'modified since copy')])])await check('Local clipboard root snapshot restored when destination root is '+(current?'changed':'new/empty'),async()=>{const e=env(current,envelope([rec(D,'copy-time snapshot')]));await e.run();const {root,objects}=e.get(),ref=objects[0].authoring.authorData.records[0].refs[0];assert.notEqual(ref.id,D,'Paste clones root identity');assert.equal(root.records.find(r=>r.id===ref.id).payload.text,'copy-time snapshot');});
 await check('Actual native copy Undo/Redo restores root and owner snapshots with fresh lifecycle epochs',async()=>{const original=envelope([rec(Z,'resident')]),e=env(original,envelope([rec(D,'copy-time snapshot')]));await e.run();const copied=plain(e.get()),epoch=e.data.epoch;const action=await e.undo();assert.deepEqual(e.get().root.records,original.records);assert.equal(e.get().root.revision,original.revision);assert.ok(e.get().root.retired.includes(copied.objects[0].authoring.authorData.records[0].refs[0].id));assert.deepEqual(e.get().objects,[]);assert.notEqual(e.data.epoch,epoch);const undone=e.data.epoch;await e.redo(action);assert.deepEqual(plain(e.get()),copied);assert.notEqual(e.data.epoch,undone);});
 await check('Two copied owners share one imported root dependency identity',async()=>{const e=env(null,envelope([rec(D,'shared snapshot')]));e.clip.objects.push({...structuredClone(e.clip.objects[0]),hash:B});e.clip.roots.push(B);await e.run();const {root,objects}=e.get();assert.equal(objects.length,2);assert.equal(root.records.length,1);assert.equal(objects[0].authoring.authorData.records[0].refs[0].id,objects[1].authoring.authorData.records[0].refs[0].id);});
 await check('Merge author refs use object namespace, not colliding material/tag namespace',()=>{
  const code=slice(html,'const {K,T}=FrameHash,get=(h,f)=>plan.records','          for(let i=0;i<plan.objects.length;i++)'),e=env(null,null),original=rec(C,'literal '+D,[{kind:'object',owner:D},{kind:'field',owner:D,field:'name'},{kind:'record',owner:D,id:C}]);let serial=0;const H={K:{parameters:'root',materials:'materials',assets:'assets'},T:{ids:4},newId:()=>String(++serial).padStart(32,'0'),address:(h,f)=>h+':'+f};const plan={objects:[{hash:A,type:0,parent:null,tags:[],authoring:{version:1,tags:[],animation:[],authorData:envelope([original])}}],records:new Map([['materials',{value:[D]}]])};const remap=new Function('FrameAuthorData','tagDefinitions','owner','referenceField',remapper+';return remapAuthoring;')(e.data,{},()=>null,()=>false);const run=new Function('FrameHash','FramePlugins','FrameAuthorData','plan','FrameDocumentation','window','matchHashMaterials','const options={clipboard:true},newTracks=new Map();let specs,preparedAuthor,importedAuthorData,rootMapping,authorMapping;'+code+';return specs;');const out=run(H,{remapAuthoring:remap},e.data,plan,{},{},()=>new Set());assert.deepEqual(out[0].authoring.authorData.records[0].refs,original.refs);
 });
});
}

{
const html=await readIndex(),ai=extractFunction(html,'initializeFrameAI'),callSource=extractFunction(ai,'call');
const code=slice(ai,"const fail=(code,message)=>","const runBatch =");
const actual=await loadActualBrowserFrameWasmCore();
const [operation,,signature]=Function(extractStatement(ai,'const commandCatalog=')+";return commandCatalog['animation.pause'];")();
// These queue probes deliberately define synthetic CAS arguments. Exercise
// a real command ticket and settlement independently of the stub schema.
const fixtureCore={...actual,commandAdmission:()=>actual.commandAdmission(operation,signature,{})};
function env({readOnly=true,settle=async()=>{},tail=Promise.resolve(),run=()=>({data:'inert'})}={}){let settlements=0,runs=0;const tool={operation,inputSchema:{type:'object',properties:{},additionalProperties:true},annotations:{readOnlyHint:readOnly},authoringData:true,dataOnly:readOnly,run:(...args)=>{runs++;return run(...args);}};const c={FrameWasmCore:fixtureCore,copy:structuredClone,FrameAuthorData:{json:plain,busy:false},scene:{},nativeIOBusy:false,undoBusy:false,frameUITransaction:0,numericSession:null,treeGesture:null,api:{transforming:false},heldPointers:new Set(),boxDrag:null,drag:null,tools:new Map([['authorData.get',tool]]),tail,sequence:0,json:plain,stop:()=>{throw Error('unexpected pause');},resolve:()=>{throw Error('unexpected owner resolution');},FramePlugins:{},settle:async()=>{settlements++;await settle(c);},window:{dispatchEvent:()=>{}},CustomEvent:class{},statistics:()=>({settlements,runs})};vm.createContext(c);vm.runInContext(code+slice(html,'let documentationWindow=null;','      async function settleDocument')+callSource,c);return c;}
await suite('independent-queue-probes',html,async check=>{
 await check('Data-only read never invokes forced plugin/GPU settlement',async()=>{const c=env({settle:async()=>{throw Error('must not settle');}});assert.deepEqual(plain(await c.call('authorData.get')),{data:'inert'});assert.deepEqual(c.statistics(),{settlements:0,runs:1});});
 await check('Queued request checks live native I/O lock',async()=>{const gate=defer(),c=env({tail:gate.promise});const p=c.call('authorData.get');c.nativeIOBusy=true;gate.resolve();await assert.rejects(p,e=>e.code==='BUSY');assert.equal(c.statistics().runs,0);});
 await check('Queued metadata write revalidates CAS after native settlement',async()=>{let epoch='before';const c=env({readOnly:false,settle:async()=>{epoch='after';},run:a=>{if(a.epoch!==epoch)throw Object.assign(Error('conflict'),{code:'CONFLICT'});}});await assert.rejects(c.call('authorData.get',{epoch:'before'}),e=>e.code==='CONFLICT');assert.equal(c.statistics().runs,1);});
 await check('Metadata writes preserve expected unrelated-plugin failure limitation',async()=>{const c=env({readOnly:false,settle:async()=>{throw Error('installed plugin failed');}});await assert.rejects(c.call('authorData.get'),/installed plugin failed/);assert.equal(c.statistics().runs,0);});
 await check('Open native numeric session blocks data reads and writes before settlement',async()=>{for(const readOnly of [true,false]){const c=env({readOnly});c.numericSession={input:{},finish(){throw Error('Must not force finish');}};await assert.rejects(c.call('authorData.get'),e=>e.code==='BUSY');assert.deepEqual(c.statistics(),{settlements:0,runs:0});c.numericSession=null;await c.call('authorData.get');assert.equal(c.statistics().runs,1);}});
 await check('Numeric session started while awaiting settlement rejects before authoring effects',async()=>{const c=env({readOnly:false,settle:async c=>{c.numericSession={input:{}};}});await assert.rejects(c.call('authorData.get'),e=>e.code==='BUSY');assert.equal(c.statistics().runs,0);});
 await check('Authoring transaction started while awaiting settle blocks mutation before effects',async()=>{const c=env({readOnly:false,settle:async c=>{c.FrameAuthorData.busy=true;}});await assert.rejects(c.call('authorData.get'),e=>e.code==='BUSY');assert.equal(c.statistics().runs,0);});
 await check('Scene lost while request waits on API queue is not reported as valid metadata',async()=>{const gate=defer(),c=env({tail:gate.promise});const p=c.call('authorData.get');c.scene=null;gate.resolve();await assert.rejects(p,e=>e.code==='NOT_READY'||e.code==='CONFLICT');assert.equal(c.statistics().runs,0);});
 await check('Post-settle replacement result is an explicitly old-epoch receipt',async()=>{let epoch='old',passes=0;const c=env({readOnly:false,settle:async c=>{if(++passes===2){c.scene={replacement:true};epoch='new';}},run:a=>{if(a.epoch&&a.epoch!==epoch)throw Object.assign(Error('stale receipt'),{code:'CONFLICT'});return {epoch,committed:true};}});const result=await c.call('authorData.get');assert.equal(result.epoch,'old');assert.equal(epoch,'new');await assert.rejects(c.call('authorData.get',{epoch:result.epoch}),e=>e.code==='CONFLICT');});
 await check('New-write post-settle failure marks completed receipt and stale retry does not replay commit',async()=>{let settles=0,revision=0,commits=0;const c=env({readOnly:false,settle:async()=>{if(++settles===2)throw Error('plugin post-settle failure');},run:a=>{if(a.revision!==revision)throw Object.assign(Error('changed'),{code:'CONFLICT'});commits++;return {epoch:'same',revision:++revision};}});await assert.rejects(c.call('authorData.get',{revision:0}),e=>e.code==='AUTHORING_POST_SETTLE_FAILED'&&e.completed===true&&e.receipt.revision===1);assert.equal(commits,1);await assert.rejects(c.call('authorData.get',{revision:0}),e=>e.code==='CONFLICT');assert.equal(commits,1);});
 await check('Ordinary command post-settle error contract remains unchanged',async()=>{let count=0;const c=env({readOnly:false,settle:async()=>{if(++count===2)throw Error('ordinary failure');}});c.tools.get('authorData.get').authoringData=false;await assert.rejects(c.call('authorData.get'),e=>e.code==='COMMAND_FAILED'&&e.completed===undefined&&e.receipt===undefined);});
});
}

{
const html=await readIndex(),service=codecSource+'const FrameValue=createFrameHashCodec().values;'+keySource+slice(html,'const FrameAuthorData=(()=>{','const FrameDocumentation='),codec=new Function(slice(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+';return createFrameHashCodec();')();
const A='a'.repeat(32),B='b'.repeat(32),C='c'.repeat(32),D='d'.repeat(32),rec=(id,text)=>({id,revision:0,name:'source',kind:'source',refs:[],payload:{language:'text',text}}),envelope=records=>({version:1,revision:0,records}),reserved=[B,B];
function env(root=envelope([]),nodes=[]){const F=new Function('FrameHash','crypto','nodes','commit','frameSyncEngineVisibility','definitions','FramePlugins','timelineFrame',service+';return FrameAuthorData;')(nativeCodec,webcrypto,nodes,fn=>fn(),()=>{}, {},{owner:()=>null,referenceField:()=>false},0);F.attach(()=>root,v=>root=v);return {F,nodes,get:()=>root};}
await suite('independent-history-probes',html,async check=>{
 const replayCore=await loadActualBrowserFrameWasmCore();
 for(const owner of ['scene',A])await check('History union blocks Undo-creation branch ID reuse for '+owner,()=>{const n={nativeHash:A,authorData:envelope([])},e=env(envelope([]),[n]),F=e.F,before=F.get(owner);F.replace(owner,{epoch:F.epoch,revision:0},[rec(C,'original')]);F.reset();if(owner==='scene')F.restoreRoot(before.data);else{const restored=F.restoreNodes([{nativeHash:A,authorData:before.data}],e.nodes);e.nodes.splice(0,e.nodes.length,...restored);}const state=F.get(owner),snapshot=plain(state.data);assert.deepEqual(state.data.records,[]);assert.equal(state.data.revision,0);assert.ok(state.data.retired.includes(C));assert.throws(()=>F.replace(owner,{epoch:state.epoch,revision:0},[rec(C,'unrelated branch')]),/retired|identity/i);assert.deepEqual(F.get(owner).data,snapshot);});
 await check('Trusted Undo can restore original retired record identity and content',()=>{const e=env(envelope([rec(C,'original')])),F=e.F,old=F.get('scene');F.replace('scene',{epoch:F.epoch,revision:0},[]);assert.ok(F.root().retired.includes(C));F.reset();F.restoreRoot(old.data);assert.equal(F.root().records[0].payload.text,'original');assert.ok(!F.root().retired?.includes(C));assert.equal(F.availability({kind:'record',owner:'scene',id:C}).status,'available');});
 await check('Post-Undo root allocation ledger survives native HASH codec and remains enforced after reopen',async()=>{const e=env(envelope([rec(C,'created')])),F=e.F;F.reset();F.restoreRoot(envelope([]));const payload={version:1,frame:0,total:120,materials:[],authorData:F.root()},record={id:codec.K.parameters,type:codec.T.value,value:payload},packed=(await codec.pack(record)).blob,index=await codec.index(packed),read=(await codec.read(packed,index.get(codec.K.parameters))).authorData,fresh=env(read).F;assert.ok(fresh.root().retired.includes(C));assert.throws(()=>fresh.replace('scene',{epoch:fresh.epoch,revision:0},[rec(C,'unrelated')]),/retired|identity/i);const newDoc=env(envelope([])).F;assert.doesNotThrow(()=>newDoc.replace('scene',{epoch:newDoc.epoch,revision:0},[rec(C,'explicit independent document')]));});
 for(const owner of ['scene',A])await check('Duplicate retired ID rejects actual UI Undo before stack movement or root/owner publication for '+owner,async()=>{const n={nativeHash:A,authorData:envelope([rec(C,'current owner')])},e=env(envelope([rec(D,'current root')]),[n]),target={authorData:owner==='scene'?{...envelope([]),retired:reserved}:envelope([]),nodes:owner===A?[{nativeHash:A,authorData:{...envelope([]),retired:reserved}}]:[]},sess=replayCore.editorSession(),snap=codec.snapshot(target),frameHostLeases=new Map(),frameSessionHistory=(op,opts)=>replayCore.editorSessionHistory(sess,op,opts);const lid=frameSessionHistory(3,{kind:1,approxBytes:snap.byteLength+192,uiBytes:snap.byteLength+192,flags:2,label:'UI'}).leaseId;frameHostLeases.set(lid,{id:lid,kind:1,uiSnapshot:snap,bytes:snap.byteLength+192,uiBytes:snap.byteLength+192});const before=plain({root:e.get(),nodes:e.nodes,status:frameSessionHistory(2)});let restored=0;const fn=new Function('FrameHash','FrameAuthorData','frameHostLeases','frameSessionHistory','frameHistoryBudget','frameTextureRemovalHistory','frameStableRows','frameHierarchySnapshots','window','snapshot','restore','frameTrimHistory',line(html,'async function frameApplyUiLease(')+'\n'+uiHistorySource(html)+';return replayUiFixture;')(codec,e.F,frameHostLeases,frameSessionHistory,{bytes:1e9,uiBytes:2e8,uiSlot:192},new WeakMap(),new WeakSet(),new WeakSet(),{},()=>codec.snapshot({nodes:e.nodes,authorData:e.get()}),()=>restored++,()=>{});try{await assert.rejects(fn(true),/retired/i);assert.equal(restored,0);assert.deepEqual(plain({root:e.get(),nodes:e.nodes,status:frameSessionHistory(2)}),before);}finally{replayCore.editorSessionHistory(sess,8);}});
 for(const back of [true,false])await check('Duplicate retired ID rejects actual native '+(back?'Undo':'Redo')+' before history stack movement',async()=>{const sess=replayCore.editorSession(),frameHostLeases=new Map(),frameSessionHistory=(op,opts)=>replayCore.editorSessionHistory(sess,op,opts);const sequence=frameSessionHistory(3,{kind:4,approxBytes:256,uiBytes:0,flags:2,label:'Copy'}).leaseId;if(!back){let st=frameSessionHistory(12,{isUndo:true});while(st.kind===2)st=frameSessionHistory(13,{hostOk:true});}const e=env(envelope([rec(D,'current root')])),destination={authorData:{...envelope([]),retired:reserved},objects:[],selection:[],frames:[]},action={copy:true,sequence,before:destination,after:destination};frameHostLeases.set(sequence,{id:sequence,kind:4,metadata:action,bytes:256,uiBytes:0});const c={FrameWasmCore:replayCore,renderer:{},frameHostLeases,frameSessionHistory,syncHostReservations:()=>{},frameHistoryPins:new Set(),frameRetainedUiBytes:()=>0,FramePluginRecords:{bytes:()=>0},RAM_UNDO_LIMIT:1e9,undoBytes:0,undoReservedBytes:0,selectionQueue:Promise.resolve(),FrameAuthorData:e.F,editDrag:null,gizmoSession:null,editFinishing:false,undoBusy:false,nativeIOBusy:false,coreNumeric:null,window:{},poseObjects:()=>[],undoObjectCopy:()=>{throw Error('must not publish');},redoObjectCopy:()=>{throw Error('must not publish');}},native=extractFunction(html,'projectGroupLeases')+'\n'+slice(html,'async function undoEdit(){','\n\n    function reportUndo('),run=new Function(...Object.keys(c),native+';return '+(back?'undoEdit':'redoEdit')+';')(...Object.values(c));const before=plain({root:e.get(),status:frameSessionHistory(2)});try{await assert.rejects(run(),/retired/i);assert.deepEqual(plain({root:e.get(),status:frameSessionHistory(2)}),before);}finally{replayCore.editorSessionHistory(sess,8);}});
 await check('Object restoration preflights every affected owner before changing any current data',()=>{const nodes=[{nativeHash:A,authorData:envelope([rec(C,'one')])},{nativeHash:B,authorData:envelope([rec(D,'two')])}],e=env(envelope([]),nodes),target=[{hash:A,authoring:{version:1,tags:[],animation:[],authorData:envelope([])}},{hash:B,authoring:{version:1,tags:[],animation:[],authorData:{...envelope([]),retired:reserved}}}],current=nodes.map(n=>({hash:n.nativeHash,authoring:{authorData:n.authorData}})),before=plain({root:e.get(),nodes,target,current});assert.throws(()=>e.F.preflightObjects({authorData:envelope([]),objects:target},current),/retired/i);assert.deepEqual(plain({root:e.get(),nodes,target,current}),before);});
});
}

{
const html=await readIndex();
const lifecycleCore=await loadActualBrowserFrameWasmCore();
function lifecycleEnvironment({initial=true,elementMode='object'}={}){
 const service=codecSource+'const FrameValue=createFrameHashCodec().values;'+keySource+slice(html,'const FrameAuthorData=(()=>{','const FrameDocumentation='),ai=extractFunction(html,'initializeFrameAI'),listener=slice(html,"FrameViewWindows.onWindow('frame-engine-scene',e=>{","FrameViewWindows.onWindow('frame-engine-selection'"),dispose=extractFunction(html,'disposeScene'),event=extractFunction(html,'canonicalMeshIndices')+'\n'+slice(html,'function nativeSceneEvent(','function nativeSceneStats(name){'),load=extractFunction(html,'loadHash'),fresh=extractFunction(html,'newFile'),startup=slice(html,'async function start(){','let lastImportReport=null;'),fileTask=line(html,'frameNativeFileTask=(run,'),settleDocument=extractFunction(ai,'settleDocument'),call=extractFunction(ai,'call'),schemas=slice(ai,'const fail=(code,message)=>','const runBatch =');
 const code=`
 let mode='ok',strictSettle=false,settlements=0,ordinaryRuns=0,disposed=0,rendered=0,completedEvents=0,listenerErrors=[],allocation=0;
 let replicaAuthoringIndexCache=null,objectPickCycle=null,objectSelectionOccurrence=null;
 const cancelReplicaPublication=()=>{};
 // The extracted lifecycle awaits the external WASM service and clears the
 // patch ownership set; their implementations are outside these CPU probes.
 const FrameWasmCore=commandService;
 const H='a'.repeat(32),record={id:'c'.repeat(32),revision:0,name:'inert',kind:'source',refs:[],payload:{language:'text',text:'same source'}},data={version:1,revision:0,records:[record]},globals=()=>({version:1,frame:0,total:120,materials:[],authorData:structuredClone(data)}),nativeOwner=()=>({hash:H,type:0,name:'Owner',flags:3,parent:null,tags:[],authoring:{version:1,tags:[],animation:[],authorData:structuredClone(data)}});
 const makeScene=()=>({meshes:[],records:new Map([['root',{id:'root',type:7,value:globals()}]]),specs:[nativeOwner()]});
 let scene=initial?makeScene():null,nodes=[],renderer={device:{queue:{onSubmittedWorkDone:async()=>{}}}},nativeIOBusy=false,undoBusy=false,frameUITransaction=0,numericSession=null,treeGesture=null,tail=Promise.resolve(),sequence=0,selected=new Set(),selectedTags=new Set(),selectedTag=null,focusId=null,anchorId=null,frameChannels=new Map(),frameChannelSelection=[],timelineFrame=0,timelineTotal=120,sceneFileName='',sceneFileHandle=null,appearanceSignature='',navigationSurfaces=new Map(),sceneFrameDirty=false,displayUnitIndex=2,rescaleUnitIndex=2,selectionScope='objects',objectSelection=[],componentPivot=null,selectionSignature='',lastImportReport=null,lastSavedFormat=null,selectedMesh=null,selectedMeshes=[],selectionBox=null,coordinateCache=null,measurementCache=null;
 const frameCurves={ranges:new Map(),timeSeen:new Map()},cameraNavigationRevisions=new Map(),FrameProjectFile={reset(){}},frameChangedMaterials=new Set(),frameShareBoundMaterials=()=>{},frameClearImportNotice=()=>{},frameImportNotice=()=>{},clearPatchPreview=()=>{},nativePlanningYield=()=>async()=>{},animationPending=new Map(),animationSamples=new Map(),replicaPlacements=new Map(),surfaceSamplers=new Map(),morphStates=new Map(),splineMaterialOrigins=new Map(),polygonTools={},heldPointers=new Set(),boxDrag=null,drag=null,api={ready:Promise.resolve(),transforming:false},FrameHash={K:{parameters:'root'},T:{text:7}},canvas={dataset:{ready:initial?'true':'loading'}},status={},units=['','','mm'],location={href:'https://example.test/frame/?empty=1',hash:''};
 const controls=new Map(),control=id=>{if(!controls.has(id))controls.set(id,{classList:{remove(){}},_sync(){},remove(){}});return controls.get(id);},$=control,document={getElementById:control},handlers=new Map(),CustomEvent=class{constructor(type,options){this.type=type;this.detail=options.detail;}},window={addEventListener:(type,fn)=>handlers.set(type,fn),dispatchEvent:e=>{const fn=handlers.get(e.type);if(fn)try{fn(e);}catch(error){listenerErrors.push(error.message);}return true;},frameDocumentation:{reset(){if(mode==='docs-listener')throw Error('Docs listener failed');}}};
 const FrameViewWindows={onWindow:(...args)=>window.addEventListener(...args)},frameSetSceneFileName=name=>{sceneFileName=name;};
 const FrameMorph={closePose(){}},FramePluginRecords={collect(){}},definitions={},FramePlugins={hooks:()=>[],loadUsed:async()=>{},owner:()=>null,referenceField:()=>false},FrameGeometry={endOutline:async()=>{}},FrameSpline={flush:async()=>{}};
 const FrameDocumentation={normalize:x=>x},frameInstallMaterialState=()=>{},frameRestoreChannels=()=>{},frameUIMaterialSlots=()=>new Map(),frameUITags=x=>x||[],create=(type,parent,name)=>{const n={id:'n'+(nodes.length+1),type,parent,name,tags:[],params:{}};nodes.push(n);return n;},frameRestoreAuthoring=(n,a)=>{if(mode==='listener')throw Error('Owner installation failed');n.authorData=a?.authorData;},render=()=>{if(mode==='render-listener')throw Error('Render listener failed');rendered++;if(mode==='async-plugin')return new Promise(()=>{});};
 const publishTopology=()=>{},syncPoseWorld=()=>{},updateSplineVisibility=async()=>{},clearSplineDisplays=()=>{},releaseAppearance=value=>{if(value===scene)disposed++;if(mode==='dispose')throw Error('Disposal began then failed');},releaseGPU=()=>{},disposeMesh=()=>{},disposeSurfaceSampler=()=>{},clearBoxSelection=()=>{},clearPickGroups=()=>{},clearFeatureDraws=()=>{},endPolygonTool=()=>{},appearanceLibrary=()=>null,nativeObjects=()=>scene.specs||[],nativeSceneStats=()=>{},nativeIOStart=()=>{nativeIOBusy=true;return ()=>{};},nativeIOEnd=()=>{nativeIOBusy=false;},fileOperationError=error=>{canvas.dataset.operationError=error.message;},selectionQueue=Promise.resolve(),editSerial=Promise.resolve(),timelineWork=Promise.resolve(),clearEdits=async()=>{},getRenderer=async()=>{if(mode==='renderer')throw Error('Renderer unavailable before disposal');return renderer;},checkSession=()=>{},sceneFromMeshes=()=>{allocation++;if(mode==='allocation')throw Error('Allocation failed');return {meshes:[],records:new Map(),specs:[]};},installNativeRecords=objects=>{if(mode==='install'||mode==='abort-after')throw Object.assign(Error('Native installation failed after disposal'),{name:mode==='abort-after'?'AbortError':'Error'});scene.specs=structuredClone(objects);},uploadPolygonSets=()=>{if(mode==='polygons')throw Error('Polygon install failed');},resetView=()=>{},applyNativeCamera=()=>{},setVisibility=()=>{},draw=async()=>{},stop=()=>{},renderStop=()=>{},setTimelineLoop=()=>{},frameSyncEngineVisibility=()=>{},commit=fn=>fn(),json=plain,copy=structuredClone;
 const nativeDecodePlan=async()=>{if(mode==='preflight'||mode==='abort-before')throw Object.assign(Error('Preflight stopped'),{name:mode==='abort-before'?'AbortError':'Error'});if(mode==='await-preflight')await waitGate;return {objects:[nativeOwner()],records:new Map([['root',{id:'root',type:7,value:globals()}]]),appearance:{ids:new Set()},meshes:0};};
 let waitGate=Promise.resolve(),releaseGate=()=>{};const gate=()=>{waitGate=new Promise(resolve=>releaseGate=resolve);};
 ${service}
 FrameAuthorData.attach(()=>scene?.records.get('root')?.value?.authorData||null,value=>{const g=scene.records.get('root')?.value||{};g.authorData=value;scene.records.set('root',{type:FrameHash.T.value,value:g});});
 ${dispose}
 ${listener}
 ${event}
 ${load}
 ${fresh}
 ${startup}
 ${schemas}
 let frameNativeFileTask,objectActionQueue=Promise.resolve();const clipboardSerial=Promise.resolve(),appearanceQueue=Promise.resolve(),replicaQueue=Promise.resolve(),animationSerial=Promise.resolve();
 const tools=new Map([['authorData.get',{authoringData:true,dataOnly:true,annotations:{readOnlyHint:true},run:a=>FrameAuthorData.get(a.owner)}],['authorData.replace',{authoringData:true,dataOnly:false,inputSchema:{type:'object',properties:{},additionalProperties:true},annotations:{readOnlyHint:false},run:a=>FrameAuthorData.replace(a.owner,a.expected,a.records)}]]),settle=async()=>{settlements++;if(strictSettle&&(!scene||FrameAuthorData.ready===false))throw Error('Cannot settle partial document');};
 tools.set('scene.new',{authoringData:false,dataOnly:false,annotations:{readOnlyHint:false},run:()=>newFile()});
 tools.set('ordinary.mutate',{authoringData:false,dataOnly:false,annotations:{readOnlyHint:false},run:()=>++ordinaryRuns});
 tools.set('scene.open',{authoringData:false,dataOnly:false,annotations:{readOnlyHint:false},run:()=>loadHash({name:'same.hash',size:1})});
 const docs={get:()=>({version:'fixture:0'})};
 ${slice(html,'let documentationWindow=null;','      async function settleDocument')}
 for(const [name,tool] of tools){
   const [operation,,inputSchema]=commandCatalog[name==='ordinary.mutate'?'animation.pause':name];
   Object.assign(tool,{operation,inputSchema});
 }
 ${settleDocument}
 ${fileTask}
 ${call}
 if(initial)nativeSceneEvent('initial.hash');
 return {FrameAuthorData,loadHash,newFile,start,call,get scope(){return selectionScope;},fileTask:(run,options)=>frameNativeFileTask(run,options),strict:v=>strictSettle=v,queueDrain(){let reject;objectActionQueue=new Promise((_,r)=>reject=r);return ()=>reject(Error('retired work failed'));},queueGate(){let release;tail=new Promise(resolve=>release=resolve);return release;},get scene(){return scene;},get nodes(){return nodes;},get state(){return {settlements,ordinaryRuns,epoch:FrameAuthorData.epoch,ready:FrameAuthorData.ready,disposed,rendered,allocation,nativeIOBusy,listenerErrors:[...listenerErrors],records:scene?[...scene.records]:null,nodes:structuredClone(nodes)};},mode:v=>mode=v,gate,release:()=>releaseGate(),event:()=>nativeSceneEvent('manual.hash'),disposeOther:()=>disposeScene({meshes:[],records:new Map()}),setPartial:()=>{scene=makeScene();}};
 `;
 return new Function('initial','crypto','plain','elementMode','commandService',code)(initial,webcrypto,plain,elementMode,lifecycleCore);
}
await suite('independent-open-lifecycle-probes',html,async check=>{
 for(const [elementMode,scope] of [['object','objects'],['vertex','components'],['edge','components'],['polygon','components']]){
  await check('New initializes selection scope in '+elementMode+' mode',async()=>{
   const e=lifecycleEnvironment({elementMode});
   await e.call('scene.new',{});
   assert.equal(e.scope,scope);
  });
 }
 for(const mode of ['preflight','renderer','abort-before'])await check('Failure before disposal preserves current authoring readiness and CAS: '+mode,async()=>{const e=lifecycleEnvironment(),old=await e.call('authorData.get',{owner:'scene'}),scene=e.scene;e.mode(mode);await assert.rejects(e.loadHash({name:'same.hash',size:1}));assert.equal(e.scene,scene);assert.equal(e.state.disposed,0);assert.equal(e.state.nativeIOBusy,false);assert.deepEqual(await e.call('authorData.get',{owner:'scene'}),old);e.mode('ok');await assert.doesNotReject(e.call('authorData.replace',{owner:'scene',expected:{epoch:old.epoch,revision:old.data.revision},records:old.data.records}));});
 for(const mode of ['install','polygons','abort-after','dispose','allocation'])await check('Failure after disposal rejects stale and partial metadata: '+mode,async()=>{const e=lifecycleEnvironment(),old=await e.call('authorData.get',{owner:'scene'});e.mode(mode);await assert.rejects(e.loadHash({name:'same.hash',size:1}));assert.ok(e.state.disposed>=1);assert.notEqual(e.state.epoch,old.epoch);assert.equal(e.state.nativeIOBusy,false);await assert.rejects(e.call('authorData.get',{owner:'scene'}),x=>x.code==='NOT_READY');await assert.rejects(e.call('authorData.replace',{owner:'scene',expected:{epoch:old.epoch,revision:old.data.revision},records:old.data.records}),x=>x.code==='NOT_READY'||x.code==='CONFLICT');});
 for(const mode of ['listener','render-listener','docs-listener'])await check('DOM-swallowed scene-install exception cannot publish metadata readiness: '+mode,async()=>{const e=lifecycleEnvironment();e.mode(mode);try{await e.loadHash({name:'same.hash',size:1});}catch{}assert.equal(e.state.listenerErrors.length,1);await assert.rejects(e.call('authorData.get',{owner:'scene'}),x=>x.code==='NOT_READY');});
 await check('Successful identical reopen always gets fresh epoch and rejects earlier CAS',async()=>{const e=lifecycleEnvironment(),a=await e.call('authorData.get',{owner:'scene'});await e.loadHash({name:'same.hash',size:1});const b=await e.call('authorData.get',{owner:'scene'});await e.loadHash({name:'same.hash',size:1});const c=await e.call('authorData.get',{owner:'scene'});assert.deepEqual(a.data,b.data);assert.deepEqual(b.data,c.data);assert.equal(new Set([a.epoch,b.epoch,c.epoch]).size,3);await assert.rejects(e.call('authorData.replace',{owner:'scene',expected:{epoch:b.epoch,revision:b.data.revision},records:b.data.records}),x=>x.code==='CONFLICT');});
 await check('Replacement Open recovers from failed partial scene without restoring stale epoch',async()=>{const e=lifecycleEnvironment(),old=await e.call('authorData.get',{owner:'scene'});e.mode('install');await assert.rejects(e.loadHash({name:'same.hash',size:1}));e.mode('ok');await e.loadHash({name:'same.hash',size:1});const current=await e.call('authorData.get',{owner:'scene'});assert.notEqual(current.epoch,old.epoch);assert.deepEqual(current.data,old.data);});
 await check('New recovers from failed partial scene with fresh empty authoring data',async()=>{const e=lifecycleEnvironment(),old=await e.call('authorData.get',{owner:'scene'});e.mode('install');await assert.rejects(e.loadHash({name:'same.hash',size:1}));e.mode('ok');await e.newFile();const current=await e.call('authorData.get',{owner:'scene'});assert.notEqual(current.epoch,old.epoch);assert.deepEqual(current.data.records,[]);});
 await check('Initial startup is unready before installation and ready after native scene event',async()=>{const e=lifecycleEnvironment({initial:false});await assert.rejects(e.call('authorData.get',{owner:'scene'}),x=>x.code==='NOT_READY');await e.start();assert.deepEqual((await e.call('authorData.get',{owner:'scene'})).data.records,[]);assert.equal(e.state.listenerErrors.length,0);});
 await check('Disposing a non-current failed candidate does not invalidate the active document',async()=>{const e=lifecycleEnvironment(),old=await e.call('authorData.get',{owner:'scene'});e.disposeOther();assert.deepEqual(await e.call('authorData.get',{owner:'scene'}),old);});
 await check('Initial allocated scene remains unavailable until actual metadata installation completes',async()=>{const e=lifecycleEnvironment({initial:false});e.setPartial();await assert.rejects(e.call('authorData.get',{owner:'scene'}),x=>x.code==='NOT_READY');e.event();assert.equal((await e.call('authorData.get',{owner:'scene'})).data.records.length,1);});
 await check('Metadata installation readiness does not await unrelated asynchronous plugin work',async()=>{const e=lifecycleEnvironment();e.mode('async-plugin');await e.loadHash({name:'same.hash',size:1});assert.equal((await e.call('authorData.get',{owner:'scene'})).data.records.length,1);});
 await check('Native IO rejects metadata while replacement preflight is pending',async()=>{const e=lifecycleEnvironment();e.mode('await-preflight');e.gate();const opening=e.loadHash({name:'same.hash',size:1});await Promise.resolve();await Promise.resolve();await assert.rejects(e.call('authorData.get',{owner:'scene'}),x=>x.code==='BUSY');e.release();await opening;await assert.doesNotReject(e.call('authorData.get',{owner:'scene'}));});
 await check('Pre-admitted source mutation cannot reuse CAS after identical Open',async()=>{const e=lifecycleEnvironment(),old=await e.call('authorData.get',{owner:'scene'}),release=e.queueGate(),pending=e.call('authorData.replace',{owner:'scene',expected:{epoch:old.epoch,revision:old.data.revision},records:old.data.records});await e.loadHash({name:'same.hash',size:1});release();await assert.rejects(pending,x=>x.code==='CONFLICT');});
 await check('Real native replacement task recovers non-null partial scene without settling it',async()=>{const e=lifecycleEnvironment();e.mode('install');await assert.rejects(e.loadHash({name:'same.hash',size:1}));e.mode('ok');e.strict(true);await e.fileTask(()=>e.loadHash({name:'same.hash',size:1}),{replace:true});await assert.doesNotReject(e.call('authorData.get',{owner:'scene'}));});
 await check('Native Save/Merge task cannot use the replacement recovery bypass',async()=>{const e=lifecycleEnvironment();e.mode('install');await assert.rejects(e.loadHash({name:'same.hash',size:1}));e.mode('ok');e.strict(true);let ran=0;await assert.rejects(e.fileTask(()=>ran++,{replace:false}));assert.equal(ran,0);});
 for(const name of ['scene.new','scene.open'])await check('Public '+name+' replacement command recovers unavailable authoring state',async()=>{const e=lifecycleEnvironment();e.mode('allocation');await assert.rejects(e.loadHash({name:'same.hash',size:1}));e.mode('ok');e.strict(true);await e.call(name,{});await assert.doesNotReject(e.call('authorData.get',{owner:'scene'}));});
 await check('Healthy native and public replacement paths still settle before and after work',async()=>{const e=lifecycleEnvironment(),before=e.state.settlements;await e.fileTask(()=>e.newFile(),{replace:true});assert.equal(e.state.settlements,before+2);await e.call('scene.open',{});assert.equal(e.state.settlements,before+4);});
 await check('Replacement recovery drains prior queues and tolerates retired work rejection',async()=>{const e=lifecycleEnvironment();e.mode('install');await assert.rejects(e.loadHash({name:'same.hash',size:1}));e.mode('ok');const release=e.queueDrain();let ran=0;const recovery=e.fileTask(async()=>{ran++;return e.newFile();},{replace:true});for(let i=0;i<30;i++)await Promise.resolve();assert.equal(ran,0);release();await recovery;assert.equal(ran,1);await assert.doesNotReject(e.call('authorData.get',{owner:'scene'}));});
 await check('Ordinary command cannot mutate partial document at intake or after queue admission',async()=>{const e=lifecycleEnvironment(),release=e.queueGate(),queued=e.call('ordinary.mutate',{});e.mode('install');await assert.rejects(e.loadHash({name:'same.hash',size:1}));release();await assert.rejects(queued,x=>x.code==='NOT_READY');await assert.rejects(e.call('ordinary.mutate',{}),x=>x.code==='NOT_READY');assert.equal(e.state.ordinaryRuns,0);});
 await check('Public replacement commands retain native IO exclusion',async()=>{const e=lifecycleEnvironment();e.mode('await-preflight');e.gate();const opening=e.loadHash({name:'same.hash',size:1});await Promise.resolve();await Promise.resolve();for(const command of ['scene.new','scene.open'])await assert.rejects(e.call(command,{}),x=>x.code==='BUSY');e.release();await opening;});
 await check('Pre-disposal cancelled native Open leaves old readable sources and CAS usable',async()=>{const e=lifecycleEnvironment(),old=await e.call('authorData.get',{owner:'scene'});e.mode('abort-before');await assert.rejects(e.fileTask(()=>e.loadHash({name:'same.hash',size:1}),{replace:true}),x=>x.name==='AbortError');assert.deepEqual(await e.call('authorData.get',{owner:'scene'}),old);e.mode('ok');await e.call('authorData.replace',{owner:'scene',expected:{epoch:old.epoch,revision:old.data.revision},records:old.data.records});});
 await check('Failed empty startup can recover through public New',async()=>{const e=lifecycleEnvironment({initial:false});e.mode('renderer');await assert.rejects(e.start());await assert.rejects(e.call('authorData.get',{owner:'scene'}),x=>x.code==='NOT_READY');e.mode('ok');e.strict(true);await e.call('scene.new',{});assert.deepEqual((await e.call('authorData.get',{owner:'scene'})).data.records,[]);});

});
}

return {pass:checks.every(r=>r.pass),indexSHA256:sha(frozenHTML),groups,checks,elapsedMs:performance.now()-started,browserVerified:false,gpuVerified:false,sceneProgramsExecuted:false,scope:'Independent CPU native-extraction regressions; no complete UI/GPU/application qualification.'};
}

// Scene data docs barrier
export async function sceneDataDocsBarrierChecks() {
  const commandCore=await loadActualBrowserFrameWasmCore();
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Execute the shipped FIFO and registry admission with controllable Doc leases.
// Native data validation/history are covered by the companion data suites.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const ai=extractFunction(html,'initializeFrameAI');
const fragment=(a,b='\n')=>b==='\n'?extractStatement(ai,a):extractBetween(ai,a,b);
const queue=fragment('let documentationWindow=null;','async function settleDocument'),call=extractFunction(ai,'call');
const deferred=()=>{let resolve,reject;const promise=new Promise((a,b)=>{resolve=a;reject=b;});return {promise,resolve,reject};};
const tick=async()=>{for(let i=0;i<100;i++)await Promise.resolve();};
function env(){
 const events=[],c={frameBatchContext:null,FrameWasmCore:commandCore,copy:structuredClone,events,tail:Promise.resolve(),sequence:0,nativeIOBusy:false,scene:{},FrameAuthorData:{ready:true,json:x=>structuredClone(x),busy:false},undoBusy:false,frameUITransaction:0,numericSession:null,treeGesture:null,api:{ready:Promise.resolve(),transforming:false},heldPointers:new Set(),boxDrag:null,drag:null,docs:{get:()=>({version:'epoch:0'})},tools:new Map(),validate:()=>{},json:x=>structuredClone(x),fail:(code,message)=>{throw Object.assign(Error(message),{code});},settle:async()=>{events.push('settle');},window:{dispatchEvent:()=>{}},CustomEvent:class{},canvas:{dataset:{ready:'true'}},objectActionQueue:Promise.resolve(),clipboardSerial:Promise.resolve(),selectionQueue:Promise.resolve(),editSerial:Promise.resolve(),appearanceQueue:Promise.resolve(),replicaQueue:Promise.resolve(),animationSerial:Promise.resolve()};
 vm.createContext(c);
 vm.runInContext(queue+fragment('async function settleDocument(replace=false)')+'\n'+fragment('frameNativeFileTask=(run,')+'\n'+call+'\nfunction popup(value){documentationWindow=value;}',c);
 const catalogue=vm.runInContext('commandCatalog',c);
 c.register=(name,run,{authoringData=false,dataOnly=false}={})=>{
  const [operation,,inputSchema]=catalogue[name];
  c.tools.set(name,{operation,inputSchema,annotations:{readOnlyHint:dataOnly},authoringData,dataOnly,run});
 };
 c.register('authorData.get',()=>{events.push('data-read');return 'data';},{authoringData:true,dataOnly:true});
 c.register('fields.write',()=>{events.push('field-write');return 'written';},{authoringData:true});
 c.register('docs.update',()=>{events.push('doc-write');return 'saved';});
 c.register('scene.new',()=>{events.push('replace');c.FrameAuthorData.ready=true;return 'new';});
 return c;
}
const checks=[];
async function check(name,fn){const start=performance.now();try{await fn();const elapsedMs=performance.now()-start;assert.ok(elapsedMs<1000);checks.push({name,pass:true,elapsedMs,budgetMs:1000});}catch(e){checks.push({name,pass:false,error:e.stack});}}
const fieldArgs={writes:[{owner:'a'.repeat(32),field:'name',value:'Edit',epoch:'epoch',revision:0}]};
await check('Doc replacement seal reserves FIFO ahead of data read and field write',async()=>{
 const c=env(),gate=deferred();c.popup({seal:async()=>{c.events.push('seal');await gate.promise;return {verify(){c.events.push('verify');},release(){c.events.push('release');}};}});
 const file=c.call('scene.new');await tick();const read=c.call('authorData.get',{owner:'scene'}),write=c.call('fields.write',fieldArgs);await tick();
 assert.deepEqual(c.events,['settle','seal']);gate.resolve();await Promise.all([file,read,write]);
 assert.ok(c.events.indexOf('release')<c.events.indexOf('data-read'));assert.ok(c.events.indexOf('data-read')<c.events.indexOf('field-write'));assert.equal(c.events.filter(x=>x==='field-write').length,1);
});
await check('Verified popup bridge drains inside Save barrier without waiting on itself',async()=>{
 const c=env();c.popup({seal:async({mode})=>{assert.equal(mode,'save');c.events.push('seal');await c.call('docs.update',{version:'d:0',text:'Doc'},()=>{});return {verify(){c.events.push('verify');},release(){}};}});
 await c.frameNativeFileTask(async()=>c.events.push('save'));
 assert.ok(c.events.indexOf('doc-write')<c.events.indexOf('save'));assert.ok(c.events.indexOf('verify')<c.events.indexOf('save'));
});
await check('Rejected seal cancels replacement then permits queued metadata without stale effects',async()=>{
 const c=env(),gate=deferred();c.popup({seal:async()=>{await gate.promise;throw Error('draft conflict');}});
 const file=assert.rejects(c.call('scene.new'),/draft conflict/);await tick();const read=c.call('authorData.get',{owner:'scene'});gate.resolve();await file;assert.equal(await read,'data');assert.ok(!c.events.includes('replace'));
});
await check('Queued data operation rechecks native authoring readiness after failed replacement',async()=>{
 const c=env(),gate=deferred();c.register('scene.new',async()=>{await gate.promise;c.FrameAuthorData.ready=false;throw Error('install failed');});
 const file=assert.rejects(c.call('scene.new'),/install failed/);await tick();const read=assert.rejects(c.call('authorData.get',{owner:'scene'}),e=>e.code==='NOT_READY');gate.resolve();await Promise.all([file,read]);assert.ok(!c.events.includes('data-read'));
});
await check('File prepare remains before Doc seal and native publication',async()=>{
 const c=env();c.popup({seal:async()=>{c.events.push('seal');return {verify(){},release(){}};}});
 await c.frameNativeFileTask(async()=>c.events.push('save'),{prepare:async()=>c.events.push('prepare')});assert.deepEqual(c.events,['settle','prepare','seal','save','settle']);
});
await check('Batch seals Doc once and runs nested commands before the next FIFO reader',async()=>{
 const c=env();c.register('api.batch',async a=>{for(const command of a.commands)await c.tools.get(command.name).run(command.args);});
 c.popup({seal:async({mode})=>{assert.equal(mode,'save');c.events.push('seal');await c.call('docs.update',{version:'d:0',text:'Doc'},()=>{});return {verify(){},release(){c.events.push('release');}};}});
 const batch=c.call('api.batch',{commands:[{name:'fields.write',args:fieldArgs},{name:'fields.write',args:fieldArgs}]}),read=c.call('authorData.get',{owner:'scene'});await Promise.all([batch,read]);
 assert.equal(c.events.filter(x=>x==='seal').length,1);assert.equal(c.events.filter(x=>x==='field-write').length,2);assert.ok(c.events.indexOf('doc-write')<c.events.indexOf('field-write'));assert.ok(c.events.lastIndexOf('field-write')<c.events.indexOf('data-read'));assert.ok(c.events.indexOf('release')<c.events.indexOf('data-read'));
});
const report={pass:checks.every(x=>x.pass),checks,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};
await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/scene-data-docs-barrier.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify(report,null,2));if(!report.pass)process.exitCode=1;
    return finalizeCapturedScript("sceneDataDocsBarrier", _logs, _exitCode);
  })();
}

// Scene parameters
export async function sceneParametersChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Shipped scalar parameter resolver/registry, no browser or GPU substitution.

const aiSource=extractFunction(html,'initializeFrameAI');
const aiFragment=(a,b)=>b?extractBetween(aiSource,a,b):extractStatement(aiSource,a);
const defs=()=>new Function(fragment('const boltLabels =')+fragment('const approximation =','const generatorTypes =')+';return definitions;')();
const manifests=await Promise.all(JSON.parse(await readFile(new URL('../plugins/index.json',import.meta.url))).map(p=>readFile(new URL('../plugins/'+p,import.meta.url),'utf8').then(JSON.parse)));
const A='a'.repeat(32),B='b'.repeat(32),Z='f'.repeat(32),id=i=>i.toString(16).padStart(32,'0');
function env(type='cube',params={'size x':12,'size y':20,'size z':30}){
 const definitions=defs(),types=new Map();for(const manifest of manifests)for(const object of manifest.objects){definitions[object.type]=[object.name,'plugin:'+manifest.id,object.fields];types.set(object.type,{manifest,loaded:false});}
 const referenceField=new Function('types',fragment('function referenceField(type,key)')+';return referenceField;')(types);
 const FramePlugins={owner:n=>types.get(n.type),referenceField,loadUsed(){throw Error('must not load');},flush(){throw Error('must not flush');}};
 let commits=0;const nodes=[{nativeHash:A,name:'Owner',visible:true,type,params}],rt=authorRuntime({nodes,definitions,FramePlugins,timelineFrame:17,commit:fn=>{commits++;fn();}});let root=null;rt.FrameAuthorData.attach(()=>root,v=>root=v);rt.FrameAuthorData.installed();
 return {...rt,definitions,FramePlugins,types,nodes,get commits(){return commits;},setRoot(v){root=v;}};
}
const checks=[],timings=[];async function check(name,fn,budgetMs=1500){const start=performance.now();try{await fn();const elapsedMs=performance.now()-start;assert.ok(elapsedMs<budgetMs,elapsedMs+' >= '+budgetMs);checks.push({name,pass:true,elapsedMs,budgetMs});}catch(e){checks.push({name,pass:false,error:e.stack});}}
await check('Actual native tuple schema retains exact spaced key, type, current value and honest units',()=>{const e=env(),f=e.fields.read(A,'param:size x');assert.equal(f.value,12);assert.equal(f.label,'size x');assert.equal(f.type,'number');assert.equal(f.access,'read-write');assert.equal(f.phase,'authoring');assert.equal(f.revision,0);assert.equal(f.observedFrame,17);assert.equal(f.unit,'mm');assert.equal(f.unitKnown,true);assert.equal(f.runtimeLoaded,true);assert.equal(f.schemaAvailable,true);assert.equal(f.availability,'available');});
await check('Metadata field descriptors and writable transaction stay unchanged',()=>{const e=env(),f=e.fields.read(A,'name');assert.equal(f.phase,'authoring');assert.equal(f.access,'read-write');assert.equal(f.revision,0);assert.ok(!Object.hasOwn(f,'observedFrame'));e.fields.write([{owner:A,field:'name',value:'Next',epoch:f.epoch,revision:f.revision}]);assert.equal(e.nodes[0].name,'Next');assert.equal(e.commits,1);});
await check('Every actual lazy manifest schema uses native classifier and reads without activation',()=>{for(const m of manifests)for(const o of m.objects){const params=Object.fromEntries(Object.entries(o.fields).map(([k,v])=>[k,Array.isArray(v)?v[0]:v])),e=env(o.type,params),list=e.fields.list(A);for(const [k,v]of Object.entries(o.fields)){const field='param:'+k,got=list.fields.find(f=>f.field===field);if(k==='object'||e.FramePlugins.referenceField(o.type,k)){assert.equal(got,undefined);continue;}assert.ok(got,field);assert.equal(got.runtimeLoaded,false);assert.equal(got.schemaAvailable,true);assert.equal(got.value,params[k]);assert.equal(got.availability,'available');}assert.equal(e.types.get(o.type).loaded,false);assert.equal(e.commits,0);}});
await check('Runtime loaded state is separate from schema and value availability',()=>{const e=env(manifests[0].objects[0].type,{}),field=e.fields.list(A).fields.find(f=>f.field.startsWith('param:'));assert.ok(field);assert.equal(field.availability,'missing-value');assert.equal(field.schemaAvailable,true);assert.equal(field.runtimeLoaded,false);e.types.get(e.nodes[0].type).loaded=true;assert.equal(e.fields.read(A,field.field).runtimeLoaded,true);});
await check('Mixed primitive enums preserve string-number identity and reject out-of-enum value',()=>{const e=env('synthetic',{mode:1});e.definitions.synthetic=['Synthetic','plugin:synthetic',{mode:['1',1,'Other']}];let f=e.fields.read(A,'param:mode');assert.deepEqual(f.enum,['1',1,'Other']);assert.deepEqual(f.type,['string','number']);assert.equal(f.value,1);e.nodes[0].params.mode='1';assert.equal(e.fields.read(A,'param:mode').value,'1');e.nodes[0].params.mode=2;f=e.fields.read(A,'param:mode');assert.equal(f.availability,'invalid-value');assert.ok(!Object.hasOwn(f,'value'));});
await check('Native object and plugin reference string keys are excluded; declared text survives',()=>{const e=env('cloner',{object:B});assert.throws(()=>e.fields.read(A,'param:object'),x=>x.code==='UNSUPPORTED');const manifest={id:'synthetic',objects:[{type:'synthetic',fields:{link:'',text:''},textFields:['text']}]};e.types.set('synthetic',{manifest,loaded:false});e.definitions.synthetic=['Synthetic','plugin:synthetic',manifest.objects[0].fields];e.nodes[0].type='synthetic';e.nodes[0].params={link:B,text:'literal '+B};assert.throws(()=>e.fields.read(A,'param:link'),x=>x.code==='UNSUPPORTED');assert.equal(e.fields.read(A,'param:text').value,'literal '+B);});
await check('Preserved unknown plugin never borrows placeholder native schema',()=>{const e=env();e.nodes[0].ignoredAuthoring={plugin:{id:'missing',type:'cube',params:{'size x':900}}};assert.deepEqual(e.fields.list(A).fields.map(f=>f.field),['name','visible']);assert.throws(()=>e.fields.read(A,'param:size x'),x=>x.code==='UNSUPPORTED');});
await check('Exact case, colon and key-length boundary are stable',()=>{const ok='k'.repeat(122),long='k'.repeat(123),e=env('synthetic',{'My: key':7,[ok]:8,[long]:9});e.definitions.synthetic=['Synthetic','plugin:synthetic',{'My: key':1,[ok]:1,[long]:1}];assert.equal(e.fields.read(A,'param:My: key').value,7);assert.equal(e.fields.read(A,'param:'+ok).value,8);assert.throws(()=>e.fields.read(A,'param:my: key'));assert.equal(e.fields.read(A,'param:'+long).value,9);});
await check('Definition and value getters are never invoked; invalid values do not become defaults',()=>{const e=env(),s=env('synthetic',{ok:1});s.definitions.synthetic=['Synthetic','plugin:synthetic',{ok:1}];let hits=0;Object.defineProperty(s.definitions.synthetic[2],'getter',{enumerable:true,get(){hits++;throw Error('schema getter');}});Object.defineProperty(e.nodes[0].params,'size x',{enumerable:true,get(){hits++;throw Error('value getter');}});assert.equal(e.fields.read(A,'param:size x').availability,'invalid-value');assert.ok(!s.fields.list(A).fields.some(f=>f.field==='param:getter'));assert.equal(hits,0);for(const value of [NaN,Infinity,'12',{},undefined,()=>1]){Object.defineProperty(e.nodes[0].params,'size y',{value,enumerable:true,configurable:true});const f=e.fields.read(A,'param:size y');assert.equal(f.availability,'invalid-value');assert.ok(!Object.hasOwn(f,'value'));}delete e.nodes[0].params['size z'];const missing=e.fields.read(A,'param:size z');assert.equal(missing.availability,'missing-value');assert.ok(!Object.hasOwn(missing,'value'));});
await check('Own-data scalar and enum validation rejects malformed Unicode, holes, accessors and nonfinite options',()=>{let hits=0;const accessor=[1,2];Object.defineProperty(accessor,'1',{get(){hits++;return 2;}});const e=env('synthetic',{text:'\ud800',bool:'true'});e.definitions.synthetic=['Synthetic','plugin:synthetic',{text:'',bool:true,hidden:1,broken:'\ud800',enum:[1,Infinity],hole:[,1],getter:accessor}];Object.defineProperty(e.nodes[0].params,'hidden',{value:9});assert.equal(e.fields.read(A,'param:text').availability,'invalid-value');assert.equal(e.fields.read(A,'param:bool').availability,'invalid-value');assert.equal(e.fields.read(A,'param:hidden').availability,'invalid-value');for(const key of ['broken','enum','hole','getter'])assert.throws(()=>e.fields.read(A,'param:'+key));assert.equal(hits,0);});
await check('Batch preserves order and duplicates, reports absent/ambiguous owners and unavailable values',()=>{const e=env();e.nodes.push({...e.nodes[0],nativeHash:B},{...e.nodes[0],nativeHash:B});delete e.nodes[0].params['size z'];e.nodes[0].params['size y']=Infinity;const keys=[[A,'param:size x'],[Z,'name'],[B,'visible'],[A,'unknown'],[A,'param:size y'],[A,'param:size z'],[A,'param:size x']],result=e.fields.readBatch(keys.map(([owner,field])=>({owner,field})));assert.deepEqual(result.items.map(f=>f.availability),['available','missing-owner','ambiguous-owner','unsupported-field','invalid-value','missing-value','available']);assert.equal(result.items[0].value,12);for(const f of result.items.slice(1,-1))assert.ok(!Object.hasOwn(f,'value'));assert.ok(result.items.every(f=>f.epoch===result.epoch));assert.equal(result.observedFrame,17);});
await check('Malformed and stale epoch batches reject the entire read without mutations',()=>{const e=env(),F=e.fields;for(const reads of [[],[{owner:'scene',field:'name'}],[{owner:A,field:''}],[{owner:A,field:'\ud800'}],[{owner:A,field:'name',extra:1}]])assert.throws(()=>F.readBatch(reads),x=>x.code==='INVALID_ARGUMENT');assert.throws(()=>F.readBatch([{owner:A,field:'name'}],'stale'),x=>x.code==='CONFLICT');assert.equal(e.commits,0);});
await check('Typed reference inspect and direct/batch reads use identical availability',()=>{const e=env();delete e.nodes[0].params['size y'];e.nodes[0].params['size z']=NaN;const fields=['param:size x','param:size y','param:size z','param:unknown','name'];e.setRoot({version:1,revision:0,records:[{id:B,revision:0,name:'Refs',kind:'opaque',refs:fields.map(field=>({kind:'field',owner:A,field})),payload:{format:'test',version:1,data:null}}]});const refs=e.FrameAuthorData.inspect('scene').references,batch=e.fields.readBatch(fields.map(field=>({owner:A,field})));assert.deepEqual(refs.map(r=>r.status),batch.items.map(r=>r.availability));for(const f of batch.items.filter(f=>f.availability!=='unsupported-field'))assert.equal(e.fields.read(A,f.field).availability,f.availability);});
await check('Undeclared parameter writes reject atomically even after valid metadata batch item',()=>{const e=env('sphere',{diameter:12}),before=JSON.stringify(e.nodes),m=e.fields.read(A,'name');assert.throws(()=>e.fields.write([{owner:A,field:'name',value:'Changed',epoch:m.epoch,revision:m.revision},{owner:A,field:'param:diameter',value:99,epoch:m.epoch,revision:0}]),x=>x.code==='UNSUPPORTED');assert.equal(e.commits,0);assert.equal(JSON.stringify(e.nodes),before);});
await check('Batch preserves large UTF-8 values and long enum descriptors',()=>{
 const text='😀'.repeat(17000),mode=Array.from({length:257},(_,i)=>i),e=env('synthetic',{text,mode:256});
 e.definitions.synthetic=['Synthetic','plugin:synthetic',{text:'',mode}];
 const {items}=e.fields.readBatch(Array.from({length:258},(_,i)=>({owner:A,field:i%2?'param:text':'param:mode'})));
 assert.equal(items.length,258);
 for(const [i,item] of items.entries())assert.equal(item.value,i%2?text:256);
});
await check('List keeps every scalar descriptor',()=>{
 const e=env('synthetic',{});e.definitions.synthetic=['Synthetic','plugin:synthetic',Object.fromEntries(Array.from({length:511},(_,i)=>['key'+i,0]))];
 assert.equal(e.fields.list(A).fields.length,513);
});
await check('100k owners: list, 128 repeated batch reads and inspect each build one transient index',()=>{const e=env();e.nodes.splice(0,1,...Array.from({length:100000},(_,i)=>({nativeHash:id(i+1),type:'cube',name:'N',visible:true,params:{'size x':i,'size y':1,'size z':1}})));const owner=id(100000);e.setRoot({version:1,revision:0,records:[{id:A,revision:0,name:'Refs',kind:'opaque',refs:Array(128).fill({kind:'field',owner,field:'param:size x'}),payload:{format:'test',version:1,data:null}}]});e.fields.sync();let visits=0;const iterator=e.nodes[Symbol.iterator];e.nodes[Symbol.iterator]=function*(){for(const n of iterator.call(this)){visits++;yield n;}};try{for(const [operation,run]of [['list',()=>e.fields.list(owner)],['readBatch 128',()=>e.fields.readBatch(Array(128).fill({owner,field:'param:size x'}))],['inspect 128 refs',()=>e.FrameAuthorData.inspect('scene')]]){visits=0;const start=performance.now(),result=run(),elapsedMs=performance.now()-start;assert.equal(visits,100000,operation+' builds only one owner index');assert.ok(elapsedMs<750,operation+' '+elapsedMs);timings.push({operation,owners:100000,completed:1,elapsedMs,budgetMs:750});assert.ok(result);}assert.equal(e.commits,0);}finally{e.nodes.length=0;e.fields.sync();}},2500);
await check('Actual shared registry exposes readBatch as data-only, validates descriptors and native state without settlement',async()=>{
 const e=env();let settlements=0;const body=`
 const tools=new Map(),version='fixture';let tail=Promise.resolve(),sequence=0,nativeIOBusy=false,undoBusy=false,frameUITransaction=0,numericSession=null,treeGesture=null;
 const copy=structuredClone,scene={},api={ready:Promise.resolve(),transforming:false},heldPointers=new Set(),boxDrag=null,drag=null,json=v=>JSON.parse(JSON.stringify(v)),window={dispatchEvent(){}},CustomEvent=class{},docs={get:()=>({version:'fixture:0'})};
 const settle=()=>{onSettle();throw Error('Reads must not settle');};
 ${aiFragment('let documentationWindow=null;', 'async function settleDocument')}
 ${commandSessionSource(html)}
 return {call,tools,busy:v=>nativeIOBusy=v};`;
 const r=new Function('FrameAuthorData','FrameFields','onSettle','FrameWasmCore','FrameValue','nodes',body)(e.FrameAuthorData,e.FrameFields,()=>settlements++,await loadActualBrowserFrameWasmCore(),nativeCodec.values,e.nodes);
 for(const name of ['fields.list','fields.read','fields.readBatch']){assert.equal(r.tools.get(name).dataOnly,true);assert.equal(r.tools.get(name).authoringData,true);}
 const before=JSON.stringify(e.nodes);await r.call('fields.list',{owner:A});await r.call('fields.read',{owner:A,field:'param:size x'});const batch=await r.call('fields.readBatch',{reads:[{owner:A,field:'param:size x'}],epoch:e.FrameAuthorData.epoch});assert.equal(batch.items[0].value,12);
 let getter=0;const args={get reads(){getter++;return [];}};await assert.rejects(r.call('fields.readBatch',args));assert.equal(getter,0);
 await assert.rejects(r.call('fields.readBatch',{reads:[{owner:A,field:'name'}],surprise:true}),x=>x.code==='INVALID_ARGUMENT');
 r.busy(true);await assert.rejects(r.call('fields.readBatch',{reads:[{owner:A,field:'name'}]}),x=>x.code==='BUSY');r.busy(false);e.FrameAuthorData.invalidateDocument();await assert.rejects(r.call('fields.readBatch',{reads:[{owner:A,field:'name'}]}),x=>x.code==='NOT_READY');assert.equal(settlements,0);assert.equal(e.commits,0);assert.equal(JSON.stringify(e.nodes),before);
});
const report={pass:checks.every(c=>c.pass),checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/scene-parameters.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify(report,null,2));if(!report.pass)process.exitCode=1;
    return finalizeCapturedScript("sceneParameters", _logs, _exitCode);
  })();
}

// Scene reservations
export async function sceneReservationsChecks() {
 globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Document-lifetime author identity reservations: actual native publication helpers.

const A='a'.repeat(32),B='b'.repeat(32),R='c'.repeat(32),id=n=>n.toString(16).padStart(32,'0');
const record=(rid=R,text='original')=>({id:rid,revision:0,name:'Source',kind:'source',refs:[],payload:{language:'text',text}}),envelope=(records=[],retired=[])=>({version:1,revision:0,records,...retired.length?{retired}:{}});
function env(){
 const code=`
 const FrameHash=codec,FrameValue=codec.values,frameValueKey=codec.values.key,nodes=[],definitions={},FramePlugins={owner:()=>null,referenceField:()=>false},timelineFrame=0,timelineTotal=120,frameCurves={},FrameMorph={sceneChannels:()=>new Map()},FrameDocumentation={normalize:x=>x},renderer={},FM={equal:()=>false,I:()=>[],unpack:x=>x},window={},canonicalMeshIndices=()=>new Map();
 let scene={records:new Map(),meshes:[]},objects=[],objectSelection=[],selectionScope='objects',commits=0,undoBusy=false;
 const frameSyncEngineVisibility=()=>{},commit=fn=>{fn();commits++;},syncPoseWorld=()=>{objects=(scene.records.get(FrameHash.K.all)?.value||[]).map(hash=>({hash,type:0,name:'Owner',flags:3,authoring:scene.records.get(FrameHash.address(hash,'parameters'))?.value||null}));};
 const poseObjects=()=>objects.map(o=>{const n=nodes.find(n=>n.nativeHash===o.hash);return n?{...o,authoring:{version:1,tags:[],animation:[],...o.authoring,...n.authorData?{authorData:n.authorData}:{}}}:o;});
 const publishTopology=()=>{},notifyObjects=()=>{nodes.splice(0,nodes.length,...objects.map(o=>({nativeHash:o.hash,name:o.name,visible:true,type:'group',params:{},...o.authoring?.authorData?{authorData:o.authoring.authorData}:{}})));},syncReplicas=()=>{},objectDescendants=h=>[h],selectObjects=async()=>{},draw=()=>{};
 ${fragment('const FrameAuthorData=','const FrameDocumentation=')}
 ${fragment('function nativeRecord(id,type,value){')}
 ${fragment('function poseIndex(){')}
 ${fragment('function nativePut(map,id,field,type,value){')}
 ${fragment('function installNativeRecords(','    function deformationRevision(')}
 ${fragment('async function restoreStructure(objects,selection,','    async function duplicateGizmoObjects(')}
 FrameAuthorData.attach(()=>scene.records.get(FrameHash.K.parameters)?.value?.authorData||null,v=>{const g=scene.records.get(FrameHash.K.parameters)?.value||{};g.authorData=v;scene.records.set(FrameHash.K.parameters,{type:FrameHash.T.value,value:g});});
 FrameAuthorData.installed();
 return {F:FrameAuthorData,nodes,restore:objects=>restoreStructure(objects,[]),objects:()=>poseObjects(),raw:()=>objects,records:()=>scene.records,install:objects=>{installNativeRecords(objects);notifyObjects();},get commits(){return commits;},replaceDoc(){FrameAuthorData.invalidateDocument();nodes.splice(0);scene={records:new Map(),meshes:[]};objects=[];FrameAuthorData.installed();}};`;
 const codec=new Function(fragment('function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+';return createFrameHashCodec();')();return {...new Function('codec','crypto',code)(codec,webcrypto),codec};
}
const checks=[];async function check(name,fn,budgetMs=2000){const start=performance.now();try{await fn();const elapsedMs=performance.now()-start;assert.ok(elapsedMs<budgetMs,elapsedMs+' >= '+budgetMs);checks.push({name,pass:true,elapsedMs,budgetMs});}catch(e){checks.push({name,pass:false,error:e.stack});}}
const object=hash=>({hash,type:0,name:'Owner',flags:3,authoring:{version:1,tags:[],animation:[]}});
await check('Duplicate owner: authored ID, Undo author edit, Undo Duplicate, Redo Duplicate cannot reuse retired ID',async()=>{const e=env();await e.restore([object(A),object(B)]);let s=e.F.get(B);e.F.replace(B,{epoch:s.epoch,revision:0},[record()]);await e.restore([object(A),object(B)]);assert.ok(e.F.get(B).data.retired.includes(R));await e.restore([object(A)]);assert.throws(()=>e.F.get(B),x=>x.code==='NOT_FOUND');await e.restore([object(A),object(B)]);s=e.F.get(B);assert.ok(s.data.retired.includes(R));assert.throws(()=>e.F.replace(B,{epoch:s.epoch,revision:s.data.revision},[record(R,'unrelated')]),x=>x.code==='CONFLICT');});
await check('Delete/restore older owner snapshot retains reservations without a live current owner',async()=>{const e=env();await e.restore([object(B)]);e.F.replace(B,{epoch:e.F.epoch,revision:0},[record()]);await e.restore([]);await e.restore([object(B)]);assert.deepEqual(e.F.get(B).data.records,[]);assert.ok(e.F.get(B).data.retired.includes(R));});
await check('Restore exact prior live identity remains permitted and same-ID different owner stays independent',async()=>{const e=env();await e.restore([object(B)]);e.F.replace(B,{epoch:e.F.epoch,revision:0},[record()]);const saved=e.objects();await e.restore([]);await e.restore(saved);assert.equal(e.F.get(B).data.records[0].payload.text,'original');assert.ok(!e.F.get(B).data.retired?.includes(R));await e.restore([...e.objects(),object(A)]);assert.doesNotThrow(()=>e.F.replace(A,{epoch:e.F.epoch,revision:0},[record(R,'other owner')]));});
await check('Native install/import registers IDs before deletion, not only authorData.replace',async()=>{const e=env(),imported={...object(B),authoring:{...object(B).authoring,authorData:envelope([record()])}};e.install([imported]);await e.restore([]);await e.restore([object(B)]);assert.ok(e.F.get(B).data.retired.includes(R));});
await check('Restored reservation survives actual native HASH pack/read and authoritative reopen',async()=>{const e=env();await e.restore([object(B)]);e.F.replace(B,{epoch:e.F.epoch,revision:0},[record()]);await e.restore([]);await e.restore([object(B)]);const native=e.records().get(e.codec.address(B,'parameters')),blob=(await e.codec.pack(native)).blob,index=await e.codec.index(blob),decoded=await e.codec.read(blob,index.get(native.id));assert.ok(decoded.authorData.retired.includes(R));e.replaceDoc();e.install([{...object(B),authoring:decoded}]);const s=e.F.get(B);assert.throws(()=>e.F.replace(B,{epoch:s.epoch,revision:s.data.revision},[record()]),x=>x.code==='CONFLICT');});
await check('Runtime reset and installation fencing retain IDs; explicit new document clears them',async()=>{const e=env();await e.restore([object(B)]);e.F.replace(B,{epoch:e.F.epoch,revision:0},[record()]);await e.restore([]);e.F.reset();e.F.invalidateDocument(false);e.F.installed();await e.restore([object(B)]);assert.ok(e.F.get(B).data.retired.includes(R));e.replaceDoc();await e.restore([object(B)]);assert.doesNotThrow(()=>e.F.replace(B,{epoch:e.F.epoch,revision:0},[record(R,'new document')]));});
await check('Pure restore/preflight helpers do not reserve IDs or partially change caller snapshots',()=>{const e=env(),incoming=[{...object(B),authoring:{...object(B).authoring,authorData:envelope([record()])}}],before=JSON.stringify(incoming);e.F.restoreObjects(incoming,[]);e.F.preflightObjects({objects:incoming,authorData:null},[]);e.F.reserveObjects(incoming);assert.equal(JSON.stringify(incoming),before);assert.equal(e.F.restoreObjects([object(B)],[])[0].authoring.authorData,undefined);});
await check('Failed duplicate-ID preflight does not burn earlier valid IDs',()=>{const e=env(),huge=Array.from({length:4096},(_,i)=>id(i+1)),current=[{hash:B,authoring:{authorData:envelope([record()])}}],target=[{...object(A),authoring:{authorData:envelope([record(id(9000))])}},{...object(B),authoring:{authorData:envelope([],[...huge,huge[0]])}}];assert.throws(()=>e.F.preflightObjects({objects:target,authorData:null},current));assert.equal(e.F.restoreObjects([object(A)],[])[0].authoring.authorData,undefined);});
await check('HASH preflight is pure and installation reserves every ID across namespaces',()=>{
 const e=env(),rows=Array.from({length:17},(_,i)=>({...object(id(100000+i)),authoring:{authorData:envelope([],Array.from({length:4097},(_,j)=>id(i*4097+j+1)))}}));
 e.F.preflightDocument(rows,null);
 const restored=()=>e.F.restoreObjects([object(rows.at(-1).hash)],[])[0].authoring.authorData;
 assert.equal(restored(),undefined);
 e.install(rows);
 assert.deepEqual(restored().retired,rows.at(-1).authoring.authorData.retired);
},5000);
await check('Duplicate rejects malformed records before geometry cloning or native copy history effects',async()=>{const e=env();let effects=0;const source={...object(A),type:1,authoring:{authorData:envelope([record(),record()])}},scene={meshes:[]},dependencies={FrameAuthorData:e.F,FramePlugins:{flush:async()=>{}},scene,renderer:{},poseObjects:()=>[source],selectedRoots:()=>[A],FrameWasmCore:globalThis.frameWasm,FrameHash:{newId:()=>B},snapshotFrames:()=>{effects++;throw Error('history reached');},objectSelection:[A],duplicateResource:()=>{effects++;throw Error('GPU clone reached');}};const run=new Function(...Object.keys(dependencies),fragment('function planRowCopy(','    let nativeClipboard=')+';return duplicateGizmoObjects;')(...Object.values(dependencies));await assert.rejects(run({space:scene}),x=>x.code==='INVALID_ARGUMENT');assert.equal(effects,0);assert.equal(scene.meshes.length,0);assert.equal(e.F.busy,false);},5000);
await check('HASH Merge aggregate preflight is source-bound before any mesh decode/upload loop',()=>{const source=extractFunction(html,'mergeFile'),preflight=findCode(source,'FrameAuthorData.reserveObjects(specs,'),decode=findCode(source,'const input=await nativeDecodeMesh(file,o)');assert.ok(preflight&&decode&&preflight.start<decode.start);});
const report={pass:checks.every(c=>c.pass),checks,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/scene-reservations.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify(report,null,2));if(!report.pass)process.exitCode=1;
    return finalizeCapturedScript("sceneReservations", _logs, _exitCode);
  })();
}

// Scene authoring startup
export async function sceneAuthoringStartupChecks() {
 globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Actual scene construction, root attachment and native records installation.
// GPU buffer calls are explicit CPU fixtures; this does not qualify GPU startup.

const A='a'.repeat(32),R='c'.repeat(32),data={version:1,revision:0,records:[{id:R,revision:0,name:'Stored',kind:'source',refs:[],payload:{language:'text',text:'inert'}}]};
const codec=new Function(fragment('function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+';return createFrameHashCodec();')();
function env(){const body=`
 const FrameValue=FrameHash.values;
 ${keySource}
 const nodes=[],definitions={},FramePlugins={owner:()=>null,referenceField:()=>false},timelineFrame=0,timelineTotal=120,frameCurves={},FrameMorph={sceneChannels:()=>new Map()},FrameDocumentation={normalize:x=>x},FM={equal:()=>false,I:()=>[],unpack:x=>x};
 let scene=null,sceneFrameDirty=false,syncs=0;
 const fail=(code,message)=>{throw Object.assign(Error(message),{code});},commit=fn=>fn(),frameSyncEngineVisibility=()=>{},syncPoseWorld=()=>{syncs++;};
 const GPUBufferUsage={VERTEX:1,COPY_DST:2},frameViewportGuides=()=>new Float32Array(6),makeGPUBuffer=()=>({fixture:true}),gpu={device:{queue:{writeBuffer(){}}}};
 ${fragment('const FrameAuthorData=','const FrameDocumentation=')}
 ${fragment('function sceneFromMeshes(gpu,meshes){','    async function createPagedPicking(')}
 ${fragment('function nativeRecord(id,type,value){')}
 ${fragment('function poseIndex(){')}
 ${fragment('function nativePut(map,id,field,type,value){')}
 ${fragment('function installNativeRecords(','    function deformationRevision(')}
 ${fragment('      FrameAuthorData.attach(')}
 return {F:FrameAuthorData,create(meshes=[]){FrameAuthorData.invalidateDocument();scene=sceneFromMeshes(gpu,meshes);return scene;},install:objects=>installNativeRecords(objects),setRecords:records=>scene.records=records,get scene(){return scene;},get syncs(){return syncs;}};`;
 return new Function('FrameHash','crypto',body)(codec,webcrypto);
}
const checks=[];async function check(name,fn){const start=performance.now();try{await fn();const elapsedMs=performance.now()-start;assert.ok(elapsedMs<1000);checks.push({name,pass:true,elapsedMs,budgetMs:1000});}catch(e){checks.push({name,pass:false,error:e.stack});}}
await check('Actual empty scene constructor has no records; initial native install observes absent root without creating metadata',()=>{const e=env(),scene=e.create();assert.ok(!Object.hasOwn(scene,'records'));assert.equal(e.F.ready,false);e.install([]);assert.ok(scene.records instanceof Map);assert.equal(scene.records.has(codec.K.parameters),false);assert.equal(e.F.root(),null);assert.equal(e.F.ready,false);e.F.installed();assert.equal(e.F.ready,true);assert.equal(e.syncs,1);});
await check('Uninstalled root write rejects NOT_READY instead of creating a partial native map',()=>{const e=env(),scene=e.create();assert.throws(()=>e.F.setRoot(data),x=>x.code==='NOT_READY');assert.ok(!Object.hasOwn(scene,'records'));assert.equal(e.F.ready,false);e.install([]);assert.equal(e.F.root(),null);});
await check('Native New after existing authored root resets readiness and does not copy old root metadata',()=>{const e=env();e.create();e.install([]);e.F.installed();e.F.setRoot(data);assert.deepEqual(e.F.root(),data);const epoch=e.F.epoch,newScene=e.create();assert.notEqual(e.F.epoch,epoch);assert.equal(e.F.ready,false);assert.ok(!Object.hasOwn(newScene,'records'));e.install([]);assert.equal(e.F.root(),null);assert.equal(newScene.records.has(codec.K.parameters),false);assert.equal(e.F.ready,false);e.F.installed();assert.equal(e.F.ready,true);});
await check('Native import install with no initial records retains object author data and waits for installation acknowledgment',()=>{const e=env();e.create();e.install([{hash:A,type:0,name:'Imported',flags:3,authoring:{version:1,tags:[],animation:[],authorData:data}}]);assert.equal(e.F.root(),null);assert.deepEqual(e.scene.records.get(codec.address(A,'parameters')).value.authorData,data);assert.equal(e.F.ready,false);e.F.installed();assert.equal(e.F.ready,true);});
await check('Already bound native records preserve root metadata, Docs and subsequent root writes',()=>{const e=env();e.create();e.setRecords(new Map([[codec.K.parameters,{id:codec.K.parameters,type:codec.T.value,value:{version:1,frame:0,total:120,materials:[],documentation:'Doc text',authorData:data}}]]));assert.deepEqual(e.F.root(),data);e.install([]);assert.deepEqual(e.F.root(),data);assert.equal(e.scene.records.get(codec.K.parameters).value.documentation,'Doc text');assert.equal(e.F.ready,false);e.F.installed();e.F.setRoot({...data,revision:1});const globals=e.scene.records.get(codec.K.parameters).value;assert.equal(globals.authorData.revision,1);assert.equal(globals.documentation,'Doc text');});
const report={pass:checks.every(c=>c.pass),checks,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/scene-authoring-startup.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify(report,null,2));if(!report.pass)process.exitCode=1;
    return finalizeCapturedScript("sceneAuthoringStartup", _logs, _exitCode);
  })();
}

// Scene startup diagnostics
export async function sceneStartupDiagnosticsChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Test-only browser report collection/classification, no browser launch.


const checks=[];
const dataset={ready:'error',operationError:"Cannot read properties of undefined (reading 'get')",operationStack:'TypeError: exact native stack\n  at reserveObjects'};
const diagnostics=await sceneDataStartupDiagnostics({evaluate:async fn=>{const text=fn.toString();assert.ok(text.includes('canvas.dataset'));return {url:'http://localhost/index.html',canvasPresent:true,dataset};}});
assert.deepEqual(diagnostics.dataset,dataset);checks.push('Native operationError/operationStack retained unchanged');
assert.equal(sceneDataStartupStatus({session:{},diagnostics,startupErrors:[]}), 'failed');checks.push('Native startup exception is failed, not environment blocked');
for(const operationError of ['WebGPU is unavailable in this browser.','No WebGPU adapter found.'])assert.equal(sceneDataStartupStatus({session:{},diagnostics:{dataset:{ready:'error',operationError}},startupErrors:[]}), 'blocked');checks.push('Exact unavailable-browser/adapter diagnostics remain blocked');
assert.equal(sceneDataStartupStatus({session:undefined,diagnostics:null,startupErrors:[]}), 'blocked');checks.push('Helper import/launcher absence remains blocked');
assert.equal(sceneDataStartupStatus({session:{},diagnostics:{dataset:{ready:'error',operationError:'No WebGPU adapter found.'}},startupErrors:['TypeError: unrelated app exception']}), 'failed');checks.push('Actual page errors cannot be masked by unavailable-adapter classification');
const unavailable=await sceneDataStartupDiagnostics({evaluate:async()=>{throw Error('Page closed before capture');}});assert.equal(unavailable.readError.message,'Page closed before capture');assert.equal(sceneDataStartupStatus({session:{},diagnostics:unavailable,startupErrors:[]}), 'failed');checks.push('Diagnostic capture failure is explicit and never converted to pass');
console.log(JSON.stringify({pass:true,checks,browserVerified:false,gpuVerified:false},null,2));
    return finalizeCapturedScript("sceneStartupDiagnostics", _logs);
  })();
}

// Scene documentation
export async function sceneDocumentationChecks(){
    globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),source=extractBetween(html,'const FrameDocumentation=','const FrameUVWindow='),factory=new Function(source+'return FrameDocumentation;')(),checks=[],start=performance.now();
const check=(name,fn)=>{fn();checks.push({name,pass:true});};
let text='',epoch=0,events=[];const hash='a'.repeat(32),docs=factory.create({read:()=>text,write:v=>text=v,objects:()=>[{nativeHash:hash}],newEpoch:()=>String(++epoch),notify:v=>events.push(v)});
check('create/read notify and stale writer is rejected',()=>{const v=docs.get().version;docs.create({text:'Hello 😀\nWorld',version:v});assert.equal(events.length,1);assert.throws(()=>docs.update({text:'old',version:v}),/changed/);assert.equal(text,'Hello 😀\nWorld');});
check('exact partial replace and Unicode pair integrity',()=>{const s=docs.get();assert.throws(()=>docs.replace({start:7,end:8,expected:s.text.slice(7,8),text:'x',version:s.version}),/surrogate/);docs.replace({start:0,end:5,expected:'Hello',text:'Привет',version:s.version});assert.equal(text,'Привет 😀\nWorld');assert.throws(()=>docs.replace({start:0,end:1,expected:'X',text:'!',version:docs.get().version}),/precondition/);});
check('literal search and native reference resolution retain missing links',()=>{docs.update({text:'aba aba\nObject: '+hash+'\nObject: '+'b'.repeat(32)+'\nObject: wrong',version:docs.get().version});assert.equal(docs.search({query:'aba'}).matches.length,2);assert.deepEqual(docs.inspect().references.map(r=>r.status),['present','missing','invalid']);assert.ok(text.includes('wrong'));});
check('large changes and empty deletion are atomic',()=>{const large='a'.repeat(1048576)+'😀';docs.update({text:large,version:docs.get().version});const before=docs.get();assert.equal(before.text,large);assert.throws(()=>docs.update({text:42,version:before.version}));assert.deepEqual(docs.get(),before);docs.update({text:' \n\t',version:before.version});assert.equal(docs.inspect().exists,false);});
check('scene switch invalidates even matching revision and notifies live subscribers',()=>{const v=docs.get().version;text='Other scene';docs.reset();assert.notEqual(docs.get().version,v);assert.throws(()=>docs.delete({version:v}));assert.equal(events.at(-1).text,'Other scene');});
check('native global reconstruction retains docs but new empty records cannot inherit old scene',()=>{
  const {host,K}=recordHost();
  const saved={version:1,frame:0,total:120,materials:[],documentation:'Project requirements'};
  host.installNativeRecords([]);
  assert.equal(host.scene.records.has(K.parameters),false);
  host.scene.records.set(K.parameters,{value:saved});
  host.installNativeRecords([]);
  assert.deepEqual(host.scene.records.get(K.parameters).value,saved);
  host.scene.records=new Map([[K.parameters,{value:saved}]]);
  host.installNativeRecords([]);
  assert.deepEqual(host.scene.records.get(K.parameters).value,saved);
  host.scene.records=new Map();
  host.installNativeRecords([]);
  assert.equal(host.scene.records.has(K.parameters),false);
});
check('all documentation commands belong to the shared registry',()=>{
  const catalogue=Function(extractStatement(extractFunction(html,'initializeFrameAI'),'const commandCatalog=')+';return commandCatalog;')();
  const docs=Object.keys(catalogue).filter(key=>key.startsWith('docs.'));
  assert.deepEqual(docs.sort(),['docs.create','docs.delete','docs.get','docs.inspect','docs.replace','docs.search','docs.update']);
  assert.equal(new Set(docs.map(key=>catalogue[key][0])).size,docs.length);
  assert.ok(hasCode(html,'frameDocumentation?.reset()'));assert.ok(hasCode(html,'nativePut(scene.records,FrameHash.K.parameters'));});
check('merge preserves current text and remaps only incoming exact object references',()=>{const target='c'.repeat(32),map=new Map([[hash,target]]),current='Keep\nObject: '+hash,incoming='Incoming\r\nObject: '+hash.toUpperCase()+'\r\nObject: '+'b'.repeat(32)+'\nObject: bad hash';const merged=factory.merge(current,incoming,map);assert.ok(merged.startsWith(current+'\n\n--- Imported scene documentation ---\n'));assert.ok(merged.includes('Object: '+target+'\r\n'));assert.ok(merged.includes('Object: '+'b'.repeat(32)));assert.ok(merged.endsWith('Object: bad hash'));assert.equal(factory.merge(current,' \n\t',map),current);assert.equal(factory.merge('',incoming,map),merged.split('--- Imported scene documentation ---\n')[1]);assert.ok(factory.merge('a'.repeat(1048576),'incoming',map).endsWith('incoming'));docs.update({text:merged,version:docs.get().version});assert.equal(docs.inspect().references.at(-1).status,'invalid');});
check('native imported metadata normalizes whitespace and preserves other author fields',()=>{const code=extractStatement(html,'if(g.documentation!==undefined){const text=FrameDocumentation.normalize');const run=new Function('g','records','K','FrameDocumentation',code);for(const value of [' \t\r\n',' actual text ']){const g={version:1,frame:5,total:120,materials:[],documentation:value},records=new Map([['p',{type:8,value:{}}]]);run(g,records,{parameters:'p'},factory);const result=records.get('p').value;assert.equal(result.documentation,value.trim()?value:undefined);assert.equal(result.frame,5);assert.equal(records.get('p').type,8);}});
check('merge stages document after successful geometry flush and never copies clipboard root docs',()=>{const mergeSrc=extractFunction(html,'mergeFile');assert.ok(hasCode(mergeSrc,'if(!options.clipboard)'));const m1=findCode(mergeSrc,'FrameDocumentation.merge'),m2=findCode(mergeSrc,'await uploadAndCompute'),m3=findCode(mergeSrc,'await FrameSpline.flush()'),m4=findCode(mergeSrc,'importText(mergedDocumentation)');assert.ok(m1&&m2&&m1.start<m2.start);assert.ok(m3&&m4&&m3.start<m4.start);assert.ok(hasCode(mergeSrc,'authorMapping=new Map(plan.objects.map'));assert.ok(hasCode(mergeSrc,'FrameDocumentation.merge(checkedText,importedDocumentation,authorMapping)'));});
const elapsedMs=performance.now()-start;assert.ok(elapsedMs<2000);return {pass:true,checks,elapsedMs,budgetMs:2000,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};
}

// Scene field writes
export async function sceneFieldWritesChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const manifest=JSON.parse(await readFile(new URL('../plugins/atomic/plugin.json',import.meta.url))),A='a'.repeat(32),B='b'.repeat(32);
const definitions=()=>new Function(fragment('const boltLabels =')+fragment('const approximation =','const generatorTypes =')+';return definitions;')();
function env(){
 const defs=definitions(),entry={manifest,loaded:false};for(const o of manifest.objects)defs[o.type]=[o.name,'plugin:atomic',o.fields];let commits=0,history=[],rt,tracks=new Map(),patches=0;
 const nodes=[{id:'cube1',nativeHash:A,type:'cube',name:'Cube',visible:true,params:{'size x':100,'size y':100,'size z':100}},{id:'atom1',nativeHash:B,type:'atomic',name:'Atomic',visible:true,params:{Temperature:20,Damping:1,'Time scale':60,Confinement:0,Color:'Element'}}];
 const FramePlugins={owner:n=>manifest.objects.some(o=>o.type===n.type)?entry:null,referenceField:()=>false,parameterPatch(n,changes){patches++;return rt.FrameParameters.validate(n.type,{...changes});}};
 rt=authorRuntime({nodes,definitions:defs,FramePlugins,frameGetTrack:(id,path)=>tracks.get(id+':'+path),commit:fn=>{history.push(structuredClone(nodes));commits++;fn();rt.FrameAuthorData.changed();}});let root=null;rt.FrameAuthorData.attach(()=>root,v=>root=v);rt.FrameAuthorData.installed();
 return {...rt,nodes,defs,entry,tracks,FramePlugins,get commits(){return commits;},get patches(){return patches;},read:(owner,field)=>rt.fields.read(owner,field),write(items){return rt.fields.write(items.map(([owner,field,value])=>{const f=rt.fields.read(owner,field);return {owner,field,value,epoch:f.epoch,revision:f.revision??0};}));},undo(){const before=history.pop();assert.ok(before);nodes.splice(0,nodes.length,...before);rt.FrameAuthorData.reset();}};
}
const checks=[],timings=[];async function test(name,fn,budgetMs=1000){const start=performance.now();try{await fn();const ms=performance.now()-start;assert.ok(ms<budgetMs);checks.push({name,pass:true,ms,budgetMs});}catch(e){checks.push({name,pass:false,error:e.stack});}}
await test('Native Cube declares canonical millimetres, range, authoring CAS and existing values',()=>{const e=env(),f=e.read(A,'param:size x');assert.equal(f.unit,'mm');assert.equal(f.unitKnown,true);assert.equal(f.minimum,0);assert.equal(f.access,'read-write');assert.equal(f.phase,'authoring');assert.equal(f.revision,0);assert.equal(f.value,100);});
await test('Real Atomic manifest provides units/ranges/schema without activation',()=>{const e=env();for(const [key,o]of Object.entries(manifest.objects[0].fieldOptions)){const f=e.read(B,'param:'+key);assert.equal(f.access,'read-write');assert.equal(f.unit,o.unit??null);assert.equal(f.minimum,o.minimum);assert.equal(f.runtimeLoaded,false);}assert.deepEqual(e.FrameParameters.schema('atomic').Temperature,{type:'number',minimum:-273.15});assert.equal(e.entry.loaded,false);});
await test('Batch across metadata, native and Atomic is one native transaction, no selection layer',()=>{const e=env(),out=e.write([[A,'name','Changed'],[A,'param:size x',120],[B,'param:Temperature',30],[B,'param:Damping',2]]);assert.equal(e.commits,1);assert.equal(out.length,4);assert.equal(e.nodes[0].name,'Changed');assert.equal(e.nodes[0].params['size x'],120);assert.equal(e.nodes[1].params.Temperature,30);assert.ok(out.every(x=>x.revision===1));});
await test('Every invalid later target rejects before any publication or Undo entry',()=>{for(const [owner,field,value]of [[A,'param:size x',-1],[B,'param:Temperature',-273.16],[B,'param:Damping',-1],[B,'param:Time scale',-1],[B,'param:Confinement',-1],[B,'param:Color','Unknown']]){const e=env(),before=JSON.stringify(e.nodes);assert.throws(()=>e.write([[A,'name','Must stay'],[owner,field,value]]));assert.equal(e.commits,0);assert.equal(JSON.stringify(e.nodes),before);}});
await test('Exact lower boundaries and zero values are accepted',()=>{const e=env();e.write([[A,'param:size x',0],[B,'param:Temperature',-273.15],[B,'param:Damping',0],[B,'param:Time scale',0],[B,'param:Confinement',0]]);assert.equal(e.commits,1);assert.equal(e.nodes[1].params.Temperature,-273.15);});
await test('No-op metadata/parameters do not invoke parameter hooks or create history',()=>{const e=env();e.write([[A,'name','Cube'],[A,'param:size x',100],[B,'param:Temperature',20]]);assert.equal(e.commits,0);assert.equal(e.patches,0);e.write([[B,'name','Renamed']]);assert.equal(e.patches,0);});
await test('Stale generation, ABA and new epoch reject; Undo restores exact prior values',()=>{const e=env(),old=e.read(B,'param:Damping'),w={owner:B,field:'param:Damping',value:8,epoch:old.epoch,revision:old.revision};e.write([[B,'param:Damping',2]]);e.write([[B,'param:Damping',1]]);assert.throws(()=>e.fields.write([w]),x=>x.code==='CONFLICT');e.undo();assert.equal(e.nodes[1].params.Damping,2);assert.throws(()=>e.fields.write([w]),x=>x.code==='CONFLICT');});
await test('Animated parameters remain honest read-only observations and block entire mixed batch',()=>{const e=env();e.tracks.set('atom1:param:Temperature',{keys:new Map([[0,20]])});const f=e.read(B,'param:Temperature');assert.equal(f.phase,'current');assert.equal(f.access,'read-only');assert.equal(f.revision,null);assert.equal(f.writeUnavailable,'animated-field');assert.throws(()=>e.fields.write([{owner:A,field:'name',value:'Never',epoch:f.epoch,revision:0},{owner:B,field:'param:Temperature',value:25,epoch:f.epoch,revision:0}]),x=>x.code==='UNSUPPORTED');assert.equal(e.commits,0);});
await test('Other native schemas remain read-only instead of claiming universal parameter support',()=>{const e=env();e.nodes[0].type='sphere';e.nodes[0].params={diameter:100,'angle approximation':10};const f=e.read(A,'param:diameter');assert.equal(f.access,'read-only');assert.equal(f.unitKnown,false);assert.throws(()=>e.write([[A,'param:diameter',150]]),x=>x.code==='UNSUPPORTED');});
await test('Duplicate targets and malformed/empty batches reject before mutation',()=>{const e=env();assert.throws(()=>e.write([[A,'param:size x',120],[A,'param:size x',130]]));assert.throws(()=>e.fields.write([]));assert.throws(()=>e.fields.write(Array(129).fill({})));assert.equal(e.commits,0);});
await test('128 writes across 100k owners build one index and finish within 1000 ms',()=>{const e=env();e.nodes.splice(0,e.nodes.length);for(let i=0;i<100000;i++)e.nodes.push({id:'large'+i,nativeHash:(i+1).toString(16).padStart(32,'0'),type:'cube',name:'Cube',visible:true,params:{'size x':100,'size y':100,'size z':100}});e.fields.sync();let visits=0;const iterator=e.nodes[Symbol.iterator];e.nodes[Symbol.iterator]=function*(){for(const n of iterator.call(this)){visits++;yield n;}};try{const epoch=e.FrameAuthorData.epoch,writes=e.nodes.slice(-128).map(n=>({owner:n.nativeHash,field:'param:size x',value:120,epoch,revision:0})),start=performance.now(),result=e.fields.write(writes),elapsed=performance.now()-start;timings.push({operation:'fields.write',owners:100000,writes:128,ms:elapsed,budgetMs:1000});assert.equal(visits,300000);assert.ok(elapsed<1000,'Completed batch '+elapsed+' ms');assert.equal(result.length,128);assert.ok(result.every(f=>f.value===120&&f.revision===1));assert.equal(e.commits,1);}finally{e.nodes.length=0;e.fields.sync();}},3000);
await test('Shared manifest validation rejects malformed declaration without invoking plugin code',()=>{const e=env(),fields={x:1,mode:['a','b']};for(const option of [{x:{minimum:NaN}},{x:{minimum:2,maximum:1}},{missing:{unit:'m'}},{mode:{minimum:1}},{x:{access:'write'}},{x:{unknown:1}}])assert.throws(()=>e.FrameParameters.validateOptions(fields,option));e.FrameParameters.validateOptions(fields,{x:{unit:'m',minimum:0,integer:true,access:'read-write'}});});
await test('Plugin fields use the shared field validator and built-in commands consume core plans',()=>{
 assert.ok(hasCode(fragment('function parameterPatch('),'FrameParameters.validate(n.type,changes,n)'));
 assert.ok(hasCode(extractEntry(html,'update:(hash,params)=>'),'parameterPatch(n,params)'));
 const plan=sceneCommandPlan(globalThis.frameWasm);
 assert.equal(plan.create({type:'cube',params:{'size x':17}}).params['size x'],17);
 assert.throws(()=>plan.create({type:'cube',params:{'size x':-1}}),{code:'INVALID_ARGUMENT'});
});
await test('Atomic operation and Attributes consume one manifest declaration, not duplicate limits',async()=>{const source=await readFile(new URL('../plugins/atomic/plugin.js',import.meta.url),'utf8');assert.ok(source.includes("context.parameters.schema('atomic')"));assert.ok(!source.includes("{Temperature:{...number,minimum:-273.15}"));const e=env(),a=e.FrameParameters.attributes('atomic');assert.equal(a.ranges.Temperature.min,-273.15);assert.equal(a.units.Damping,'ps^-1');assert.deepEqual(e.FrameParameters.attributes('cube').units,{});});
const report={pass:checks.every(c=>c.pass),checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),scope:'Executed shipped core parameter policy/field writer with native transaction fixtures; not a browser/GPU claim.'};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/scene-field-writes.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify(report,null,2));if(!report.pass)process.exitCode=1;
    return finalizeCapturedScript("sceneFieldWrites", _logs, _exitCode);
  })();
}

// Scene program runtime
export async function sceneProgramRuntimeChecks() {
  return (async (performance) => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const source=['frameCopyJson','frameProgramKey','createSceneProgramRuntime'].map(n=>extractFunction(html,n)).join('\n');
const createSceneProgramRuntime=Function(source+'\nreturn createSceneProgramRuntime;')();
const elapsed=()=>performance.now();
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
let count=0,number=0;const timings=[],workerAdapters=new Set();
function check(condition,message){assert.ok(condition,message);count++;}
function equal(actual,expected,message){assert.deepEqual(actual,expected,message);count++;}
async function rejects(fn,code,message){await assert.rejects(fn,e=>e.code===code,message);count++;}
function throws(fn,code,message){assert.throws(fn,e=>e.code===code,message);count++;}
function workerAdapter(text,name){
  const prelude=`const {parentPort}=require('node:worker_threads');
    globalThis.onmessage=null;globalThis.self=globalThis;
    globalThis.postMessage=(value,transfer=[])=>parentPort.postMessage(value,transfer);
    parentPort.on('message',data=>globalThis.onmessage?.({data}));
    let moduleSerial=0;
    globalThis.Blob=class {constructor(parts){this.parts=parts;}};
    URL.createObjectURL=blob=>'data:text/javascript;base64,'+Buffer.from(blob.parts.join('')).toString('base64')+'#module-'+(++moduleSerial);
    URL.revokeObjectURL=()=>{};\n`;
  const native=new NodeWorker(prelude+text,{eval:true,name});
  const adapter={onmessage:null,onerror:null,onmessageerror:null,postMessage:(value,transfer=[])=>native.postMessage(value,transfer),terminate(){workerAdapters.delete(adapter);return native.terminate();}};
  native.on('message',data=>adapter.onmessage?.({data}));native.on('error',error=>adapter.onerror?.({message:error.message,preventDefault(){}}));native.on('messageerror',()=>adapter.onmessageerror?.({}));workerAdapters.add(adapter);return adapter;
}
function plan(id,text,options={}){
  return {owner:'scene',id,name:'Program '+id,signature:'signature-'+id+'-0',source:{owner:'scene',id:'source-'+id,revision:0,signature:'module-'+id,text},imports:{},bindings:{size:{owner:'native-cube',field:'param:size x'}},params:{value:3},context:'main',ready:options.start==='ready',availability:'available',...options};
}
function harness(plans=[]){
  const h={document:{token:'document-'+(++number),ready:true},plans:new Map(plans.map(p=>[JSON.stringify([p.owner,p.id]),p])),events:[],calls:[],core:{value:7},tail:Promise.resolve(),hold:null,createdWorkers:0};
  const getPlan=({owner,id})=>h.plans.get(JSON.stringify([owner,id]));let urlSerial=0;
  h.services={getDocument:()=>h.document,readPlans:()=>[...h.plans.values()],getPlan,
    listTools:()=>[{name:'fields.write'},{name:'anything.else'}],getCore:()=>h.core,onStatus:event=>h.events.push(event),
    moduleURL:text=>'data:text/javascript;base64,'+Buffer.from(text).toString('base64')+'#main-'+number+'-'+(++urlSerial),
    createWorker:(text,name)=>{h.createdWorkers++;return workerAdapter(text,name);},
    call(name,args,guard){guard();const run=h.tail.then(async()=>{if(h.hold)await h.hold;guard();h.calls.push({name,args});return {name,args};});h.tail=run.catch(()=>{});return run;}
  };
  h.runtime=createSceneProgramRuntime(h.services);
  h.set=p=>h.plans.set(JSON.stringify([p.owner,p.id]),p);
  return h;
}
async function done(runtime,receipt,limit=3000){
  const start=elapsed();let state;
  do{state=runtime.poll(receipt);if(!['queued','running'].includes(state.state))return state;await delay(2);}while(elapsed()-start<limit);
  throw new Error('Timed out waiting for '+JSON.stringify(state));
}
async function completed(runtime,receipt,limit){const job=await done(runtime,receipt,limit);assert.equal(job.state,'completed',JSON.stringify(job));count++;return job.result;}
async function test(name,fn,budget=4000){const start=elapsed();await fn();const ms=elapsed()-start;check(ms<budget,name+' operation latency budget '+budget+'ms');timings.push({name,ms,budget});}

try {
await test('lifecycle-only programs skip unrelated pose snapshots',async()=>{
  for(const context of ['main','worker:history']){
    const p=plan('events','export function activate(ctx){let off;return {onHistory(){},exports:{listen(){off=ctx.subscribe(()=>{});return true},unlisten(){off();return true}}}}',{context});
    const h=harness([p]),r=h.runtime,masks=[];h.services.onEventMask=m=>masks.push(m);
    await completed(r,r.start(p));
    const snapshots=[];
    const emit=type=>r.dispatchEvent(()=>{snapshots.push(type);return {type,objects:[],poses:{}};},type);
    await emit('transform');await emit('frame');await emit('history');
    await completed(r,r.invoke({...p,method:'listen'}));await emit('transform');
    await completed(r,r.invoke({...p,method:'unlisten'}));await emit('fields');
    await completed(r,r.stop(p));await emit('history');
    equal(snapshots,['history','transform']);equal(masks,[1,7,1,0]);r.dispose();
  }
});
await test('inert source and empty runtime create no workers or scheduled callbacks',async()=>{
  const h=harness([plan('inert','throw new Error("Must not execute")')]);h.runtime.reconcile();await delay(15);
  equal(h.createdWorkers,0);equal(h.runtime.status().instances,[]);equal(h.runtime.status().jobs.pending,0);h.runtime.dispose();
});
await test('prompt receipts, real ESM, main access, independent activation state, same namespace',async()=>{
  globalThis.__sceneMain={activations:0,disposed:0};
  const text=`let loaded=0; const namespaceMarker=++loaded;
    export async function activate(ctx){globalThis.__sceneMain.activations++;let value=ctx.params.value;ctx.cleanup(()=>globalThis.__sceneMain.disposed++);
    return {exports:{next:()=>++value,core:()=>ctx.core.value,marker:()=>namespaceMarker,tools:()=>ctx.listTools(),call:()=>ctx.call('anything.else',{from:ctx.id})}};}`;
  const a=plan('a',text),b=plan('b',text,{source:a.source});const h=harness([a,b]);
  const t=elapsed(),ra=h.runtime.start(a),rb=h.runtime.start(b);check(elapsed()-t<20,'start receipts are synchronous');equal(ra.state,'queued');equal(globalThis.__sceneMain.activations,0,'not executed in caller FIFO turn');
  await completed(h.runtime,ra);await completed(h.runtime,rb);
  equal(await h.runtime.invokeDirect({...a,method:'next'}),4);equal(await h.runtime.invokeDirect({...b,method:'next'}),4);equal(await h.runtime.invokeDirect({...a,method:'next'}),5);
  equal(h.runtime.status().main.modules,1,'same source revision imported once');equal(await h.runtime.invokeDirect({...a,method:'marker'}),1);
  h.core={value:91};equal(await h.runtime.invokeDirect({...a,method:'core'}),91,'live core getter');equal((await h.runtime.invokeDirect({...a,method:'tools'})).length,2);
  await completed(h.runtime,h.runtime.invoke({...a,method:'call'}));equal(h.calls[0].name,'anything.else','no tool whitelist');
  await completed(h.runtime,h.runtime.stop(a));equal(globalThis.__sceneMain.disposed,1);equal(h.runtime.status(b).state,'running');h.runtime.dispose();await delay(5);equal(globalThis.__sceneMain.disposed,2);delete globalThis.__sceneMain;
});
await test('internal dependency imports and external ESM imports keep exact source text',async()=>{
  const library={owner:'scene',id:'dependency',revision:0,signature:'library',text:'export const value=23;'};
  const p=plan('imports',`import {strictEqual} from 'node:assert'; export async function activate(ctx){const library=await ctx.import('math');strictEqual(library.value,23);return {exports:{answer:()=>library.value+ctx.params.value}};}`,{imports:{math:library}});
  const h=harness([p]);await completed(h.runtime,h.runtime.start(p));equal(await h.runtime.invokeDirect({...p,method:'answer'}),26);equal(h.runtime.status().main.modules,2);equal(h.services.getPlan(p).source.text,p.source.text);h.runtime.dispose();
});
await test('ordinary FIFO activation API call does not deadlock start receipts',async()=>{
  const p=plan('api-init',`export async function activate(ctx){const result=await ctx.frame.call('arbitrary.test',{v:1});return {exports:{value:()=>result.args.v}};}`),h=harness([p]);
  let receipt;await (h.tail=h.tail.then(()=>{receipt=h.runtime.start(p);}));await completed(h.runtime,receipt);equal(await h.runtime.invokeDirect({...p,method:'value'}),1);h.runtime.dispose();
});
await test('managed API guards reject late queued commands after source changes',async()=>{
  const p=plan('guard',`export function activate(ctx){return {exports:{write:()=>ctx.call('fields.write',{value:8})}};}`),h=harness([p]);await completed(h.runtime,h.runtime.start(p));
  let release;h.hold=new Promise(resolve=>release=resolve);const pending=h.runtime.invokeDirect({...p,method:'write'});await delay(5);
  h.set({...p,signature:'changed-without-event'});release();await rejects(()=>pending,'STALE_INSTANCE');equal(h.calls.length,0,'queued write fenced at execution');
  await rejects(()=>h.runtime.invokeDirect({...p,method:'write'}),'STALE_INSTANCE');h.runtime.dispose();
});
await test('unrelated Undo does not restart; source change restarts; explicit stop remains stopped',async()=>{
  globalThis.__sceneRestart={starts:0};const p=plan('restart',`export function activate(ctx){globalThis.__sceneRestart.starts++;return {exports:{value:()=>ctx.params.value}};}`,{start:'ready'}),h=harness([p]);
  await completed(h.runtime,h.runtime.reconcile().jobs[0]);const generation=h.runtime.status(p).generation;
  h.document.epoch=999;h.runtime.reconcile({reason:'undo'});equal(h.runtime.status(p).generation,generation);equal(globalThis.__sceneRestart.starts,1);
  const q={...p,params:{value:9},signature:'new-param'};h.set(q);await completed(h.runtime,h.runtime.reconcile().jobs[0]);equal(await h.runtime.invokeDirect({...p,method:'value'}),9);equal(globalThis.__sceneRestart.starts,2);
  await completed(h.runtime,h.runtime.stop(p));h.set({...q,signature:'another-edit'});h.runtime.reconcile();await delay(10);equal(h.runtime.status(p).state,'stopped');equal(globalThis.__sceneRestart.starts,2);
  h.document={token:'replacement',ready:true};await completed(h.runtime,h.runtime.reconcile().jobs[0]);equal(globalThis.__sceneRestart.starts,3);h.runtime.dispose();delete globalThis.__sceneRestart;
});
await test('pending main initialization cannot delay stop, late cleanup executes immediately',async()=>{
  let resolveInit;globalThis.__sceneLate={ready:new Promise(resolve=>resolveInit=resolve),cleaned:0};
  const p=plan('late',`export async function activate(ctx){await globalThis.__sceneLate.ready;ctx.cleanup(()=>globalThis.__sceneLate.cleaned++);return {dispose(){globalThis.__sceneLate.cleaned++;}};}`),h=harness([p]);
  const start=h.runtime.start(p);await delay(10);const t=elapsed();await completed(h.runtime,h.runtime.stop(p));check(elapsed()-t<100,'stop does not await pending init');equal(h.runtime.poll(start).state,'cancelled');resolveInit();await delay(10);equal(globalThis.__sceneLate.cleaned,2);h.runtime.dispose();delete globalThis.__sceneLate;
});
await test('main DOM/listener/timer/resource cleanup lifecycle using CPU EventTarget fixture',async()=>{
  const node=new EventTarget();node.removed=false;node.remove=()=>node.removed=true;globalThis.__sceneDOM={node,clicks:0,timers:0};
  const p=plan('dom',`export function activate(ctx){const node=ctx.resources.dom(globalThis.__sceneDOM.node);ctx.resources.listen(node,'click',()=>globalThis.__sceneDOM.clicks++);ctx.resources.timeout(()=>globalThis.__sceneDOM.timers++,1000);return {exports:{click:()=>{node.dispatchEvent(new Event('click'));return globalThis.__sceneDOM.clicks;}}};}`),h=harness([p]);
  await completed(h.runtime,h.runtime.start(p));equal(await h.runtime.invokeDirect({...p,method:'click'}),1);equal(h.runtime.status().main.resources,3);await completed(h.runtime,h.runtime.stop(p));node.dispatchEvent(new Event('click'));check(node.removed);equal(globalThis.__sceneDOM.clicks,1);equal(h.runtime.status().main.resources,0);h.runtime.dispose();delete globalThis.__sceneDOM;
});
await test('named Workers share realm; independent names use independent threads; main and worker overlap',async()=>{
  const text=`import {threadId} from 'node:worker_threads';let loads=0;const loaded=++loads;export function activate(ctx){let n=0;return {exports:{identity:()=>({threadId,loaded,n:++n,dom:typeof document}),spin:ms=>{const start=performance.now();while(performance.now()-start<ms){};return {start,end:performance.now(),origin:performance.timeOrigin};}}};}`;
  const a=plan('worker-a',text,{context:'worker:shared'}),b=plan('worker-b',text,{context:'worker:shared',source:a.source}),c=plan('worker-c',text,{context:'worker:other'}),h=harness([a,b,c]);
  await Promise.all([a,b,c].map(p=>completed(h.runtime,h.runtime.start(p))));equal(h.createdWorkers,2);const ia=await h.runtime.invokeDirect({...a,method:'identity'}),ib=await h.runtime.invokeDirect({...b,method:'identity'}),ic=await h.runtime.invokeDirect({...c,method:'identity'});equal(ia.threadId,ib.threadId);check(ia.threadId!==ic.threadId);equal(ia.n,1);equal(ib.n,1);equal(ia.dom,'undefined');
  const both=await Promise.all([a,c].map(p=>h.runtime.invokeDirect({...p,method:'spin',args:[160]})));const overlap=Math.min(...both.map(r=>r.origin+r.end))-Math.max(...both.map(r=>r.origin+r.start));check(overlap>70,'independent Workers overlap execution');
  const workerSpin=h.runtime.invokeDirect({...a,method:'spin',args:[300]});await delay(30);const mainStart=performance.timeOrigin+elapsed();while(performance.timeOrigin+elapsed()-mainStart<150){}const mainEnd=performance.timeOrigin+elapsed(),workerTimes=await workerSpin;check(Math.min(mainEnd,workerTimes.origin+workerTimes.end)-Math.max(mainStart,workerTimes.origin+workerTimes.start)>50,'main and Worker execute overlapping CPU work');
  await completed(h.runtime,h.runtime.stop(a));equal(h.runtime.status(b).state,'running','cooperative stop preserves shared peer');equal((await h.runtime.invokeDirect({...b,method:'identity'})).n,2);equal(h.runtime.status().contexts.length,2);
  const terminated=await completed(h.runtime,h.runtime.terminateContext({context:'worker:shared'}));equal(terminated.affected,[{owner:b.owner,id:b.id}]);equal(h.runtime.status(b).state,'stopped');equal(h.runtime.status(c).state,'running');h.runtime.dispose();
});
await test('structured messaging transfers typed buffers both directions, JSON jobs reject typed results',async()=>{
  const text=`export function activate(ctx){return {exports:{typed:()=>new Uint8Array([5,6]),big:()=>1n},onMessage(data){data.values[0]+=10;return ctx.transfer({values:data.values},[data.values.buffer]);}};}`;
  for(const context of ['main','worker:transfer']){const p=plan('transfer-'+context,text,{context}),h=harness([p]);await completed(h.runtime,h.runtime.start(p));
    const values=new Uint8Array([1,2,3]),resultPromise=h.runtime.postMessage({...p,data:{values},transfer:[values.buffer]});equal(values.byteLength,0,'caller ArrayBuffer detached synchronously');const result=await resultPromise;check(result.values instanceof Uint8Array);equal([...result.values],[11,2,3]);
    const typed=await h.runtime.invokeDirect({...p,method:'typed'});check(typed instanceof Uint8Array);equal([...typed],[5,6]);equal((await done(h.runtime,h.runtime.invoke({...p,method:'typed'}))).error.code,'RESULT_NOT_JSON');equal((await done(h.runtime,h.runtime.invoke({...p,method:'big'}))).error.code,'RESULT_NOT_JSON');h.runtime.dispose();
  }
});
await test('program errors and missing dependencies isolate healthy programs',async()=>{
  const good=plan('good','export const answer=()=>42;', {context:'worker:isolated'}),bad=plan('bad','throw new Error("bad init");',{context:'worker:isolated'}),missing=plan('missing','',{availability:'missing-source'}),h=harness([good,bad,missing]);
  throws(()=>h.runtime.start(missing),'UNAVAILABLE_PROGRAM');const receipts=[h.runtime.start(good),h.runtime.start(bad)];await completed(h.runtime,receipts[0]);equal((await done(h.runtime,receipts[1])).state,'error');equal(await h.runtime.invokeDirect({...good,method:'answer'}),42);equal(h.runtime.status(good).state,'running');h.runtime.dispose();
});
await test('hung Worker cooperative stop stays pending, forced termination cancels it honestly',async()=>{
  const p=plan('hung','export const hang=()=>{while(true){}};',{context:'worker:hung'}),h=harness([p]);await completed(h.runtime,h.runtime.start(p));const invoke=h.runtime.invoke({...p,method:'hang'});await delay(20);const stop=h.runtime.stop(p);await delay(20);equal(h.runtime.poll(invoke).state,'cancelled');equal(h.runtime.poll(stop).state,'running');equal(h.runtime.status(p).state,'stopping');
  await completed(h.runtime,h.runtime.terminateContext({context:p.context}));await completed(h.runtime,stop);equal(h.runtime.status().contexts.length,0);h.runtime.dispose();
});
await test('document replacement promptly terminates Workers and blocks old activations',async()=>{
  const p=plan('document','export function activate(ctx){return {exports:{write:()=>ctx.call("fields.write",{})}};}',{context:'worker:document'}),h=harness([p]);await completed(h.runtime,h.runtime.start(p));let release;h.hold=new Promise(resolve=>release=resolve);const pending=h.runtime.invokeDirect({...p,method:'write'});const rejection=rejects(()=>pending,'CONTEXT_TERMINATED');await delay(10);h.document={token:'next-document',ready:false};h.runtime.reconcile();release();await rejection;await delay(5);equal(h.calls.length,0);equal(h.runtime.status().contexts.length,0);equal(h.runtime.status().instances.length,0);h.runtime.dispose();
});
await test('program results preserve UTF-8 and escaped strings across 64 KiB',async()=>{
  const payload={'a\\\n🧭':[true,null,false,-0,1e-9,1e21,'"\u0000\b\t\f\r\n\u000b\ud800\u07ff\u0800']};
  const remaining=65536-Buffer.byteLength(JSON.stringify({...payload,tail:''}));
  const p=plan('bytes','export const sized=n=>({...'+JSON.stringify(payload)+',tail:"x".repeat(n)})'),h=harness([p]);
  await completed(h.runtime,h.runtime.start(p));
  const invoke=n=>h.runtime.invoke({...p,method:'sized',args:[n]});
  const exact=await done(h.runtime,invoke(remaining));
  equal(exact.state,'completed');
  equal(Buffer.byteLength(JSON.stringify(exact.result)),65536);
  equal(Buffer.byteLength(JSON.stringify((await done(h.runtime,invoke(remaining+1))).result)),65537);
  h.runtime.dispose();
});
await test('program job history follows retained size and preserves the newest complete result',async()=>{
  const p=plan('sized','export const value=()=>3; export const many=()=>Array(9000).fill(1); export const text=n=>"x".repeat(n); export function cycle(){const v={};v.self=v;return v;}');
  const h=harness([p]),r=h.runtime;
  await completed(r,r.start(p));
  const first=r.invoke({...p,method:'many'});
  equal((await done(r,first)).result.length,9000);
  for(let n=0;n<145;n++)await completed(r,r.invoke({...p,method:'value'}));
  equal(r.poll(first).result[8999],1);
  equal((await done(r,r.invoke({...p,method:'cycle'}))).error.code,'RESULT_NOT_JSON');
  const length=r.status().limits.historyBytes;
  equal((await done(r,r.invoke({...p,method:'text',args:[length]}))).result.length,length);
  throws(()=>r.poll(first),'MISSING_JOB');
  equal(r.status().jobs.pending,0);
  r.dispose();
});
await test('temporary document readiness fences commands without killing unchanged activation',async()=>{
  let release;globalThis.__readyGate=new Promise(resolve=>release=resolve);
  const p=plan('ready-gate',`export async function activate(ctx){await globalThis.__readyGate;return {exports:{write:()=>ctx.call('fields.write',{})}};}`),h=harness([p]);const receipt=h.runtime.start(p);await delay(10);const generation=h.runtime.status(p).generation;
  h.document.ready=false;h.runtime.reconcile({reason:'undo-busy'});release();await completed(h.runtime,receipt);equal(h.runtime.status(p).state,'running');await rejects(()=>h.runtime.invokeDirect({...p,method:'write'}),'NOT_READY');h.document.ready=true;h.runtime.reconcile({reason:'undo-completed'});equal(h.runtime.status(p).generation,generation);await h.runtime.invokeDirect({...p,method:'write'});equal(h.calls.length,1);h.runtime.dispose();delete globalThis.__readyGate;
});
await test('disabled dependencies suspend and resume, explicit stop stays stopped',async()=>{
  for(const context of ['main','worker:availability']){const p=plan('availability','export const value=()=>1;',{context}),h=harness([p]);await completed(h.runtime,h.runtime.start(p));h.set({...p,availability:'disabled'});h.runtime.reconcile();
    const start=elapsed();
    while(h.runtime.status(p).state==='stopping' && elapsed()-start<3000)await delay(2);
    equal(h.runtime.status(p).state,'stopped');h.set(p);await completed(h.runtime,h.runtime.reconcile().jobs[0]);equal(h.runtime.status(p).state,'running');await completed(h.runtime,h.runtime.stop(p));h.set({...p,availability:'disabled'});h.runtime.reconcile();h.set(p);h.runtime.reconcile();equal(h.runtime.status(p).state,'stopped');h.runtime.dispose();}
});
await test('ordinary native hooks have no artificial execution quota and remain counted after stop',async()=>{
  let release;globalThis.__workGate=new Promise(resolve=>release=resolve);const p=plan('work-limit','export const pending=()=>globalThis.__workGate;'),h=harness([p]);await completed(h.runtime,h.runtime.start(p));const pending=[];
  for(let n=0;n<160;n++)pending.push(h.runtime.invokeDirect({...p,method:'pending'}).catch(e=>e.code));equal(h.runtime.status().main.pendingWork,160);await completed(h.runtime,h.runtime.stop(p));equal(h.runtime.status().main.pendingWork,160,'stopping cannot pretend to cancel arbitrary pending JS');release(null);await Promise.all(pending);equal(h.runtime.status().main.pendingWork,0);h.runtime.dispose();delete globalThis.__workGate;
});
await test('synchronous status bursts preserve each transition and errors survive both realms',async()=>{
  const plans=Array.from({length:145},(_,i)=>plan('burst-'+i,'export const ok=true;'));
  const h=harness(plans);
  for(const p of plans)h.runtime.stop(p);
  await delay(0);
  equal(h.events.filter(e=>e.type==='instance'&&e.state==='stopped').map(e=>e.id),plans.map(p=>p.id));
  h.runtime.dispose();
  for(const context of ['main','worker:'+'a'.repeat(600)]){
    const p=plan('error','export function fail(){throw Error("X".repeat(16384));}',{context}),w=harness([p]);
    await completed(w.runtime,w.runtime.start(p));
    const job=await done(w.runtime,w.runtime.invoke({...p,method:'fail'}));
    equal(job.error?.message,'X'.repeat(16384));
    w.runtime.dispose();
  }
});
await test('autostart has no job quota and busy Workers remain terminable',async()=>{
  const shared={owner:'scene',id:'wave-source',revision:0,signature:'wave',text:'export const answer=()=>42;'};
  const plans=Array.from({length:70},(_,i)=>plan('wave-'+i,shared.text,{source:shared,start:'ready'})),h=harness(plans);h.runtime.reconcile();const deadline=elapsed()+1500;while(h.runtime.status().instances.filter(i=>i.state==='running').length<70&&elapsed()<deadline)await delay(5);equal(h.runtime.status().instances.filter(i=>i.state==='running').length,70);equal(h.runtime.status().main.modules,1);h.runtime.dispose();
  const p=plan('capacity-hung','export const hang=()=>new Promise(()=>{});',{context:'worker:capacity'}),w=harness([p]);await completed(w.runtime,w.runtime.start(p));for(let n=0;n<64;n++)w.runtime.invoke({...p,method:'hang'});w.runtime.invoke({...p,method:'hang'});equal(w.runtime.status().jobs.pending,65);await completed(w.runtime,w.runtime.terminateContext({context:p.context}));equal(w.runtime.status().contexts.length,0);w.runtime.dispose();
});
await test('readiness loss between admission and scheduled launch retries without immortal queued activation',async()=>{
  const p=plan('admitted-ready','export const value=()=>9;'),h=harness([p]);const receipt=h.runtime.start(p);h.document.ready=false;
  equal((await done(h.runtime,receipt)).error.code,'NOT_READY');equal(h.runtime.status(p).state,'error');equal(h.runtime.status(p).reason,'native-not-ready');
  h.document.ready=true;const resumed=h.runtime.reconcile();equal(resumed.jobs.length,1);await completed(h.runtime,resumed.jobs[0]);equal(await h.runtime.invokeDirect({...p,method:'value'}),9);h.runtime.dispose();
});
await test('live edit restarts with many unrelated pending calls',async()=>{
 let release;globalThis.__restartGate=new Promise(r=>release=r);const a=plan('restart-a','export const version=()=>1;'),b=plan('restart-b','export const hold=()=>globalThis.__restartGate;'),h=harness([a,b]);
 await completed(h.runtime,h.runtime.start(a));await completed(h.runtime,h.runtime.start(b));const pending=[];for(let n=0;n<64;n++)pending.push(h.runtime.invoke({...b,method:'hold'}));
 h.set({...a,signature:'new-a',source:{...a.source,signature:'module-next',revision:1,text:'export const version=()=>2;'}});h.runtime.reconcile();equal(h.runtime.status(a).desired,true);await delay(10);equal(h.runtime.status(a).state,'running');
 release(null);for(const receipt of pending)await completed(h.runtime,receipt);const deadline=elapsed()+1000;while(h.runtime.status(a).state!=='running'&&elapsed()<deadline)await delay(2);equal(h.runtime.status(a).state,'running');equal(await h.runtime.invokeDirect({...a,method:'version'}),2);h.runtime.dispose();delete globalThis.__restartGate;
});
await test('cooperative Worker stop retains reserved bounded admission at SDK request capacity',async()=>{
 const p=plan('stop-capacity',`export function activate(ctx){ctx.resources.interval(()=>{},10);return {exports:{hold:()=>new Promise(r=>setTimeout(()=>r(null),100))}};}`,{context:'worker:stop-capacity'}),h=harness([p]);await completed(h.runtime,h.runtime.start(p));const requests=[];for(let n=0;n<128;n++)requests.push(h.runtime.invokeDirect({...p,method:'hold'}).catch(e=>e.code));
 equal(h.runtime.status().contexts[0].pendingRequests,128);await completed(h.runtime,h.runtime.stop(p));equal(h.runtime.status(p).state,'stopped');equal(h.runtime.status().contexts.length,0);await Promise.all(requests);h.runtime.dispose();
});
console.log(JSON.stringify({passed:true,assertions:count,timings,sourceSHA256:createHash('sha256').update(source).digest('hex'),scope:'CPU native ESM and actual Node Workers; no browser, WebGPU, Frame UI or HASH qualification'},null,2));
await writeFile(new URL('./results/scene-program-runtime.json',import.meta.url),JSON.stringify({passed:true,assertions:count,timings,sourceSHA256:createHash('sha256').update(source).digest('hex')},null,2));
} finally {for(const adapter of workerAdapters)adapter.terminate();}
    return finalizeCapturedScript("sceneProgramRuntime", _logs);
  })(_imp1_performance);
}

// Scene program plans
export async function sceneProgramPlansChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=fs.readFileSync(new URL('../index.html',import.meta.url),'utf8');
const core=await loadActualBrowserFrameWasmCore();
const code=['frameProgramKey','createSceneProgramPlans','frameProgramSnapshot'].map(n=>extractFunction(html,n)).join('\n');
const {create,snapshot}=new Function('crypto',code+';return {create:createSceneProgramPlans,snapshot:frameProgramSnapshot};')(webcrypto),
A='a'.repeat(32),B='b'.repeat(32),S='1'.repeat(32),D='2'.repeat(32),I='3'.repeat(32),K='4'.repeat(32),checks=[];
const src=(text='export function activate(ctx){return {read:()=>ctx.owner}}')=>({id:S,revision:0,name:'Source',kind:'source',refs:[],payload:{language:'javascript',text}}),descriptor=(patch={})=>({id:D,revision:0,name:'Example',kind:'opaque',refs:[{kind:'record',owner:'scene',id:S},{kind:'field',owner:A,field:'param:size x'}],payload:{format:'frame.scene-control',version:1,data:{source:0,context:'main',start:'manual',bindings:{size:1},...patch}}});
let root={records:[src()]},nodes=new Map([[A,[{nativeHash:A,enabled:true,visible:true,authorData:{records:[descriptor()]}}]]]),doc={token:'doc-a',ready:true};let calls=0;
const p=create({getDocument:()=>doc,collect:()=>snapshot(root,[...nodes.values()].flat(),rows=>{
  calls++;
  for(const [,,,records] of rows)for(const r of records)if(r.kind==='source')assert.ok(Number.isInteger(r.payload.text));
  return core.sceneControl(3,rows);
})}),get=()=>p.get({owner:A,id:D}),check=(name,run)=>{run();checks.push({name,pass:true});};
check('Actual typed descriptor resolves source and field address',()=>{const q=get();assert.equal(q.availability,'available');assert.equal(q.source.text,root.records[0].payload.text);assert.equal(q.bindings.size.owner,A);assert.equal(q.bindings.size.field,'param:size x');});
check('A resolved snapshot is read once per invalidation regardless of guard count',()=>{
 const before=calls;
 for(let i=0;i<1000;i++)assert.equal(get().source.text,root.records[0].payload.text);
 assert.equal(calls,before);
 const d=nodes.get(A)[0].authorData.records[0],data=d.payload.data;
 data.imports={first:0,second:0};
 p.invalidate();
 const plan=get();
 assert.equal(calls,before+1);
 assert.equal(plan.source,plan.imports.first);
 assert.equal(plan.imports.second,plan.imports.first);
 delete data.imports;p.invalidate();
 assert.notEqual(get().signature,plan.signature);
});
check('Owner resolution distinguishes missing, ambiguous, empty and external records',()=>{
 const d=nodes.get(A)[0].authorData.records[0],ref=d.refs[0],source=root.records[0];
 ref.owner=B;p.invalidate();
 assert.equal(get().error.code,'MISSING_OWNER');
 nodes.set(B,[{nativeHash:B}]);p.invalidate();
 assert.equal(get().error.code,'MISSING_SOURCE');
 nodes.get(B)[0].authorData={records:[source]};
 nodes.get(B).push({nativeHash:B});p.invalidate();
 assert.equal(get().error.code,'AMBIGUOUS_OWNER');
 nodes.get(B).pop();p.invalidate();assert.equal(get().source.owner,B);
 nodes.get(A)[0].fileSource={};p.invalidate();assert.equal(p.read().length,0);
 delete nodes.get(A)[0].fileSource;nodes.delete(B);ref.owner='scene';p.invalidate();
});
check('Direct object bindings preserve inert typed addresses alongside field bindings',()=>{const d=nodes.get(A)[0].authorData.records[0];d.refs.push({kind:'object',owner:A});d.payload.data.bindings.body=2;p.invalidate();assert.equal(get().availability,'available');assert.deepEqual(get().bindings.body,{kind:'object',owner:A});assert.equal(get().bindings.size.field,'param:size x');});
check('Missing and unresolved object targets remain explicit inert addresses',()=>{const ref=nodes.get(A)[0].authorData.records[0].refs[2];ref.owner=B;p.invalidate();assert.equal(get().availability,'available');assert.deepEqual(get().bindings.body,{kind:'object',owner:B});ref.unresolved=true;p.invalidate();assert.equal(get().availability,'available');assert.deepEqual(get().bindings.body,{kind:'object',owner:B,unresolved:true});delete ref.unresolved;});
check('Object target changes invalidate activation signatures; unsupported binding kinds still reject',()=>{const d=nodes.get(A)[0].authorData.records[0],before=get().signature;d.refs[2].owner=A;p.invalidate();assert.notEqual(get().signature,before);d.refs[2]={kind:'source',owner:A};p.invalidate();assert.equal(get().error.code,'INVALID_BINDING');d.refs.pop();delete d.payload.data.bindings.body;p.invalidate();assert.equal(get().availability,'available');});
check('Unrelated parameter/visibility changes keep execution signature',()=>{const sig=get().signature;nodes.get(A)[0].visible=false;nodes.get(A)[0].params={x:30};p.invalidate();assert.equal(get().signature,sig);assert.equal(get().availability,'available');});
check('Disable is independent of visibility',()=>{nodes.get(A)[0].enabled=false;p.invalidate();assert.equal(get().availability,'disabled');nodes.get(A)[0].enabled=true;p.invalidate();assert.equal(get().availability,'available');});
check('Revision rewind with different source text cannot reuse execution signature',()=>{const sig=get().signature;root.records[0].payload.text='export const changed=true;';p.invalidate();assert.notEqual(get().signature,sig);});
check('Typed descriptor rejects invalid context, imports and bindings',()=>{
  const d=nodes.get(A)[0].authorData.records[0],base=d.payload.data;
  for (const extra of [{context:'worker:'},{imports:{constructor:0}},{bindings:{name:-1}},{source:2.5},{params:[]}]){
    d.payload.data={...base,...extra};p.invalidate();assert.equal(get().availability,'unavailable');assert.equal(get().error.code,'INVALID_DESCRIPTOR');
  }
  d.payload.data=base;p.invalidate();assert.equal(get().availability,'available');
});
check('Malformed descriptor does not invalidate independent source data',()=>{const d=nodes.get(A)[0].authorData.records[0];d.payload.data.unexpected=true;p.invalidate();assert.equal(get().availability,'unavailable');assert.equal(get().error.code,'INVALID_DESCRIPTOR');delete d.payload.data.unexpected;p.invalidate();});
check('Long binding names and Worker names retain the original address',()=>{
  const d=nodes.get(A)[0].authorData.records[0].payload.data,key='part-'.repeat(200);
  d.context='worker:'+key;d.bindings[key]=1;p.invalidate();
  assert.equal(get().context,d.context);assert.equal(get().bindings[key].owner,A);
  delete d.bindings[key];d.context='main';p.invalidate();
});
check('Explicit malformed contexts never silently choose main',()=>{const d=nodes.get(A)[0].authorData.records[0];for(const value of [null,false,0,'',['main'],{}]){d.payload.data.context=value;p.invalidate();assert.equal(get().error.code,'INVALID_DESCRIPTOR');}delete d.payload.data.context;p.invalidate();assert.equal(get().context,'main');d.payload.data.context='main';p.invalidate();});
check('Missing source is unavailable, not fabricated code',()=>{const saved=root.records;root.records=[];p.invalidate();assert.equal(get().error.code,'MISSING_SOURCE');root.records=saved;p.invalidate();});
check('Unresolved sources do not retarget by coincident ID',()=>{const r=nodes.get(A)[0].authorData.records[0].refs[0];r.unresolved=true;p.invalidate();assert.equal(get().availability,'unavailable');delete r.unresolved;p.invalidate();});
check('Missing field owner is retained as typed unavailable address',()=>{nodes.get(A)[0].authorData.records[0].refs[1].owner=B;p.invalidate();assert.equal(get().availability,'available');assert.equal(get().bindings.size.owner,B);});
check('Unsupported descriptor version is retained and unavailable',()=>{const d=nodes.get(A)[0].authorData.records[0];d.payload.version=2;p.invalidate();assert.equal(get().error.code,'UNSUPPORTED_VERSION');d.payload.version=1;p.invalidate();});
check('Plain sources and other opaque formats are inert',()=>{root.records.push({id:I,kind:'opaque',revision:0,refs:[],payload:{format:'other',version:1,data:{}}});p.invalidate();assert.equal(p.read().length,1);});
check('Same source supports distinct owner identities',()=>{nodes.set(B,[{nativeHash:B,enabled:true,authorData:{records:[structuredClone(descriptor({context:'worker:shared'}))]}}]);p.invalidate();const q=p.get({owner:B,id:D});assert.equal(q.context,'worker:shared');assert.equal(q.source.id,get().source.id);assert.notEqual(q.owner,get().owner);});
check('Changed binding-record target changes activation signature',()=>{const d=nodes.get(A)[0].authorData.records[0];const ref=d.refs[1];root.records.push({id:K,revision:0,name:'Binding',kind:'binding',refs:[{kind:'field',owner:A,field:'param:size x'}],payload:{target:0}});d.refs[1]={kind:'record',owner:'scene',id:K};p.invalidate();const before=get().signature;root.records.at(-1).refs[0].field='param:size y';root.records.at(-1).revision++;p.invalidate();assert.notEqual(get().signature,before);assert.equal(get().bindings.size.field,'param:size y');d.refs[1]=ref;root.records.pop();p.invalidate();});
check('Native owner collision cannot produce a runnable program',()=>{nodes.set(A,[nodes.get(A)[0],{nativeHash:A}]);p.invalidate();assert.equal(get().error.code,'AMBIGUOUS_OWNER');});
check('Document retirement exposes no active plans',()=>{doc={token:'doc-b',ready:false};p.invalidate({document:true});assert.deepEqual(p.read(),[]);});
check('The VM uses per-module identities without serializing ESM text as keys',()=>{
 assert.equal((html.match(/function\s+frameValueKey\b/g)||[]).length,1);
 assert.ok(!hasCode(code,'frameValueKey('));
 assert.ok(!hasCode(extractFunction(html,'createSceneProgramRuntime'),'frameValueKey('));
});
check('GPU Path Tracer runtime is shipped with native environment and shader modules',()=>{assert.ok(hasCode(html,'function createFramePathTracer('));assert.ok(hasCode(html,'function decodeRGBE(bytes)'));});
console.log(JSON.stringify({pass:true,checks},null,2));
    return finalizeCapturedScript("sceneProgramPlans", _logs);
  })();
}

// Scene refresh work
export async function sceneRefreshWorkChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 const line=start=>extractStatement(html,start);
 const counts={},count=name=>(...args)=>{counts[name]=(counts[name]||0)+1;return args;};
 const dependencies={
  window:{frameEngine:{draw:count('draw'),requestLibrary:count('library')},FrameSpline:{request:count('spline')}},document:{},definitions:{},FrameSceneControl:{},FrameAuthorData:{},FrameFields:{},FrameParameters:{},FramePlugins:{dispatch:count('dispatch')},
  frameReadHierarchy:run=>run(),renderTree:count('tree'),renderAttributes:count('attributes'),frameSyncMaterialUV:count('uv'),syncHUD:count('hud'),refreshTabActions:count('actions'),frameRefreshAnimationUI:count('animation'),frameSyncEngineVisibility:count('visibility'),frameSyncMaterials:count('materials')
 };
 const core=Function(...Object.keys(dependencies),line('function frameResourceURL(')+'\n'+line('function render(){')+'\n'+line(' const core={get engine(){')+';return core;')(...Object.values(dependencies));
 assert.equal(core.resourceURL('models/car.hash'),'models/car.hash','The actual resource resolver retains ordinary relative paths');
 core.refresh();
 assert.equal(counts.tree,1,'One refresh renders the Objects Browser once');
 assert.equal(counts.visibility,1,'One refresh synchronizes native authoring exactly once');
 assert.equal(counts.materials,1,'One refresh retains material synchronization');
 assert.equal(counts.spline,1,'One refresh retains spline evaluation request');
 assert.equal(counts.library,1,'One refresh retains library evaluation request');
 assert.equal(counts.draw,1,'One refresh retains viewport redraw');
 checks.push({name:'Actual Scene Control refresh retains one complete render and native synchronization',pass:true});
 for(let i=1;i<100;i++)core.refresh();
 assert.equal(counts.visibility,100,'Repeated refreshes never duplicate native serialization/synchronization');
 assert.equal(counts.tree,100);assert.equal(counts.materials,100);assert.equal(counts.draw,100);
 checks.push({name:'100 Scene Control refreshes perform exactly 100 native synchronizations',pass:true});
 return {pass:true,checks,counts,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};
}

async function controlPresentationChecks(){
  const checks=[],tasks=[],replies=[],active=[];
  class PostedChannel{
    port1={};
    port2={postMessage:data=>tasks.push(()=>this.port1.onmessage({data}))};
  }
  const create=Function('MessageChannel',extractFunction(html,'createControlSurfaces')+';return createControlSurfaces;')(PostedChannel);
  const runtime=create({onRangeActive:(v,id)=>active.push(v?id:0),onControlSettled:id=>replies.push(id)});
  const range=Object.assign(new EventTarget(),{type:'range'}),key={};
  const detach=runtime.observeRange(range,key),fire=type=>range.dispatchEvent(new Event(type));
  const run=()=>{while(tasks.length)tasks.shift()();};
  fire('pointerdown');
  const send=()=>key.issue(async (gesture,turn)=>({gesture,turn}));
  const single=await send();
  assert.ok(single.turn>0&&single.gesture===active[0]);
  assert.deepEqual(replies,[]);
  run();
  assert.deepEqual(replies,[single.turn]);
  assert.equal(typeof key.issue,'function');
  checks.push({name:'One range call publishes at the next task while the pointer is still down',pass:true});
  const batch=await send(),follower=await send();
  assert.equal(batch.gesture,follower.gesture);
  assert.ok(follower.turn>batch.turn&&batch.turn>single.turn);
  assert.equal(replies.length,1);
  run();
  assert.deepEqual(replies,[single.turn,batch.turn,follower.turn]);
  checks.push({name:'The following transform is submitted before its batch can publish',pass:true});
  const wait=Promise.withResolvers();
  fire('pointerup');
  const pending=key.issue((gesture,turn)=>{
    assert.equal(gesture,batch.gesture);
    assert.equal(turn,-1);
    return wait.promise;
  });
  fire('change');
  run();
  assert.equal(replies.length,3);
  wait.resolve();
  await pending;
  assert.equal((await send()).turn,-1);
  run();
  assert.deepEqual(replies.slice(3),[0]);
  assert.equal(key.issue,null);
  assert.deepEqual(active,[single.gesture,0]);
  checks.push({name:'Release drains the final reply chain, including the change event, exactly once',pass:true});
  fire('input');
  const retry=await send();
  assert.ok(retry.gesture>batch.gesture);
  assert.throws(()=>key.issue(()=>{throw Error('stopped');}),/stopped/);
  fire('pointercancel');
  run();
  assert.equal(key.issue,null);
  fire('pointerdown');
  await send();
  detach();
  run();
  assert.equal(replies.at(-1),0);
  assert.equal(key.issue,null);
  checks.push({name:'Cancel and removal cannot leave a range holding a scene frame',pass:true});
  return {pass:true,checks};
}

export const sceneControlAiCpuStages = [
  {id: "controlPresentation", run: controlPresentationChecks},
  {id: "aiCollaborationCPU", run: collaborationChecks},
  {id: "creationSanityCPU", run: creationSanityCPUChecks},
  {id: "sceneCreateNameCPU", run: sceneCreateNameCPUChecks},
  {id: "sceneControlData", run: sceneControlDataChecks},
  {id: "sceneControlDataReview", run: sceneControlDataReviewChecks},
  {id: "sceneDataDocsBarrier", run: sceneDataDocsBarrierChecks},
  {id: "sceneParameters", run: sceneParametersChecks},
  {id: "sceneReservations", run: sceneReservationsChecks},
  {id: "sceneAuthoringStartup", run: sceneAuthoringStartupChecks},
  {id: "sceneStartupDiagnostics", run: sceneStartupDiagnosticsChecks},
  {id: "sceneDocumentation", run: sceneDocumentationChecks},
  {id: "sceneFieldWrites", run: sceneFieldWritesChecks},
  {id: "sceneProgramRuntime", run: sceneProgramRuntimeChecks},
  {id: "sceneProgramPlans", run: sceneProgramPlansChecks},
  {id: "sceneRefreshWork", run: sceneRefreshWorkChecks},
];

export const sceneControlAiCpuChecks = (options = {}) => runCPUSuite("scene-control-ai-cpu", sceneControlAiCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("scene-control-ai-cpu", sceneControlAiCpuStages, {cli: true, reportFile: "scene-control-ai-cpu.json"}));
}
