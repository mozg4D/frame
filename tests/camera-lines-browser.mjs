import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readyWithDiagnostics as ready} from "../tools/browser.mjs";
import {readFile, writeFile, mkdir} from "node:fs/promises";
import {createHash} from "node:crypto";
import {fileURLToPath} from "node:url";
import {captureCornerEvidence, polygonLineMask, projectMaskPoints, splineCageShaderSource} from "./camera-lines-cpu.mjs";
import {physicalPixelNeighborhoods, readDiagnosticPixels} from "./view-suite.js";

// Perspective clipping
  // Native GPU regression. Owns an isolated browser/context; never touches a user tab.

export async function perspectiveClippingBrowserChecks(page){
 const checks=[],timings=[],frames=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
 const measure=async(name,fn,budgetMs=2500)=>{const t=performance.now(),r=await fn(),ms=performance.now()-t;timings.push({name,ms,budgetMs});check(name+' latency',ms<budgetMs,{ms,budgetMs});return r;};
 const observed=async()=>{await call('diagnostics.frame',{frames:1});return page.evaluate(()=>{const c=FrameViewWindows.find('frame-engine-canvas'),s=frameEngine.scene;return {clip:JSON.parse(c.dataset.clip),camera:JSON.parse(c.dataset.camera),min:s.boundsMin,max:s.boundsMax,scale:s.scale,center:s.center,meshCount:s.meshes.length};});};
 // Independent double-precision camera-depth oracle for the scene plus guide bbox and scene-only near cap.
 const bboxCheck=async name=>{const s=await observed(),{yaw:a,pitch:b,offset}=s.camera,depths=(lo,hi)=>{const out=[];for(let mask=0;mask<8;mask++){const p=lo.map((v,i)=>(((mask>>i)&1?hi[i]:v)-s.center[i])*s.scale);p[2]*=-1;const z=-Math.cos(b)*Math.sin(a)*p[0]+Math.sin(b)*p[1]+Math.cos(b)*Math.cos(a)*p[2];out.push(3.2-z-offset[2]);}return out;},range=values=>{const front=Math.min(...values),back=Math.max(.001,...values),padding=Math.max(.0001,(back-Math.min(0,front))*.01);return {far:back+padding,near:Math.max((back+padding)/10000,front-padding)};},full=range(s.meshCount?depths(s.min.map((v,i)=>Math.min(v,[-1000,0,-1000][i])),s.max.map(v=>Math.max(v,1000))):depths([-1000,0,-1000],[1000,1000,1000])),scene=s.meshCount?range(depths(s.min,s.max)):null,expectedNear=Math.min(full.near,scene?.near??Infinity);check(name+' far contains scene and guide bbox',Math.abs(s.clip[1]-full.far)<1e-10*Math.max(1,full.far),{...s,expected:full.far});check(name+' safe adaptive near preserves close scene geometry',Math.abs(s.clip[0]-expectedNear)<1e-10*Math.max(1,expectedNear),{clip:s.clip,expectedNear,full,scene});return s;};
 // Published unlit grid: round(255 * [.21,.22,.23] * (20/29)). Axis colors are independent.
 const gridCheck=async(name,distance=5000,pitch=Math.PI/6)=>{await call('view.set',{index:0,single:true,mode:'object',shading:'solid',camera:[0,pitch,1,0,0,0,0,0,0,Math.sin(pitch)*distance,-Math.cos(pitch)*distance,distance]});await call('scene.select',{ids:[]});await page.mouse.move(5,5);await bboxCheck(name);for(const [point,rgb] of [[[1000,0,950],[37,39,40]],[[950,0,1000],[37,39,40]],[[0,900,0],[64,158,82]]]){const p=(await call('view.project',{point})).screen,step=await page.evaluate(()=>{const c=FrameViewWindows.find('frame-engine-canvas'),r=c.getBoundingClientRect();return [r.width/frameEngine.renderer.width,r.height/frameEngine.renderer.height];}),points=[];for(let y=-3;y<=3;y++)for(let x=-3;x<=3;x++)points.push([p[0]+x*step[0],p[1]+y*step[1]]);const pixels=await call('diagnostics.pixels',{points});check(name+' distant guide '+point+' remains visible',pixels.colors.some(c=>rgb.every((v,k)=>Math.abs(c[k]-v)<=2)),{point,expected:rgb,colors:[...new Map(pixels.colors.map(c=>[c.join(),c])).values()]});}await frameCheck(name);return observed();};
 const frameCheck=async name=>{const r=await call('diagnostics.frame',{frames:5});frames.push({name,...r});check(name+' CPU/GPU frame budgets',r.timestampQueries&&r.frames.every(f=>f.cpuMs<50&&f.gpuMs<100),r);};
 try{
  await call('scene.new');await call('view.set',{index:0,single:true});let s=await observed();check('Empty scene has finite ordered positive clipping planes',s.clip.every(Number.isFinite)&&s.clip[0]>0&&s.clip[1]>s.clip[0]&&s.clip[0]===s.clip[1]/10000,s);const gridStart=await gridCheck('Empty scene grid'),gridAway=await gridCheck('Empty scene grid after dolly away',7500);check('Dolly away advances near and far without cutting guides',gridAway.clip[0]>gridStart.clip[0]&&gridAway.clip[1]>gridStart.clip[1],{before:gridStart.clip,after:gridAway.clip});const gridReturn=await gridCheck('Empty scene grid after dolly return');check('Returning the camera restores clip planes',gridReturn.clip.every((v,i)=>Math.abs(v-gridStart.clip[i])<1e-10),{before:gridStart.clip,after:gridReturn.clip});
  const axisView=await gridCheck('Positive Y axis farther than the flat grid',5000,-Math.PI/3);{const s=axisView,{yaw:a,pitch:b,offset}=s.camera,depth=point=>{const p=point.map((v,i)=>(v-s.center[i])*s.scale);p[2]*=-1;return 3.2-(-Math.cos(b)*Math.sin(a)*p[0]+Math.sin(b)*p[1]+Math.cos(b)*Math.cos(a)*p[2])-offset[2];},gridDepths=[[-1000,0,-1000],[1000,0,-1000],[-1000,0,1000],[1000,0,1000]].map(depth),back=Math.max(.001,...gridDepths),gridOnlyFar=back+Math.max(.0001,(back-Math.min(0,...gridDepths))*.01),axisDepth=depth([0,900,0]);check('Positive Y pixel witness is beyond grid-only far',axisDepth>gridOnlyFar&&axisDepth<s.clip[1],{axisDepth,gridOnlyFar,clip:s.clip});}
  const mesh=await measure('Create 0.02 mm detail',()=>call('mesh.create',{vertices:[-.01,-.01,0,.01,-.01,0,0,.01,0],indices:[0,2,1]}));const mat=await call('material.create',{params:{h:0,s:100,l:50,emm:100}});await call('material.assign',{id:mesh.hash,material:mat.uid});await gridCheck('Small mesh scene grid');
  await call('view.set',{index:0,single:true,mode:'object',shading:'solid',camera:[0,0,1,0,0,0,0,0,0,0,-.05,.05]});await call('scene.select',{ids:[]});const closeState=await bboxCheck('Close-up mesh');check('Original 0.05 mm close-up survives below guide-driven near floor',closeState.clip[0]<.05*closeState.scale&&closeState.clip[0]<closeState.clip[1]/10000,{clip:closeState.clip,scale:closeState.scale});
  const point=(await call('view.project',{point:[0,0,0]})).screen;await page.mouse.move(5,5);
  for(const shading of ['solid','solid-wire','solid-isoparms']){await call('view.set',{shading});const pixels=await call('diagnostics.pixels',{points:[point]});check('Close detail survives near clipping in '+shading,pixels.colors[0][0]>80&&pixels.colors[0][0]>pixels.colors[0][1]*2,pixels);}
  await measure('Native close-up wheel navigation',async()=>{await page.mouse.move(...point);await page.mouse.wheel(0,-100);await call('scene.inspect');});await bboxCheck('After native zoom');await frameCheck('Close-up mesh');
  await call('scene.select',{ids:[mesh.hash]});await measure('Native numeric depth edit',()=>call('transform.set',{channel:'position',axis:2,value:.025}));await bboxCheck('After depth edit');await call('edit.history',{action:'undo'});await bboxCheck('After depth Undo');
  await call('view.set',{index:0,single:true,camera:[0,0,1,0,0,0,0,0,0,0,-.05,.05]});const saved=await call('scene.export',{includeData:true});await measure('HASH reopen with bbox clipping',()=>call('scene.open',{name:'perspective-clipping.hash',base64:saved.base64}),10000);await bboxCheck('After HASH reopen');
  const opened=await call('view.window',{action:'open',index:0});await call('view.set',{index:opened.opened,single:true});await bboxCheck('Additional Perspective');await call('view.window',{action:'close',index:opened.opened});await call('view.set',{index:0,single:true});
  const camera=await call('scene.create',{type:'render',params:{realtime:'off',environment:'off'}});await call('scene.select',{ids:[camera.hash]});await page.locator('#tabAttributes').click();await measure('Native Camera View at close distance',async()=>{await page.locator('#frameRenderToggle').click();await page.waitForFunction(()=>['complete','error'].includes(frameEngine.renderState().phase),{},{timeout:20000});},20000);const state=await call('render.inspect');check('Camera View completes on the shared GPU',state.phase==='complete'&&state.hasImage&&state.sharedDevice,state);const film=await call('render.pixels',{points:[[.5,.5]]});check('Camera output shows the close emissive geometry',film.colors[0][0]>80&&film.colors[0][0]>2*film.colors[0][1]&&film.colors[0].every(Number.isFinite),film);await call('render.stop');await bboxCheck('Enabled Camera viewport');
  await call('scene.new');const spline=await call('scene.create',{type:'square'});await call('view.set',{index:0,single:true,focus:spline.hash,shading:'isoparms'});s=await observed();check('Pure spline scene retains finite exact-ratio clipping',s.clip.every(Number.isFinite)&&s.clip[0]>0&&s.clip[0]===s.clip[1]/10000,s);await frameCheck('Pure spline');
  await call('scene.new');await call('view.set',{index:0,single:true});s=await observed();check('New after geometry and Camera resets to valid empty clipping',s.clip.every(Number.isFinite)&&s.clip[0]>0&&s.clip[0]===s.clip[1]/10000,s);
  return {pass:true,checks,timings,frames};
 }catch(error){return {pass:false,checks,timings,frames,error:error.stack};}
 finally{await call('render.stop').catch(()=>{});}
}

// Spline palette
  // Real native GPU pixels in an isolated browser/context. Never use a user tab.

export async function splinePaletteBrowserChecks(page){
 const checks=[],timings=[],frames=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
 const measure=async(name,fn)=>{const start=performance.now(),out=await fn(),ms=performance.now()-start;timings.push({name,ms});check(name+' settles within 2500 ms',ms<2500,{ms});return out;};
 const pixelCheck=async(name,point,rgb)=>{const p=(await call('view.project',{id:windowId,point})).screen,step=await page.evaluate(()=>{const r=document.querySelector('#frame-engine-canvas').getBoundingClientRect();return [r.width/frameEngine.renderer.width,r.height/frameEngine.renderer.height];}),points=[];for(let y=-3;y<=3;y++)for(let x=-3;x<=3;x++)points.push([p[0]+x*step[0],p[1]+y*step[1]]);const r=await call('diagnostics.pixels',{points,presentation:true});check(name,r.colors.some(c=>rgb.every((v,k)=>Math.abs(c[k]-v)<=2)),{expected:rgb,colors:[...new Map(r.colors.map(c=>[c.join(),c])).values()]});return p;};
 let windowId;
 try{
  // Author this XY cage in its actual XY creation plane before testing either view.
  await call('scene.new');await call('view.set',{index:2,single:true,shading:'isoparms'});
  const data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),vs=[[-100,-80,0],[100,-80,0],[100,80,0],[-100,80,0]].map(p=>K.addSplineVertex(d,p));vs.forEach((v,i)=>K.addSplineSegment(d,q,v,vs[(i+1)%4]));return d;});
  const spline=await call('scene.create',{type:'spline'});windowId=spline.hash;await call('spline.replace',{id:spline.hash,data});const edge=Object.keys(data.segments)[0],point=[50,-80,0],initial=JSON.stringify((await call('spline.inspect',{id:spline.hash})).data);
  for(const patch of [false,true]){
   let owner=spline;if(patch)owner=await measure('Create native patch',()=>call('scene.create',{type:'spline_patch',inputs:[spline.hash]}));
   for(const index of [2,0]){
    const label=(patch?'Patch':'Curve')+' view '+index;
    await measure(label+' focus',()=>call('view.set',{index,single:true,mode:'edge',shading:patch?'solid-isoparms':'isoparms',focus:owner.hash}));
    await call('scene.select',{ids:[spline.hash],mode:'edge',components:[]});await page.mouse.move(5,5);await call('diagnostics.frame',{frames:2});
    const p=await pixelCheck(label+' unselected cage uses dim cyan',point,[46,90,106]);
    await measure(label+' edge selection',()=>call('scene.select',{ids:[spline.hash],mode:'edge',components:[edge]}));await page.mouse.move(5,5);await call('diagnostics.frame',{frames:2});await pixelCheck(label+' selected edge stays green',point,[101,237,134]);
    await call('scene.select',{ids:[spline.hash],mode:'edge',components:[]});await page.mouse.move(...p);await call('diagnostics.frame',{frames:2});await pixelCheck(label+' hovered edge stays bright green',point,[138,255,171]);
    await page.mouse.move(5,5);await call('diagnostics.frame',{frames:2});await pixelCheck(label+' repeated deselection restores dim cyan',point,[46,90,106]);
    const r=await call('diagnostics.frame',{frames:5});frames.push({name:label,...r});check(label+' native CPU/GPU frame budgets',r.timestampQueries&&r.frames.every(f=>f.cpuMs<50&&f.gpuMs<100),r);
   }
  }
  check('Display and selection preserve authored spline geometry',JSON.stringify((await call('spline.inspect',{id:spline.hash})).data)===initial);
  return {pass:true,checks,timings,frames};
 }catch(error){return {pass:false,checks,timings,frames,error:error.stack};}
}

// Spline corner
  // Measure concave-corner coverage separately from the mandatory occlusion gate.
// A visibility loss is reported, never compensated by revealing geometry through an occluder.

export async function splineCornerBrowserChecks(page,{strict=true,captureScreenshot=null}={}){
 const checks=[],cases=[],temporal=[],samples=[],screenshots=[],timings=[],frames=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
 const cyan=c=>[46,90,106].every((v,k)=>Math.abs(c[k]-v)<=2);
 // Preserve paired per-point evidence without changing the 48-probe mask or tolerance.
 const sample=async capture=>{const probe=await page.evaluate(()=>{const canvas=FrameViewWindows.find('frame-engine-canvas'),r=canvas.getBoundingClientRect(),width=frameEngine.renderer.width,height=frameEngine.renderer.height,dx=r.width/width,centers=Array.from({length:16},(_,i)=>frameEngine.pluginProject([0,-60+i*8,0])),points=centers.flatMap(p=>[-1,0,1].map(x=>[p[0]+x*dx,p[1]]));return {points,centers,physicalPixels:points.map(p=>[Math.floor((p[0]-r.left)*width/r.width),Math.floor((p[1]-r.top)*height/r.height)]),rect:{left:r.left,top:r.top,width:r.width,height:r.height},backing:[width,height],dpr:window.devicePixelRatio};}),result=await call('diagnostics.pixels',{points:probe.points}),mask=Array.from({length:16},(_,i)=>result.colors.slice(i*3,i*3+3).some(cyan));if(capture){const after=await page.evaluate(()=>{const canvas=FrameViewWindows.find('frame-engine-canvas');return {clip:JSON.parse(canvas.dataset.clip),camera:JSON.parse(canvas.dataset.camera),scale:frameEngine.scene.scale,frameId:frameEngine.renderer.lastFrameRaw?.id??null};});samples.push({...capture,...probe,...after,colors:result.colors,mask,colorSource:'native cachedColor readback; not depth readback'});}return mask;};
 try{
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
  const data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,false),a=K.addSplineVertex(d,[0,-80,0]),b=K.addSplineVertex(d,[0,80,0]);K.addSplineSegment(d,q,a,b);return d;});
  const line=await call('scene.create',{type:'spline'});await call('spline.replace',{id:line.hash,data});
  await call('mesh.create',{vertices:[-100,-100,-100,-100,100,-100,0,-100,0,0,100,0,100,-100,-100,100,100,-100],indices:[0,1,2,2,1,3,2,3,4,4,3,5]});
  const cover=await call('mesh.create',{vertices:[-100,-100,-3,100,-100,-3,100,100,-3,-100,100,-3],indices:[0,2,1,0,3,2]});await call('scene.select',{ids:[]});await page.mouse.move(5,5);
  const initial=JSON.stringify((await call('spline.inspect',{id:line.hash})).data);
  for(const distance of [400,1000,2500])for(const yaw of [-.3,0,.3])for(const phase of [0,.5]){
   const pitch=phase?.2:0,{height,focal}=await page.evaluate(()=>({height:FrameViewWindows.find('frame-engine-canvas').getBoundingClientRect().height,focal:1/Math.tan(Math.PI/8)})),pixel=2*distance/(height*focal),right=[Math.cos(yaw),0,-Math.sin(yaw)],back=[-Math.cos(pitch)*Math.sin(yaw),Math.sin(pitch),-Math.cos(pitch)*Math.cos(yaw)],eye=back.map((v,k)=>v*distance+right[k]*phase*pixel),label=`corner d=${distance} yaw=${yaw} phase=${phase}`;
   const start=performance.now();let screenshotMs=0;await call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',camera:[yaw,pitch,1,0,0,0,0,0,...eye,distance]});await call('scene.update',{id:cover.hash,visible:false});await page.mouse.move(5,5);const exposed=await sample({label,phase:'uncovered'}),repeat=[];for(let frame=0;frame<4;frame++){await call('diagnostics.frame',{frames:1});repeat.push(await sample());}temporal.push({label,exposed,repeat});check(label+' stationary corner coverage is stable',repeat.every(mask=>JSON.stringify(mask)===JSON.stringify(exposed)),repeat);const uncoveredPNG=await captureCornerEvidence(page,captureScreenshot,{distance,yaw,pitch,phase},'uncovered');if(uncoveredPNG){screenshots.push(uncoveredPNG);screenshotMs+=uncoveredPNG.elapsedMs;}await call('scene.update',{id:cover.hash,visible:true});const occluded=await sample({label,phase:'covered'}),coveredPNG=await captureCornerEvidence(page,captureScreenshot,{distance,yaw,pitch,phase},'covered');if(coveredPNG){screenshots.push(coveredPNG);screenshotMs+=coveredPNG.elapsedMs;}const wallMs=performance.now()-start,ms=wallMs-screenshotMs;timings.push({name:label,ms,wallMs,screenshotMs,budgetMs:5000});check(label+' completed latency',ms<5000,{ms});
   const clip=await page.evaluate(()=>JSON.parse(FrameViewWindows.find('frame-engine-canvas').dataset.clip)),row={distance,yaw,pitch,phase,clip,exposedRows:exposed.filter(Boolean).length,occludedRows:occluded.filter(Boolean).length,totalRows:exposed.length,validatedHiddenRows:exposed.filter((v,i)=>v&&!occluded[i]).length,occlusionEvidence:exposed.some(Boolean)?'limited to uncovered-positive probes':'INCONCLUSIVE: no uncovered-positive probe'};cases.push(row);if(strict)check(label+' covered corner probe has no cyan; positive evidence reported separately',row.occludedRows===0,row);
  }
  check('Corner diagnostics preserve the native authored line',JSON.stringify((await call('spline.inspect',{id:line.hash})).data)===initial);
  const frame=await call('diagnostics.frame',{frames:5});frames.push(frame);check('Corner fixture CPU/GPU frame budgets',frame.timestampQueries&&frame.frames.every(f=>f.cpuMs<50&&f.gpuMs<100),frame);
  return {pass:true,strict,checks,cases,temporal,samples,screenshots,timings,frames,cornerVisibility:{visibleRows:cases.reduce((s,c)=>s+c.exposedRows,0),totalRows:cases.reduce((s,c)=>s+c.totalRows,0),minimumFraction:Math.min(...cases.map(c=>c.exposedRows/c.totalRows)),positiveCases:cases.filter(c=>c.exposedRows>0).length,casesWithoutPositive:cases.filter(c=>c.exposedRows===0).length,validatedHiddenRows:cases.reduce((sum,c)=>sum+c.validatedHiddenRows,0),qualification:cases.every(c=>c.exposedRows>0)?'Limited to observed positive probes, not full corner coverage':'INCONCLUSIVE corner coverage: some uncovered probes are empty',note:'Raw assertion pass is not complete occlusion/visibility qualification. Stable empty masks do not establish visible corners. Strict opaque occlusion has priority.'}};
 }catch(error){return {pass:false,strict,checks,cases,temporal,samples,screenshots,timings,frames,error:error.stack};}
}

// Surface wire pan
const {surfaceWirePanBrowserChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Camera pan is split between view translation and viewport offset. With a fixed
// physical eye, changing that split must never expose a covered surface edge.

async function surfaceWirePanBrowserChecks(page){
 const checks=[],frames=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));console.log('PASS '+name);};
 const samples=async(hash)=>{
  const observed=await page.evaluate(hash=>{const r=frameEngine.renderer,rect=frameEngine.pluginView().rect,m=frameEngine.scene.meshes.find(m=>m.hashId===hash),w=m?.frameWords?.[19]||0,tint=w?[w&255,(w>>8)&255,(w>>16)&255]:[46,90,106];return {tint,screens:[-45,-15,0,15,45].map(y=>frameEngine.pluginProject([0,y,0])),rect:{width:rect.width,height:rect.height},backing:{width:r.width,height:r.height}};},hash),points=physicalPixelNeighborhoods(observed.screens,observed.rect,observed.backing);
  const {colors}=await call('diagnostics.pixels',{points});
  return Array.from({length:5},(_,i)=>colors.slice(i*9,i*9+9).some(c=>observed.tint.every((v,k)=>Math.abs(c[k]-v)<=2)));
 };
 try{
  for(const storage of ['auto','texture']){
   await call('scene.new');
   const mesh=await call('mesh.create',{storage,vertices:[-80,-60,0,0,-60,0,80,-60,0,80,60,0,0,60,0,-80,60,0],indices:[0,1,4,0,4,5,1,2,3,1,3,4]});
   await page.evaluate(async hash=>{
    const K=FrameSpline.K(),data=K.createSplineData(),seq=K.addSplineSequence(data,true),v=[[-80,-60,0],[0,-60,0],[80,-60,0],[80,60,0],[0,60,0],[-80,60,0]].map(p=>K.addSplineVertex(data,p));
    v.forEach((a,i)=>K.addSplineSegment(data,seq,a,v[(i+1)%v.length]));K.addSplineSegment(data,K.addSplineSequence(data,false),v[1],v[4]);await frameEngine.setSplineDisplay(hash,data,true);
   },mesh.hash);
   // A tilted foreground plane makes the omitted eye XY term change sign.
   const cover=await call('mesh.create',{storage,vertices:[-30,-25,-140,30,-25,100,30,25,100,-30,25,-140],indices:[0,2,1,0,3,2]});
   await call('scene.select',{ids:[]});await page.mouse.move(5,5);
   for(const shading of ['solid-isoparms','solid-wire'])for(const distance of [400,600,400])for(const pan of [0,200,-200,0]){
    await call('view.set',{index:0,single:true,shading,camera:[0,0,1,pan,pan*.25,0,0,0,0,0,-distance,distance]});
    await page.waitForFunction(()=>!!frameEngine.renderer.nativeSurfaceLines&&!!frameEngine.renderer.plainWireSurfaces?.get('false:false')?.pipeline);
    await call('diagnostics.frame',{frames:2});const visible=await samples(mesh.hash),label=storage+' '+shading+' distance '+distance+' pan '+pan;
    check(label+' hides covered edge and retains exposed stroke',visible[0]&&visible[4]&&visible.slice(1,4).every(v=>!v),visible);
   }
   await call('scene.update',{id:cover.hash,visible:false});await call('diagnostics.frame',{frames:2});check(storage+' removing cover exposes the rear edge',(await samples(mesh.hash)).every(Boolean));
   const timing=await call('diagnostics.frame',{frames:6});frames.push({storage,...timing});check(storage+' native frame timing',timing.timestampQueries&&timing.frames.every(f=>f.cpuMs<50&&f.gpuMs<50),timing.frames);
  }
  return {pass:true,checks,frames};
 }catch(error){return {pass:false,checks,frames,error:error.stack};}
}
  return {surfaceWirePanBrowserChecks};
})();
export {surfaceWirePanBrowserChecks};

