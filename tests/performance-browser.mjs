import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript, pluginEnabled} from "./test-policy.mjs";
import {ensureHeavyScene} from "./scenes/generate-heavy.mjs";
import {launch, ready} from "../tools/browser.mjs";
import {readFile, writeFile, mkdir, stat} from "node:fs/promises";
import {createHash} from "node:crypto";
import {fileURLToPath} from "node:url";
import assert from "node:assert/strict";
import {countCode, hasCode, replaceCode} from "./source-extract.mjs";
import {resolve, dirname, basename} from "node:path";

// --- heavy-editor.mjs ---
const {heavyEditorChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function heavyEditorChecks(page,state){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const start=performance.now(),r=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' completed latency',ms<limit,{ms,limit});return r;},first=state.objects.find(o=>o.mesh),project=async(id,point)=>(await call('view.project',{id,point})).screen;
 try{
  await call('view.set',{index:1,single:true,mode:'vertex',focus:first.hash,shading:'isoparms',snap:false,quantize:false});await call('scene.select',{ids:[first.hash],mode:'vertex'});
  const vertex=await page.evaluate(async hash=>{const mesh=frameEngine.scene.meshes.find(m=>m.hashId===hash),d=frameEngine.renderer.device,read=d.createBuffer({size:12,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ}),e=d.createCommandEncoder();e.copyBufferToBuffer(mesh.positions,0,read,0,12);d.queue.submit([e.finish()]);await read.mapAsync(GPUMapMode.READ);const p=Array.from(new Float32Array(read.getMappedRange()));read.unmap();read.destroy();return p;},first.hash),at=await project(first.hash,vertex);let expected=0;
  for(let i=0;i<3;i++){await call('scene.select',{ids:[first.hash],mode:'vertex',components:[]});await measure('100M native double-click connected '+(i+1),3000,async()=>{await page.mouse.dblclick(...at);await call('scene.inspect');});const selected=(await call('scene.inspect')).selection.counts.reduce((a,b)=>a+b,0);if(!expected)expected=selected;check('100M connected stays available '+(i+1),selected>0&&selected===expected,{selected,expected});}
  await call('view.set',{mode:'vertex'});await call('scene.select',{ids:[first.hash],mode:'vertex',components:[]});const line=[[at[0]-35,at[1]-25],[at[0]+35,at[1]+25]],cut=await measure('Line Cut on 1.57M triangles inside the 100M scene',3000,()=>call('mesh.edit',{id:first.hash,op:'lineCut',line}));check('Heavy Line Cut changes a real surface',cut.changed&&cut.triangles>first.mesh.triangles,cut);await call('edit.history',{action:'undo'});const restored=await call('scene.inspect'),activeTriangles=restored.objects.reduce((sum,o)=>sum+(o.mesh?.triangles||0),0);check('Heavy Line Cut restores authored topology count on Undo',activeTriangles===100548288&&restored.objects.find(o=>o.hash===first.hash)?.mesh.triangles===first.mesh.triangles,{activeTriangles,historyMeshes:restored.stats.historyMeshes});
  let quad=await call('mesh.create',{vertices:[60000,0,0,61000,0,0,61000,0,1000,60000,0,1000],indices:[0,1,2,0,2,3]});await call('view.set',{index:1,single:true,mode:'vertex',focus:quad.hash,shading:'solid-wire'});await call('scene.select',{ids:[quad.hash],mode:'vertex',components:[0]});check('100M single vertex is selected before the miss',(await call('scene.inspect')).selection.counts.reduce((a,b)=>a+b,0)===1);
  const after=await measure('100M active surface vertex miss',1000,async()=>{await page.mouse.click(...await project(quad.hash,[60700,0,300]));return (await call('scene.inspect')).selection;});
  check('100M surface vertex miss clears the vertex and gizmo and retains the editable owner',!after.counts.some(Boolean)&&after.bounds===null&&after.objects.includes(quad.hash)&&!await page.evaluate(()=>!!frameEngine.gizmoState),after);await call('view.set',{mode:'edge'});await page.mouse.click(...await project(quad.hash,[60500,0,0]));await call('scene.inspect');await page.mouse.click(...await project(quad.hash,[60700,0,300]));check('100M surface click clears edges',!(await call('scene.inspect')).selection.counts.some(Boolean));await call('scene.delete',{ids:[quad.hash]});return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}
  return {heavyEditorChecks};
})();
export {heavyEditorChecks};

// --- fixture-transform.mjs ---
const {fixtureTransformChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function fixtureTransformChecks(page,state){
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),meshes=state.objects.filter(n=>n.mesh),center=[0,1,2].map(i=>(Math.min(...meshes.map(n=>n.bounds.min[i]))+Math.max(...meshes.map(n=>n.bounds.max[i])))/2),n=meshes.reduce((best,n)=>Math.hypot(...n.bounds.center.map((v,i)=>v-center[i]))<Math.hypot(...best.bounds.center.map((v,i)=>v-center[i]))?n:best);
 await call('view.set',{index:0,single:true,mode:'object',shading:'solid'});
 // The aggregate runner previously focused a corner owner. Frame the entire fixture,
 // not just the selected owner, so the drag still renders the full heavy workload.
 await call('scene.select',{ids:meshes.map(n=>n.hash)});await page.evaluate(()=>frameEngine.focusSelection());await call('scene.select',{ids:[n.hash]});await call('diagnostics.frame',{frames:2});
 const canvas=await page.locator('#frame-engine-canvas').boundingBox(),centers=await page.evaluate(async points=>{const result=[];for(const point of points)result.push((await frameAI.call('view.project',{point})).screen);return result;},meshes.map(n=>n.bounds.center));
 if(!canvas||!centers.every(p=>p[0]>=canvas.x&&p[0]<=canvas.x+canvas.width&&p[1]>=canvas.y&&p[1]<=canvas.y+canvas.height))throw Error('Full heavy fixture is not framed for native object drag');
 const results=[];
 for(let i=0;i<3;i++){
  await call('diagnostics.frame',{frames:1});const before=await call('scene.inspect'),frame=before.stats.frame?.id||0,object=before.objects.find(o=>o.hash===n.hash);
  const point=await page.evaluate(()=>{const p=frameEngine.gizmoState.handles.find(h=>h.part==='move0')?.suggested;if(!p)throw Error('Missing visible native object move handle');const c=document.querySelector('#frame-engine-canvas').getBoundingClientRect();for(let r=0;r<=4;r++)for(let dy=-r;dy<=r;dy++)for(let dx=-r;dx<=r;dx++){const q=[p[0]+dx,p[1]+dy];if(q[0]>=c.left&&q[0]+18<=c.right&&q[1]>=c.top&&q[1]<=c.bottom&&document.elementFromPoint(...q)?.closest('[data-part]')?.dataset.part==='move0')return q;}throw Error('Object move target is not a visible native move0 hit');});
  await page.mouse.move(...point);const started=Date.now();let next;
  try{await page.mouse.down();await page.mouse.move(point[0]+18,point[1],{steps:1});do{next=await call('scene.inspect');if(Date.now()-started>10000)throw Error('Object drag did not publish');}while(!next.objects.find(o=>o.hash===n.hash).matrix.some((v,k)=>Math.abs(v-object.matrix[k])>1e-9)||next.stats.frame?.id<=frame);results.push({elapsedMs:Date.now()-started,cpuMs:next.stats.frame.cpuMs,gpuMs:next.stats.frame.gpuMs});}finally{await page.mouse.up();}
  await call('edit.history',{action:'undo'});const restored=(await call('scene.inspect')).objects.find(o=>o.hash===n.hash);if(!restored||restored.matrix.some((v,k)=>Math.abs(v-object.matrix[k])>1e-9))throw Error('Heavy object drag Undo did not restore its matrix');
 }
 return {pass:true,object:n.hash,triangles:state.stats.triangles,framedOwners:centers.length,drags:results};
}
  return {fixtureTransformChecks};
})();
export {fixtureTransformChecks};

// --- performance-heavy.mjs ---
const {heavyPerformanceChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function heavyPerformanceChecks(page,state){
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),checks=[],modes={};
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const stats=values=>{const v=values.toSorted((a,b)=>a-b);return {median:v[v.length>>1],p95:v[Math.floor(v.length*.95)],max:v.at(-1)};};
 try{
  check('Heavy fixture contains exactly 100548288 triangles',state.stats.triangles===100548288,state.stats.triangles);
  const roots=state.objects.filter(n=>!n.parent).map(n=>n.hash);await call('view.set',{index:0,single:true,mode:'object'});await call('scene.select',{ids:roots});await page.evaluate(()=>frameEngine.focusSelection());await call('scene.select',{ids:[]});const camera=(await call('scene.inspect')).view.camera,rect=await page.locator('#frame-engine-canvas').boundingBox(),centers=await page.evaluate(async points=>{const out=[];for(const point of points)out.push((await frameAI.call('view.project',{point})).screen);return out;},state.objects.filter(n=>n.mesh&&n.bounds).map(n=>n.bounds.center));check('100M benchmark frames the centers of every independent mesh',centers.length===64&&centers.every(p=>p[0]>=rect.x&&p[0]<=rect.x+rect.width&&p[1]>=rect.y&&p[1]<=rect.y+rect.height),{objects:centers.length,rect});
  // Retain enough completed frames for the upper five percent to span multiple samples.
  // Record transitions separately, including their worst GPU frame and completion time.
  const steadyFrames=96;
  for(const shading of ['solid','solid-wire','wireframe','isoparms','solid-isoparms']){
   console.log('[tests] 100M '+shading+' warmup, steady frames, navigation and components');
   await call('view.set',{camera,index:0,single:true,mode:'object',shading});const warmup=await call('diagnostics.frame',{frames:60});const frames=await call('diagnostics.frame',{frames:steadyFrames}),gpu=stats(frames.frames.map(f=>f.gpuMs)),cpu=stats(frames.frames.map(f=>f.cpuMs));modes[shading]={...frames,gpu,cpu,warmup,camera:(await call('scene.inspect')).view.camera};
   check(shading+' 100M steady frame p95 avoids sporadic stalls',gpu.p95<gpu.median*1.6+5&&gpu.max<100&&cpu.p95<50,{gpu,cpu});
   const original=(await call('scene.inspect')).view.camera,changed=[...original];changed[0]+=.27;changed[1]-=.12;await call('view.set',{camera:changed});const navigation=await call('diagnostics.frame',{frames:steadyFrames});modes[shading].navigation=navigation;const navigationGPU=stats(navigation.frames.map(f=>f.gpuMs));check(shading+' remains stable after camera rotation',navigationGPU.p95<navigationGPU.median*1.6+5&&navigationGPU.max<100,navigationGPU);
   const rect=await page.locator('#frame-engine-canvas').boundingBox();await page.mouse.move(rect.x+rect.width*.7,rect.y+rect.height*.3);await page.waitForTimeout(100);const before=await page.locator('#frame-engine-canvas').getAttribute('data-hover');await page.mouse.move(rect.x+rect.width*.7+15,rect.y+rect.height*.3+10);await page.waitForTimeout(50);const after=JSON.parse(await page.locator('#frame-engine-canvas').getAttribute('data-hover'));check(shading+' idle hover reuses geometry cache',after.geometryFrames===JSON.parse(before).geometryFrames,{before:JSON.parse(before),after});
   const started=performance.now();await call('view.set',{mode:'vertex'});
   const transition=await call('diagnostics.frame',{frames:4}),elapsedMs=performance.now()-started;
   const components=await call('diagnostics.frame',{frames:steadyFrames}),componentGPU=stats(components.frames.map(f=>f.gpuMs));
   const transitionGPU=stats(transition.frames.map(f=>f.gpuMs));
   modes[shading].components={...components,transition,elapsedMs,gpu:componentGPU};
   check(shading+' 100M component maps settle within 1 s and stay stable',elapsedMs<1000&&transitionGPU.max<100&&componentGPU.p95<componentGPU.median*1.6+5&&componentGPU.max<100,{elapsedMs,transitionGPU,gpu:componentGPU});
  }
  check('Polygon Solid Isoparms costs the same as Solid Wire without an extra edge pass',modes['solid-isoparms'].gpu.median<modes['solid-wire'].gpu.median*1.12+1,{solidWire:modes['solid-wire'].gpu,solidIsoparms:modes['solid-isoparms'].gpu});
  // Exercise the new marker pass on every logical vertex in the real 100M scene.
  for(const shading of ['solid-isoparms','isoparms']){
   await call('view.set',{camera,index:0,single:true,mode:'object',shading});await call('scene.select',{ids:roots});const started=performance.now();await call('view.set',{mode:'vertex'});const elapsedMs=performance.now()-started;await call('diagnostics.frame',{frames:4});const frames=await call('diagnostics.frame',{frames:12}),gpu=stats(frames.frames.map(f=>f.gpuMs)),cpu=stats(frames.frames.map(f=>f.cpuMs));modes['vertices-'+shading]={...frames,gpu,cpu,elapsedMs};
   check(shading+' all selected polygon vertices have bounded completed/frame latency',elapsedMs<2500&&gpu.p95<65&&cpu.p95<50,{elapsedMs,gpu,cpu,vertices:state.stats.vertices});
  }
  await call('view.set',{mode:'vertex',shading:'isoparms',camera});const selectionStart=performance.now(),bounds=await page.locator('#frame-engine-canvas').boundingBox(),selected=await call('selection.rectangle',{rect:[bounds.x+1,bounds.y+1,bounds.x+bounds.width-1,bounds.y+bounds.height-1]}),selectionMs=performance.now()-selectionStart;check('Real 100M marquee selects every logical vertex',selected.rectangle.count===state.stats.vertices&&selectionMs<12000,{selectionMs,selected:selected.rectangle.count,expected:state.stats.vertices});
  const selectedPixels=await call('diagnostics.pixels',{points:centers});check('Dense selected markers actually render orange pixels',selectedPixels.colors.some(c=>c[0]>240&&c[1]>90&&c[1]<160&&c[2]<50),selectedPixels.colors);await call('diagnostics.frame',{frames:4});const selectedFrames=await call('diagnostics.frame',{frames:12}),selectedGPU=stats(selectedFrames.frames.map(f=>f.gpuMs)),selectedCPU=stats(selectedFrames.frames.map(f=>f.cpuMs));modes['selected-vertices-isoparms']={...selectedFrames,gpu:selectedGPU,cpu:selectedCPU};check('50M orange selected vertices use bounded pixel work',selectedGPU.p95<65&&selectedCPU.p95<50,{gpu:selectedGPU,cpu:selectedCPU});
  const movedCamera=[...camera];movedCamera[0]+=.2;const navStart=performance.now();await call('view.set',{camera:movedCamera});const selectedNavigation=await call('diagnostics.frame',{frames:4});modes['selected-vertices-isoparms'].navigationMs=performance.now()-navStart;modes['selected-vertices-isoparms'].navigation=selectedNavigation;check('Navigation with all 50M vertices selected stays responsive',performance.now()-navStart<1800&&selectedNavigation.frames.every(f=>f.gpuMs<100),{ms:performance.now()-navStart,frames:selectedNavigation.frames});
  await call('view.set',{mode:'object'});await call('scene.select',{ids:[]});
  // Reproduce browser Ctrl+A on the real 64-owner fixture and count actual marker draws.
  await call('view.set',{camera,mode:'vertex',shading:'solid-isoparms'});const first=state.objects.find(n=>n.mesh);await page.locator('[data-id="'+first.id+'"] .ob-name').click();const browserStart=performance.now();await page.mouse.move(1180,120);await page.keyboard.press('Control+a');const browserSelection=await call('scene.inspect'),browserMs=performance.now()-browserStart;
  check('100M browser Ctrl+A draws the vertices of all 64 owners',browserSelection.stats.vertexDisplay.objects===64&&browserSelection.stats.vertexDisplay.vertices===state.stats.vertices&&browserMs<2500,{display:browserSelection.stats.vertexDisplay,browserMs,expected:state.stats.vertices});
  await call('view.set',{mode:'object',shading:'solid',camera});await call('scene.select',{ids:[]});
  if(pluginEnabled('3d-printer')){const printerStart=performance.now(),printer=await call('plugins.create',{plugin:'3d-printer'}),printerMs=performance.now()-printerStart;await call('scene.select',{ids:[]});await call('diagnostics.frame',{frames:6});const printerFrames=await call('diagnostics.frame',{frames:12}),printerGpu=stats(printerFrames.frames.map(f=>f.gpuMs)),printerCpu=stats(printerFrames.frames.map(f=>f.cpuMs));modes['printer-solid']={...printerFrames,gpu:printerGpu,cpu:printerCpu,elapsedMs:printerMs};
  check('Plugin warnings on 100M triangles have bounded completed/frame latency',printerMs<2500&&printerGpu.p95<500&&printerCpu.p95<50,{printerMs,gpu:printerGpu,cpu:printerCpu});await call('scene.delete',{ids:[printer.hash]});}
  console.log('[tests] 100M native editor operations');const editor=await heavyEditorChecks(page,state);checks.push(...editor.checks);modes.editor={timings:editor.timings};if(!editor.pass)throw Error(editor.error);
  return {pass:true,checks,modes};
 }catch(e){return {pass:false,checks,modes,error:e.stack};}
}
  return {heavyPerformanceChecks};
})();
export {heavyPerformanceChecks};

