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
function shapeCodec(html){
 const definitions={spline:['Spline','',{'angle approximation':10}]},defaults=fields=>({...fields});
 return Function('defaults','definitions',section(html,'function frameCellLoops(','// The cubic kernel')+';return createFrameSplineCodec(["spline"]);')(defaults,definitions);
}
function historyRuntime(html,data,initialKeys=null){
 // Execute the native transaction/snapshot/Undo/Redo functions. Only renderer,
 // materials, plugin hooks and unrelated authoring services are test doubles.
 const noop=()=>{},author={root:()=>({}),reset:noop,changed:noop,history:a=>a,restoreNodes:a=>a,reserveNodes:()=>noop,setRoot:noop,preflightHistory:noop};
 const sess=globalThis.frameWasm.editorSessionCreate();
 globalThis.frameWasm.editorSessionHistory(sess,0,{totalLimit:1024*1024*1024,uiLimit:256*1024*1024,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
 const frameHostLeases=new Map();
 const frameApplySessionEvictions=ids=>{for(const id of ids||[])frameHostLeases.delete(id);};
 const FrameWasmCore={isReady:()=>true,editorSession:()=>sess,editorSessionHistory:(h,op,opts)=>globalThis.frameWasm.editorSessionHistory(h,op,opts)};
 const frameSessionHistory=(op,opts)=>{const r=globalThis.frameWasm.editorSessionHistory(sess,op,opts);frameApplySessionEvictions(r.evicted);return r;};
 const c={nodes:[{id:'source',nativeHash:'source-hash',type:'spline',params:{},tags:[],splineData:data}],
  window:{},FrameWasmCore,frameWasm:FrameWasmCore,frameLastHistorySerial:0,FrameHash,frameValueKey:FrameHash.values.key,framePruneRemovedMaterials:noop,framePruneTextureCards:noop,FrameAuthorData:author,FrameMorph:{historyState:()=>null,restoreEditor:noop},FramePluginRecords:{bytes:()=>0,collect:noop,replacer:(_k,v)=>v,reviver:(_k,v)=>v},
  timelineFrame:0,timelineTotal:100,selected:new Set(),focusId:null,selectedTag:null,selectedTags:new Set(),activeMaterial:0,selectedMaterials:new Set(),materials:[],frameChangedMaterials:new Set(),
  frameSerializeChannels:()=>[],frameRestoreChannels:noop,frameChannelSelection:[],frameChannels:new Map(),frameTarget:()=>null,frameIsPLAPath:()=>false,frameGetTrack:()=>null,
  textureImages:new Map(),materialThumbnails:new Map(),renderMaterials:noop,render:noop,syncMaterial:noop,frameEvaluateAnimation:noop,frameRefreshAnimationUI:noop,
  FramePlugins:{dispatch:noop},frameSyncMaterials:noop,frameSelectEngineObjects:noop,$:()=>({dataset:{elementMode:'vertex'}}),
  frameHostLeases,frameApplySessionEvictions,syncHostReservations:noop,frameBatchContext:null,frameHistoryPins:new Set(),frameHistoryBudget:{bytes:1024*1024*1024,uiBytes:256*1024*1024,uiSlot:192},
  frameRetainedUiBytes:()=>{let n=0;for(const l of frameHostLeases.values())if(l.kind===1)n+=l.uiBytes||0;return n;},
  frameSessionHistory,frameTrimHistory:noop,fileOperationError:e=>{throw e;}};
 if(initialKeys){
  const methods=section(html,'    historyComponents(','    selectedControls,');
  c.window.FrameSpline=Function('keys','frameNodeByHash',`
    let edit={hash:'source-hash',selection:new Set(keys)};
    const edits=new Map([[edit.hash,edit]]);
    function refresh(){if(edit)edits.set(edit.hash,edit);}
    return { ${methods}
      request(){},selected:()=>[...(edit?.selection||[])],
      clear(removed){edit.selection.clear();if(removed){edits.clear();edit=null;}}
    };`)(initialKeys,hash=>c.nodes.find(n=>n.nativeHash===hash));
 }
 vm.createContext(c);vm.runInContext(extractFunction(html,'setMaterialRows')+'\n'+section(html,'function snapshot(){','function descendants(')+';globalThis.testHistory={commit,undo:()=>frameReplayUiOnly(true),redo:()=>frameReplayUiOnly(false),data:()=>nodes[0].splineData,stacks:()=>{const s=frameSessionHistory(2);return [s.undoDepth,s.redoDepth];}};',c);
 return Object.assign(c.testHistory,{spline:c.window.FrameSpline});
}
function splitFixture(K,curved=true){
 const data=K.createSplineData(),sequence=K.addSplineSequence(data),a=K.addSplineVertex(data,[0,0,0]),b=K.addSplineVertex(data,[10,0,0]);
 const edge=K.addSplineSegment(data,sequence,a,b,curved?[3,2,1]:[0,0,0],curved?[-3,2,-1]:[0,0,0]);return {data,edge};
}
function hitRuntime(html,K,data,mode){
 const owner={id:'source',nativeHash:'source-hash',type:'spline'},display={hash:owner.nativeHash,data,selection:new Set(),incident:new Map(),samples:new Map(Object.keys(data.segments).map(id=>[id,K.sampleSplineSegment(data,id)])),freeOffsets:new Map()};
 const c={scene:{},splineDisplays:new Map([[display.hash,display]]),elementMode:mode,viewIndex:0,nodes:[owner],frameViewportAt:()=>0,splineProjectionKey:()=>'',splineProjection:()=>({}),splineNavigationBoxHit:()=>true,
  FrameSpline:{isActive:()=>true,isEditable:()=>true,K:()=>K,handleScale:1},splineShown:()=>true,curveReplicaDisplays:()=>[],splineHandleVisible:()=>false,
  projectedSplineControl:(_c,_id,p)=>[p[0],p[1],1],projectedSplineSegment:(_c,_id,ps)=>Float64Array.from(ps.flatMap(p=>[p.position[0],p.position[1],1])),projectSplineCached:(_c,p,out)=>out.set([p[0],p[1],1])};
 vm.createContext(c);vm.runInContext(section(html,'function createFrameNodeLookup(','let frameLoadNodeIndex=null;')+section(html,'    function navigationSegmentRows(','    function prepareNavigationCurves(')+section(html,'    function hitSplineVertices(','    let splineHover=')+';globalThis.hit=hitSpline;',c);return c.hit;
}
function profile(K,rings,orientation){
 const data=K.createSplineData();for(let r=0;r<rings.length;r++){
  const [x,y,size,sides=4]=rings[r],sequence=K.addSplineSequence(data,true);
  const points=sides===4?[[x-size,y-size,0],[x+size,y-size,0],[x+size,y+size,0],[x-size,y+size,0]]:Array.from({length:sides},(_,i)=>[x+size*Math.cos(2*Math.PI*i/sides),y+size*Math.sin(2*Math.PI*i/sides),0]);
  if(orientation==='reverse'||orientation==='mixed'&&r%2)points.reverse();
  const ids=points.map(p=>K.addSplineVertex(data,p));for(let i=0;i<ids.length;i++)K.addSplineSegment(data,sequence,ids[i],ids[(i+1)%ids.length]);
 }return data;
}
function capArea(mesh){const p=mesh.positions??mesh.vertices;let area=0;for(let at=0;at<mesh.indices.length;at+=3){const [a,b,c]=Array.from(mesh.indices.subarray(at,at+3),i=>i*3);area+=Math.abs((p[b]-p[a])*(p[c+1]-p[a+1])-(p[c]-p[a])*(p[b+1]-p[a+1]))/2;}return area;}
function volume(mesh){const p=mesh.positions??mesh.vertices;let sum=0;for(let i=0;i<mesh.indices.length;i+=3){const [a,b,c]=Array.from(mesh.indices.subarray(i,i+3),j=>Array.from(p.subarray(j*3,j*3+3)));sum+=(a[0]*(b[1]*c[2]-b[2]*c[1])+a[1]*(b[2]*c[0]-b[0]*c[2])+a[2]*(b[0]*c[1]-b[1]*c[0]))/6;}return sum;}
function closed(mesh){const edges=new Map();for(let i=0;i<mesh.indices.length;i+=3)for(let k=0;k<3;k++){const a=mesh.indices[i+k],b=mesh.indices[i+(k+1)%3],key=a<b?a+':'+b:b+':'+a;const row=edges.get(key)||[0,0];row[0]++;row[1]+=a<b?1:-1;edges.set(key,row);}assert.ok([...edges.values()].every(([count,sign])=>count===2&&sign===0),'closed, consistently oriented indexed extrusion');}
function covered(mesh,x,y){const p=mesh.positions??mesh.vertices;for(let i=0;i<mesh.indices.length;i+=3){const pts=Array.from(mesh.indices.subarray(i,i+3),j=>[p[3*j],p[3*j+1]]),cross=(a,b)=>(b[0]-a[0])*(y-a[1])-(b[1]-a[1])*(x-a[0]),signs=pts.map((a,k)=>cross(a,pts[(k+1)%3]));if(signs.every(v=>v>=-1e-10)||signs.every(v=>v<=1e-10))return true;}return false;}
async function splinePlanarContractChecks({html=null,scope='all',legacyZero=false}={}){
 globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');
 const checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});},K=loadKernel(html),codec=shapeCodec(html),hash=Function(section(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+';return createFrameHashCodec();')();
 try{
  if(scope!=='planar'){
    check('SLP1 counts follow available bytes and preserve UInt16 parameter capacity',()=>{
      const params=Object.fromEntries(Array.from({length:300},(_,i)=>['param'+i,true]));
      const bytes=codec.encode({type:'spline',params});
      assert.equal(codec.decode(bytes.slice()).type,'spline');
      const broken=bytes.slice();broken[5]=broken[6]=255;
      assert.throws(()=>codec.decode(broken));
    });
   const cases=[['zero',0,legacyZero?.5:1e-6],['negative zero',-0,legacyZero?.5:1e-6],['one',1,.999999],['negative',-2,1e-6],['above one',2,.999999],['small positive',1e-12,1e-6],['interior',.25,.25],['midpoint',.5,.5],['omitted',undefined,.5],['null',null,.5],['NaN',NaN,.5],['positive infinity',Infinity,.999999],['negative infinity',-Infinity,1e-6],['empty string','',.5],['zero string','0',.5],['one string','1',.999999],['numeric string','.25',.25],['invalid string','bad',.5],['false',false,.5],['object',{},.5]];
   for(const [label,input,expected]of cases){
    const {data,edge}=splitFixture(K),before=structuredClone(data),original=K.segmentPoints(data,edge),history=historyRuntime(html,data);let result;
    check(label+' split parameter and De Casteljau preservation',()=>{history.commit(()=>{result=K.splitSplineSegment(history.data(),edge,input);});assert.equal(result.t,expected);vectorNear(history.data().vertices[result.vertex],K.cubicPoint(original,expected));assert.equal(Object.keys(data.vertices).length,3);assert.equal(Object.keys(data.segments).length,2);for(const u of [0,.1,.4,.8,1]){vectorNear(K.cubicPoint(K.segmentPoints(data,result.left),u),K.cubicPoint(original,u*expected));vectorNear(K.cubicPoint(K.segmentPoints(data,result.right),u),K.cubicPoint(original,expected+u*(1-expected)));}assert.deepEqual([...history.stacks()],[1,0]);});
    const after=normalize(history.data());await history.undo();check(label+' native Undo restores exact authored cage',()=>{assert.deepEqual(normalize(history.data()),before);assert.deepEqual([...history.stacks()],[0,1]);});await history.redo();check(label+' native Redo restores exact split cage',()=>assert.deepEqual(normalize(history.data()),after));
    check(label+' native HASH spline bytes roundtrip exactly',()=>{const bytes=codec.encode({type:'spline',params:{},data:history.data()}),decoded=codec.decode(bytes.slice());assert.deepEqual(normalize(decoded.data),after);assert.deepEqual(codec.encode(decoded),bytes);});
    const recordId=hash.address('a'.repeat(32),'spline'),bytes=codec.encode({type:'spline',params:{},data:history.data()}),packed=await hash.pack({id:recordId,type:hash.T.bytes,value:bytes}),index=await hash.index(packed.blob),read=await hash.read(packed.blob,index.get(recordId));check(label+' native HASH record pack/index/read retains authored spline bytes',()=>{assert.deepEqual(read,bytes);assert.deepEqual(normalize(codec.decode(read).data),after);});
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
   check('Forward/reversed explicit cell boundaries retain new split edge order',()=>{for(const reversed of [false,true]){const data=profile(K,[[0,0,10]],'normal'),loop=Object.keys(data.segments).map(edge=>({edge,reversed:false}));if(reversed)loop.reverse().forEach(r=>r.reversed=true);data.sourceCells=[{loops:[loop]}];const edge=loop[0].edge,r=K.splitSplineSegment(data,edge,0),refs=data.sourceCells[0].loops[0];assert.deepEqual(refs.slice(0,2).map(r=>r.edge),reversed?[r.right,r.left]:[r.left,r.right]);const bytes=codec.encode({type:'spline',params:{},data});assert.deepEqual(codec.encode(codec.decode(bytes.slice())),bytes);}});
   check('Actual native Ctrl picker gives endpoint vertices priority and emits interior curve parameters',()=>{const {data}=splitFixture(K,false);Object.values(data.vertices)[1][0]=100;const vertexHit=hitRuntime(html,K,data,'vertex'),edgeHit=hitRuntime(html,K,data,'edge');assert.ok(vertexHit(0,0,false,false,true)?.vertex);assert.ok(vertexHit(100,0,false,false,true)?.vertex);const middle=vertexHit(50,0,false,false,true);assert.ok(middle?.segment&&middle.t>0&&middle.t<1);for(const x of [0,100]){const hit=edgeHit(x,0,false,false,true);assert.ok(hit?.segment&&hit.t>0&&hit.t<1);}});
   check('Production callers retain midpoint command and interior hit refinement',()=>{assert.ok(hasCode(html,'K().splitSplineSegment(d,id,.5)'));assert.ok(hasCode(html,'K().splitSplineSegment(n.splineData,h.segment,h.t)'));assert.ok(hasCode(html,'const parameter=(lo+hi)/2,q=at(parameter)'));});
   const at=performance.now();for(let i=0;i<10000;i++){const {data,edge}=splitFixture(K);K.splitSplineSegment(data,edge,i%2?0:.37);}const ms=performance.now()-at;timings.push({name:'10000 completed fixture creation and split operations',ms,budget:1500});check('Split completed-operation budget',()=>assert.ok(ms<1500));
  }
  if(scope!=='split'){
   const cases=[['single',[[0,0,10]],400,[1]],['hole',[[0,0,10],[0,0,8]],144,[2]],['island',[[0,0,10],[0,0,8],[0,0,6]],288,[2,1]],['depth three',[[0,0,10],[0,0,8],[0,0,6],[0,0,4]],224,[2,2]],['depth four',[[0,0,10],[0,0,8],[0,0,6],[0,0,4],[0,0,2]],240,[2,2,1]],['disjoint holes',[[0,0,10],[-5,0,2],[5,0,2]],368,[3]],['disjoint outers',[[-15,0,10],[15,0,10]],800,[1,1]],['nested hexagons',[[0,0,10,6],[0,0,8,6],[0,0,6,6],[0,0,4,6]],(100-64+36-16)*3*Math.sqrt(3)/2,[2,2]]];
   const at=performance.now();for(const [label,rings,expected,loops]of cases)for(const orientation of ['normal','reverse','mixed']){
    const data=profile(K,rings,orientation),before=JSON.stringify(data),plan=K.buildSplineSurface.resolve(data),surface=K.buildSplineSurface(data);
    check(label+' '+orientation+' resolves direct-child holes separately from islands',()=>{assert.deepEqual(plan.fills.map(f=>f.loops.length),loops);near(capArea(surface),expected,expected*1e-7);assert.equal(JSON.stringify(data),before);});
    if(label==='depth three')check(label+' '+orientation+' actual triangles retain alternating fill',()=>{for(const [x,fill]of [[11,false],[9,true],[7,false],[5,true],[3,false]])assert.equal(covered(surface,x,.371),fill);});
    for(const offset of [-3,3])check(label+' '+orientation+' '+offset+' Extrude and editable cage preserve cap area, volume and manifold topology',()=>{const direct=K.planarExtrusion(data,{offset});assert.ok(direct);const cage=K.generate('extrude',[data],{offset}),mesh=K.buildSplineSurface(cage);for(const m of [direct.surface,mesh]){near(capArea(m)/2,expected,expected*1e-6);near(Math.abs(volume(m)),expected*Math.abs(offset),expected*1e-6);closed(m);}assert.equal(JSON.stringify(data),before);});
   }
   for(const diameters of [[20,16,12],[20,16,12,8]])for(const orientation of ['normal','reverse','mixed']){
    const circles=diameters.map((diameter,ri)=>{const data=K.primitive('circle',{diameter,'angle approximation':10});if(orientation==='reverse'||orientation==='mixed'&&ri%2){for(const s of Object.values(data.segments)){[s.a,s.b]=[s.b,s.a];[s.ha,s.hb]=[s.hb,s.ha];}for(const q of data.sequences){q.segments.reverse();q.first=data.segments[q.segments[0]].a;}}return data;}),ringArea=data=>{const points=K.approximateSpline(data)[0].points.map(p=>p.position);return Math.abs(points.reduce((sum,p,i)=>{const q=points[(i+1)%points.length];return sum+p[0]*q[1]-p[1]*q[0];},0))/2;},expected=circles.reduce((sum,d,i)=>sum+(i%2?-1:1)*ringArea(d),0),data=K.merge(circles),surface=K.buildSplineSurface(data),plan=K.buildSplineSurface.resolve(data),label=diameters.length+' curved rings '+orientation;
    check(label+' triangulate into independent even-depth regions',()=>{assert.deepEqual(plan.fills.map(f=>f.loops.length),diameters.length===3?[2,1]:[2,2]);near(capArea(surface),expected,expected*1e-6);for(const [x,fill]of [[11,false],[9,true],[7,false],[5,true],[3,diameters.length===3]])assert.equal(covered(surface,x,.371),fill);});
    for(const offset of [-3,3])check(label+' '+offset+' direct and editable caps match sampled cubic boundaries',()=>{const direct=K.planarExtrusion(data,{offset}),mesh=K.buildSplineSurface(K.generate('extrude',[data],{offset}));assert.ok(direct);for(const m of [direct.surface,mesh]){near(capArea(m)/2,expected,expected*1e-6);near(Math.abs(volume(m)),expected*Math.abs(offset),expected*1e-6);closed(m);}});
   }
   const ms=performance.now()-at;timings.push({name:'30 profiles through planar resolution and signed direct/editable extrusion',ms,budget:2500});check('Planar completed-operation budget',()=>assert.ok(ms<2500));
   check('A forged single cell with nested island loops rejects rather than pretending earcut supports arbitrary parity',()=>{const data=profile(K,[[0,0,10],[0,0,8],[0,0,6]],'normal'),fills=K.buildSplineSurface.resolve(data).fills;assert.throws(()=>K.buildSplineSurface.cell(data,{...fills[0],loops:fills.flatMap(f=>f.loops)},10),/invalid or intersecting planar contours/);});
  }
  return {pass:true,indexSHA256:createHash('sha256').update(html).digest('hex'),checks,timings};
 }catch(error){return {pass:false,indexSHA256:createHash('sha256').update(html).digest('hex'),checks,timings,error:error.stack};}
}
  return {splinePlanarContractChecks};
})();
export {splinePlanarContractChecks};