// Surface wire stability
  // Compare actual native pixels, including silhouettes, occlusion and shared instances.

export async function surfaceWireStabilityBrowserChecks(page){
 const checks=[],raster=[],frames=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
 const warm=async()=>{await call('diagnostics.frame',{frames:3});await page.waitForFunction(()=>!frameEngine.renderer.materialState?.pending.size&&frameEngine.scene.meshes.filter(m=>!(m.parts||[m]).some(p=>p.splineWireEdges)).every(m=>frameEngine.renderer.plainWireSurfaces?.get((!!frameEngine.pluginView().index)+':'+!!m.posed)?.pipeline),{},{timeout:10000});await call('diagnostics.frame',{frames:2});};
 // Object Isoparms use each occurrence's packed tint, including material overrides.
 // Read the expected colors from the owner uniforms, independently of the rendered pixels.
 const capture=id=>page.evaluate(async id=>{
  await frameEngine.draw(true);
  const r=frameEngine.renderer,d=r.device,{width,height}=r,stride=Math.ceil(width/64)*256;
  const words=new Set(frameEngine.scene.meshes.filter(m=>m.hashId===id&&m.frameVisible!==false).map(m=>m.frameWords?.[19]));
  if(!words.size||words.has(undefined)||words.has(0))throw Error('Missing surface tint for '+id);
  const allowed=new Set();
  for(const word of words){
   const r=word&255,g=word>>8&255,b=word>>16&255;
   for(let x=Math.max(0,r-2);x<=Math.min(255,r+2);x++)
    for(let y=Math.max(0,g-2);y<=Math.min(255,g+2);y++)
     for(let z=Math.max(0,b-2);z<=Math.min(255,b+2);z++)allowed.add(x|(y<<8)|(z<<16));
  }
  const read=d.createBuffer({size:stride*height,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
  try{
   const e=d.createCommandEncoder();
   e.copyTextureToBuffer({texture:r.cachedColor},{buffer:read,bytesPerRow:stride},[width,height]);
   d.queue.submit([e.finish()]);
   await read.mapAsync(GPUMapMode.READ);
   const bytes=new Uint8Array(read.getMappedRange()),bgra=r.format.startsWith('bgra'),pixels=[];
   for(let y=0;y<height;y++)for(let x=0;x<width;x++){
    const i=y*stride+x*4;
    if(allowed.has(bytes[i+(bgra?2:0)]|(bytes[i+1]<<8)|(bytes[i+(bgra?0:2)]<<16)))pixels.push(y*width+x);
   }
   read.unmap();
   return {width,height,pixels,draws:JSON.parse(document.querySelector('#frame-engine-canvas').dataset.surfaceLines||'null')};
  }finally{read.destroy();}
 },id);
 const difference=(a,b)=>{const aa=new Set(a.pixels),bb=new Set(b.pixels);return [...a.pixels.filter(p=>!bb.has(p)),...b.pixels.filter(p=>!aa.has(p))];};
 // Source and canonical frames can choose adjacent pixels at diamond ties; long gaps and thinning still fail.
 const sameStroke=(a,b)=>{const near=(p,set,w)=>{const x=p%w,y=Math.floor(p/w);for(let dy=-1;dy<=1;dy++)for(let dx=-1;dx<=1;dx++)if(set.has((y+dy)*w+x+dx))return true;return false;},aa=new Set(a.pixels),bb=new Set(b.pixels);return a.pixels.length>=b.pixels.length*.99&&a.pixels.length<=b.pixels.length*1.01&&a.pixels.every(p=>near(p,bb,b.width))&&b.pixels.every(p=>near(p,aa,a.width));};
 const hits=async(mask,points)=>{const screens=await projectMaskPoints(page,mask,points),set=new Set(mask.pixels);return screens.map(([x,y])=>{x=Math.floor(x);y=Math.floor(y);for(let dy=-1;dy<=1;dy++)for(let dx=-1;dx<=1;dx++)if(set.has((y+dy)*mask.width+x+dx))return true;return false;});};
 const camera=[0,0,1,0,0,0,0,0,0,0,-400,400];
 try{
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'isoparms'});
  const data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),v=[[-80,-60,0],[80,-60,0],[80,60,0],[-80,60,0]].map(p=>K.addSplineVertex(d,p));v.forEach((id,i)=>K.addSplineSegment(d,q,id,v[(i+1)%4]));return d;});
  const source=await call('scene.create',{type:'spline'});await call('spline.replace',{id:source.hash,data});const panel=await call('scene.create',{type:'spline_patch',inputs:[source.hash]});await call('scene.select',{ids:[]});await page.mouse.move(5,5);const initial=JSON.stringify((await call('spline.inspect',{id:panel.hash})).data);
  for(const phase of [0,.25,.5]){
   const yaw=.22,pitch=.16,distance=400,eye=[-Math.cos(pitch)*Math.sin(yaw)*distance+phase,Math.sin(pitch)*distance,-Math.cos(pitch)*Math.cos(yaw)*distance];await call('view.set',{index:0,single:true,shading:'solid-isoparms',camera:[yaw,pitch,1,0,0,0,0,0,...eye,distance]});await warm();const solid=await capture(panel.hash);await call('view.set',{shading:'isoparms'});await warm();const wire=await capture(panel.hash),diff=difference(solid,wire),detail={phase,solid:solid.pixels.length,wire:wire.pixels.length,different:diff.length,samples:diff.slice(0,8)};raster.push(detail);check('Solid preserves the native one-pixel cage raster at phase '+phase,wire.pixels.length>500&&sameStroke(solid,wire),detail);
  }
  const material=await call('material.create',{params:{h:35,s:40,l:50}});await call('material.assign',{id:panel.hash,material:material.uid});
  for(const index of [0,2]){await call('view.set',{index,single:true,shading:'solid-isoparms',focus:panel.hash});await warm();const solid=await capture(panel.hash);await call('view.set',{shading:'isoparms'});await warm();const wire=await capture(panel.hash),diff=difference(solid,wire);check('Material view '+index+' retains the native cage',solid.pixels.length>300&&sameStroke(solid,wire),{solid:solid.pixels.length,wire:wire.pixels.length,different:diff.length,draws:solid.draws});}
  await call('view.set',{index:0,single:true,shading:'solid-isoparms',camera});await warm();const exposed=await capture(panel.hash),cover=await call('mesh.create',{vertices:[-90,-25,-2,-70,-25,-2,-70,25,-2,-90,25,-2],indices:[0,2,1,0,3,2]});await call('scene.select',{ids:[]});await warm();const covered=await capture(panel.hash),hidden=await hits(covered,[[-80,-15,0],[-80,0,0],[-80,15,0]]),visible=await hits(covered,[[-80,-45,0],[-80,45,0]]);check('Independent opaque cover hides rear strokes',hidden.every(v=>!v),hidden);check('Uncovered stroke remains visible',visible.every(Boolean),visible);
  await call('scene.update',{id:cover.hash,visible:false});await warm();const restored=await capture(panel.hash);check('Removing cover restores exact raster',difference(exposed,restored).length===0,{different:difference(exposed,restored).length});check('Rendering preserves authored spline data',JSON.stringify((await call('spline.inspect',{id:panel.hash})).data)===initial);
  // Closed-solid negative control: rear edges are well inside the projected front face.
  await call('scene.new');await call('view.set',{index:2,single:true});const cube=await call('scene.create',{type:'cube'});await call('scene.select',{ids:[cube.hash]});for(const [axis,value]of [-50,-50,0].entries())await call('transform.set',{channel:'position',axis,value,coordinates:'world'});await call('scene.select',{ids:[]});await call('view.set',{index:0,single:true,shading:'solid-isoparms',camera});await warm();const solidCube=await capture(cube.hash),back=[];for(const t of [-30,-10,10,30])back.push([-50,t,100],[50,t,100],[t,-50,100],[t,50,100]);const hiddenBack=await hits(solidCube,back);check('A solid hides its own rear edges',hiddenBack.every(v=>!v),hiddenBack);await call('view.set',{shading:'isoparms'});await warm();const wireCube=await capture(cube.hash),shownBack=await hits(wireCube,back);check('Wire-only negative control exposes rear edges',shownBack.filter(Boolean).length>=14,shownBack);
  for(const storage of ['auto','texture']){await call('scene.new');const flat=await call('mesh.create',{storage,vertices:[-80,-60,0,80,-60,0,80,60,0,-80,60,0],indices:[0,2,1,0,3,2]});await call('scene.select',{ids:[]});await call('view.set',{index:0,single:true,shading:'solid-wire',camera});await warm();const solid=await polygonLineMask(page);await call('view.set',{shading:'wireframe'});await warm();const wire=await capture(flat.hash),diff=difference(solid,wire);check(storage+' analytic surface shader retains all polygon edges',solid.pixels.length>500&&(await hits(solid,[[-80,15,0],[80,15,0],[20,-60,0],[20,60,0],[20,15,0]])).every(Boolean),{solid:solid.pixels.length,wire:wire.pixels.length,different:diff.length});}
  // Two independent touching panels share a supporting plane. Alternating native
  // depth winners must not cut the seam, including a long edge partially in the eye.
  for(const storage of ['generated','auto','texture']){
   await call('scene.new');await call('view.set',{index:2,single:true});
   const box=async(min,size)=>{
    if(storage==='generated'){
     const n=await call('scene.create',{type:'cube',params:Object.fromEntries(['size x','size y','size z'].map((k,i)=>[k,size[i]]))});await call('scene.select',{ids:[n.hash]});for(let axis=0;axis<3;axis++)await call('transform.set',{channel:'position',axis,value:min[axis],coordinates:'world'});return n;
    }
    const vertices=[0,0,0,1,0,0,1,1,0,0,1,0,0,0,1,1,0,1,1,1,1,0,1,1].map((v,i)=>min[i%3]+v*size[i%3]);
    return call('mesh.create',{storage,vertices,indices:[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]});
   };
   await box([1679,212,0],[21,1230,70]);const rightBox=await box([1700,315,33],[21,1024,606]);await call('scene.select',{ids:[]});
   const seamMask=()=>storage==='generated'?capture(rightBox.hash):polygonLineMask(page);
   const original=[5.57460183660255,.15559877559829843,58.80904697185207,290.7148767844235,1178.8838821661027,1701.8684935608999,1232.0110831198144,33.0000010726283,1779.1305318693046,1249.8008891464247,-46.010674731029,111.69526338473868];
   for(const phase of [0,.25,.5]){
    const moved=original.slice();moved[3]+=phase;await call('view.set',{index:0,single:true,shading:storage==='generated'?'solid-isoparms':'solid-wire',camera:moved});await warm();
    const mask=await seamMask(),ends=await projectMaskPoints(page,mask,[[1700,315,33],[1700,1339,33]]),set=new Set(mask.pixels),missing=[];let rows=0;
    for(let y=20;y<mask.height-20;y++){
     const [a,b]=ends;if(y<Math.min(a[1],b[1])+2||y>Math.max(a[1],b[1])-2)continue;const x=Math.floor(a[0]+(b[0]-a[0])*(y+.5-a[1])/(b[1]-a[1]));if(x<2||x>=mask.width-2)continue;
     rows++;if(![-1,0,1].some(dx=>set.has(y*mask.width+x+dx)))missing.push(y);
    }
    check(storage+' touching seam stays continuous at phase '+phase,rows>500&&missing.length===0,{rows,missing:missing.slice(0,30)});
   }
   // A separate front plane must still hide the same seam.
   await call('mesh.create',{vertices:[1700.5,500,-100,1700.5,1400,-100,1700.5,1400,100,1700.5,500,100],indices:[0,2,1,0,3,2]});await call('scene.select',{ids:[]});await warm();
   const hidden=await hits(await seamMask(),[1220,1230,1240].map(y=>[1700,y,33]));check(storage+' independent cover hides the contact seam',hidden.every(v=>!v),hidden);
  }
  // A long cylinder leaves both triangles incident to its front generator without
  // raster samples. An isolated quad cannot reproduce this: background exposes it.
  await call('scene.new');await call('view.set',{index:2,single:true});
  const rod=await call('scene.create',{type:'cylinder',params:{diameter:10,height:1463,'angle approximation':10}});
  await call('scene.select',{ids:[rod.hash]});
  for(const [axis,value]of [52,190,93].entries())await call('transform.set',{channel:'position',axis,value,coordinates:'world'});
  await call('scene.select',{ids:[]});
  for(const phase of [0,.25,.5]){
   const yaw=12.006601836602544,pitch=.1395987755982983,distance=238.07672003716232;
   const forward=[Math.cos(pitch)*Math.sin(yaw),-Math.sin(pitch),Math.cos(pitch)*Math.cos(yaw)],target=[52+phase,1400,88],eye=target.map((v,k)=>v-forward[k]*distance);
   await call('view.set',{index:0,single:true,shading:'solid-isoparms',camera:[yaw,pitch,1,0,0,...target,...eye,distance]});await warm();const solid=await capture(rod.hash);
   await call('view.set',{shading:'isoparms'});await warm();const wire=await capture(rod.hash);
   const ends=await projectMaskPoints(page,solid,[[52,190,88],[52,1653,88]]);
   const coverage=mask=>{
    const set=new Set(mask.pixels),[a,b]=ends,missing=[];let rows=0;
    for(let y=20;y<Math.min(mask.height-20,700);y++){
     if(y<Math.min(a[1],b[1])||y>Math.max(a[1],b[1]))continue;
     const x=Math.floor(a[0]+(b[0]-a[0])*(y+.5-a[1])/(b[1]-a[1]));if(x<2||x>=mask.width-2)continue;
     rows++;if(![-1,0,1].some(dx=>set.has(y*mask.width+x+dx)))missing.push(y);
    }return {rows,missing};
   },visible=coverage(solid),control=coverage(wire);
   check('Narrow facet preserves the complete stroke at phase '+phase,visible.rows>500&&control.missing.length===0&&visible.missing.length===0,{solid:visible,wire:control});
   await call('view.set',{shading:'solid-isoparms'});await warm();const rear=await hits(await capture(rod.hash),[1100,1200,1300].map(y=>[52,y,98]));
   check('Narrow facet does not expose rear generator at phase '+phase,rear.every(v=>!v),rear);
  }
  await call('scene.new');const template=await call('scene.create',{type:'cube'}),copies=await call('scene.create',{type:'cloner',inputs:[template.hash],params:{'count x':8,'count y':1,'count z':1,'spacing x':160}});await call('scene.select',{ids:[]});await call('view.set',{index:0,single:true,shading:'solid-isoparms',focus:copies.hash});await warm();
  await page.waitForFunction(()=>!!frameEngine.renderer.replicaPerspectiveWire,undefined,{timeout:10000});
  const batch=await capture(copies.hash);check('Lines retain shared instance draw calls',batch.pixels.length>500&&batch.draws.draws<=2&&batch.draws.instances===8,batch.draws);
  await call('view.set',{index:2,single:true,shading:'solid-isoparms',focus:copies.hash});await warm();await call('view.set',{index:0,single:false,shading:'solid-isoparms'});await warm();const resources=await page.evaluate(()=>frameEngine.viewResources());check('Passive solid view owns its visible triangle map',resources.passiveContexts>0&&resources.passiveWireIDBytes>0&&resources.passiveWirePlaneBytes===resources.passiveWireIDBytes*4,resources);await call('view.set',{index:0,single:true});await warm();const measured=await call('diagnostics.frame',{frames:5});frames.push(measured);check('Native CPU/GPU frame budgets',measured.timestampQueries&&measured.frames.every(f=>f.cpuMs<50&&f.gpuMs<50),measured.frames);
  // Hardware clipping must produce strokes even when a source triangle crosses the eye.
  await call('scene.new');await call('mesh.create',{vertices:[-1,-1,-1,1,-1,1,0,1,1],indices:[0,1,2]});await call('scene.select',{ids:[]});await call('view.set',{index:0,single:true,shading:'solid-wire',camera:[0,0,1,0,0,0,0,1,0,0,0,1]});await warm();const crossing=await polygonLineMask(page);check('Eye-crossing triangle produces bounded line pixels',crossing.pixels.length>0&&crossing.pixels.length<crossing.width*crossing.height*.02,{pixels:crossing.pixels.length,width:crossing.width,height:crossing.height});
  return {pass:true,checks,raster,frames};
 }catch(error){return {pass:false,checks,raster,frames,error:error.stack};}
}

// Spline depth
  // Isolated native WebGPU occlusion fixture. No user tab, scene or file is modified.

export async function splineDepthBrowserChecks(page,{legacy=false,requireLegacyLeak=false,captureScreenshot=null}={}){
 const checks=[],timings=[],frames=[],observations=[],coplanarStability=[],thinCovers=[],nearFarCloseups=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
 const measure=async(name,fn,budgetMs=2500)=>{const start=performance.now(),result=await fn(),ms=performance.now()-start;timings.push({name,ms,budgetMs});check(name+' completed latency',ms<budgetMs,{ms,budgetMs});return result;};
 const colors=async point=>{const p=(await call('view.project',{point})).screen,step=await page.evaluate(()=>{const r=FrameViewWindows.find('frame-engine-canvas').getBoundingClientRect();return [r.width/frameEngine.renderer.width,r.height/frameEngine.renderer.height];}),points=[];for(let y=-2;y<=2;y++)for(let x=-2;x<=2;x++)points.push([p[0]+x*step[0],p[1]+y*step[1]]);const {colors}=await call('diagnostics.pixels',{points});return [...new Map(colors.map(c=>[c.join(),c])).values()];};
 const coplanarMask=async()=>{const points=await page.evaluate(()=>{const r=FrameViewWindows.find('frame-engine-canvas').getBoundingClientRect(),dx=r.width/frameEngine.renderer.width,dy=r.height/frameEngine.renderer.height;return Array.from({length:17},(_,i)=>frameEngine.pluginProject([-64+i*8,0,0])).flatMap(p=>[-1,0,1].flatMap(x=>[-1,0,1].map(y=>[p[0]+x*dx,p[1]+y*dy])));});return (await readDiagnosticPixels(call,points)).colors.map(c=>[46,90,106].every((v,k)=>Math.abs(c[k]-v)<=2));};
 const cyan=colors=>colors.some(c=>[46,90,106].every((v,k)=>Math.abs(c[k]-v)<=2));
 let leaks=0;
 try{
  if(!legacy){const wire=await surfaceWireStabilityBrowserChecks(page);check('Surface wire pixel stability and frame budgets',wire.pass,wire);const pan=await surfaceWirePanBrowserChecks(page);check('Surface wire occlusion after pan and zoom',pan.pass,pan);}
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),code=await splineCageShaderSource(html),compilation=await page.evaluate(async code=>{const info=await frameEngine.renderer.device.createShaderModule({label:'exact spline cage qualification',code}).getCompilationInfo();return info.messages.map(m=>({type:m.type,message:m.message,lineNum:m.lineNum,linePos:m.linePos}));},code);check('Exact candidate spline WGSL compiles without errors',!compilation.some(m=>m.type==='error'),compilation);
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
  const data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData();for(const [y,z]of [[-45,3],[0,0],[45,-3]]){const q=K.addSplineSequence(d,false),a=K.addSplineVertex(d,[-80,y,z]),b=K.addSplineVertex(d,[80,y,z]);K.addSplineSegment(d,q,a,b);}return d;});
  const spline=await measure('Create depth fixture curves',()=>call('scene.create',{type:'spline'}));await call('spline.replace',{id:spline.hash,data});
  const mesh=await measure('Create opaque occluder',()=>call('mesh.create',{vertices:[-100,-100,0,100,-100,0,100,100,0,-100,100,0],indices:[0,2,1,0,3,2]}));
  await call('scene.select',{ids:[]});await page.mouse.move(5,5);
  const original=JSON.stringify((await call('spline.inspect',{id:spline.hash})).data);
  const setDistance=async(distance,shading='solid-isoparms')=>{const scale=await page.evaluate(()=>frameEngine.scene.scale),worldDistance=distance/scale;await measure('Set camera distance '+distance,()=>call('view.set',{index:0,single:true,mode:'object',shading,camera:[0,0,1,0,0,0,0,0,0,0,-worldDistance,worldDistance]}));};
  const observe=async label=>{await page.mouse.move(5,5);await call('diagnostics.frame',{frames:2});const hidden=await colors([0,-45,3]),coincident=await colors([0,0,0]),foreground=await colors([0,45,-3]),state=await page.evaluate(()=>({clip:JSON.parse(FrameViewWindows.find('frame-engine-canvas').dataset.clip),scale:frameEngine.scene.scale}));observations.push({label,hidden,coincident,foreground,...state});if(cyan(hidden))leaks++;if(!legacy)check(label+' opaque surface hides rear curve',!cyan(hidden),hidden);observations.at(-1).coplanarVisible=cyan(coincident);const stationary=[];for(let repeat=0;repeat<4;repeat++){await call('diagnostics.frame',{frames:1});stationary.push(await coplanarMask());}coplanarStability.push({label,visible:stationary});check(label+' stationary coplanar sample does not toggle visibility',stationary.every(v=>JSON.stringify(v)===JSON.stringify(stationary[0])),stationary);check(label+' foreground curve remains visible',cyan(foreground),foreground);await call('scene.update',{id:mesh.hash,visible:false});await call('diagnostics.frame',{frames:2});const exposed=await colors([0,-45,3]);check(label+' hidden-line probe is visible when occluder is removed',cyan(exposed),exposed);await call('scene.update',{id:mesh.hash,visible:true});};
  for(const shading of ['solid-isoparms','solid-wire','solid']){await call('view.set',{shading});for(const distance of [2,4,8,4,2]){await setDistance(distance,shading);await observe(shading+' distance '+distance);}const r=await call('diagnostics.frame',{frames:5});frames.push({name:shading,...r});check(shading+' CPU/GPU frame budgets',r.timestampQueries&&r.frames.every(f=>f.cpuMs<50&&f.gpuMs<100),r);}
  for(const distance of [2,4,8]){const hits=coplanarStability.filter(r=>r.label==='solid-isoparms distance '+distance);if(hits.length>1)check('Return to camera distance '+distance+' restores coplanar coverage',JSON.stringify(hits[0].visible[0])===JSON.stringify(hits.at(-1).visible[0]),hits);}
  // Thin covers target sixteen D24 levels analytically using the
  // current clip equation; actual raster depth remains a native gate. Smaller unresolved separations are a recorded CPU limit.
  for(const distance of [2,8,32]){
   await setDistance(distance);const state=await page.evaluate(()=>({clip:JSON.parse(FrameViewWindows.find('frame-engine-canvas').dataset.clip),scale:frameEngine.scene.scale})),[near,far]=state.clip,z=distance,ndc=far*(z-near)/(z*(far-near)),target=ndc+16/(2**24-1),gap=(near*far/(far-target*(far-near))-z)/state.scale;
   check('Thin cover finite gap at '+distance,Number.isFinite(gap)&&gap>0,{gap,state});// Use the native cage kernel rather than depending on serialized vertex fields.
   const thinData=await page.evaluate(gap=>{const K=FrameSpline.K(),d=K.createSplineData();for(const [y,z]of [[-45,gap],[0,0],[45,-gap]]){const q=K.addSplineSequence(d,false),a=K.addSplineVertex(d,[-80,y,z]),b=K.addSplineVertex(d,[80,y,z]);K.addSplineSegment(d,q,a,b);}return d;},gap);
   await call('spline.replace',{id:spline.hash,data:thinData});await call('diagnostics.frame',{frames:2});const hidden=await colors([0,-45,gap]),foreground=await colors([0,45,-gap]);if(!legacy)check('Thin rear line stays behind opaque cover at '+distance,!cyan(hidden),{gap,hidden,state});check('Thin foreground line remains visible at '+distance,cyan(foreground),{gap,foreground,state});await call('scene.update',{id:mesh.hash,visible:false});await call('diagnostics.frame',{frames:2});const exposed=await colors([0,-45,gap]);check('Thin rear sample is exposed without cover at '+distance,cyan(exposed),exposed);await call('scene.update',{id:mesh.hash,visible:true});thinCovers.push({distance,gap,state,hidden,foreground,exposed});
  }
  await call('spline.replace',{id:spline.hash,data});
  const saved=await call('scene.export',{includeData:true});await measure('HASH reopen depth fixture',()=>call('scene.open',{name:'spline-depth.hash',base64:saved.base64}),10000);await setDistance(8,'solid');await observe('HASH reopen');
  check('Camera, shading and roundtrip preserve native authored curves',JSON.stringify((await call('spline.inspect',{id:spline.hash})).data)===original);
  // Preserve close detail under the large guide far plane, including an eye inside
  // the scene bbox. This is a separate native gate from the fixed-ratio witnesses.
  // Historical forced-ratio diagnostics intentionally clip these tiny cases; ordinary v2 acceptance must always run them.
  if(!requireLegacyLeak)for(const fixture of [{name:'tiny entirely ahead',distance:.05,half:.01,y:.003,gap:.000005,inside:false},{name:'tiny inside bbox',distance:.001,half:.0002,y:.00006,gap:.000005,inside:true}]){
   await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});const d=await page.evaluate(({half,y,gap})=>{const K=FrameSpline.K(),d=K.createSplineData();for(const [yy,zz]of [[-y,gap],[0,0],[y,-gap]]){const q=K.addSplineSequence(d,false),a=K.addSplineVertex(d,[-half*.8,yy,zz]),b=K.addSplineVertex(d,[half*.8,yy,zz]);K.addSplineSegment(d,q,a,b);}return d;},fixture),line=await call('scene.create',{type:'spline'});await call('spline.replace',{id:line.hash,data:d});const h=fixture.half,cover=await call('mesh.create',{vertices:[-h,-h,0,h,-h,0,h,h,0,-h,h,0],indices:[0,2,1,0,3,2]});if(fixture.inside)await call('mesh.create',{vertices:[.03,.03,-.002,.04,.03,-.002,.03,.04,-.002],indices:[0,2,1]});await call('scene.select',{ids:[]});await call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',camera:[0,0,1,0,0,0,0,0,0,0,-fixture.distance,fixture.distance]});await call('diagnostics.frame',{frames:2});const hidden=await colors([0,-fixture.y,fixture.gap]),front=await colors([0,fixture.y,-fixture.gap]),clip=await page.evaluate(()=>JSON.parse(FrameViewWindows.find('frame-engine-canvas').dataset.clip));check(fixture.name+' clips neither front curve nor local detail',cyan(front),{front,clip});if(!legacy)check(fixture.name+' separate opaque cover hides rear curve',!cyan(hidden),{hidden,clip});await call('scene.update',{id:cover.hash,visible:false});await call('diagnostics.frame',{frames:2});const exposed=await colors([0,-fixture.y,fixture.gap]);check(fixture.name+' rear sample is visible without cover',cyan(exposed),{exposed,clip});nearFarCloseups.push({...fixture,clip,ratio:clip[1]/clip[0],hidden,front,exposed});
  }
  if(requireLegacyLeak)check('Legacy shader negative control reproduces rear-line leak at fixed clipping',leaks>0,{leaks});
  const corners=await splineCornerBrowserChecks(page,{strict:!legacy,captureScreenshot});check('Concave-corner occlusion suite',corners.pass,corners);
  return {pass:true,legacy,closeDetailsQualification:requireLegacyLeak?'EXCLUDED: historical fixed-ratio diagnostic, not v2 acceptance':'REQUIRED: scene-safe v2 close geometry',checks,timings,frames,observations,coplanarStability,thinCovers,nearFarCloseups,leaks,corners};
 }catch(error){return {pass:false,legacy,checks,timings,frames,observations,coplanarStability,thinCovers,nearFarCloseups,leaks,error:error.stack};}
}
export {splineCageShaderSource};

