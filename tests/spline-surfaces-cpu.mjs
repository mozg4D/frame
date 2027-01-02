import {uiHistorySource} from './command-session-fixture.mjs';
import {profile} from './spline-profile.mjs';
import {isMainModule, runCPUSuite, createCapturedConsole, finalizeCapturedScript} from "./test-policy.mjs";
import {H as FrameHash, keySource} from "./hash-codec-fixture.mjs";
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {createHash} from "node:crypto";
import vm from "node:vm";
import {extractBetween, extractScript, hasCode, extractFunction} from "./source-extract.mjs";
import {loadActualBrowserFrameWasmCore} from "./wasm-browser-core.mjs";

// Spline planar contracts
const {splinePlanarContractChecks} = (() => {
  const normalize=value=>JSON.parse(JSON.stringify(value));
const near=(actual,expected,tolerance=1e-9)=>assert.ok(Math.abs(actual-expected)<=tolerance,`${actual} != ${expected}`);
const vectorNear=(a,b)=>a.forEach((v,k)=>near(v,b[k]));
function section(html,start,end){return extractBetween(html,start,end);}
function loadKernel(html){return Function('return ('+extractScript(html,'frame-spline-kernel')+')')()();}
function historyRuntime(html,data,initialKeys=null){
 // Execute the native transaction/snapshot/Undo/Redo functions. Only renderer,
 // materials, plugin hooks and unrelated authoring services are test doubles.
 const noop=()=>{},author={root:()=>({}),reset:noop,changed:noop,history:a=>a,restoreNodes:a=>a,reserveNodes:()=>noop,setRoot:noop,preflightHistory:noop};
 const sess=globalThis.frameWasm.editorSession();
 globalThis.frameWasm.editorSessionHistory(sess,8);globalThis.frameWasm.editorSessionHistory(sess,0,{totalLimit:1024*1024*1024,uiLimit:256*1024*1024,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
 const frameHostLeases=new Map();
 const frameApplySessionEvictions=ids=>{for(const id of ids||[])frameHostLeases.delete(id);};
 const FrameWasmCore={isReady:()=>true,editorSession:()=>sess,editorSessionHistory:(h,op,opts)=>globalThis.frameWasm.editorSessionHistory(h,op,opts)};
 const frameSessionHistory=(op,opts)=>{const r=globalThis.frameWasm.editorSessionHistory(sess,op,opts);frameApplySessionEvictions(r.evicted);return r;};
 const c={nodes:[{id:'source',nativeHash:'source-hash',type:'spline',params:{},tags:[],splineData:data}],
  window:{},FrameWasmCore,frameWasm:FrameWasmCore,frameLastHistorySerial:0,FrameHash,frameValueKey:FrameHash.values.key,framePruneRemovedMaterials:noop,framePruneTextureCards:noop,FrameAuthorData:author,FrameMorph:{historyState:()=>null,restoreEditor:noop},FramePluginRecords:{bytes:()=>0,collect:noop,replacer:(_k,v)=>v,reviver:(_k,v)=>v},
  timelineFrame:0,timelineTotal:100,selected:new Set(),focusId:null,selectedTag:null,selectedTags:new Set(),activeMaterial:0,materialAnchor:0,selectedMaterials:new Set(),materials:[],frameChangedMaterials:new Set(),
  frameSerializeChannels:()=>[],frameRestoreChannels:noop,frameChannelSelection:[],frameChannels:new Map(),frameTarget:()=>null,frameIsPLAPath:()=>false,frameGetTrack:()=>null,
  textureImages:new Map(),materialThumbnails:new Map(),renderMaterials:noop,render:noop,syncMaterial:noop,frameEvaluateAnimation:noop,frameRefreshAnimationUI:noop,
  FramePlugins:{dispatch:noop},frameSyncMaterials:noop,frameSelectEngineObjects:noop,$:()=>({dataset:{elementMode:'vertex'}}),
  frameHostLeases,frameApplySessionEvictions,syncHostReservations:noop,frameBatchContext:null,frameHistoryPins:new Set(),frameHistoryBudget:{bytes:1024*1024*1024,uiBytes:256*1024*1024,uiSlot:192},
  frameRetainedUiBytes:()=>{let n=0;for(const l of frameHostLeases.values())if(l.kind===1)n+=l.uiBytes||0;return n;},
  frameSessionHistory,frameTrimHistory:noop,fileOperationError:e=>{throw e;}};
 vm.createContext(c);
 if(initialKeys){
  // Use the editor's real control transactions and shared object plan. Only
  // renderer and Morph notifications are inert in this CPU fixture.
  const kernel=loadKernel(html);
  Object.assign(c,{K:()=>kernel,initialKeys,asArray:items=>[...items],frameWasm:globalThis.frameWasm,
   canvas:{dataset:{elementMode:'edge'}},anchorId:null,frameCurves:{context:[]},frameAnimationRevision:0,
   node:id=>c.nodes.find(n=>n.id===id),frameNodeByHash:h=>c.nodes.find(n=>n.nativeHash===h),
   frameLookupNode:id=>{const i=c.nodes.findIndex(n=>n.id===id);return i<0?undefined:i;},
   request:noop,cells:d=>d.sourceCells||[]});
  Object.assign(c.FrameMorph,{sceneChannels:()=>c.frameChannels,afterEdit:noop,tagOf:n=>n?.tags.find(t=>t.kind==='morph')});
  vm.runInContext(section(html,'function remove() {','function frameMaterialThumbnailStamp(')+
   extractFunction(html,'frameWithdrawChannels')+`
   window.FrameSpline=(()=>{
    let edit={hash:'source-hash',selection:new Set(initialKeys)};
    const edits=new Map([[edit.hash,edit]]),states=new Map(),cellCache=new WeakMap();
    function refresh(){if(edit)edits.set(edit.hash,edit);}
    ${section(html,'  function selection(hash=edit?.hash)','  function editPlan(')}
    ${section(html,'  function splineMorphLocked(','  function tangentVertices(')}
    ${extractFunction(html,'editSplineTangents')}
    let box=null,drawing=null,drawDrag=null,pendingMove=null,moveFrame=0,hoverPoint=null,pointerInside=false;
    function drawDraft(){}
    ${section(html,'  const handleScale=', '  const isEditable=n=>')}
    ${section(html,'  function stopDraw() {','  function setSelection(hash, keys) {')}
    const isEditable=n=>n?.type==='spline',editable=()=>nodes[0],isActive=n=>selected.has(n.id);
    ${section(html,'  function applySplineInsert(', '  function prepareDragTopology(')}
    ${section(html.slice(html.indexOf('function prepareTransformTopology(t,kind)')),'  function move(e) {','  function loopAt(')}
    function bindControlInput(){
     ${section(html.slice(html.indexOf('window.FrameSpline=(()=>{')),"  const canvas = $('frame-engine-canvas');","  if (!globalThis.frameHTMLPlayer)\n    canvas.addEventListener('contextmenu',")}
     ${section(html.slice(html.indexOf('function cancelSplineInsert()')),"  FrameViewWindows.onWindow('blur',","  let lastPoseNotice=null;")}
    }
    return { ${section(html,'    historyComponents(','    selectedControls,')}
      request,command,setBorder,deleteComponents,beginSplineInsert,bindControlInput,selected:()=>asArray(edit?.selection||[]),
      clear(removed){edit.selection.clear();if(removed){edits.clear();edit=null;}}
    };
   })();`,c);
 }
 vm.runInContext(extractFunction(html,'setMaterialRows')+'\n'+section(html,'function snapshot(){','function descendants(')+uiHistorySource(html)+';globalThis.testHistory={commit,undo:()=>replayUiFixture(true),redo:()=>replayUiFixture(false),data:()=>nodes[0].splineData,stacks:()=>{const s=frameSessionHistory(2);return [s.undoDepth,s.redoDepth];}};',c);
 return Object.assign(c.testHistory,{spline:c.window.FrameSpline,fixture:c});
}
function controlInput(h,hit){
 const c=h.fixture,callbacks=new Map(),on=(name,fn)=>callbacks.set(name,fn),doc={defaultView:{}};
 let capture=null;
 c.canvas.dataset.elementMode='vertex';c.selected.add(c.nodes[0].id);
 Object.assign(c.canvas,{ownerDocument:doc,style:{},addEventListener:on,focus(){},
  setPointerCapture:id=>capture=id,hasPointerCapture:id=>capture===id,releasePointerCapture:()=>capture=null});
 Object.assign(c,{FrameViewWindows:{onDocument:on,onWindow:on,frame:()=>1,cancelFrame(){}},frameShortcutKey:e=>e.key.toLowerCase(),
  selectionArea:'viewport',frameViewportAt:x=>x<0?null:x<50?1:2,
  $:id=>id==='btnSpline'?{classList:{add(){},remove(){}}}:c.canvas});
 c.window.frameEngine={insertionSplineHit:()=>hit,hitSpline:()=>null,splinePlanePoint:(x,y,hash,start)=>start?[1,2,3]:[2,3,4],
  setSplineDisplay:async()=>{},draw(){},requestLibrary(){},hoverSplineAt(){}};
 h.spline.bindControlInput();
 return {doc,captured:()=>capture!==null,send(type,more={}){
   let handled=false;
   callbacks.get(type)({type,pointerId:3,button:0,pointerType:'mouse',ctrlKey:true,clientX:20,clientY:15,
    target:{closest:()=>null},currentTarget:c.canvas,preventDefault:()=>handled=true,stopImmediatePropagation(){},...more});
   return handled;
 }};
}
function splitFixture(K,curved=true){
 const data=K.createSplineData(),sequence=K.addSplineSequence(data),a=K.addSplineVertex(data,[0,0,0]),b=K.addSplineVertex(data,[10,0,0]);
 const edge=K.addSplineSegment(data,sequence,a,b,curved?[3,2,1]:[0,0,0],curved?[-3,2,-1]:[0,0,0]);return {data,edge};
}
function hitRuntime(html,K,data,mode){
 const owner={id:'source',nativeHash:'source-hash',type:'spline'},display={hash:owner.nativeHash,data,selection:new Set(),incident:new Map(),samples:new Map(Object.keys(data.segments).map(id=>[id,K.sampleSplineSegment(data,id)])),freeOffsets:new Map()};
 const c={scene:{},splineDisplays:new Map([[display.hash,display]]),elementMode:mode,viewIndex:0,nodes:[owner],frameViewportAt:()=>0,splineProjectionKey:()=>'',splineNavigationBoxHit:()=>true,
  FrameWasmCore:globalThis.frameWasm,splineProjection:()=>({cx:0,cy:0,pixels:1,ortho:true,frame:[1,0,0,0,0,-1,0,0,0,0,1,0,0,0,2.2,1]}),
  FrameSpline:{isActive:()=>true,isEditable:()=>true,K:()=>K,handleScale:1},splineShown:()=>true,curveReplicaDisplays:()=>[],splineHandleVisible:()=>false,
  projectedSplineControl:(_c,_id,p)=>[p[0],p[1],1],projectedSplineSegment:(_c,_id,ps)=>Float64Array.from(ps.flatMap(p=>[p.position[0],p.position[1],1]))};
 vm.createContext(c);vm.runInContext(section(html,'function createFrameNodeLookup(','let frameLoadNodeIndex=null;')+section(html,'    function navigationSegmentRows(','    function prepareNavigationCurves(')+section(html,'    function hitSplineVertices(','    let splineHover=')+';globalThis.hit=hitSpline;',c);return c.hit;
}
function capArea(mesh){const p=mesh.positions??mesh.vertices;let area=0;for(let at=0;at<mesh.indices.length;at+=3){const [a,b,c]=Array.from(mesh.indices.subarray(at,at+3),i=>i*3);area+=Math.abs((p[b]-p[a])*(p[c+1]-p[a+1])-(p[c]-p[a])*(p[b+1]-p[a+1]))/2;}return area;}
function volume(mesh){const p=mesh.positions??mesh.vertices;let sum=0;for(let i=0;i<mesh.indices.length;i+=3){const [a,b,c]=Array.from(mesh.indices.subarray(i,i+3),j=>Array.from(p.subarray(j*3,j*3+3)));sum+=(a[0]*(b[1]*c[2]-b[2]*c[1])+a[1]*(b[2]*c[0]-b[0]*c[2])+a[2]*(b[0]*c[1]-b[1]*c[0]))/6;}return sum;}
function closed(mesh){const edges=new Map();for(let i=0;i<mesh.indices.length;i+=3)for(let k=0;k<3;k++){const a=mesh.indices[i+k],b=mesh.indices[i+(k+1)%3],key=a<b?a+':'+b:b+':'+a;const row=edges.get(key)||[0,0];row[0]++;row[1]+=a<b?1:-1;edges.set(key,row);}assert.ok([...edges.values()].every(([count,sign])=>count===2&&sign===0),'closed, consistently oriented indexed extrusion');}
function covered(mesh,x,y){const p=mesh.positions??mesh.vertices;for(let i=0;i<mesh.indices.length;i+=3){const pts=Array.from(mesh.indices.subarray(i,i+3),j=>[p[3*j],p[3*j+1]]),cross=(a,b)=>(b[0]-a[0])*(y-a[1])-(b[1]-a[1])*(x-a[0]),signs=pts.map((a,k)=>cross(a,pts[(k+1)%3]));if(signs.every(v=>v>=-1e-10)||signs.every(v=>v<=1e-10))return true;}return false;}
async function splinePlanarContractChecks({html=null,scope='all',legacyZero=false}={}){
 globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');
 const checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});},K=loadKernel(html),hash=Function(section(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+';return createFrameHashCodec();')();
 try{
  if(scope!=='planar'){
    check('SLP1 counts follow available bytes and preserve UInt16 parameter capacity',()=>{
      const params=Object.fromEntries(Array.from({length:300},(_,i)=>['param'+i,true]));
      const bytes=globalThis.frameWasm.encodeSplineShape({type:'spline',params});
      assert.equal(globalThis.frameWasm.decodeSplineShape(bytes.slice()).type,'spline');
      const broken=bytes.slice();broken[5]=broken[6]=255;
      assert.throws(()=>globalThis.frameWasm.decodeSplineShape(broken));
    });
   const cases=[['zero',0,legacyZero?.5:1e-6],['negative zero',-0,legacyZero?.5:1e-6],['one',1,.999999],['negative',-2,1e-6],['above one',2,.999999],['small positive',1e-12,1e-6],['interior',.25,.25],['midpoint',.5,.5],['omitted',undefined,.5],['null',null,.5],['NaN',NaN,.5],['positive infinity',Infinity,.999999],['negative infinity',-Infinity,1e-6],['empty string','',.5],['zero string','0',.5],['one string','1',.999999],['numeric string','.25',.25],['invalid string','bad',.5],['false',false,.5],['object',{},.5]];
   for(const [label,input,expected]of cases){
    const {data,edge}=splitFixture(K),before=structuredClone(data),original=K.segmentPoints(data,edge),history=historyRuntime(html,data);let result;
    check(label+' split parameter and De Casteljau preservation',()=>{history.commit(()=>{result=K.splitSplineSegment(history.data(),edge,input);});assert.equal(result.t,expected);vectorNear(history.data().vertices[result.vertex],K.cubicPoint(original,expected));assert.equal(Object.keys(data.vertices).length,3);assert.equal(Object.keys(data.segments).length,2);for(const u of [0,.1,.4,.8,1]){vectorNear(K.cubicPoint(K.segmentPoints(data,result.left),u),K.cubicPoint(original,u*expected));vectorNear(K.cubicPoint(K.segmentPoints(data,result.right),u),K.cubicPoint(original,expected+u*(1-expected)));}assert.deepEqual([...history.stacks()],[1,0]);});
    const after=normalize(history.data());await history.undo();check(label+' native Undo restores exact authored cage',()=>{assert.deepEqual(normalize(history.data()),before);assert.deepEqual([...history.stacks()],[0,1]);});await history.redo();check(label+' native Redo restores exact split cage',()=>assert.deepEqual(normalize(history.data()),after));
    check(label+' native HASH spline bytes roundtrip exactly',()=>{const bytes=globalThis.frameWasm.encodeSplineShape({type:'spline',params:{},data:history.data()}),decoded=globalThis.frameWasm.decodeSplineShape(bytes.slice());assert.deepEqual(normalize(decoded.data),after);assert.deepEqual(globalThis.frameWasm.encodeSplineShape(decoded),bytes);});
    const recordId=hash.address('a'.repeat(32),'spline'),bytes=globalThis.frameWasm.encodeSplineShape({type:'spline',params:{},data:history.data()}),packed=await hash.pack({id:recordId,type:hash.T.bytes,value:bytes}),index=await hash.index(packed.blob),read=await hash.read(packed.blob,index.get(recordId));check(label+' native HASH record pack/index/read retains authored spline bytes',()=>{assert.deepEqual(read,bytes);assert.deepEqual(normalize(globalThis.frameWasm.decodeSplineShape(read).data),after);});
   }
   for(const aggregate of [false,true]){
    const {data,edge}=splitFixture(K);
    if(aggregate)K.splitSplineSegment(data,edge,.5);
    const keys=Object.keys(data.segments);
    if(aggregate)keys.push(data.segments[keys[0]].a,'h:'+keys[1]+':hb');
    const before=normalize(data),h=historyRuntime(html,data,keys),c=h.fixture;
    const source=c.nodes[0];source.parent='group';
    for(const id of ['group','peer','child'])c.nodes.push({id,nativeHash:id+'-hash',type:'group',params:{},tags:[],
      parent:id==='group'?null:id==='peer'?'group':'source'});
    c.selected=new Set(['source','peer']);c.focusId='source';
    const state=()=>normalize({tree:c.nodes.map(n=>[n.id,n.parent]),selected:[...c.selected],focus:c.focusId,keys:h.spline.selected()});
    const saved=state(),name=aggregate?'Mixed segment, handle and vertex deletion':'Last spline segment deletion';
    assert.equal(h.spline.command('delete',null,source),true);
    const after=state();
    check(name+' removes the subtree in one transaction',()=>{
     assert.deepEqual(after,{tree:[['group',null],['peer','group']],selected:['peer'],focus:'peer',keys:[]});
     assert.deepEqual([...h.stacks()],[1,0]);
    });
    await h.undo();
    check(name+' Undo restores exact controls, memberships and selection',()=>{
     assert.deepEqual(state(),saved);assert.deepEqual(normalize(h.data()),before);assert.deepEqual([...h.stacks()],[0,1]);
    });
    await h.redo();
    check(name+' Redo retains the sibling and its selection',()=>{
     assert.deepEqual(state(),after);assert.deepEqual([...h.stacks()],[1,0]);
    });
   }
   {
    const data=K.createSplineData(),seq=K.addSplineSequence(data),ids=[];
    let a=K.addSplineVertex(data,[0,0,0]);
    for(let i=1;i<=4097;++i){
     const b=K.addSplineVertex(data,[i,0,0]);
     ids.push(K.addSplineSegment(data,seq,a,b));a=b;
    }
    const h=historyRuntime(html,data,ids),source=h.fixture.nodes[0];
    h.fixture.selected.add(source.id);
    h.spline.deleteComponents(source,null,{segments:ids});
    await h.undo();
    check('Deleting the owner preserves all component keys beyond 4096 in Undo',()=>assert.deepEqual(h.spline.selected(),ids));
    await h.redo();
    check('Owner Redo clears the complete selection',()=>assert.deepEqual(h.spline.selected(),[]));
   }
   {
    const {data,edge}=splitFixture(K),h=historyRuntime(html,data,[edge]),c=h.fixture;
    const source=c.nodes[0],other={...source,id:'other',nativeHash:'other-hash',splineData:structuredClone(data)};
    c.nodes.push(other);c.selected.add(source.id);
    data.segments[edge].boundary=true;
    const targets=[{n:source,segments:[edge]},{n:other,segments:[edge]}];
    const before=normalize(c.nodes);
    assert.equal(h.spline.setBorder(targets),true);
    const after=normalize(c.nodes);
    check('Toggle Border merges two owners with identical edge IDs in one step',()=>{
     assert.equal(source.splineData,data);
     assert.equal(other.splineData.segments[edge].boundary,true);
     assert.equal(h.spline.setBorder(targets,true),false);
     assert.deepEqual([...h.stacks()],[1,0]);
    });
    await h.undo();
    check('Undo restores absent border and keeps selection',()=>{
     assert.deepEqual(normalize(c.nodes),before);assert.deepEqual(h.spline.selected(),[edge]);
    });
    assert.throws(()=>h.spline.deleteComponents(c.nodes[0],null,{segments:[edge,'absent']}),{code:'INVALID_ARGUMENT'});
    await h.redo();
    check('Rejected mixed Delete preserves Border Redo',()=>assert.deepEqual(normalize(c.nodes),after));
   }
   {
    const {data,edge}=splitFixture(K),id=data.segments[edge].a,h=historyRuntime(html,data,[id]),source=h.fixture.nodes[0];
    const before=normalize(data);
    h.spline.command('hard',[id],source);
    h.spline.command('hard',[id],source);
    check('Repeating Hard does not publish a second entry',()=>assert.deepEqual([...h.stacks()],[1,0]));
    await h.undo();
    check('Hard Undo restores the selected controls and absent soft flag',()=>{
     assert.deepEqual(normalize(h.data()),before);assert.deepEqual(h.spline.selected(),[id]);
    });
    await h.redo();
    check('Hard Redo preserves the opposite handle',()=>{
     assert.deepEqual(normalize(h.data().segments[edge].ha),[0,0,0]);
     assert.deepEqual(normalize(h.data().segments[edge].hb),before.segments[edge].hb);
     assert.equal(h.data().segments[edge].soft,false);
    });
   }
   for(const removed of [false,true]){
    const {data,edge}=splitFixture(K), split=K.splitSplineSegment(data,edge,.5);
    const h=historyRuntime(html,data,[split.right]);
    h.commit(()=>{K.deleteSplineElements(data,{segments:[split.right]});h.spline.clear(removed);});
    const label=removed?'Cleared editor':'Empty component selection';
    await h.undo();
    check(label+' restores prior selection in one Undo',()=>{
      assert.deepEqual(h.spline.selected(),[split.right]);assert.deepEqual([...h.stacks()],[0,1]);
    });
    await h.redo();
    check(label+' clears stale selection in one Redo',()=>{
      assert.deepEqual(h.spline.selected(),[]);assert.deepEqual([...h.stacks()],[1,0]);
    });
   }
   {
    const {data,edge}=splitFixture(K), key='c0:'+edge, e=data.segments[edge];
    // Merged splines use colon-prefixed IDs. Free controls are available
    // only on a side without an incident span.
    delete data.segments[edge];e.id=key;e.hb=[0,0,0];data.segments[key]=e;
    data.sequences[0].segments=[key];
    data.freeHandles[e.a]={in:[-1,2,0],out:[4,0,0]};
    data.freeHandles[e.b]={in:[-2,0,0],out:[1,2,0]};
    const missing=K.addSplineVertex(data,[9,2,0]),zero=K.addSplineVertex(data,[8,2,0]);
    data.freeHandles[zero]={in:[0,0,0],out:[0,0,0]};
    const wanted=['h:'+key+':ha','free:'+e.a+':in','free:'+e.b+':out'];
    const stale=['h:'+key+':hb','h:'+key+':in','h:'+key+':ha:extra','h:missing:ha',
     'free:'+e.a+':out','free:'+e.b+':in','free:'+e.a+':ha','free:missing:out',
     'free:'+missing+':in','free:'+zero+':out','free:constructor:in','handle:'+key+':ha','constructor'];
    const h=historyRuntime(html,data,[...wanted,...stale]);
    h.commit(()=>{e.ha=[0,0,0];data.freeHandles[e.a].in=[0,0,0];h.spline.clear(false);});
    await h.undo();
    check('Undo restores only authored visible handles, including merged IDs',()=>{
      assert.deepEqual(h.spline.selected(),wanted);
    });
    await h.redo();
    check('Redo clears free and segment handles together',()=>assert.deepEqual(h.spline.selected(),[]));
   }
   for(const mode of ['first','endpoint','branch','existing','duplicate']){
    const {data,edge}=splitFixture(K),{a,b}=data.segments[edge];
    const other=K.addSplineVertex(data,[2,10,0]),before=structuredClone(data);
    const keys=mode==='first'?[]:mode==='duplicate'?[b]:mode==='endpoint'?[a]:[other];
    const h=historyRuntime(html,data,keys),c=h.fixture,source=c.nodes[0];
    if(mode==='first')h.spline.clear(true);
    const split=mode!=='existing'&&mode!=='duplicate',link=mode==='branch'||mode==='existing';
    const hit={hash:source.nativeHash,...(split?{segment:edge,t:.25}:{vertex:a})};
    const {doc,captured,send}=controlInput(h,hit);
    const insert=()=>send('pointerdown')&&send('pointerup');
    if(mode==='first'){
     for(const [name,interrupt] of [
      ['Escape',()=>send('keydown',{key:'Escape'})],
      ['blur',()=>send('blur',{currentTarget:doc.defaultView})],
      ['hidden',()=>{doc.hidden=true;send('visibilitychange',{currentTarget:doc});doc.hidden=false;}],
      ['lost capture',()=>send('lostpointercapture')],
      ['pointercancel',()=>send('pointercancel')],
      ['drag out and back',()=>send('pointermove',{clientX:25})],
      ['another viewport',()=>{const old=c.frameViewportAt;c.frameViewportAt=()=>2;send('pointerup');c.frameViewportAt=old;}],
      ['changed target',()=>{const old=data.segments[edge];data.segments[edge]={...old};send('pointerup');data.segments[edge]=old;}],
      ['other mouse button',()=>send('pointermove',{buttons:3})],
      ['released modifier',()=>send('pointerup',{ctrlKey:false})],
      ['changed source',()=>{source.splineData=structuredClone(data);send('pointerup');source.splineData=data;}],
     ])check('Ctrl press and '+name+' cannot create an edit',()=>{
      assert.equal(send('pointerdown'),true);assert.equal(captured(),true);
      assert.deepEqual(data,before);assert.deepEqual(h.spline.selected(),[]);
      interrupt();send('pointerup');
      assert.equal(captured(),false);assert.deepEqual(data,before);assert.deepEqual(h.spline.selected(),[]);
      assert.deepEqual([...h.stacks()],[0,0]);
     });
     assert.equal(send('pointerdown'),true);send('pointerup',{pointerId:7});
     assert.equal(captured(),true);send('pointercancel');
    }
    const ctrl='Ctrl '+mode;
    check(ctrl+' inserts or focuses exactly once',()=>{
     if(!split&&mode==='existing')assert.equal(h.spline.beginSplineInsert({},source,{...hit,vertex:other}),false);
     assert.deepEqual([...h.stacks()],[0,0]);
     assert.equal(insert(),true);
     assert.deepEqual([...h.stacks()],mode==='duplicate'?[0,0]:[1,0]);
     assert.equal(data.sequences.length,1+Number(link));
     const last=data.sequences.at(-1),id=split?data.segments[edge].b:a;
     assert.deepEqual(h.spline.selected(),[id]);
     if(split)vectorNear(data.vertices[id],K.cubicPoint(K.segmentPoints(before,edge),.25));
     if(link){
      const e=data.segments[last.segments[0]];
      assert.deepEqual([last.first,e.a,e.b,e.sequence],split?[id,id,other,last.id]:[other,other,a,last.id]);
     }
     if(mode==='duplicate')assert.deepEqual(data,before);
    });
    if(mode==='duplicate')continue;
    const after=normalize(data),selected=h.spline.selected();
    await h.undo();
    check(ctrl+' Undo restores controls and preserves Redo on a no-op',()=>{
     assert.deepEqual(h.spline.selected(),keys);assert.deepEqual(normalize(h.data()),before);
     h.commit(()=>{},true,{captureEmptySpline:true});
     c.nodes[0].tags=[{kind:'morph',params:{mode:'Edit'}}];insert();c.nodes[0].tags=[];
     assert.deepEqual([...h.stacks()],[0,1]);
     assert.deepEqual(h.spline.selected(),keys);assert.deepEqual(normalize(h.data()),before);
    });
    await h.redo();
    check(ctrl+' Redo restores exactly one authored edit and selection',()=>{
     assert.deepEqual(h.spline.selected(),selected);assert.deepEqual(normalize(h.data()),after);
     assert.deepEqual([...h.stacks()],[1,0]);
    });
   }
   for(const [pointerType,travel] of [['mouse',4],['pen',4],['touch',6]])check('Meta '+pointerType+' uses one travel lookup and the release parameter',()=>{
    const {data,edge}=splitFixture(K),curve=K.segmentPoints(data,edge),h=historyRuntime(html,data,[]);
    const hit={hash:'source-hash',segment:edge,t:.25},event={ctrlKey:false,metaKey:true,pointerType};
    const {send}=controlInput(h,hit),c=h.fixture,core=c.frameWasm;
    let calls=0;
    c.frameWasm=Object.create(core,{gestureDragThreshold:{value:(...args)=>{calls++;return core.gestureDragThreshold(...args);}}});
    send('pointerdown',event);send('blur',{currentTarget:{}});
    c.window.frameEngine.insertionSplineHit=()=>({...hit,t:.75});
    for(let i=1;i<=travel;i++)send('pointermove',{...event,clientX:20+i});
    assert.deepEqual([...h.stacks()],[0,0]);
    send('pointerup',{...event,clientX:20+travel});
    assert.equal(calls,1);assert.deepEqual([...h.stacks()],[1,0]);
    vectorNear(data.vertices[h.spline.selected()[0]],K.cubicPoint(curve,.75));
   });
   {
    const {data,edge}=splitFixture(K),before=structuredClone(data),a=data.segments[edge].a;
    const h=historyRuntime(html,data,[a]),{send,captured,doc}=controlInput(h,null);
    for(const [type,event] of [
     ['pointercancel',{}],['lostpointercapture',{}],['blur',{currentTarget:doc.defaultView}],
     ['visibilitychange',{currentTarget:doc}],['keydown',{key:'Escape'}]
    ])check('Ctrl free extension rolls back on '+type,()=>{
     assert.equal(send('pointerdown'),true);
     assert.equal(Object.keys(h.data().segments).length,2);
     send('pointermove',{clientX:40,buttons:1});
     if(type==='visibilitychange')doc.hidden=true;
     send(type,event);doc.hidden=false;
     assert.equal(captured(),false);send('pointerup');
     assert.deepEqual(normalize(h.data()),before);assert.deepEqual(h.spline.selected(),[a]);
     assert.deepEqual([...h.stacks()],[0,0]);
    });
    check('Ctrl free extension still previews the new span and commits its handle on release',()=>{
     assert.equal(send('pointerdown'),true);
     assert.equal(Object.keys(h.data().segments).length,2);assert.deepEqual([...h.stacks()],[0,0]);
     send('pointermove',{clientX:40,buttons:1});
     assert.equal(send('pointerup'),true);assert.deepEqual([...h.stacks()],[1,0]);
     assert.equal(Object.values(h.data().segments).at(-1).soft,true);
    });
    const point=h.spline.selected()[0],free=normalize(h.data()),b=before.segments[edge].b;
    Object.assign(h.fixture.window.frameEngine,{snapping:true,insertionSplineHit:()=>({hash:'source-hash',vertex:b})});
    check('Ctrl continuation previews a free point then waits for release at the snap target',()=>{
     send('pointerdown');assert.deepEqual(normalize(h.data()),free);
     send('pointerup');
     const end=Object.values(h.data().segments).at(-1);
     assert.deepEqual([end.a,end.b],[point,b]);assert.deepEqual([...h.stacks()],[2,0]);
    });
    await h.undo();
    check('Undo restores the free point before the snap',()=>{
     assert.deepEqual(normalize(h.data()),free);assert.deepEqual(h.spline.selected(),[point]);
    });
    await h.undo();
    check('Undo restores the control before Ctrl free extension',()=>{
     assert.deepEqual(normalize(h.data()),before);assert.deepEqual(h.spline.selected(),[a]);
    });
    check('Cancelling another Ctrl extension preserves both Redo entries',()=>{
     Object.assign(h.fixture.window.frameEngine,{snapping:false,insertionSplineHit:()=>null});
     send('pointerdown');send('pointercancel');
     assert.deepEqual(normalize(h.data()),before);assert.deepEqual(h.spline.selected(),[a]);
     assert.deepEqual([...h.stacks()],[0,2]);
    });
    await h.redo();
    check('Immediate Redo restores the dragged point and its handles',()=>{
     assert.deepEqual(normalize(h.data()),free);assert.deepEqual(h.spline.selected(),[point]);
    });
   }
   check('Split uses one WASM call, preserves tiny curves and handles motion frames',()=>{
    const {data:d,edge}=splitFixture(K,false);
    d.motionFrames=true; d.next=72;
    d.freeHandles[Object.keys(d.vertices)[0]]={in:[3,2,1],out:[2,1,0]};
    const before=structuredClone(d.freeHandles),op=globalThis.frameWasm.diagnostics().stats.splineAuthorOps;
    const r=K.splitSplineSegment(d,edge,.5);
    assert.equal(r.vertex,'v20');assert.equal(r.right,'s21');
    assert.deepEqual(d.freeHandles,before);
    assert.deepEqual(d.segments[edge].hb,[-2.5,0,0]);assert.deepEqual(d.segments[r.right].ha,[2.5,0,0]);
    assert.equal(globalThis.frameWasm.diagnostics().stats.splineAuthorOps,op+1);
    const short=splitFixture(K,false);
    short.data.segments[short.edge].ha=[2e-9,0,0];
    K.splitSplineSegment(short.data,short.edge,5e-5);
    assert.ok(short.data.segments[short.edge].ha[0]>0);
   });
   check('Split rejects invalid coordinates, absent sequence membership and exhausted IDs without mutation',()=>{
    for(const corrupt of [(d,id)=>d.segments[id].hb[1]=NaN,d=>d.sequences[0].segments=[],d=>d.next=0xfffffffe]){
     const {data,edge}=splitFixture(K);corrupt(data,edge);
     const before=structuredClone(data);
     assert.throws(()=>K.splitSplineSegment(data,edge,.5));
     assert.deepEqual(data,before);
    }
   });
   check('A v4 split leaves unrelated loop storage in place',()=>{
    const d=profile(K,[[0,0,10],[0,0,3]],'normal');
    d.version=4;
    const loops=d.sequences.map(q=>q.segments.map(edge=>({edge,reversed:false})));
    d.sourceCells=[{loops}];
    const hole=loops[1],edge=loops[0][0].edge,split=K.splitSplineSegment(d,edge,.5);
    assert.equal(d.sourceCells[0].loops[1],hole);
    assert.equal(loops[0][1].edge,split.right);
   });
   check('A stale Split counter cannot overwrite authored control points',()=>{
    const {data,edge}=splitFixture(K);data.next=2;
    const before=structuredClone(data.vertices),r=K.splitSplineSegment(data,edge,.5);
    assert.equal(Object.hasOwn(before,r.vertex),false);
    for(const [id,p] of Object.entries(before))assert.deepEqual(data.vertices[id],p);
    assert.notEqual(r.right,edge);
   });
   for(const input of [Symbol('bad'),1n])check(typeof input+' rejects before mutation',()=>{const {data,edge}=splitFixture(K),before=JSON.stringify(data);assert.throws(()=>K.splitSplineSegment(data,edge,input));assert.equal(JSON.stringify(data),before);});
   check('Missing segment rejects before mutation',()=>{const {data}=splitFixture(K),before=JSON.stringify(data);assert.throws(()=>K.splitSplineSegment(data,'missing',0),/segment not found/);assert.equal(JSON.stringify(data),before);});
   for(const input of [0,1,.5])check('Straight split '+input+' retains zero handles and line geometry',()=>{const {data,edge}=splitFixture(K,false),r=K.splitSplineSegment(data,edge,input);assert.ok(Object.values(data.segments).every(s=>[...s.ha,...s.hb].every(x=>x===0)));assert.equal(data.vertices[r.vertex][1],0);assert.equal(data.vertices[r.vertex][2],0);});
   check('Forward/reversed explicit cell boundaries retain new split edge order',()=>{for(const reversed of [false,true]){const data=profile(K,[[0,0,10]],'normal'),loop=Object.keys(data.segments).map(edge=>({edge,reversed:false}));if(reversed)loop.reverse().forEach(r=>r.reversed=true);data.sourceCells=[{loops:[loop]}];const edge=loop[0].edge,r=K.splitSplineSegment(data,edge,0),refs=data.sourceCells[0].loops[0];assert.deepEqual(refs.slice(0,2).map(r=>r.edge),reversed?[r.right,r.left]:[r.left,r.right]);const bytes=globalThis.frameWasm.encodeSplineShape({type:'spline',params:{},data});assert.deepEqual(globalThis.frameWasm.encodeSplineShape(globalThis.frameWasm.decodeSplineShape(bytes.slice())),bytes);}});
   check('Ctrl picker preserves endpoint priority and refines interior points with the shared cubic solver',()=>{
    const {data,edge}=splitFixture(K,false);
    Object.values(data.vertices)[1][0]=100;
    const vertexHit=hitRuntime(html,K,data,'vertex'),edgeHit=hitRuntime(html,K,data,'edge');
    for(const x of [0,100]){
     assert.ok(vertexHit(x,0,false,false,true)?.vertex);
     const hit=edgeHit(x,0,false,false,true);
     assert.equal(hit?.segment,edge);
     assert.equal(hit.t,x/100);
     assert.equal(hit.point[0],x);
    }
    for(const x of [.01,25,50,75,99.99]){
     const hit=edgeHit(x,0,false,false,true);
     assert.equal(hit?.segment,edge);
     assert.ok(hit.t>0&&hit.t<1);
     assert.ok(Math.abs(100*hit.t**2*(3-2*hit.t)-x)<1e-10);
     assert.ok(Math.abs(hit.point[0]-x)<1e-10);
    }
    assert.ok(Math.abs(vertexHit(50,0,false,false,true).t-.5)<1e-12);
   });
   check('Ctrl insertion binds the hit parameter and optional selected point to the shared control edit',()=>{
    assert.ok(hasCode(html,'K().splitSplineSegment(data,h.segment,h.t,from)'));
    assert.ok(hasCode(html,'K().connectSplineVertices(data,from,h.vertex)'));
    assert.ok(hasCode(html,'FrameWasmCore.pickSplineEdge(d.data,segment,samples,p,cache,x,y,best,bestDepth)'));
   });
   const at=performance.now();for(let i=0;i<10000;i++){const {data,edge}=splitFixture(K);K.splitSplineSegment(data,edge,i%2?0:.37);}const ms=performance.now()-at;timings.push({name:'10000 completed fixture creation and split operations',ms,budget:1500});check('Split completed-operation budget',()=>assert.ok(ms<1500));
  }
  if(scope!=='split'){
   const cases=[['single',[[0,0,10]],400,[1]],['hole',[[0,0,10],[0,0,8]],144,[2]],['island',[[0,0,10],[0,0,8],[0,0,6]],288,[2,1]],['depth three',[[0,0,10],[0,0,8],[0,0,6],[0,0,4]],224,[2,2]],['depth four',[[0,0,10],[0,0,8],[0,0,6],[0,0,4],[0,0,2]],240,[2,2,1]],['disjoint holes',[[0,0,10],[-5,0,2],[5,0,2]],368,[3]],['disjoint outers',[[-15,0,10],[15,0,10]],800,[1,1]],['nested hexagons',[[0,0,10,6],[0,0,8,6],[0,0,6,6],[0,0,4,6]],(100-64+36-16)*3*Math.sqrt(3)/2,[2,2]]];
   const at=performance.now();for(const [label,rings,expected,loops]of cases)for(const orientation of ['normal','reverse','mixed']){
    const data=profile(K,rings,orientation),before=JSON.stringify(data),plan=K.buildSplineSurface.resolve(data),surface=K.buildSplineSurface(data);
    check(label+' '+orientation+' resolves direct-child holes separately from islands',()=>{assert.deepEqual(plan.fills.map(f=>f.loops.length),loops);near(capArea(surface),expected,expected*1e-7);assert.equal(JSON.stringify(data),before);});
    if(label==='depth three')check(label+' '+orientation+' actual triangles retain alternating fill',()=>{for(const [x,fill]of [[11,false],[9,true],[7,false],[5,true],[3,false]])assert.equal(covered(surface,x,.371),fill);});
    for(const offset of [-3,3])check(label+' '+orientation+' '+offset+' Extrude and editable cage preserve cap area, volume and manifold topology',()=>{const direct=frameWasm.generateSplineCage('extrude',[data],{offset},null,true);assert.ok(direct);const cage=frameWasm.generateSplineCage('extrude',[data],{offset}).data,mesh=K.buildSplineSurface(cage);for(const m of [direct.surface,mesh]){near(capArea(m)/2,expected,expected*1e-6);near(Math.abs(volume(m)),expected*Math.abs(offset),expected*1e-6);closed(m);}assert.equal(JSON.stringify(data),before);});
   }
   for(const diameters of [[20,16,12],[20,16,12,8]])for(const orientation of ['normal','reverse','mixed']){
    const circles=diameters.map((diameter,ri)=>{const data=frameWasm.splinePrimitive('circle',{diameter,'angle approximation':10},true).data;if(orientation==='reverse'||orientation==='mixed'&&ri%2){for(const s of Object.values(data.segments)){[s.a,s.b]=[s.b,s.a];[s.ha,s.hb]=[s.hb,s.ha];}for(const q of data.sequences){q.segments.reverse();q.first=data.segments[q.segments[0]].a;}}return data;}),ringArea=data=>{const points=data.sequences[0].segments.flatMap(id=>K.sampleSplineSegment(data,id).slice(0,-1).map(p=>p.position));return Math.abs(points.reduce((sum,p,i)=>{const q=points[(i+1)%points.length];return sum+p[0]*q[1]-p[1]*q[0];},0))/2;},expected=circles.reduce((sum,d,i)=>sum+(i%2?-1:1)*ringArea(d),0),data=K.merge(circles),surface=K.buildSplineSurface(data),plan=K.buildSplineSurface.resolve(data),label=diameters.length+' curved rings '+orientation;
    check(label+' triangulate into independent even-depth regions',()=>{assert.deepEqual(plan.fills.map(f=>f.loops.length),diameters.length===3?[2,1]:[2,2]);near(capArea(surface),expected,expected*1e-6);for(const [x,fill]of [[11,false],[9,true],[7,false],[5,true],[3,diameters.length===3]])assert.equal(covered(surface,x,.371),fill);});
    for(const offset of [-3,3])check(label+' '+offset+' direct and editable caps match sampled cubic boundaries',()=>{const direct=frameWasm.generateSplineCage('extrude',[data],{offset},null,true),mesh=K.buildSplineSurface(frameWasm.generateSplineCage('extrude',[data],{offset}).data);assert.ok(direct);for(const m of [direct.surface,mesh]){near(capArea(m)/2,expected,expected*1e-6);near(Math.abs(volume(m)),expected*Math.abs(offset),expected*1e-6);closed(m);}});
   }
   const ms=performance.now()-at;timings.push({name:'30 profiles through planar resolution and signed direct/editable extrusion',ms,budget:2500});check('Planar completed-operation budget',()=>assert.ok(ms<2500));
   check('A forged single cell with nested island loops rejects an island passed as a second hole',()=>{const data=profile(K,[[0,0,10],[0,0,8],[0,0,6]],'normal'),fills=K.buildSplineSurface.resolve(data).fills;assert.throws(()=>K.buildSplineSurface(data,{angle:10,cells:{fills:[{...fills[0],loops:fills.flatMap(f=>f.loops)}]}}),/invalid or intersecting planar contours/);});
  }
  return {pass:true,indexSHA256:createHash('sha256').update(html).digest('hex'),checks,timings};
 }catch(error){return {pass:false,indexSHA256:createHash('sha256').update(html).digest('hex'),checks,timings,error:error.stack};}
}
  return {splinePlanarContractChecks};
})();
export {splinePlanarContractChecks};

