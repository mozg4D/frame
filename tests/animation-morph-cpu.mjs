import {uiHistorySource} from './command-session-fixture.mjs';
import {isMainModule, runCPUSuite, createCapturedConsole} from "./test-policy.mjs";
import assert from "node:assert/strict";
import vm from "node:vm";
import {readFile} from "node:fs/promises";
import {createHash} from "node:crypto";
import {pathToFileURL} from "node:url";
import {authoringStampFixture} from "./plugins-core-cpu.mjs";
import {html} from "./scene-data-runtime.mjs";
import {extractBetween, extractFunction, extractStatement, hasCode, replaceCode, countCode} from "./source-extract.mjs";
import {performance as _imp1_performance} from "node:perf_hooks";

// Animation transaction
const {animationTransactionFixture, animationTransactionChecks} = await (async () => {
  // CPU execution of shipped curve math, transactions, native snapshots and history.
// Rendering/DOM/engine transport adapters are inert; this is not a native GPU claim.

const negative=JSON.parse(await readFile(new URL('fixtures/animation-contract-negative.json',import.meta.url),'utf8'));
const sha=s=>createHash('sha256').update(s).digest('hex'),plain=v=>JSON.parse(JSON.stringify(v));
function part(source,start,end='\n'){return end==='\n'?extractStatement(source,start):extractBetween(source,start,end);}
function transaction(source){return part(source,'function frameAnimationTransaction(','async function frameAddAttributeKeys(');}
function animationTransactionFixture({source=html,oldTransaction=false,oldInsert=false,rollbackV1=false}={}){
 const e=authoringStampFixture(),counts={evaluate:0,refresh:0,draw:0,selection:0};
 Object.assign(e,{frameCurves:{selection:[],context:[],editing:false},frameAnimationRevision:0,counts,activeTab:'tabAttributes',playing:false,FRAME_TRANSFORM_FIELDS:['position','rotation','scale'],lastAttrKey:null,selectionArea:'objects',FrameSpline:{sourceNode:n=>n,request:()=>{}},syncHUD:()=>{},frameDrawCurves:()=>counts.draw++,renderAttributes:()=>{},current:()=>e.nodes[0],node:id=>e.nodes.find(n=>n.id===id),numberOptions:()=>({}),frameCurvesChannels:()=>[],frameCurvesBeginSelection:()=>counts.selection++,frameRefreshAnimationUI:()=>counts.refresh++,FramePluginTags:{params:()=>{}},throwEvaluation:0,throwEvaluationAlways:false});
 e.materials.push({uid:'default',rough:10},{uid:'material',rough:30});
 e.frameDefaultMaterials=[e.materials[0]];e.frameShareBoundMaterials=()=>{};
 // Execute the actual editor restoration too: ordinary restore clears ephemeral Curves selection.
 e.selectionVersion=0;e.frameShowCurves=()=>{};e.FrameMorph.restoreEditor=vm.runInContext('('+part(source,'function restoreEditor(','  function sceneChannels(')+')',e);
 // Use the editor's real HASH matrix adapter and playback bindings. Only the
 // UI snapshot transport and the final GPU publication are fixture-owned.
 const hash=e.nodes[0].nativeHash;
 e.scene.records=new Map();e.poseWorlds=new Map();e.poseRecordCache={records:e.scene.records,objects:[{hash}]};
 vm.runInContext(part(source,'const FM=(()=>{','const CAMERA_RELATIVE_WGSL=')+
   ['nativeRecord','poseIndex','nativePut','nativeValue','objectLocal','putPackedFrame','publishAnimationFrame',
    'animationPlayback','animationTransform'].map(n=>extractFunction(source,n)).join('\n'),e);
 e.window.frameEngine.animationPlayback=e.animationPlayback;
 e.window.frameEngine.animationTransform=e.animationTransform;
 e.window.frameEngine.uiFrames=()=>[{hash,matrix:e.nativeValue(hash,'matrix')??null}];
 e.window.frameEngine.restoreUIFrames=frames=>e.publishAnimationFrame(hash,frames?.[0]?.matrix??null);
 e.window.frameEngine.animationFinish=()=>{};
 e.creaseWrites=[];e.window.frameEngine.setMeshCreaseAngle=e.window.frameEngine.setAnimatedPolygonCrease=(owner,value)=>e.creaseWrites.push([owner,value]);
 e.FramePlugins.dispatch=kind=>{if(kind==='animation'){counts.evaluate++;if(e.throwEvaluationAlways||e.throwEvaluation-->0)throw Error('injected evaluation failure');}};
 const crease=(hasCode(source,'const frameDefaultCreaseAngle=')?part(source,'const frameDefaultCreaseAngle=')+'\n':'')+(hasCode(source,'const framePolygonCreaseType=')?part(source,'const framePolygonCreaseType=')+'\n':'');
 const code=crease+part(source,'function frameIsPLAPath(')+part(source,'function framePackTrack(','function frameDescriptor(')+part(source,'function frameSetAuto(','// A menu owns')+part(source,'function frameEvaluateAnimation(','function frameAnimationTransaction(')+(oldTransaction?negative.transaction:rollbackV1?negative.rollbackV1.transaction:transaction(source))+'\n'+part(source,'async function frameAddAttributeKeys(','function animationMenuItems(')+(oldInsert?negative.insert:part(source,'function frameCurvesInsertAt(','function frameCurvesPointerDown('))+'\n'+part(source,'function frameCurvesSelect(','function frameCurvesSelectionState(')+part(source,'const frameTextureRemovalHistory=')+part(source,'async function frameApplyUiLease(')+uiHistorySource(source);
 vm.runInContext(code,e);
 e.seed=(path='position',owner='a')=>{let tracks=e.frameChannels.get(owner);if(!tracks)e.frameChannels.set(owner,tracks=new Map());const t={kind:'number',dimensions:path==='param:size x'||path==='material:rough'?1:3,base:path==='param:size x'?100:path==='material:rough'?30:[0,0,0],keys:new Map()};for(const [f,v]of [[0,0],[20,20],[40,10]])t.keys.set(f,{v:t.dimensions===1?100+v:[v,v*2,v*3],interp:'soft',auto:[true,true,true]});tracks.set(path,t);return t;};
 e.seed();e.channels=[{h:'a',path:'position',axis:0,id:'a|position|0'}];e.timelineFrame=0;
 e.state=()=>e.snapshot();e.insert=(frame=10,channels=e.channels,value=null)=>e.frameCurvesInsertAt(frame,channels,value);e.tracks=()=>JSON.stringify(e.frameSerializeChannels());e.native=()=>plain(Object.fromEntries(e.FRAME_TRANSFORM_FIELDS.map(path=>[path,e.animationTransform(hash,path)])));
 return e;
}
function morphCaptureFixture(size, {source=html, polygon=false}={}) {
 const e=animationTransactionFixture({source}), n=e.nodes[0], scope=e.frameChannels.get(n.id);
 scope.clear();e.Map=Map; // Same realm as the binary Morph track writer.
 const vertices=Object.fromEntries(Array.from({length:size},(_,i)=>[i,[i,1,2]]));
 const ref={vertices,segments:{},freeHandles:{}}, reads={references:0,samples:0,syncs:0};
 if(!polygon){
  ref.segments['edge:0']={a:'0',b:'1',ha:[1,2,3],hb:[4,5,6]};
  ref.freeHandles['1']={in:[7,8,9],out:[0,0,0]};
  n.splineData=structuredClone(ref);
  n.splineData.vertices['1'][2]=17;
  n.splineData.segments['edge:0'].hb[1]=-6;
  n.splineData.freeHandles['1'].in[0]=92;
  ref.vertices=new Proxy(vertices,{ownKeys:v=>{reads.references++;return Reflect.ownKeys(v);}});
 }else{n.type='mesh';delete n.splineData;}
 const p={id:'P',name:'Pose',interpolation:'Linear',keys:[{q:0,regions:[]}]};
 n.tags=[{kind:'morph',uid:'fixture',poses:[p],active:p.id,reference:ref,params:{mode:'Edit',Pose:25}}];
 e.frameCurves.morphPose={owner:n.id,pose:p.id,reference:ref,dirty:true};
 e.timelineFrame=25;e.frameUITransaction=true;
 e.FrameSpline.selection=()=>new Set();e.FrameSpline.componentVertices=()=>new Set();
 e.frameCurvesChooseContext=()=>{};
 e.frameEngine={scene:{meshes:[{hashId:n.nativeHash}]},morphEnsure:async()=>{},morphCapture:async()=>[[1,[10,0,1]]]};
 const wasm=e.frameWasm;
 e.frameWasm={...wasm,animSampleTrack(...args){reads.samples++;return wasm.animSampleTrack(...args);},
  morphSyncTracks(...args){reads.syncs++;return wasm.morphSyncTracks(...args);}};
 const m=vm.runInContext('(()=>{'+part(source,'const FrameMorphMath = (() => {','window.FrameSplinePhysics=(()=>{')+';return FrameMorph;})()',e);
 return {e,n,ref,p,scope,reads,record:chosen=>m.capture(n,undefined,chosen),read:path=>m.poseValue(n,path),
  model:()=>m.model(n,n.tags[0],ref).morphs[0]};
}
async function animationTransactionChecks(){
 const checks=[],timings=[];async function check(name,fn){const t=performance.now();try{await fn();checks.push({name,pass:true,ms:performance.now()-t});}catch(error){checks.push({name,pass:false,error:error.stack});}}
 await check('Arc and Spline model bindings capture a delta pose once and respect explicit empty keys',()=>{
  const {e,p,model}=morphCaptureFixture(8);
  delete p.keys;p.interpolation='Spline';p.deltas=[['v:1',[2,3,4]],['ha:edge:0',[0,5,0]]];
  let calls=0;const capture=e.frameWasm.morphCaptureDeltas;
  e.frameWasm.morphCaptureDeltas=(...args)=>{calls++;return capture(...args);};
  const first=model().keys;
  assert.deepEqual(Array.from(first,k=>k.q),[0,1]);assert.ok(first[1].regions.length);
  assert.equal(model().keys,first);assert.equal(calls,1);
  p.interpolation='Arc';p.deltas=[['v:2',[2,3,4]]];
  assert.notEqual(model().keys,first);assert.equal(calls,2);
  p.keys=[];assert.equal(model().keys,p.keys);assert.equal(calls,2);
  delete p.keys;p.interpolation='Linear';assert.equal(model().directDeltas,true);assert.equal(calls,2);
 });
 await check('Morph Set Key indexes only selected controls and never samples values it overwrites',async()=>{
  const {e,n,ref,scope,reads,record,read}=morphCaptureFixture(128);
  const path='pose:P:hb:edge:0', selected=[{path}];
  read(path)[0]=-123;
  assert.equal(ref.segments['edge:0'].hb[0],4);
  assert.equal(reads.references,0);
  await record(selected);
  assert.deepEqual([...scope.keys()],[path]);
  const track=scope.get(path), k=track.keys.get(25);
  assert.deepEqual(Array.from(k.v),[4,-6,6]);
  assert.deepEqual(Array.from(k.auto),[true,true,true]);
  assert.deepEqual(Array.from(k.modes),['soft','soft','soft']);
  assert.deepEqual(Array.from(track.base),[4,5,6]);
  assert.notEqual(track.base,ref.segments['edge:0'].hb);
  assert.equal(reads.syncs,1);assert.equal(reads.samples,0);
  assert.equal(reads.references,1,'only the shared track writer needs all reference vertices');
  n.splineData.segments['edge:0'].hb[0]=26;
  assert.equal(k.v[0],4);
  e.timelineFrame=50;
  await record(selected);
  assert.equal(track.keys.get(50).v[0],26);
  assert.equal(k.v[0],4);assert.equal(reads.samples,0);
  assert.equal(e.frameCurves.morphPose.dirty,false);
 });
 await check('Morph Set Key visits authored fields once, retaining point, segment, free handle and polygon order',async()=>{
  for(const polygon of [false,true]){
   const size=128,{scope,reads,record}=morphCaptureFixture(size,{polygon});
   await record();
   const expected=Array.from({length:size},(_,i)=>'pose:P:'+(polygon?'':'v:')+i);
   if(!polygon)expected.push('pose:P:ha:edge:0','pose:P:hb:edge:0','pose:P:fi:1','pose:P:fo:1');
   assert.deepEqual([...scope.keys()],expected);
   const get=key=>Array.from(scope.get('pose:P:'+key).keys.get(25).v);
   if(polygon){assert.deepEqual(get('1'),[11,1,3]);assert.deepEqual(get('0'),[0,1,2]);}
   else {assert.deepEqual(get('v:1'),[1,1,17]);assert.deepEqual(get('fi:1'),[92,8,9]);}
   assert.equal(reads.samples,0);assert.equal(reads.syncs,1);
   if(!polygon)assert.equal(reads.references,2,'field enumeration plus one shared track write');
  }
 });
 await check('A seek groups PSR once, preserves sparse base axes and publishes before nested consumers',()=>{
  const e=animationTransactionFixture(),h=e.nodes[0].nativeHash,fields=e.frameChannels.get('a');
  const pos=fields.get('position'),rot=e.seed('rotation'),scl=e.seed('scale');
  pos.base=[0,9,0];for(const k of pos.keys.values())k.axes=[0,2];
  for(const k of scl.keys.values())k.v=[2,3,4];
  for(const k of rot.keys.values())k.v=[0,0,90];
  // Deliberately order scale before rotation, with a non-transform in between.
  e.seed('param:size x');fields.delete('rotation');fields.set('rotation',rot);
  let writes=0;const store=e.nativePut;
  e.nativePut=(...a)=>{if(a[2]==='matrix')writes++;return store(...a);};
  e.poseWorlds.set(h,{});e.frameEvaluateAnimation(20);
  const first=e.nativeValue(h,'matrix');
  assert.equal(writes,1);assert.equal(e.poseWorlds.size,0);assert.equal(e.poseRecordCache.objects[0].matrix,first);
  assert.deepEqual(Array.from(first.slice(9)),[20,9,60]);assert.equal(e.nodes[0].params['size x'],120);
  assert.ok(Math.abs(first[1]-2)<1e-11&&Math.abs(first[3]+3)<1e-11&&Math.abs(first[8]-4)<1e-11);
  pos.keys.get(20).v[0]=-17;e.frameEvaluateAnimation(20);
  assert.equal(e.nativeValue(h,'matrix')[9],-17);assert.equal(first[9],20);assert.equal(writes,2);
  for(const path of ['position','rotation','scale'])e.animationTransform(h,path,path==='scale'?[1,1,1]:[0,0,0]);
  assert.equal(e.nativeValue(h,'matrix'),undefined);assert.equal(e.poseRecordCache.objects[0].matrix,undefined);
 });
 await check('Historical missing-call negative control leaves keys and tangents changed without an Undo entry',async()=>{const e=animationTransactionFixture({oldTransaction:true,oldInsert:true}),before=e.tracks();assert.throws(()=>e.insert(),/frameSyncMotionPath is not defined/);assert.notEqual(e.tracks(),before);assert.ok(e.frameGetTrack('a','position').keys.has(10));assert.equal(e.frameAnimationRevision,0);assert.deepEqual(e.counts,{evaluate:0,refresh:0,draw:0,selection:0});assert.equal(e.undoDepth(),0);await e.replayUiFixture(true);assert.ok(e.frameGetTrack('a','position').keys.has(10));});
 await check('Removing the missing call alone does not repair exceptional partial mutations',()=>{const e=animationTransactionFixture({oldTransaction:true}),before=e.tracks();assert.throws(()=>e.frameAnimationTransaction([],()=>{e.frameInsertCurveKey(e.frameGetTrack('a','position'),10,0);throw Error('partial');}),/partial/);assert.notEqual(e.tracks(),before);assert.equal(e.undoDepth(),0);assert.equal(e.frameAnimationRevision,0);});
 await check('Position insertion preserves sampled curves, one checkpoint and exact Undo/Redo',async()=>{const e=animationTransactionFixture(),before=e.tracks(),sample=()=>Array.from({length:81},(_,i)=>e.frameSampleRaw(e.frameGetTrack('a','position'),i/2));const values=sample(),stamp=e.stamp();const result=e.insert();assert.equal(result.length,1);assert.ok(e.frameGetTrack('a','position').keys.has(10));const next=sample();for(let i=0;i<values.length;i++)for(let a=0;a<3;a++)assert.ok(Math.abs(values[i][a]-next[i][a])<1e-8);assert.equal(e.undoDepth(),1);assert.equal(e.frameAnimationRevision,1);assert.equal(e.counts.evaluate,1);assert.equal(e.counts.refresh,1);assert.equal(e.counts.selection,1);assert.equal(e.stamp().revision,stamp.revision+1);const after=e.tracks();await e.replayUiFixture(true);assert.equal(e.tracks(),before);assert.equal(e.undoDepth(),0);assert.equal(e.redoDepth(),1);await e.replayUiFixture(false);assert.equal(e.tracks(),after);assert.equal(e.undoDepth(),1);assert.equal(e.redoDepth(),0);assert.equal(e.frameUITransaction,0);});
 await check('Multi-channel insertion publishes one history step and authoring stays BUSY until evaluation ends',async()=>{const e=animationTransactionFixture();e.seed('rotation');const channels=[...e.channels,{h:'a',path:'rotation',axis:2,id:'a|rotation|2'}],before=e.tracks();let blocked=0;const dispatch=e.FramePlugins.dispatch;e.FramePlugins.dispatch=(kind,...args)=>{if(kind==='animation'){assert.throws(()=>e.stamp(),x=>x.code==='BUSY');blocked++;}return dispatch(kind,...args);};e.insert(10,channels,7);assert.equal(blocked,1);assert.equal(e.undoDepth(),1);assert.equal(e.frameGetTrack('a','position').keys.get(10).v[0],7);assert.equal(e.frameGetTrack('a','rotation').keys.get(10).v[2],7);await e.replayUiFixture(true);assert.equal(e.tracks(),before);});
 for(const phase of ['before-mutation','after-key-and-tangents','after-two-tracks','after-channel-delete','after-material-and-attribute'])await check('Atomic mutation rollback: '+phase,async()=>{const e=animationTransactionFixture();e.seed('rotation');e.nodes[0].params['size x']=100;const before=e.state(),tracks=e.tracks(),stamp=e.stamp();const error=Error(phase);assert.throws(()=>e.frameAnimationTransaction([],()=>{assert.throws(()=>e.stamp(),x=>x.code==='BUSY');if(phase==='before-mutation')throw error;e.frameInsertCurveKey(e.frameGetTrack('a','position'),10,0);if(phase==='after-two-tracks')e.frameInsertCurveKey(e.frameGetTrack('a','rotation'),10,2);if(phase==='after-channel-delete')e.frameChannels.get('a').delete('rotation');if(phase==='after-material-and-attribute'){e.materials.push({uid:'new',rough:99});e.materials[1].rough=99;e.nodes[0].params['size x']=999;e.timelineFrame=12;e.timelineTotal=40;e.window.frameEngine.animationTransform(e.nodes[0].nativeHash,'position',[8,9,10]);}throw error;}),x=>x===error);assert.deepEqual(e.state(),before);assert.equal(e.tracks(),tracks);assert.equal(e.undoDepth(),0);assert.equal(e.redoDepth(),0);assert.equal(e.counts.evaluate,0);assert.equal(e.counts.refresh,1);assert.equal(e.counts.selection,0);assert.ok(e.frameAnimationRevision>0);assert.notEqual(e.stamp().epoch,stamp.epoch);assert.equal(e.frameUITransaction,0);});
 await check('Evaluation failure after applying transforms and attributes restores all native authoring values',()=>{const e=animationTransactionFixture();e.seed('param:size x');e.seed('material:rough','mat:material');e.timelineFrame=10;e.frameEvaluateAnimation(10);e.counts.evaluate=0;const before=e.state(),native=e.native(),stamp=e.stamp();e.throwEvaluation=1;assert.throws(()=>e.frameAnimationTransaction([],()=>{for(const [h,path]of [['a','position'],['a','param:size x'],['mat:material','material:rough']]){const t=e.frameGetTrack(h,path);e.framePutAxisRecord(t,10,0,{value:333,mode:'hard'});}}),/injected evaluation failure/);assert.deepEqual(e.state(),before);assert.deepEqual(e.native(),native);assert.equal(e.counts.evaluate,1);assert.equal(e.counts.refresh,1);assert.equal(e.undoDepth(),0);assert.equal(e.frameUITransaction,0);assert.notEqual(e.stamp().epoch,stamp.epoch);assert.equal(e.frameAnimationRevision,2);});
 if(hasCode(html,'const frameDefaultCreaseAngle='))await check('Animated polygon crease clamps, routes to native owner once and excludes patches',()=>{
  const e=animationTransactionFixture(),n=e.nodes[0],key='crease angle',path='param:'+key;
  for(const type of ['mesh','car','human','tree'])e.definitions[type]=[type,'',{[key]:44}];
  n.type='mesh';n.params[key]=44;const t=e.seed('param:size x');e.frameChannels.get('a').delete('param:size x');e.frameChannels.get('a').set(path,t);
  e.framePutAxisRecord(t,10,0,{value:200,mode:'hard'});e.frameEvaluateAnimation(10);
  assert.equal(n.params[key],180);assert.deepEqual(e.creaseWrites,[[n.nativeHash,180]]);
  e.frameEvaluateAnimation(10);assert.equal(e.creaseWrites.length,1);
  n.type='spline_patch';e.framePutAxisRecord(t,10,0,{value:23,mode:'hard'});e.frameEvaluateAnimation(10);assert.equal(n.params[key],180);assert.equal(e.creaseWrites.length,1);
  if(hasCode(html,'const framePolygonCreaseType='))for(const [type,value]of [['car',62],['human',73],['tree',84]]){
   n.type=type;e.frameWriteAttribute('a',path,value);assert.equal(n.params[key],value);assert.deepEqual(e.creaseWrites.at(-1),[n.nativeHash,value]);
  }
 });
 await check('Persistent evaluator failure does not run again during current-value rollback',()=>{const e=animationTransactionFixture(),before=e.tracks();e.throwEvaluationAlways=true;assert.throws(()=>e.insert(),error=>error.message==='injected evaluation failure');assert.equal(e.tracks(),before);assert.equal(e.undoDepth(),0);assert.equal(e.frameUITransaction,0);assert.equal(e.counts.evaluate,1);assert.equal(e.counts.refresh,1);});
 for(const phase of ['restored-notification','animation-finish','held-polygon-write'])await check('Rollback failure retains both errors: '+phase,()=>{const e=animationTransactionFixture(),original=Error('original mutation failure');if(phase==='held-polygon-write'){e.seed('pla:0');e.window.frameEngine.animationVertex=(hash,index,value)=>{if(value)throw Error(phase);return [5,6,7];};}if(phase==='animation-finish')e.window.frameEngine.animationFinish=()=>{throw Error(phase);};if(phase==='restored-notification')e.FramePlugins.dispatch=kind=>{if(kind==='restored')throw Error(phase);};assert.throws(()=>e.frameAnimationTransaction([],()=>{e.frameInsertCurveKey(e.frameGetTrack('a','position'),10,0);throw original;}),error=>error.name==='AggregateError'&&error.errors.length===2&&error.errors[0]===original&&error.errors[1].message===phase);assert.equal(e.undoDepth(),0);assert.equal(e.frameUITransaction,0);assert.equal(e.counts.selection,0);});
 await check('A failed edit preserves an existing Redo and prior chronological history',async()=>{const e=animationTransactionFixture(),before=e.tracks();e.insert(10);const after=e.tracks();await e.replayUiFixture(true);const snapHist=()=>JSON.stringify([e.frameSessionHistory(2),e.frameSessionHistory(22,{branchKind:1}).rows,e.frameSessionHistory(22,{branchKind:0}).rows]);const stacks=snapHist();assert.throws(()=>e.frameAnimationTransaction([],()=>{e.frameInsertCurveKey(e.frameGetTrack('a','position'),15,0);throw Error('abort');}),/abort/);assert.equal(e.tracks(),before);assert.equal(snapHist(),stacks);await e.replayUiFixture(false);assert.equal(e.tracks(),after);});
 await check('V1 negative control silently substituted sampled values for current unkeyed state',()=>{const e=animationTransactionFixture({rollbackV1:true});e.seed('param:size x');e.seed('material:rough','mat:material');e.window.frameEngine.animationTransform(e.nodes[0].nativeHash,'position',[9,8,7]);e.nodes[0].params['size x']=999;e.materials[1].rough=99;assert.throws(()=>e.frameAnimationTransaction([],()=>{throw Error('abort');}),/abort/);assert.deepEqual(e.native().position,[0,0,0]);assert.equal(e.nodes[0].params['size x'],100);assert.equal(e.materials[1].rough,100);});
 await check('Current unkeyed PSR, parameters, materials and spline PLA survive without decomposition or sampling',()=>{const e=animationTransactionFixture();e.seed('param:size x');e.seed('material:rough','mat:material');e.seed('pla:0');e.nodes[0].splineData={vertices:{0:[9,8,7]},segments:{}};e.window.frameEngine.animationTransform(e.nodes[0].nativeHash,'position',[9,8,7]);e.window.frameEngine.animationTransform(e.nodes[0].nativeHash,'rotation',[17,29,43]);e.window.frameEngine.animationTransform(e.nodes[0].nativeHash,'scale',[2,3,4]);e.nodes[0].params['size x']=999;e.materials[1].rough=99;const before=e.state(),native=e.native();let transformWrites=0;const transform=e.window.frameEngine.animationTransform;e.window.frameEngine.animationTransform=(...args)=>{if(args[2])transformWrites++;return transform(...args);};assert.throws(()=>e.frameAnimationTransaction([{h:'a',path:'position'}],()=>{e.frameChannels.get('a').delete('param:size x');e.frameWriteAttribute('a','pla:0',[1,2,3]);e.nodes[0].params['size x']=123;e.materials[1].rough=11;throw Error('abort');}),/abort/);assert.deepEqual(e.state(),before);assert.deepEqual(e.native(),native);assert.equal(transformWrites,0);assert.equal(e.counts.evaluate,0);});
 await check('Polygon PLA outside snapshot restores all existing tracks, including unlisted and deleted tracks',()=>{const e=animationTransactionFixture();e.seed('pla:0');e.seed('pla:1');const vertices=new Map([[0,[9,8,7]],[1,[6,5,4]]]);e.window.frameEngine.animationVertex=(hash,index,value)=>{if(value)vertices.set(index,structuredClone(value));return structuredClone(vertices.get(index));};const before=e.state(),held=plain([...vertices]);assert.throws(()=>e.frameAnimationTransaction([{h:'a',path:'position'}],()=>{e.frameWriteAttribute('a','pla:0',[1,1,1]);e.frameWriteAttribute('a','pla:1',[2,2,2]);e.frameChannels.get('a').delete('pla:1');throw Error('abort');}),/abort/);assert.deepEqual(e.state(),before);assert.deepEqual(plain([...vertices]),held);});
 await check('New polygon PLA track rollback still restores its pre-track base through native restore',()=>{const e=animationTransactionFixture(),vertices=new Map([[2,[7,8,9]]]);e.window.frameEngine.animationVertex=(hash,index,value)=>{if(value)vertices.set(index,structuredClone(value));return structuredClone(vertices.get(index));};assert.throws(()=>e.frameAnimationTransaction([],()=>{const t=e.seed('pla:2');t.base=[7,8,9];e.frameWriteAttribute('a','pla:2',[4,5,6]);throw Error('abort');}),/abort/);assert.ok(!e.frameGetTrack('a','pla:2'));assert.deepEqual(plain(vertices.get(2)),[7,8,9]);});
 await check('Failure capturing preexisting polygon values occurs before mutation or busy ownership',()=>{const e=animationTransactionFixture();e.seed('pla:0');const before=e.state();let ran=false;e.window.frameEngine.animationVertex=()=>{throw Error('read failure');};assert.throws(()=>e.frameAnimationTransaction([],()=>ran=true),/read failure/);assert.equal(ran,false);assert.deepEqual(e.state(),before);assert.equal(e.frameUITransaction,0);assert.equal(e.frameAnimationRevision,0);});
 await check('Snapshot restores object/tag/material selections and timeline, not ephemeral Curves selection',()=>{const e=animationTransactionFixture();e.selected=new Set(['a']);e.focusId='a';e.selectedTag='tag';e.selectedTags=new Set(['a|tag']);e.activeMaterial=1;e.materialAnchor=1;e.selectedMaterials=new Set([1]);e.frameCurves.selection=[{id:'a|position|0',f:20}];e.frameCurves.context=[{h:'a',path:'position'}];const before=e.state();assert.throws(()=>e.frameAnimationTransaction([],()=>{e.selected.clear();e.focusId=null;e.selectedTag=null;e.selectedTags.clear();e.activeMaterial=0;e.selectedMaterials.clear();e.timelineFrame=13;throw Error('selection abort');}),/selection abort/);assert.deepEqual(e.state(),before);assert.equal(e.frameCurves.selection.length,0);assert.equal(e.frameCurves.context.length,0);});
 await check('Deferred continuation negative control is explicitly outside synchronous rollback',async()=>{const e=animationTransactionFixture(),before=e.state();let done;assert.throws(()=>e.frameAnimationTransaction([],()=>{done=Promise.resolve().then(()=>{e.nodes[0].params['size x']=456;});throw Error('deferred abort');}),/deferred abort/);assert.deepEqual(e.state(),before);assert.equal(e.frameUITransaction,0);await done;assert.equal(e.nodes[0].params['size x'],456);assert.equal(e.undoDepth(),0);});
 await check('Actual Morph restore defers completion and its existing identity guard rejects a superseded restore',async()=>{let release;const gate=new Promise(r=>release=r),loops=[],c={selectionVersion:0,frameCurves:{},$:()=>({}),publishTimelineLoop:value=>loops.push(value),frameShowCurves:()=>{},node:()=>({}),tagOf:()=>({poses:[{id:'pose'}]}),queue:Promise.resolve(),reference:()=>gate,poseEntries:()=>[],fieldKey:x=>x,framePackTrack:()=>{},apply:async()=>c.applied++,selectionChanged:()=>c.selectionChanges++,frameRefreshAnimationUI:()=>{},fileOperationError:error=>{throw error;},applied:0,selectionChanges:0};vm.createContext(c);vm.runInContext(part(html,'function restoreEditor(','  function sceneChannels('),c);const value=c.restoreEditor({owner:'a',pose:'pose',loop:false,saved:{channels:[],loop:true}});assert.equal(value,undefined);assert.equal(c.frameCurves.morphPose.restoring,true);await Promise.resolve();c.restoreEditor(null);assert.deepEqual(loops,[false,true]);release({});await c.queue;assert.equal(c.applied,0);assert.equal(c.selectionChanges,0);assert.equal(c.frameCurves.morphPose,null);});
 await check('Save binding metadata and generic commit are untouched by animation transaction and native restore',()=>{const body=transaction(html)+part(html,'function restore(value','// UI metadata and GPU edits');assert.ok(!/sceneFileName|sceneFileHandle|lastSavedFormat|frameSaveBoundFile|saveHash/.test(body));assert.ok(hasCode(part(html,'function commit(action, refresh=true)'),'catch(error){FrameAuthorData.changed();throw error;}'));});
 await check('Snapshot failure never starts mutation and never leaks a busy barrier',()=>{const e=animationTransactionFixture();let ran=false;const err=Error('snapshot');e.snapshot=()=>{throw err;};assert.throws(()=>e.frameAnimationTransaction([],()=>ran=true),x=>x===err);assert.equal(ran,false);assert.equal(e.frameUITransaction,0);assert.equal(e.frameAnimationRevision,0);});
 await check('Normal attribute Set key remains functional and has one exact Undo/Redo',async()=>{const e=animationTransactionFixture();e.timelineFrame=7;const before=e.tracks();await e.frameAddAttributeKeys([{h:'a',path:'position',axes:[1]}]);const after=e.tracks();assert.ok(e.frameGetTrack('a','position').keys.has(7));assert.equal(e.undoDepth(),1);await e.replayUiFixture(true);assert.equal(e.tracks(),before);await e.replayUiFixture(false);assert.equal(e.tracks(),after);});
 await check('Delete key and Remove animation share atomic history without a second scene model',async()=>{for(const remove of [false,true]){const e=animationTransactionFixture(),before=e.tracks();e.timelineFrame=20;(remove?e.frameRemoveAttributeAnimation:e.frameDeleteAttributeKeys)([{h:'a',path:'position'}]);assert.equal(e.undoDepth(),1);assert.ok(remove?!e.frameGetTrack('a','position'):!e.frameGetTrack('a','position').keys.has(20));const after=e.tracks();await e.replayUiFixture(true);assert.equal(e.tracks(),before);await e.replayUiFixture(false);assert.equal(e.tracks(),after);}});
 await check('Motion renderer already observes the shared revision and native track, no replacement helper',()=>{assert.ok(!html.includes('frameSyncMotionPath'));const draw=part(html,'function drawMotionPaths(){','function animationFinish(');assert.ok(hasCode(draw,'frameAnimationRevision'));assert.ok(hasCode(draw,'motionTrack(n)'));assert.ok(hasCode(part(html,'function animationFinish('),'draw(true)'));});
 await check('Rollback restores a preexisting nested native authoring busy depth',()=>{const e=animationTransactionFixture();e.frameUITransaction=2;assert.throws(()=>e.frameAnimationTransaction([],()=>{throw Error('nested');}),/nested/);assert.equal(e.frameUITransaction,2);});
 await check('10k polygon PLA captures and completed insertion/rollback meet CPU budgets',()=>{for(const mode of ['insert','rollback']){const e=animationTransactionFixture();for(let i=0;i<10000;i++)e.seed('pla:'+i);let reads=0,writes=0;e.window.frameEngine.animationVertex=(hash,index,value)=>{if(value)writes++;else reads++;return [index,1,2];};const start=performance.now();if(mode==='insert')e.insert(10);else assert.throws(()=>e.frameAnimationTransaction([],()=>{e.frameChannels.get('a').delete('pla:9999');throw Error('PLA budget abort');}),/PLA budget abort/);const ms=performance.now()-start,budgetMs=1500;timings.push({operation:mode+' with polygon PLA',tracks:10001,capturedPolygonTracks:reads,writtenPolygonTracks:writes,ms,budgetMs});assert.equal(reads,10000);assert.equal(writes,10000);assert.ok(ms<budgetMs,mode+': '+ms+' ms');}});
 await check('Completed insertion and rollback CPU budgets include snapshot, evaluation and history',()=>{for(const mode of ['insert','rollback']){const e=animationTransactionFixture();for(let i=0;i<100;i++)e.seed('position','extra'+i);const iterations=30,start=performance.now();for(let i=0;i<iterations;i++){if(mode==='insert')e.insert(2+i);else assert.throws(()=>e.frameAnimationTransaction([],()=>{e.frameInsertCurveKey(e.frameGetTrack('a','position'),2+i,0);throw Error('budget abort');}),/budget abort/);}const ms=performance.now()-start,budgetMs=1500;timings.push({operation:mode,iterations,tracks:101,ms,budgetMs});assert.ok(ms<budgetMs,mode+': '+ms+' ms');}});
 return {pass:checks.every(x=>x.pass),checks,timings,indexSHA256:sha(html),negativeSource:{commit:negative.commit,indexSHA256:negative.runtimeSHA256},scope:'Executed shipped CPU curve math, animation transaction, authoring barrier, snapshot/checkpoint/restore/Undo/Redo. DOM/rendering/native transform transport are inert adapters. Browser/GPU not run.'};
}
  return {animationTransactionFixture, animationTransactionChecks};
})();
export {animationTransactionFixture, animationTransactionChecks};