// --- cold-worker-parity-capture.mjs ---
const {instrumentColdWorkerParity, collectColdWorkerParity} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Test-only route instrumentation for four named constructions. Capture exact
// native double values before worker transfers, including -0 and sample order.



function instrumentColdWorkerParity(source,{hashes}={}){
 assert.ok(Array.isArray(hashes)&&hashes.length>0&&hashes.length<=8);
 const prefix='window.__coldWorkerParity={hashes:new Set('+JSON.stringify(hashes)+'),records:[]};\n',run="const run=(i,op,args={},transfers=[])=>call(group?'cold:'+group.id+':'+i:i,op,args,transfers);",prepare='function prepareSurfaceRequest(m){',prepared="if(m.completeSingle&&budget.threads===1){",init='active={data:m.data,cells:m.cells,quads:m.quads,params,samples};result=true;',batch='function buildBatch(state,indices){',cell='const order=[...new Set(cell.boundary.map(b=>b[1]))]';
 const buildCells='result=buildBatch(batchInput(m),m.indices)',combined=hasCode(source,buildCells);
 for(const marker of [run,prepare,prepared,combined?buildCells:init,batch,cell])assert.equal(countCode(source,marker),1,marker);
 // Watch each lane at the page boundary so old and current workers produce comparable captures.
 const main=`    const capture=window.__coldWorkerParity,watched=capture?.hashes.has(key.slice(0,32));
    const run=(i,op,args={},transfers=[])=>{const id=group?'cold:'+group.id+':'+i:i,promise=call(id,op,watched?{...args,__coldWorkerParity:true,completeParallel:false}:args,transfers);if(!watched)return promise;return promise.then(result=>{if(result?.__coldWorkerParity){const record=(kind,state)=>capture.records.push({key,lane:id,op:kind,state});if(op==='buildCells'){record('init',result.__coldWorkerParity.init);record('batch',result.__coldWorkerParity.batch);}else record(op,result.__coldWorkerParity);delete result.__coldWorkerParity;}const surface=op==='assemble'?result:result?.completed;if(surface?.indices)capture.records.push({key,lane:id,op:'assembledSurface',state:{indices:Array.from(surface.indices),vertices:Array.from(surface.vertices),faceRanges:surface.faceRanges,cellRanges:surface.cellRanges,token:surface.token,sourceAccuracy:surface.sourceAccuracy,report:surface.report}});return result;});};`;
 const worker=`function __coldWorkerSnapshot(state,m){return structuredClone({data:state.data,cells:state.cells,params:[...state.params],samples:[...state.samples],quads:state.quads,vertexOrder:Object.keys(state.data.vertices),segmentOrder:Object.keys(state.data.segments),generation:m.generation,threads:m.threads,suppliedDisplaySamples:m.displaySamples||null});}
function prepareSurfaceRequest(m){const result=__coldPrepareSurfaceRequest(m);if(m.__coldWorkerParity&&m.__coldSnapshot)result.__coldWorkerParity=m.__coldSnapshot;return result;}
function __coldPrepareSurfaceRequest(m){`;
 const batchWrapper="function buildBatch(state,indices){const result=__coldBuildBatch(state,indices);if(state.__coldWatched)result.__coldWorkerParity={cells:state.__coldCells.splice(0)};return result;}\nfunction __coldBuildBatch(state,indices){",cellCapture="if(state.__coldWatched)state.__coldCells.push({i,positions:Array.from(cell.positions),indices:Array.from(cell.indices),boundary:structuredClone(cell.boundary),report:Object.fromEntries(['builder','algorithm','sides','loops','triangles','boundary','interior','parameterization','qualityStage','limited','underresolved','probeBudget','probes'].map(key=>[key,cell.report[key]]))});";
 source=replaceCode(source,run,main);
 source=replaceCode(source,prepare,worker);
 source=replaceCode(source,prepared,'  if(m.__coldWorkerParity){state.__coldWatched=true;state.__coldCells=[];m.__coldSnapshot=__coldWorkerSnapshot(state,m);}\n'+prepared);
 source=replaceCode(source,batch,batchWrapper);
 source=replaceCode(source,cell,cellCapture+cell);
 if(combined){
  source=replaceCode(source,buildCells,`result=(()=>{const state=batchInput(m);if(!m.__coldWorkerParity)return buildBatch(state,m.indices);
    state.__coldWatched=true;state.__coldCells=[];const init=__coldWorkerSnapshot(state,m),rows=buildBatch(state,m.indices);
    rows.__coldWorkerParity={init,batch:rows.__coldWorkerParity};return rows;})()`);
 }else source=replaceCode(source,init,"active={data:m.data,cells:m.cells,quads:m.quads,params,samples};if(m.__coldWorkerParity){active.__coldWatched=true;active.__coldCells=[];}result=m.__coldWorkerParity?{__coldWorkerParity:__coldWorkerSnapshot(active,m)}:true;");
 const install='window.FrameSpline=(()=>{';assert.equal(countCode(source,install),1);return replaceCode(source,install,prefix+install);
}

async function collectColdWorkerParity(page){
 return page.evaluate(()=>{
  const capture=window.__coldWorkerParity;if(!capture)throw Error('Worker parity capture was not installed');const owners=[];
  for(const hash of capture.hashes){const n=frameNodeByHash(hash);if(!n)continue;const state=FrameSpline.states.get(n.id),sources=FrameSpline.generatorSources(n),inputs=sources.map(row=>frameEngine.splineOccurrenceInFrame(FrameSpline.states.get(row.node.id)?.data||row.node.splineData,row.node.nativeHash,n.nativeHash,row.instances)),inputPivots=sources.map(row=>frameEngine.splineOccurrencePivot(row.node.nativeHash,n.nativeHash,row.instances)),display=frameEngine.splineDisplays.get(hash);owners.push({hash,type:n.type,name:n.name,shape:FrameSpline.shape(n),data:state?.data,report:state?.report,inputs,inputPivots,display:display?{sameData:display.data===state?.data,samples:[...display.samples],edgeKeys:[...display.edgeKeys]}:null});}
  const bytes=FrameHash.values.encode({version:1,records:capture.records,owners});if(bytes.byteLength>64*1024*1024)throw Error('Focused worker parity capture exceeds 64 MiB');let binary='';for(let at=0;at<bytes.length;at+=32768)binary+=String.fromCharCode(...bytes.subarray(at,at+32768));return {base64:btoa(binary),bytes:bytes.byteLength,records:capture.records.length,owners:owners.map(n=>({hash:n.hash,name:n.name}))};
 });
}
  return {instrumentColdWorkerParity, collectColdWorkerParity};
})();
export {instrumentColdWorkerParity, collectColdWorkerParity};

// --- spline-codec-copy-browser.mjs ---
const {splineCodecCopyChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Test-only same-page control. The route flag lives inside splineTextBytes;
// replacing an encoder object would change the codec's decode identity cache.
async function splineCodecCopyChecks(page,metadata,{call,check,stage,measure,history,state}){
 const report={pass:false,series:[],packets:null},hash=metadata.handles.deepGroup;
 const capture=()=>page.evaluate(()=>{window.__zooCodecPackets=new Map();let bytes=0;for(const n of nodes){const shape=FrameSpline.shape(n);if(shape){const packet=FrameSpline.encodeShape(shape);__zooCodecPackets.set(n.nativeHash,packet);bytes+=packet.byteLength;}}return {records:__zooCodecPackets.size,bytes};});
 const verify=()=>page.evaluate(()=>{const mismatches=[];let records=0;for(const n of nodes){const shape=FrameSpline.shape(n);if(!shape)continue;records++;const packet=FrameSpline.encodeShape(shape),saved=__zooCodecPackets.get(n.nativeHash);if(!saved||packet.length!==saved.length||packet.some((b,i)=>b!==saved[i]))mismatches.push(n.nativeHash);}return {records,expected:__zooCodecPackets.size,mismatches:mismatches.slice(0,20),same:records===__zooCodecPackets.size&&!mismatches.length};});
 try{
  await stage('Spline UTF-8 cache full-packet identity control');await page.evaluate(()=>window.__zooSplineTextOrdinary=true);report.packets=await capture();await page.evaluate(()=>window.__zooSplineTextOrdinary=false);const identity=await verify();check('UTF-8 cache preserves every native authoring packet byte',identity.same,identity);
  const initial=(await state()).objects.length;
  for(const ordinary of [true,false]){
   const name=ordinary?'ordinary':'cached',times=[];await stage('Spline UTF-8 '+name+' native hierarchy copies');await page.evaluate(ordinary=>window.__zooSplineTextOrdinary=ordinary,ordinary);
   for(let round=0;round<3;round++){
    const copied=await measure('codec.'+name+'.copy',async()=>{const at=performance.now(),value=await call('scene.duplicate',{ids:[hash]});times.push(performance.now()-at);return value;});const count=(await state()).objects.length;check(name+' copy '+round+' creates native hierarchy owners',copied.objects.length>0&&count>initial,{roots:copied.objects.length,added:count-initial});await history('undo');check(name+' copy '+round+' Undo restores authored count',(await state()).objects.length===initial);const restored=await verify();check(name+' copy '+round+' Undo restores every original authoring byte',restored.same,restored);
   }
   report.series.push({name,ordinary,timesMs:times,medianMs:times.toSorted((a,b)=>a-b)[times.length>>1]});
  }
  report.pass=true;return report;
 }catch(error){report.error=error.stack;return report;}
 finally{await page.evaluate(()=>{window.__zooSplineTextOrdinary=false;delete window.__zooCodecPackets;}).catch(()=>{});}
}
  return {splineCodecCopyChecks};
})();
export {splineCodecCopyChecks};