// Spline display samples
// A generated display already owns its GPU bindings. Verify that replacing
// a CAD surface binds only the new rows to the incoming LOD. Stub device
// submission and scene publication, retain the real display and core calls.
function splinePublicationFixture(html,core){
  const functions=[
    'installFastPatch','displayPatchInfo','sampledDisplaySegments','createFrameSplineDisplayLookup',
    'splineWireTable','prepareSplineLineFlags','markSplineSurface','bindPatchDisplay','bindPatchWire',
    'splineHandleControl','sameSplineDisplayLayout','setSplineDisplay','writeSplineDisplay',
    'writeSplineLineValues','previewSplineData','updateSplineRows','updateDisplayBounds'
  ];
  return Function('FrameWasmCore',keySource+extractBetween(html,'  const handleScale=','  const isEditable=n=>')+
    functions.map(name=>extractFunction(html,name)).join('\n')+`
    const owner={id:'surface',nativeHash:'surface',type:'sweep'},nodes=[owner],frameNodeByHash=()=>owner;
    const FrameSpline={isEditing:()=>false,handleScale,surfaceCells:()=>null};
    const records=[],renderer={device:{queue:{writeBuffer(){}}}},scene={gpu:renderer,meshes:[]};
    const skip=()=>{},GPUBufferUsage={STORAGE:1,COPY_DST:2,UNIFORM:4,COPY_SRC:8};
    const selectionQueue=null,editSerial=null,freezeAncestorPivots=skip,checkSession=skip,getRenderer=()=>renderer;
    const ensureFastPatchPipelines=skip,ensureSplinePipelines=skip,fastPatchSourceAccuracy=skip,FAST_EDGE_STRIDE=1;
    const makeGPUBuffer=(_gpu,d)=>({...d}),releaseGPU=skip,writeBufferChunked=skip;
    const buildFastPatchLodGPU=(_gpu,plan)=>({buffers:[],edgeSubdivs:plan.edgeSubdivs});
    const bindFastPatchLodToMesh=(_gpu,next)=>{
      next.triangleCount=2;
      let registered;
      Object.defineProperty(next,'wireHighlightDisplay',{get:()=>registered,set(display){
        registered=display;records.push({mesh:next,display,table:display.wireTable,data:display.data});
      }});
    },fastPatchSubdivKey=()=>'',initializeCreaseSettings=skip;
    const dispatchFastPatchLod=skip,writeFastPatchBounds=skip,computeFastPatchNormals=()=>true,prepareSplineMaterials=skip;
    const publishSplineMesh=(_gpu,_owner,_old,next)=>scene.meshes[0]=next;
    const disposeMesh=skip,splineLoadBatch=false,splineRecordBatch={space:scene},deferHoverMaps=skip;
    const splineDisplays=new Map(),splineSampleCache=new Map(),splineDisplayLookup=createFrameSplineDisplayLookup(splineDisplays);
    const queueReplicaDisplaySource=skip;
    let splineSampleBytes=0,splineSampleOldest=null,navigationScene=null,splineWireToken=0,sceneFrameDirty=false;
    let splineHighlightState=null;
    function applyFastPatchWireTable(){throw Error('Idle display must use the C++ wire masks');}
    return {records,scene,handleScale,display:()=>splineDisplays.get('surface'),
      install:(data,prepared,displayPlan,current)=>installFastPatch(owner,data,{}, {prepared,displayPlan},current),
      bind:(data,plan)=>setSplineDisplay('surface',data,true,undefined,null,null,null,plan)};
  `)(core);
}
function splineGeneratorFixture(html,core,data){
  const functions=[
    'frameHierarchyIndex','profileSources','profileNode','generatorSources','sameProfileLinks',
    'objectRelativeFrame','splineOccurrenceFrames','objectRelativeFrames','generatorGuard','generatorPose',
    'shape','createCageVersions','evaluationShape','inputVersion','requireEvaluationScene','evaluateNode'
  ];
  return Function('core','data',keySource+`
    return ()=>{
      ${functions.map(name=>extractFunction(html,name)).join('\n')}
      const nodes=[],frameHierarchyIndices=new WeakMap(),poseConstraints=new Set(),queries=[];
      const frameNodeByHash=hash=>nodes.find(q=>q.nativeHash===hash),objectReference=frameNodeByHash;
      const children=id=>nodes.filter(q=>q.parent===id),node=id=>nodes.find(q=>q.id===id);
      const matrix=x=>Float64Array.of(1,0,0,0,0,1,0,0,0,0,1,0,x,0,0,1);
      function add(id,type,parent,source){
        const q={id,nativeHash:id,type,parent,enabled:true,params:source?{object:source}:{},
          local:matrix(.125),pivot:matrix(.25),world:matrix(.75)};
        if(type==='spline')q.splineData=structuredClone(data);
        nodes.push(q);return q;
      }
      const top=add('top','group'),owner=add('owner','sweep','top'),direct=add('direct','spline','owner');
      const source=add('source','spline','top'),nested=add('nested','instance','top','source');
      const copy=add('copy','instance','owner','nested');
      top.local[12]=2**50;copy.local[4]=.5;nested.local[8]=-.25;direct.local[0]=-1;
      const transformParent=h=>frameNodeByHash(h).parent,objectLocal=h=>frameNodeByHash(h).local;
      const objectPivot=h=>frameNodeByHash(h).pivot,objectWorld=h=>frameNodeByHash(h).world;
      const FM={I:()=>matrix(0),relativeFrames:(rows,batch,...rest)=>{
        queries.push(batch.length);return core.relativeFrames(rows,batch,...rest);
      }};
      const generators=new Set(['sweep']),supported=new Set(['sweep','spline']);
      const special=new Set(['instance']),solids=new Set(),polygonGenerator=()=>false,isEditing=()=>false;
      const states=new Map(),liveVersions=new WeakMap(),liveChanges=new WeakMap(),bakedHashes=new Set();
      const directSurfaces=new WeakMap(),ringParameters=new WeakMap(),offsetDisplayBases=new WeakMap();
      const cageVersions=createCageVersions(),profiles=new Map(),evaluationSpace={meshes:[]};
      let publicationChanged=false,dirty=false,splineRequestRevision=0,events,published;
      ${extractBetween(html,'      const sourceLinks=n=>','      function dependenciesFor(n)')}
      async function evaluate(q){
        if(q===source)await events.second?.();
        return q.splineData;
      }
      async function generate(){
        await events.worker?.();
        const result={};directSurfaces.set(result,{report:{}});return result;
      }
      const engine={scene:evaluationSpace,splineOccurrenceFrames,splineOccurrenceInFrame:d=>d,
        removeSpline(){},setSplineError(_hash,msg){throw Error(msg);},
        async installSplineSurface(n,d,current){
          if(!current())return false;
          await events.upload?.();
          if(!current(true))return false;
          published=true;
          return true;
        },
        setSplineDisplay:async(h,d,g,current)=>current()
      };
      return {nodes,top,owner,direct,source,nested,copy,queries,poseConstraints,
        pose:()=>generatorPose(owner,engine),links:()=>generatorSources(owner),
        batch:links=>splineOccurrenceFrames(owner.nativeHash,links),
        single:row=>objectRelativeFrame(row.node.nativeHash,owner.nativeHash,row.instances),
        async run(hooks={}){
          dirty=published=false;events=hooks;queries.length=0;
          const result=await evaluateNode(owner);
          return {result,dirty,published,signature:states.get(owner.id)?.signature};
        }
      };
    };
  `)(core,data);
}
export async function splineDisplaySamplesCPUChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const kernel=extractScript(html,'frame-spline-kernel');
const K=Function('return ('+kernel+')')()();
// Uneven speed, almost straight tangents and inflections amplify the difference
// between equal tangent turns and the turns of consecutive chords.
for(const [a,b,ha,hb] of [
  [[146.972,-9.03,.904],[157.84,188.783,-12.784],[2.825,45.66,-3.217],[6.089,-81.223,3.686]],
  [[243.097,195.086,-14.737],[219.737,287.809,-16.331],[-3.164,42.212,-1.916],[-.091,-10.948,.217]],
  [[0,0,0],[30,10,0],[0,14,0],[-1,3,0]]
]){
  const d=K.createSplineData({angle:10}),q=K.addSplineSequence(d,false);
  const edge=K.addSplineSegment(d,q,K.addSplineVertex(d,a),K.addSplineVertex(d,b),ha,hb);
  d.segments[edge].approximation={angle:1};
  const samples=K.sampleSplineSegment(d,edge);
  const chords=samples.slice(1).map(({position:p},j)=>p.map((x,k)=>x-samples[j].position[k]));
  const angles=chords.slice(1).map((p,j)=>{
    const r=chords[j];
    return Math.acos(Math.min(1,p.reduce((s,x,k)=>s+x*r[k],0)/Math.hypot(...p)/Math.hypot(...r)))*180/Math.PI;
  });
  assert.ok(angles.length>=5&&Math.max(...angles)<=1.0001&&Math.max(...angles)-Math.min(...angles)<.001,JSON.stringify(angles));
  assert.ok(samples.some(({t},j)=>Math.abs(t-j/chords.length)>.01));
}
const data=K.createSplineData({angle:15}),sequence=K.addSplineSequence(data),ids=[];
for(const point of [[0,0,0],[10,0,1],[10,10,0],[0,10,-1]])ids.push(K.addSplineVertex(data,point));
for(let i=0;i<4;i++)K.addSplineSegment(data,sequence,ids[i],ids[(i+1)%4],[2,1,i*.2],[-1,-2,-i*.1]);
const entries=Object.keys(data.segments);
// Cell signatures retain exact control bits and boundary order.
{
  const cells=Function(keySource+extractFunction(html,'computeFastPatchCellSigs')+
    ';return computeFastPatchCellSigs;')();
  const d=structuredClone(data),e=d.segments[entries[0]],p=d.vertices[e.a];
  const a='1:\uD800\u0000',b='2:\uDC00\u0000',r={edge:a},s={edge:b};
  d.segments[a]=d.segments[b]=e;
  const sig=(loops=[[r,s]],n=1)=>cells(d,[{loops}],new Map([[a,0],[b,1]]),[n,1])[0];
  const base=sig();
  assert.equal(p[0],0);
  for(const x of [-0,Number.MIN_VALUE,1,1+Number.EPSILON]){
    p[0]=x;
    assert.notEqual(sig(),base);
  }
  p[0]=0;
  assert.equal(sig(),base);
  for(const other of [sig([[s,r]]),sig([[r],[s]]),sig([[{...r,reversed:true},s]]),sig(undefined,2)])
    assert.notEqual(other,base);
  d.vertices[e.a]=Float64Array.from(p);
  assert.notEqual(sig(),base);
}
// Exact slot layout consumed by WGSL, including signed zeros, reversed
// duplicates, wraparound collisions and sparse lookup from another display.
{
  const values=Float32Array.of(-0,0,0,1,0,0, 1,0,0,0,-0,0, 2,0,0,3,0,0, 4,0,0,5,0,0);
  const slots=new Uint32Array(4),table=frameWasm.splineWire(values,slots);
  assert.deepEqual([...slots],[5,5,6,7]);
  assert.deepEqual([...table.slice(40,48)],[0,0,0,1,0x3f800000,0,0,0]);
  table[8*slots[0]+3]=7;
  const before=table.slice(),count=4163, source=new Float32Array(6*count);
  const world=Float64Array.of(1,0,0,0,.5,1,0,0,0,0,1,0,4,-2,1,1);
  const indices=new Int32Array(count).fill(-2),keys=new Map();
  for(let i=0;i<count;i++){
    const x=(i%4)*2-5;
    source.set([x+1,2,-1,x,2,-1],6*i);
    if(i%7)keys.set(i,1);
  }
  frameWasm.splineWire(source,indices,table,world,keys);
  for(let i=0;i<count;i++)assert.equal(indices[i],i%7?[5,6,7,-1][i%4]:-2);
  assert.deepEqual(table,before);
}
// A hidden source can be sampled before its parent appears. Only live edits
// hold an earlier edge count. A stale full-resolution row must never override it.
{
  const scene={meshes:[]},edge=entries[0],fp={mode:'cad',controlStamp:1,fullLod:1,
    edgeMap:new Map([[edge,0]]),lods:new Map([[1,{edgeSubdivs:[2]}]])};
  let editing=false;
  const {info,batch,cache}=Function('scene','FrameSpline','FrameWasmCore',
    keySource+extractFunction(html,'displayPatchInfo')+extractFunction(html,'sampledDisplaySegments')+
    "const frameNodeByHash=nativeHash=>({nativeHash,type:'spline_patch'}),splineSampleCache=new Map();let splineSampleBytes=0,splineSampleOldest=null;return {info:displayPatchInfo,batch:sampledDisplaySegments,cache:splineSampleCache};")
    (scene,{isEditing:()=>editing,patchConfig:()=>({mode:'cad'})},globalThis.frameWasm);
  const get=()=>batch(data,[edge],info('patch'),null,null,false,true)[0].samples;
  const before=get(),plan={edgeMap:fp.edgeMap};
  scene.meshes.push({hashId:'patch',fastPatch:fp});
  assert.ok(before.length>3);
  assert.equal(get(),before,'Linking a child reuses the exact adaptive samples');
  assert.equal(info('patch',true,plan).plan,plan);
  editing=true;
  assert.equal(get().length,3,'A held live count must not reuse the adaptive entry');
  assert.equal(info('patch',true,plan).plan,null);
  editing=false;
  fp.controlStamp++;
  assert.equal(info('patch',true,plan).plan,null);
  const warm={...plan,controlStamp:fp.controlStamp};
  assert.equal(info('patch',true,warm).plan,warm);
  assert.equal(info('patch',true,{...warm,edgeMap:new Map(fp.edgeMap)}).plan,null);
  assert.equal(get(),before);
  // Changes to controls and held counts produce distinct samples. Displays
  // own their Maps and can retain immutable rows after shared-cache eviction.
  const active=info('patch'),mixed=batch(data,entries,active,null,null,false,true);
  assert.equal(mixed[0].samples,before);
  assert.deepEqual(mixed.map(row=>row.id),entries);
  const display={ranges:new Map(mixed.map(row=>[row.id,{key:row.key}])),samples:new Map(mixed.map(row=>[row.id,row.samples]))};
  const authored=batch(data,entries,null,null,display);
  assert.deepEqual(authored.map(row=>row.samples),entries.map(id=>K.sampleSplineSegment(data,id)));
  assert.notEqual(authored[0].key,mixed[0].key);
  assert.deepEqual(batch(data,entries,active,null,display,true),[]);
  const marker=structuredClone(data),v=marker.vertices[marker.segments[edge].a];
  assert.ok(Object.is(v[0],0));
  for(const x of [-0,Number.MIN_VALUE,1,1+Number.EPSILON]){
    v[0]=x;
    const row=batch(marker,[edge],active,null,display,true)[0];
    assert.notEqual(row.samples,before);
    assert.ok(Object.is(row.key.controls[0],x));
  }
  const original=mixed[0].key;
  cache.set(original.tag,mixed[1].key);
  assert.deepEqual(get(),before,'A colliding cache entry never supplies another curve');
  cache.set(original.tag,original);
  // Real Organic packets cross the shared cache budget and multiple scratch pages.
  const many=structuredClone(data),ids=[],retained=[];
  for(let i=0;i<512;i++){
    const id='copy:'+i;
    many.segments[id]={...many.segments[edge],id,ha:[2+i,1,0]};
    ids.push(id);
  }
  const size=256;
  for(const row of batch(many,ids,{mode:'organic',subdiv:size},null,null,false,true))retained.push(row.key);
  const kept=Math.floor(8*1024*1024/retained[0].bytes);
  assert.deepEqual([...cache.keys()],retained.slice(-kept).map(k=>k.tag),'Repeated turnover retains the newest rows');
  const unchanged=batch(data,entries,active,null,display);
  for(const row of unchanged)assert.equal(row.samples,display.samples.get(row.id));
  const moved=structuredClone(data);
  moved.segments[edge].hb[1]+=.125;
  const updated=batch(moved,[edge],active,null,display)[0];
  assert.notEqual(updated.samples,before);
  assert.equal(display.samples.get(edge),before);
  assert.deepEqual(updated.samples,globalThis.frameWasm.sampleSplineEdges(moved,[{id:edge,count:0,kind:1}])[0]);
  const twin=structuredClone(moved);
  twin.segments.copy={...twin.segments[edge],id:'copy'};
  twin.segments.copy.ha[1]+=1;
  const pair=batch(twin,[edge,'copy'],active,null,display);
  assert.equal(pair[0].samples,pair[1].samples,'Identical controls in one packet share an immutable result');
  // An angular chord cuts this triangular hole. The arch itself clears it.
  const d=K.createSplineData({angle:45});
  const ring=vertices=>{
    const q=K.addSplineSequence(d,true),ids=vertices.map(p=>K.addSplineVertex(d,p));
    ids.forEach((v,i)=>K.addSplineSegment(d,q,v,ids[(i+1)%ids.length],[0,0,0],[0,0,0]));
    return d.sequences.at(-1).segments.map(edge=>({edge,reversed:false}));
  };
  const rim=ring([[-6,0,0],[6,0,0],[6,-4,0],[-6,-4,0]]);
  const hole=ring([[0,.3,0],[-.25,-1,0],[.25,-1,0]]),id=rim[0].edge,e=d.segments[id];
  e.ha=[4,1,0];e.hb=[-4,1,0];
  const read=()=>batch(d,[id],info('patch'),null,null,false,true)[0].samples;
  scene.meshes.length=0;
  const free=read();
  assert.equal(free.length,2);
  const compiled=frameWasm.compileFastPatchTopology(d,{fills:[{planar:true,loops:[rim,hole]}]},{mode:'cad',cacheParameters:true});
  assert.ok(compiled.refinedBoundary);
  assert.equal(compiled.triangleCount,8);
  assert.deepEqual([...compiled.parameters],[.5]);
  const {aliasTasks:tasks,aliasCount,edgeMap,edgeSubdivs}=compiled;
  assert.equal(new Float32Array(tasks.buffer,tasks.byteOffset)[tasks[aliasCount*4]],.5,'GPU table retains the new knot');
  const lod={edgeSubdivs,controlStamp:1};
  scene.meshes.push({hashId:'patch',fastPatch:{mode:'cad',refinedBoundary:true,controlStamp:1,edgeMap,fullLod:2,lods:new Map([[2,lod]])}});
  assert.deepEqual(read().map(p=>p.bezierT),[0,.5,1],'A late-linked cage follows the actual cap');
  lod.controlStamp=0;
  assert.equal(read(),free,'A stale plan cannot override current controls');
}
{
  const fixture=splineGeneratorFixture(html,globalThis.frameWasm,data),test=fixture(),links=test.links();
  assert.deepEqual(links.map(r=>r.instances.map(q=>q.id)),[[],['copy','nested']]);
  for(const constrained of [false,true]){
    if(constrained)test.poseConstraints.add(test.direct.nativeHash);
    test.queries.length=0;
    const frames=test.batch(links);
    assert.deepEqual(test.queries,[2],'One core batch for a direct and a nested path');
    assert.deepEqual(frames,links.map(test.single));
  }
  const pose=test.pose();
  test.top.local[12]*=-1;
  assert.equal(test.pose(),pose,'Shared ancestry remains outside the relative frame');
  test.nested.pivot[12]+=.5;
  assert.notEqual(test.pose(),pose,'The next read uses the current nested pivot');
  const ok=await test.run();
  assert.ok(ok.published&&!ok.dirty&&ok.signature);
  assert.ok(test.queries.length&&test.queries.every(count=>count===2));
  const unchanged=await test.run();
  assert.equal(unchanged.result,ok.result);
  assert.equal(unchanged.published,false);
  const move=test=>Object.values(test.source.splineData.vertices)[0][0]=-0;
  for(const [when,change] of [
    ['second',t=>t.direct.splineData=structuredClone(t.direct.splineData)],
    ['worker',move],['worker',t=>t.nested.pivot[12]+=.125],
    ['worker',t=>t.nodes[t.nodes.indexOf(t.direct)]={...t.direct}],
    ['worker',t=>t.copy.params.object='source'],['worker',t=>t.direct.parent=null],
    ['upload',move],['upload',t=>t.direct.local[4]+=.01]
  ]){
    const t=fixture(),first=await t.run({[when]:()=>change(t)});
    assert.ok(!first.result&&!first.published&&first.dirty&&!first.signature,'Rejected stale '+when+' output');
    if(t.direct.parent===null)t.direct.parent='owner';
    const retry=await t.run();
    assert.ok(retry.published&&!retry.dirty&&retry.signature,'The fresh evaluation publishes after '+when);
  }
}
{
  const core=globalThis.frameWasm,test=splinePublicationFixture(html,core);
  const resolved=K.buildSplineSurface.resolve(data);
  const compile=d=>core.compileFastPatchTopology(d,resolved,{mode:'cad',controls:true,cacheParameters:true});
  const edit=(d,i)=>{const moved=structuredClone(d);moved.segments[entries[0]].hb[0]+=i;return moved;};
  const initial={};
  assert.equal(await test.install(data,compile(data),initial),true);
  assert.equal(test.records.length,0);
  await test.bind(data,initial);
  const original=test.display().data;
  for(let i=1;i<=3;i++){
    const moved=edit(data,i),plan={},prior=test.display(),before=test.records.length;
    assert.equal(await test.install(moved,compile(moved),plan),true);
    assert.equal(test.records.length,before+1,'Exactly one wire bind per new surface');
    const display=plan.published,last=test.records.at(-1);
    assert.equal(display,test.display());
    assert.equal(last.mesh,test.scene.meshes[0]);
    assert.equal(last.data,moved);
    assert.equal(last.display,display);
    assert.equal(last.table,null);
    assert.equal(last.mesh.wireHighlightTable,null);
    assert.equal(last.mesh.wireDisplayVersion,display.wireVersion||0);
    if(i>1)assert.equal(display,prior,'Matching controls retain the display allocation');
    const sample=display.samples.get(entries[0]);
    assert.deepEqual(sample,core.sampleSplineEdges(moved,[{id:entries[0],kind:1,count:0}])[0]);
    await test.bind(moved,plan);
    assert.equal(test.records.length,before+1,'Rebinding the current display is a no-op');
  }
  const previous=test.display(),mesh=test.scene.meshes[0],rejected=edit(data,10);
  assert.equal(await test.install(rejected,compile(rejected),{},verify=>!verify),false);
  assert.equal(test.display(),previous);
  assert.equal(test.scene.meshes[0],mesh);
  assert.equal(test.records.length,4);
  assert.notEqual(test.display().data,original);
}
// Layout validation must also work when the author mutates one cage in
// place. An isolated point has no segment to carry its dirty flag.
{
  const test=splinePublicationFixture(html,globalThis.frameWasm),d=structuredClone(data);
  d.vertices.isolated=[2,3,4];d.freeHandles={isolated:{out:[1,2,3]}};
  await test.bind(d);await test.bind(d);
  let display=test.display();
  const updated=async()=>{
    const prior=display;
    await test.bind(d);
    display=test.display();
    assert.notEqual(display,prior);
  };
  display.projected={segments:new Map(),controls:new Map([['isolated',{}],['free:isolated:out',{}]])};
  d.vertices.isolated[0]=-17;
  const samples=display.samples.get(entries[0]),version=display.wireVersion;
  await test.bind(d);
  assert.equal(test.display(),display);
  assert.equal(display.samples.get(entries[0]),samples);
  assert.equal(display.wireVersion,version);
  assert.equal(display.projected.controls.size,0);
  assert.equal(display.controlValues[display.vertexOffsets.get('isolated')],-17);
  assert.equal(display.handleValues[display.freeOffsets.get('isolated:out')+3],Math.fround(-17+test.handleScale));
  const edge=d.segments[entries[0]];
  [edge.a,edge.b]=[edge.b,edge.a];
  await updated();
  edge.ha.fill(0);
  await updated();
  d.segments=Object.fromEntries(Object.entries(d.segments).reverse());
  await updated();
  d.vertices=Object.fromEntries(Object.entries(d.vertices).reverse());
  await updated();
  assert.equal(display.controlKeys[0],'isolated');
  d.freeHandles.isolated.out[1]=9;
  await updated();
  assert.equal(display.handleValues[display.freeOffsets.get('isolated:out')+4],Math.fround(3+9*test.handleScale));
}
// A CAD edit uploads the exact knots already used by its live display.
{
  const core=globalThis.frameWasm,id=entries[0],count=11;
  const [display]=core.sampleSplineEdges(data,[{id,count,kind:1}]),calls=[],writes=[];
  const refresh=Function('FrameWasmCore',extractFunction(html,'cadRefreshKnots')+';return cadRefreshKnots;')({
    fastPatchKnots(...args){calls.push(args.slice(3,5));return core.fastPatchKnots(...args);}
  });
  const gpu={device:{queue:{writeBuffer:(_,start,row)=>writes.push([start,Array.from(row)])}}};
  const fp={data,cageVertIds:ids,cageEdgeIds:[id]},edges=Uint32Array.of(0);
  const lod={edgeSubdivs:Uint32Array.of(count),edgeVertOffset:Uint32Array.of(ids.length),aliasCount:8,
    parameters:new Float64Array(count-1),knotCount:count-1};
  refresh(gpu,fp,lod,{edges,samples:new Map([[id,display]])});
  assert.deepEqual(calls,[]);
  const knots=display.slice(1,-1).map(p=>p.t);
  assert.deepEqual(Array.from(lod.parameters),Array.from(knots));
  assert.deepEqual(writes[0],[8*16+8,Array.from(Float32Array.from(knots))]);
  refresh(gpu,fp,lod,{edges});
  assert.deepEqual(calls,[[0,1]]);
  assert.deepEqual(writes[1],writes[0],'The controls-only path emits exactly the same GPU rows');
  const controls={...fp,cageEdgeIds:entries};
  const counts=[5,3,4,9],offsets=[4,8,10,13],start=8*16+4*8;
  const table={...lod,edgeSubdivs:counts,edgeVertOffset:offsets,knotCount:17,parameters:new Float64Array(17).fill(-1)};
  const requests=entries.map((id,i)=>({id,count:counts[i],kind:1}));
  const values=core.sampleSplineEdges(data,requests);
  const interior=values=>values.slice(1,-1).map(p=>p.t),single=values=>Array.from(Float32Array.from(values));
  const joined=values.slice(0,2).flatMap(interior),tail=interior(values[3]);
  const sparse=Uint32Array.of(0,1,3);
  calls.length=writes.length=0;
  refresh(gpu,controls,table,{edges:sparse,samples:new Map([[entries[3],values[3]]])});
  assert.deepEqual(calls,[[0,2]]);
  assert.deepEqual(writes,[[start,single(joined)],[start+36,single(tail)]]);
  assert.deepEqual([...table.parameters],[...joined,-1,-1,-1,...tail]);
  const flat=structuredClone(data);
  const packed={...controls,flatControls:true,cageVerts:new Float32Array(16),cageEdges:new Float32Array(32),
    edgeEndpoints:Uint32Array.of(0,1,1,2,2,3,3,0)};
  ids.forEach((v,i)=>packed.cageVerts.set(flat.vertices[v]=flat.vertices[v].map((x,k)=>Math.fround(x+i*(k+1)*.033)),4*i));
  entries.forEach((id,i)=>{
    const e=flat.segments[id];
    packed.cageEdges.set(e.ha=e.ha.map(Math.fround),8*i);
    packed.cageEdges.set(e.hb=e.hb.map(Math.fround),8*i+4);
  });
  const expected=core.sampleSplineEdges(flat,requests).flatMap(interior);
  for(const parameters of [null,new Float64Array(17)]){
    calls.length=writes.length=0;
    refresh(gpu,packed,{...table,parameters},null);
    assert.deepEqual(calls,[[0,4]]);
    assert.deepEqual(writes,[[start,single(expected)]]);
    if(parameters)assert.deepEqual([...parameters],expected);
  }
}
const samples=new Map(entries.map(id=>[id,K.sampleSplineSegment(data,id)]));
const before=structuredClone(samples);
const cold=K.buildSplineSurface(data),reused=K.buildSplineSurface(data,{sampleSegment:id=>samples.get(id)});
assert.equal(cold.report.patchCells,1);
assert.deepEqual(reused.positions,cold.positions);
assert.deepEqual(reused.indices,cold.indices);
assert.deepEqual(reused.report.meshValidation,cold.report.meshValidation);
assert.deepEqual(samples,before,'preparation does not mutate borrowed sample data');
console.log('PASS: exact display signatures, live sample cache and borrowed edges');
    return finalizeCapturedScript("splineDisplaySamplesCPU", _logs);
  })();
}