// Motion path perspective
const {motionPathFixture, motionPathPerspectiveChecks} = await (async (performance) => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Real runtime functions in a DOM-attribute mock. No browser/GPU or native attribution.

const sha=x=>createHash('sha256').update(x).digest('hex'),plain=x=>JSON.parse(JSON.stringify(x));
let motionCore;
function motionPathFixture(source,index=0,kind=0){
const fn=name=>extractFunction(source,name);
const fm=extractBetween(source,'const FM=(()=>{','const CAMERA_RELATIVE_WGSL=');
const names=['drawMotionPaths','motionTrack','motionPath','motionItems','authorPose','frameTargetRows','buildTimedGraph','timedTracks','frameViewKind','frameViewVisible','frameViewElement','framePlaceOverlay','rotatePoint','inverseView','projectOrbitPoint','worldScreen','cameraFocal','restoreCamera','defaultCamera','viewCamera','createView','matchingPerspective','normalizedPerspective','cameraFrame','cameraPlacement','rememberCameraPose','syncCameraView','frameHasAxis','frameSortedFrames'];
const parts=names.map(n=>[n,fn(n)]),extracted=Object.fromEntries(parts.map(([n,s])=>[n,{sha256:sha(s),bytes:Buffer.byteLength(s),line:source.slice(0,source.indexOf(s)).split('\n').length}]));extracted.FM={sha256:sha(fm),bytes:Buffer.byteLength(fm)};
const capture='const '+extractBetween(source,'captureCamera=()=>','function restoreCamera(');
class Element{
 constructor(tag,doc,log){this.tag=tag;this.ownerDocument=doc;this.log=log;this.dataset={};this.style={};this.attrs={};this.children=[];this.classList={add(){}};}
 append(...els){for(const el of els){if(el.tag==='fragment'){this.append(...el.children);continue;}el.parentNode=this;this.children.push(el);}}
 replaceChildren(...els){this.children=[];this.append(...els);}
 addEventListener(){}
 setAttribute(name,value){const text=String(value);this.attrs[name]=text;this.log.push({tag:this.tag,name,value:text,invalid:['cx','cy'].includes(name)?!Number.isFinite(Number(value)):name==='d'&&/NaN|Infinity/.test(text)});}
}
function environment(index=0,kind=0){
 const writes=[],doc={};doc.body=new Element('body',doc,writes);doc.createElementNS=(ns,t)=>new Element(t,doc,writes);doc.createDocumentFragment=()=>new Element('fragment',doc,writes);
 const rect={left:17,top:23,width:1024,height:744},canvas={getBoundingClientRect:()=>rect,getClientRects:()=>[rect]},owner={id:'camera-node',nativeHash:'camera-hash',visible:true,params:{fov:45}};
 const owned=new Map(index>=4?[[index,{source:kind,ready:true,returning:false}]]:[]),e={Math,Float64Array,Map,Set,console,frameWasm:globalThis.frameWasm,FrameWasmCore:motionCore,document:doc,svgNS:'http://www.w3.org/2000/svg',frameCurves:{morphPose:false},FrameSpline:{drawing:false},FrameViewWindows:{kind:i=>owned.get(i)?.source??0,visible:i=>!!owned.get(i)?.ready&&!owned.get(i)?.returning},selected:new Set([owner.id]),nodes:[owner],node:id=>id===owner.id?owner:null,helperShown:()=>true,frameGetTrack:()=>e.track,transformParent:()=>null,objectLocal:()=>e.world,objectWorld:()=>e.world,frameChannels:new Map(),FRAME_TRANSFORM_FIELDS:['position','rotation','scale'],frameViewSections:new Map([[index,{ownerDocument:doc}]]),frameViewCanvases:new Map([[index,canvas]]),motionViews:new Map(),motionSelection:new Set(),motionDown(){},motionContext(){},motionMove(){},motionUp(){},renderOverlayActive:()=>false,viewIndex:index,mainActiveView:index,single:true,canvas,frameAnimationRevision:1,poseEpoch:1,timelineFrame:0,timelineTotal:60,viewStates:[],viewShadings:[],createViewGizmo(){},scene:{center:[11,-23,37],scale:.0125,meshes:[]},cameraRoll:0,cameraViewKey:'',perspectiveFov:45,viewRevision:0,sceneFrameDirty:false,yaw:0,pitch:0,zoom:1,panX:0,panY:0,orbitOffset:[0,0,0],orbitPivot:[0,0,0],orbitDepth:3.2,cameraConfig:()=>e.active?owner:null,cameraNavigationOwned:()=>false,cancelCameraNavigation:()=>{throw Error('Unexpected input mutation');},nativeValue:()=>true,history:{undo:[1,2],redo:[3]}};
 Object.defineProperty(e,'track',{get:()=>e.frameChannels.get(owner.id)?.get('position'),set:value=>e.frameChannels.set(owner.id,new Map([['position',value]]))});
 e.objectPivot=()=>e.F.I();
 Object.assign(e,{authoredPerspectives:new Map(),detachedRenderViews:new Set(),viewHidesHelpers:()=>false,updateRenderProgressUI:()=>{}});
 vm.createContext(e);vm.runInContext(fm+'\n'+capture+'\n'+parts.map(x=>x[1]).join('\n')+'\nglobalThis.F=FM;',e);
 e.restoreCamera(e.defaultCamera(index));e.world=e.F.I();return{e,writes,rect,owner};
}

 const state=environment(index,kind),{e,writes}=state;
 const authorState=()=>JSON.stringify({selected:[...e.selected],motionSelection:[...e.motionSelection],history:e.history,world:[...e.world],keys:[...e.track.keys],base:e.track.base,timeline:e.timelineFrame});
 state.render=()=>{const before=authorState(),camera=plain(vm.runInContext('captureCamera()',e)),active=e.viewIndex,canvas=e.canvas,start=writes.length;e.drawMotionPaths();assert.equal(authorState(),before,'Drawing changed authoring selection/history/keys/world/timeline');assert.equal(e.viewIndex,active);assert.equal(e.canvas,canvas);assert.deepEqual(plain(vm.runInContext('captureCamera()',e)),camera,'Drawing changed active view camera');return{invalid:writes.slice(start).filter(x=>x.invalid),elements:e.motionViews.get(index)?.children.map(x=>({tag:x.tag,attrs:x.attrs}))||[]};};
 state.extracted=extracted;return state;
}
const hardTrack=points=>({kind:'number',dimensions:3,base:points[0].slice(),keys:new Map(points.map((v,i)=>[i,{v:v.slice(),axes:[0,1,2],modes:['hard','hard','hard'],interp:'hard'}]))});
const softTrack=eye=>({kind:'number',dimensions:3,base:eye.slice(),keys:new Map([[0,{v:eye.slice(),axes:[0,1,2],modes:['soft','soft','soft'],interp:'soft',auto:[true,true,true]}],[60,{v:eye.map((v,i)=>v+(i===0?30:0)),axes:[0,1,2],modes:['soft','soft','soft'],interp:'soft',auto:[true,true,true]}]])});
function axis(source,index,kind,points,{selected=true,yaw=0,pitch=0,roll=0}={}){const f=motionPathFixture(source,index,kind),{e}=f;e.restoreCamera([yaw,pitch,1,0,0,0,0,0,0,0,3.2,3.2]);e.cameraRoll=roll;e.scene.center=[0,0,0];e.scene.scale=1;e.track=hardTrack(points);if(!selected)e.selected.clear();return f;}
function cameraEye(source,index){const f=motionPathFixture(source,index,0),{e}=f;e.viewIndex=0;e.world=e.F.unpack(e.cameraPlacement().matrix);e.active=true;e.syncCameraView();assert.equal(e.perspectiveFov,f.owner.params.fov);e.createView(4,0);e.viewIndex=index;e.restoreCamera(e.viewStates[index]||e.viewStates[0]);const eye=Array.from(e.world.slice(12,15));e.track=softTrack(eye);return f;}
const circles=r=>r.elements.filter(x=>x.tag==='circle'),keys=r=>circles(r).filter(x=>x.attrs['data-motion-key']),path=r=>r.elements.find(x=>x.attrs['data-motion-owner'])?.attrs.d;
const parity=(a,b)=>assert.deepEqual(a.elements,b.elements,'Instance changed projection semantics');
async function motionPathPerspectiveChecks(source){
 motionCore=await (await import('./wasm-browser-core.mjs')).loadActualBrowserFrameWasmCore();
 source??=await readFile(new URL('../index.html',import.meta.url),'utf8');const checks=[],test=(name,f)=>{const start=performance.now();try{const detail=f();checks.push({name,pass:true,ms:performance.now()-start,...detail});}catch(e){checks.push({name,pass:false,error:e.stack,ms:performance.now()-start});}};
 test('Additional-view source contract distinguishes instance identity from projection kind',()=>{assert(hasCode(source,'kind:i=>record(i)?.views.get(i)??0'));assert(hasCode(source,'visible:i=>{const r=record(i);return !!r?.ready&&!r.returning&&(!r.single||i===r.active);}'));const f=motionPathFixture(source,4,0);assert.equal(f.e.frameViewKind(4),0);assert.equal(f.e.frameViewVisible(4),true);const v=f.e;
  v.restoreCamera([0,0,1,0,0,0,0,0,0,0,3.2,3.2]);
  assert.equal(v.projectOrbitPoint([0,0,-1],f.rect,true),null);
  const [sx,sy]=v.projectOrbitPoint([0,0,1],f.rect,true);
  assert.equal(sx,f.rect.left+f.rect.width/2);assert.equal(sy,f.rect.top+f.rect.height/2);
 });
 const pointCases={front:[[.1,.2,1]],eye:[[0,0,0]],behind:[[.1,.2,-1]],crossing:[[.1,.2,1],[.1,.2,-1],[.2,.1,1]]};
 test('Copied additional Perspective Camera eye has no invalid SVG attribute writes',()=>{const a=cameraEye(source,0),b=cameraEye(source,4),ra=a.render(),rb=b.render();assert.equal(ra.invalid.length,0);assert.equal(rb.invalid.length,0);parity(ra,rb);assert.equal(circles(rb).length,0);return{eye:Array.from(b.e.world.slice(12,15)),autoTangents:Array.from(b.e.motionPath(b.owner).keys[0].out)};});
 for(const[name,points]of Object.entries(pointCases))for(const[index,kind]of [[0,0],[4,0],[1,1],[5,1],[2,2],[6,2],[3,3],[7,3]])test(name+' projection-kind '+kind+' instance '+index,()=>{const f=axis(source,index,kind,points),r=f.render();assert.equal(r.invalid.length,0);if(!kind){if(name==='eye'||name==='behind'){assert.equal(circles(r).length,0);assert.equal(path(r),'');}if(name==='front'){assert.equal(keys(r).length,1);const focal=1/Math.tan(Math.PI/8);assert(Math.abs(+keys(r)[0].attrs.cx-(512+.1*372*focal))<1e-9);assert(Math.abs(+keys(r)[0].attrs.cy-(372-.2*372*focal))<1e-9);}if(name==='crossing'){assert.equal((path(r).match(/M/g)||[]).length,2,'Visible path must restart after hidden samples');assert.deepEqual(keys(r).map(x=>x.attrs['data-frame']),['0','2']);}}else assert.equal(keys(r).length,points.length,'Orthographic eye/behind samples are valid');if(index>=4)parity(r,axis(source,kind,kind,points).render());});
 // Independent inverse of a yaw/pitch view: rotate chosen view-space point back
 // to world with trig, including Frame's Perspective Z reflection. This is not
 // a call to the implementation's inverseView/rotatePoint to build expectations.
 for(const [yaw,pitch,roll]of [[.63,-.42,.17],[-1.14,.51,-.38],[1.8,-1.05,.9]])test('Signed nontrivial yaw/pitch/roll front-back contract '+[yaw,pitch,roll],()=>{const unrotate=([x,y,z])=>{const y1=Math.cos(pitch)*y+Math.sin(pitch)*z,z1=-Math.sin(pitch)*y+Math.cos(pitch)*z;return[Math.cos(yaw)*x-Math.sin(yaw)*z1,y1,-(Math.sin(yaw)*x+Math.cos(yaw)*z1)];};const points=[[.1,.2,-1],[0,0,0],[.1,.2,1],[.2,.1,-1]].map(unrotate);const a=axis(source,0,0,points,{yaw,pitch,roll}),b=axis(source,4,0,points,{yaw,pitch,roll}),ra=a.render(),rb=b.render();assert.equal(rb.invalid.length,0);assert.deepEqual(keys(rb).map(x=>x.attrs['data-frame']),['0','3']);assert.equal((path(rb).match(/M/g)||[]).length,2);parity(ra,rb);});
 for(const index of [0,4])test('Visible tangent retained, eye/behind tangent ends excluded in Perspective '+index,()=>{const f=axis(source,index,0,[[0,0,1],[.1,.2,1]]),{e}=f;e.track.keys.get(0).interp='soft';e.track.keys.get(0).modes=['soft','soft','soft'];e.track.keys.get(0).tout=[1/3,1/3,1/3];e.track.keys.get(0).hout=[.2,0,0];let r=f.render();assert.equal(r.invalid.length,0);assert(r.elements.some(x=>x.attrs['data-side']==='out'),'Visible handle lost');for(const z of [-1,-2]){e.track.keys.get(0).hout=[0,0,z];e.frameAnimationRevision++;r=f.render();assert.equal(r.invalid.length,0);assert(!r.elements.some(x=>x.attrs['data-side']==='out'),'Eye/behind handle displayed');assert.equal(keys(r).filter(x=>!x.attrs['data-side']).length,2);}});
 test('Motion editing shares key positions, handles and frozen parent frames',()=>{
   const f=axis(source,4,0,[[1,2,3],[4,5,6]]),{e}=f;
   const first=e.track.keys.get(0);
   first.modes=['soft','hard','hard'];first.tout=[1/3,null,null];first.hout=[.25,null,null];
   e.motionSelection.add('camera-node|0|out');
   e.motionSelection.add('camera-node|0|');
   const direct=e.motionItems(true),gizmo=e.motionItems();
   assert.equal(direct.length,2);assert.equal(gizmo.length,1);
   assert.deepEqual(Array.from(direct[0].point),[1.25,2,3]);
   assert.deepEqual(Array.from(gizmo[0].point),[1,2,3]);
   assert.deepEqual(Array.from(e.authorPose(f.owner,0).localMm.slice(12,15)),[1,2,3]);
   first.v[0]=8;e.frameAnimationRevision++;
   assert.equal(e.motionItems()[0].point[0],8);
   assert.equal(direct[0].point[0],1.25,'Press values must remain stable until release');
 });
 test('Selection color, cache hit and authoring/history are retained' ,()=>{const f=axis(source,4,0,[[.1,.2,1]]),{e}=f;e.motionSelection.add('camera-node|0|');const r=f.render();assert.equal(keys(r)[0].attrs.fill,'#ffcf70');assert.equal(circles(r).find(x=>x.attrs['data-motion-frame']==='0').attrs.fill,'#ffcf70');const count=f.writes.length;f.render();assert.equal(f.writes.length,count,'Unchanged signature rewrites SVG');e.frameAnimationRevision++;parity(f.render(),r);assert.deepEqual(e.history,{undo:[1,2],redo:[3]});});
 test('Empty selection hides existing overlay without authoring state mutation',()=>{const f=axis(source,4,0,[[.1,.2,1]]);f.render();f.e.selected.clear();f.render();assert.equal(f.e.motionViews.get(4).style.display,'none');});
 test('Multiple view passes restore original active Camera and canvas',()=>{const f=axis(source,4,0,[[.1,.2,1],[.1,.2,-1]]),{e}=f;for(const i of [0,1,2,3]){e.frameViewSections.set(i,{ownerDocument:e.document});e.frameViewCanvases.set(i,e.canvas);e.viewStates[i]=[0,0,1,0,0,0,0,0,0,0,3.2,3.2];}e.single=false;const r=f.render();assert.equal(r.invalid.length,0);assert.equal(e.motionViews.size,5);});
 const canonical='clipEye&&!v[2]',body=extractFunction(source,'projectOrbitPoint');
 assert(hasCode(extractFunction(source,'drawMotionPaths'),'projectOrbitPoint(p.map((v,k)=>(v-scene.center[k])*scene.scale),rect,true)'));
 for(const [name,replacement] of [
   ['original raw index','clipEye&&!viewIndex&&!v[2]'],
   ['blanket orthographic suppression','clipEye'],
   ['unconditional visibility','false']
 ])test('Negative control rejects '+name,()=>{
   assert(hasCode(body,canonical),'Missing projection visibility result');
   const broken=replaceCode(source,canonical,replacement);
   if(name==='blanket orthographic suppression'){
     const count=keys(axis(broken,5,1,pointCases.front).render()).length;
     assert.equal(count,0);assert.throws(()=>assert.equal(count,1));
   }else{
     const r=axis(broken,4,0,pointCases.eye).render();
      // A broken host projection affects the SVG path and key only. Tick
      // pixels have already passed the shared C++ eye-plane test.
      assert.equal(r.invalid.length,3);
      assert.equal(circles(r).filter(x=>x.attrs['data-motion-frame']!==undefined).length,0);
      assert.throws(()=>assert.equal(r.invalid.length,0));
   }
 });
 test('Negative control rejects suppressing only invalid numbers but retaining behind-eye markers',()=>{
   const broken=replaceCode(source,canonical,'clipEye&&(!Number.isFinite(v[0])||!Number.isFinite(v[1]))');
   const r=axis(broken,4,0,pointCases.behind).render();assert.equal(r.invalid.length,0);assert(keys(r).length>0);assert.throws(()=>assert.equal(keys(r).length,0));});
 test('300 completed forced redraws satisfy a bounded CPU latency budget',()=>{const f=axis(source,4,0,[[.1,.2,1],[.2,.3,1],[.3,.4,1]]),before=performance.now();for(let i=0;i<300;i++){f.e.frameAnimationRevision++;assert.equal(f.render().invalid.length,0);}const elapsedMs=performance.now()-before;assert(elapsedMs<3000,'300 redraws '+elapsedMs+'ms');return{operations:300,elapsedMs,budgetMs:3000,scope:'CPU mock wall time, not native GPU/frame performance'};});
 return{pass:checks.every(x=>x.pass),checks,checkCount:checks.length,native:false,gpu:false,runtimeSHA256:sha(source)};
}
  return {motionPathFixture, motionPathPerspectiveChecks};
})(_imp1_performance);
export {motionPathFixture, motionPathPerspectiveChecks};