// Spline display samples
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
const source=extractFunction(html,'surfaceDisplaySamples');
const lookupSource=extractFunction(html,'createFrameSplineDisplayLookup'),displays=new Map(),lookup=Function(lookupSource+';return createFrameSplineDisplayLookup;')()(displays),samplesFor=Function('window',keySource+source+';return surfaceDisplaySamples;')({frameEngine:{splineDisplaysForData:data=>lookup.get(data)}});
const data=K.createSplineData({angle:15}),sequence=K.addSplineSequence(data),ids=[];
for(const point of [[0,0,0],[10,0,1],[10,10,0],[0,10,-1]])ids.push(K.addSplineVertex(data,point));
for(let i=0;i<4;i++)K.addSplineSegment(data,sequence,ids[i],ids[(i+1)%4],[2,1,i*.2],[-1,-2,-i*.1]);
const fingerprint=(data,id)=>{const e=data.segments[id];return K.valueKey([data.vertices[e.a],data.vertices[e.b],e.ha,e.hb,e.approximation,data.approximation]);};
const entries=Object.keys(data.segments),samples=new Map(entries.map(id=>[id,K.sampleSplineSegment(data,id)]));
const display={data,ranges:new Map(entries.map(id=>[id,{}])),edgeKeys:new Map(entries.map(id=>[id,fingerprint(data,id)])),samples};
assert.equal(samplesFor(data),null);
display.hash='native-display';displays.set(display.hash,display);lookup.set(display);
assert.deepEqual(new Map(samplesFor(data)),samples);
const validAlternative={...display,edgeKeys:new Map(display.edgeKeys)};
validAlternative.hash='another-current-native-display';displays.set(validAlternative.hash,validAlternative);lookup.set(validAlternative);
// Binary control keys remain private to the display and cell caches.
{
  const [key,cells]=Function(keySource+extractFunction(html,'computeFastPatchCellSigs')+
    ';return [frameSplineSegmentKey,computeFastPatchCellSigs];')();
  const d=structuredClone(data),e=d.segments[entries[0]],p=d.vertices[e.a],info={mode:'cad'};
  const a='1:\uD800\u0000',b='2:\uDC00\u0000',r={edge:a},s={edge:b};
  d.segments[a]=d.segments[b]=e;
  const sig=(loops=[[r,s]],n=1)=>cells(d,[{loops}],new Map([[a,0],[b,1]]),[n,1])[0];
  const base=[key(d,e,info),sig()];
  assert.equal(p[0],0);
  for(const x of [-0,Number.MIN_VALUE,1,1+Number.EPSILON]){
    p[0]=x;
    assert.notEqual(key(d,e,info),base[0]);assert.notEqual(sig(),base[1]);
  }
  p[0]=0;
  assert.deepEqual([key(d,e,info),sig()],base);
  for(const other of [sig([[s,r]]),sig([[r],[s]]),sig([[{...r,reversed:true},s]]),sig(undefined,2)])
    assert.notEqual(other,base[1]);
  d.vertices[e.a]=Float64Array.from(p);
  assert.notEqual(sig(),base[1]);
}
// A hidden source can be sampled before its parent appears. Only live edits
// hold an earlier edge count. A stale full-resolution row must never override it.
{
  const scene={meshes:[]},edge=entries[0],fp={mode:'cad',controlStamp:1,fullLod:1,
    edgeMap:new Map([[edge,0]]),lods:new Map([[1,{edgeSubdivs:[2]}]])};
  let editing=false;
  const {info,sample,key,cache}=Function('scene','FrameSpline','FrameWasmCore',
    keySource+extractFunction(html,'displayPatchInfo')+extractFunction(html,'sampledDisplaySegment')+
    "const frameNodeByHash=nativeHash=>({nativeHash,type:'spline_patch'}),splineSampleCache=new Map();let splineSampleBytes=0,splineSampleOldest=null;return {info:displayPatchInfo,sample:sampledDisplaySegment,key:frameSplineSegmentKey,cache:splineSampleCache};")
    (scene,{isEditing:()=>editing,patchConfig:()=>({mode:'cad'})},globalThis.frameWasm);
  const get=()=>{const p=info('patch');return sample(data,edge,key(data,data.segments[edge],p),p);};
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
  // Keep the test light while simulating a run of large cache entries.
  const fake=Array.from({length:100},(_,i)=>({i,length:512*1024}));
  for(const token of fake)sample(data,edge,token,info('patch'));
  assert.deepEqual([...cache.keys()],fake.slice(-7),'Eviction keeps the newest rows across repeated turnover');
}
const first=entries[0],saved=display.edgeKeys.get(first);display.edgeKeys.set(first,'stale');
assert.deepEqual(new Map(samplesFor(data)),samples,'a second current native display is a valid source');
display.edgeKeys.set(first,saved);lookup.delete(validAlternative);displays.delete('another-current-native-display');
assert.equal(samplesFor(structuredClone(data)),null,'equal but distinct cage does not borrow samples');
const rejectEdit=edit=>{const before=structuredClone(data);edit();assert.equal(samplesFor(data),null,'in-place geometry/angle changes reject stale samples');Object.keys(data).forEach(k=>delete data[k]);Object.assign(data,before);};
rejectEdit(()=>data.approximation.angle=20);
rejectEdit(()=>data.vertices[ids[0]][0]++);
rejectEdit(()=>data.segments[entries[0]].ha[1]++);
rejectEdit(()=>data.segments[entries[0]].approximation={angle:8});
display.samples.delete(entries[0]);assert.equal(samplesFor(data),null);display.samples.set(entries[0],samples.get(entries[1]));
// Restore the real sample and confirm native worker preparation reuses its exact values.
display.samples.set(entries[0],K.sampleSplineSegment(data,entries[0]));
const worker=extractScript(html,'frame-spline-worker');
const prepareSource=extractFunction(worker,'prepareFresh');
let calls=0;const measuredK={...K,sampleSplineSegment(...args){calls++;return K.sampleSplineSegment(...args);}};
const prepare=Function('K','regularQuad','quadSamplesMatch',prepareSource+';return prepareFresh;')(measuredK,()=>null,()=>false);
const cells={fills:[{loops:[]}],diagnostics:{cycleSearchComplete:true}},original=prepare(data,cells);
assert.equal(calls,4);
const borrowed=structuredClone(samplesFor(data)),before=structuredClone(borrowed);
calls=0;const reused=prepare(data,cells,new Map(borrowed));
assert.equal(calls,0,'native worker avoids all four duplicate sampler calls');
assert.equal(reused.displaySamplesReused,4);
assert.deepEqual(reused.samples,original.samples);
assert.deepEqual(reused.params,original.params);
assert.deepEqual(borrowed,before,'preparation does not mutate borrowed sample data');
console.log('PASS: exact native sampling reuse, distinct/stale cage rejection, fallback and non-mutation');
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
    assert.equal(res.diagnostics.selectionSearchComplete, true);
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