// Spline open cell detection
const {openCellDetectionChecks} = (() => {
  function loadKernel(html) {
  const match = html.match(/<script id="frame-spline-kernel"[^>]*>([\s\S]*?)<\/script>/);
  assert.ok(match, 'Missing frame-spline-kernel in index.html');
  return Function('return (' + match[1] + ')')()();
}

function makeCage(K, points, edges) {
  const data = K.createSplineData({angle: 10});
  const vids = points.map(p => K.addSplineVertex(data, p));
  const sids = [];
  for (const spec of edges) {
    const [a, b, ha = [0, 0, 0], hb = [0, 0, 0]] = spec;
    const q = K.addSplineSequence(data, false);
    const sid = K.addSplineSegment(data, q, vids[a], vids[b], ha, hb);
    sids.push(sid);
  }
  return {data, vids, sids};
}

// Non-planar shoe-sole trough: 12-vertex open top rim, 12-vertex bottom rim,
// 12 vertical curved ribs, and 5 underside cross-bars (2 end triangles + 4 quads + 12 side quads = 18 cells).
// Both end degree-3 vertices induce chordless 5-sided cycles over the rim.
function makeShoeSoleTrough(K) {
  const top = [
    [0.5, 19.7, 138.2], [31.5, 17.7, 129.2], [46.5, 14.7, 90.2], [41.5, 15.7, 32.2],
    [29.5, 38.7, -36.8], [31.5, 52.7, -92.8], [0.5, 54.7, -121.8], [-30.5, 52.7, -92.8],
    [-27.5, 38.7, -36.8], [-37.5, 15.7, 32.2], [-42.5, 14.7, 90.2], [-28.5, 17.7, 129.2]
  ];
  const bot = [
    [0.5, 12.7, 138.2], [31.1, 10.7, 129.2], [46.0, 7.7, 90.2], [41.0, 8.7, 32.2],
    [29.2, 34.7, -36.8], [31.1, 50.7, -92.8], [0.5, 52.7, -121.8], [-30.2, 50.7, -92.8],
    [-27.3, 34.7, -36.8], [-37.2, 8.7, 32.2], [-42.1, 7.7, 90.2], [-28.3, 10.7, 129.2]
  ];
  const pts = [...top, ...bot];
  const edges = [];
  // Top rim (indices 0..11) — curved slightly so no planar shortcut hides the spatial topology
  for (let i = 0; i < 12; i++) {
    const j = (i + 1) % 12;
    const mid = top[i].map((v, k) => (top[j][k] - v) * 0.25);
    edges.push([i, j, [mid[0], mid[1] + 0.5, mid[2]], [-mid[0], -mid[1] + 0.5, -mid[2]]]);
  }
  // Bottom rim (indices 12..23)
  for (let i = 0; i < 12; i++) {
    const j = (i + 1) % 12;
    const mid = bot[i].map((v, k) => (bot[j][k] - v) * 0.25);
    edges.push([12 + i, 12 + j, [mid[0], mid[1] - 0.3, mid[2]], [-mid[0], -mid[1] - 0.3, -mid[2]]]);
  }
  // 12 vertical ribs (24..35)
  for (let i = 0; i < 12; i++) {
    edges.push([i, 12 + i, [0.4, -2.0, 0.2], [0.2, 2.0, 0.1]]);
  }
  // 5 underside cross-bars (36..40)
  for (const [a, b] of [[13, 23], [14, 22], [15, 21], [16, 20], [17, 19]]) {
    edges.push([a, b]);
  }
  const cage = makeCage(K, pts, edges);
  return { ...cage, topRim: cage.sids.slice(0, 12), crossBars: cage.sids.slice(36) };
}

// Open 2x1x1 tunnel with a non-planar middle divider ring (cost 16) competing
// against 4 left quads (cost 16) and 4 right quads (cost 16), plus a closed left cap
// and an open 6-sided non-planar right rim.
function makeOpenTwoBayBox(K) {
  const pts = [
    // Left ring 0..3
    [0, 0, 0], [10, 0, 1], [10, 10, 0], [0, 10, 1],
    // Middle ring 4..7 (non-planar so internalPlanarPartitionsSkipped does not fire)
    [0, 0, 20], [10, 0, 22], [10, 10, 20], [0, 10, 22],
    // Right open rim 8..13 (6 vertices so right end is open!)
    [0, 0, 40], [5, -1, 41], [10, 0, 40], [10, 10, 41], [5, 11, 40], [0, 10, 41]
  ];
  const edges = [
    // Left ring
    [0, 1], [1, 2], [2, 3], [3, 0],
    // Middle ring
    [4, 5], [5, 6], [6, 7], [7, 4],
    // Left side ribs
    [0, 4], [1, 5], [2, 6], [3, 7],
    // Right open 6-rim
    [8, 9], [9, 10], [10, 11], [11, 12], [12, 13], [13, 8],
    // Right side ribs (4 ribs connecting middle 4..7 to 8, 10, 11, 13 -> 2 quads + 2 pentagons)
    [4, 8], [5, 10], [6, 11], [7, 13]
  ];
  return makeCage(K, pts, edges);
}

// Open surface with a (3,3,3) degree-3 corner whose spurious tent cycle is a 3-gon (cost 9),
// surrounded by 3 real neighbor quads (cost 16 each).
function makeTriCornerWithQuads(K) {
  // Inner 3 triangles around 0: (0,1,2), (0,2,3), (0,3,1)
  // 3 neighbor quads on (1,2), (2,3), (3,1) using distinct outer edges so outer perimeter is 9 edges (open)
  const pts2 = [
    [0, 0, 8], // 0: apex
    [10, 0, 0], [-5, 9, 1], [-5, -9, -1], // 1,2,3
    [18, 8, -4], [4, 18, -3], // 4,5 for quad on 1-2
    [-16, 14, -4], [-16, -14, -3], // 6,7 for quad on 2-3
    [4, -18, -4], [18, -8, -3] // 8,9 for quad on 3-1
  ];
  const edges = [
    [0, 1], [0, 2], [0, 3],
    [1, 2], [2, 3], [3, 1],
    [1, 4], [4, 5], [5, 2],
    [2, 6], [6, 7], [7, 3],
    [3, 8], [8, 9], [9, 1]
  ];
  return makeCage(K, pts2, edges);
}

// Open surface with a (4,3,3) corner whose spurious tent cycle is a 4-gon (cost 16),
// adjacent to a real 5-sided face (cost 25) and two real quads (cost 16).
function makeQuadTriTriCornerWithPentagon(K) {
  const pts = [
    [0, 0, 6], // 0: degree-3 apex
    [10, 0, 0], [0, 10, 1], [-10, 0, -1], [0, -10, 1], // 1,2,3,4 (Wait: apex connects to 1,2,3; 0-1-4-3 is quad, 0-1-2 tri, 0-2-3 tri)
    // Quad on (1,2): 1-5-6-2
    [16, 4, -3], [6, 16, -2],
    // Pentagon on (2,3): 2-7-8-9-3 (5-sided, cost 25 > tent cost 16!)
    [-4, 18, -3], [-14, 14, -4], [-18, 4, -3],
    // Quad on (3,4): 3-10-11-4
    [-16, -6, -3], [-6, -16, -2],
    // Quad on (4,1): 4-12-13-1
    [6, -16, -3], [16, -6, -2]
  ];
  const edges = [
    // Spokes from apex 0: (0,1), (0,2), (0,3)
    [0, 1], [0, 2], [0, 3],
    // Rim around apex: (1,2), (2,3), (3,4), (4,1) -> faces (0,1,2)[3], (0,2,3)[3], (0,3,4,1)[4], spurious tent (1,2,3,4)[4]
    [1, 2], [2, 3], [3, 4], [4, 1],
    // Neighbor quad on 1-2
    [1, 5], [5, 6], [6, 2],
    // Neighbor PENTAGON on 2-3 (cost 25 > tent cost 16!)
    [2, 7], [7, 8], [8, 9], [9, 3],
    // Neighbor quad on 3-4
    [3, 10], [10, 11], [11, 4],
    // Neighbor quad on 4-1
    [4, 12], [12, 13], [13, 1]
  ];
  return makeCage(K, pts, edges);
}

// Subdivided non-planar quad (4 triangles meeting at raised center M) surrounded by 4 neighbor quads.
// Spurious outer quad ABCD (cost 16) ties with all 4 neighbor quads (cost 16).
function makeSubdividedQuadInSheet(K) {
  const pts = [
    [0, 0, 5], // 0: center M
    [-10, -10, 0], [10, -10, 1], [10, 10, 0], [-10, 10, 1], // 1..4: A,B,C,D
    [-10, -25, -2], [10, -25, -1], // 5,6: bottom neighbor
    [25, -10, -2], [25, 10, -1], // 7,8: right neighbor
    [10, 25, -2], [-10, 25, -1], // 9,10: top neighbor
    [-25, 10, -2], [-25, -10, -1] // 11,12: left neighbor
  ];
  const edges = [
    [0, 1], [0, 2], [0, 3], [0, 4],
    [1, 2], [2, 3], [3, 4], [4, 1],
    [1, 5], [5, 6], [6, 2],
    [2, 7], [7, 8], [8, 3],
    [3, 9], [9, 10], [10, 4],
    [4, 11], [11, 12], [12, 1]
  ];
  return makeCage(K, pts, edges);
}

// Toe + single forefoot quad (no side neighbors): spurious 5-gon could swap 1-for-1 with the 3-gon
// while keeping U=0 and |F|=4, so cost C(F) must pick the 3-gon (cost 57 < 73).
function makeToePlusForefootOnly(K) {
  const pts = [
    [0, 20, 138], [31, 18, 129], [-28, 18, 129], // 0:v2, 1:v3, 2:vd
    [0, 13, 138], [31, 11, 129], [-28, 11, 129], // 3:vr, 4:vs, 5:v12
    [46, 8, 90], [-42, 8, 90] // 6:vt, 7:v11
  ];
  const edges = [
    [0, 1], [0, 2], [0, 3], [1, 4], [2, 5],
    [3, 4], [3, 5], [4, 5],
    [4, 6], [6, 7], [7, 5]
  ];
  return makeCage(K, pts, edges);
}

// Non-orientable Mobius strip of 6 cells (asymmetric collapses one rim edge on cell 0
// into a triangle with only 1 rim edge so dropping it minimizes unused edges uniquely).
function makeMobiusStrip(K, asymmetric = true) {
  const n = 6, R = 40, w = 10, pts = [];
  for (let i = 0; i < n; i++) {
    const a = 2 * Math.PI * i / n, half = a / 2;
    const ca = Math.cos(a), sa = Math.sin(a), ch = Math.cos(half), sh = Math.sin(half);
    pts.push([(R + w * ch) * ca, (R + w * ch) * sa, w * sh]);
    pts.push([(R - w * ch) * ca, (R - w * ch) * sa, -w * sh]);
  }
  const edges = [];
  if (asymmetric) {
    // Merge vertex 2 into vertex 0 (collapsing one rim edge of cell 0 into a triangle)
    const mapV = v => v === 2 ? 0 : v;
    const seen = new Set();
    const addEdge = (a, b) => {
      a = mapV(a); b = mapV(b);
      if (a === b) return;
      const key = Math.min(a, b) + ':' + Math.max(a, b);
      if (!seen.has(key)) { seen.add(key); edges.push([a, b]); }
    };
    for (let i = 0; i < n; i++) addEdge(2 * i, 2 * i + 1);
    for (let i = 0; i < n; i++) {
      const j = (i + 1) % n;
      const a0 = 2 * i, a1 = 2 * i + 1;
      const b0 = j === 0 ? 1 : 2 * j, b1 = j === 0 ? 0 : 2 * j + 1;
      addEdge(a0, b0); addEdge(a1, b1);
    }
    return makeCage(K, pts, edges);
  }
  for (let i = 0; i < n; i++) edges.push([2 * i, 2 * i + 1]);
  for (let i = 0; i < n; i++) {
    const j = (i + 1) % n;
    const a0 = 2 * i, a1 = 2 * i + 1;
    const b0 = j === 0 ? 1 : 2 * j, b1 = j === 0 ? 0 : 2 * j + 1; // half-twist on closing seam!
    edges.push([a0, b0], [a1, b1]);
  }
  return makeCage(K, pts, edges);
}

// Symmetric Y-fin: 3 identical quads sharing one spine edge (non-manifold 3-way junction).
function makeSymmetricYFin(K) {
  const pts = [
    [0, 0, 0], [0, 0, 20],
    [20, 0, 0], [20, 0, 20],
    [-10, 17, 0], [-10, 17, 20],
    [-10, -17, 0], [-10, -17, 20]
  ];
  const edges = [
    [0, 1],
    [0, 2], [2, 3], [3, 1],
    [0, 4], [4, 5], [5, 1],
    [0, 6], [6, 7], [7, 1]
  ];
  return makeCage(K, pts, edges);
}

// Closed 2x1x1 double cube (10 outer faces + 1 internal divider wall).
function makeClosedDoubleCube(K, offsetX = 200) {
  const pts = [];
  for (const z of [0, 20, 40]) {
    for (const [x, y] of [[0, 0], [20, 0], [20, 20], [0, 20]]) {
      pts.push([offsetX + x, y, z]);
    }
  }
  const edges = [];
  for (let ring = 0; ring < 3; ring++) {
    const b = ring * 4;
    for (let i = 0; i < 4; i++) edges.push([b + i, b + (i + 1) % 4]);
  }
  for (let ring = 0; ring < 2; ring++) {
    const b = ring * 4;
    for (let i = 0; i < 4; i++) edges.push([b + i, b + 4 + i]);
  }
  return makeCage(K, pts, edges);
}

// Large 40-section open shoe-like trough (80+ cells, 2 end conflict clusters) for latency scaling check.
function makeLongOpenTrough(K, sections = 40) {
  const nRing = 2 * sections + 2;
  const pts = [];
  // Top ring 0..nRing-1, bottom ring nRing..2*nRing-1
  for (let layer = 0; layer < 2; layer++) {
    const yOff = layer ? 0 : 8;
    for (let i = 0; i < nRing; i++) {
      let x, z;
      if (i === 0) { x = 0; z = 0; }
      else if (i <= sections) { x = 20; z = i * 10; }
      else if (i === sections + 1) { x = 0; z = (sections + 1) * 10; }
      else { x = -20; z = (nRing - i) * 10; }
      const wave = 3 * Math.sin(z * 0.05) + 0.5 * Math.cos(x * 0.1);
      pts.push([x * (layer ? 0.98 : 1), yOff + wave, z]);
    }
  }
  const edges = [];
  for (let layer = 0; layer < 2; layer++) {
    const base = layer * nRing;
    for (let i = 0; i < nRing; i++) {
      const a = base + i, b = base + (i + 1) % nRing;
      edges.push([a, b, [0, 0.2, 0], [0, -0.2, 0]]);
    }
  }
  for (let i = 0; i < nRing; i++) edges.push([i, nRing + i]);
  for (let k = 1; k <= sections; k++) edges.push([nRing + k, nRing + (nRing - k)]);
  return makeCage(K, pts, edges);
}

async function openCellDetectionChecks() {
  globalThis.frameWasm = await loadActualBrowserFrameWasmCore();
  const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  const K = loadKernel(html);
  const checks = [], timings = [];
  const check = (name, fn) => {
    const t0 = performance.now();
    fn();
    const ms = performance.now() - t0;
    checks.push({name, pass: true, ms: Number(ms.toFixed(2))});
    timings.push({name, ms});
  };

  check('Shoe-sole open trough fills all 18 exterior + underside cells without spurious 5-gons', () => {
    const {data, topRim, crossBars} = makeShoeSoleTrough(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.status, 'surface-open');
    assert.equal(res.sourceClosed, false);
    assert.equal(res.fills.length, 18);
    assert.deepEqual(res.boundaryEdges.slice().sort(), topRim.slice().sort());
    assert.deepEqual(res.unusedEdges, []);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    assert.equal(res.diagnostics.pinchedVertices, 0);
    assert.equal(res.diagnostics.vertexManifold, true);
    assert.ok(res.diagnostics.searchNodes <= 32, 'searchNodes=' + res.diagnostics.searchNodes);
    const surf = K.buildSplineSurface(data);
    assert.equal(surf.cells.length, 18);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
    assert.equal(surf.report.meshValidation.degenerate, 0);

    // Toggle Border on one forefoot underside quad removes only that cell (17 remain)
    const forefoot = res.fills.find(f => f.sides === 4 && f.loops[0].some(r => r.edge === crossBars[0]));
    assert.ok(forefoot, 'Forefoot quad should be resolved');
    for (const ref of forefoot.loops[0]) data.segments[ref.edge].boundary = true;
    const bordered = K.buildSplineSurface.resolve(data);
    assert.equal(bordered.fills.length, 17);
    assert.equal(bordered.discarded.length, 1);
  });

  check('Open 2x1x1 box excludes non-planar internal divider wall and keeps all 9 outer faces', () => {
    const {data} = makeOpenTwoBayBox(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 9);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.boundaryEdges.length, 6);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(data);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
  });

  check('Open (3,3,3) corner keeps all 3 triangles + 3 quads despite cheaper spurious 3-gon tent', () => {
    const {data} = makeTriCornerWithQuads(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 6);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(data);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
  });

  check('Open (4,3,3) corner keeps real adjacent 5-gon despite cheaper spurious 4-gon tent', () => {
    const {data} = makeQuadTriTriCornerWithPentagon(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 7);
    assert.ok(res.fills.some(f => f.sides === 5), 'Real 5-gon must survive');
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(data);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
  });

  check('Subdivided quad inside open sheet keeps 4 triangles + 4 neighbor quads and rejects spanning quad', () => {
    const {data} = makeSubdividedQuadInSheet(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 8);
    assert.equal(res.fills.filter(f => f.sides === 3).length, 4);
    assert.equal(res.fills.filter(f => f.sides === 4).length, 4);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.diagnostics.ambiguousSelection, false);
  });

  check('Toe plus lone forefoot quad prefers the 3-gon over a 1-for-1 spurious 5-gon swap', () => {
    const {data} = makeToePlusForefootOnly(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 4);
    assert.deepEqual(res.fills.map(f => f.sides).sort((a, b) => a - b), [3, 4, 4, 4]);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.diagnostics.ambiguousSelection, false);
  });

  check('Mixed disconnected cage solves closed 2x1x1 cube and open shoe-sole trough independently', () => {
    const sole = makeShoeSoleTrough(K).data;
    const box = makeClosedDoubleCube(K, 200).data;
    const merged = K.merge([sole, box]);
    const res = K.buildSplineSurface.resolve(merged);
    assert.equal(res.sourceClosed, false);
    assert.equal(res.fills.length, 18 + 10);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.boundaryEdges.length, 12);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(merged);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
  });

  check('Symmetric Y-fin reports ambiguity cleanly and never emits non-manifold edges', () => {
    const {data} = makeSymmetricYFin(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.diagnostics.ambiguousSelection, true);
    assert.equal(res.fills.length, 0);
    assert.equal(res.diagnostics.ignoredAmbiguousCells, 2);
  });

  check('Non-orientable Mobius strip breaks the twist into a conforming orientable open strip', () => {
    const {data: asym} = makeMobiusStrip(K, true);
    const res = K.buildSplineSurface.resolve(asym);
    assert.equal(res.fills.length, 5);
    assert.ok(res.fills.every(f => f.sides === 4), 'Drops the 1-rim-edge triangle to break the Mobius twist with minimal unused edges');
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(asym);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);

    const {data: sym} = makeMobiusStrip(K, false);
    const symRes = K.buildSplineSurface.resolve(sym);
    assert.equal(symRes.diagnostics.ambiguousSelection, true);
    assert.equal(symRes.fills.length, 0);
  });

  check('40-section open trough (~123 cells, 2 conflict clusters) resolves fast within budget', () => {
    const {data} = makeLongOpenTrough(K, 40);
    const t0 = performance.now();
    const res = K.buildSplineSurface.resolve(data);
    const ms = performance.now() - t0;
    assert.equal(res.fills.length, 82 + 41); // 82 side quads + 2 end tris + 39 middle quads = 123
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.boundaryEdges.length, 82);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    assert.ok(res.diagnostics.searchNodes <= 32, 'searchNodes=' + res.diagnostics.searchNodes);
    assert.ok(ms < 250, '40-section trough resolve took ' + ms.toFixed(1) + ' ms');
  });

  return {pass: true, checks, timings};
}
  return {openCellDetectionChecks};
})();
export {openCellDetectionChecks};