// --- performance-engineering-workflows.mjs ---
const {zooLiveCoverageChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Targeted native workflows on the already-open engineering scene. The outer
// benchmark owns the isolated browser, source/fixture receipts and GPU profile.
const near=(a,b,tolerance=1e-7)=>a?.length===b?.length&&a.every((x,i)=>Math.abs(x-b[i])<=tolerance*Math.max(1,Math.abs(x),Math.abs(b[i])));
const same=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
const lengths=matrix=>[0,3,6].map(i=>Math.hypot(...matrix.slice(i,i+3)));
const distance=(a,b)=>Math.hypot(...a.map((v,i)=>v-b[i]));

async function zooLiveCoverageChecks(page,metadata,{call,check,stage,measure,history,state,get,originalCamera,tailOnly=false,gestureOnly=false,evaluationSnapshot=null}){
 if(tailOnly&&gestureOnly)throw Error('tailOnly and gestureOnly select different workflow subsets');
 const h=metadata.handles,report={pass:false,scope:gestureOnly?'One dense-child physical Move and exact Undo; not full workflow coverage.':tailOnly?'Targeted engineering tail: nested machining, Count and branch lifecycle. Physical gizmo cases skipped; not full application coverage.':'Targeted engineering live gestures, nested machining and branch lifecycle; not full application coverage.',tailOnly,gestureOnly,gestures:[],edits:[],handles:{},checks:[]};
 const verify=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,...detail===undefined?{}:{detail}});check(name,pass,detail);};
 const timed=(name,fn)=>measure('engineering.'+name,fn),undo=()=>history('undo');
 const sourceData=async hash=>(await call('spline.inspect',{id:hash})).data;
 const frame=hash=>page.evaluate(hash=>{const value=frameEngine.scene.records.get(FrameHash.address(hash,'matrix'))?.value;return value?Array.from(value):null;},hash);
 const historyState=()=>page.evaluate(()=>({undo:undoStack.length,redo:redoStack.length,uiUndo:frameUIUndoSequence.length,uiRedo:frameUIRedoSequence.length}));
 const recordStart=()=>page.evaluate(()=>{const r=window.__engineeringLive.recording={active:true,held:false,frames:[],seen:new Set([frameEngine.renderer.lastFrameRaw?.id]),start:performance.now()};const sample=()=>{if(!r.active)return;const f=frameEngine.renderer.lastFrameRaw;if(f&&!r.seen.has(f.id)){r.seen.add(f.id);r.frames.push({...f,wallMs:performance.now()-r.start,phase:r.held?'pointer-held':'settling'});}requestAnimationFrame(sample);};requestAnimationFrame(sample);});
 const recordStop=()=>page.evaluate(()=>{const r=window.__engineeringLive.recording;r.active=false;return {elapsedMs:performance.now()-r.start,frames:r.frames};});
 const captureResources=async allowed=>page.evaluate(allowed=>{const skip=new Set(allowed),refs=new Map();for(const m of frameEngine.scene.meshes){if(skip.has(m.hashId))continue;let rows=refs.get(m.hashId);if(!rows)refs.set(m.hashId,rows=[]);rows.push([m.positions,m.indices]);}window.__engineeringLive.resources=refs;return {owners:refs.size,meshes:[...refs.values()].reduce((n,a)=>n+a.length,0)};},allowed);
 const verifyResources=async label=>{const detail=await page.evaluate(()=>{const refs=window.__engineeringLive.resources,current=new Map();for(const m of frameEngine.scene.meshes){if(!refs.has(m.hashId))continue;let list=current.get(m.hashId);if(!list)current.set(m.hashId,list=[]);list.push(m);}const changed=[];for(const [hash,rows]of refs)if(rows.length!==current.get(hash)?.length||rows.some(([p,i])=>!current.get(hash)?.some(m=>m.positions===p&&m.indices===i)))changed.push(hash);return {owners:refs.size,changedCount:changed.length,changed:changed.slice(0,20)};});verify(label+' preserves unrelated geometry buffers',detail.owners>0&&detail.changedCount===0,detail);};
 // Authoring dependency closure is deliberately conservative: a changed child
 // affects its ancestor generators and any referenced ancestor subassemblies.
 const affected=(objects,ids)=>{const byHash=new Map(objects.map(n=>[n.hash,n])),refs=new Map();for(const n of objects)if(n.type==='instance'&&n.params?.object){let list=refs.get(n.params.object);if(!list)refs.set(n.params.object,list=[]);list.push(n.hash);}const found=new Set(),queue=[...ids];while(queue.length){const hash=queue.pop();if(found.has(hash))continue;found.add(hash);const n=byHash.get(hash);if(n?.parent)queue.push(n.parent);queue.push(...refs.get(hash)||[]);}return [...found];};
 const subtree=(objects,hash)=>{const children=new Map();for(const n of objects){let list=children.get(n.parent);if(!list)children.set(n.parent,list=[]);list.push(n.hash);}const found=[],queue=[hash];while(queue.length){const id=queue.pop();found.push(id);queue.push(...children.get(id)||[]);}return found;};
 const hasBuildErrors=objects=>objects.filter(n=>n.buildError).map(({hash,type,buildError})=>({hash,type,buildError}));
 const hitHandle=part=>page.evaluate(part=>{const state=frameEngine.gizmoState,handle=state?.handles.find(h=>h.part===part),hit=point=>document.elementFromPoint(...point)?.closest('[data-part]')?.dataset.part===part;let at=handle?.suggested;if(!at||!hit(at)){at=null;for(const el of document.querySelectorAll('#frame-gizmo [data-part="'+part+'"]')){const b=el.getBoundingClientRect();for(let y=b.top+1;y<b.bottom&&!at;y+=3)for(let x=b.left+1;x<b.right;x+=3)if(hit([x,y])){at=[x,y];break;}if(at)break;}}return at?{part,at,pivot:state.at,view:state.view,actual:document.elementFromPoint(...at)?.closest('[data-part]')?.dataset.part}:null;},part);
 const gestureChanged=(before,after,kind,isCage)=>{
  if(!isCage){if(!before||!after||near(before,after,1e-10))return false;const old=lengths(before),next=lengths(after);if(kind==='move')return near(before.slice(0,9),after.slice(0,9))&&!near(before.slice(9),after.slice(9),1e-10);if(kind==='rotate')return !near(before.slice(0,9),after.slice(0,9),1e-10)&&near(old,next);return old.some((v,i)=>Math.abs(v-next[i])>1e-8)&&near(old.map((v,i)=>next[i]/v),[next[0]/old[0],next[0]/old[0],next[0]/old[0]]);}
  const keys=Object.keys(before.vertices);if(!same(keys,Object.keys(after.vertices))||same(before,after))return false;const deltas=keys.map(k=>after.vertices[k].map((v,i)=>v-before.vertices[k][i]));if(kind==='move')return deltas.every(d=>near(d,deltas[0]));const origin=keys[0],ratios=keys.slice(1).map(k=>[distance(before.vertices[origin],before.vertices[k]),distance(after.vertices[origin],after.vertices[k])]).filter(([a])=>a>1e-8).map(([a,b])=>b/a);return ratios.length>0&&(kind==='rotate'?ratios.every(r=>Math.abs(r-1)<1e-6):Math.abs(ratios[0]-1)>1e-7&&ratios.every(r=>Math.abs(r-ratios[0])<1e-6));
 };
 let initial,objects,fabricated;
 await page.evaluate(()=>{window.__engineeringLive={downs:[],resources:null,recording:null};const listener=e=>{const part=e.target.closest?.('[data-part]')?.dataset.part;if(part)window.__engineeringLive.downs.push({part,button:e.button});};window.__engineeringLive.listener=listener;window.addEventListener('pointerdown',listener,true);});
 try{
  initial=await state();objects=initial.objects;
  const byHash=new Map(objects.map(n=>[n.hash,n])),fabricatedCandidates=objects.filter(n=>n.type==='instance'&&/^Referenced fabricated part /.test(n.name)&&['group','spline_patch','boolean','extrude','sweep','lathe'].includes(byHash.get(n.params?.object)?.type));fabricated=fabricatedCandidates.find(n=>byHash.get(n.params.object)?.type==='group')||fabricatedCandidates[0];
  verify('Engineering fixture contains a real fabricated source Instance',!!fabricated,{hash:fabricated?.hash,name:fabricated?.name,source:fabricated?.params?.object,sourceType:byHash.get(fabricated?.params?.object)?.type});
  verify('Engineering fixture exposes dense child and nested Boolean handles',!!h.denseChildSpline&&!!h.deepBoolean&&!!h.deepGroup);
  report.handles={denseChild:h.denseChildSpline,fabricatedInstance:fabricated.hash,fabricatedSource:fabricated.params.object,deepBoolean:h.deepBoolean,deepGroup:h.deepGroup};
  if(!tailOnly)await stage(gestureOnly?'Targeted dense child physical Move':'Targeted dense child and fabricated Instance physical gizmo PSR');
  for(const target of tailOnly?[]:gestureOnly?[{label:'denseChild',hash:h.denseChildSpline,cage:true}]:[{label:'denseChild',hash:h.denseChildSpline,cage:true},{label:'fabricatedInstance',hash:fabricated.hash,cage:false}]){
   const baseline=target.cage?await sourceData(target.hash):await frame(target.hash),parent=byHash.get(target.hash)?.parent,parentPivot=parent?(await get(parent)).pivot:null,allowed=target.cage?affected(objects,[target.hash]):[];
   for(const operation of gestureOnly?[{kind:'move',part:'move0'}]:[{kind:'move',part:'move0'},{kind:'rotate',part:'rotate2'},{kind:'scale',part:'scale'},{kind:'move',part:'move0',cancel:true}]){
    await call('view.set',{index:2,single:true,mode:target.cage?'vertex':'object',coordinates:'world',snap:false,quantize:false,pivot:false,shading:'solid-isoparms',focus:target.hash});
    await call('scene.select',{ids:[target.hash],mode:target.cage?'vertex':'object',...target.cage?{components:Object.keys(baseline.vertices)}:{}});await call('diagnostics.frame',{frames:2});
    const handle=await hitHandle(operation.part),label=target.label+'.'+operation.kind+(operation.cancel?'.cancel':'');report.activeCase=label;verify(label+' uses the actual requested hittable gizmo part',handle?.actual===operation.part,handle);
    const before=target.cage?await sourceData(target.hash):await frame(target.hash),historyBefore=await historyState(),beforeCamera=(await call('view.set',{})).camera;await captureResources(allowed);
    const end=operation.kind==='rotate'?(()=>{const [x,y]=handle.at.map((v,i)=>v-handle.pivot[i]),angle=.28;return [handle.pivot[0]+x*Math.cos(angle)-y*Math.sin(angle),handle.pivot[1]+x*Math.sin(angle)+y*Math.cos(angle)];})():handle.at.map((v,i)=>v+(operation.kind==='scale'?(i?-32:32):(i?0:38)));
    let during,recording;const evaluationBefore=evaluationSnapshot?await evaluationSnapshot(label+'.before',true):null;
    await recordStart();
    await timed('gizmo.'+label,async()=>{
     await page.mouse.move(...handle.at);const downs=await page.evaluate(()=>__engineeringLive.downs.length);await page.mouse.down();await page.waitForFunction(()=>frameEngine.transforming,{},{timeout:30000});
     const down=await page.evaluate(index=>{__engineeringLive.recording.held=true;return __engineeringLive.downs[index];},downs);verify(label+' starts the requested native pointer operation',down?.part===operation.part&&down.button===0,down);
     await page.mouse.move(...end,{steps:16});await page.waitForFunction(({hash,cage,before})=>{const n=nodes.find(n=>n.nativeHash===hash),value=cage?n?.splineData:frameEngine.scene.records.get(FrameHash.address(hash,'matrix'))?.value;return frameEngine.transforming&&JSON.stringify(cage?value:value?Array.from(value):null)!==JSON.stringify(before);},{hash:target.hash,cage:target.cage,before},{timeout:120000});
     during=target.cage?await page.evaluate(hash=>structuredClone(nodes.find(n=>n.nativeHash===hash).splineData),target.hash):await frame(target.hash);
     await page.waitForFunction(()=>__engineeringLive.recording.frames.some(f=>f.phase==='pointer-held'),{},{timeout:30000});await page.evaluate(()=>__engineeringLive.recording.held=false);if(operation.cancel)await page.keyboard.press('Escape');await page.mouse.up();await page.waitForFunction(()=>!frameEngine.transforming,{},{timeout:120000});await call('diagnostics.frame',{frames:1});await page.evaluate(()=>frameEngine.renderer.device.queue.onSubmittedWorkDone());
    });recording=await recordStop();const evaluationAfter=evaluationSnapshot?await evaluationSnapshot(label+'.after'):null;
    verify(label+' changes the expected authored PSR while the pointer is held',gestureChanged(before,during,operation.kind,target.cage));
    verify(label+' records real live native frames',recording.frames.some(f=>f.phase==='pointer-held')&&recording.frames.every(f=>Number.isFinite(f.cpuMs)&&Number.isFinite(f.gpuMs)),{frames:recording.frames.length,pointerHeldFrames:recording.frames.filter(f=>f.phase==='pointer-held').length,elapsedMs:recording.elapsedMs});
    verify(label+' preserves the camera during object/control drag',near(beforeCamera,(await call('view.set',{})).camera));
    await verifyResources(label);
    if(operation.cancel){const after=target.cage?await sourceData(target.hash):await frame(target.hash);verify(label+' restores exact authoring without history',same(before,after)&&same(historyBefore,await historyState()));}
    else{const after=target.cage?await sourceData(target.hash):await frame(target.hash);verify(label+' commits its previewed authoring',same(during,after));await undo();verify(label+' Undo restores exact source/frame',same(before,target.cage?await sourceData(target.hash):await frame(target.hash)));await verifyResources(label+' Undo');}
    if(parentPivot)verify(label+' preserves its parent pivot',near(parentPivot,(await get(parent)).pivot));report.gestures.push({target:target.hash,label,kind:operation.kind,part:operation.part,cancel:!!operation.cancel,recording,...evaluationSnapshot?{evaluationBefore,evaluationAfter}:{}});
   }
   verify(target.label+(gestureOnly?' physical Move':' complete PSR matrix')+' leaves original authoring exact',same(baseline,target.cage?await sourceData(target.hash):await frame(target.hash)));
  }
  if(gestureOnly){report.pass=report.checks.every(c=>c.pass);delete report.activeCase;return report;}
  await stage('Targeted nested Boolean source and unrelated Count publication');
  await call('view.set',{mode:'object',index:0,single:true,camera:originalCamera,shading:'solid'});await call('scene.select',{ids:[]});
  const machining=subtree(objects,h.deepBoolean),profileLocation=await page.evaluate(hashes=>{const branch=new Set(hashes);for(const cut of nodes.filter(n=>branch.has(n.nativeHash)&&n.type==='extrude'))for(const {node:source,instances}of FrameSpline.generatorSources(cut)){if(source.type!=='spline'||!source.splineData)continue;const data=source.splineData,analysis=FrameGeometry.K().analyzeOutline(data,Object.keys(data.segments));if(analysis.ok&&analysis.chains.length&&analysis.chains.every(c=>c.closed))return {cutter:cut.nativeHash,profile:source.nativeHash,instances:instances.map(n=>n.nativeHash)};}return null;},machining),cut=objects.find(n=>n.hash===profileLocation?.cutter),profile=objects.find(n=>n.hash===profileLocation?.profile);verify('Nested Boolean has an authored cutter profile',!!cut&&!!profile,{cutter:cut?.hash,profile:profile?.hash,instancePath:profileLocation?.instances,sharedSource:!!profile&&!machining.includes(profile.hash),descendants:machining.length-1});report.activeCase='deepBoolean.cutterProfile';
  const cutBefore=await sourceData(profile.hash),cutAfter=structuredClone(cutBefore),vertex=Object.keys(cutAfter.vertices)[0],booleanBefore=await call('diagnostics.mesh',{id:h.deepBoolean,geometry:true});cutAfter.vertices[vertex][0]+=.2;
  await captureResources(affected(objects,[profile.hash]));await page.evaluate(hash=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===hash&&!m.replicaMatrix);__engineeringLive.booleanBuffers=[m?.positions,m?.indices];},h.deepBoolean);
  await timed('deepBoolean.cutterProfile',()=>call('spline.replace',{id:profile.hash,data:cutAfter}));let updated=await state(),booleanAfter=await call('diagnostics.mesh',{id:h.deepBoolean,geometry:true});verify('Nested Boolean cutter edit settles without build errors',hasBuildErrors(updated.objects).length===0,hasBuildErrors(updated.objects));verify('Nested Boolean publishes changed result geometry',booleanBefore.positionsSHA256!==booleanAfter.positionsSHA256&&await page.evaluate(hash=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===hash&&!m.replicaMatrix);return !!m&&(m.positions!==__engineeringLive.booleanBuffers[0]||m.indices!==__engineeringLive.booleanBuffers[1]);},h.deepBoolean),{before:booleanBefore.positionsSHA256,after:booleanAfter.positionsSHA256});await verifyResources('Nested Boolean cutter edit');await undo();verify('Nested Boolean cutter Undo restores its exact controls',same(cutBefore,await sourceData(profile.hash)));verify('Nested Boolean Undo restores its exact generated positions',(await call('diagnostics.mesh',{id:h.deepBoolean,geometry:true})).positionsSHA256===booleanBefore.positionsSHA256);await verifyResources('Nested Boolean cutter Undo');report.edits.push({kind:'deepBoolean.cutterProfile',hash:profile.hash,owner:h.deepBoolean,cutter:cut.hash,instancePath:profileLocation.instances});
  report.activeCase='cloner.count';const cloner=await get(h.cloner),countKey=cloner.params.type==='matrix'?'count x':'count',countBefore=cloner.params[countKey];verify('Existing count-edit source exposes its native count',Number.isInteger(countBefore),{hash:cloner.hash,key:countKey,value:countBefore});await captureResources(affected(objects,subtree(objects,cloner.hash)));
  await timed('cloner.count',()=>call('scene.update',{id:cloner.hash,params:{[countKey]:countBefore+1}}));verify('Independent Count edit preserves the nested Boolean and all unrelated buffers',(await get(cloner.hash)).params[countKey]===countBefore+1);await verifyResources('Independent Count edit');await undo();verify('Count Undo restores the native parameter',(await get(cloner.hash)).params[countKey]===countBefore);await verifyResources('Independent Count Undo');report.edits.push({kind:'independentCloner.count',hash:cloner.hash,key:countKey,limitation:'Frozen nested machining subtree has no Cloner; nested Cloner/Symmetry/Boolean Count semantics are covered by scoped-replica-sync-browser.'});
  await stage('Targeted real subassembly deletion, reparent and Undo');
  const branch=subtree(objects,h.deepGroup),branchBefore=objects.filter(n=>branch.includes(n.hash)),beforeCount=objects.length;verify('Target branch contains a real multi-owner engineering subassembly',branch.length>50,{owners:branch.length,name:byHash.get(h.deepGroup)?.name});
  report.activeCase='deepGroup.delete';await captureResources(affected(objects,branch));await timed('deepGroup.delete',()=>call('scene.delete',{ids:[h.deepGroup]}));let after=await state();verify('Subassembly Delete removes exactly its authored branch',after.objects.length===beforeCount-branch.length&&branch.every(hash=>!after.objects.some(n=>n.hash===hash)));await verifyResources('Subassembly Delete');report.activeCase='deepGroup.delete.undo';await undo();after=await state();verify('Subassembly Delete Undo restores every original owner and frame',after.objects.length===beforeCount&&branchBefore.every(old=>{const n=after.objects.find(n=>n.hash===old.hash);return n&&n.parent===old.parent&&n.type===old.type&&n.name===old.name&&same(n.params,old.params)&&near(n.matrix,old.matrix)&&near(n.worldMatrix,old.worldMatrix);}));await verifyResources('Subassembly Delete Undo');
  const targetParent=objects.find(n=>n.hash===h.group&&!branch.includes(n.hash));report.activeCase='deepGroup.reparent';verify('Reparent uses a distinct existing engineering parent',!!targetParent);await captureResources([]);await timed('deepGroup.reparent',()=>call('scene.update',{id:h.deepGroup,parent:targetParent.hash}));after=await state();verify('Reparent preserves every descendant world affine frame',after.objects.find(n=>n.hash===h.deepGroup)?.parent===targetParent.hash&&branchBefore.every(old=>near(old.worldMatrix,after.objects.find(n=>n.hash===old.hash)?.worldMatrix)));await verifyResources('Subassembly Reparent');report.activeCase='deepGroup.reparent.undo';await undo();after=await state();verify('Reparent Undo restores exact parent and local/world frames',branchBefore.every(old=>{const n=after.objects.find(n=>n.hash===old.hash);return n&&n.parent===old.parent&&same(n.matrix,old.matrix)&&near(n.worldMatrix,old.worldMatrix);}));await verifyResources('Subassembly Reparent Undo');verify('Targeted engineering workflows leave all native generators healthy',hasBuildErrors(after.objects).length===0,hasBuildErrors(after.objects));report.edits.push({kind:'deepGroup.lifecycle',hash:h.deepGroup,owners:branch.length,reparentTarget:targetParent.hash});
  report.pass=report.checks.every(c=>c.pass);delete report.activeCase;return report;
 }catch(error){report.error=error.stack;return report;}finally{
  await page.mouse.up().catch(()=>{});await page.keyboard.press('Escape').catch(()=>{});await page.evaluate(()=>{const r=window.__engineeringLive;if(r){if(r.recording)r.recording.active=false;window.removeEventListener('pointerdown',r.listener,true);}delete window.__engineeringLive;}).catch(()=>{});await call('scene.select',{ids:[]}).catch(()=>{});await call('view.set',{index:0,single:true,mode:'object',camera:originalCamera,shading:'solid-isoparms',snap:false,quantize:false,pivot:false}).catch(()=>{});
 }
}
  return {zooLiveCoverageChecks};
})();
export {zooLiveCoverageChecks};