// Morph input settlement
const {morphInputSettlementChecks} = (() => {
  // CPU ordering regression using the actual shipped coalescer and API settle.
// GPU/Morph arithmetic is not emulated or qualified here; native jobs are gates.

const oldAnchor='await editSerial;await appearanceQueue;await FrameMorph.flush();if(api.transforming||heldPointers.size||boxDrag||drag)';
const newAnchor='await editSerial;await appearanceQueue;if(allowGesture){if(gizmoRAF){FrameViewWindows.cancelFrame(gizmoRAF);gizmoRAF=0;if(gizmoSession&&!gizmoSession.ending)applyGizmoEvent(gizmoSession,gizmoSession.event);}await editSerial;flushTransform();}await FrameMorph.flush();if(api.transforming||heldPointers.size||boxDrag||drag)';
function harness(html,{active=true,ready=true,dirty=false,weight=40,target=50,session=true,ending=false,history=Promise.resolve(),creaseGate=Promise.resolve()}={}){
 const settle=extractFunction(html,'settle'),move=extractFunction(html,'gizmoPointerMove');
 return Function('state',`
  const trace=state.trace=[],frames=new Map();let ticket=0,gizmoRAF=0;
  const FrameViewWindows={frame:callback=>{const id=++ticket;frames.set(id,callback);return id;},cancelFrame:id=>{trace.push('cancel-frame');frames.delete(id);}};
  let gizmoSession=state.session?{event:{weight:state.target},ending:state.ending}:null;
  const api={ready:Promise.resolve(),get transforming(){return state.active;}};
  const canvas={dataset:{ready:'true'}},scene={},nodes=[];
  const historySerial=state.history,objectActionQueue=Promise.resolve(),clipboardSerial=Promise.resolve(),appearanceQueue=Promise.resolve();
  let selectionPending=Promise.resolve(),selectionQueue=Promise.resolve(),editSerial=Promise.resolve();
  const heldPointers=new Set(state.active?[1]:[]),boxDrag=null,drag=null,polygonClick=Promise.resolve();
  const loopSerial=Promise.resolve(),replicaQueue=Promise.resolve(),animationSerial=Promise.resolve(),measureQueue=Promise.resolve();
  const wheelBusy=false,pendingWheel=null,loadLibraryObjects=async()=>{};
  const flushCreasePolicies=async()=>{trace.push('crease-flush');await state.creaseGate;trace.push('crease-ready');};
  const FrameFileSources={flush:async()=>{}};const FramePlugins={loadUsed:async()=>{},flush:async()=>{}},FrameGeometry={flush:async()=>{}},FrameSpline={flush:async()=>{}};
  const FrameMorph={flush:async()=>{trace.push('morph-flush');if(state.pendingWeight!==undefined){state.weight=state.pendingWeight;delete state.pendingWeight;trace.push('solve:'+state.weight);}},apply:async()=>{throw Error('No fixture owner should be applied outside the active gesture');}};
  const fail=(code,message)=>{throw Object.assign(Error(message),{code});};
  const applyGizmoEvent=(g,event)=>{if(gizmoSession!==g)return;trace.push('apply:'+event.weight);state.applied++;state.target=event.weight;state.dirty=true;if(!state.ready)editSerial=Promise.resolve().then(()=>{trace.push('prepare-ready');state.ready=true;});};
  const flushTransform=()=>{if(!state.dirty)return;if(!state.ready)throw Error('Preparation was not awaited');trace.push('flush-transform');state.dirty=false;state.pendingWeight=state.target;state.transforms++;};
  ${move}
  ${settle}
  return {settle,move:weight=>gizmoPointerMove({weight}),state,runFrame:async()=>{const callbacks=[...frames.values()];frames.clear();for(const f of callbacks)f();await editSerial;flushTransform();await FrameMorph.flush();},pending:()=>frames.size,gizmoRAF:()=>gizmoRAF,clearSession:()=>{gizmoSession=null;},drainFrameOnly:()=>{const callbacks=[...frames.values()];frames.clear();for(const f of callbacks)f();}};
 `)({active,ready,dirty,weight,target,session,ending,history,creaseGate,applied:0,transforms:0});
}
async function morphInputSettlementChecks(html=null){
 html??=await readFile(process.env.FRAME_MORPH_SOURCE?pathToFileURL(process.env.FRAME_MORPH_SOURCE):new URL('../index.html',import.meta.url),'utf8');
 const checks=[],timings=[],check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 await check('Latest coalesced move is solved before gesture-permitted observation, without releasing the gesture',async()=>{
  const p=harness(html);p.move(50);assert.equal(p.pending(),1);await p.settle(true);assert.equal(p.state.weight,50);assert.equal(p.state.active,true);assert.equal(p.pending(),0);assert.equal(p.state.applied,1);assert.equal(p.state.transforms,1);p.drainFrameOnly();assert.equal(p.state.applied,1);
 });
 await check('A pending history operation settles before the queued gizmo move is observed',async()=>{
  let finishHistory;
  const history=new Promise(resolve=>{finishHistory=resolve;}),p=harness(html,{history});
  p.move(50);
  const observation=p.settle(true);
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(p.state.applied,0);assert.equal(p.pending(),1);
  finishHistory();await observation;
  assert.equal(p.state.applied,1);assert.equal(p.state.weight,50);
 });
 await check('Four rendered steps plus a pending fifth reproduce the original40 to expected50 transition',async()=>{
  const p=harness(html,{weight:0});for(const value of [10,20,30,40]){p.move(value);await p.runFrame();}assert.equal(p.state.weight,40);p.move(50);await p.settle(true);assert.equal(p.state.weight,50);assert.equal(p.state.applied,5);assert.equal(p.state.transforms,5);
 });
 await check('Multiple pending pointer moves coalesce once to the latest accepted input',async()=>{
  const p=harness(html);for(const value of [42,44,46,48,50])p.move(value);await p.settle(true);assert.equal(p.state.weight,50);assert.equal(p.state.applied,1);assert.equal(p.pending(),0);
 });
 await check('A drained move waits newly scheduled native preparation before flushing Morph',async()=>{
  const p=harness(html,{ready:false});p.move(50);await p.settle(true);assert.equal(p.state.weight,50);assert(p.state.trace.indexOf('prepare-ready')<p.state.trace.indexOf('flush-transform'));
 });
 await check('A dirty accepted transform is flushed even when the gizmo rAF has already run',async()=>{
  const p=harness(html);p.move(50);p.drainFrameOnly();assert.equal(p.pending(),0);assert.equal(p.state.weight,40);await p.settle(true);assert.equal(p.state.weight,50);assert.equal(p.state.applied,1);
 });
 await check('Mutating commands still reject an active gesture rather than draining its pending event',async()=>{
  const p=harness(html);p.move(50);await assert.rejects(()=>p.settle(false),e=>e.code==='BUSY');assert.equal(p.state.applied,0);assert.equal(p.state.weight,40);assert.equal(p.pending(),1);
 });
 await check('A stale scheduled callback cannot resurrect a closed gesture',async()=>{
  const p=harness(html,{active:false});p.move(50);p.clearSession();await p.settle(true);assert.equal(p.state.weight,40);assert.equal(p.state.applied,0);assert.equal(p.pending(),0);
 });
 await check('No pending or dirty input causes no duplicate native evaluation',async()=>{
  const p=harness(html);await p.settle(true);await p.settle(true);assert.equal(p.state.applied,0);assert.equal(p.state.transforms,0);assert.equal(p.state.weight,40);
 });
 if(hasCode(html,'async function flushCreasePolicies()'))await check('Ordinary settlement awaits crease policies after Morph, active gestures bypass the drain',async()=>{
  let release;const creaseGate=new Promise(resolve=>{release=resolve;});
  const idle=harness(html,{active:false,session:false,creaseGate});let done=false;
  const result=idle.settle().then(()=>{done=true;});await new Promise(resolve=>setImmediate(resolve));
  assert.equal(done,false);assert.deepEqual(idle.state.trace,['morph-flush','morph-flush','crease-flush']);
  release();await result;assert.equal(idle.state.trace.at(-1),'crease-ready');
  const active=harness(html);await active.settle(true);assert(!active.state.trace.includes('crease-flush'));
 });
 await check('Old source negative control returns the stale fourth-step weight40',async()=>{
  assert.equal(countCode(html,newAnchor),1,'Exactly one reviewed settlement insertion');const old=replaceCode(html,newAnchor,oldAnchor),p=harness(old);p.move(50);await p.settle(true);assert.equal(p.state.weight,40);assert.equal(p.pending(),1);assert.equal(p.state.applied,0);
 });
 await check('Missing native-preparation await negative control is rejected',async()=>{
  const altered=replaceCode(html,'applyGizmoEvent(gizmoSession,gizmoSession.event);}await editSerial;flushTransform();','applyGizmoEvent(gizmoSession,gizmoSession.event);}flushTransform();');const p=harness(altered,{ready:false});p.move(50);await assert.rejects(()=>p.settle(true),/Preparation was not awaited/);
 });
 await check('Ending gesture cancels a pending late move without applying hover as final input',async()=>{
  const p=harness(html,{ending:true});p.move(60);await p.settle(true);assert.equal(p.state.weight,40);assert.equal(p.state.applied,0);assert.equal(p.state.transforms,0);assert.equal(p.pending(),0);p.drainFrameOnly();assert.equal(p.state.applied,0);
 });
 await check('Ending gesture still flushes already accepted dirty final state, without applying a late move',async()=>{
  const p=harness(html,{ending:true,dirty:true,target:50});p.move(60);await p.settle(true);assert.equal(p.state.weight,50);assert.equal(p.state.applied,0);assert.equal(p.state.transforms,1);assert.equal(p.pending(),0);assert.equal(p.state.active,true);
 });
 const started=performance.now();for(let i=0;i<100;i++){const p=harness(html);p.move(50);await p.settle(true);assert.equal(p.state.weight,50);}const ms=performance.now()-started;timings.push({name:'100 completed native-input settlement interleavings',ms,budgetMs:1000});await check('Completed native-input settlement CPU budget',()=>assert.ok(ms<1000));
 return {pass:true,checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),scope:'CPU ordering only with actual native coalescer/settle source; inert preparation/transform/Morph adapters. No GPU arithmetic or browser gesture qualification.'};
}
  return {morphInputSettlementChecks};
})();
export {morphInputSettlementChecks};

export const animationMorphCpuStages = [
  {id: "animationTransactionCPU", run: animationTransactionChecks},
  {id: "motionPathPerspectiveCPU", run: motionPathPerspectiveChecks},
  {id: "morphInputSettlement", run: morphInputSettlementChecks},
];

export const animationMorphCpuChecks = (options = {}) => runCPUSuite("animation-morph-cpu", animationMorphCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("animation-morph-cpu", animationMorphCpuStages, {cli: true, reportFile: "animation-morph-cpu.json"}));
}