// Native formula cases live in surface_coverage.cpp. Check the real WASM
// surface adapter and the cost of rebuilding a four-cell drag here.
export async function splinePatchSurfaceFormulaChecks() {
  const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  const K = Function('return ('+extractScript(html,'frame-spline-kernel')+')')()();
  K.attachWasm(await loadActualBrowserFrameWasmCore());
  const R=50, h=R*.5522847498307936;
  const eq=[[R,0,0],[0,0,R],[-R,0,0],[0,0,-R]];
  const topPole=[0,-26.457,0], botPole=[0,-R,0];
  const sd = K.createSplineData({angle: 10});
  const vid = [eq[0],eq[1],eq[2],eq[3],topPole,botPole].map(p => K.addSplineVertex(sd, p));
  const q0 = K.addSplineSequence(sd);
  const addE = (a, b, ha, hb) => K.addSplineSegment(sd, q0, vid[a], vid[b], ha, hb);
  addE(0,1,[0,0,h],[h,0,0]); addE(1,2,[-h,0,0],[0,0,h]); addE(2,3,[0,0,-h],[-h,0,0]); addE(3,0,[h,0,0],[0,0,-h]);
  addE(0,4,[0,h,0],[h,0,0]); addE(1,4,[0,h,0],[0,0,h]); addE(2,4,[0,h,0],[-h,0,0]); addE(3,4,[0,h,0],[0,0,-h]);
  addE(0,5,[0,-h,0],[h,0,0]); addE(1,5,[0,-h,0],[0,0,h]); addE(2,5,[0,-h,0],[-h,0,0]); addE(3,5,[0,-h,0],[0,0,-h]);
  const res = K.buildSplineSurface.resolve(sd);
  assert.equal(res.fills.length,8);
  const full=K.buildSplineSurface(sd,{cells:res,angle:10});
  assert.equal(full.report.meshValidation.boundaryEdges,0);
  assert.equal(full.report.meshValidation.nonManifoldEdges,0);
  assert.equal(full.report.meshValidation.windingErrors,0);
  const sMap = new Map(Object.keys(sd.segments).map(id => [id, K.sampleSplineSegment(sd, id)]));
  const cells={status:'surface-open',fills:res.fills.slice(0,4)};
  const rebuild=()=>K.buildSplineSurface(sd,{angle:10,cells,sampleSegment:id=>sMap.get(id)});
  const expected=K.buildSplineSurface(sd,{angle:10,cells}),built=rebuild();
  assert.deepEqual(built.positions,expected.positions);
  assert.deepEqual(built.indices,expected.indices);
  for(let w=0;w<5;w++)rebuild();
  const tDrag0=performance.now();
  for(let r=0;r<5;r++)rebuild();
  const drag4CellsMs = (performance.now() - tDrag0) / 5;
  assert.ok(drag4CellsMs < 25, `4-cell inverted sphere rebuild too slow: ${drag4CellsMs.toFixed(1)} ms`);
  return {pass:true,checks:[{name:'Inverted-pole sphere ring and four-cell rebuild',pass:true,drag4CellsMs}]};
}