// Spline patch surface formula
export async function splinePatchSurfaceFormulaChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const frameWasm = await loadActualBrowserFrameWasmCore();
    globalThis.frameWasm = frameWasm;
    const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const match = html.match(/<script id="frame-spline-kernel" type="text\/plain">([\s\S]*?)<\/script>/);
assert.ok(match, 'Missing frame-spline-kernel in index.html');

const sandbox = {
  console, performance, Math, Float64Array, Float32Array, Uint32Array, Int32Array, Uint8Array, Int8Array,
  Map, Set, WeakMap, WeakSet, Array, Object, Number, String, Boolean, Error, RangeError, Symbol,
  frameWasm
};
vm.createContext(sandbox);
vm.runInContext(match[1] + '; globalThis.K = FrameSplineKernel();', sandbox);
const K = sandbox.K;
const SB = K.SurfaceBuilder;
const SP = SB.SurfacePatch;

const {add, sub, mul, dot, cross, len, unit, mix, angular} = SP;
const clamp = (x, lo, hi) => Math.max(lo, Math.min(hi, x));

function fitCubic(fn, t0 = 0, t1 = 1) {
  const dt = t1 - t0, h = 1e-6 * dt;
  const p0 = fn(t0), p3 = fn(t1), pm = fn(0.5 * (t0 + t1));
  const d0 = mul(sub(fn(t0 + h), p0), 1 / h);
  const d1 = mul(sub(p3, fn(t1 - h)), 1 / h);
  const u0 = unit(d0), u1 = unit(d1);
  const rhs = mul(sub(pm, mix(p0, p3, 0.5)), 8 / 3);
  const du = dot(u0, u1), det = 1 - du * du;
  let a = len(d0) * dt / 3, b = len(d1) * dt / 3;
  if (det > 1e-6) {
    const r0 = dot(rhs, u0), r1 = -dot(rhs, u1);
    const aFit = (r0 + du * r1) / det, bFit = (r1 + du * r0) / det;
    if (aFit > 1e-6 && bFit > 1e-6 && aFit < 2 * len(sub(p3, p0)) && bFit < 2 * len(sub(p3, p0))) { a = aFit; b = bFit; }
  } else if (du < -0.999) {
    const sym = 0.5 * dot(rhs, u0);
    if (sym > 1e-6) a = b = sym;
  }
  return [p0, add(p0, mul(u0, a)), sub(p3, mul(u1, b)), p3];
}
const greatArc = (R, A, B) => fitCubic(t => mul(angular(unit(A), unit(B), t), R));
const quadOn = (fn, p00, p10, p11, p01) => [
  fitCubic(t => fn(p00[0]+(p10[0]-p00[0])*t, p00[1]+(p10[1]-p00[1])*t)),
  fitCubic(t => fn(p10[0]+(p11[0]-p10[0])*t, p10[1]+(p11[1]-p10[1])*t)),
  fitCubic(t => fn(p11[0]+(p01[0]-p11[0])*t, p11[1]+(p01[1]-p11[1])*t)),
  fitCubic(t => fn(p01[0]+(p00[0]-p01[0])*t, p01[1]+(p00[1]-p01[1])*t))
];
const polyOn = (fn, pts) => pts.map((A, i) => {
  const B = pts[(i + 1) % pts.length];
  return fitCubic(t => fn(A[0]+(B[0]-A[0])*t, A[1]+(B[1]-A[1])*t));
});