// Plain polygon lines
function lightness(rgb){
 const linear=rgb.slice(0,3).map(byte=>{const c=byte/255;return c<=.04045?c/12.92:((c+.055)/1.055)**2.4;});
 const y=.2126*linear[0]+.7152*linear[1]+.0722*linear[2];
 return y<=216/24389?(24389/27)*y:116*Math.cbrt(y)-16;
}

async function probePixels(page,world){
 return page.evaluate(world=>{
  const r=frameEngine.renderer,rect=frameEngine.pluginView().rect,sx=rect.width/r.width,sy=rect.height/r.height;
  return world.flatMap(p=>{
   const [x,y]=frameEngine.pluginProject(p),px=Math.floor((x-rect.left)/sx),py=Math.floor((y-rect.top)/sy);
   return [-1,0,1].flatMap(dy=>[-1,0,1].map(dx=>[rect.left+(px+dx+.5)*sx,rect.top+(py+dy+.5)*sy]));
  });
 },world);
}

async function adaptiveMaterialChecks(page,call,check){
 const z=-17.11,centers=[[-52,53,z],[52,53,z]];
 const vertices=[-92,13,z,-12,13,z,-12,93,z,-92,93,z,12,13,z,92,13,z,92,93,z,12,93,z];
 const settle=async shading=>{
  await call('view.set',{shading});await call('diagnostics.frame',{frames:2});
  await page.waitForFunction(()=>!frameEngine.renderer.materialState?.pending.size);await call('diagnostics.frame',{frames:1});
 };
 const compare=async(world,mode='solid-wire')=>{
  const points=await probePixels(page,world);await settle('solid');const solid=(await readDiagnosticPixels(call,points)).colors;
  await settle(mode);const wire=(await readDiagnosticPixels(call,points)).colors;
  return world.map((_,i)=>{
   const colors=wire.slice(i*9,i*9+9),delta=colors.map((c,j)=>lightness(c)-lightness(solid[i*9+j]));
   return {min:Math.min(...delta),max:Math.max(...delta),ink:colors[delta.indexOf(delta.reduce((a,b)=>Math.abs(a)>Math.abs(b)?a:b))]};
  });
 };
 await call('scene.new');const mesh=await call('mesh.create',{vertices,indices:[0,2,1,0,3,2,4,6,5,4,7,6]});
 const blue=await call('material.create',{params:{h:222,s:66,l:12,rough:12,metal:45}});
 const sand=await call('material.create',{params:{h:38,s:70,l:74}});
 await call('material.assign',{id:mesh.hash,material:blue.uid});await call('material.assign',{id:mesh.hash,material:sand.uid,faces:[2,3]});
 await call('scene.select',{ids:[]});await page.mouse.move(5,5);
 for(const classified of [false,true]){
  if(classified)await page.evaluate(hash=>{
   const K=FrameSpline.K(),d=K.createSplineData(),seq=K.addSplineSequence(d,true);
   const ids=[[-92,13],[-12,13],[-12,93],[-92,93]].map(([x,y])=>K.addSplineVertex(d,[x,y,-17.11]));
   ids.forEach((a,i)=>K.addSplineSegment(d,seq,a,ids[(i+1)%ids.length]));return frameEngine.setSplineDisplay(hash,d,true);
  },mesh.hash);
  for(const yaw of [0,.26]){
   const pitch=.12,d=400,eye=[-Math.cos(pitch)*Math.sin(yaw)*d,Math.sin(pitch)*d,-Math.cos(pitch)*Math.cos(yaw)*d];
   await call('view.set',{index:0,single:true,camera:[yaw,pitch,1,0,0,0,0,0,...eye,d]});
   const [dark,light]=await compare(centers),label=(classified?'Classified':'Plain')+' per-face materials at yaw '+yaw;
   check(label+' lighten dark blue and darken sand within bounded lightness',dark.max>=5&&dark.max<=13&&dark.min>=-.8&&light.min<=-5&&light.min>=-13&&light.max<=.8,{dark,light});
   check(label+' keep the material hues',dark.ink[2]>dark.ink[0]&&light.ink[0]>light.ink[2],{blue:dark.ink,sand:light.ink});
  }
  const iso=await compare(centers,'solid-isoparms');
  check((classified?'Classified':'Plain')+' triangle diagonals follow Isoparms visibility',classified?
   iso.every(p=>Math.abs(p.min)<1&&Math.abs(p.max)<1):iso[0].max>5&&iso[1].min< -5,iso);
 }
 const graphite=await call('material.create',{params:{h:0,s:0,l:0}});
 await call('material.assign',{id:mesh.hash,material:graphite.uid});await call('scene.select',{ids:[]});
 await settle('wireframe');await page.waitForFunction(()=>!!frameEngine.renderer.wireRaster?.pixels);
 const points=await probePixels(page,[centers[1]]),readWire=async()=> (await readDiagnosticPixels(call,points)).colors;
 const native=await readWire();
 try{
  await page.evaluate(()=>{const r=frameEngine.renderer;window.__savedWireRaster=r.wireRaster;r.wireRaster=null;});
  await call('diagnostics.frame',{frames:2});const fallback=await readWire();
  const expectedLuma=await page.evaluate(()=>255*(frameOrthoMajorGrid+.09));
  const isTint=c=>{const [r,g,b]=c,span=Math.max(r,g,b)-Math.min(r,g,b);return span>=32&&span<=40&&Math.abs(.2126*r+.7152*g+.0722*b-expectedLuma)<=3;};
  const sameTint=native.some(a=>isTint(a)&&fallback.some(b=>isTint(b)&&a.slice(0,3).every((v,k)=>Math.abs(v-b[k])<=1)));
  check('Black material retains the same muted visible wire tint in both raster paths',sameTint,{native,fallback,expectedLuma});
 }finally{await page.evaluate(()=>{frameEngine.renderer.wireRaster=window.__savedWireRaster;delete window.__savedWireRaster;});}

 await call('scene.new');
 // Identical flat material and lighting, with a coarse diagonal on the left and
 // subpixel strips on the right. Measure actual spacing in this viewport.
 const dense=vertices.slice(0,12),indices=[0,2,1,0,3,2],strips=700,step=80/strips;
 for(let i=0;i<=strips;i++){
  const x=12+i*step;dense.push(x,13,z,x,93,z);
  if(i){const a=4+(i-1)*2;indices.push(a,a+3,a+2,a,a+1,a+3);}
 }
 const fine=await call('mesh.create',{vertices:dense,indices});
 await call('scene.select',{ids:[]});await call('view.set',{index:2,single:true,focus:fine.hash});
 const [p,q]=await Promise.all([52,52+step].map(x=>call('view.project',{point:[x,53,z]})));
 const spacing=Math.hypot(p.screen[0]-q.screen[0],p.screen[1]-q.screen[1])*await page.evaluate(()=>frameEngine.renderer.width/frameEngine.pluginView().rect.width);
 const [coarse,subpixel]=await compare(centers);
 check('Subpixel mesh retains a softer visible stroke at the same view scale',spacing<1&&coarse.min< -5&&subpixel.min< -1&&Math.abs(subpixel.min/coarse.min)<.72,{spacing,coarse,subpixel});
}

async function twoSidedSurfaceChecks(page){
 const checks=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+' '+JSON.stringify(detail));};
 const vertices=[-120,-120,-120, 120,-120,-120, 120,120,-120, -120,120,-120,
                 -120,-120,120, 120,-120,120, 120,120,120, -120,120,120];
 const indices=[0,2,1,0,3,2, 4,5,6,4,6,7, 1,2,6,1,6,5, 0,4,7,0,7,3, 0,1,5,0,5,4, 3,7,6,3,6,2];
 try{
  await page.mouse.move(5,5);
  for(const storage of ['auto','texture']){
   const colors=new Map();
   for(const variant of ['outward','inward','instance']){
    await call('scene.new');
    const box=await call('mesh.create',{storage,vertices,indices:variant==='inward'?indices.slice().reverse():indices});
    const behind=await call('mesh.create',{storage,vertices:[-260,-260,240,260,-260,240,0,260,240],indices:[0,2,1]});
    for(const [owner,h] of [[box,0],[behind,240]]){
     const material=await call('material.create',{params:{h,s:95,l:53}});
     await call('material.assign',{id:owner.hash,material:material.uid});
    }
    let target=box;
    if(variant==='instance'){
     target=await call('scene.create',{type:'instance',params:{object:box.hash}});
     await call('scene.update',{id:box.hash,visible:false});
    }
    await call('scene.select',{ids:[]});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid',camera:[0,0,1,0,0,0,0,0,0,0,-20,20]});
    const point=(await call('view.project',{point:[13,29,120]})).screen;
    const label=storage+' '+variant;
    for(const shading of ['solid','solid-wire','solid-isoparms']){
     await call('view.set',{shading});
     const pixel=(await call('diagnostics.pixels',{points:[point]})).colors[0];
     const hit=(await call('view.pick',{x:point[0],y:point[1]})).point;
     const ref=colors.get(shading)||pixel;
     check(label+' '+shading+' inside wall and ray',pixel[0]>pixel[2]*2&&pixel[0]>45&&
       pixel.every((v,i)=>Math.abs(v-ref[i])<=1)&&Math.abs(hit?.[2]-120)<.01,{point,pixel,ref,hit});
     colors.set(shading,pixel);
    }
    if(variant==='outward'){
     // Force the two octahedral poles on the live GPU stream, leaving
     // triangle winding, logical vertex IDs and object transforms intact.
     await call('view.set',{shading:'solid'});
     for(const pole of [0,0x7fff7fff]){
      await page.evaluate(async({id,pole})=>{
       const gpu=frameEngine.renderer.device,mesh=frameEngine.scene.meshes.find(m=>m.hashId===id);
       const data=Uint32Array.of(pole);
       for(const part of mesh.parts||[mesh])for(let i=0;i<part.normalCount;++i)gpu.queue.writeBuffer(part.normals,i*8+4,data);
       await frameEngine.draw(true);
      },{id:box.hash,pole});
      const pixel=(await call('diagnostics.pixels',{points:[point]})).colors[0],ref=colors.get('solid');
      check(label+' independent normal sign '+pole,pixel.every((v,i)=>Math.abs(v-ref[i])<=1),{pixel,ref});
     }
    }
    await page.mouse.click(...point);
    const selected=(await call('scene.inspect')).objects.filter(o=>o.selected).map(o=>o.hash);
    check(label+' inside click selects nearer wall',selected.length===1&&selected[0]===target.hash,{selected,id:target.hash});
    await page.mouse.move(5,5);
   }
  }
  // Sample the exit interface from inside glass. A finite emitter makes a
  // reversed refraction ratio visible at the boundary of its image.
  const points=Array.from({length:25*17},(_,i)=>[(i%25+.5)/25,(Math.floor(i/25)+.5)/17]);
  let baseline;
  for(const variant of ['outward','inward','mirrored']){
   await call('scene.new');
   const box=await call('mesh.create',{vertices,indices:variant==='inward'?indices.slice().reverse():indices});
   const emitter=await call('mesh.create',{vertices:[-70,-70,260, 70,-70,260, 70,70,260, -70,70,260],indices:[0,2,1,0,3,2]});
   if(variant==='mirrored')await call('transform.setLiveBatch',{items:[{id:box.hash,matrix:[-1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]}]});
   const glass=await call('material.create',{params:{h:0,s:0,l:100,rough:0,metal:0,opac:100,ior:1.5}});
   const red=await call('material.create',{params:{h:0,s:100,l:50,emm:300}});
   await call('material.assign',{id:box.hash,material:glass.uid});
   await call('material.assign',{id:emitter.hash,material:red.uid});
   await call('scene.select',{ids:[]});
   await call('view.set',{index:0,single:true,mode:'object',shading:'solid',camera:[0,0,1,0,0,0,0,0,0,0,-20,20]});
   await call('scene.create',{type:'render',params:{realtime:'off',samples:8,environment:'off','resolution x':150,'resolution y':102}});
   await call('scene.select',{ids:[]});
   await call('render.export',{kind:'image',download:false});
   const pixels=(await call('render.pixels',{points,linear:true})).colors;
   const mask=pixels.map(([r,g,b])=>r>g+.2&&r>b+.2),lit=mask.filter(Boolean).length;
   baseline??=mask;
   const changed=mask.filter((v,i)=>v!==baseline[i]).length;
   check(variant+' glass seen from inside',mask[Math.floor(mask.length/2)]&&lit<points.length&&!changed,
     {lit,changed,center:pixels[Math.floor(mask.length/2)]});
  }
  return {pass:true,checks};
 }catch(error){return {pass:false,checks,error:error.stack};}
 finally{await call('scene.new');}
}

async function plainPolygonLinesBrowserChecks(page){
 const checks=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
 const warm=async()=>{await page.waitForFunction(()=>frameEngine.renderer.plainWireSurfaces?.get((!!frameEngine.pluginView().index)+':false')?.pipeline);await call('diagnostics.frame',{frames:2});};
 const hits=async(mask,points)=>{const screens=await projectMaskPoints(page,mask,points),set=new Set(mask.pixels);return screens.map(([x,y])=>[-1,0,1].some(dx=>[-1,0,1].some(dy=>set.has((Math.floor(y)+dy)*mask.width+Math.floor(x)+dx))));};
 try{
  for(const storage of ['auto','texture'])for(const index of [0,2]){
   const label=storage+' view '+index,rearZ=index===0?2:-2;
   await call('scene.new');const triangle=await call('mesh.create',{storage,vertices:[-70,7,rearZ,70,7,rearZ,0,67,rearZ],indices:[0,2,1]});await call('scene.select',{ids:[]});
   await call('view.set',{index,single:true,shading:'solid-wire',focus:triangle.hash});if(index===0)await call('view.set',{camera:[0,0,1,0,0,0,0,0,0,0,-400,400]});await warm();
   const probes=[[-10,7,rearZ],[10,7,rearZ]],visible=await polygonLineMask(page);check(label+' visible polygon edge is drawn',(await hits(visible,probes)).every(Boolean),{pixels:visible.pixels.length});
   await call('view.set',{shading:'solid-isoparms'});await warm();const isoparms=await polygonLineMask(page);check(label+' both Solid line modes retain identical polygon pixels',JSON.stringify(visible.pixels)===JSON.stringify(isoparms.pixels),{wire:visible.pixels.length,isoparms:isoparms.pixels.length});
   await call('mesh.create',{storage,vertices:[-80,-20,0,80,-20,0,80,20,0,-80,20,0],indices:[0,2,1,0,3,2]});await call('scene.select',{ids:[]});await warm();const hidden=await polygonLineMask(page);check(label+' foreground geometry hides rear edges',(await hits(hidden,probes)).every(v=>!v),{hits:await hits(hidden,probes)});
   const routing=await page.evaluate(()=>({lines:JSON.parse(document.querySelector('#frame-engine-canvas').dataset.surfaceLines),derived:frameEngine.scene.meshes.flatMap(m=>(m.parts||[m]).filter(p=>p.nativeSurfaceLines)),masks:frameEngine.scene.meshes.some(m=>(m.parts||[m]).some(p=>p.splineWireEdges))}));check(label+' plain polygons avoid cage classification and edge passes',routing.lines.draws===0&&!routing.derived.length&&!routing.masks,routing);
   // The occluder and rear edge must also agree when they share one owner.
   await call('scene.new');await call('mesh.create',{storage,vertices:[-70,7,rearZ,70,7,rearZ,0,67,rearZ,-80,-20,0,80,-20,0,80,20,0,-80,20,0],indices:[0,2,1,3,5,4,3,6,5]});await call('scene.select',{ids:[]});await call('view.set',{index,single:true,shading:'solid-wire'});if(index===0)await call('view.set',{camera:[0,0,1,0,0,0,0,0,0,0,-40,40]});await warm();const self=await polygonLineMask(page);check(label+' close surface hides its own rear edges',(await hits(self,probes)).every(v=>!v),{hits:await hits(self,probes)});
  }
  // Measure real pixel contrast across a shared edge, away from the grid and
  // other diagonals. A wide black/antialias skirt fails even when edge hits pass.
  for(const storage of ['auto','texture'])for(const index of [0,2]){
   await call('scene.new');const z=-17.11,x=5.37,panel=await call('mesh.create',{storage,vertices:[-81.13,7.12,z,x,7.12,z,80.83,7.12,z,-81.13,107.12,z,x,107.12,z,80.83,107.12,z],indices:[0,4,1,0,3,4,1,5,2,1,4,5]});await call('scene.select',{ids:[]});await call('view.set',{index,single:true,shading:'solid-wire',focus:panel.hash});if(index===0)await call('view.set',{camera:[0,0,1,0,0,0,0,0,0,0,-400,400],index,shading:'solid-wire'});
   const original=(await call('scene.inspect')).view.camera;
   for(const phase of [0,.25,.5,.75]){
    const camera=original.slice();if(index===0){camera[8]+=phase;camera[5]+=phase;}else camera[15]+=phase*camera[17]*2/(await page.locator('#frame-engine-canvas').boundingBox()).height;
    await call('view.set',{camera,index,single:true,shading:'solid-wire'});await warm();
    const points=await page.evaluate(({x,z})=>{const r=frameEngine.renderer,rect=document.querySelector('#frame-engine-canvas').getBoundingClientRect();return [32,57,82].flatMap(y=>{const p=frameEngine.pluginProject([x,y,z]),px=Math.floor((p[0]-rect.left)*r.width/rect.width),py=Math.floor((p[1]-rect.top)*r.height/rect.height);return [-3,-2,-1,0,1,2,3].map(dx=>[rect.left+(px+dx+.5)*rect.width/r.width,rect.top+(py+.5)*rect.height/r.height]);});},{x,z});
    const lines=(await readDiagnosticPixels(call,points)).colors;await call('view.set',{shading:'solid'});const solid=(await readDiagnosticPixels(call,points)).colors;await call('view.set',{shading:'solid-wire'});
    const profiles=[0,1,2].map(row=>{
     const contrast=lines.slice(row*7,row*7+7).map((c,j)=>lightness(solid[row*7+j])-lightness(c));
     const peak=Math.max(...contrast);return {width:contrast.reduce((a,b)=>a+b,0)/peak,peak};
    });
    check(storage+' view '+index+' thin moderate-contrast polygon stroke at phase '+phase,profiles.every(p=>p.width>=1.4&&p.width<=2.3&&p.peak>=6&&p.peak<=12),profiles);
    const mask=await polygonLineMask(page);check(storage+' view '+index+' thin silhouette stays visible at phase '+phase,(await hits(mask,[[-81.13,47,z],[80.83,47,z],[-20,7.12,z],[-20,107.12,z]])).every(Boolean),{phase});
   }
  }
  await call('scene.new');const source=await call('mesh.create',{vertices:[-40,7,0,40,7,0,0,60,0],indices:[0,2,1]}),copies=await call('scene.create',{type:'cloner',inputs:[source.hash],params:{'count x':3,'count y':1,'count z':1,'spacing x':120}});await call('scene.select',{ids:[]});await call('view.set',{index:0,single:true,shading:'solid-wire',focus:copies.hash});
  await page.waitForFunction(()=>!!frameEngine.renderer.replicaPerspectiveWirePlain?.pipeline);await call('diagnostics.frame',{frames:2});const instances=await polygonLineMask(page),batch=await page.evaluate(()=>frameEngine.renderer.replicaDraws.get(0));check('Plain affine instances shade their edges without cage overlays',instances.pixels.length>100&&instances.draws.draws===0&&batch.instances===3&&batch.calls===1,{pixels:instances.pixels.length,lines:instances.draws,batch});
  await adaptiveMaterialChecks(page,call,check);
  await call('scene.new');return {pass:true,checks};
 }catch(error){await mkdir(new URL('results/',import.meta.url),{recursive:true});await page.screenshot({path:fileURLToPath(new URL('results/plain-polygon-lines-failure.png',import.meta.url))});return {pass:false,checks,error:error.stack,state:await call('view.set'),pipelines:await page.evaluate(()=>[...frameEngine.renderer.plainWireSurfaces||[]].map(([k,v])=>[k,!!v.pipeline]))};}
}
export {plainPolygonLinesBrowserChecks};