// --- performance-zoo-10k-operations.mjs ---
const {zooAdditionalOperationChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Additional native editor operations in the same full 10k workload. Every edit
// is restored through normal Undo before the fixture is exported or reopened.
const near=(a,b)=>a?.length===b?.length&&a.every((x,i)=>Math.abs(x-b[i])<1e-7*Math.max(1,Math.abs(x),Math.abs(b[i])));

async function zooAdditionalOperationChecks(page,metadata,{call,check,stage,measure,history,state,get,frameSample,originalCamera}){
 const h=metadata.handles,sourceData=async hash=>(await call('spline.inspect',{id:hash})).data;
 const schema=await page.evaluate(()=>Object.fromEntries(frameAI.listTools().filter(t=>['spline.lineCut','spline.outline','geometry.bevel','edit.copy','edit.paste'].includes(t.name)).map(t=>[t.name,t.schema||t.inputSchema])));
 for(const name of ['spline.lineCut','spline.outline','geometry.bevel','edit.copy','edit.paste'])check('Current API exposes '+name,Object.hasOwn(schema,name));
 check('Benchmark uses DPR1',await page.evaluate(()=>devicePixelRatio===1));
 await stage('All six shading modes and single/quad layout');
 await call('scene.select',{ids:[]});
 for(const shading of ['solid','wireframe','solid-wire','isoparms','solid-isoparms','off']){
  await measure('view.shading.'+shading,()=>call('view.set',{index:0,single:true,camera:originalCamera,mode:'object',shading}));await frameSample('allModes.'+shading,4);
 }
 await measure('view.quad',()=>call('view.set',{index:0,single:false,shading:'solid-isoparms'}));check('Native quad layout is active',!(await call('view.set',{})).single);await frameSample('quad',4);
 await measure('view.single',()=>call('view.set',{index:0,single:true,camera:originalCamera,shading:'solid-isoparms'}));

 await stage('Native viewport click and Alt marquee');
 await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:h.primitive});await call('scene.select',{ids:[]});
 const primitive=await get(h.primitive),at=(await call('view.project',{point:primitive.bounds.center})).screen;
 await measure('selection.nativeClick',async()=>{await page.mouse.click(...at);await call('diagnostics.frame',{frames:1});});check('Native viewport click selects its visible primitive',(await state()).selection.objects.includes(h.primitive));
 await call('scene.select',{ids:[]});const rect=await page.locator('#frame-engine-canvas').boundingBox();
 await measure('selection.nativeMarquee',async()=>{await page.keyboard.down('Alt');try{await page.mouse.move(rect.x+12,rect.y+12);await page.mouse.down();await page.mouse.move(rect.x+rect.width-12,rect.y+rect.height-12,{steps:12});await page.mouse.up();}finally{await page.keyboard.up('Alt');}await call('diagnostics.frame',{frames:1});});check('Native marquee selects visible owners',(await state()).selection.objects.includes(h.primitive));
 await call('scene.select',{ids:[h.primitive]});const visibleBefore=(await state()).objects.map(n=>[n.hash,n.visible]);await measure('view.solo.enable',()=>call('view.solo',{enabled:true}));check('Solo isolates the current selection',(await state()).view.solo);await measure('view.solo.disable',()=>call('view.solo',{enabled:false}));check('Solo leaves authored visibility unchanged',JSON.stringify((await state()).objects.map(n=>[n.hash,n.visible]))===JSON.stringify(visibleBefore));

 await stage('Objects Browser folding and scrolling');
 await call('scene.select',{ids:[]});
 const ancestry=await page.evaluate(hash=>{const byHash=new Map(nodes.map(n=>[n.nativeHash,n])),byId=new Map(nodes.map(n=>[n.id,n])),chain=[];for(let n=byHash.get(hash);n;n=byId.get(n.parent))chain.push({id:n.id,folded:n.folded});return chain.reverse();},h.densePatch);
 for(const n of ancestry){const button=page.locator('#row-'+n.id+' [data-action="fold"]');if(await button.count()&&await page.locator('#row-'+n.id).getAttribute('aria-expanded')==='false')await measure('browser.expand',()=>button.click());}
 const browser=page.locator('#obScroll');await browser.evaluate(e=>e.scrollTop=0);const browserRect=await browser.boundingBox(),beforeScroll=await browser.evaluate(e=>({top:e.scrollTop,height:e.clientHeight,total:e.scrollHeight}));check('Expanded dense Patch exposes a scrollable native hierarchy',beforeScroll.total>beforeScroll.height,beforeScroll);
 await measure('browser.scroll',async()=>{await page.mouse.move(browserRect.x+browserRect.width*.5,browserRect.y+browserRect.height*.5);await page.mouse.wheel(0,650);await page.waitForFunction(()=>document.querySelector('#obScroll').scrollTop>0);});check('Browser wheel changes native scroll position',await browser.evaluate(e=>e.scrollTop>0));
 await browser.evaluate(e=>e.scrollTop=0);
 for(const n of ancestry.toReversed()){const row=page.locator('#row-'+n.id),button=row.locator('[data-action="fold"]');if(n.folded&&await button.count()&&await row.getAttribute('aria-expanded')==='true')await measure('browser.collapse',()=>button.click());}

 await stage('Selected child spline controls: Position, Rotation and Size');
 const child=h.denseChildSpline,original=await sourceData(child),controls=Object.keys(original.vertices);
 for(const [label,channel,axis,value]of [['position','position',0,100],['rotation','rotation',2,17],['scale','size',0,80]]){
  await call('scene.select',{ids:[child],mode:'vertex',components:controls});
  await measure('components.transform.'+label,()=>call('transform.set',{channel,axis,value,coordinates:'object'}));check('Child control '+label+' changes the authored cage',JSON.stringify(await sourceData(child))!==JSON.stringify(original));await history('undo');check('Child control '+label+' Undo restores exact cage',JSON.stringify(await sourceData(child))===JSON.stringify(original));
 }

 await stage('Native cubic split, Outline, Bevel, Line Cut and tangents');
 const curve=h.freeSpline,curveBefore=await sourceData(curve),segment=Object.keys(curveBefore.segments)[0],mid=await page.evaluate(({data,segment})=>{const K=FrameSpline.K();return K.cubicPoint(K.segmentPoints(data,segment),.47);},{data:curveBefore,segment});
 await call('view.set',{index:2,single:true,mode:'vertex',shading:'isoparms',focus:curve});await call('scene.select',{ids:[curve],mode:'vertex',components:[]});const splitAt=(await call('view.project',{id:curve,point:mid})).screen;
 await measure('spline.split.nativeCtrlClick',async()=>{await page.keyboard.down('Control');try{await page.mouse.click(...splitAt);}finally{await page.keyboard.up('Control');}await call('diagnostics.frame',{frames:1});});const split=await sourceData(curve);check('Native Ctrl-click splits the original cubic once',Object.keys(split.vertices).length===Object.keys(curveBefore.vertices).length+1&&Object.keys(split.segments).length===Object.keys(curveBefore.segments).length+1);await history('undo');check('Native split Undo restores the exact cubic cage',JSON.stringify(await sourceData(curve))===JSON.stringify(curveBefore));
 await measure('spline.outline',()=>call('spline.outline',{id:curve,distance:.5,segments:Object.keys(curveBefore.segments)}));check('Outline changes native source geometry',JSON.stringify(await sourceData(curve))!==JSON.stringify(curveBefore));await history('undo');check('Outline Undo restores exact cage',JSON.stringify(await sourceData(curve))===JSON.stringify(curveBefore));
 const bevelBefore=await sourceData(child),corner=Object.keys(bevelBefore.vertices).find(v=>Object.values(bevelBefore.segments).filter(e=>e.a===v||e.b===v).length===2);check('Dense child has a native corner eligible for Bevel',!!corner);
 await measure('spline.bevel',()=>call('geometry.bevel',{id:child,size:.25,vertices:[corner],round:true}));check('Bevel changes the selected native child corner',JSON.stringify(await sourceData(child))!==JSON.stringify(bevelBefore));await history('undo');check('Bevel Undo restores exact dense child cage',JSON.stringify(await sourceData(child))===JSON.stringify(bevelBefore));
 await call('view.set',{index:2,single:true,shading:'isoparms',mode:'vertex',focus:curve});await call('scene.select',{ids:[curve],mode:'vertex',components:[]});
 const xs=Object.values(curveBefore.vertices).map(p=>p[0]),ys=Object.values(curveBefore.vertices).map(p=>p[1]),cx=(Math.min(...xs)+Math.max(...xs))/2,cy=(Math.min(...ys)+Math.max(...ys))/2+.7,radius=Math.max(...xs)-Math.min(...xs),line=await Promise.all([[cx-radius,cy,0],[cx+radius,cy,0]].map(point=>call('view.project',{id:curve,point}).then(r=>r.screen)));
 const cut=await measure('spline.lineCut',()=>call('spline.lineCut',{id:curve,line,visibleOnly:false}));check('Line Cut intersects and subdivides the native cubic cage',cut.changed&&Object.keys((await sourceData(curve)).vertices).length>Object.keys(curveBefore.vertices).length,cut);await history('undo');check('Line Cut Undo restores exact cubic controls',JSON.stringify(await sourceData(curve))===JSON.stringify(curveBefore));
 await measure('spline.tangents',()=>call('spline.tangents',{id:curve,vertices:Object.keys(curveBefore.vertices),action:'hard'}));check('Hard Tangents changes the cubic source',JSON.stringify(await sourceData(curve))!==JSON.stringify(curveBefore));await history('undo');check('Tangent Undo restores exact authored handles',JSON.stringify(await sourceData(curve))===JSON.stringify(curveBefore));

 await stage('Hierarchy clipboard, generator enable and Instance reference edits');
 await call('view.set',{mode:'object',index:0,single:true,camera:originalCamera,shading:'solid'});await call('scene.select',{ids:[h.deepGroup]});const beforeCopy=await state();
 const codecStats={},codecMeasured=async(name,fn)=>{
  await page.evaluate(()=>{const stats={shapeCalls:0,shapeBytes:0,shapeMs:0,types:{},textCalls:0,textBytes:0,textMs:0},shape=FrameSpline.encodeShape,text=TextEncoder.prototype.encode;window.__zooCodecStats=stats;window.__zooCodecRestore={shape,text};FrameSpline.encodeShape=function(s){const t=performance.now(),bytes=shape.apply(this,arguments);stats.shapeCalls++;stats.shapeBytes+=bytes.byteLength;stats.shapeMs+=performance.now()-t;stats.types[s?.type]=(stats.types[s?.type]||0)+1;return bytes;};TextEncoder.prototype.encode=function(){const t=performance.now(),bytes=text.apply(this,arguments);stats.textCalls++;stats.textBytes+=bytes.byteLength;stats.textMs+=performance.now()-t;return bytes;};});
  let result,stats;try{result=await measure(name,fn);}finally{stats=await page.evaluate(()=>{const r=__zooCodecRestore;FrameSpline.encodeShape=r.shape;TextEncoder.prototype.encode=r.text;return __zooCodecStats;});}
  codecStats[name]=stats;console.log('[zoo-codec] '+JSON.stringify({name,...stats}));return result;
 };
 await codecMeasured('clipboard.copy.hierarchy',()=>call('edit.copy'));const pasted=await codecMeasured('clipboard.paste.hierarchy',()=>call('edit.paste'));check('Native clipboard pastes independent hierarchy owners',pasted.objects.length>0&&pasted.objects.every(n=>!beforeCopy.objects.some(old=>old.hash===n.hash)),codecStats);await history('undo');check('Clipboard Paste Undo restores the exact authored count',(await state()).objects.length===beforeCopy.objects.length);
 const extrudeBefore=await get(h.extrude);await measure('generator.disable',()=>call('scene.update',{id:h.extrude,enabled:false}));check('Generator can be disabled natively',!(await get(h.extrude)).enabled);await history('undo');check('Generator enable Undo restores authored state',(await get(h.extrude)).enabled===extrudeBefore.enabled);
 const instanceBefore=await get(h.instance);await measure('instance.reference',()=>call('scene.update',{id:h.instance,params:{object:h.primitive}}));const instanceAfter=await get(h.instance);check('Instance reference changes without changing occurrence affine frame',instanceAfter.params.object===h.primitive&&near(instanceBefore.matrix,instanceAfter.matrix));await history('undo');check('Instance reference Undo restores original dependency',(await get(h.instance)).params.object===instanceBefore.params.object);

 await stage('Native material numeric edit and texture upload');
 const materialUid=h.texturedMaterial||h.material,materialBefore=(await state()).materials.find(m=>m.uid===materialUid),index=await page.evaluate(uid=>materials.findIndex(m=>m.uid===uid),materialUid);
 await page.locator('#tabMaterials').click();await page.locator('[data-material="'+index+'"] canvas').click();await page.locator('#tabMaterialMgr').click();
 const roughness=materialBefore.rough===37?38:37;await measure('material.numeric',async()=>{await page.locator('#inpRough').fill(String(roughness));await page.locator('#inpRough').press('Enter');await call('diagnostics.frame',{frames:1});});check('Material numeric editor updates the native material',(await state()).materials.find(m=>m.uid===materialUid).rough===roughness);await history('undo');check('Material numeric Undo restores original scalar',(await state()).materials.find(m=>m.uid===materialUid).rough===materialBefore.rough);
 const image=await page.evaluate(()=>{const canvas=document.createElement('canvas');canvas.width=canvas.height=16;const ctx=canvas.getContext('2d');ctx.fillStyle='#d63e79';ctx.fillRect(0,0,16,16);return canvas.toDataURL('image/png').split(',')[1];});
 await measure('texture.upload',()=>call('material.texture',{material:materialUid,slot:'baseColor',base64:image,name:'Zoo editor regression texture.png'}));check('Texture upload replaces the edited material asset',(await state()).materials.find(m=>m.uid===materialUid).colorAsset!==materialBefore.colorAsset);await history('undo');check('Texture Undo restores original image identity',(await state()).materials.find(m=>m.uid===materialUid).colorAsset===materialBefore.colorAsset);
 if(h.densePatch&&h.denseChildSpline){
  await stage('Dense multi-source Patch cell material assignment');const before=await get(h.densePatch);await page.evaluate(hash=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===hash&&!m.replicaMatrix);window.__zooMaterialGeometry={positions:m.positions,indices:m.indices};},h.densePatch);
  await measure('components.cell',()=>call('scene.select',{ids:[h.denseChildSpline],mode:'polygon',components:['cell:0']}));await measure('material.assign.cell',()=>call('material.assign',{id:h.denseChildSpline,material:materialUid,selection:true}));const after=await get(h.densePatch);check('Cell material assignment changes only its native material tags',JSON.stringify(after.tags)!==JSON.stringify(before.tags)&&after.sources.length===before.sources.length);check('Cell material assignment retains native geometry buffers',await page.evaluate(hash=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===hash&&!m.replicaMatrix),old=__zooMaterialGeometry;window.__zooMaterialGeometry=null;return m.positions===old.positions&&m.indices===old.indices;},h.densePatch));await history('undo');check('Cell material Undo restores every original material tag',JSON.stringify((await get(h.densePatch)).tags)===JSON.stringify(before.tags));
 }
 await page.locator('#tabAttributes').click();await call('scene.select',{ids:[]});await call('view.set',{index:0,single:true,mode:'object',camera:originalCamera,shading:'solid-isoparms'});
}
  return {zooAdditionalOperationChecks};
})();
export {zooAdditionalOperationChecks};