// Text presets
const {textPresetChecks} = await (async (H) => {
  async function textPresetChecks(){
 const checks=[],timings=[],check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 try{
  globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),reference=JSON.parse(await readFile(new URL('scenes/text-packed-reference.json',import.meta.url),'utf8')),kernel=html.match(/<script id="frame-spline-kernel" type="text\/plain">([\s\S]*?)<\/script>/)[1],K=Function('return ('+kernel+')')()();
  K.attachWasm(globalThis.frameWasm);
  check('Redundant embedded font blob and JS text decoder are removed from index.html',!html.includes('id="frame-spline-font"')&&!html.includes('function decodeTextFont(')&&!html.includes('function cachedText(')&&!html.includes('function loadFont('));
  // Independently generated packed controls and an exact cross-host byte reference.
  const header=await readFile(new URL('../native/src/geometry/frame_font_data.hpp',import.meta.url),'utf8');
  const packed=Buffer.from(header.split(' kData[')[1].split('{')[1].split('};')[0].match(/\d+/g).map(Number));
  check('Text pack matches the Python reference',createHash('sha256').update(packed).digest('hex')===reference.fontSHA256);
  const needs=values=>globalThis.frameWasm.splineFontNeeded(values);
  check('Base characters and unsupported code points need no external data',!needs(['A', 'Й', 'α', '\u{323af}']));
  check('Supplementary code points survive UTF-8 batch seams',needs(['a'.repeat(16381),'\u{2000b}'])&&needs('x'.repeat(16383)+'文'));
  const controlBytes=globalThis.frameWasm.splineFontControlBytes();
  check('All 812 character splines in frame-core.wasm match the native packed controls',createHash('sha256').update(controlBytes).digest('hex')==='5740a76b1e60d7fbe962251db1b619a4ce28072397cfb94379cd4d74e9e6ac99');
  const splines=Object.create(null);
  {
    const dv=new DataView(controlBytes.buffer,controlBytes.byteOffset,controlBytes.byteLength);
    let o=0;
    while(o<controlBytes.byteLength){
      const cp=dv.getUint32(o,true);o+=4;
      const advance=dv.getFloat64(o,true);o+=8;
      const cCount=dv.getUint32(o,true);o+=4;
      const contours=[];
      for(let ci=0;ci<cCount;ci++){
        const eCount=dv.getUint32(o,true);o+=4;
        const contour=[];
        for(let ei=0;ei<eCount;ei++){
          const point=[dv.getFloat64(o,true),dv.getFloat64(o+8,true),dv.getFloat64(o+16,true)];o+=24;
          const ha=[dv.getFloat64(o,true),dv.getFloat64(o+8,true),dv.getFloat64(o+16,true)];o+=24;
          const hb=[dv.getFloat64(o,true),dv.getFloat64(o+8,true),dv.getFloat64(o+16,true)];o+=24;
          const soft=controlBytes[o++]!==0;
          contour.push({point,ha,hb,soft});
        }
        contours.push(contour);
      }
      splines[String.fromCodePoint(cp)]={advance,contours};
    }
  }
  check('WASM embedded spline font contains all 812 glyphs',Object.keys(splines).length===812);
  for(const c of 'LП'){
    const {advance,contours}=splines[c],points=contours.flat().map(e=>e.point);
    check('Shared baseline and left bearing of '+c,
      Math.abs(Math.min(...points.map(p=>p[1]))+49.3)<1e-12 &&
      Math.abs(Math.min(...points.map(p=>p[0]))+advance/2-13.5)<1e-12);
  }
  const cubicBounds=data=>{let minX=Infinity,minY=Infinity;for(const e of Object.values(data.segments)){const cp=K.segmentPoints(data,e.id);for(let k=0;k<2;k++){const[a,b,c,d]=cp.map(p=>p[k]),A=-a+3*b-3*c+d,B=2*(a-2*b+c),C=b-a,ts=[0,1];if(Math.abs(A)<1e-15){if(Math.abs(B)>1e-15)ts.push(-C/B);}else{const D=B*B-4*A*C;if(D>=0)ts.push((-B-Math.sqrt(D))/(2*A),(-B+Math.sqrt(D))/(2*A));}for(const t of ts)if(t>=0&&t<=1){const v=K.cubicPoint(cp,t)[k];if(k===0)minX=Math.min(minX,v);else minY=Math.min(minY,v);}}}return[minX,minY];};
  const digest=(data,shift=[0,0])=>createHash('sha256').update(JSON.stringify(Object.values(data.segments).map(e=>[K.segmentPoints(data,e.id).map(p=>[p[0]+shift[0],p[1]+shift[1],p[2]].map(v=>Math.round(v*1e7)/1e7)),!!e.soft]))).digest('hex'),at=performance.now();
  const rawShift=char=>{const g=splines[char];if(!g?.contours?.length)return[0,0];let minX=Infinity,minY=Infinity;for(const c of g.contours){const m=c.length;for(let i=0;i<m;i++){const a=c[i],b=c[(i+1)%m],cp=[[a.point[0],a.point[1],0],[a.point[0]+a.ha[0],a.point[1]+a.ha[1],0],[b.point[0]+a.hb[0],b.point[1]+a.hb[1],0],[b.point[0],b.point[1],0]];for(let k=0;k<2;k++){const[p0,p1,p2,p3]=cp.map(p=>p[k]),A=-p0+3*p1-3*p2+p3,B=2*(p0-2*p1+p2),C=p1-p0,ts=[0,1];if(Math.abs(A)<1e-15){if(Math.abs(B)>1e-15)ts.push(-C/B);}else{const D=B*B-4*A*C;if(D>=0)ts.push((-B-Math.sqrt(D))/(2*A),(-B+Math.sqrt(D))/(2*A));}for(const t of ts)if(t>=0&&t<=1){const u=1-t,v=u*u*u*p0+3*u*u*t*p1+3*u*t*t*p2+t*t*t*p3;if(k===0)minX=Math.min(minX,v);else minY=Math.min(minY,v);}}}}return Number.isFinite(minX)?[minX,minY]:[0,0];};
  for(const [char,expected]of Object.entries(reference.glyphs)){const data=frameWasm.splinePrimitive('text',{text:char},true).data,sh=rawShift(char),b=Object.keys(data.segments).length?cubicBounds(data):[0,0];check('Packed cubic geometry for '+JSON.stringify(char),Object.keys(data.segments).length===expected.segments&&digest(data,sh)===expected.digest&&Math.abs(b[0])<1e-6&&Math.abs(b[1])<1e-6,{b,sh});}
  timings.push({name:'All 812 native spline presets, first use',ms:performance.now()-at,limit:10000});check('Complete font preset generation budget',timings.at(-1).ms<10000);
  for(const {text,curves}of reference.layouts){const data=frameWasm.splinePrimitive('text',{text},true).data,actual=Object.values(data.segments).map(e=>({points:K.segmentPoints(data,e.id),soft:!!e.soft})),b=actual.length?cubicBounds(data):[0,0];let dx=0,dy=0;if(curves.length&&actual.length){dx=curves[0].points[0][0]-actual[0].points[0][0];dy=curves[0].points[0][1]-actual[0].points[0][1];}let error=0;for(let i=0;i<Math.min(curves.length,actual.length);i++)for(let j=0;j<4;j++){error=Math.max(error,Math.abs(actual[i].points[j][0]+dx-curves[i].points[j][0]),Math.abs(actual[i].points[j][1]+dy-curves[i].points[j][1]),Math.abs(actual[i].points[j][2]-curves[i].points[j][2]));}check('Packed multiline layout '+JSON.stringify(text),actual.length===curves.length&&error<1e-7&&Math.abs(b[0])<1e-6&&Math.abs(b[1])<1e-6&&actual.every((e,i)=>e.soft===curves[i].soft),{error,b,segments:actual.length});}
  const text='Frame O8B 0123456789 '.repeat(128),start=performance.now(),data=frameWasm.splinePrimitive('text',{text},true).data,ms=performance.now()-start;timings.push({name:'2688-character prebuilt native Text spline',ms,limit:250});check('Large warm Text completes within 250 ms',ms<250&&Object.keys(data.segments).length>10000,{ms,segments:Object.keys(data.segments).length});
  // Mutation of a copied glyph must not alter its preset or other occurrences.
  const first=frameWasm.splinePrimitive('text',{text:'OO'},true).data,id=Object.keys(first.segments)[0];first.segments[id].ha[0]+=1;first.vertices[first.segments[id].a][0]+=2;const fresh=frameWasm.splinePrimitive('text',{text:'O'},true).data;check('Preset copies own their controls and handles',digest(fresh,rawShift('O'))===reference.glyphs.O.digest);
  return{pass:true,checks,timings};
 }catch(e){return{pass:false,checks,timings,error:e.stack};}
}
  return {textPresetChecks};
})(FrameHash);
export {textPresetChecks};

export const splineSurfacesCpuStages = [
  {id: "splinePlanarContracts", run: splinePlanarContractChecks},
  {id: "splineDisplaySamplesCPU", run: splineDisplaySamplesCPUChecks},
  {id: "splineOpenCellDetection", run: openCellDetectionChecks},
  {id: "splinePatchSurfaceFormula", run: splinePatchSurfaceFormulaChecks},
  {id: "textPresets", run: textPresetChecks},
];

export const splineSurfacesCpuChecks = (options = {}) => runCPUSuite("spline-surfaces-cpu", splineSurfacesCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("spline-surfaces-cpu", splineSurfacesCpuStages, {cli: true, reportFile: "spline-surfaces-cpu.json"}));
}