// Camera view
  // Pause the real camera readback so cancellation can be exercised even on fast GPUs.
export async function holdCameraReadback(page){
  await page.evaluate(()=>{
    const original=GPUBuffer.prototype.mapAsync;
    let release;const gate=new Promise(resolve=>release=resolve);
    GPUBuffer.prototype.mapAsync=async function(...args){
      if(this.label==='Camera output readback')await gate;
      return original.apply(this,args);
    };
    window.releaseCameraReadback=()=>{GPUBuffer.prototype.mapAsync=original;delete window.releaseCameraReadback;release();};
  });
}

export async function cameraViewChecks(page){
  const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  await call('scene.new');
  const object=await call('scene.create',{type:'cube'});
  await call('view.set',{index:0,single:true,focus:object.hash,shading:'solid'});
  const camera=await call('scene.create',{type:'render',params:{'resolution x':160,'resolution y':96}});
  await call('scene.select',{ids:[camera.hash]});await page.locator('#tabAttributes').click();
  const labels=await page.locator('#attrContent .attr-lab').allTextContents();
  assert.equal(labels[labels.indexOf('resolution')+1]?.toLowerCase(),'samples');
  assert.equal(await page.locator('#attrContent [data-field="denoiser"]').count(),0);
  assert.equal(await page.locator('#attrContent [data-field="quality"]').count(),0);
  const rows=await page.locator('.ob-row[data-id]').count();assert.ok(rows>=2);
  await page.locator('.ob-row[data-id="'+camera.id+'"] .ob-name').click({button:'right'});
  assert.ok(await page.getByRole('menuitem',{name:'Group',exact:true}).isVisible());
  assert.equal(await page.getByRole('menuitem',{name:/denoiser/i}).count(),0);
  await page.keyboard.press('Escape');
  const params=async()=>(await call('scene.inspect')).objects.find(n=>n.hash===camera.hash).params;
  assert.equal((await params()).renderer,'Path tracer');
  assert.equal((await call('render.inspect')).visible,true);
  await call('scene.update',{id:camera.hash,params:{samples:512}});assert.equal((await params()).samples,512);
  await call('edit.history',{action:'undo'});assert.equal((await params()).samples,64);
  await call('edit.history',{action:'redo'});assert.equal((await params()).samples,512);
  const saved=await call('scene.export',{includeData:true});
  await call('scene.open',{name:'camera-output.hash',base64:saved.base64});
  assert.equal((await params()).samples,512);
  await call('scene.select',{ids:[camera.hash]});await page.locator('#tabAttributes').click();
  await call('scene.update',{id:camera.hash,params:{samples:6}});
  const ptOut=await call('render.export',{kind:'image',download:false});
  assert.equal(ptOut.width,160);assert.equal(ptOut.height,96);assert.ok(ptOut.bytes>0);
  const ptPixels=await call('render.pixels',{points:[[.5,.5],[0,0]]});
  assert.ok(ptPixels.colors.every(c=>c.length===4&&c[3]===255));assert.notDeepEqual(ptPixels.colors[0],ptPixels.colors[1]);
  const ptLinear=await call('render.pixels',{points:[[.5,.5],[0,0]],linear:true});
  assert.ok(ptLinear.colors.every(c=>c.length===4&&c.every(Number.isFinite)));
  await call('scene.update',{id:camera.hash,params:{renderer:'Viewport'}});
  assert.equal(await page.locator('#frameRenderLabel').textContent(),'render');
  const output=await call('render.export',{kind:'image',download:false});
  assert.equal(output.width,160);assert.equal(output.height,96);assert.ok(output.bytes>0);
  const pixels=await call('render.pixels',{points:[[.5,.5],[0,0]]});
  assert.ok(pixels.colors.every(c=>c.length===4&&c[3]===255));assert.notDeepEqual(pixels.colors[0],pixels.colors[1]);
  await assert.rejects(call('render.pixels',{points:[[.5,.5]],linear:true}),/display RGBA/);
  for(const single of [false,true]){
    await call('view.set',{index:0,single});
    const capture=page.waitForEvent('download');
    await page.locator('#frameRenderToggle').click();
    const file=await capture;assert.equal(file.suggestedFilename(),'frame-view.png');
    const stream=await file.createReadStream(),chunks=[];for await(const c of stream)chunks.push(c);
    const png=Buffer.concat(chunks);
    const dimensions=await page.locator('#frame-engine-canvas').evaluate(c=>[c.width,c.height]);
    assert.deepEqual([png.readUInt32BE(16),png.readUInt32BE(20)],dimensions);
  }
  await holdCameraReadback(page);
  const download=file=>{throw Error('Cancelled export downloaded '+file.suggestedFilename());};
  page.on('download',download);
  try{
    await page.locator('#frameRenderImage').click();
    await page.waitForFunction(()=>/^\d+%$/.test(document.getElementById('frameRenderLabel')?.textContent||''));
    await page.getByRole('button',{name:'Stop image render',exact:true}).click();
  }finally{await page.evaluate(()=>releaseCameraReadback());}
  await page.waitForFunction(()=>!frameEngine.renderState().exportKind);page.off('download',download);
  assert.equal(await page.locator('#frameRenderLabel').textContent(),'render');
  assert.ok((await call('render.start')).visible);assert.equal((await call('render.stop')).visible,false);
  await call('scene.new');assert.equal((await call('render.inspect')).hasImage,false);
  return {pass:true,width:output.width,height:output.height};
}

// Camera antialias
const {cameraAntialiasChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  const width=193,height=129;
const shapes=[
  [[6.3,15.9],[94.2,2.7],[47.8,61.6]],
  [[103.2,7.4],[182.6,82.8],[127.1,48.2]],
  [[9.2,84.8],[86.6,62.5],[87.2,64.3],[9.8,86.6]],
  [[16,99],[97,99],[97,100],[16,100]],
  [[133,95],[179,95],[179,117],[133,117]]
];

// Clip the actual polygons to the pixel square. This reference has no noise,
// subpixel grid or shared edge-detection code with the camera.
function pixelArea(shape,x,y){
  let polygon=shape;
  for(const [axis,edge,sign] of [[0,x,1],[0,x+1,-1],[1,y,1],[1,y+1,-1]]){
    const clipped=[];
    for(let i=0;i<polygon.length;i++){
      const a=polygon[i],b=polygon[(i+1)%polygon.length],da=(a[axis]-edge)*sign,db=(b[axis]-edge)*sign;
      if(da>=0)clipped.push(a);
      if((da>=0)!==(db>=0)){const t=da/(da-db);clipped.push(a.map((v,k)=>v+t*(b[k]-v)));}
    }
    polygon=clipped;
  }
  return Math.abs(polygon.reduce((sum,a,i)=>{const b=polygon[(i+1)%polygon.length];return sum+a[0]*b[1]-b[0]*a[1];},0))*.5;
}
function coverageImage(){
  const result=new Float64Array(width*height);
  for(const shape of shapes){
    const xs=shape.map(p=>p[0]),ys=shape.map(p=>p[1]);
    for(let y=Math.floor(Math.min(...ys));y<Math.ceil(Math.max(...ys));y++)
      for(let x=Math.floor(Math.min(...xs));x<Math.ceil(Math.max(...xs));x++)result[y*width+x]+=pixelArea(shape,x,y);
  }
  return result;
}
async function cameraAntialiasChecks(page){
  const errors=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  page.on('pageerror',e=>errors.push(e.message));
  page.on('console',m=>{if(m.type()==='error')errors.push(m.text());});
  const adapter=await page.evaluate(()=>{
    const device=frameEngine.renderer.device;device.pushErrorScope('validation');
    const a=device.adapterInfo;return {vendor:a.vendor,description:a.description,architecture:a.architecture,fallback:a.isFallbackAdapter};
  });
  assert.equal(adapter.fallback,false);
  const areas=coverageImage();
  await call('scene.new');await call('view.set',{index:0,single:true});
  const camera=await call('scene.create',{type:'render',params:{renderer:'Viewport',realtime:'off',samples:1,environment:'off','resolution x':width,'resolution y':height}});
  const cam=(await call('scene.inspect')).view.frame,depth=140,scale=2*depth*Math.tan(45*Math.PI/360)/height;
  const vertices=shapes.flat().flatMap(([x,y])=>cam.position.map((v,k)=>v+depth*cam.forward[k]+scale*((x-width/2)*cam.right[k]+(height/2-y)*cam.up[k])));
  let offset=0;const indices=[];
  for(const shape of shapes){for(let i=1;i<shape.length-1;i++)indices.push(offset,offset+i,offset+i+1);offset+=shape.length;}
  const mesh=await call('mesh.create',{name:'Camera coverage',vertices,indices});
  const mat=await call('material.create',{params:{h:0,s:0,l:100,emm:100,rough:100}});
  await call('material.assign',{id:mesh.hash,material:mat.uid});
  const raster=await call('render.export',{kind:'image',download:false});assert.ok(raster.bytes>0&&raster.width===width&&raster.height===height);
  const bytes=await page.evaluate(async({width,height})=>{
    const bytes=[];for(let i=0;i<width*height;i+=64){
      const points=Array.from({length:Math.min(64,width*height-i)},(_,k)=>[((k+i)%width+.5)/width,(Math.floor((k+i)/width)+.5)/height]);
      bytes.push(...(await frameAI.call('render.pixels',{points})).colors.map(c=>c[0]));
    }return bytes;
  },{width,height});
  const bg=bytes[0],fg=bytes[108*width+150];
  assert.ok(Math.abs(fg-bg)>40,JSON.stringify({bg,fg,range:[Math.min(...bytes),Math.max(...bytes)]}));
  let error=0,count=0,aligned=0;
  for(let i=0;i<areas.length;i++){
    const a=areas[i],delta=Math.abs((bytes[i]-bg)/(fg-bg)-a);
    if(a>1e-5&&a<1-1e-5){error+=delta;count++;}
    if(Math.floor(i/width)>92)aligned=Math.max(aligned,delta);
  }
  const viewport={coverageMAE:error/count,aligned,foreground:fg,background:bg};
  console.log('Viewport coverage',JSON.stringify(viewport));
  // The viewport material varies slightly with view angle across the flat face.
  assert.ok(viewport.coverageMAE<.12&&aligned<.10,JSON.stringify(viewport));
  // Also validate Path tracer linear QMC anti-aliasing coverage on the same exact reference polygons.
  await call('scene.update',{id:camera.hash,params:{renderer:'Path tracer',samples:32}});
  const ptImg=await call('render.export',{kind:'image',download:false});assert.ok(ptImg.bytes>0&&ptImg.width===width&&ptImg.height===height);
  const ptVals=await page.evaluate(async({width,height})=>{
    const vals=[];for(let i=0;i<width*height;i+=64){
      const points=Array.from({length:Math.min(64,width*height-i)},(_,k)=>[((k+i)%width+.5)/width,(Math.floor((k+i)/width)+.5)/height]);
      vals.push(...(await frameAI.call('render.pixels',{points,linear:true})).colors.map(c=>c[0]));
    }return vals;
  },{width,height});
  const ptBg=ptVals[0],ptFg=ptVals[108*width+150];
  assert.ok(ptFg-ptBg>0.5,JSON.stringify({ptBg,ptFg}));
  let ptErr=0,ptCnt=0,ptAligned=0;
  for(let i=0;i<areas.length;i++){
    const a=areas[i],delta=Math.abs((ptVals[i]-ptBg)/(ptFg-ptBg)-a);
    if(a>1e-5&&a<1-1e-5){ptErr+=delta;ptCnt++;}
    if(Math.floor(i/width)>92)ptAligned=Math.max(ptAligned,delta);
  }
  const pathTracer={coverageMAE:ptErr/ptCnt,aligned:ptAligned,foreground:ptFg,background:ptBg};
  console.log('Path tracer coverage',JSON.stringify(pathTracer));
  assert.ok(pathTracer.coverageMAE<.08&&ptAligned<.08,JSON.stringify(pathTracer));
  const red=await call('material.create',{params:{h:0,s:100,l:50,emm:100}});
  await call('material.assign',{id:mesh.hash,material:red.uid});
  await call('scene.update',{id:camera.hash,params:{'resolution x':240,'resolution y':160,samples:8}});
  const video=await call('render.export',{kind:'video',start:0,end:1,download:false});
  assert.ok(video.frames===2&&video.width===240&&video.height===160&&video.bytes>0);
  const {colors:[rgba]}=await call('render.pixels',{points:[[150.5/width,108.5/height]]});
  assert.ok(rgba[0]>rgba[2]+25&&rgba[0]>rgba[1]+25&&rgba[3]===255,'Camera readback preserves red and opaque alpha: '+rgba);
  const validation=await page.evaluate(async()=>(await frameEngine.renderer.device.popErrorScope())?.message);
  assert.equal(validation,undefined);assert.deepEqual(errors,[]);
  return {pass:true,adapter,viewport,pathTracer};
}
  return {cameraAntialiasChecks};
})();
export {cameraAntialiasChecks};