// --- performance-zoo-10k.mjs ---
const {distribution, zooPerformanceChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Standalone hardware benchmark: --count=1000|10000, or --scene=...hash with
// sibling JSON metadata (--metadata=... overrides it). --phase=frames,
// operations, additional or all. --profile records native main-thread CPU
// profiles; --compare=...json compares identical fixture bytes only. Every run
// snapshots its HTML source. --save-scene=...hash exports a framed native scene.
// --verify-saved-scene reopens exported bytes after normal timing and replaces
// the output only after exact owner/material/geometry/camera checks pass.
// To stop one owned run safely, write a reason to its report's ".stop" file.
//
// Run from the checkout root. Default DPR is 1; --source=...html selects an
// immutable application snapshot, otherwise this checkout's index.html is used.
// A final engineering workload can be run with:
// node tests/performance-zoo-10k.mjs --headless
//   --scene=tests/scenes/engineering-zoo-10k.hash --phase=all --frames=16 --rounds=1
//   --profile --initial-renderer-control --renderer-compare=<original-renderer.json>
//   --live-coverage --gizmo-target=sceneRoot,primitive --allocation-profile
//   --gc-diagnostic --label=engineering-final --save-scene=<framed-authoring.hash>
// Renderer control reports use the initial HASH camera and never call mutating
// editor APIs; the main ALL report uses its separately recorded framed camera.
// --phase=renderer measures those camera-matched frames/navigation on its own.
// --phase=capture performs only readiness/final frames for diagnostic runs.
// --phase=targeted measures framed Solid/Iso frames, one unchanged flush,
// one dense-child numeric Move/Undo and one physical Move/Undo. A recorded
// --renderer-camera=<factorial-report.json> makes the initial framing exact.
// --allocation-profile reports actual tracked GPU labels and history ownership.
// Forced GC runs only after normal workflow timing/export and is marked diagnostic.
// --geometry-digests reads all canonical GPU meshes after normal timing;
// --geometry-ids=a,b narrows this to explicit hashes; --geometry-raw also saves
// temporary-readback binaries and authoring cages. --worker-parity adds lossless
// test-only worker snapshots for those hashes. These captures are not gain tests.
const resultDirectory=new URL('./results/',import.meta.url);
const digest=bytes=>createHash('sha256').update(bytes).digest('hex');
function distribution(values){
 const sorted=values.filter(Number.isFinite).toSorted((a,b)=>a-b);
 return {samples:sorted.length,median:sorted.length?sorted[sorted.length>>1]:null,p95:sorted.length?sorted[Math.min(sorted.length-1,Math.floor(sorted.length*.95))]:null,max:sorted.at(-1)??null};
}
const near=(a,b,tolerance=1e-7)=>!!a&&!!b&&a.length===b.length&&a.every((x,i)=>Math.abs(x-b[i])<=tolerance*Math.max(1,Math.abs(x),Math.abs(b[i])));
function compareReports(before,after){
 if(before.fixtureSHA256!==after.fixtureSHA256)return {comparable:false,reason:'Fixture SHA-256 differs',beforeFixtureSHA256:before.fixtureSHA256,afterFixtureSHA256:after.fixtureSHA256};
 if((before.phase==='renderer'||after.phase==='renderer')&&(before.phase!==after.phase||!near(before.camera,after.camera)||!near(before.rendererOnly?.initialNativeCamera,after.rendererOnly?.initialNativeCamera)))return {comparable:false,reason:'Renderer-only comparison requires matching phases and normalized/native initial cameras',beforeCamera:before.camera,afterCamera:after.camera,beforeNativeCamera:before.rendererOnly?.initialNativeCamera,afterNativeCamera:after.rendererOnly?.initialNativeCamera};
 const ratio=(a,b)=>Number.isFinite(a)&&Number.isFinite(b)&&b>0?{beforeMs:b,afterMs:a,speedup:b/a}:null;
 const groups={};
 for(const row of after.operations.filter(x=>x.completed!==false)){const old=before.operations.filter(x=>x.name===row.name&&x.completed!==false);if(!old.length||groups[row.name])continue;groups[row.name]=ratio(distribution(after.operations.filter(x=>x.name===row.name&&x.completed!==false).map(x=>x.ms)).median,distribution(old.map(x=>x.ms)).median);}
 return {comparable:true,sourceSHA256:before.sourceSHA256,operations:groups,frames:Object.fromEntries(Object.entries(after.frames).flatMap(([name,row])=>before.frames?.[name]?[[name,{cpu:ratio(row.cpu.median,before.frames[name].cpu.median),gpu:ratio(row.gpu.median,before.frames[name].gpu.median)}]]:[]))};
}

/** Measures completed native operations. GPU frame timers alone omit input/editor/evaluator work. */
async function zooPerformanceChecks(page,metadata,{phase='all',frames=16,rounds=3,compareBundles=false,transformTargets=null,gizmoTarget='primitive',liveCoverage=false,codecCopyControl=false,rendererCamera=null,rendererNativeCamera=null,onProgress=async()=>{},profileSection=async(name,fn)=>fn()}={}){
 const renderOnly=phase==='renderer'||phase==='capture';
 const report={pass:false,phase,count:metadata.count??metadata.objects?.length,checks:[],operations:[],frames:{},navigation:{},stages:[],errors:[]};
 const call=(name,args={})=>{if(renderOnly&&name!=='diagnostics.frame')throw Error('Renderer-only benchmark cannot call editor API '+name);return page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);};
 const check=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,...detail===undefined?{}:{detail}});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const stage=async name=>{report.stages.push({name,at:new Date().toISOString()});console.log('[zoo] '+name);await onProgress(report);};
 const measure=async(name,fn)=>{const started=performance.now();let completed=false;try{const value=await fn();completed=true;return value;}finally{const ms=performance.now()-started;report.operations.push({name,ms,completed});if(ms>=1000)console.log('[zoo] '+name+' '+(completed?'completed':'interrupted')+' '+Math.round(ms)+' ms');await onProgress(report);}};
 const state=()=>call('scene.inspect');
 const get=async hash=>(await state()).objects.find(n=>n.hash===hash);
 const affineResources=(target=null)=>page.evaluate(target=>{
  const saved=window.__zooAffineResources;
  const all=target?target.label==='sceneRoot':saved.all,hash=target?target.hash:saved.hash;
  const current=new Map();
  for(const mesh of frameEngine.scene.meshes){
   if(!all&&mesh.hashId!==hash)continue;
   let source=mesh;while(source.replicaSource)source=source.replicaSource;
   const patch=source.fastPatch,full=patch?.lods.get(patch.fullLod);
   if(patch&&!full)throw Error('Missing canonical patch LOD for '+mesh.hashId);
   if(patch&&![...patch.lods.values()].some(tier=>tier.positions===mesh.positions&&tier.indices===mesh.indices))throw Error('Occurrence has no matching patch display buffers for '+mesh.hashId);
   const geometry=full||mesh;
   let rows=current.get(mesh.hashId);if(!rows)current.set(mesh.hashId,rows=[]);
   rows.push([geometry.positions,geometry.indices]);
  }
  if(target){window.__zooAffineResources={all,hash,refs:current};return;}
  const changed=[];
  for(const owner of new Set([...saved.refs.keys(),...current.keys()])){
   const before=saved.refs.get(owner)||[],after=current.get(owner)||[];
   if(before.length!==after.length||before.some(([positions,indices])=>{
    const index=after.findIndex(pair=>pair[0]===positions&&pair[1]===indices);
    if(index<0)return true;
    after.splice(index,1);return false;
   }))changed.push(owner);
  }
  window.__zooAffineResources=null;
  return {owners:saved.refs.size,changed:changed.slice(0,20),changedCount:changed.length};
 },target);
 const captureAffineResources=(label,hash)=>affineResources({label,hash});
 const verifyAffineResources=async name=>{const resources=await affineResources();check(name+' preserves canonical geometry resources',resources.owners>0&&!resources.changedCount,resources);};
 const history=action=>measure('history.'+action,()=>call('edit.history',{action}));
 const settleGPU=()=>page.evaluate(()=>frameEngine.renderer.device.queue.onSubmittedWorkDone());
 const frameSample=async(name,count=frames)=>{
  const readinessStarted=performance.now();
  for(let i=0;i<3;i++){
   await page.evaluate(async()=>{const r=frameEngine.renderer,m=r.materialState;await m?.assetsReady;await Promise.all(m?.pending.values()||[]);await Promise.all([r.nativeSurfaceLinesInit,r.wireRasterInit].filter(Boolean));});
   await call('diagnostics.frame',{frames:2});
   await page.waitForFunction(()=>{const r=frameEngine.renderer,m=r.materialState;return !(m?.pending?.size||m?.replicaPending?.size)&&[...(r.plainWireSurfaces?.values()||[])].every(row=>!!row.pipeline);},{},{timeout:30000});
  }
  const readinessMs=performance.now()-readinessStarted,data=await measure('frames.'+name,()=>call('diagnostics.frame',{frames:count}));report.frames[name]={...data,readinessMs,materialsReady:true,pipelinesReady:true,cpu:distribution(data.frames.map(f=>f.cpuMs)),gpu:distribution(data.frames.map(f=>f.gpuMs))};check(name+' collects real GPU timestamps',data.timestampQueries&&data.frames.every(f=>Number.isFinite(f.cpuMs)&&f.gpuMs>0),{timestampQueries:data.timestampQueries,samples:data.frames.length});await onProgress(report);return data;
 };
 const handles=metadata.handles||{};
 const recordStart=()=>page.evaluate(()=>{window.__zooRecording={active:true,samples:[],seen:new Set([frameEngine.renderer.lastFrameRaw?.id]),start:performance.now()};const sample=()=>{const r=window.__zooRecording;if(!r?.active)return;const f=frameEngine.renderer.lastFrameRaw;if(f&&!r.seen.has(f.id)){r.seen.add(f.id);r.samples.push({...f,wallMs:performance.now()-r.start});}requestAnimationFrame(sample);};requestAnimationFrame(sample);});
 const recordStop=()=>page.evaluate(()=>{const r=window.__zooRecording;r.active=false;return {elapsedMs:performance.now()-r.start,frames:r.samples};});
 let originalCamera;
 try{
  await stage(renderOnly?'Renderer-only native fixture readiness':'Inspecting native fixture');
  const initial=renderOnly?await page.evaluate(()=>({objects:nodes.map(n=>({hash:n.nativeHash,type:n.type,buildError:n.splineError})),materials:materials.map(m=>({uid:m.uid})),stats:{meshes:frameEngine.scene.meshes.length,triangles:frameEngine.scene.meshes.reduce((sum,m)=>sum+(m.triangleCount||0),0)}})):await profileSection('inspect',()=>measure('scene.inspect',state));report.initial={stats:initial.stats,objects:initial.objects.length,materials:initial.materials.length,types:Object.fromEntries([...new Set(initial.objects.map(n=>n.type))].map(t=>[t,initial.objects.filter(n=>n.type===t).length]))};
  check('Every authored fixture object is present',initial.objects.length===(metadata.count??metadata.objects?.length),{actual:initial.objects.length,expected:metadata.count??metadata.objects?.length});
  check('Native generators completed without build errors',!initial.objects.some(n=>n.buildError),initial.objects.filter(n=>n.buildError).map(({hash,type,buildError})=>({hash,type,buildError})));
  if(renderOnly){if(rendererCamera)await page.waitForFunction(camera=>frameEngine.restoreViewState(camera),rendererCamera,{timeout:30000});originalCamera=await page.evaluate(()=>frameEngine.viewCamera(0).camera);report.rendererOnly={editorAPIs:false,cameraSpace:'normalized-renderer',initialNativeCamera:await page.evaluate(()=>Array.from(frameEngine.viewState))};if(rendererCamera)check('Renderer framing matches requested normalized and native cameras',near(originalCamera,rendererCamera)&&near(report.rendererOnly.initialNativeCamera.slice(0,12),rendererNativeCamera?.slice(0,12)),{normalized:originalCamera,native:report.rendererOnly.initialNativeCamera});}
  else if(phase==='targeted'&&rendererCamera){await page.waitForFunction(camera=>frameEngine.restoreViewState(camera),rendererCamera,{timeout:30000});originalCamera=await page.evaluate(()=>Array.from(frameEngine.viewState));report.normalizedCamera=await page.evaluate(()=>Array.from(frameEngine.viewCamera(0).camera));check('Targeted framing matches recorded normalized and native cameras',near(report.normalizedCamera,rendererCamera)&&near(originalCamera,rendererNativeCamera),{normalized:report.normalizedCamera,native:originalCamera});}
  else{const roots=initial.objects.filter(n=>!n.parent).map(n=>n.hash);await call('view.set',{index:0,single:true,mode:'object',shading:'solid',snap:false,quantize:false,pivot:false});await call('scene.select',{ids:roots});originalCamera=(await call('view.set',{focusSelection:true})).camera;await call('scene.select',{ids:[]});}
  report.camera=originalCamera;
  const restoreNavigationCamera=()=>renderOnly?page.waitForFunction(camera=>frameEngine.restoreViewState(camera),originalCamera,{timeout:30000}):call('view.set',{camera:originalCamera});
  if(phase==='tail')await profileSection('engineeringTail',async()=>{
   report.liveCoverage=await zooLiveCoverageChecks(page,metadata,{call,check,stage,measure,history,state,get,originalCamera,tailOnly:true});check('Engineering tail coverage completes',report.liveCoverage.pass,{error:report.liveCoverage.error,activeCase:report.liveCoverage.activeCase});
   await stage('Tail native HASH serialization and reload');await call('scene.select',{ids:[]});await call('view.set',{mode:'object',camera:originalCamera});
   const before=await state(),initialTypes=new Map(initial.objects.map(n=>[n.hash,n.type]));check('Tail restores every frozen authored owner and type before export',before.objects.length===initial.objects.length&&before.objects.every(n=>initialTypes.get(n.hash)===n.type));
   const exported=await measure('scene.export',()=>call('scene.export',{includeData:true}));report.serializedBytes=exported.bytes;check('Tail HASH export produces native data',exported.bytes>0&&!!exported.base64);
   await measure('scene.reopen',()=>call('scene.open',{base64:exported.base64,name:'engineering-tail-roundtrip.hash'}));const after=await state();check('Tail HASH retains every authored owner and type',after.objects.length===before.objects.length&&after.objects.every(n=>initialTypes.get(n.hash)===n.type));check('Tail HASH retains material count',before.materials.length===after.materials.length);check('Tail HASH rebuilds without generator errors',!after.objects.some(n=>n.buildError));
  });
  if(phase==='targeted'){
   report.scope='Matched framed renderer samples, unchanged flush, dense-child numeric Move and physical Move, each restored; not a full application run.';
   const evaluationSnapshot=(label,baseline=false)=>page.evaluate(({label,baseline,hash})=>{
    const owner=nodes.find(n=>n.nativeHash===hash),state=owner&&FrameSpline.states.get(owner.id),meshes=frameEngine.scene.meshes;
    const small=(value,depth=0)=>{if(value===null||typeof value!=='object')return value;if(Array.isArray(value)||ArrayBuffer.isView(value))return {omittedArrayLength:value.length};if(depth>=5)return {omittedObjectKeys:Object.keys(value).length};return Object.fromEntries(Object.entries(value).map(([key,item])=>[key,small(item,depth+1)]));};
    const previous=window.__zooEvaluationReference;if(baseline)window.__zooEvaluationReference=new Map(meshes.map(m=>[m,[m.positions,m.indices,m.version,m.replicaVersion]]));
    const counts={rows:meshes.length,canonical:0,added:0,removed:0,positionsChanged:0,indicesChanged:0,versionChanged:0,replicaVersionChanged:0,unchanged:0};const current=new Set(meshes);
    for(const m of meshes){if(!m.replicaMatrix)counts.canonical++;if(baseline||!previous)continue;const old=previous.get(m);if(!old){counts.added++;continue;}const p=old[0]!==m.positions,i=old[1]!==m.indices,v=old[2]!==m.version,r=old[3]!==m.replicaVersion;counts.positionsChanged+=+p;counts.indicesChanged+=+i;counts.versionChanged+=+v;counts.replicaVersionChanged+=+r;if(!p&&!i&&!v&&!r)counts.unchanged++;}if(!baseline&&previous)for(const m of previous.keys())if(!current.has(m))counts.removed++;
    const result={label,hash,type:owner?.type,report:small(state?.report??null),geometry:counts,patchMeshes:meshes.filter(m=>m.hashId===hash).map(m=>({version:m.version,replicaVersion:m.replicaVersion,vertices:m.vertexCount,triangles:m.triangleCount,replica:!!m.replicaMatrix}))};if(!baseline)delete window.__zooEvaluationReference;return result;
   },{label,baseline,hash:handles.densePatch});
   await profileSection('targetedFrames',async()=>{for(const shading of ['solid','solid-isoparms']){await stage('Targeted framed '+shading);await page.evaluate(shading=>frameEngine.setViewerMode('shading',shading),shading);await frameSample(shading);}});
   await profileSection('targetedUnchanged',async()=>{await stage('Targeted unchanged evaluator flush');await measure('evaluation.unchanged',()=>page.evaluate(async()=>{FrameSpline.request();await FrameSpline.flush();}));});
   await profileSection('targetedNumeric',async()=>{
    await stage('Targeted dense-child numeric Move and Undo');const hash=handles.denseChildSpline;check('Targeted fixture exposes dense child source',!!hash);
    await call('scene.select',{ids:[]});await call('view.set',{mode:'object',coordinates:'world',snap:false,quantize:false,pivot:false});
    const before=await get(hash),sourceBefore=(await call('spline.inspect',{id:hash})).data,parentBefore=before.parent?await get(before.parent):null,pivot=before.pivot.slice(9,12),world=before.worldMatrix,worldX=world[12]+world[0]*pivot[0]+world[4]*pivot[1]+world[8]*pivot[2],step=Math.max(.1,Math.min(5,(before.bounds.max[0]-before.bounds.min[0])*.05));
    const evaluationBefore=await evaluationSnapshot('numeric.before',true);await measure('transform.denseChildSpline',()=>call('transform.set',{ids:[hash],channel:'position',axis:0,value:worldX+step,coordinates:'world'}));report.targetedDiagnostics={numeric:{before:evaluationBefore,after:await evaluationSnapshot('numeric.after')}};const after=await get(hash);check('Targeted numeric Move changes its authored frame',!near(before.matrix,after.matrix),{before:before.matrix,after:after.matrix});if(parentBefore)check('Targeted numeric Move preserves parent pivot',near(parentBefore.pivot,(await get(parentBefore.hash)).pivot));
    await history('undo');check('Targeted numeric Undo restores exact affine frame',JSON.stringify(before.matrix)===JSON.stringify((await get(hash)).matrix));check('Targeted numeric Undo restores exact source controls',JSON.stringify(sourceBefore)===JSON.stringify((await call('spline.inspect',{id:hash})).data));
   });
   await profileSection('targetedLive',async()=>{report.liveCoverage=await zooLiveCoverageChecks(page,metadata,{call,check,stage,measure,history,state,get,originalCamera,gestureOnly:true,evaluationSnapshot});check('One dense-child live Move and Undo completes',report.liveCoverage.pass,{error:report.liveCoverage.error,activeCase:report.liveCoverage.activeCase});});
   const final=await state(),initialTypes=new Map(initial.objects.map(n=>[n.hash,n.type]));check('Targeted operations preserve every original authored owner and type',final.objects.length===initial.objects.length&&final.objects.every(n=>initialTypes.get(n.hash)===n.type));check('Targeted operations leave every native generator healthy',!final.objects.some(n=>n.buildError),final.objects.filter(n=>n.buildError).map(({hash,type,buildError})=>({hash,type,buildError})));
  }
  if(codecCopyControl)await profileSection('codecCopyControl',async()=>{report.codecCopyControl=await splineCodecCopyChecks(page,metadata,{call,check,stage,measure,history,state});check('Native spline codec copy control completes',report.codecCopyControl.pass,{error:report.codecCopyControl.error});});
  if(phase==='codec'&&liveCoverage)await profileSection('liveCoverage',async()=>{report.liveCoverage=await zooLiveCoverageChecks(page,metadata,{call,check,stage,measure,history,state,get,originalCamera});check('Targeted engineering workflow coverage completes',report.liveCoverage.pass,{error:report.liveCoverage.error,activeCase:report.liveCoverage.activeCase});});
  if(phase==='all'||phase==='frames'||phase==='renderer')await profileSection('navigation',async()=>{
   for(const shading of ['solid','solid-isoparms']){
    await stage(shading+' warmup and native navigation');
    if(phase==='renderer'){await restoreNavigationCamera();await page.evaluate(shading=>frameEngine.setViewerMode('shading',shading),shading);}else await call('view.set',{camera:originalCamera,index:0,single:true,mode:'object',shading});await call('diagnostics.frame',{frames:8});await frameSample(shading);
    const rect=await page.locator('#frame-engine-canvas').boundingBox(),at=[rect.x+rect.width*.58,rect.y+rect.height*.46];
    for(const operation of ['orbit','pan','zoom']){
     await restoreNavigationCamera();const samples=[],historyBefore=await page.evaluate(()=>({undo:undoStack.length,redo:redoStack.length,uiUndo:frameUIUndoSequence.length,uiRedo:frameUIRedoSequence.length}));
     for(let round=0;round<rounds;round++){
      await page.mouse.move(...at);await recordStart();
      await measure('navigation.'+shading+'.'+operation,async()=>{
       if(operation==='zoom'){for(let i=0;i<8;i++)await page.mouse.wheel(0,i<4?-35:35);}
       else{const button=operation==='pan'?'middle':'left';await page.mouse.down({button});await page.mouse.move(at[0]+55,at[1]+32,{steps:16});await page.mouse.up({button});}
       await call('diagnostics.frame',{frames:1});await settleGPU();
      });
      const recording=await recordStop();samples.push({...recording,cpu:distribution(recording.frames.map(f=>f.cpuMs)),gpu:distribution(recording.frames.map(f=>f.gpuMs))});
     }
     report.navigation[shading+'.'+operation]=samples;
     const after=phase==='renderer'?await page.evaluate(()=>frameEngine.viewCamera(0).camera):(await call('view.set',{})).camera,historyAfter=await page.evaluate(()=>({undo:undoStack.length,redo:redoStack.length,uiUndo:frameUIUndoSequence.length,uiRedo:frameUIRedoSequence.length}));
     check(shading+' '+operation+' changes the native camera',!near(originalCamera,after));
     check(shading+' '+operation+' creates no history',JSON.stringify(historyBefore)===JSON.stringify(historyAfter),{before:historyBefore,after:historyAfter});
    }
    await restoreNavigationCamera();
   }
  });
  if(compareBundles)await profileSection('bundleComparison',async()=>{
   await stage('Same-source ordinary and cached command comparison');
   report.bundleComparison={};
   await page.evaluate(()=>{window.__zooBundleExecute=GPURenderPassEncoder.prototype.executeBundles;GPURenderPassEncoder.prototype.executeBundles=function(...args){window.__zooBundleExecutions=(window.__zooBundleExecutions||0)+1;return __zooBundleExecute.apply(this,args);};});
   try{for(const shading of ['solid','solid-isoparms']){
    await call('view.set',{index:0,single:true,mode:'object',camera:originalCamera,shading});
    const row={};for(const ordinary of [true,false]){await page.evaluate(ordinary=>{window.__bundleOrdinary=ordinary;window.__zooBundleExecutions=0;},ordinary);await frameSample('bundle.'+shading+'.'+(ordinary?'ordinary':'cached'),16);row[ordinary?'ordinary':'cached']={executions:await page.evaluate(()=>__zooBundleExecutions),frame:report.frames['bundle.'+shading+'.'+(ordinary?'ordinary':'cached')]};}
    check(shading+' comparison executes real cached commands and ordinary control',row.ordinary.executions===0&&row.cached.executions>0,{ordinary:row.ordinary.executions,cached:row.cached.executions});report.bundleComparison[shading]=row;
   }}finally{await page.evaluate(()=>{window.__bundleOrdinary=false;GPURenderPassEncoder.prototype.executeBundles=__zooBundleExecute;});}
  });
  if(phase==='all'||phase==='operations'||phase==='transforms')await profileSection('operations',async()=>{
   await stage('Selection and hierarchy transforms');
   await call('view.set',{camera:originalCamera,shading:'solid',mode:'object'});
   const transformHandles={sceneRoot:handles.root,group:handles.group,primitive:handles.primitive,deepChild:handles.deepChild,childSpline:handles.childSpline,denseChildSpline:handles.denseChildSpline,instance:handles.instance,instanceSource:handles.instanceSource,booleanOperand:handles.booleanOperand,clonerSource:handles.clonerSource},selectTargets=(phase==='transforms'?Object.entries(transformHandles).filter(([key])=>!transformTargets||transformTargets.includes(key)).map(([,hash])=>hash):[handles.primitive,handles.patch,handles.densePatch,handles.instance,handles.group]).filter(Boolean);
   for(let i=0;i<rounds;i++)for(const hash of selectTargets)await measure('selection.'+(initial.objects.find(n=>n.hash===hash)?.type||'object'),()=>call('scene.select',{ids:[hash]}));
   if(phase!=='transforms')await measure('selection.all',()=>call('scene.select',{ids:initial.objects.map(n=>n.hash)}));
   await measure('selection.clear',()=>call('scene.select',{ids:[]}));
   for(const [label,hash]of Object.entries(transformHandles).filter(([label,hash])=>hash&&(!transformTargets||transformTargets.includes(label)))){
    await stage('Transform '+label);
    const before=await get(hash),parentBefore=before.parent?await get(before.parent):null,pivot=before.pivot.slice(9,12),world=before.worldMatrix,worldX=world[12]+world[0]*pivot[0]+world[4]*pivot[1]+world[8]*pivot[2],step=Math.max(.1,Math.min(5,(before.bounds.max[0]-before.bounds.min[0])*.05));let movedState;
    for(let round=0;round<rounds;round++){
     if(['sceneRoot','primitive','instance'].includes(label))await captureAffineResources(label,hash);
     movedState=await measure('transform.'+label,()=>call('transform.set',{ids:[hash],channel:'position',axis:0,value:worldX+step*(round+1),coordinates:'world'}));
     const after=await get(hash);check(label+' changes its affine frame',!near(before.matrix,after.matrix),{before:before.matrix,after:after.matrix});
     if(['sceneRoot','primitive','instance'].includes(label))await verifyAffineResources(label+' affine move');
     if(parentBefore)check(label+' preserves its parent pivot',near(parentBefore.pivot,(await get(parentBefore.hash)).pivot));
     await history('undo');check(label+' Undo restores its affine frame',near(before.matrix,(await get(hash)).matrix));
    }
    if(['sceneRoot','primitive','instance'].includes(label))await captureAffineResources(label,hash);
    await measure('rotate.'+label,()=>call('transform.set',{ids:[hash],channel:'rotation',axis:1,value:movedState.rotation[1]+17,coordinates:'world'}));if(['sceneRoot','primitive','instance'].includes(label))await verifyAffineResources(label+' affine rotation');await history('undo');
    if(['sceneRoot','primitive','instance'].includes(label)){await captureAffineResources(label,hash);const transformed=await measure('scale.'+label,()=>call('transform.set',{ids:[hash],channel:'size',axis:0,value:Math.max(movedState.size[0],.1)*1.01,coordinates:'object'}));check(label+' scaling completes',Number.isFinite(transformed.size?.[0]),transformed);await verifyAffineResources(label+' affine scale');await history('undo');}
   }
   for(const gizmoName of gizmoTarget.split(',')){const gizmoHash=gizmoName==='sceneRoot'?handles.root:handles[gizmoName];if(!gizmoHash)continue;
    await stage('Native gizmo input'+(gizmoTarget.includes(',')?' '+gizmoName:''));
    await call('view.set',{focus:gizmoHash,mode:'object',index:0});await call('scene.select',{ids:[gizmoHash]});await call('diagnostics.frame',{frames:1});
    const before=await get(gizmoHash),at=await page.evaluate(()=>frameEngine.gizmoState?.handles.find(h=>h.part==='move0')?.suggested);if(gizmoName==='sceneRoot')await captureAffineResources('sceneRoot',gizmoHash);
    check('Native transform exposes a usable gizmo',Array.isArray(at),at);await recordStart();
    await measure('transform.nativeGizmo'+(gizmoTarget.includes(',')?'.'+gizmoName:''),async()=>{await page.mouse.move(...at);await page.mouse.down();await page.mouse.move(at[0]+48,at[1]+8,{steps:20});await page.mouse.up();await page.waitForFunction(()=>!frameEngine.transforming);await call('diagnostics.frame',{frames:1});});
    report.navigation[gizmoTarget.includes(',')?'nativeGizmo.'+gizmoName:'nativeGizmo']=await recordStop();check('Native gizmo changes the authored frame',!near(before.matrix,(await get(gizmoHash)).matrix));if(gizmoName==='sceneRoot')await verifyAffineResources('Whole-root live gizmo');await history('undo');check('Native gizmo Undo restores the authored frame',near(before.matrix,(await get(gizmoHash)).matrix));
    await call('view.set',{camera:originalCamera});
   }
   if(phase==='transforms'){if(liveCoverage){report.liveCoverage=await zooLiveCoverageChecks(page,metadata,{call,check,stage,measure,history,state,get,originalCamera});check('Targeted engineering workflow coverage completes',report.liveCoverage.pass,{error:report.liveCoverage.error,activeCase:report.liveCoverage.activeCase});}return;}
   await stage('Generator parameter rebuilds');
   for(const [label,hash]of Object.entries({primitive:handles.primitive,extrude:handles.extrude,lathe:handles.lathe,sweep:handles.sweep,cloner:handles.cloner,symmetry:handles.symmetry,boolean:handles.boolean}).filter(([,hash])=>hash)){
    await stage('Parameter rebuild '+label);
    const before=await get(hash),preferred={extrude:'offset',lathe:'angle',cloner:before.params.type==='matrix'?'count x':'count',boolean:'op',sweep:'movement',symmetry:'X'}[label],key=preferred&&Object.hasOwn(before.params,preferred)?preferred:Object.keys(before.params).find(k=>typeof before.params[k]==='number'&&!/approximation|axis|segments|seed|count/.test(k));
    check(label+' exposes an editable generator parameter',!!key);
    const value=before.params[key];let next;
    if(typeof value==='number')next=key==='angle'?(value>=359?value-1:value+1):/count|segments|copies|resolution/.test(key)?Math.max(1,Math.round(value)+1):value===0?1:value*1.01;
    else if(typeof value==='boolean')next=!value;
    else{const catalogue=await call('scene.catalogue',{type:before.type,params:before.params});next=catalogue.choices[key]?.find(v=>v!==value);check(label+' exposes an alternative parameter choice',next!==undefined,{key,choices:catalogue.choices[key]});}
    await measure('parameter.'+label,()=>call('scene.update',{id:hash,params:{[key]:next}}));const changed=await get(hash);check(label+' parameter rebuild settles',!changed.buildError&&changed.params[key]===next,{key,before:value,after:changed.params[key],buildError:changed.buildError});await history('undo');check(label+' parameter Undo restores authored value',(await get(hash)).params[key]===value);
   }
   if(handles.denseChildSpline||handles.childSpline){
    await stage('Spline control edits and component selection');
    const hash=handles.denseChildSpline||handles.childSpline,before=await call('spline.inspect',{id:hash}),data=structuredClone(before.data),vertex=Object.keys(data.vertices)[0];data.vertices[vertex][1]+=.25;
    await measure('spline.replace.child',()=>call('spline.replace',{id:hash,data}));check('Spline cage edit reaches the authored source',Math.abs((await call('spline.inspect',{id:hash})).data.vertices[vertex][1]-data.vertices[vertex][1])<1e-10);await history('undo');check('Spline cage Undo restores the exact controls',JSON.stringify((await call('spline.inspect',{id:hash})).data)===JSON.stringify(before.data));
    for(const mode of ['vertex','edge','polygon']){const components=mode==='vertex'?[vertex]:mode==='edge'?[Object.keys(data.segments)[0]]:[];await measure('components.'+mode,()=>call('scene.select',{ids:[hash],mode,components}));await frameSample('components.'+mode,4);}
    await call('view.set',{mode:'object'});
   }
   if(handles.primitive){
    await stage('Copy, deletion, visibility, reparent and history');const hash=handles.primitive,before=await get(hash),count=initial.objects.length;
    const copied=await measure('scene.duplicate',()=>call('scene.duplicate',{ids:[hash]}));check('Independent native copy creates new owners',copied.objects.length>0&&copied.objects.every(n=>n.hash!==hash));await history('undo');check('Duplicate Undo restores exact author count',(await state()).objects.length===count);await history('redo');check('Duplicate Redo restores its owners',(await state()).objects.length>count);await history('undo');
    await measure('scene.delete',()=>call('scene.delete',{ids:[hash]}));check('Deletion removes native owner',!(await get(hash)));await history('undo');check('Deletion Undo restores world placement',near(before.worldMatrix,(await get(hash)).worldMatrix));
    await measure('visibility.hide',()=>call('scene.update',{id:hash,visible:false}));check('Visibility is authored as hidden',!(await get(hash)).visible);await history('undo');
    if(before.parent){await measure('hierarchy.reparentRoot',()=>call('scene.update',{id:hash,parent:''}));const after=await get(hash);check('Reparent keeps full world affine frame',!after.parent&&near(before.worldMatrix,after.worldMatrix));await history('undo');}
   }
   if(handles.deepGroup||handles.extrude){
    const hash=handles.deepGroup||handles.extrude,before=await state(),copied=await measure('scene.duplicate.hierarchy',()=>call('scene.duplicate',{ids:[hash]}));
    check('Hierarchy copy creates distinct independent owners',copied.objects.length>0&&copied.objects.every(n=>!before.objects.some(old=>old.hash===n.hash)));await history('undo');check('Hierarchy copy Undo restores every original owner',(await state()).objects.length===before.objects.length);
   }
   await stage('To Editable for generated and instanced objects');
   for(const [label,hash]of Object.entries({primitive:handles.primitive,extrude:handles.extrude,instance:handles.instance,cloner:handles.cloner}).filter(([,hash])=>hash)){
    const before=await get(hash),converted=await measure('scene.convert.'+label,()=>call('scene.convert',{id:hash}));
    check(label+' To Editable keeps its owner and world frame',converted.hash===hash&&near(before.worldMatrix,converted.worldMatrix),{before:before.type,after:converted.type});check(label+' To Editable changes native authoring type',converted.type!==before.type,{before:before.type,after:converted.type});await history('undo');const restored=await get(hash);check(label+' To Editable Undo restores native authoring',restored.type===before.type&&near(restored.worldMatrix,before.worldMatrix));
   }
   if(handles.material&&handles.primitive){
    await stage('Material assignment and texture changes');const before=await get(handles.primitive);
    await measure('material.assign',()=>call('material.assign',{id:handles.primitive,material:handles.texturedMaterial||handles.material}));await history('undo');check('Material Undo restores owner tags',JSON.stringify((await get(handles.primitive)).tags)===JSON.stringify(before.tags));
    const current=(await state()).materials.find(m=>m.uid===(handles.texturedMaterial||handles.material)),asset=current?.colorAsset;
    if(asset){await measure('texture.reuse',()=>call('material.texture',{material:current.uid,slot:'emissive',asset}));await history('undo');}
    if(handles.denseChildSpline){
     const hash=handles.denseChildSpline,patchBefore=await get(handles.densePatch),cage=await call('spline.inspect',{id:hash,cells:true});
     check('Dense source exposes native editable cells',cage.cells?.length>0,{cells:cage.cells?.length});
     await measure('components.cell',()=>call('scene.select',{ids:[hash],mode:'polygon',components:['cell:0']}));
     await measure('material.assign.cell',()=>call('material.assign',{id:hash,material:handles.texturedMaterial||handles.material,selection:true}));
     const patchAfter=await get(handles.densePatch);check('Cell assignment retains the complete dense source hierarchy',patchAfter.sources.length===patchBefore.sources.length);await history('undo');check('Cell material Undo restores original tags',JSON.stringify((await get(handles.densePatch)).tags)===JSON.stringify(patchBefore.tags));await call('view.set',{mode:'object'});
    }
   }
   await zooAdditionalOperationChecks(page,metadata,{call,check,stage,measure,history,state,get,frameSample,originalCamera});
   if(liveCoverage){report.liveCoverage=await zooLiveCoverageChecks(page,metadata,{call,check,stage,measure,history,state,get,originalCamera});check('Targeted engineering workflow coverage completes',report.liveCoverage.pass,{error:report.liveCoverage.error,activeCase:report.liveCoverage.activeCase});}
   await stage('Native HASH serialization and reload');
   await call('scene.select',{ids:[]});await call('view.set',{mode:'object',camera:originalCamera});
   const before=await state(),exported=await measure('scene.export',()=>call('scene.export',{includeData:true}));report.serializedBytes=exported.bytes;
   check('HASH export produces native data',exported.bytes>0&&!!exported.base64);
   await measure('scene.reopen',()=>call('scene.open',{base64:exported.base64,name:'zoo-roundtrip.hash'}));const after=await state(),typesBefore=new Map(before.objects.map(n=>[n.hash,n.type]));check('HASH retains all authored owners and types',after.objects.length===before.objects.length&&after.objects.every(n=>typesBefore.get(n.hash)===n.type));check('HASH retains material count',before.materials.length===after.materials.length);check('HASH reload rebuilds without generator errors',!after.objects.some(n=>n.buildError));
  });
  if(phase==='additional')await profileSection('additionalOperations',async()=>{await zooAdditionalOperationChecks(page,metadata,{call,check,stage,measure,history,state,get,frameSample,originalCamera});});
  if(phase==='copy')await profileSection('copyReproduction',async()=>{
   await stage('Fresh hierarchy copy, Undo and Redo reproduction');const hash=handles.deepGroup||handles.extrude,before=await state();report.copyMemory=[];
   for(let i=0;i<rounds;i++){
    const copied=await measure('scene.duplicate.hierarchy',()=>call('scene.duplicate',{ids:[hash]})),copiedCount=(await state()).objects.length;check('Hierarchy copy '+i+' creates distinct native owners',copied.objects.length>0&&copiedCount>before.objects.length&&copied.objects.every(n=>!before.objects.some(old=>old.hash===n.hash)),{selectedRoots:copied.objects.length,authoredOwners:copiedCount-before.objects.length});
    await history('undo');check('Hierarchy copy '+i+' Undo restores authored count',(await state()).objects.length===before.objects.length);await history('redo');check('Hierarchy copy '+i+' Redo restores copied owners',(await state()).objects.length===copiedCount);await history('undo');
    report.copyMemory.push(await page.evaluate(()=>({at:new Date().toISOString(),resources:frameEngine.viewResources(),heap:performance.memory?.usedJSHeapSize,meshes:frameEngine.scene?.meshes.length,historyMeshes:(()=>{const owners=new Set(nodes.map(n=>n.nativeHash));return frameEngine.scene?.meshes.filter(m=>!m.replicaMatrix&&!owners.has(m.hashId)).length;})(),bindings:window.__zooBindingCounts?{...__zooBindingCounts}:null,allocations:window.__zooAllocationSnapshot?.()})));await onProgress(report);
   }
  });

  await stage('Final completed frame');if(renderOnly){await restoreNavigationCamera();await page.evaluate(()=>frameEngine.setViewerMode('shading','solid-isoparms'));report.rendererOnly.finalNativeCamera=await page.evaluate(()=>Array.from(frameEngine.viewState));}else{await call('scene.select',{ids:[]});await call('view.set',{mode:'object',camera:originalCamera,shading:'solid-isoparms'});}await frameSample('final',4);
  report.final={stats:['frames','renderer','capture'].includes(phase)?report.initial.stats:(await state()).stats};report.pass=report.checks.every(c=>c.pass);return report;
 }catch(error){report.error=error.stack;return report;}finally{await page.mouse.up().catch(()=>{});await page.mouse.up({button:'middle'}).catch(()=>{});await page.mouse.up({button:'right'}).catch(()=>{});await onProgress(report);}
}
  return {distribution, zooPerformanceChecks};
})();
export {distribution, zooPerformanceChecks};

export const performanceBrowserStages = [
  {id: 'zooPerformance', run: (page) => zooPerformanceChecks(page), isolated: true},
];
export async function runHeavyBenchmarkCLI() {
  const started = performance.now();
  const sceneArg = process.argv.find(a => a.startsWith('--scene='))?.slice(8);
  if (sceneArg) {
    return runBrowserSuite('performance-browser', [{id: 'zoo10k', run: page => zooPerformanceChecks(page, {sceneURL: sceneArg}), isolated: true}], {cli: true, reportFile: 'performance-zoo-10k.json'});
  }
  await ensureHeavyScene();
  return runBrowserSuite('performance-browser', [{
    id: 'heavy100M',
    isolated: true,
    run: async (page) => {
      await page.evaluate(() => frameAI.call('scene.open', {url: 'tests/scenes/stress-mesh-100m.hash'}));
      const state = await page.evaluate(() => frameAI.call('scene.inspect'));
      return heavyPerformanceChecks(page, state);
    },
  }], {cli: true, reportFile: 'performance-100m.json'});
}
if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runHeavyBenchmarkCLI());
}