const checks = [];
function checkShape(name, rawEdges, distFn, normalFn, {maxErr, maxNorm = 10, angle = 8} = {}) {
  const edges = rawEdges.map(e => e.map(p => p.slice()));
  for (let i = 0; i < edges.length; i++) edges[(i + 1) % edges.length][0] = edges[i][3].slice();
  const res = SB.buildCell({edges, angleMax: angle, probes: 64});
  const {positions: pos, uv, indices: ix, boundaryCount: B} = res;
  const kernel = res.prepared.surface.kernel;
  const enc = kernel.enclosure();
  assert.ok(enc, `${name}: missing enclosure`);
  let err = 0, normErr = 0, encOut = 0, negUV = 0, folds60 = 0;
  for (let i = 0; i < pos.length / 3; i++) {
    const p = [pos[3*i], pos[3*i+1], pos[3*i+2]];
    err = Math.max(err, Math.abs(distFn(p)));
    if (p[0]<enc.min[0]||p[0]>enc.max[0]||p[1]<enc.min[1]||p[1]>enc.max[1]||p[2]<enc.min[2]||p[2]>enc.max[2]) encOut++;
    if (i < B) {
      for (let k = 0; k < 3; k++) assert.equal(pos[3*i+k], res.prepared.positions[3*i+k], `${name}: boundary vertex altered`);
    }
  }
  const fns = [], em = new Map();
  for (let t = 0; t < ix.length; t += 3) {
    const a = ix[t], b = ix[t+1], c = ix[t+2];
    const crUV = (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) - (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
    if (crUV <= 0) negUV++;
    const pa = pos.subarray(3*a, 3*a+3), pb = pos.subarray(3*b, 3*b+3), pc = pos.subarray(3*c, 3*c+3);
    const fn = unit(cross(sub(pb, pa), sub(pc, pa)));
    fns.push(fn);
    if (normalFn) {
      const mid = [(pa[0]+pb[0]+pc[0])/3, (pa[1]+pb[1]+pc[1])/3, (pa[2]+pb[2]+pc[2])/3];
      const deg = Math.acos(clamp(Math.abs(dot(fn, unit(normalFn(mid)))), 0, 1)) * 180 / Math.PI;
      if (deg > normErr) normErr = deg;
    }
    for (let k = 0; k < 3; k++) {
      const u = ix[t+k], v = ix[t+(k+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
      if (!em.has(key)) em.set(key, []);
      em.get(key).push(t / 3);
    }
  }
  for (const fs of em.values()) {
    assert.ok(fs.length <= 2, `${name}: non-manifold edge`);
    if (fs.length === 2) {
      const deg = Math.acos(clamp(dot(fns[fs[0]], fns[fs[1]]), -1, 1)) * 180 / Math.PI;
      if (deg > 60) folds60++;
    }
  }
  assert.equal(encOut, 0, `${name}: ${encOut} points outside enclosure`);
  assert.equal(negUV, 0, `${name}: ${negUV} inverted UV triangles`);
  assert.equal(folds60, 0, `${name}: ${folds60} fold edges (>60 deg)`);
  assert.ok(err <= maxErr, `${name}: error ${err.toFixed(4)} > ${maxErr}`);
  if (normalFn) assert.ok(normErr <= maxNorm, `${name}: normal error ${normErr.toFixed(2)}° > ${maxNorm}°`);
  checks.push({name, method: res.meta.method, tris: ix.length / 3, err: Number(err.toFixed(4)), normErr: Number(normErr.toFixed(2)), pass: true});
}

const tStart = performance.now();
const R = 50, Rt = 60, rt = 20;
const sphPt = (th, ph) => [R*Math.cos(ph)*Math.cos(th), R*Math.cos(ph)*Math.sin(th), R*Math.sin(ph)];
const sphDist = p => len(p) - R, sphNorm = p => unit(p);
const cylPt = (th, z) => [R*Math.cos(th), R*Math.sin(th), z];
const cylDist = p => Math.hypot(p[0], p[1]) - R, cylNorm = p => unit([p[0], p[1], 0]);
const torPt = (u, v) => [(Rt + rt*Math.cos(v))*Math.cos(u), (Rt + rt*Math.cos(v))*Math.sin(u), rt*Math.sin(v)];
const torDist = p => Math.hypot(Math.hypot(p[0], p[1]) - Rt, p[2]) - rt;
const torNorm = p => { const rxy = Math.hypot(p[0], p[1]) || 1; return unit([p[0] - Rt*p[0]/rxy, p[1] - Rt*p[1]/rxy, p[2]]); };

// 1. SPHERE (2, 3, 4, 5-sided)
checkShape('Sphere octant (3-sided)', [greatArc(R,[R,0,0],[0,R,0]), greatArc(R,[0,R,0],[0,0,R]), greatArc(R,[0,0,R],[R,0,0])], sphDist, sphNorm, {maxErr: 0.1, maxNorm: 3});
checkShape('Sphere lat/lon 90x45 (4)', quadOn(sphPt, [0,0],[Math.PI/2,0],[Math.PI/2,Math.PI/4],[0,Math.PI/4]), sphDist, sphNorm, {maxErr: 0.05, maxNorm: 3});
{
  const proj = (x, y) => mul(unit([x, y, 1]), R);
  checkShape('Sphere cube-face 120deg (4)', [greatArc(R,proj(-1,-1),proj(1,-1)), greatArc(R,proj(1,-1),proj(1,1)), greatArc(R,proj(1,1),proj(-1,1)), greatArc(R,proj(-1,1),proj(-1,-1))], sphDist, sphNorm, {maxErr: 0.05, maxNorm: 4});
}
checkShape('Sphere lune 90deg (2-sided)', [fitCubic(t => sphPt(0, -Math.PI/2 + Math.PI*t)), fitCubic(t => sphPt(Math.PI/2, Math.PI/2 - Math.PI*t))], sphDist, sphNorm, {maxErr: 1.1, maxNorm: 6});
checkShape('Sphere lune 120deg (2-sided)', [fitCubic(t => sphPt(0, -Math.PI/2 + Math.PI*t)), fitCubic(t => sphPt(2*Math.PI/3, Math.PI/2 - Math.PI*t))], sphDist, sphNorm, {maxErr: 1.3, maxNorm: 9});
{
  const capVerts = Array.from({length: 5}, (_, i) => sphPt(2*Math.PI*i/5, Math.PI/4));
  checkShape('Sphere pentagon cap 45deg (5)', capVerts.map((A, i) => greatArc(R, A, capVerts[(i+1)%5])), sphDist, sphNorm, {maxErr: 0.2, maxNorm: 3});
  const dodecVerts = Array.from({length: 5}, (_, i) => { const a = 2*Math.PI*i/5, r = 0.607062; return mul(unit([r*Math.cos(a), r*Math.sin(a), Math.sqrt(1-r*r)]), R); });
  checkShape('Sphere dodecahedron face (5)', dodecVerts.map((A, i) => greatArc(R, A, dodecVerts[(i+1)%5])), sphDist, sphNorm, {maxErr: 0.15, maxNorm: 3});
}

// 2. CYLINDER
checkShape('Cylinder 90deg std (4)', quadOn(cylPt, [0,0],[Math.PI/2,0],[Math.PI/2,80],[0,80]), cylDist, cylNorm, {maxErr: 0.05, maxNorm: 3});
checkShape('Cylinder 120deg wide (4)', quadOn(cylPt, [0,0],[2*Math.PI/3,0],[2*Math.PI/3,80],[0,80]), cylDist, cylNorm, {maxErr: 0.12, maxNorm: 3});
checkShape('Cylinder oblique 45deg cut (4)', [
  fitCubic(t => { const th = Math.PI/2*t; return [R*Math.cos(th), R*Math.sin(th), 0]; }),
  fitCubic(t => [0, R, 80*t]),
  fitCubic(t => { const th = Math.PI/2*(1-t); return [R*Math.cos(th), R*Math.sin(th), 80 + 35*Math.cos(th)]; }),
  fitCubic(t => [R, 0, 115*(1-t)])
], cylDist, cylNorm, {maxErr: 0.08, maxNorm: 3});

// 3. TORUS (ANY DESCRIPTION!)
checkShape('Torus outer 90x90', quadOn(torPt, [0,-Math.PI/4],[Math.PI/2,-Math.PI/4],[Math.PI/2,Math.PI/4],[0,Math.PI/4]), torDist, torNorm, {maxErr: 0.05, maxNorm: 3});
checkShape('Torus top 90x90', quadOn(torPt, [0,Math.PI/4],[Math.PI/2,Math.PI/4],[Math.PI/2,3*Math.PI/4],[0,3*Math.PI/4]), torDist, torNorm, {maxErr: 0.05, maxNorm: 3});
checkShape('Torus inner/saddle 90x90', quadOn(torPt, [0,3*Math.PI/4],[Math.PI/2,3*Math.PI/4],[Math.PI/2,5*Math.PI/4],[0,5*Math.PI/4]), torDist, torNorm, {maxErr: 0.05, maxNorm: 3});
checkShape('Torus 120x120 outer', quadOn(torPt, [0,-Math.PI/3],[2*Math.PI/3,-Math.PI/3],[2*Math.PI/3,Math.PI/3],[0,Math.PI/3]), torDist, torNorm, {maxErr: 0.2, maxNorm: 4});
checkShape('Torus 45deg diagonal outer', quadOn(torPt, [0,0],[Math.PI/4,Math.PI/4],[0,Math.PI/2],[-Math.PI/4,Math.PI/4]), torDist, torNorm, {maxErr: 0.25, maxNorm: 3});
checkShape('Torus 45deg diagonal saddle', quadOn(torPt, [0,Math.PI],[Math.PI/4,5*Math.PI/4],[0,3*Math.PI/2],[-Math.PI/4,5*Math.PI/4]), torDist, torNorm, {maxErr: 0.3, maxNorm: 8});
checkShape('Torus skewed arbitrary', quadOn(torPt, [0.1,-0.3],[1.2,0.2],[0.9,1.3],[-0.2,0.7]), torDist, torNorm, {maxErr: 0.15, maxNorm: 6});
checkShape('Torus big outer-to-inner', quadOn(torPt, [0,0],[2*Math.PI/3,0],[2*Math.PI/3,Math.PI],[0,Math.PI]), torDist, torNorm, {maxErr: 0.6, maxNorm: 6});
checkShape('Torus 3-sided outer', polyOn(torPt, [[0,-0.4],[1.1,-0.3],[0.5,0.9]]), torDist, torNorm, {maxErr: 0.4, maxNorm: 7});
checkShape('Torus 5-sided outer', polyOn(torPt, [[0,-0.5],[0.7,-0.4],[0.9,0.2],[0.3,0.7],[-0.3,0.2]]), torDist, torNorm, {maxErr: 0.3, maxNorm: 9});

// 4. LATHE / EXTRUDE / SWEEP
{
  const conePt = (th, s) => [(40 - 20*s)*Math.cos(th), (40 - 20*s)*Math.sin(th), 60*s];
  const coneDist = p => (Math.hypot(p[0], p[1]) - (40 - 20*(p[2]/60))) / Math.hypot(1, 20/60);
  checkShape('Lathe cone 90deg (4)', quadOn(conePt, [0,0],[Math.PI/2,0],[Math.PI/2,1],[0,1]), coneDist, null, {maxErr: 0.05});
  const gobletPt = (th, s) => { const r = 20 + 12*Math.sin(Math.PI*s); return [r*Math.cos(th), r*Math.sin(th), 60*s]; };
  const gobletDist = p => Math.hypot(p[0], p[1]) - (20 + 12*Math.sin(Math.PI * p[2] / 60));
  checkShape('Lathe goblet 90deg (4)', quadOn(gobletPt, [0,0],[Math.PI/2,0],[Math.PI/2,1],[0,1]), gobletDist, null, {maxErr: 0.25});
  // Oblique 170deg rolled arch extrude (like shoe collar!)
  const archR = 1.0, extDir = [0.3, 1.0, 0.2];
  const archPt = (u, v) => { const th = (Math.PI * 0.94) * v; return [archR * Math.cos(th) + 50*u*extDir[0], 50*u*extDir[1], archR * Math.sin(th) + 50*u*extDir[2]]; };
  const archDist = p => { const u = p[1] / (50*extDir[1]); const rx = p[0] - 50*u*extDir[0], rz = p[2] - 50*u*extDir[2]; return Math.hypot(rx, rz) - archR; };
  checkShape('Extrude oblique 170deg rim (4)', quadOn(archPt, [0,0],[1,0],[1,1],[0,1]), archDist, null, {maxErr: 0.05, angle: 4});
  // 3D Helix Sweep
  const helix = s => [40*Math.cos(s*1.2), 40*Math.sin(s*1.2), 30*s];
  const hT = s => unit([-40*1.2*Math.sin(s*1.2), 40*1.2*Math.cos(s*1.2), 30]);
  const hN = s => [-Math.cos(s*1.2), -Math.sin(s*1.2), 0];
  const hB = s => cross(hT(s), hN(s));
  const swPt = (s, a) => { const c = helix(s), N = hN(s), B = hB(s); return add(c, add(mul(N, 10*Math.cos(a)), mul(B, 10*Math.sin(a)))); };
  const swDist = p => { let best = Infinity; for (let k = 0; k <= 120; k++) best = Math.min(best, len(sub(p, helix(k/120)))); return best - 10; };
  checkShape('Sweep 3D helix tube 90deg (4)', quadOn(swPt, [0,0],[1,0],[1,Math.PI/2],[0,Math.PI/2]), swDist, null, {maxErr: 0.05});
}

// 5. RIGID-MOTION + SCALE + PERMUTATION + REVERSAL INVARIANCE
{
  const torSkew = quadOn(torPt, [0.1,-0.3],[1.2,0.2],[0.9,1.3],[-0.2,0.7]);
  const sBase = SP.make(torSkew);
  const rot = ([x, y, z]) => {
    const c1=Math.cos(0.73), s1=Math.sin(0.73), c2=Math.cos(-1.12), s2=Math.sin(-1.12), c3=Math.cos(2.41), s3=Math.sin(2.41);
    const x1 = c1*x - s1*y, y1 = s1*x + c1*y, z1 = z;
    const x2 = c2*x1 + s2*z1, y2 = y1, z2 = -s2*x1 + c2*z1;
    return [x2, c3*y2 - s3*z2, s3*y2 + c3*z2];
  };
  const xform = p => add(mul(rot(p), 3.7), [1234.5, -678.9, 420.1]);
  const sRig = SP.make(torSkew.map(e => e.map(xform)));
  const sPerm = SP.make([torSkew[1], torSkew[2], torSkew[3], torSkew[0]]);
  const sRev = SP.make(torSkew.slice().reverse().map(e => e.slice().reverse()));
  let maxRig = 0, maxPerm = 0, maxRev = 0;
  for (let i = 1; i <= 7; i++) for (let j = 1; j <= 7; j++) {
    const u = i/8, v = j/8, p0 = sBase.evaluate(u, v);
    maxRig = Math.max(maxRig, len(sub(sRig.evaluate(u, v), xform(p0))));
    maxPerm = Math.max(maxPerm, len(sub(sPerm.evaluate(v, 1 - u), p0)));
    maxRev = Math.max(maxRev, len(sub(sRev.evaluate(v, u), p0)));
  }
  assert.ok(maxRig < 1e-10, `Rigid+Scale invariance failed: ${maxRig}`);
  assert.ok(maxPerm < 1e-10, `Cyclic permutation invariance failed: ${maxPerm}`);
  assert.ok(maxRev < 1e-10, `Loop reversal invariance failed: ${maxRev}`);
  checks.push({name: 'Rigid+Scale/Cyclic/Reversal invariance', maxRig, maxPerm, maxRev, pass: true});
}

// 6. EXACT CREASE / G1 CONTINUITY (CREASE ONLY ON NON-COLLINEAR CROSS-TANGENTS!)
function checkSeam(name, sA, kA, revA, sB, kB, revB, expectSmooth) {
  let maxCr = 0;
  for (let i = 1; i <= 9; i++) {
    const t = i / 10;
    const rA = sA.boundaryTransverse(kA, revA ? 1 - t : t);
    const rB = sB.boundaryTransverse(kB, revB ? 1 - t : t);
    maxCr = Math.max(maxCr, len(cross(rA, rB)));
  }
  const smooth = maxCr <= 1e-5;
  assert.equal(smooth, expectSmooth, `${name}: expected ${expectSmooth ? 'SMOOTH' : 'HARD'}, got maxCr=${maxCr}`);
  checks.push({name, maxCr: Number(maxCr.toExponential(2)), smooth, pass: true});
}
{
  const q1 = SP.make(quadOn(torPt, [0,-Math.PI/4],[Math.PI/2,-Math.PI/4],[Math.PI/2,Math.PI/4],[0,Math.PI/4]));
  const q2 = SP.make(quadOn(torPt, [Math.PI/2,-Math.PI/4],[Math.PI,-Math.PI/4],[Math.PI,Math.PI/4],[Math.PI/2,Math.PI/4]));
  checkSeam('Crease: Torus 4+4 collinear seam', q1, 1, false, q2, 3, true, true);

  const sp4 = SP.make(quadOn(sphPt, [0,0],[Math.PI/2,0],[Math.PI/2,Math.PI/4],[0,Math.PI/4]));
  const sp3 = SP.make([
    fitCubic(t => sphPt(Math.PI/2*t, Math.PI/4)),
    greatArc(R, sphPt(Math.PI/2, Math.PI/4), sphPt(0.3, 1.3)),
    greatArc(R, sphPt(0.3, 1.3), sphPt(0, Math.PI/4))
  ]);
  checkSeam('Crease: Sphere 4+3 coplanar (different corner angles)', sp4, 2, true, sp3, 0, false, true);

  const cyl1 = SP.make([
    fitCubic(t => { const th = Math.PI/2*t; return [R*Math.cos(th), R*Math.sin(th), 0]; }),
    fitCubic(t => [0, R, 60*t]),
    fitCubic(t => { const th = Math.PI/2*(1-t); return [R*Math.cos(th), R*Math.sin(th), 60 + 25*Math.cos(th)]; }),
    fitCubic(t => [R, 0, 85*(1-t)])
  ]);
  const cyl2 = SP.make([
    fitCubic(t => { const th = Math.PI/2*t; return [R*Math.cos(th), R*Math.sin(th), 60 + 25*Math.cos(th)]; }),
    fitCubic(t => [0, R, 60 + 70*t]),
    fitCubic(t => { const th = Math.PI/2*(1-t); return [R*Math.cos(th), R*Math.sin(th), 120 + 10*Math.sin(th)]; }),
    fitCubic(t => [R, 0, 85 + 35*(1-t)])
  ]);
  checkSeam('Crease: Oblique cylinder continuation', cyl1, 2, true, cyl2, 0, false, true);

  const k1 = SP.make(quadOn(cylPt, [0,0],[Math.PI/2,0],[Math.PI/2,50],[0,50]));
  const k2 = SP.make([
    fitCubic(t => cylPt(Math.PI/2*t, 50)),
    fitCubic(t => [0, R - 50*Math.sin(0.5*Math.PI/180)*t, 50 + 50*Math.cos(0.5*Math.PI/180)*t]),
    fitCubic(t => { const th = Math.PI/2*(1-t); return [(R - 50*Math.sin(0.5*Math.PI/180))*Math.cos(th), (R - 50*Math.sin(0.5*Math.PI/180))*Math.sin(th), 50 + 50*Math.cos(0.5*Math.PI/180)]; }),
    fitCubic(t => [R - 50*Math.sin(0.5*Math.PI/180)*(1-t), 0, 50 + 50*Math.cos(0.5*Math.PI/180)*(1-t)])
  ]);
  checkSeam('Crease: 0.5 deg cone kink must be HARD', k1, 2, true, k2, 0, false, false);
}

// 7. STRETCHED SPHERE CAP, LONG & NARROW RIMS, TWISTED STRIPS, NARROW WEDGES, AND EXACT BOUNDARY NORMALS
{
  // 7a. Stretched 8-octant sphere (pole pulled 3x up with original horizontal handles)
  const k = 27.61423749153968;
  const v2 = [50, 0, 0], v3 = [2.5030771548446116, 162.37557933432515, -2.896803192006569];
  const v4 = [-50, 0, 0], v5 = [0, -50, 0], vc = [0, 0, 50], ve = [0, 0, -50];
  const seg = (a, ha, hb, b) => [a, add(a, ha), add(b, hb), b];
  const rev = cp => cp.slice().reverse();
  const s6 = seg(v2, [0, k, 0], [k, 0, 0], v3);
  const s7 = seg(v3, [-k, 0, 0], [0, k, 0], v4);
  const s8 = seg(v4, [0, -k, 0], [-k, 0, 0], v5);
  const s9 = seg(v5, [k, 0, 0], [0, -k, 0], v2);
  const sf = seg(v2, [0, 0, k], [k, 0, 0], vc);
  const sg = seg(vc, [-k, 0, 0], [0, 0, k], v4);
  const sh = seg(v4, [0, 0, -k], [-k, 0, 0], ve);
  const si = seg(ve, [k, 0, 0], [0, 0, -k], v2);
  const so = seg(v3, [0, 0, k], [0, k, 0], vc);
  const sp = seg(vc, [0, -k, 0], [0, 0, k], v5);
  const sq = seg(v5, [0, 0, -k], [0, -k, 0], ve);
  const sr = seg(ve, [0, k, 0], [0, 0, -k], v3);
  const octants = [
    [sf, rev(so), rev(s6)],
    [sg, rev(s7), so],
    [sh, sr, s7],
    [si, s6, rev(sr)],
    [rev(sf), rev(s9), rev(sp)],
    [rev(sg), sp, rev(s8)],
    [rev(sh), s8, sq],
    [rev(si), rev(sq), s9]
  ];
  const allPos = [], allIdx = [], vMap = new Map();
  const patches = [];
  for (const edges of octants) {
    const built = SB.buildCell({edges, angleMax: 10, probes: 64});
    patches.push(built.prepared.surface.kernel);
    const {positions: pos, uv, indices: ix, boundaryCount: B} = built;
    for (let t = 0; t < ix.length; t += 3) {
      const a = ix[t], b = ix[t+1], c = ix[t+2];
      const cr = (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) - (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
      assert.ok(cr > 0, 'Stretched sphere inverted UV');
    }
    const l2g = new Uint32Array(pos.length / 3);
    for (let i = 0; i < pos.length / 3; i++) {
      const key = `${pos[3*i].toFixed(6)},${pos[3*i+1].toFixed(6)},${pos[3*i+2].toFixed(6)}`;
      if (i < B && vMap.has(key)) l2g[i] = vMap.get(key);
      else { const gid = allPos.length / 3; allPos.push(pos[3*i], pos[3*i+1], pos[3*i+2]); if (i < B) vMap.set(key, gid); l2g[i] = gid; }
    }
    for (let t = 0; t < ix.length; t += 3) allIdx.push(l2g[ix[t]], l2g[ix[t+1]], l2g[ix[t+2]]);
  }
  const edgeN = new Map();
  let maxDih = 0, folds60 = 0;
  for (let t = 0; t < allIdx.length; t += 3) {
    const a = allIdx[t], b = allIdx[t+1], c = allIdx[t+2];
    const pA = [allPos[3*a], allPos[3*a+1], allPos[3*a+2]], pB = [allPos[3*b], allPos[3*b+1], allPos[3*b+2]], pC = [allPos[3*c], allPos[3*c+1], allPos[3*c+2]];
    const fn = unit(cross(sub(pB, pA), sub(pC, pA)));
    for (let s = 0; s < 3; s++) {
      const u = allIdx[t+s], v = allIdx[t+(s+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
      if (!edgeN.has(key)) edgeN.set(key, fn);
      else {
        const d = Math.acos(clamp(dot(edgeN.get(key), fn), -1, 1)) * 180 / Math.PI;
        if (d > maxDih) maxDih = d;
        if (d > 60) folds60++;
      }
    }
  }
  assert.equal(folds60, 0, `Stretched sphere has ${folds60} folds`);
  assert.ok(maxDih < 20, `Stretched sphere max dihedral ${maxDih.toFixed(1)}° >= 20°`);
  checkSeam('Stretched sphere top meridian G1 seam', patches[0], 1, false, patches[1], 2, true, true);
  // Check top cap normal continuity near b_apex = 0.99 (no coarse table kink)
  let maxCapStep = 0, prevN = null;
  for (let i = 1; i <= 9; i++) {
    const df = patches[0].differential(0.01 * (i / 10), 0.99);
    const n = unit(cross(df.du, df.dv));
    if (prevN) maxCapStep = Math.max(maxCapStep, Math.acos(clamp(dot(prevN, n), -1, 1)) * 180 / Math.PI);
    prevN = n;
  }
  assert.ok(maxCapStep < 5, `Stretched sphere top cap kink: ${maxCapStep.toFixed(2)}°`);
  checks.push({name: 'Stretched 8-octant sphere (zero cap crease)', maxDih: Number(maxDih.toFixed(1)), maxCapStep: Number(maxCapStep.toFixed(2)), pass: true});

  // 7b. Long narrow curved rim (48mm x 1.7mm from Upper) at both angle=10 and angle=2
  const vt = [35, 44, 40], vu = [33, 52, -7], v26 = [33.65848898180109, 43.6, 39.84884382893534], v27 = [31.65456805793241, 51.6, -6.889036540860404];
  const rimEdges = [
    seg(vt, [2.8357279561649746, -0.17899916038919778, -15.973346745726282], [1.191296259609619, -5.61039273331006, 15.176478728607032], vu),
    seg(vu, [-0.30661606134992486, 0.581040149647501, 0.0065112419000936264], [0.2392733168897557, 0.5500000000000028, -0.0598183292224399], v27),
    rev(seg(v26, [2.792692557544264, -0.22809516208386318, -15.891239770181295], [1.1873092829365717, -5.588584476028853, 15.09107951003714], v27)),
    rev(seg(vt, [-0.3701586297397744, 0.2707342306169285, -0.09318216162650983], [0, 0.55, 0], v26))
  ];
  for (const ang of [10, 2]) {
    const res = SB.buildCell({edges: rimEdges, angleMax: ang, probes: 64});
    const {positions: pos, uv, indices: ix} = res;
    const enc = res.prepared.surface.kernel.enclosure();
    assert.ok(enc.max[0] - enc.min[0] < 10, `Long narrow rim enclosure bloated in X: ${enc.max[0] - enc.min[0]}`);
    const eN = new Map();
    let maxD = 0, f60 = 0;
    for (let t = 0; t < ix.length; t += 3) {
      const a = ix[t], b = ix[t+1], c = ix[t+2];
      const cr = (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) - (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
      assert.ok(cr > 0, `Long narrow rim (a=${ang}) inverted UV`);
      const pA = pos.subarray(3*a, 3*a+3), pB = pos.subarray(3*b, 3*b+3), pC = pos.subarray(3*c, 3*c+3);
      const fn = unit(cross(sub(pB, pA), sub(pC, pA)));
      for (let s = 0; s < 3; s++) {
        const u = ix[t+s], v = ix[t+(s+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
        if (!eN.has(key)) eN.set(key, fn);
        else { const d = Math.acos(clamp(dot(eN.get(key), fn), -1, 1))*180/Math.PI; if (d > maxD) maxD = d; if (d > 60) f60++; }
      }
    }
    assert.equal(f60, 0, `Long narrow rim (a=${ang}) has ${f60} folds`);
    assert.ok(maxD < Math.max(ang * 1.5, 6), `Long narrow rim (a=${ang}) maxDih ${maxD.toFixed(1)}°`);
    checks.push({name: `Long narrow rim 48x1.7 (angle=${ang})`, method: res.meta.method, tris: res.triangleCount, maxDih: Number(maxD.toFixed(1)), pass: true});
  }
  // Exact boundary normals at u=0 and u=1 (no coarse table chord-sag flip)
  const rimPatch = SP.make(rimEdges);
  for (const u of [0, 1]) {
    const dEdge = rimPatch.differential(u, 0.05);
    const dNear = rimPatch.differential(u === 0 ? 0.01 : 0.99, 0.05);
    const ang = Math.acos(clamp(dot(unit(cross(dEdge.du, dEdge.dv)), unit(cross(dNear.du, dNear.dv))), -1, 1)) * 180 / Math.PI;
    assert.ok(ang < 5, `Long narrow rim boundary normal flip at u=${u}: ${ang.toFixed(1)}°`);
  }
  checks.push({name: 'Long narrow rim exact boundary normals', pass: true});

  // 7c. Straight-edged 100x2 twisted strip (45 deg & 90 deg must subdivide, zero folds)
  for (const twDeg of [45, 90]) {
    const th = twDeg * Math.PI / 180;
    const straight = (a, b) => [a, mix(a, b, 1/3), mix(a, b, 2/3), b];
    const twEdges = [
      straight([0, -1, 0], [100, -Math.cos(th), -Math.sin(th)]),
      straight([100, -Math.cos(th), -Math.sin(th)], [100, Math.cos(th), Math.sin(th)]),
      straight([100, Math.cos(th), Math.sin(th)], [0, 1, 0]),
      straight([0, 1, 0], [0, -1, 0])
    ];
    const res = SB.buildCell({edges: twEdges, angleMax: 10, probes: 64});
    assert.ok(res.triangleCount >= 6, `Twisted ${twDeg}deg strip failed to subdivide: ${res.triangleCount} tris`);
    const eN = new Map(); let f60 = 0;
    for (let t = 0; t < res.indices.length; t += 3) {
      const a = res.indices[t], b = res.indices[t+1], c = res.indices[t+2];
      const pA = res.positions.subarray(3*a, 3*a+3), pB = res.positions.subarray(3*b, 3*b+3), pC = res.positions.subarray(3*c, 3*c+3);
      const fn = unit(cross(sub(pB, pA), sub(pC, pA)));
      for (let s = 0; s < 3; s++) {
        const u = res.indices[t+s], v = res.indices[t+(s+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
        if (!eN.has(key)) eN.set(key, fn);
        else if (Math.acos(clamp(dot(eN.get(key), fn), -1, 1)) * 180 / Math.PI > 60) f60++;
      }
    }
    assert.equal(f60, 0, `Twisted ${twDeg}deg strip has ${f60} folds`);
    checks.push({name: `Twisted 100x2 straight strip ${twDeg}deg`, method: res.meta.method, tris: res.triangleCount, pass: true});
  }

  // 7d. Narrow 10x90deg 3-sided sphere lune & 100:1 thin torus
  checkShape('Narrow 10x90deg sphere triangle', [
    fitCubic(t => sphPt(0.18 * t, 0)),
    fitCubic(t => sphPt(0.18, Math.PI / 2 * t)),
    fitCubic(t => sphPt(0, Math.PI / 2 * (1 - t)))
  ], sphDist, sphNorm, {maxErr: 0.35, maxNorm: 8, angle: 10});
  {
    const Rt2 = 100, rt2 = 1;
    const tPt = (u, v) => [(Rt2 + rt2 * Math.cos(v)) * Math.cos(u), (Rt2 + rt2 * Math.cos(v)) * Math.sin(u), rt2 * Math.sin(v)];
    const tDist = p => Math.hypot(Math.hypot(p[0], p[1]) - Rt2, p[2]) - rt2;
    const tNorm = p => { const rxy = Math.hypot(p[0], p[1]) || 1; return unit([p[0] - Rt2*p[0]/rxy, p[1] - Rt2*p[1]/rxy, p[2]]); };
    const tEdges = quadOn(tPt, [0, 0], [Math.PI/3, 0], [Math.PI/3, 5*Math.PI/6], [0, 5*Math.PI/6]);
    checkShape('Thin torus 100:1 (60x150deg)', tEdges, tDist, null, {maxErr: 0.02, angle: 10});
    const tPatch = SP.make(tEdges);
    let maxAnaNorm = 0;
    for (let i = 1; i <= 7; i++) for (let j = 1; j <= 7; j++) {
      const df = tPatch.differential(i / 8, j / 8);
      const deg = Math.acos(clamp(Math.abs(dot(unit(cross(df.du, df.dv)), tNorm(df.p))), 0, 1)) * 180 / Math.PI;
      if (deg > maxAnaNorm) maxAnaNorm = deg;
    }
    assert.ok(maxAnaNorm < 1.5, `Thin torus 100:1 analytic normal error ${maxAnaNorm.toFixed(2)}° >= 1.5°`);
    checks.push({name: 'Thin torus 100:1 analytic normal accuracy', maxAnaNorm: Number(maxAnaNorm.toFixed(2)), pass: true});
  }

  // 7e. Inverted-pole 8-octant sphere bowl (top pole pushed below equator to Y=-26.457, angle=10)
  // Verifies radial-fraction polar rings prevent 180deg rim-lip chord-sag folds and stays fast for live vertex drag.
  {
    const R = 50, h = R * 0.5522847498307936;
    const eq = [[R,0,0],[0,0,R],[-R,0,0],[0,0,-R]];
    const topPole = [0, -26.457, 0], botPole = [0, -R, 0];
    const eqSegs = [
      seg(eq[0],[0,0,h],[h,0,0],eq[1]),
      seg(eq[1],[-h,0,0],[0,0,h],eq[2]),
      seg(eq[2],[0,0,-h],[-h,0,0],eq[3]),
      seg(eq[3],[h,0,0],[0,0,-h],eq[0])
    ];
    const topM = [
      seg(eq[0],[0,h,0],[h,0,0],topPole),
      seg(eq[1],[0,h,0],[0,0,h],topPole),
      seg(eq[2],[0,h,0],[-h,0,0],topPole),
      seg(eq[3],[0,h,0],[0,0,-h],topPole)
    ];
    const botM = [
      seg(eq[0],[0,-h,0],[h,0,0],botPole),
      seg(eq[1],[0,-h,0],[0,0,h],botPole),
      seg(eq[2],[0,-h,0],[-h,0,0],botPole),
      seg(eq[3],[0,-h,0],[0,0,-h],botPole)
    ];
    const bowlOctants = [
      [eqSegs[0], topM[1], rev(topM[0])],
      [eqSegs[1], topM[2], rev(topM[1])],
      [eqSegs[2], topM[3], rev(topM[2])],
      [eqSegs[3], topM[0], rev(topM[3])],
      [rev(eqSegs[0]), botM[0], rev(botM[1])],
      [rev(eqSegs[1]), botM[1], rev(botM[2])],
      [rev(eqSegs[2]), botM[2], rev(botM[3])],
      [rev(eqSegs[3]), botM[3], rev(botM[0])]
    ];
    const allP = [], allI = [], vM = new Map(), bPatches = [];
    for (const edges of bowlOctants) {
      const built = SB.buildCell({edges, angleMax: 10, probes: 64});
      bPatches.push(built.prepared.surface.kernel);
      const {positions: pos, uv, indices: ix, boundaryCount: B} = built;
      for (let t = 0; t < ix.length; t += 3) {
        const a = ix[t], b = ix[t+1], c = ix[t+2];
        const cr = (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) - (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
        assert.ok(cr > 0, 'Inverted-pole sphere inverted UV');
      }
      const l2g = new Uint32Array(pos.length / 3);
      for (let i = 0; i < pos.length / 3; i++) {
        const key = `${pos[3*i].toFixed(6)},${pos[3*i+1].toFixed(6)},${pos[3*i+2].toFixed(6)}`;
        if (i < B && vM.has(key)) l2g[i] = vM.get(key);
        else { const gid = allP.length / 3; allP.push(pos[3*i], pos[3*i+1], pos[3*i+2]); if (i < B) vM.set(key, gid); l2g[i] = gid; }
      }
      for (let t = 0; t < ix.length; t += 3) allI.push(l2g[ix[t]], l2g[ix[t+1]], l2g[ix[t+2]]);
    }
    const eN = new Map();
    let maxD = 0, f60 = 0;
    for (let t = 0; t < allI.length; t += 3) {
      const a = allI[t], b = allI[t+1], c = allI[t+2];
      const pA = [allP[3*a], allP[3*a+1], allP[3*a+2]], pB = [allP[3*b], allP[3*b+1], allP[3*b+2]], pC = [allP[3*c], allP[3*c+1], allP[3*c+2]];
      const fn = unit(cross(sub(pB, pA), sub(pC, pA)));
      for (let s = 0; s < 3; s++) {
        const u = allI[t+s], v = allI[t+(s+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
        if (!eN.has(key)) eN.set(key, fn);
        else { const d = Math.acos(clamp(dot(eN.get(key), fn), -1, 1)) * 180 / Math.PI; if (d > maxD) maxD = d; if (d > 60) f60++; }
      }
    }
    assert.equal(f60, 0, `Inverted-pole sphere bowl has ${f60} folds > 60°`);
    assert.ok(maxD < 28, `Inverted-pole sphere bowl max dihedral ${maxD.toFixed(1)}° >= 28°`);
    checkSeam('Inverted-pole sphere upper meridian G1 seam', bPatches[0], 1, false, bPatches[1], 2, true, true);
    checkSeam('Inverted-pole sphere equator G1 seam', bPatches[0], 0, false, bPatches[4], 0, true, true);
    // Warm 4-cell drag rebuild speed budget (zero-allocation scalar SurfacePatch)
    const sd = K.createSplineData({angle: 10});
    const vid = [eq[0],eq[1],eq[2],eq[3],topPole,botPole].map(p => K.addSplineVertex(sd, p));
    const q0 = K.addSplineSequence(sd);
    const addE = (a, b, ha, hb) => K.addSplineSegment(sd, q0, vid[a], vid[b], ha, hb);
    addE(0,1,[0,0,h],[h,0,0]); addE(1,2,[-h,0,0],[0,0,h]); addE(2,3,[0,0,-h],[-h,0,0]); addE(3,0,[h,0,0],[0,0,-h]);
    addE(0,4,[0,h,0],[h,0,0]); addE(1,4,[0,h,0],[0,0,h]); addE(2,4,[0,h,0],[-h,0,0]); addE(3,4,[0,h,0],[0,0,-h]);
    addE(0,5,[0,-h,0],[h,0,0]); addE(1,5,[0,-h,0],[0,0,h]); addE(2,5,[0,-h,0],[-h,0,0]); addE(3,5,[0,-h,0],[0,0,-h]);
    const res = K.buildSplineSurface.resolve(sd);
    const sMap = new Map(Object.keys(sd.segments).map(id => [id, K.sampleSplineSegment(sd, id)]));
    const seamMap = new Map(Object.keys(sd.segments).map(id => [id, [0, 1]]));
    for (let w = 0; w < 5; w++) for (let c = 0; c < 4; c++) K.buildSplineSurface.cell(sd, res.fills[c], 10, id => sMap.get(id), false, seamMap);
    const tDrag0 = performance.now();
    for (let r = 0; r < 5; r++) for (let c = 0; c < 4; c++) K.buildSplineSurface.cell(sd, res.fills[c], 10, id => sMap.get(id), false, seamMap);
    const drag4CellsMs = (performance.now() - tDrag0) / 5;
    assert.ok(drag4CellsMs < 25, `4-cell inverted sphere rebuild too slow: ${drag4CellsMs.toFixed(1)} ms`);
    checks.push({name: 'Inverted-pole 8-octant sphere bowl (zero rim fold + fast drag)', maxDih: Number(maxD.toFixed(1)), drag4CellsMs: Number(drag4CellsMs.toFixed(2)), pass: true});
  }
}

const totalMs = performance.now() - tStart;
assert.ok(totalMs < 2000, `Suite exceeded speed budget: ${totalMs.toFixed(1)} ms`);
console.log(JSON.stringify({pass: true, checks: checks.length, totalMs: Number(totalMs.toFixed(1))}, null, 2));
    return finalizeCapturedScript("splinePatchSurfaceFormula", _logs);
  })();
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
  const packed=await readFile(new URL('../fonts/base.fgp',import.meta.url));
  check('Text pack matches the Python reference',createHash('sha256').update(packed).digest('hex')===reference.fontSHA256);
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
  for(const [char,expected]of Object.entries(reference.glyphs)){const data=K.primitive('text',{text:char}),sh=rawShift(char),b=Object.keys(data.segments).length?cubicBounds(data):[0,0];check('Packed cubic geometry for '+JSON.stringify(char),Object.keys(data.segments).length===expected.segments&&digest(data,sh)===expected.digest&&Math.abs(b[0])<1e-6&&Math.abs(b[1])<1e-6,{b,sh});}
  timings.push({name:'All 812 native spline presets, first use',ms:performance.now()-at,limit:10000});check('Complete font preset generation budget',timings.at(-1).ms<10000);
  for(const {text,curves}of reference.layouts){const data=K.primitive('text',{text}),actual=Object.values(data.segments).map(e=>({points:K.segmentPoints(data,e.id),soft:!!e.soft})),b=actual.length?cubicBounds(data):[0,0];let dx=0,dy=0;if(curves.length&&actual.length){dx=curves[0].points[0][0]-actual[0].points[0][0];dy=curves[0].points[0][1]-actual[0].points[0][1];}let error=0;for(let i=0;i<Math.min(curves.length,actual.length);i++)for(let j=0;j<4;j++){error=Math.max(error,Math.abs(actual[i].points[j][0]+dx-curves[i].points[j][0]),Math.abs(actual[i].points[j][1]+dy-curves[i].points[j][1]),Math.abs(actual[i].points[j][2]-curves[i].points[j][2]));}check('Packed multiline layout '+JSON.stringify(text),actual.length===curves.length&&error<1e-7&&Math.abs(b[0])<1e-6&&Math.abs(b[1])<1e-6&&actual.every((e,i)=>e.soft===curves[i].soft),{error,b,segments:actual.length});}
  const text='Frame O8B 0123456789 '.repeat(128),start=performance.now(),data=K.primitive('text',{text}),ms=performance.now()-start;timings.push({name:'2688-character prebuilt native Text spline',ms,limit:250});check('Large warm Text completes within 250 ms',ms<250&&Object.keys(data.segments).length>10000,{ms,segments:Object.keys(data.segments).length});
  // Mutation of a copied glyph must not alter its preset or other occurrences.
  const first=K.primitive('text',{text:'OO'}),id=Object.keys(first.segments)[0];first.segments[id].ha[0]+=1;first.vertices[first.segments[id].a][0]+=2;const fresh=K.primitive('text',{text:'O'});check('Preset copies own their controls and handles',digest(fresh,rawShift('O'))===reference.glyphs.O.digest);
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