// Camera pathtracer
export async function cameraPathTracerChecks(page){
  const errors=[],checks=[],timings=[];
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const onPageErr=e=>errors.push(e.message),onConsole=m=>{if(m.type()==='error')errors.push(m.text());};
  page.on('pageerror',onPageErr);page.on('console',onConsole);
  try{
    const adapter=await page.evaluate(()=>{
      const d=frameEngine.renderer.device;
      window.__ptUncaptured=[];
      d.addEventListener('uncapturederror',e=>window.__ptUncaptured.push(e.error.message));
      d.pushErrorScope('validation');
      const a=d.adapterInfo;
      return {vendor:a.vendor,description:a.description,architecture:a.architecture,fallback:a.isFallbackAdapter};
    });
    assert.equal(adapter.fallback,false);

    // 1. Auto-start when clicking #btnRender (add Camera)
    await call('scene.new');
    const floor=await call('scene.create',{type:'cube',name:'Floor',params:{'size x':600,'size y':10,'size z':600}});
    await call('scene.select',{ids:[floor.hash]});
    await call('transform.set',{channel:'position',axis:1,value:-55});
    const sphere=await call('scene.create',{type:'sphere',name:'Hero',params:{diameter:80}});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',focus:sphere.hash});
    await call('scene.select',{ids:[]});

    const tAdd=performance.now();
    await page.locator('#btnRender').click();
    await page.waitForFunction(()=>frameEngine.renderState().hasImage&&frameEngine.renderState().visible,{},{timeout:15000});
    const addMs=performance.now()-tAdd;
    timings.push({name:'Auto-start Path tracer on Camera add',ms:addMs});
    const firstState=await call('render.inspect');
    check('Camera add auto-starts Path tracer on shared WebGPU device',
      firstState.renderer==='Path tracer'&&firstState.visible&&firstState.hasImage&&firstState.sharedDevice&&!firstState.errors.length,
      firstState);
    const camNode=(await call('scene.inspect')).objects.find(n=>n.type==='render'&&n.enabled);
    check('New Camera defaults to realtime on and realtime during navigation true',
      camNode.params.renderer==='Path tracer'&&camNode.params.realtime==='on'&&camNode.params['realtime during navigation']===true,
      camNode.params);

    // Verify progressive convergence while idle
    await page.waitForFunction(()=>frameEngine.renderState().samples>=4,{},{timeout:15000});
    const refined=await call('render.inspect');
    check('Path tracer progressively accumulates samples when idle',refined.samples>=4&&!refined.interactive,refined);

    // 2. realtime during navigation = true covers BOTH camera navigation AND object transforms
    const rect=await page.locator('#frame-engine-canvas').boundingBox();
    const ox=rect.x+rect.width*.75,oy=rect.y+rect.height*.35;
    await page.mouse.move(ox,oy);
    await page.mouse.down({button:'right'});
    await page.mouse.move(ox+45,oy-18,{steps:5});
    const duringOrbitOn=await call('render.inspect');
    await page.mouse.up({button:'right'});
    check('Camera navigation stays live in Path tracer when realtime during navigation is true',
      duringOrbitOn.visible&&duringOrbitOn.interactive,duringOrbitOn);
    await page.waitForFunction(()=>!frameEngine.renderState().interactive&&frameEngine.renderState().samples>=4,{},{timeout:15000});

    // Object gizmo transform with realtime during navigation = true
    await call('scene.select',{ids:[sphere.hash]});
    await call('diagnostics.frame',{frames:2});
    const beforeX=(await call('scene.inspect')).objects.find(n=>n.hash===sphere.hash).worldMatrix[12];
    const gBox=await page.locator('#frame-gizmo [data-part="move0"]').boundingBox();
    assert.ok(gBox,'Transform gizmo visible over active Path tracer');
    const gx=gBox.x+gBox.width*.6,gy=gBox.y+gBox.height*.5;
    await page.mouse.move(gx,gy);
    await page.mouse.down();
    await page.mouse.move(gx+50,gy+6,{steps:6});
    const duringDragOn=await call('render.inspect');
    await page.mouse.up();
    await page.waitForFunction(()=>!frameEngine.transforming&&!frameEngine.renderState().interactive&&frameEngine.renderState().samples>=4,{},{timeout:15000});
    const afterX=(await call('scene.inspect')).objects.find(n=>n.hash===sphere.hash).worldMatrix[12];
    check('Object transform stays live in Path tracer with fast TLAS refit when realtime during navigation is true',
      duringDragOn.visible&&duringDragOn.interactive&&duringDragOn.bvhMs<25&&Math.abs(afterX-beforeX)>5,
      {duringDragOn,beforeX,afterX});

    // 3. realtime during navigation = false yields during BOTH camera navigation AND object transforms, then resumes!
    await call('scene.update',{id:camNode.hash,params:{'realtime during navigation':false}});
    await page.mouse.move(ox,oy);
    await page.mouse.down({button:'right'});
    await page.mouse.move(ox-40,oy+15,{steps:5});
    const duringOrbitOff=await call('render.inspect');
    await page.mouse.up({button:'right'});
    check('Camera navigation yields to modeling viewport when realtime during navigation is false',
      !duringOrbitOff.visible,duringOrbitOff);
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=3,{},{timeout:15000});

    const gBox2=await page.locator('#frame-gizmo [data-part="move0"]').boundingBox();
    assert.ok(gBox2,'Gizmo remains available for transform test with realtime during navigation false');
    const gx2=gBox2.x+gBox2.width*.6,gy2=gBox2.y+gBox2.height*.5;
    await page.mouse.move(gx2,gy2);
    await page.mouse.down();
    await page.mouse.move(gx2-45,gy2,{steps:6});
    const duringDragOff=await call('render.inspect');
    await page.mouse.up();
    check('Object transform yields to modeling viewport when realtime during navigation is false',
      !duringDragOff.visible,duringDragOff);
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=3,{},{timeout:15000});
    const resumedAfterDrag=await call('render.inspect');
    check('Path tracer resumes automatically after object transform ends',resumedAfterDrag.visible&&resumedAfterDrag.samples>=3,resumedAfterDrag);

    // 3b. Quad-view isolation: navigating in ortho views (Top/Front/Right) must NOT restart or hide Perspective Path tracer!
    await call('scene.select',{ids:[]});
    await call('view.set',{single:false,index:0});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=4,{},{timeout:15000});
    for(const rtDuringNav of [true,false]){
      await call('scene.update',{id:camNode.hash,params:{'realtime during navigation':rtDuringNav}});
      await call('view.set',{index:1});
      const beforeOrtho=await call('render.inspect');
      const topCanvas=await page.locator('.view[data-view="1"]').boundingBox();
      assert.ok(topCanvas,'Quad Top view visible');
      const tx=topCanvas.x+topCanvas.width*.5,ty=topCanvas.y+topCanvas.height*.5;
      await page.mouse.move(tx,ty);
      await page.mouse.down({button:'middle'});
      await page.mouse.move(tx+110,ty-45,{steps:6});
      const duringOrthoPan=await call('render.inspect');
      await page.mouse.up({button:'middle'});
      await page.mouse.wheel(0,-180);
      await page.waitForTimeout(80);
      const afterOrthoWheel=await call('render.inspect');
      check('Quad ortho navigation (rtDuringNav='+rtDuringNav+') never hides or restarts Perspective Path tracer',
        duringOrthoPan.visible&&!duringOrthoPan.interactive&&duringOrthoPan.samples>=beforeOrtho.samples&&
        afterOrthoWheel.visible&&!afterOrthoWheel.interactive&&afterOrthoWheel.samples>=beforeOrtho.samples,
        {rtDuringNav,beforeOrtho,duringOrthoPan,afterOrthoWheel});
    }
    await call('view.set',{single:true,index:0});
    await call('scene.update',{id:camNode.hash,params:{'realtime during navigation':true}});

    // 3c. Exiting sub-resolution interactive drag to static full-res must NEVER leave a quarter-screen top-left ghost!
    await call('scene.new');
    const centerBall=await call('scene.create',{type:'sphere',name:'GhostCheck',params:{diameter:120}});
    const neonMat=await call('material.create',{name:'NeonGreen',params:{h:120,s:100,l:50,emm:100,rough:100}});
    await call('material.assign',{id:centerBall.hash,material:neonMat.uid});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:centerBall.hash});
    await call('scene.create',{type:'render',params:{realtime:'on',samples:24,environment:'off','realtime during navigation':true}});
    await call('scene.select',{ids:[]});
    await page.waitForFunction(()=>frameEngine.renderState().hasImage&&frameEngine.renderState().visible,{},{timeout:15000});
    // Start windowed, drag interactively, release to static accumulation, then read live Path tracer pixels via view export!
    const gRect=await page.locator('#frame-engine-canvas').boundingBox();
    const gox=gRect.x+gRect.width*.82,goy=gRect.y+gRect.height*.82;
    await page.mouse.move(gox,goy);
    await page.mouse.down({button:'left'});
    await page.mouse.move(gox+25,goy-12,{steps:4});
    await page.mouse.up({button:'left'});
    await page.waitForFunction(()=>!frameEngine.renderState().interactive&&frameEngine.renderState().samples>=2,{},{timeout:15000});
    const pngBuf=await page.locator('#frame-engine-canvas').screenshot();
    const cornerPx=await page.evaluate(async b64=>{
      const img=new Image();img.src='data:image/png;base64,'+b64;await img.decode();
      const c=new OffscreenCanvas(img.width,img.height),ctx=c.getContext('2d');ctx.drawImage(img,0,0);
      const at=(u,v)=>[...ctx.getImageData(Math.floor(u*img.width),Math.floor(v*img.height),1,1).data];
      return {colors:[at(0.25,0.25),at(0.5,0.5)]};
    },pngBuf.toString('base64'));
    check('No quarter-screen ghost in top-left quadrant after exiting interactive navigation',
      cornerPx.colors[0][1]<35&&cornerPx.colors[1][1]>140,cornerPx);

    // 4. Optics & lighting: emissive bounce in environment off, Infinite Light, dielectric glass, deterministic export
    await call('scene.new');
    const wall=await call('scene.create',{type:'cube',name:'Wall',params:{'size x':220,'size y':220,'size z':10}});
    const wallMat=await call('material.create',{name:'Matte white',params:{h:0,s:0,l:85,rough:90,metal:0}});
    await call('material.assign',{id:wall.hash,material:wallMat.uid});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:wall.hash});
    const cam=await call('scene.create',{type:'render',params:{realtime:'off',samples:8,environment:'off','resolution x':128,'resolution y':96}});
    await call('scene.select',{ids:[]});

    await call('render.export',{kind:'image',download:false});
    const darkLin=(await call('render.pixels',{points:[[.5,.5]],linear:true})).colors[0];
    check('Environment off without lights renders dark wall',darkLin[0]<0.03&&darkLin[1]<0.03&&darkLin[2]<0.03,darkLin);

    // Add Infinite Light illuminating the wall -> brightness increases strongly
    const sun=await call('scene.create',{type:'infinite'});
    await call('scene.select',{ids:[sun.hash]});
    await call('transform.set',{channel:'rotation',axis:1,value:-35});
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const litLin=(await call('render.pixels',{points:[[.5,.5]],linear:true})).colors[0];
    const litRgba1=(await call('render.pixels',{points:[[.5,.5],[.25,.5],[.75,.5]]})).colors;
    await call('render.export',{kind:'image',download:false});
    const litRgba2=(await call('render.pixels',{points:[[.5,.5],[.25,.5],[.75,.5]]})).colors;
    check('Infinite Light illuminates scene in linear HDR path tracer',litLin[0]>0.12&&litLin[1]>0.12&&litLin[2]>0.12,litLin);
    check('Offline Path tracer exports are bit-deterministic',JSON.stringify(litRgba1)===JSON.stringify(litRgba2),{litRgba1,litRgba2});

    // Dielectric glass block in front of emissive red backing transmits light (IOR refraction!)
    await call('scene.delete',{ids:[sun.hash]});
    const redEm=await call('material.create',{name:'Red emitter',params:{h:0,s:100,l:50,emm:200,rough:100}});
    await call('material.assign',{id:wall.hash,material:redEm.uid});
    const glassCube=await call('scene.create',{type:'cube',name:'Glass',params:{'size x':90,'size y':90,'size z':30}});
    await call('scene.select',{ids:[glassCube.hash]});
    const camPos=(await call('scene.inspect')).view.frame.position;
    await call('transform.set',{channel:'position',axis:0,value:camPos[0]*.35});
    await call('transform.set',{channel:'position',axis:1,value:camPos[1]*.35});
    await call('transform.set',{channel:'position',axis:2,value:camPos[2]*.35});
    const glassMat=await call('material.create',{name:'Clear glass',params:{h:0,s:0,l:98,rough:2,metal:0,opac:95,ior:1.5}});
    await call('material.assign',{id:glassCube.hash,material:glassMat.uid});
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const glassLin=(await call('render.pixels',{points:[[.5,.5]],linear:true})).colors[0];
    check('Dielectric glass refracts and transmits red emissive backing',glassLin[0]>0.35&&glassLin[0]>glassLin[1]*3,glassLin);

    // 5. HASH persistence restores active Path tracer Camera & auto-starts it
    await call('scene.update',{id:cam.hash,params:{realtime:'on',environment:'default',samples:500}});
    const saved=await call('scene.export',{includeData:true});
    await call('scene.open',{name:'pt-roundtrip.hash',base64:saved.base64});
    await page.waitForFunction(()=>frameEngine.renderState().hasImage&&frameEngine.renderState().visible,{},{timeout:15000});
    const reopened=await call('render.inspect');
    check('HASH reload restores active Path tracer Camera with unlimited samples and auto-starts rendering',
      reopened.renderer==='Path tracer'&&reopened.visible&&reopened.hasImage&&reopened.targetSamples===500,reopened);

    // 6. Unlimited samples + Attribute Editor progress replaces "render" during active render and restores "render" when complete
    await call('scene.select',{ids:[cam.hash]});
    await page.locator('#tabAttributes').click();
    await call('scene.update',{id:cam.hash,params:{samples:2000}});
    await page.waitForFunction(()=>{
      const t=document.getElementById('frameRenderLabel')?.textContent||'';
      return /^\d+%$/.test(t);
    },{},{timeout:15000});
    const progressLabel=await page.locator('#frameRenderLabel').textContent();
    const highState=await call('render.inspect');
    check('Unlimited samples (>256) accepted and Attribute Editor replaces render label with percentage progress',
      highState.targetSamples===2000&&highState.running&&/^\d+%$/.test(progressLabel),{progressLabel,highState});
    // Lower samples to current or small count -> completes and restores label to "render"
    await call('scene.update',{id:cam.hash,params:{samples:4}});
    await page.waitForFunction(()=>!frameEngine.renderState().running&&document.getElementById('frameRenderLabel')?.textContent==='render',{},{timeout:15000});
    check('Attribute Editor restores render label once rendering completes',
      (await page.locator('#frameRenderLabel').textContent())==='render',await call('render.inspect'));
    // Increase samples mid-session -> seamlessly continues accumulating without resetting to 0
    const beforeBoost=(await call('render.inspect')).samples;
    await call('scene.update',{id:cam.hash,params:{samples:400}});
    await page.waitForFunction(prev=>frameEngine.renderState().samples>prev&&/^\d+%$/.test(document.getElementById('frameRenderLabel')?.textContent||''),beforeBoost,{timeout:15000});
    check('Increasing samples resumes progressive accumulation and progress display',
      (await call('render.inspect')).samples>beforeBoost&&/^\d+%$/.test(await page.locator('#frameRenderLabel').textContent()),
      {beforeBoost,after:await call('render.inspect'),label:await page.locator('#frameRenderLabel').textContent()});

    // 7. Detached view render inheritance & isolation
    // 7a. Detaching view 0 WHILE render IS running -> detached view ALSO runs Path tracer!
    await call('scene.update',{id:cam.hash,params:{samples:16}});
    await page.waitForFunction(()=>frameEngine.renderState().hasImage&&frameEngine.renderState().visible,{},{timeout:15000});
    const beforeDetachBytes=(await call('view.windows')).resources.trackedGPUBytes;
    const browserCdp=await page.context().browser()?.newBrowserCDPSession?.().catch(()=>null);
    const pageCdp=await page.context().newCDPSession(page).catch(()=>null);
    const {targetInfo}=await pageCdp?.send('Target.getTargetInfo').catch(()=>({}))||{};
    await (browserCdp||pageCdp)?.send('Browser.setPermission',{permission:{name:'window-management'},setting:'denied',origin:new URL(page.url()).origin,...targetInfo?.browserContextId?{browserContextId:targetInfo.browserContextId}:{}}).catch(()=>{});
    await pageCdp?.detach().catch(()=>{});
    try{
    await page.bringToFront();
    const pop1=page.waitForEvent('popup');
    await page.locator('[data-open-view="0"]').click();
    const detachedRenderPage=await pop1;
    await detachedRenderPage.waitForSelector('.view');
    const detachedRenderIdx=await detachedRenderPage.locator('.view').getAttribute('data-view').then(Number);
    await page.waitForFunction(idx=>{
      const v=frameEngine.renderState().views?.find(x=>x.index===idx);
      return !!v&&v.hasImage&&v.samples>=2;
    },detachedRenderIdx,{timeout:15000});
    const renderWinInfo=(await call('view.windows')).views.find(v=>v.index===detachedRenderIdx);
    const detachedPx=await call('render.pixels',{points:[[.5,.5]],view:detachedRenderIdx,linear:true});
    check('Detaching view 0 while rendering also runs Path tracer on the detached view',
      !!renderWinInfo?.rendering&&detachedPx.colors[0].every(Number.isFinite)&&detachedPx.samples>=2,
      {renderWinInfo,detachedPx});
    await detachedRenderPage.close();
    await page.waitForFunction(i=>!FrameViewWindows.detached(i),detachedRenderIdx);
    await page.evaluate(async()=>{await frameEngine.draw(true);await frameEngine.renderer.device.queue.onSubmittedWorkDone();});
    const afterCloseBytes=(await call('view.windows')).resources.trackedGPUBytes;
    check('Closing detached rendering view releases its per-view Path tracer GPU targets',
      afterCloseBytes<=beforeDetachBytes+2*1024*1024,{beforeDetachBytes,afterCloseBytes});

    // 7b. Detaching view 0 when render is NOT running -> detached view does NOT run render, AND starting render does NOT start it there!
    await call('scene.new');
    await call('scene.create',{type:'cube',name:'PlainBox'});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms'});
    await page.bringToFront();
    const pop2=page.waitForEvent('popup');
    await page.locator('[data-open-view="0"]').click();
    const detachedPlainPage=await pop2;
    await detachedPlainPage.waitForSelector('.view');
    const detachedPlainIdx=await detachedPlainPage.locator('.view').getAttribute('data-view').then(Number);
    const plainBeforeWin=(await call('view.windows')).views.find(v=>v.index===detachedPlainIdx);
    check('Detaching view 0 when render is off does not run render on detached view',
      !plainBeforeWin?.rendering&&(await call('render.inspect')).views.every(v=>v.index!==detachedPlainIdx),
      {plainBeforeWin,renderState:await call('render.inspect')});
    // Now start render in main view by adding a Path tracer Camera!
    await page.bringToFront();
    await page.locator('#btnRender').click();
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().hasImage,{},{timeout:15000});
    const afterStartState=await call('render.inspect');
    const afterStartWindows=await call('view.windows');
    const mainWinAfter=afterStartWindows.views.find(v=>v.index===0);
    const plainAfterWin=afterStartWindows.views.find(v=>v.index===detachedPlainIdx);
    check('Starting render starts on main view 0 only and NEVER starts on previously detached non-rendering view',
      !!mainWinAfter?.rendering&&!plainAfterWin?.rendering&&
      afterStartState.views.some(v=>v.index===0)&&!afterStartState.views.some(v=>v.index===detachedPlainIdx),
      {mainWinAfter,plainAfterWin,views:afterStartState.views});
    // Also verify calling render.start explicitly still keeps detached plain view non-rendering!
    await call('render.start');
    const afterExplicitStart=await call('view.windows');
    check('Explicit render.start still does not start render on previously detached non-rendering view',
      !afterExplicitStart.views.find(v=>v.index===detachedPlainIdx)?.rendering,
      afterExplicitStart.views);
    await detachedPlainPage.close();
    await page.waitForFunction(i=>!FrameViewWindows.detached(i),detachedPlainIdx);
    }finally{await browserCdp?.detach().catch(()=>{});}

    // 8. Render shading mode (#btnSolid: solid -> render -> off) works WITHOUT a Camera, in Perspective & Ortho, with full modeling overlays!
    await call('scene.new');
    const polyBox=await call('mesh.create',{name:'RenderBox',vertices:[-50,-50,-50,50,-50,-50,50,50,-50,-50,50,-50,-50,-50,50,50,-50,50,50,50,50,-50,50,50],indices:[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,2,3,7,2,7,6,0,4,7,0,7,3,1,2,6,1,6,5]});
    const curveRing=await call('scene.create',{type:'circle',name:'RenderRing',params:{diameter:180}});
    const sunHelper=await call('scene.create',{type:'infinite',name:'RenderLight'});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid-wire',focus:polyBox.hash});
    await call('scene.select',{ids:[]});
    // Cycle #btnSolid: solid-wire -> render-wire -> wireframe -> solid-wire
    await page.locator('#btnSolid').click();
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().hasImage&&frameEngine.renderState().samples>=2,{},{timeout:15000});
    const renderModeState=await call('scene.inspect');
    const renderBtnTitle=await page.locator('#btnSolid').getAttribute('title');
    const lightHelperVisibleInRender=await page.locator(`.frame-light-helpers[data-view="0"] .frame-infinite-direction[data-hash="${sunHelper.hash}"]`).isVisible();
    check('Clicking #btnSolid enters Render shading without a Camera, preserves Wire, and keeps helpers visible',
      renderModeState.view.shading==='render-wire'&&renderBtnTitle==='Render'&&lightHelperVisibleInRender,
      {shading:renderModeState.view.shading,renderBtnTitle,lightHelperVisibleInRender});

    // Verify wireframe + spline overlays are actually composited over Path tracer output
    const boxEdgePt=(await call('view.project',{id:polyBox.hash,point:[0,50,50]})).screen;
    const ringVert=Object.values((await call('spline.inspect',{id:curveRing.hash})).data.vertices)[0];
    const splinePt=(await call('view.project',{id:curveRing.hash,point:ringVert})).screen;
    const edgeRing=[-1,0,1].flatMap(dx=>[-1,0,1].map(dy=>[boxEdgePt[0]+dx,boxEdgePt[1]+dy]));
    const splineRing=[-1,0,1].flatMap(dx=>[-1,0,1].map(dy=>[splinePt[0]+dx,splinePt[1]+dy]));
    const wirePx=(await call('diagnostics.pixels',{points:[...edgeRing,...splineRing]})).colors;
    await call('view.set',{shading:'render'});
    await page.waitForFunction(()=>frameEngine.renderState().samples>=2,{},{timeout:15000});
    const plainRenderPx=(await call('diagnostics.pixels',{points:[...edgeRing,...splineRing]})).colors;
    const edgeDiff=wirePx.slice(0,9).some((c,i)=>c.slice(0,3).some((v,k)=>Math.abs(v-plainRenderPx[i][k])>4));
    const splineCyan=plainRenderPx.slice(9).some(c=>c[2]>c[0]+15);
    check('Render+Wire composites wireframe over Path tracer and retains spline curves',
      edgeDiff&&splineCyan,{edgeDiff,splineCyan,wireEdge:wirePx.slice(0,9),plainEdge:plainRenderPx.slice(0,9),spline:plainRenderPx.slice(9)});

    // Verify Vertex & Polygon component modes (vertices, selected polygon, hover) work in Render mode!
    await call('view.set',{shading:'render-wire'});
    await call('scene.select',{ids:[polyBox.hash],mode:'vertex',components:[6]});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=2,{},{timeout:15000});
    const vtxPt=(await call('view.project',{id:polyBox.hash,point:[50,50,50]})).screen;
    const vtxColor=(await call('diagnostics.pixels',{points:[vtxPt]})).colors[0];
    check('Selected vertex marker renders over active Path tracer in Vertex mode',
      vtxColor[0]>180&&vtxColor[1]>80&&vtxColor[2]<70,vtxColor);

    await call('scene.select',{ids:[polyBox.hash],mode:'polygon',components:[0]});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=2,{},{timeout:15000});
    const facePt=(await call('view.project',{id:polyBox.hash,point:[15,-15,-50]})).screen;
    const faceSelColor=(await call('diagnostics.pixels',{points:[facePt]})).colors[0];
    await call('scene.select',{ids:[polyBox.hash],mode:'polygon',components:[]});
    await page.waitForFunction(()=>frameEngine.renderState().samples>=2,{},{timeout:15000});
    const faceUnselColor=(await call('diagnostics.pixels',{points:[facePt]})).colors[0];
    check('Selected polygon highlight renders over active Path tracer in Polygon mode',
      faceSelColor[0]-faceSelColor[2]>(faceUnselColor[0]-faceUnselColor[2])+25,
      {faceSelColor,faceUnselColor});

    // Verify Orthographic Top view (index 1) supports Render mode & HASH persistence!
    await call('view.set',{index:1,single:true,mode:'object',shading:'render-isoparms',focus:polyBox.hash});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=2,{},{timeout:15000});
    const orthoPt=(await call('render.pixels',{points:[[0.5,0.5]],view:1,linear:true}));
    const savedRenderHash=await call('scene.export',{includeData:true});
    await call('scene.open',{name:'render-shading.hash',base64:savedRenderHash.base64});
    const reopenedRender=(await call('scene.inspect')).view;
    check('Orthographic view renders in Path tracer and HASH preserves render-isoparms shading',
      orthoPt.colors[0].every(Number.isFinite)&&orthoPt.samples>=2&&reopenedRender.index===1&&reopenedRender.shading==='render-isoparms',
      {orthoPt,reopenedRender});

    // 9. Clicking objects (viewport or Objects Browser) with realtime during navigation = true NEVER restarts render!
    await call('scene.new');
    const objA=await call('scene.create',{type:'cube',name:'PickA'});
    const objB=await call('scene.create',{type:'sphere',name:'PickB',params:{diameter:80}});
    await call('scene.select',{ids:[objB.hash]});
    await call('transform.set',{channel:'position',axis:0,value:160});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',focus:objA.hash});
    await call('scene.create',{type:'render',params:{realtime:'on',samples:64,'realtime during navigation':true}});
    await call('scene.select',{ids:[]});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=6,{},{timeout:15000});
    const pickScreen=(await call('view.project',{id:objA.hash,point:[50,50,50]})).screen;
    const beforeClickSamples=await page.evaluate(()=>frameEngine.renderState().samples);
    await page.mouse.move(pickScreen[0],pickScreen[1]);
    await page.mouse.down({button:'left'});
    await page.waitForTimeout(85);
    const duringClickState=await page.evaluate(()=>({samples:frameEngine.renderState().samples,interactive:frameEngine.renderState().interactive}));
    await page.mouse.up({button:'left'});
    await page.waitForTimeout(85);
    const afterClickState=await page.evaluate(()=>({samples:frameEngine.renderState().samples,interactive:frameEngine.renderState().interactive,selected:frameEngine.selectedIndices.length}));
    const rowB=page.locator('#row-'+objB.id+' .ob-namebox');
    await rowB.click();
    await page.waitForTimeout(60);
    const afterBrowserSelect=await page.evaluate(()=>({samples:frameEngine.renderState().samples,interactive:frameEngine.renderState().interactive}));
    check('Viewport and Objects Browser selection never restart Path tracer accumulation',
      !duringClickState.interactive&&duringClickState.samples>=beforeClickSamples&&
      !afterClickState.interactive&&afterClickState.samples>=beforeClickSamples&&afterClickState.selected>0&&
      !afterBrowserSelect.interactive&&afterBrowserSelect.samples>=afterClickState.samples,
      {beforeClickSamples,duringClickState,afterClickState,afterBrowserSelect});

    // 10. Finishing navigation NEVER renders/presents the previous camera position first (rtDuringNav true & false)!
    const camFresh=(await call('scene.inspect')).objects.find(n=>n.type==='render'&&n.enabled);
    for(const rtDuringNav of [true,false]){
      await call('scene.update',{id:camFresh.hash,params:{'realtime during navigation':rtDuringNav,samples:24}});
      await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=2,{},{timeout:15000});
      const preNavSig=await page.evaluate(()=>frameEngine.renderState().views?.find(v=>v.index===0)?.presentedCamSig||'');
      const cvBox=await page.locator('#frame-engine-canvas').boundingBox();
      const nx=cvBox.x+cvBox.width*.6,ny=cvBox.y+cvBox.height*.5;
      await page.mouse.move(nx,ny);
      await page.mouse.down({button:'middle'});
      await page.mouse.move(nx+130,ny-55,{steps:5});
      await page.mouse.up({button:'middle'});
      const postNavCheck=await page.evaluate(async oldSig=>{
        const stale=[];
        const start=performance.now();
        let sawVisible=false;
        while(performance.now()-start<8000){
          await new Promise(r=>requestAnimationFrame(r));
          const st=frameEngine.renderState(),v0=st.views?.find(v=>v.index===0);
          if(st.visible&&v0?.hasImage){
            sawVisible=true;
            if(oldSig&&v0.presentedCamSig===oldSig)stale.push({t:Math.round(performance.now()-start),s:st.samples,inter:st.interactive});
          }
          if(st.visible&&!st.interactive&&st.samples>=2)break;
        }
        const final=frameEngine.renderState(),finalV0=final.views?.find(v=>v.index===0);
        return {sawVisible,staleCount:stale.length,stale,finalSig:finalV0?.presentedCamSig||'',final};
      },preNavSig);
      check('Post-navigation render (rtDuringNav='+rtDuringNav+') NEVER presents stale previous camera position',
        postNavCheck.sawVisible&&postNavCheck.staleCount===0&&postNavCheck.finalSig!==preNavSig&&
        postNavCheck.final.visible&&!postNavCheck.final.interactive&&postNavCheck.final.samples>=2,
        {rtDuringNav,preNavSig,postNavCheck});
    }

    // 11. Starting a new navigation right as full static render starts must preempt cleanly without micro-freeze!
    await call('scene.update',{id:camFresh.hash,params:{'realtime during navigation':true,samples:64}});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=2,{},{timeout:15000});
    const mfBox=await page.locator('#frame-engine-canvas').boundingBox();
    const mx=mfBox.x+mfBox.width*.65,my=mfBox.y+mfBox.height*.45;
    await page.mouse.move(mx,my);
    await page.mouse.down({button:'left'});
    await page.mouse.move(mx+40,my-20,{steps:4});
    await page.mouse.up({button:'left'});
    // Wait right into the start of full-res static settle (~105ms), then start a second navigation drag and measure RAF cadence!
    await page.waitForTimeout(105);
    const preemptTiming=await page.evaluate(()=>{
      window.__rafGaps=[];let last=performance.now(),run=true;
      const tick=now=>{if(!run)return;window.__rafGaps.push(now-last);last=now;requestAnimationFrame(tick);};
      requestAnimationFrame(tick);
      window.__stopRaf=()=>{run=false;return window.__rafGaps;};
      return true;
    });
    await page.mouse.down({button:'left'});
    await page.mouse.move(mx-35,my+25,{steps:6});
    const midSecondNav=await page.evaluate(()=>({inter:frameEngine.renderState().interactive,gpuMs:frameEngine.renderState().frameGpuMs}));
    await page.mouse.up({button:'left'});
    const rafGaps=await page.evaluate(()=>window.__stopRaf());
    const maxGap=Math.max(0,...rafGaps);
    check('Preempting static render with a new navigation drag stays responsive without long GPU freeze',
      preemptTiming&&midSecondNav.inter&&maxGap<250,
      {midSecondNav,maxGap:Math.round(maxGap),rafGaps:rafGaps.map(v=>Math.round(v))});

    // 12. Sliced static refinement & sub-res->full-res transitions must NEVER flash wrong colors or display half-denoised frames!
    const prevViewport=page.viewportSize();
    // Small targets can finish in one dispatch. Exercise the strip path at
    // 4K. Fast adapters also batch up to four samples in one presentation.
    const stableSamples=24;
    await page.setViewportSize({width:3840,height:2160});
    try{
      await call('scene.new');
      const blueCube=await call('scene.create',{type:'cube',name:'CenterBlue',params:{'size x':320,'size y':320,'size z':320}});
      const redCorner=await call('scene.create',{type:'cube',name:'CornerRed',params:{'size x':450,'size y':450,'size z':450}});
      await call('scene.select',{ids:[redCorner.hash]});
      await call('transform.set',{channel:'position',axis:0,value:-420});
      await call('transform.set',{channel:'position',axis:1,value:320});
      const floorBig=await call('scene.create',{type:'cube',name:'FloorBig',params:{'size x':3000,'size y':40,'size z':3000}});
      await call('scene.select',{ids:[floorBig.hash]});
      await call('transform.set',{channel:'position',axis:1,value:-200});
      for(let i=0;i<16;i++){
        const sp=await call('scene.create',{type:'sphere',name:'Sph'+i,params:{diameter:90}});
        await call('scene.select',{ids:[sp.hash]});
        await call('transform.set',{channel:'position',axis:0,value:-500+(i%4)*330});
        await call('transform.set',{channel:'position',axis:2,value:-450-Math.floor(i/4)*280});
      }
      const mBlue=await call('material.create',{name:'VividBlue',params:{h:220,s:85,l:45,rough:75}});
      const mRed=await call('material.create',{name:'VividRed',params:{h:0,s:95,l:50,rough:70}});
      await call('material.assign',{id:blueCube.hash,material:mBlue.uid});
      await call('material.assign',{id:redCorner.hash,material:mRed.uid});
      await call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',focus:blueCube.hash});
      await call('scene.select',{ids:[]});
      await call('scene.create',{type:'render',name:'CamStable',params:{renderer:'Path tracer',realtime:'on','realtime during navigation':true,samples:stableSamples}});
      await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=2,{},{timeout:25000});
      const sigCheck=await call('render.inspect');
      check('Camera signature encodes envMode cleanly without NaN',
        (sigCheck.views?.[0]?.presentedCamSig||'').endsWith(':default'),
        {presentedCamSig:sigCheck.views?.[0]?.presentedCamSig});

      await page.evaluate(()=>{
        const canvas=document.getElementById('frame-engine-canvas');
        const c2=document.createElement('canvas');c2.width=160;c2.height=90;
        const ctx=c2.getContext('2d',{willReadFrequently:true});
        const q=frameEngine.renderer.device.queue;
        window.__origSubmit=q.submit.bind(q);
        window.__stabFrames=[];window.__stabPrev=null;window.__stabActive=false;
        let lastFc=0;
        q.submit=function(cmds){
          const res=window.__origSubmit(cmds);
          if(window.__stabActive){
            const fc=Number(canvas.dataset.frameCount||0);
            if(fc!==lastFc){
              lastFc=fc;
              ctx.drawImage(canvas,0,0,c2.width,c2.height);
              const img=ctx.getImageData(0,0,c2.width,c2.height).data;
              let rS=0,gS=0,bS=0,n=0;
              // The cube moves right during the second drag. Sample inside
              // its face, while maxDiff below still checks the whole image.
              const center=window.__stabProbeX;
              for(let y=42;y<=49;y++)for(let x=center-4;x<=center+4;x++){const idx=(y*c2.width+x)*4;rS+=img[idx];gS+=img[idx+1];bS+=img[idx+2];n++;}
              const snap=new Uint8Array(img.length);snap.set(img);
              let maxDiff=0;
              if(window.__stabPrev){
                for(let i=0;i<snap.length;i+=4){
                  const d=Math.max(Math.abs(snap[i]-window.__stabPrev[i]),Math.abs(snap[i+1]-window.__stabPrev[i+1]),Math.abs(snap[i+2]-window.__stabPrev[i+2]));
                  if(d>maxDiff)maxDiff=d;
                }
              }
              window.__stabPrev=snap;
              const rs=frameEngine.renderState();
              window.__stabFrames.push({fc,samples:rs.samples,slicing:rs.slicing,inter:rs.interactive,rgb:[Math.round(rS/n),Math.round(gS/n),Math.round(bS/n)],maxDiff});
            }
          }
          return res;
        };
      });

      const analyzeFrames=(frames)=>{
        // Find first non-interactive frame after motion (skipping initial hook warmup before interactive starts)
        const firstInter=frames.findIndex(f=>f.inter);
        const postMotion=firstInter>=0?frames.slice(firstInter).filter(f=>!f.inter):frames.filter(f=>!f.inter);
        const sliceFrames=postMotion.filter(f=>f.slicing);
        const maxSliceDiff=sliceFrames.reduce((m,f)=>Math.max(m,f.maxDiff),0);
        const badColor=postMotion.filter(f=>f.rgb[2]<=f.rgb[0]+40);
        return {total:frames.length,postMotion:postMotion.length,sliceCount:sliceFrames.length,maxSliceDiff,badColorCount:badColor.length,sampleMax:Math.max(0,...postMotion.map(f=>f.samples)),badColorSample:badColor.slice(0,3)};
      };

      // 12a. Post-navigation stability through 4-pass -> 3-pass denoiser transition and the full accumulation
      const sBox=await page.locator('#frame-engine-canvas').boundingBox();
      await page.evaluate(()=>{window.__stabProbeX=80;window.__stabFrames=[];window.__stabPrev=null;window.__stabActive=true;});
      // Orbit on the material probe. A press near the right edge can hit
      // the floor, giving a different pivot and an occluded cube at 4K.
      const anchorX=sBox.x+sBox.width*.5,anchorY=sBox.y+sBox.height*.5;
      await page.mouse.move(anchorX,anchorY);
      await page.mouse.down({button:'left'});
      await page.mouse.move(anchorX-133,anchorY-54,{steps:6});
      await page.mouse.up({button:'left'});
      await page.waitForFunction(n=>frameEngine.renderState().samples>=n,stableSamples,{timeout:30000});
      const navStab=analyzeFrames(await page.evaluate(()=>{window.__stabActive=false;return window.__stabFrames;}));
      timings.push({name:'Post-navigation presentations',...navStab});
      check('Post-navigation sliced refinement keeps displayed denoised frame pixel-identical without wrong-color flash',
        navStab.postMotion>=8&&navStab.maxSliceDiff===0&&navStab.badColorCount===0,navStab);

      // 12b. Post-object-transform stability through 4-pass -> 3-pass denoiser transition and the full accumulation
      await call('scene.select',{ids:[blueCube.hash]});
      await page.waitForFunction(()=>!!document.querySelector('#frame-gizmo [data-part="move0"]'),{},{timeout:5000});
      const hBox=await page.locator('#frame-gizmo [data-part="move0"]').boundingBox();
      await page.evaluate(()=>{window.__stabProbeX=90;window.__stabFrames=[];window.__stabPrev=null;window.__stabActive=true;});
      await page.mouse.move(hBox.x+hBox.width*.6,hBox.y+hBox.height*.5);
      await page.mouse.down({button:'left'});
      await page.mouse.move(hBox.x+hBox.width*.6+70,hBox.y+hBox.height*.5,{steps:6});
      await page.mouse.up({button:'left'});
      await page.waitForFunction(n=>frameEngine.renderState().samples>=n,stableSamples,{timeout:30000});
      const xformStab=analyzeFrames(await page.evaluate(()=>{window.__stabActive=false;return window.__stabFrames;}));
      timings.push({name:'Post-transform presentations',...xformStab});
      check('Post-transform sliced refinement keeps displayed denoised frame pixel-identical without wrong-color flash',
        xformStab.postMotion>=8&&xformStab.maxSliceDiff===0&&xformStab.badColorCount===0,xformStab);

      await page.evaluate(()=>{if(window.__origSubmit){frameEngine.renderer.device.queue.submit=window.__origSubmit;delete window.__origSubmit;}});
    }finally{
      await page.evaluate(()=>{if(window.__origSubmit){frameEngine.renderer.device.queue.submit=window.__origSubmit;delete window.__origSubmit;}}).catch(()=>{});
      if(prevViewport)await page.setViewportSize(prevViewport);
    }

    // 13. Render shading overlays honor binary alpha cutout & mixed opaque/transparent materials (Tree, Car, glass).
    {
    await call('scene.new');
    const oak=await call('scene.create',{type:'tree',name:'OverlayOak'});
    const behindBox=await call('scene.create',{type:'cube',name:'BehindBox',params:{'size x':5000,'size y':8000,'size z':5000}});
    await call('scene.select',{ids:[behindBox.hash]});
    await call('transform.set',{channel:'position',axis:0,value:-3500});
    await call('transform.set',{channel:'position',axis:2,value:1500});
    // Dense polygon wall behind the tree so polygon wireframe crosses behind trunk & crown.
    const behindWall=await call('mesh.create',{name:'BehindWall',vertices:[-1200,0,1200,-600,0,1200,0,0,1200,600,0,1200,-1200,2500,1200,-600,2500,1200,0,2500,1200,600,2500,1200,-1200,5000,1200,-600,5000,1200,0,5000,1200,600,5000,1200],indices:[0,1,5,0,5,4,1,2,6,1,6,5,2,3,7,2,7,6,4,5,9,4,9,8,5,6,10,5,10,9,6,7,11,6,11,10]});
    const behindSpline=await call('scene.create',{type:'circle',name:'BehindSpline',params:{diameter:6000}});
    await call('scene.select',{ids:[behindSpline.hash]});
    await call('transform.set',{channel:'position',axis:0,value:-1500});
    await call('transform.set',{channel:'position',axis:1,value:1200});
    await call('transform.set',{channel:'position',axis:2,value:1500});
    await call('scene.create',{type:'render',name:'TreeCam',params:{renderer:'Path tracer',realtime:'on',samples:4}});
    await call('scene.select',{ids:[]});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid-wire',focus:oak.hash});
    await call('diagnostics.frame',{frames:2});

    const readOverlayIds=hashes=>page.evaluate(async list=>{
      const r=frameEngine.renderer,rb=Math.ceil(r.width*4/256)*256,stride=rb/4;
      const buf=r.device.createBuffer({size:rb*r.height,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
      const enc=r.device.createCommandEncoder();
      enc.copyTextureToBuffer({texture:r.triangleIds},{buffer:buf,bytesPerRow:rb},[r.width,r.height]);
      r.device.queue.submit([enc.finish()]);await buf.mapAsync(GPUMapMode.READ);
      const ids=new Uint32Array(buf.getMappedRange()),out={};
      const meshes=list.map(h=>frameEngine.scene.meshes.find(m=>m.hashId===h));
      for(const h of list)out[h]=0;
      for(let y=0;y<r.height;y++)for(let x=0;x<r.width;x++){
        const id=ids[y*stride+x];if(!id)continue;
        for(let k=0;k<meshes.length;k++){const m=meshes[k];if(m&&id>m.faceBase&&id<=m.faceBase+m.triangleCount){out[list[k]]++;break;}}
      }
      buf.unmap();buf.destroy();return out;
    },hashes);

    const solidTreeIds=await readOverlayIds([oak.hash,behindBox.hash,behindWall.hash]);
    const treeProbes=await page.evaluate(async treeHash=>{
      const r=frameEngine.renderer,tm=frameEngine.scene.meshes.find(m=>m.hashId===treeHash);
      const rb=Math.ceil(r.width*4/256)*256,stride=rb/4;
      const buf=r.device.createBuffer({size:rb*r.height,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
      const enc=r.device.createCommandEncoder();
      enc.copyTextureToBuffer({texture:r.triangleIds},{buffer:buf,bytesPerRow:rb},[r.width,r.height]);
      r.device.queue.submit([enc.finish()]);await buf.mapAsync(GPUMapMode.READ);
      const ids=new Uint32Array(buf.getMappedRange());
      let minY=r.height,maxY=0;
      for(let y=2;y<r.height-2;y++)for(let x=2;x<r.width-2;x++){
        const id=ids[y*stride+x];if(id>tm.faceBase&&id<=tm.faceBase+tm.triangleCount){if(y<minY)minY=y;if(y>maxY)maxY=y;}
      }
      const trunkMin=maxY-(maxY-minY)*.28,trunkMax=maxY-(maxY-minY)*.08,crownMax=minY+(maxY-minY)*.45;
      const trunkInt=[],crownInt=[],trunkEdge=[];
      for(let y=3;y<r.height-3;y++)for(let x=3;x<r.width-3;x++){
        const id=ids[y*stride+x];if(!(id>tm.faceBase&&id<=tm.faceBase+tm.triangleCount))continue;
        let same=true;
        for(let dy=-2;dy<=2&&same;dy++)for(let dx=-2;dx<=2;dx++)if(ids[(y+dy)*stride+(x+dx)]!==id){same=false;break;}
        if(same){
          if(y>=trunkMin&&y<=trunkMax)trunkInt.push([x,y]);
          else if(y<=crownMax)crownInt.push([x,y]);
        }else if(y>=trunkMin&&y<=trunkMax){
          const right=ids[y*stride+x+1];
          if(right>tm.faceBase&&right<=tm.faceBase+tm.triangleCount&&right!==id)trunkEdge.push([x,y]);
        }
      }
      buf.unmap();buf.destroy();
      const rect=r.context.canvas.getBoundingClientRect();
      const toCss=([x,y])=>[rect.left+(x+.5)*rect.width/r.width,rect.top+(y+.5)*rect.height/r.height];
      const pick=(arr,n)=>Array.from({length:Math.min(n,arr.length)},(_,i)=>toCss(arr[Math.floor(i*arr.length/Math.min(n,arr.length))]));
      return {trunk:pick(trunkInt,20),crown:pick(crownInt,10),edge:pick(trunkEdge,16)};
    },oak.hash);

    await call('view.set',{shading:'render'});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=4,{},{timeout:15000});
    const treePts=[...treeProbes.trunk,...treeProbes.crown,...treeProbes.edge];
    const renderPlainPx=(await call('diagnostics.pixels',{points:treePts})).colors;
    await call('view.set',{shading:'render-wire'});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=4,{},{timeout:15000});
    const renderWireTreeIds=await readOverlayIds([oak.hash,behindBox.hash,behindWall.hash]);
    const renderWirePx=(await call('diagnostics.pixels',{points:treePts})).colors;
    await call('view.set',{shading:'render-isoparms'});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=4,{},{timeout:15000});
    const renderIsoTreeIds=await readOverlayIds([oak.hash,behindBox.hash,behindWall.hash]);
    const renderIsoPx=(await call('diagnostics.pixels',{points:treePts})).colors;

    const interiorCount=treeProbes.trunk.length+treeProbes.crown.length;
    const maxPxDiff=(a,b,s,e)=>Math.max(0,...a.slice(s,e).map((c,i)=>Math.max(Math.abs(c[0]-b[s+i][0]),Math.abs(c[1]-b[s+i][1]),Math.abs(c[2]-b[s+i][2]))));
    const treeIntWireDiff=maxPxDiff(renderPlainPx,renderWirePx,0,interiorCount);
    const treeIntIsoDiff=maxPxDiff(renderPlainPx,renderIsoPx,0,interiorCount);
    const treeEdgeWireDiff=maxPxDiff(renderPlainPx,renderWirePx,interiorCount,treePts.length);
    const treeEdgeIsoDiff=maxPxDiff(renderPlainPx,renderIsoPx,interiorCount,treePts.length);
    check('Render+Wire and Render+Isoparms occlude behind-tree and back-side tree wireframes identically to Solid',
      interiorCount>=15&&treeProbes.edge.length>=8&&
      solidTreeIds[oak.hash]>1000&&renderWireTreeIds[oak.hash]===solidTreeIds[oak.hash]&&renderIsoTreeIds[oak.hash]===solidTreeIds[oak.hash]&&
      renderWireTreeIds[behindBox.hash]===solidTreeIds[behindBox.hash]&&renderWireTreeIds[behindWall.hash]===solidTreeIds[behindWall.hash]&&
      treeIntWireDiff===0&&treeIntIsoDiff===0&&treeEdgeWireDiff>8&&treeEdgeIsoDiff>8,
      {solidTreeIds,renderWireTreeIds,renderIsoTreeIds,treeIntWireDiff,treeIntIsoDiff,treeEdgeWireDiff,treeEdgeIsoDiff});

    // Seasonal foliage update refreshes cached Render overlay cutout mask
    const summerTreeIds=renderIsoTreeIds[oak.hash];
    await call('scene.update',{id:oak.hash,params:{'day of year':16}});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=2,{},{timeout:15000});
    const winterTreeIds=(await readOverlayIds([oak.hash]))[oak.hash];
    // Orthographic Render+Wire also writes alpha-tested Tree IDs
    await call('view.set',{index:1,single:true,mode:'object',shading:'render-wire',focus:oak.hash});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=2,{},{timeout:15000});
    const orthoTreeIds=(await readOverlayIds([oak.hash]))[oak.hash];
    check('Render overlay refreshes cutout mask on Tree seasonal change and works in Orthographic projection',
      winterTreeIds>0&&winterTreeIds<summerTreeIds*0.75&&orthoTreeIds>500,
      {summerTreeIds,winterTreeIds,orthoTreeIds});

    // Mixed opaque+glass Stock Car and pure refractive glass Cube in Render+Wire
    await call('scene.new');
    const stockCar=await call('scene.create',{type:'car',name:'OverlayCar'});
    const glassCube=await call('scene.create',{type:'cube',name:'GlassCube',params:{'size x':1200,'size y':1200,'size z':1200}});
    await call('scene.select',{ids:[glassCube.hash]});
    await call('transform.set',{channel:'position',axis:0,value:3200});
    const glassMat=await call('material.create',{name:'ClearGlass',params:{opac:100,rough:5,ior:1.5}});
    await call('material.assign',{id:glassCube.hash,material:glassMat.uid});
    await call('scene.create',{type:'render',name:'CarCam',params:{renderer:'Path tracer',realtime:'on',samples:4}});
    await call('scene.select',{ids:[]});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid-wire',focus:stockCar.hash});
    await call('diagnostics.frame',{frames:2});
    const carSolidIds=await readOverlayIds([stockCar.hash,glassCube.hash]);
    await call('view.set',{shading:'render-wire'});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=4,{},{timeout:15000});
    const carRenderIds=await readOverlayIds([stockCar.hash,glassCube.hash]);
    // Verify refractive glass cube still gets wireframe overlay in render-wire despite 0 opaque IDs
    await call('view.set',{index:0,single:true,mode:'object',shading:'render',focus:glassCube.hash});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=4,{},{timeout:15000});
    const glassEdgeScreen=(await call('view.project',{id:glassCube.hash,point:[600,1200,1200]})).screen;
    const glassRing=[-1,0,1].flatMap(dx=>[-1,0,1].map(dy=>[glassEdgeScreen[0]+dx,glassEdgeScreen[1]+dy]));
    const glassPlainPx=(await call('diagnostics.pixels',{points:glassRing})).colors;
    await call('view.set',{shading:'render-wire'});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=4,{},{timeout:15000});
    const glassWirePx=(await call('diagnostics.pixels',{points:glassRing})).colors;
    const glassWireDiff=maxPxDiff(glassPlainPx,glassWirePx,0,glassRing.length);
    check('Mixed opaque+glass Car occludes identically to Solid while pure refractive glass keeps Render+Wire lines',
      carSolidIds[stockCar.hash]>5000&&carRenderIds[stockCar.hash]===carSolidIds[stockCar.hash]&&
      carRenderIds[glassCube.hash]===0&&glassWireDiff>8,
      {carSolidIds,carRenderIds,glassWireDiff});
    }

    await call('scene.new');
    const gpu=await page.evaluate(async()=>{
      await frameEngine.renderer.device.queue.onSubmittedWorkDone();
      return {validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__ptUncaptured||[]};
    });
    check('Zero WebGPU validation or uncaptured errors',!gpu.validation&&!gpu.uncaptured.length,gpu);
    check('Zero JavaScript errors',!errors.length,errors);
    return {pass:true,adapter,checks,timings,gpu};
  }finally{
    page.off('pageerror',onPageErr);page.off('console',onConsole);
  }
}

// Watch the real renderer's worker replies. A matching image alone cannot
// distinguish an off-thread BLAS build from a main-thread retry.
export async function cameraBVHWorkerChecks(page) {
  const result = await page.evaluate(async () => {
    const call = (tool,args = {}) => frameAI.call(tool,args);
    const info = frameEngine.renderer.device.adapterInfo;
    const Original = globalThis.Worker, workers = [], builds = [], outputs = [];
    globalThis.Worker = class extends Original {
      constructor(url,options) {
        super(url,options);
        if (options?.name !== 'Frame BVH builder') return;
        workers.push(this);
        this.addEventListener('message',({data}) => {
          builds.push({ok:data.ok, wasm:data.wasmUsed, triangles:data.triCount});
        });
      }
    };
    const vertices = [], indices = [];
    for (let y=0;y<=32;y++) for (let x=0;x<=64;x++) {
      const i = y*65+x;
      vertices.push(2*x-64, 2*y-32, 2*Math.sin(x/8)*Math.sin(y/8));
      if (x && y) indices.push(i-66,i-65,i,i-66,i,i-1);
    }
    const points = [[.5,.5],[.49,.5],[.51,.5],[.5,.49],[.5,.51],[0,0],[1,1]];
    try {
      for (const storage of ['auto','texture']) {
        await call('scene.new');
        const mesh = await call('mesh.create',{vertices,indices,storage});
        const mat = await call('material.create',{name:'Signal green',params:{h:120,s:100,l:50,emm:100,rough:100}});
        await call('material.assign',{id:mesh.hash,material:mat.uid});
        await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:mesh.hash});
        await call('scene.create',{type:'render',params:{realtime:'off',samples:4,environment:'off','resolution x':128,'resolution y':96}});
        await call('scene.select',{ids:[]});
        const start = performance.now();
        const image = await call('render.export',{kind:'image',download:false});
        const ms = performance.now()-start;
        const {colors} = await call('render.pixels',{points});
        const backend = (await call('scene.inspect')).objects.find(o => o.hash === mesh.hash).mesh.storage;
        outputs.push({storage:backend,ms,width:image.width,height:image.height,colors});
      }
      return {workers:workers.length,builds,outputs,dpr:devicePixelRatio,adapter:info.vendor,fallback:info.isFallbackAdapter};
    } finally {
      globalThis.Worker = Original;
      await call('scene.new');
    }
  });
  assert.equal(result.fallback,false);
  assert.deepEqual(result.outputs.map(r => r.storage),['buffer','texture']);
  assert.ok(result.workers > 0 && result.builds.length >= 2, JSON.stringify(result));
  assert.ok(result.builds.every(b => b.ok && b.wasm && b.triangles === 4096), JSON.stringify(result.builds));
  for (const r of result.outputs) {
    assert.deepEqual([r.width,r.height],[128,96]);
    assert.ok(r.colors.slice(0,5).every(c => c[1] > 140 && c[3] === 255),JSON.stringify(r));
    assert.ok(r.colors.slice(-2).every(c => c[1] < 35 && c[3] === 255),JSON.stringify(r));
  }
  assert.deepEqual(result.outputs[0].colors,result.outputs[1].colors);
  return {pass:true,checks:[{name:'WASM BVH worker and matching buffer and texture camera pixels',pass:true,...result}]};
}


// Camera HASH
export async function cameraHashBrowserChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},near=(a,b)=>a?.length===b?.length&&a.every((v,k)=>Math.abs(v-b[k])<1e-5*Math.max(1,Math.abs(v),Math.abs(b[k]))),measure=async(name,fn,limit=5000)=>{const at=performance.now(),r=await fn(),ms=performance.now()-at;timings.push({name,ms,limit});check(name+' completed latency',ms<limit,{ms,limit});return r;};
 const inspect=()=>call('scene.inspect'),project=p=>call('view.project',{point:p}),normalizer=()=>page.evaluate(()=>({center:[...frameEngine.scene.center],scale:frameEngine.scene.scale}));
 const canvas=page.locator('#frame-engine-canvas');
 const orbit=async()=>{
  const r=await canvas.boundingBox(),x=r.x+r.width*.78,y=r.y+r.height*.35;
  await page.mouse.move(x,y);
  await canvas.evaluate(el=>{delete el.dataset.orbitPointer;delete el.dataset.orbitWorld;});
  await page.mouse.down();
  // Compare identical resolved press anchors across HASH opens. First-motion fallback has separate navigation coverage.
  await page.waitForFunction(()=>document.querySelector('#frame-engine-canvas').dataset.orbitPointer!==undefined,null,{timeout:1500});
  const press=await canvas.evaluate(el=>({pointer:JSON.parse(el.dataset.orbitPointer),world:JSON.parse(el.dataset.orbitWorld||'null')}));
  check('Settled orbit anchor belongs to the current press',Math.hypot(press.pointer[0]-x,press.pointer[1]-y)<1.5,press);
  await page.mouse.move(x+23,y+11,{steps:5});await page.mouse.up();await call('diagnostics.frame',{frames:2});
  return {camera:(await inspect()).view.camera,world:press.world};
 };
 try{
 for(const [caseId,size]of [[0,[120,80,180]],[1,[20,40,10]],[2,[12000,8000,18000]]]){
  await call('scene.new');let n=await call('scene.create',{type:'cube',params:{'size x':size[0],'size y':size[1],'size z':size[2]}});for(let i=0;i<2;i++)n=await call('scene.convert',{id:n.hash});await call('scene.select',{ids:[n.hash]});for(const [axis,value]of [[0,130],[1,-70],[2,90]])await call('transform.set',{channel:'position',axis,value});const material=await call('material.create',{name:'Camera visibility oracle',params:{h:0,s:100,l:50,emm:100}});await call('material.assign',{id:n.hash,material:material.uid});
  await call('view.set',{single:false,mode:'object',shading:'solid'});for(const index of [0,1,2,3])await call('view.set',{index,focus:n.hash,shading:'solid'});await call('view.set',{index:0});const adjusted=(await inspect()).view.camera;adjusted[2]=1.25;adjusted[3]=size[0]*.015;adjusted[4]=-size[1]*.01;await call('view.set',{camera:adjusted});await call('scene.select',{ids:[]});
  n=(await inspect()).objects.find(o=>o.hash===n.hash);const points=[n.bounds.center,n.bounds.min,n.bounds.max],before=[];for(const index of [0,1,2,3]){await call('view.set',{index});before.push(await Promise.all(points.map(project)));}const beforeNormalizer=await normalizer(),record=(await inspect()).view.camera;
  const saved=await measure('Case '+caseId+' HASH Save from active orthographic view',()=>call('scene.export',{includeData:true}));await measure('Case '+caseId+' HASH Open with a different GPU normalizer',()=>call('scene.open',{name:'world-camera-'+caseId+'.hash',base64:saved.base64}));const afterNormalizer=await normalizer(),restored=await inspect();check('Case '+caseId+' restores active ortho and all perspective values in world units',restored.view.index===3&&!restored.view.single&&near(restored.view.camera,record),{record,after:restored.view.camera});check('Case '+caseId+' actually changed the scene normalization',!near(beforeNormalizer.center,afterNormalizer.center)&&Math.abs(beforeNormalizer.scale-afterNormalizer.scale)>1e-10,{beforeNormalizer,afterNormalizer});
  for(const index of [0,1,2,3]){await call('view.set',{index});const after=await Promise.all(points.map(project));check('Case '+caseId+' view '+index+' retains world projections',after.every((p,k)=>near(p.screen,before[index][k].screen)),{before:before[index],after});}
  await call('view.set',{index:0,single:true});await call('diagnostics.frame',{frames:3});const projected=await project(n.bounds.center),color=(await call('diagnostics.pixels',{points:[projected.screen]})).colors[0];check('Case '+caseId+' reopened surface remains visible inside native clipping',color[0]>color[1]*1.5&&color[0]>color[2]*1.5,{projected,color});
  const gestureStart=(await inspect()).view.camera,firstOrbit=await measure('Case '+caseId+' native orbit after Open',orbit,2000),afterGesture=firstOrbit.camera;check('Case '+caseId+' post-Open orbit changes camera without non-finite state',afterGesture.every(Number.isFinite)&&!near(afterGesture.slice(0,2),gestureStart.slice(0,2)),{before:gestureStart,after:afterGesture});
  await call('view.set',{camera:gestureStart});const savedAgain=await call('scene.export',{includeData:true});await call('scene.open',{name:'world-camera-orbit-'+caseId+'.hash',base64:savedAgain.base64});await call('scene.select',{ids:[]});const secondOrbit=await orbit(),repeated=secondOrbit.camera;check('Case '+caseId+' restores the same world-space press anchor',firstOrbit.world===null?secondOrbit.world===null:near(firstOrbit.world,secondOrbit.world),{first:firstOrbit.world,second:secondOrbit.world});check('Case '+caseId+' repeat orbit after another Open retains the same pivot and world eye',near(afterGesture.slice(0,12),repeated.slice(0,12)),{afterGesture,repeated});
 }
 const frame=(await inspect()).view.frame,camera=await call('scene.create',{type:'render',params:{realtime:'off',samples:1,'resolution x':128,'resolution y':128}});await call('diagnostics.frame',{frames:2});const active=(await inspect()).view.frame;check('Active Camera creation retains world eye and basis',near(frame.position,active.position)&&near(frame.right,active.right)&&near(frame.up,active.up)&&near(frame.forward,active.forward),{frame,active});
 const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'world-active-camera.hash',base64:saved.base64});await call('view.set',{index:0});await call('diagnostics.frame',{frames:3});const reopened=await inspect();check('Active Camera HASH reload preserves authored camera placement and clipping',reopened.objects.some(n=>n.hash===camera.hash&&n.enabled)&&near(reopened.view.frame.position,active.position)&&near(reopened.view.frame.right,active.right)&&near(reopened.view.frame.forward,active.forward),{active,after:reopened.view.frame});
 await call('scene.new');return{pass:true,checks,timings};
 }catch(e){return{pass:false,checks,timings,error:e.stack};}
}

// Recent camera lines
export async function recentCameraLinesBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const s=await launch({headless:true}),page=s.page,checks=[],errors=[],timings=[];
const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));console.log('PASS '+name);};
const warm=async()=>{await page.mouse.move(5,5);await call('diagnostics.frame',{frames:4});};
const capture=()=>page.evaluate(async()=>{
 await frameEngine.draw(true);const r=frameEngine.renderer,d=r.device,width=r.width,height=r.height,stride=Math.ceil(width*4/256)*256,b=d.createBuffer({size:stride*height,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
 try{const e=d.createCommandEncoder();e.copyTextureToBuffer({texture:r.cachedColor},{buffer:b,bytesPerRow:stride},[width,height]);d.queue.submit([e.finish()]);await b.mapAsync(GPUMapMode.READ);const data=new Uint8Array(b.getMappedRange()),bgra=r.format.startsWith('bgra'),cyan=[],green=[],hover=[],tintedCyan=[],tintedGreen=[];for(let y=0;y<height;y++)for(let x=0;x<width;x++){const at=y*stride+x*4,c=[data[at+(bgra?2:0)],data[at+1],data[at+(bgra?0:2)]],p=y*width+x;for(const [color,out]of [[[46,90,106],cyan],[[101,237,134],green],[[138,255,171],hover]])if(color.every((v,i)=>Math.abs(v-c[i])<=2))out.push(p);if(c[1]>c[0]*1.5&&c[1]>c[2]*1.4&&c[1]>40)tintedGreen.push(p);if(c[2]>c[0]*1.5&&c[1]>c[0]*1.5&&c[2]>c[1]*1.05)tintedCyan.push(p);}return {width,height,cyan,green,hover,tintedCyan,tintedGreen};}finally{b.destroy();}
});
const camera=async()=>{const view=(await call('scene.inspect')).view;return {frame:view.frame,camera:view.camera.slice(0,12)};};
try{
 await ready(page);page.on('pageerror',e=>errors.push(e.message));page.on('console',m=>{if(m.type()==='error')errors.push(m.text());});
 const adapter=await page.evaluate(()=>{window.__feedbackGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__feedbackGPU.push(e.error.message));return frameEngine.renderer.device.adapterInfo;});check('Hardware WebGPU at DPR1',!adapter.isFallbackAdapter&&await page.evaluate(()=>devicePixelRatio===1),adapter);
 const recent=await page.evaluate(async()=>{
  await frameAI.call('scene.new');const a=new File(['invalid HASH'],'broken.hash'),b=new File(['other'],'keep.hash');await rememberSceneFile(b);await rememberSceneFile(a,a.name,[b]);await openScenePlaceholder(a.name);const db=await recentFilesDB,records=await new Promise((ok,no)=>{const q=db.transaction('files').objectStore('files').get('list');q.onsuccess=()=>ok(q.result);q.onerror=()=>no(q.error);});return {names:recentFileNames.slice(),source:recentSceneFiles.has(a.name),companions:recentFileCompanions.has(a.name),persisted:records.map(r=>r.name)};
 });
 check('Failed Recent import removes descriptor and companions durably',!recent.names.includes('broken.hash')&&!recent.source&&!recent.companions&&!recent.persisted.includes('broken.hash')&&recent.persisted.includes('keep.hash'),recent);
 await page.reload();await ready(page);check('Recent removal survives reload',await page.evaluate(async()=>{await recentFilesReady;return !recentFileNames.includes('broken.hash')&&recentFileNames.includes('keep.hash');}));
 await page.evaluate(()=>{window.__feedbackGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__feedbackGPU.push(e.error.message));});
 for(const authored of [false,true]){
  await call('scene.new');let mesh=await call('scene.create',{type:'cube'});for(let i=0;i<2;i++)mesh=await call('scene.convert',{id:mesh.hash});if(authored)await call('scene.create',{type:'render',params:{realtime:'off'}});
  await call('scene.duplicate',{ids:[mesh.hash]});const bounds=await page.locator('#frame-engine-canvas').boundingBox(),x=bounds.x+bounds.width*.8,y=bounds.y+bounds.height*.3;
  await page.mouse.move(x,y);await page.mouse.down();await page.mouse.move(x+60,y+30,{steps:5});await page.mouse.up();await warm();const before=await camera();
  for(const key of ['Control+z','Control+Shift+z','Control+z']){const start=performance.now();await page.keyboard.press(key);await warm();const after=await camera(),ms=performance.now()-start;check((authored?'Single Camera':'Default view')+' '+key+' keeps navigated camera',JSON.stringify(after)===JSON.stringify(before),{before,after,ms});check('History operation completes below 2500 ms',ms<2500,{ms});}
 }
 await call('scene.new');const authoredCamera=await call('scene.create',{type:'render',params:{realtime:'off'}}),cameraBefore=(await call('scene.inspect')).objects.find(n=>n.hash===authoredCamera.hash).matrix;await call('transform.apply',{ids:[authoredCamera.hash],position:[50,30,20]});const cameraAfter=(await call('scene.inspect')).objects.find(n=>n.hash===authoredCamera.hash).matrix;await call('edit.history',{action:'undo'});check('Authored camera transforms still Undo',JSON.stringify((await call('scene.inspect')).objects.find(n=>n.hash===authoredCamera.hash).matrix)===JSON.stringify(cameraBefore));await call('edit.history',{action:'redo'});check('Authored camera transforms still Redo',JSON.stringify((await call('scene.inspect')).objects.find(n=>n.hash===authoredCamera.hash).matrix)===JSON.stringify(cameraAfter));
 await call('scene.new');await call('view.set',{index:2,single:true,shading:'solid-isoparms',mode:'object'});let cube=await call('scene.create',{type:'cube'});cube=await call('scene.convert',{id:cube.hash});const source=cube.sources[0],data=(await call('spline.inspect',{id:source})).data,edges=Object.keys(data.segments);
 const wirePublication=()=>page.evaluate(async hash=>{
   const m=frameEngine.scene.meshes.find(m=>m.hashId===hash&&!m.replicaMatrix),d=m.gpu.device,
     b=d.createBuffer({size:4,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
   try{
     const e=d.createCommandEncoder();e.copyBufferToBuffer(m.splineWireEdges,0,b,0,4);d.queue.submit([e.finish()]);
     await b.mapAsync(GPUMapMode.READ);
     return {patch:!!m.fastPatch,active:!!m.splineHighlightActive,mask:new Uint32Array(b.getMappedRange())[0],
       offset:m.splineHighlightOffset,table:!!m.wireHighlightTable,display:!!m.wireHighlightDisplay};
   }finally{b.destroy();}
 },cube.hash);
 await warm();const cold=await wirePublication();
 check('An idle patch draws the original classified GPU masks without a highlight table',
   cold.patch&&cold.display&&!cold.active&&cold.mask===1&&!cold.offset&&!cold.table,cold);
 for(const shading of ['solid-isoparms','solid-wire','isoparms','wireframe'])for(const index of [0,2]){
  await call('scene.select',{ids:[source],mode:'edge',components:[]});await call('view.set',{index,single:true,shading,focus:cube.hash});await warm();const base=await capture();
  const start=performance.now();await call('scene.select',{ids:[source],mode:'edge',components:edges});await warm();const selected=await capture(),ms=performance.now()-start;
  const baselineSet=new Set(base.cyan),greenSet=new Set(selected.green);check(shading+' view '+index+' replaces cyan with green',selected.green.length>100&&selected.cyan.length===0&&(shading==='wireframe'||base.cyan.length===selected.green.length&&base.cyan.every(p=>greenSet.has(p))),{base:base.cyan.length,green:selected.green.length,cyan:selected.cyan.length,missing:base.cyan.filter(p=>!greenSet.has(p)).length,extra:selected.green.filter(p=>!baselineSet.has(p)).length,ms});
  if(shading==='solid-isoparms'&&index===0){
    const hot=await wirePublication();
    check('The first selected source publishes links and the slot table before drawing',
      hot.patch&&hot.active&&hot.mask===hot.offset&&hot.offset>1&&hot.table,hot);
  }
  check('Selection completes below 1500 ms',ms<1500,{ms});
  const f=await call('diagnostics.frame',{frames:20});check(shading+' selected CPU/GPU budgets',f.timestampQueries&&f.frames.every(f=>f.cpuMs<50&&f.gpuMs<100),f);timings.push({shading,index,selectionMs:ms,frames:f});
 }
 await call('transform.apply',{ids:[source],position:[3.14159,2.71828,1.23456],rotation:[13,27,11],size:[123.45,87.65,105.43],coordinates:'object'});await call('scene.select',{ids:[source],mode:'edge',components:[]});await call('view.set',{index:0,single:true,shading:'solid-isoparms',focus:cube.hash});await warm();const affineBase=await capture();await call('scene.select',{ids:[source],mode:'edge',components:edges});await warm();const affineSelected=await capture();check('Affine source frames preserve exact highlight coverage',affineSelected.cyan.length===0&&affineSelected.green.length===affineBase.cyan.length&&affineBase.cyan.length>100,{before:affineBase.cyan.length,green:affineSelected.green.length,cyan:affineSelected.cyan.length});
 await call('view.set',{index:0,single:true,shading:'solid-isoparms',focus:cube.hash});await call('scene.select',{ids:[source],mode:'edge',components:[edges[0]]});await warm();const partial=await capture();check('Partial selection retains unselected cyan edges',partial.cyan.length>100&&partial.green.length>20,{cyan:partial.cyan.length,green:partial.green.length});
 await page.evaluate(([hash,key])=>{const d=frameEngine.splineDisplays.get(hash),r=d.ranges.get(key),p=d.lineValues.slice(r.line,r.line+3).map((x,i)=>(x+d.lineValues[r.line+3+i])/2),screen=frameEngine.projectSplinePoint(hash,Array.from(p));frameEngine.hoverSplineAt(...screen);},[source,edges[0]]);await page.evaluate(()=>frameEngine.draw(true));const hovered=await capture();check('Hover replaces selected stroke and retains other cyan',hovered.hover.length>20&&hovered.cyan.length>100&&hovered.green.length===0,{hover:hovered.hover.length,cyan:hovered.cyan.length,green:hovered.green.length});
 await call('scene.select',{ids:[source],mode:'edge',components:edges});await warm();const instance=await call('scene.create',{type:'instance',params:{object:cube.hash}});await call('transform.apply',{ids:[instance.hash],position:[180,0,0]});await call('scene.select',{ids:[source],mode:'edge',components:edges});await call('view.set',{focus:instance.hash});await warm();const copies=await capture();check('Shared surface instances keep their own line color',copies.green.length>50&&copies.cyan.length>50,{green:copies.green.length,cyan:copies.cyan.length});await call('scene.delete',{ids:[instance.hash]});
 const material=await call('material.create',{params:{h:0,s:0,l:60,opac:50}});await call('material.assign',{id:cube.hash,material:material.uid});await call('view.set',{shading:'solid-isoparms',focus:cube.hash});await call('scene.select',{ids:[source],mode:'edge',components:[]});await warm();await call('view.set',{shading:'solid'});await warm();const guides=await capture();await call('view.set',{shading:'solid-isoparms'});await warm();const translucent=await capture();await call('scene.select',{ids:[source],mode:'edge',components:edges});await warm();const translucentSelected=await capture();check('Transparent cage changes to green without cyan conflict',translucentSelected.tintedGreen.length>100&&translucentSelected.tintedCyan.every(p=>guides.tintedCyan.includes(p)),{before:translucent.tintedCyan.length,green:translucentSelected.tintedGreen.length,cyan:translucentSelected.tintedCyan.length,exactBefore:translucent.cyan.length,exactAfter:translucentSelected.cyan.length,samples:translucentSelected.tintedCyan.slice(0,15).map(p=>[p%translucent.width,Math.floor(p/translucent.width)])});
 const raw=await page.evaluate(async hash=>{const g=await frameEngine.readGeometry(hash);return {vertices:Array.from(g.vertices),indices:Array.from(g.indices),data:frameEngine.splineDisplays.get(hash).data};},cube.hash);await call('scene.new');const paged=await call('mesh.create',{vertices:raw.vertices,indices:raw.indices,storage:'texture'});await page.evaluate(async([hash,data])=>{await frameEngine.setSplineDisplay(hash,data,false);const n=nodes.find(n=>n.nativeHash===hash);n.type='spline';n.splineData=data;},[paged.hash,raw.data]);await call('view.set',{index:0,single:true,shading:'solid-isoparms',mode:'edge',focus:paged.hash});await warm();const pagedBase=await capture();await page.evaluate(hash=>{const d=frameEngine.splineDisplays.get(hash);d.selection=new Set(d.ranges.keys());return frameEngine.draw(true);},paged.hash);const pagedSelected=await capture();check('Texture storage replaces the same native cyan pixels',pagedBase.cyan.length>100&&pagedSelected.cyan.length===0&&pagedBase.cyan.length===pagedSelected.green.length,{before:pagedBase.cyan.length,green:pagedSelected.green.length,cyan:pagedSelected.cyan.length});
 await call('scene.new');const bare=await call('scene.create',{type:'spline'});await call('spline.replace',{id:bare.hash,data:raw.data});const bareCopy=await call('scene.create',{type:'instance',params:{object:bare.hash}});await call('transform.apply',{ids:[bareCopy.hash],position:[180,0,0]});await call('scene.select',{ids:[bare.hash],mode:'edge',components:Object.keys(raw.data.segments)});await call('view.set',{index:0,single:true,shading:'solid-isoparms',focus:bareCopy.hash});await warm();const barePixels=await capture();check('Independent spline and its instance retain separate highlight states',barePixels.green.length>100&&barePixels.cyan.length>100,{green:barePixels.green.length,cyan:barePixels.cyan.length});
 // Repeated independent logical vertices deliberately overflow the bounded compact
 // slot cache. Exact hash fallback must preserve the same stroke and selection.
 await call('scene.new');const repeated={vertices:[],indices:[]};for(let i=0;i<32;i++){repeated.vertices.push(...raw.vertices);repeated.indices.push(...raw.indices.map(v=>v+i*raw.vertices.length/3));}const duplicates=await call('mesh.create',repeated);await page.evaluate(async([hash,data])=>{await frameEngine.setSplineDisplay(hash,data,false);const n=nodes.find(n=>n.nativeHash===hash);n.type='spline';n.splineData=data;},[duplicates.hash,raw.data]);await call('view.set',{index:0,single:true,shading:'solid-isoparms',mode:'edge',focus:duplicates.hash});await page.evaluate(hash=>{const d=frameEngine.splineDisplays.get(hash);d.selection=new Set(d.ranges.keys());return frameEngine.draw(true);},duplicates.hash);const duplicatePixels=await capture(),overflow=await page.evaluate(async hash=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===hash),p=m.parts?.[0]||m,d=m.gpu.device,b=d.createBuffer({size:4,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});try{const e=d.createCommandEncoder();e.copyBufferToBuffer(p.splineWireEdges,(p.splineHighlightOffset-1)*4,b,0,4);d.queue.submit([e.finish()]);await b.mapAsync(GPUMapMode.READ);return {marked:new Uint32Array(b.getMappedRange())[0],capacity:m.wireHighlightTable.length/8};}finally{b.destroy();}},duplicates.hash);check('Duplicate-heavy compact-map overflow retains exact highlights',overflow.marked>overflow.capacity&&duplicatePixels.green.length>100&&duplicatePixels.cyan.length===0,{...overflow,green:duplicatePixels.green.length,cyan:duplicatePixels.cyan.length});
 check('No browser or GPU errors',errors.length===0&&(await page.evaluate(()=>__feedbackGPU)).length===0,{errors,gpu:await page.evaluate(()=>__feedbackGPU)});
}catch(error){checks.push({name:'Completed feedback regression',pass:false,error:error.stack});console.error(error.stack);}finally{
 const gpu=await page.evaluate(()=>window.__feedbackGPU||[]).catch(()=>[]);const report={pass:checks.every(c=>c.pass)&&!gpu.length,indexSHA256:createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex'),checks,timings,errors,gpu};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/recent-camera-lines-browser.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify({pass:report.pass,checks:checks.length,failed:checks.filter(c=>!c.pass),errors}));process.exitCode=report.pass?0:1;await s.close();
}
    return finalizeCapturedScript("recentCameraLinesBrowser", _logs, _exitCode);
  })();
}

// Shader compile status
const {shaderCompileStatusChecks} = (() => {
  function hookShaderCompile(){
  const gate={pending:{},seenSlow:false,seenReject:false,seenBg:false};
  window.__shaderStatusTest=gate;
  for(const method of ['createComputePipelineAsync','createRenderPipelineAsync']){
    const native=GPUDevice.prototype[method];
    GPUDevice.prototype[method]=function(descriptor){
      const label=descriptor?.label||'';
      const base=native.call(this,descriptor);
      if(label.startsWith('TEST_HOLD:')){
        const key=label.slice('TEST_HOLD:'.length);
        return base.then(async pipe=>{
          await new Promise((resolve,reject)=>{gate.pending[key]={resolve,reject};});
          return pipe;
        });
      }
      return base;
    };
  }
}

async function shaderCompileStatusChecks(page){
  const checks=[],timings=[],errors=[];
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  page.on('pageerror',e=>errors.push(e.message));
  await page.addInitScript(hookShaderCompile);
  await page.reload();
  await ready(page);
  await page.waitForFunction(()=>frameEngine.shaderCompileState().active===0);

  await page.evaluate(()=>{
    if(frameEngine.renderer.device.adapterInfo.isFallbackAdapter)throw Error('Hardware WebGPU adapter required');
    window.__scGpuErrs=[];
    frameEngine.renderer.device.addEventListener('uncapturederror',e=>__scGpuErrs.push(e.error.message));
    window.__scObserved=[];
    const host=document.getElementById('frame-engine-host');
    window.__scObs=new MutationObserver(()=>{
      const el=document.getElementById('frame-shader-progress');
      if(el)window.__scObserved.push({text:el.textContent,connected:el.isConnected,top:el.style.top});
    });
    window.__scObs.observe(host,{childList:true,subtree:true,attributes:true});
  });

  // 2. Fast compile (<100ms) never triggers notice.
  await page.evaluate(async()=>{
    const d=frameEngine.renderer.device;
    const mod=d.createShaderModule({code:'@compute @workgroup_size(1) fn main(){}'});
    await d.createComputePipelineAsync({label:'TEST_FAST',layout:'auto',compute:{module:mod,entryPoint:'main'}});
  });
  await page.waitForTimeout(60);
  const fastState=await page.evaluate(()=>({observed:window.__scObserved.length,state:frameEngine.shaderCompileState()}));
  check('Fast shader compilation under 350ms keeps notice hidden',fastState.observed===0&&!fastState.state.visible,fastState);

  // 3. Delayed foreground compile (>=350ms): hidden before 350ms, visible after 350ms at top-left, shifts to top:28px when file progress present, hides on resolve.
  const t0=performance.now();
  await page.evaluate(()=>{
    const d=frameEngine.renderer.device;
    const mod=d.createShaderModule({code:'@compute @workgroup_size(1) fn main(){}'});
    window.__slowP=d.createComputePipelineAsync({label:'TEST_HOLD:fgSlow',layout:'auto',compute:{module:mod,entryPoint:'main'}});
  });
  await page.waitForTimeout(120);
  const early=await page.evaluate(()=>frameEngine.shaderCompileState());
  check('Foreground compile under 350ms does not flash early',early.active===1&&!early.visible,early);

  await page.waitForFunction(()=>frameEngine.shaderCompileState().visible,null,{timeout:5000});
  const elapsedMs=performance.now()-t0;
  timings.push({name:'Shader compile notice appearance latency',ms:elapsedMs});
  const shown=await page.evaluate(()=>{
    const el=document.getElementById('frame-shader-progress'),host=document.getElementById('frame-engine-host');
    const er=el.getBoundingClientRect(),hr=host.getBoundingClientRect(),css=getComputedStyle(el);
    return {text:el.textContent,left:Math.round(er.left-hr.left),top:Math.round(er.top-hr.top),zIndex:Number(css.zIndex),role:el.getAttribute('role')};
  });
  check('Notice shows Compiling shaders... at top-left after delay',shown.text==='Compiling shaders...'&&shown.left===8&&shown.top===8&&shown.zIndex===6&&elapsedMs>=320,shown);

  // Keep shader progress visible below a simultaneous file operation.
  const shifted=await page.evaluate(()=>{
    const host=document.getElementById('frame-engine-host');
    const fp=Object.assign(document.createElement('div'),{id:'frame-file-progress',textContent:'Saving HASH...'});
    host.append(fp);
    return new Promise(r=>requestAnimationFrame(()=>{
      const el=document.getElementById('frame-shader-progress');
      const er=el.getBoundingClientRect(),hr=host.getBoundingClientRect();
      fp.remove();
      requestAnimationFrame(()=>{
        const restored=Math.round(el.getBoundingClientRect().top-hr.top);
        r({shiftedTop:Math.round(er.top-hr.top),restoredTop:restored});
      });
    }));
  });
  check('Notice shifts to 28px below other status row',shifted.shiftedTop===28&&shifted.restoredTop===8,shifted);

  await page.evaluate(async()=>{window.__shaderStatusTest.pending.fgSlow.resolve();await window.__slowP;});
  const afterResolve=await page.evaluate(()=>frameEngine.shaderCompileState());
  check('Notice clears cleanly on resolve',afterResolve.active===0&&!afterResolve.visible,afterResolve);

  // 4. Slow foreground compile that rejects also clears cleanly.
  await page.evaluate(()=>{
    const d=frameEngine.renderer.device;
    const mod=d.createShaderModule({code:'@compute @workgroup_size(1) fn main(){}'});
    window.__rejP=d.createComputePipelineAsync({label:'TEST_HOLD:fgRej',layout:'auto',compute:{module:mod,entryPoint:'main'}}).catch(e=>e);
  });
  await page.waitForFunction(()=>frameEngine.shaderCompileState().visible,null,{timeout:5000});
  const resRej=await page.evaluate(async()=>{window.__shaderStatusTest.pending.fgRej.reject(Error('simulated failure'));const err=await window.__rejP;return {msg:err.message,state:frameEngine.shaderCompileState()};});
  check('Notice clears cleanly on rejection',resRej.msg==='simulated failure'&&resRej.state.active===0&&!resRej.state.visible,resRej);

  // 5. Explicit background warmup stays silent even when slow (>450ms); foreground joining triggers notice.
  await page.evaluate(()=>{
    const d=frameEngine.renderer.device;
    const mod=d.createShaderModule({code:'@compute @workgroup_size(1) fn main(){}'});
    window.__bgP=window.frameWithBackgroundShaderWarmup(()=>d.createComputePipelineAsync({label:'TEST_HOLD:bgSlow',layout:'auto',compute:{module:mod,entryPoint:'main'}}));
  });
  await page.waitForTimeout(450);
  const bgHeld=await page.evaluate(()=>frameEngine.shaderCompileState());
  check('Background warmup held over 450ms stays silent',!bgHeld.visible&&bgHeld.active===0,bgHeld);

  await page.evaluate(()=>{
    const d=frameEngine.renderer.device;
    const mod=d.createShaderModule({code:'@compute @workgroup_size(1) fn main(){}'});
    window.__fgJoin=d.createComputePipelineAsync({label:'TEST_HOLD:fgJoin',layout:'auto',compute:{module:mod,entryPoint:'main'}});
  });
  await page.waitForFunction(()=>frameEngine.shaderCompileState().visible,null,{timeout:5000});
  await page.evaluate(async()=>{
    window.__shaderStatusTest.pending.bgSlow.resolve();
    window.__shaderStatusTest.pending.fgJoin.resolve();
    await Promise.all([window.__bgP,window.__fgJoin]);
    window.__scObs.disconnect();
  });
  const finalState=await page.evaluate(()=>({state:frameEngine.shaderCompileState(),gpuErrors:window.__scGpuErrs}));
  check('Foreground compile shows notice while background warmup runs, then clears',finalState.state.active===0&&!finalState.state.visible&&!finalState.gpuErrors.length&&!errors.length,{finalState,errors});

  return {pass:true,checks,timings};
}
  return {shaderCompileStatusChecks};
})();
export {shaderCompileStatusChecks};

// Lighting feedback
const {lightingFeedbackChecks} = (() => {
  // Probe the actual production cubemap on its existing GPUDevice; no replacement shader or scene.
async function radiance(page,directions,roughness=0){return page.evaluate(async({directions,roughness})=>{await frameAI.call('diagnostics.frame',{frames:1});const r=frameEngine.renderer,d=r.device,count=directions.length,input=d.createBuffer({size:count*16,usage:GPUBufferUsage.STORAGE|GPUBufferUsage.COPY_DST}),output=d.createBuffer({size:count*16,usage:GPUBufferUsage.STORAGE|GPUBufferUsage.COPY_SRC}),read=d.createBuffer({size:count*16,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});try{d.queue.writeBuffer(input,0,Float32Array.from(directions.flatMap(v=>[...v,roughness*8])));const module=d.createShaderModule({code:'@group(0) @binding(0) var image:texture_cube<f32>;@group(0) @binding(1) var sample:sampler;@group(0) @binding(2) var<storage,read> directions:array<vec4f>;@group(0) @binding(3) var<storage,read_write> output:array<vec4f>;@compute @workgroup_size(1) fn main(@builtin(global_invocation_id) id:vec3u){output[id.x]=textureSampleLevel(image,sample,directions[id.x].xyz,directions[id.x].w);}'}),p=await d.createComputePipelineAsync({layout:'auto',compute:{module,entryPoint:'main'}}),g=d.createBindGroup({layout:p.getBindGroupLayout(0),entries:[{binding:0,resource:r.environment.specular.createView({dimension:'cube'})},{binding:1,resource:r.environment.sampler},{binding:2,resource:{buffer:input}},{binding:3,resource:{buffer:output}}]}),e=d.createCommandEncoder(),pass=e.beginComputePass();pass.setPipeline(p);pass.setBindGroup(0,g);pass.dispatchWorkgroups(count);pass.end();e.copyBufferToBuffer(output,0,read,0,count*16);d.queue.submit([e.finish()]);await read.mapAsync(GPUMapMode.READ);const values=Array.from(new Float32Array(read.getMappedRange()));read.unmap();return directions.map((_,i)=>values.slice(i*4,i*4+3));}finally{input.destroy();output.destroy();read.destroy();}},{directions,roughness});}
async function lightingFeedbackChecks(page){
 const checks=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 try{await call('render.stop');const old=await call('scene.inspect');if(old.objects.length)await call('scene.delete',{ids:old.objects.filter(n=>!n.parent).map(n=>n.hash)});await call('diagnostics.frame',{frames:1});let state=await call('scene.inspect');const lobe=state.lighting.sources[0],n=lobe.direction,t=[n[2],0,-n[0]],length=Math.hypot(...t),axis=t.map(x=>x/length),at=angle=>n.map((x,k)=>x*Math.cos(angle)+axis[k]*Math.sin(angle)),vectors=[n,at(Math.acos(1-.3/lobe.sharp)),at(Math.acos(1-2/lobe.sharp))],samples=await radiance(page,vectors),center=samples[0][0];check('Softbox has a uniform flat top in the actual cubemap',Math.abs(samples[1][0]/center-1)<.03,{samples});check('Softbox falls rapidly at its edge',samples[2][0]<center*.05,{samples});
 const revision=state.lighting.revision;await call('diagnostics.frame',{frames:3});check('Ordinary frames reuse the baked environment',(await call('scene.inspect')).lighting.revision===revision);
 const light=await call('scene.create',{type:'infinite',params:{intensity:0,'angular size':60}});state=await call('scene.inspect');const direction=state.lighting.sources[0].direction,transverse=[direction[2],0,-direction[0]],L=Math.hypot(...transverse),edge=direction.map((v,k)=>v*Math.cos(Math.PI/6)+transverse[k]/L*Math.sin(Math.PI/6)),base=await radiance(page,[direction,edge]);await call('scene.update',{id:light.hash,params:{intensity:100}});const one=await radiance(page,[direction,edge]);await call('scene.update',{id:light.hash,params:{intensity:200}});const two=await radiance(page,[direction,edge]),energy=one[0][0]-base[0][0];check('Infinite intensity remains linear',Math.abs((two[0][0]-base[0][0])/energy-2)<.01,{base,one,two});check('Infinite angular size sets the half-intensity boundary',Math.abs((one[1][0]-base[1][0])/energy-.5)<.04,{base,one});
 await call('scene.update',{id:light.hash,params:{'angular size':10}});const narrow=await radiance(page,[direction,edge]);check('Narrow Infinite light retains fast angular decay',narrow[1][0]-base[1][0]<energy*.02,{narrow,base});const previous=(await call('scene.inspect')).lighting;await call('scene.select',{ids:[light.hash]});await call('transform.set',{channel:'rotation',axis:1,value:35,coordinates:'world'});await call('diagnostics.frame',{frames:1});state=await call('scene.inspect');check('Infinite rotation updates the same environment',state.lighting.revision>previous.revision&&state.lighting.sources[0].direction.some((x,k)=>Math.abs(x-previous.sources[0].direction[k])>.1));
 await call('scene.update',{id:light.hash,enabled:false});
 const disabled=(await call('scene.inspect')).lighting.sources;
 check('Disabled Infinite reserves its studio slot without replacing the two fills',disabled.length===3&&disabled[0].energy===0&&disabled[1].energy===.62430&&disabled[2].energy===.91043,disabled);
 return {pass:true,checks};
 }catch(e){return {pass:false,checks,error:e.stack};}
}
  return {lightingFeedbackChecks};
})();
export {lightingFeedbackChecks};

// Heavy live
export async function heavyLiveChecks(page){
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),checks=[],check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 try{await call('scene.open',{url:'tests/scenes/unique-patches.hash'});const n=(await call('scene.inspect')).objects.find(n=>n.type==='spline_patch');await call('view.set',{index:2,single:true,mode:'vertex',shading:'solid-isoparms',coordinates:'world',focus:n.hash});const cage=await call('spline.inspect',{id:n.hash});await call('scene.select',{ids:[n.sources[0]],mode:'vertex',components:[Object.keys(cage.data.vertices)[1200]]});const before=await call('diagnostics.mesh',{id:n.hash,geometry:true,cells:[0,2303]}),b=await page.locator('#frame-gizmo [data-part="move0"]').boundingBox(),x=b.x+b.width*.6,y=b.y+b.height*.5;
 await page.mouse.move(x,y);await page.mouse.down();let changed=false,mid;const started=Date.now();await page.mouse.move(x+35,y,{steps:4});await page.waitForFunction(()=>JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}').inPlace===true);const local=await page.evaluate(()=>JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild));check('Held native vertex edit updates GPU RMF-Ribbon surface in place',local.inPlace===true&&local.cells===2304&&local.triangles===before.triangles&&local.backend==='gpu-rmf-patch',local);for(let i=0;i<200;i++){mid=await call('diagnostics.mesh',{id:n.hash,geometry:true,cells:[0,2303]});if(mid.positionsSHA256!==before.positionsSHA256){changed=true;break;}await page.waitForTimeout(30);}check('2304 distinct cells rebuild while pointer is held',changed&&mid.finite&&mid.indicesValid,{elapsedMs:Date.now()-started,triangles:mid.triangles,report:JSON.parse(await page.locator('#frame-engine-canvas').getAttribute('data-spline-build'))});
 const proof=JSON.parse(await page.locator('#frame-engine-canvas').getAttribute('data-spline-build'));check('heavy cage preserves untouched cell positions without a CPU triangle cache',proof.cells===2304&&proof.inPlace===true&&before.cells.every((c,i)=>c.positionsSHA256===mid.cells[i].positionsSHA256),{report:proof,before:before.cells,after:mid.cells});
 const steps=[];for(let i=0;i<16;i++){const t=performance.now();await page.mouse.move(x+36+i,y);await page.evaluate(()=>frameEngine.draw(false));steps.push(performance.now()-t);}check('2304-cell continuous vertex drag avoids long main-thread stalls',steps.every(ms=>ms<150)&&steps.reduce((sum,ms)=>sum+ms,0)/steps.length<65,{steps});
 const frame=await call('diagnostics.frame',{frames:3});check('heavy live patch remains renderable',frame.frames.every(f=>f.cpuMs>=0&&f.gpuMs>=0),frame);
 await page.mouse.move(x,y,{steps:3});let restored;const backStarted=Date.now();do{restored=await call('diagnostics.mesh',{id:n.hash,geometry:true,cells:[0,2303]});if(restored.positionsSHA256===before.positionsSHA256)break;await page.waitForTimeout(30);}while(Date.now()-backStarted<10000);const backReport=JSON.parse(await page.locator('#frame-engine-canvas').getAttribute('data-spline-build'));check('return to original point restores exact resolved geometry',restored.positionsSHA256===before.positionsSHA256&&restored.indicesSHA256===before.indicesSHA256,backReport);
 await page.mouse.move(x+65,y,{steps:4});await page.mouse.up();const final=await call('diagnostics.mesh',{id:n.hash,geometry:true,cells:[0,2303]});check('release publishes latest heavy cage',final.finite&&final.indicesValid&&final.positionsSHA256!==mid.positionsSHA256);await call('spline.rebuild',{id:n.hash});const oracle=await call('diagnostics.mesh',{id:n.hash,geometry:true,cells:[0,2303]});check('live surface equals fresh full builder',oracle.positionsSHA256===final.positionsSHA256&&oracle.indicesSHA256===final.indicesSHA256,{final,oracle});await call('edit.history',{action:'undo'});const undo=await call('diagnostics.mesh',{id:n.hash,geometry:true,cells:[0,2303]});check('heavy live gesture Undo restores exact mesh',undo.positionsSHA256===before.positionsSHA256&&undo.indicesSHA256===before.indicesSHA256);
 // Cancel while a live update can still be in flight; a stale result must not overwrite the original cage.
 const box=await page.locator('#frame-gizmo [data-part="move0"]').boundingBox();await page.mouse.move(box.x+box.width*.6,box.y+box.height*.5);await page.mouse.down();await page.mouse.move(box.x+box.width*.6+25,box.y+box.height*.5,{steps:2});await page.keyboard.press('Escape');await page.mouse.up();const cancel=await call('diagnostics.mesh',{id:n.hash,geometry:true,cells:[0,2303]});check('cancel rejects stale heavy surface build',cancel.positionsSHA256===before.positionsSHA256&&cancel.indicesSHA256===before.indicesSHA256,{before,cancel,originalVertex:cage.data.vertices[Object.keys(cage.data.vertices)[1200]],cancelVertex:(await call('spline.inspect',{id:n.hash})).data.vertices[Object.keys(cage.data.vertices)[1200]],report:JSON.parse(await page.locator('#frame-engine-canvas').getAttribute('data-spline-build'))});const angleStart=performance.now();await call('scene.update',{id:n.sources[0],params:{'angle approximation':15}});const angle=await call('spline.inspect',{id:n.hash}),angleMesh=await call('diagnostics.mesh',{id:n.hash,geometry:true}),angleMs=performance.now()-angleStart;check('Global approximation rebuilds 2304 cells cleanly on GPU within 5 s',angle.report.cells===2304&&angle.report.backend==='gpu-rmf-patch'&&angleMesh.finite&&angleMesh.indicesValid&&angleMesh.triangles<before.triangles&&angleMs<5000,{angleMs,triangles:angleMesh.triangles,beforeTriangles:before.triangles,report:angle.report});return checks;}catch(e){e.checks=checks;throw e;}
}

// View live
export async function viewShadingChecks(page,check){
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 await call('view.set',{index:0,shading:'solid-isoparms'});await call('view.set',{index:2,shading:'isoparms'});const before=(await call('scene.inspect')).view.shadings;
 await page.getByRole('button',{name:'Lines: Isoparms',exact:true}).click();
 let modes=(await call('scene.inspect')).view.shadings;
 check('Lines Isoparms to Wire changes only the active view and preserves Solid off',modes.every((m,i)=>m===(i===2?'wireframe':before[i]))&&await page.locator('#btnSolid').getAttribute('aria-pressed')==='false',modes);
 await page.locator('#btnShading').focus();await page.keyboard.press('Space');
 modes=(await call('scene.inspect')).view.shadings;
 check('Keyboard Space cycles Lines Wire to Off without enabling Solid',modes.every((m,i)=>m===(i===2?'off':before[i]))&&await page.locator('#btnSolid').getAttribute('aria-pressed')==='false',modes);
 await page.locator('#btnSolid').focus();await page.keyboard.press('Enter');
 modes=(await call('scene.inspect')).view.shadings;
 check('Keyboard Enter toggles Solid without changing Lines Off or other views',modes.every((m,i)=>m===(i===2?'solid':before[i]))&&await page.locator('#btnShading').getAttribute('title')==='Lines: Off',modes);
 await call('view.set',{index:0});
 check('Both controls reflect the active view combination',await page.locator('#btnShading').getAttribute('title')==='Lines: Isoparms'&&await page.locator('#btnShading').getAttribute('aria-pressed')==='true'&&await page.locator('#btnSolid').getAttribute('aria-pressed')==='true');
}
export async function viewLiveChecks(page){
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),checks=[],check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name);},clear=async()=>{const s=await call('scene.inspect');if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});};
 try{
  await page.evaluate(()=>{window.__viewGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__viewGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});
  await viewShadingChecks(page,check);
  await clear();const n=await call('mesh.create',{vertices:[-50,-50,0,50,-50,0,-50,50,0,50,50,0],indices:[0,1,2,2,1,3]});await call('view.set',{index:2,single:true,mode:'object',shading:'solid',focus:n.hash});await call('scene.select',{ids:[n.hash]});
  const before=(await call('scene.inspect')).view.camera,center=(await call('view.project',{point:[0,0,0]})).screen;await page.mouse.move(...center);await page.mouse.down({button:'middle'});await page.mouse.move(center[0]+35,center[1]+24,{steps:3});await page.mouse.up({button:'middle'});let after=(await call('scene.inspect')).view.camera;check('middle pan starts on gizmo',after.some((v,i)=>Math.abs(v-before[i])>1e-6));
  await call('view.set',{focus:n.hash});let camera=(await call('scene.inspect')).view.camera;await page.mouse.move(...center);await page.mouse.down({button:'right'});await page.mouse.move(center[0]+35,center[1]-20,{steps:3});await page.mouse.up({button:'right'});after=(await call('scene.inspect')).view.camera;check('right zoom starts on gizmo',after.some((v,i)=>Math.abs(v-camera[i])>1e-6));await page.keyboard.press('Escape');
  await call('view.set',{index:2,focus:n.hash,mode:'vertex'});await call('scene.select',{ids:[n.hash],mode:'vertex',components:[0]});let at=(await call('view.project',{point:[-49,-49,0]})).screen;await page.evaluate(()=>delete document.querySelector('#frame-engine-canvas').dataset.connected);await page.mouse.dblclick(...at);await page.waitForFunction(()=>document.querySelector('#frame-engine-canvas').dataset.connected,{},{timeout:10000});check('double click through gizmo selects connected vertices',JSON.parse(await page.locator('#frame-engine-canvas').getAttribute('data-connected')).count===4);
  for(const mode of ['vertex','edge','polygon']){await call('scene.select',{ids:[n.hash],mode});await page.locator('#frame-engine-canvas').focus();await page.keyboard.press('Control+a');let s=await call('scene.inspect');check('Ctrl+A selects all mesh '+mode,s.selection.counts.reduce((a,b)=>a+b,0)===(mode==='vertex'?4:mode==='edge'?5:2),s.selection);}
  await clear();const sphere=await call('scene.create',{type:'sphere',params:{'angle approximation':30}});const patch=await call('scene.convert',{id:sphere.hash}),source=patch.sources[0];await call('view.set',{index:2,shading:'solid-isoparms',mode:'vertex',coordinates:'world',focus:sphere.hash});const cage=await call('spline.inspect',{id:sphere.hash}),id=Object.keys(cage.data.vertices)[0];await call('scene.select',{ids:[source],mode:'vertex',components:[id]});const original=await call('diagnostics.mesh',{id:sphere.hash,geometry:true}),part=page.locator('#frame-gizmo [data-part="move0"]'),box=await part.boundingBox();if(!box)throw Error('Missing Move X gizmo');const x=box.x+box.width*.6,y=box.y+box.height*.5;await page.mouse.move(x,y);await page.mouse.down();await page.mouse.move(x+35,y,{steps:4});
  for(const name of ['scene.share','scene.export','scene.update']){const code=await page.evaluate(([name,args])=>frameAI.call(name,args).then(()=>null,e=>e.code),[name,name==='scene.update'?{id:sphere.hash,name:'Blocked'}:{}]);check(name+' remains BUSY during drag',code==='BUSY');}const started=Date.now();let changed=false,mid;while(Date.now()-started<15000){mid=await call('diagnostics.mesh',{id:sphere.hash,geometry:true});if(mid.positionsSHA256!==original.positionsSHA256){changed=true;break;}await page.waitForTimeout(30);}check('spline patch GPU surface rebuilds before pointer release',changed,{elapsedMs:Date.now()-started,triangles:mid?.triangles});await page.mouse.up();await call('scene.inspect');await call('edit.history',{action:'undo'});const undo=await call('diagnostics.mesh',{id:sphere.hash,geometry:true});check('live patch gesture is one exact Undo',undo.positionsSHA256===original.positionsSHA256&&undo.indicesSHA256===original.indicesSHA256);
  await page.context().grantPermissions(['clipboard-read','clipboard-write']);await page.getByRole('button',{name:'Share scene',exact:true}).click();await page.locator('#shareNotice').waitFor({state:'visible'});const url=await page.evaluate(()=>navigator.clipboard.readText());check('Share button copies packed HASH URL',url.startsWith('https://mozg4d.github.io/frame/#scene=v1.'));const appURL=page.url().split('#')[0],gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message,uncaptured:__viewGPU}));check('live UI WebGPU validation',!gpu.validation&&!gpu.uncaptured.length,gpu);await page.goto('about:blank');await page.goto(appURL+'#'+url.split('#')[1]);await page.waitForFunction(()=>document.querySelector('#frame-engine-canvas')?.dataset.ready==='true',{},{timeout:60000});check('startup reads scene from URL fragment',(await call('scene.inspect')).objects.some(n=>n.hash===sphere.hash));
  await page.evaluate(()=>{window.__viewGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__viewGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});checks.push(...await heavyLiveChecks(page));const gpu2=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message,uncaptured:__viewGPU}));check('heavy live WebGPU validation',!gpu2.validation&&!gpu2.uncaptured.length,gpu2);return {pass:true,checks};
 }catch(e){if(e.checks)checks.push(...e.checks);await page.mouse.up().catch(()=>{});return {pass:false,checks,error:e.stack};}
}

export const cameraLinesBrowserStages = [
  {id: "perspectiveClippingBrowser", run: perspectiveClippingBrowserChecks},
  {id: "splinePaletteBrowser", run: splinePaletteBrowserChecks},
  {id: "splineDepthBrowser", run: splineDepthBrowserChecks, isolated: true},
  {id: "twoSidedSurface", run: twoSidedSurfaceChecks},
  {id: "plainPolygonLinesBrowser", run: plainPolygonLinesBrowserChecks},
  {id: "cameraView", run: cameraViewChecks},
  {id: "cameraAntialias", run: cameraAntialiasChecks},
  {id: "cameraPathTracer", run: cameraPathTracerChecks},
  {id: "cameraBVHWorker", run: cameraBVHWorkerChecks, isolated: true},
  {id: "cameraHashBrowser", run: cameraHashBrowserChecks},
  {id: "recentCameraLinesBrowser", run: recentCameraLinesBrowserChecks, script: true, isolated: true},
  {id: "shaderCompileStatus", run: shaderCompileStatusChecks, isolated: true},
  {id: "lightingFeedback", run: lightingFeedbackChecks},
  {id: "viewLive", run: viewLiveChecks, isolated: true},
];

export const cameraLinesBrowserChecks = (options = {}) => runBrowserSuite("camera-lines-browser", cameraLinesBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("camera-lines-browser", cameraLinesBrowserStages, {cli: true, reportFile: "camera-lines-browser.json"}));
}
