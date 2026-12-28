import {isMainModule, runCPUSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript, pluginEnabled} from "./test-policy.mjs";
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import assert from "node:assert/strict";
import vm from "node:vm";
import {readFile, writeFile, mkdir} from "node:fs/promises";
import {createHash} from "node:crypto";
import {fileURLToPath} from "node:url";
import {extractBetween, extractFunction, replaceCode, hasCode, extractValue, findCode, countCode, extractEntry, extractStatement} from "./source-extract.mjs";
import {performance as _imp1_performance} from "node:perf_hooks";
import {physicalPixelNeighborhoods, DIAGNOSTIC_PIXEL_LIMIT, readDiagnosticPixels} from "./view-suite.js";
import {resolve} from "node:path";

// --- perspective-clipping.mjs ---
const {perspectiveClippingChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Execute the shipped clipping and camera consumers, not a separate scene model.






const extract=(html,name,next)=>extractBetween(html,'function '+name+'(','function '+next+'(');
function fixture(html,{view=0,mesh=true,min=[-1,-1,-1],max=[1,1,1],scale=1,center=[0,0,0],offset=[0,0,0],moving=false}={}){
 const e={frameNavigation:null,navigationScene:null,navigationRevision:0,single:false,flushReplicaPublication:()=>false,frameReadHierarchy:read=>read(),renderClipCache:null,poseEpoch:0,scene:{meshes:mesh?[{}]:[],boundsMin:min,boundsMax:max,center,scale},nodes:[],splineDisplays:new Map(),viewIndex:view,yaw:0,pitch:0,cameraRoll:0,orbitOffset:offset,panX:0,panY:0,zoom:1,frameViewKind:i=>i>=4?0:i,
  pluginViewport:n=>n.visible,pluginShown:n=>n.visible,pluginBounds:(hash,n)=>n.box,splineShown:d=>d.visible,splineBounds:hash=>e.splineDisplays.get(hash).box,replicaDisplay:m=>m.display,objectWorld:()=>null,FM:{mul:(a,b)=>b},transformedBox:(b,m)=>({min:b.min.map((v,i)=>v+(m?.[i]||0)),max:b.max.map((v,i)=>v+(m?.[i]||0))}),movingMeshes:()=>moving?new Set([{}]):null,
  renderer:{boxSelection:null},elementMode:'object',shadingMode:'solid',elementIds:{object:0},shadingIds:{solid:0},inverseView:p=>p,cameraFocal:()=>1,canvas:{clientWidth:100,getBoundingClientRect:()=>({left:0,top:0,width:100,height:100})}};
 vm.createContext(e);vm.runInContext(extractBetween(html,'let renderMaterialCache=null,','function appearanceId(')+'\n'+extract(html,'rotatePoint','projectOrbitPoint')+'\n'+extract(html,'clippingPlanes','cameraFrame')+'\n'+extract(html,'cameraRay','normalizedBox')+'\n'+extract(html,'cameraUniform','orthoGridData'),e);return e;
}
const pair=e=>Array.from(e.clippingPlanes()),close=(a,b)=>assert.ok(Math.abs(a-b)<=Math.max(1,Math.abs(b))*1e-12,`${a} != ${b}`);
async function perspectiveClippingChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');const checks=[],timings=[];
 const test=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(error){checks.push({name,pass:false,error:error.stack});}};
 test('Perspective far includes grid and scene bbox depth plus 1% safety pad; intersecting bbox uses near = far / 10000',()=>{const e=fixture(html),[near,far]=pair(e);close(far,1023.2);assert.equal(near,far/10000);});
 test('Original 0.02 mm detail survives at 0.05 mm with full guide far coverage',()=>{const e=fixture(html,{min:[-.01,-.01,0],max:[.01,.01,0],offset:[0,0,3.15]}),p=pair(e);assert.ok(p[0]>0&&p[0]<.05);assert.ok(p[1]>1000);close(p[0],.0495);assert.equal(e.cameraUniform(100,100)[24],Math.fround(p[0]));assert.deepEqual(Array.from(e.cameraRay(50,50).clip),p);});
 test('Original crossing-camera close-detail fixture retains its published scene-only near',()=>{const e=fixture(html,{min:[-.01,-.01,-.01],max:[.01,.01,.01],offset:[0,0,3.199]}),p=pair(e);assert.ok(p[0]<.001);assert.ok(p[1]>1000);close(p[0],.0112/10000);});
 test('Negative control rejects an unconditional guide-driven far/10000 near floor',()=>{const broken=replaceCode(html,'Math.min(Math.max(back/10000,front-padding),sceneNear)','Math.max(back/10000,front-padding)');const options={min:[-.01,-.01,0],max:[.01,.01,0],offset:[0,0,3.15]};assert.ok(pair(fixture(html,options))[0]<.05);assert.ok(pair(fixture(broken,options))[0]>.05);});
 test('Close scene-only caps include real spline, copy and plugin bounds without mesh placeholders',()=>{for(const kind of ['spline','copy','plugin']){const e=fixture(html,{mesh:false,min:[-1e6,-1e6,-1e6],max:[1e6,1e6,1e6],offset:[0,0,3.15]}),box={min:[-.01,-.01,0],max:[.01,.01,0]};if(kind==='spline')e.splineDisplays.set('s',{hash:'s',visible:true,box});if(kind==='copy')e.scene.curveReplicas=[{hashId:'copy',frameVisible:true,replicaMatrix:[0,0,0],display:box}];if(kind==='plugin')e.nodes.push({nativeHash:'p',visible:true,box});const p=pair(e);assert.ok(p[0]<.05&&p[1]>1000);close(p[0],.0495);}});
 test('Inside-scene and behind-scene cameras retain concrete previously visible depth witnesses',()=>{const crossing=fixture(html,{min:[-.01,-.01,-.01],max:[.01,.01,.01],offset:[0,0,3.199]}),inside=pair(crossing),targetDepth=3.2-crossing.rotatePoint([0,0,0])[2]-crossing.orbitOffset[2];assert.ok(targetDepth>.0112/10000&&inside[0]<targetDepth&&targetDepth<inside[1]);const behind=fixture(html,{min:[-1,-1,-100],max:[1,1,-90]}),p=pair(behind),guideDepth=3.2-behind.rotatePoint([0,0,1000])[2];assert.ok(3.2-behind.rotatePoint([0,0,-90])[2]<0);assert.ok(guideDepth>p[0]&&guideDepth<p[1]);});
 test('No actual geometry does not cap near using an empty-scene placeholder',()=>{const e=fixture(html,{mesh:false,min:[-.01,-.01,0],max:[.01,.01,0],offset:[0,0,3.15]}),p=pair(e);assert.equal(p[0],p[1]/10000);assert.ok(p[0]>.05);});
 test('A hidden close spline or copy cannot lower the real scene near cap',()=>{const e=fixture(html,{offset:[0,0,-5000]}),before=pair(e),box={min:[0,0,-5003.19],max:[0,0,-5003.19]};e.splineDisplays.set('s',{hash:'s',visible:false,box});e.scene.curveReplicas=[{frameVisible:false,display:box}];assert.deepEqual(pair(e),before);});
 test('Independent depth oracle preserves every previously admitted scene interval across 224 camera and scale cases',()=>{const depths=(e,lo,hi)=>{const out=[];for(let mask=0;mask<8;mask++){const p=lo.map((v,i)=>(((mask>>i)&1?hi[i]:v)-e.scene.center[i])*e.scene.scale),z=-Math.cos(e.pitch)*Math.sin(e.yaw)*p[0]+Math.sin(e.pitch)*p[1]-Math.cos(e.pitch)*Math.cos(e.yaw)*p[2];out.push(3.2-z-e.orbitOffset[2]);}return out;},range=d=>{const front=Math.min(...d),back=Math.max(.001,...d),pad=Math.max(.0001,(back-Math.min(0,front))*.01);return {front,far:back+pad,near:Math.max((back+pad)/10000,front-pad)};};let count=0;for(const scale of [1e-6,.01,1,1e3])for(const yaw of [0,.73])for(const pitch of [-Math.PI/2,-.42,0,Math.PI/2])for(const eye of [-5000,-.001,.001,.05,3.2,5000,5e7]){const e=fixture(html,{min:[-.01,-.01,-.01],max:[.01,.01,.01],scale,offset:[10,-20,3.2-eye]});e.yaw=yaw;e.pitch=pitch;e.cameraRoll=1.2;const sr=range(depths(e,e.scene.boundsMin,e.scene.boundsMax)),fr=range(depths(e,[-1000,-.01,-1000],[1000,1000,1000])),p=pair(e),publishedNear=sr.far/10000;assert.ok(p[0]>=publishedNear-1e-12*Math.max(1,publishedNear),'Actual scene far/near must remain 10000 or better');close(p[1],fr.far);close(p[0],Math.min(fr.near,sr.near));assert.ok(p[1]>=sr.far-1e-10*Math.max(1,sr.far));if(p[0]>publishedNear)assert.ok(p[0]<sr.front,`Near ${p[0]} advanced through scene front ${sr.front}`);const sceneBack=Math.max(...depths(e,e.scene.boundsMin,e.scene.boundsMax)),first=Math.max(sr.front,publishedNear);if(sceneBack>first){const witness=first+(sceneBack-first)*.001;assert.ok(witness>p[0]&&witness<p[1],`Previously visible depth ${witness} was clipped`);}assert.ok(p.every(Number.isFinite)&&p[0]>0&&p[0]<p[1]);count++;}assert.equal(count,224);});
 test('A nearby thin slab with a far scene companion retains its previously visible front',()=>{for(const front of [.0002,.05,.1,1]){const e=fixture(html,{min:[-.01,-.01,front-3.2],max:[.01,.01,1000-3.2]}),p=pair(e),publishedNear=1010/10000;if(front>publishedNear)assert.ok(p[0]<front);assert.ok(p[0]<=publishedNear||p[0]<front);assert.ok(p[1]>1000);}});
 test('Near remains continuous across both sides of the close-scene cap switch',()=>{
  // For this original planar fixture: sceneNear=.99*d and fullFar=d+1020.
  // Therefore the actual switch is .99*d=(d+1020)/10000, d=1020/9899.
  const boundary=1020/9899,epsilon=1e-6,rows=[];
  for(const step of [-100,-10,-1,0,1,10,100]){
   const distance=boundary+step*epsilon,e=fixture(html,{min:[-.01,-.01,0],max:[.01,.01,0],offset:[0,0,3.2-distance]}),p=pair(e),floor=p[1]/10000,sceneCap=.99*distance;
   assert.ok(p[0]>0&&p[0]<distance);assert.ok(p[1]>1000);close(p[1],1020+distance);close(p[0],Math.min(floor,sceneCap));
   if(step<0){assert.ok(sceneCap<floor&&p[0]<floor);close(p[0],sceneCap);}
   if(step>0){assert.ok(sceneCap>floor);assert.equal(p[0],floor);}
   rows.push({distance,near:p[0],side:Math.sign(step)});
  }
  assert.ok(rows.some(r=>r.side<0)&&rows.some(r=>r.side>0));
  for(let i=1;i<rows.length;i++){const delta=rows[i].distance-rows[i-1].distance;assert.ok(rows[i].near>=rows[i-1].near);assert.ok(rows[i].near-rows[i-1].near<=delta+1e-12);}
  const left=rows[2],right=rows[4];assert.ok(right.near-left.near<2*epsilon);
 });
 test('Camera roll, yaw and pitch contain all eight bbox corners',()=>{const e=fixture(html,{min:[-4,-2,-7],max:[1,3,2],scale:.3,center:[-1,.5,-2],offset:[3,-4,1]});e.yaw=.73;e.pitch=-.42;e.cameraRoll=1.2;const depths=[];for(let x=0;x<2;x++)for(let y=0;y<2;y++)for(let z=0;z<2;z++){const p=[x?1000:-1000,y?1000:-2,z?1000:-1000].map((v,i)=>(v-e.scene.center[i])*e.scene.scale);depths.push(3.2-e.rotatePoint(p)[2]-1);}const expected=Math.max(.001,...depths)+Math.max(.0001,(Math.max(.001,...depths)-Math.min(0,...depths))*.01),p=pair(e);close(p[1],expected);assert.equal(p[0],p[1]/10000);assert.ok(depths.every(d=>d<=0||d<p[1]));});
 test('Empty and tiny scenes retain every actual grid and axis vertex beyond the old mesh-only far plane',()=>{const guideSource=extractBetween(html,'function frameViewportGuides(){','let activeView=0,'),guides=new Function('const frameViewportGridScale=22/29;'+guideSource+';return frameViewportGuides();')();for(const mesh of [false,true])for(const [yaw,pitch] of [[0,0],[-Math.PI/4,Math.PI/6],[.73,-.42]]){const e=fixture(html,{mesh,min:[-.01,-.01,-.01],max:[.01,.01,.01],offset:[0,0,-2]});e.yaw=yaw;e.pitch=pitch;const [near,far]=pair(e);assert.equal(near,far/10000);let beyondOld=0;for(let i=0;i<guides.length;i+=6){const depth=3.2-e.rotatePoint(Array.from(guides.slice(i,i+3)))[2]-e.orbitOffset[2];if(depth>near){assert.ok(depth<far,`Guide vertex depth ${depth} must be inside ${far}`);if(depth>10)beyondOld++;}}assert.ok(beyondOld>0);}});
 test('The actual guide buffer bounds include the positive Y axis, not only the flat grid',()=>{const source=extractBetween(html,'function frameViewportGuides(){','let activeView=0,'),data=new Function('const frameViewportGridScale=22/29;'+source+';return frameViewportGuides();')(),lo=[Infinity,Infinity,Infinity],hi=[-Infinity,-Infinity,-Infinity];for(let i=0;i<data.length;i+=6)for(let k=0;k<3;k++){assert.ok(Number.isFinite(data[i+k]));lo[k]=Math.min(lo[k],data[i+k]);hi[k]=Math.max(hi[k],data[i+k]);}assert.deepEqual(lo,[-1000,0,-1000]);assert.deepEqual(hi,[1000,1000,1000]);});
 test('Axis-dominant viewpoints retain the full positive Y axis beyond grid-only far',()=>{const gridOnly=replaceCode(html,'include({min:[-1000,0,-1000],max:[1000,1000,1000]});','include({min:[-1000,0,-1000],max:[1000,0,1000]});');for(const mesh of [false,true])for(const view of [0,7])for(const distance of [0,5000]){const options={mesh,view,offset:[0,0,-distance]},e=fixture(html,options),bad=fixture(gridOnly,options);e.pitch=bad.pitch=-Math.PI/2;const [near,far]=pair(e),endpoint=3.2-e.rotatePoint([0,1000,0])[2]+distance;assert.ok(endpoint>near&&endpoint<far);assert.ok(endpoint>pair(bad)[1]);}});
 test('Axis-nearest viewpoint prevents adaptive near from removing the positive Y endpoint',()=>{const gridOnly=replaceCode(html,'include({min:[-1000,0,-1000],max:[1000,1000,1000]});','include({min:[-1000,0,-1000],max:[1000,0,1000]});'),e=fixture(html,{offset:[0,0,-5000]}),bad=fixture(gridOnly,{offset:[0,0,-5000]});e.pitch=bad.pitch=Math.PI/2;const endpoint=3.2-e.rotatePoint([0,1000,0])[2]+5000;assert.ok(pair(e)[0]<endpoint&&endpoint<pair(e)[1]);assert.ok(pair(bad)[0]>endpoint);});
 test('Finite guide bounds survive scale, scene center, roll and camera-side boundaries',()=>{const source=extractBetween(html,'function frameViewportGuides(){','let activeView=0,'),data=new Function('const frameViewportGridScale=22/29;'+source+';return frameViewportGuides();')();for(const scale of [1e-6,.3,1,1e6])for(const center of [[0,0,0],[2000,-4000,6000],[1e9,-1e9,1e9]])for(const pitch of [-Math.PI/2,-.42,0,.65,Math.PI/2])for(const view of [0,7]){const e=fixture(html,{mesh:false,scale,center,view,offset:[100,-200,-5000]});e.pitch=pitch;e.yaw=.73;e.cameraRoll=1.2;const p=pair(e),u=e.cameraUniform(100,100);assert.ok(p.every(Number.isFinite)&&p[0]>0&&p[1]>p[0]);assert.ok(Number.isFinite(u[24])&&Number.isFinite(u[25])&&u[24]>0&&u[25]>u[24]);for(let i=0;i<data.length;i+=6){const point=Array.from(data.slice(i,i+3),(v,k)=>(v-center[k])*scale),depth=3.2-e.rotatePoint(point)[2]+5000;assert.ok(depth<=0||depth<p[1]);}}});
 test('Dolly away dynamically extends far and safely advances near; returning restores the initial planes',()=>{for(const mesh of [false,true]){const e=fixture(html,{mesh,min:[-.01,-.01,-.01],max:[.01,.01,.01]}),initial=pair(e);for(const distance of [5000,50000,5e7]){e.orbitOffset[2]=-distance;const [near,far]=pair(e),nearest=distance+3.2-1000,farthest=distance+3.2+1000,pad=farthest*.01;close(far,farthest+pad);close(near,nearest-pad);assert.ok(far>initial[1]&&near>far/10000&&near<nearest&&far>farthest);assert.deepEqual(Array.from(e.cameraRay(50,50).clip),[near,far]);}e.orbitOffset[2]=0;assert.deepEqual(pair(e),initial);}});
 test('Expanding and shrinking the live scene bbox updates far and safe near without cached geometry',()=>{const e=fixture(html,{offset:[0,0,-5000]}),initial=pair(e);e.scene.boundsMax[2]=100000;let p=pair(e);assert.ok(p[1]>initial[1]);assert.ok(p[0]<4003.2);assert.equal(p[0],Math.max(p[1]/10000,4003.2-105003.2*.01));e.scene.boundsMin[2]=-100000;p=pair(e);assert.equal(p[0],p[1]/10000);e.scene.boundsMin=[-1,-1,-1];e.scene.boundsMax=[1,1,1];assert.deepEqual(pair(e),initial);});
 test('Camera inside or crossing the grid bbox uses the ratio unless real scene geometry requires a smaller near',()=>{for(const eyeDepth of [-1000,-1,0,1,999,1000,1001]){const e=fixture(html,{offset:[0,0,3.2-eyeDepth]}),p=pair(e);assert.ok(p[0]>0&&p[0]<=p[1]/10000);if(eyeDepth>=999)assert.equal(p[0],p[1]/10000);}const e=fixture(html,{offset:[0,0,-5000]});e.scene.boundsMin=[-1,-1,-6000];assert.ok(pair(e)[0]<=pair(e)[1]/10000);});
 test('Near is continuous when navigation switches between the fallback and safe bbox boundary',()=>{const boundary=1000*(1.010101/0.989899),epsilon=1e-5,values=[boundary-epsilon,boundary,boundary+epsilon].map(depth=>pair(fixture(html,{offset:[0,0,3.2-depth]})));for(let i=1;i<values.length;i++)assert.ok(Math.abs(values[i][0]-values[i-1][0])<2*epsilon);assert.ok(values[0][0]===values[0][1]/10000);assert.ok(values[2][0]>values[2][1]/10000);});
 test('Safe adaptive near contains all eight rotated scene/grid corners across camera navigation',()=>{for(const yaw of [0,.73,Math.PI/2])for(const pitch of [-.42,0,.65])for(const distance of [0,2500,10000]){const e=fixture(html,{min:[-2000,-200,-1500],max:[2500,1300,3500],scale:.3,center:[100,-50,200],offset:[0,0,-distance]});e.yaw=yaw;e.pitch=pitch;const depths=[];for(let mask=0;mask<8;mask++){const p=[-2000,-200,-1500].map((v,i)=>(((mask>>i)&1?[2500,1300,3500][i]:v)-e.scene.center[i])*e.scene.scale);depths.push(3.2-e.rotatePoint(p)[2]+distance);}const [near,far]=pair(e),front=Math.min(...depths),back=Math.max(.001,...depths),padding=Math.max(.0001,(back-Math.min(0,front))*.01);close(far,back+padding);close(near,Math.max(far/10000,front-padding));assert.ok(near>0&&near<far);assert.ok(depths.every(depth=>depth<=far));if(front>near)assert.ok(depths.every(depth=>depth>near));}});
 test('Safe near improves distant depth precision without requiring a smaller fallback ratio',()=>{const e=fixture(html,{offset:[0,0,-50000]}),[near,far]=pair(e),baseline=far/10000,z=50000,delta=1/(2**24-1),worldStep=n=>delta*z*z*(far-n)/(far*n);assert.ok(worldStep(near)<worldStep(baseline)/1000);});
 test('Negative control detects permanently fixed near=far/10000 outside the scene/grid bbox',()=>{const old=replaceCode(html,'Math.max(back/10000,front-padding)','back/10000');const options={offset:[0,0,-5000]};assert.ok(pair(fixture(html,options))[0]>pair(fixture(old,options))[0]*1000);});
 test('Perspective moving edits do not quantize far to a power of two',()=>{assert.deepEqual(pair(fixture(html,{moving:true})),pair(fixture(html)));});
 test('Additional Perspective windows use the same bounds contract',()=>assert.deepEqual(pair(fixture(html,{view:7})),pair(fixture(html))));
 test('Pure spline uses its actual bounds, not the empty mesh placeholder',()=>{const e=fixture(html,{mesh:false,min:[-1e6,-1e6,-1e6],max:[1e6,1e6,1e6]});e.splineDisplays.set('s',{hash:'s',visible:true,box:{min:[-1,-1,-1],max:[1,1,1]}});close(pair(e)[1],1023.2);});
 test('Visible spline copies include their transformed bounds, without consumed source',()=>{const e=fixture(html,{mesh:false});e.scene.curveReplicas=[{hashId:'copy',frameVisible:true,replicaMatrix:[0,0,3000],display:{min:[-1,-1,-1],max:[1,1,1]}}];close(pair(e)[1],3004.2+(3004.2+996.8)*.01);});
 test('Plugin viewport bounds include remote real scene geometry',()=>{const e=fixture(html);e.nodes.push({nativeHash:'p',visible:true,box:{min:[-1,-1,2999],max:[1,1,3001]}});close(pair(e)[1],3004.2+(3004.2+996.8)*.01);});
 test('Hidden spline and replica displays do not extend the range',()=>{const e=fixture(html);e.splineDisplays.set('s',{hash:'s',visible:false,box:{min:[-1,-1,1e9],max:[1,1,1e9]}});e.scene.curveReplicas=[{frameVisible:false,display:{min:[-1,-1,1e9],max:[1,1,1e9]}}];close(pair(e)[1],1023.2);});
 test('Empty, planar, point and behind-camera scenes retain finite ordered positive perspective planes',()=>{for(const options of [{mesh:false},{min:[0,0,0],max:[0,0,0]},{min:[-1,-1,0],max:[1,1,0]},{min:[-1,-1,-100],max:[1,1,-90]}]){const p=pair(fixture(html,options));assert.ok(p.every(Number.isFinite)&&p[0]>0&&p[1]>p[0]);assert.ok(p[0]<=p[1]/10000);}});
 test('No-scene startup fallback is still finite and has the exact ratio',()=>{const e=fixture(html);e.scene=null;assert.deepEqual(pair(e),[.0004,4]);});
 test('GPU camera uniforms receive the recomputed planes after camera and bbox changes',()=>{const e=fixture(html);for(const [offset,maxZ] of [[0,1],[-5000,1],[-5000,100000],[-50000,2000],[0,1]]){e.orbitOffset[2]=offset;e.scene.boundsMax[2]=maxZ;const expected=pair(e),uniform=e.cameraUniform(100,100);assert.equal(uniform[24],Math.fround(expected[0]));assert.equal(uniform[25],Math.fround(expected[1]));assert.deepEqual(Array.from(e.cameraRay(50,50).clip),expected);}});
 test('Perspective picking receives the same near and far as the raster camera',()=>{const e=fixture(html);assert.deepEqual(Array.from(e.cameraRay(50,50).clip),pair(e));});
 test('Orthographic guide bounds and movement quantization are unchanged',()=>{for(const view of [1,2,3]){const e=fixture(html,{view}),oldMin=[-1000,-1,-1000],oldMax=[1000,1000,1000];let front=0,back=.001;for(let mask=0;mask<8;mask++){const p=oldMin.map((v,i)=>(mask>>i&1)?oldMax[i]:v),depth=3.2-e.rotatePoint(p)[2];front=Math.min(front,depth);back=Math.max(back,depth);}const pad=Math.max(.0001,(back-front)*.01);close(pair(e)[0],front-pad);close(pair(e)[1],back+pad);const moving=pair(fixture(html,{view,moving:true}));close(moving[0],-(2**Math.ceil(Math.log2(-(front-pad)))));close(moving[1],2**Math.ceil(Math.log2(back+pad)));}});
 test('Negative control catches omission of grid bounds from Perspective',()=>{const old=replaceCode(html,'include({min:[-1000,0,-1000],max:[1000,1000,1000]});','if(orthographic)include({min:[-1000,0,-1000],max:[1000,1000,1000]});');for(const mesh of [false,true]){const options={mesh,min:[-.01,-.01,-.01],max:[.01,.01,.01]};assert.ok(pair(fixture(old,options))[1]<4);assert.ok(pair(fixture(html,options))[1]>1000);}});
 test('Negative control catches moving-edit far quantization',()=>{const old=replaceCode(html,'if(orthographic&&movingMeshes())','if(movingMeshes())');assert.notDeepEqual(pair(fixture(old,{moving:true})),pair(fixture(html)));});
 test('One rendered camera collects 10000 displayed cage bounds once across its raster, picking and helper consumers',()=>{const e=fixture(html),box={min:[-1,-1,-1],max:[1,1,1]};for(let i=0;i<10000;i++)e.splineDisplays.set('s'+i,{hash:'s'+i,visible:true,box});let visited=0;const shown=e.splineShown;e.splineShown=d=>{visited++;return shown(d);};const expected=pair(e);visited=0;e.renderClipCache=new Map();for(let i=0;i<6;i++){assert.deepEqual(pair(e),expected);assert.deepEqual(Array.from(e.cameraRay(50,50).clip),expected);assert.equal(e.cameraUniform(100,100)[25],Math.fround(expected[1]));}assert.equal(visited,10000);e.yaw=.73;const rotated=pair(e);assert.equal(visited,20000);assert.notDeepEqual(rotated,expected);e.viewIndex=1;pair(e);assert.equal(visited,30000);e.poseEpoch++;box.max[2]=100000;pair(e);assert.equal(visited,40000);e.renderClipCache=null;const uncached=pair(e);assert.equal(visited,50000);assert.equal(e.cameraUniform(100,100)[25],Math.fround(uncached[1]));});
 test('A failed render releases its clipping cache before subsequent bounds edits',()=>{const e=fixture(html);vm.runInContext(extract(html,'renderFrame','renderFrameNow'),e);const before=pair(e);e.renderFrameNow=()=>{assert.deepEqual(pair(e),before);throw Error('interrupted render');};assert.throws(()=>e.renderFrame(),/interrupted render/);assert.equal(e.renderClipCache,null);e.scene.boundsMax[2]=100000;assert.notDeepEqual(pair(e),before);});
 test('Clipping performs bounded CPU metadata work even for 100M triangles',()=>{const e=fixture(html);e.scene.triangleCount=100548288;e.scene.meshes=[{get positions(){throw Error('Must not read geometry');},get indices(){throw Error('Must not read geometry');}}];for(let i=0;i<100;i++)e.clippingPlanes();const t=performance.now();for(let i=0;i<10000;i++)e.clippingPlanes();const ms=performance.now()-t;timings.push({name:'10000 bbox clipping evaluations with 100M-triangle metadata',ms,budgetMs:1500});assert.ok(ms<1500,`${ms} ms`);});
 return {pass:checks.every(c=>c.pass),checks,timings};
}
  return {perspectiveClippingChecks};
})();
export {perspectiveClippingChecks};

// --- camera-animation-navigation.mjs ---
const {cameraAnimationNavigationChecks} = await (async (performance) => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Execute shipped navigation ownership, gestures and asynchronous continuation without a GPU.
  const FrameWasmCore=await loadActualBrowserFrameWasmCore();






function take(html,a,b){return extractBetween(html,a,b);}
function fn(html,name){return extractFunction(html,name);}
function fixture(html){
 const handlers={canvas:{},document:{},window:{}},on=(scope,type,handler)=>(handlers[scope][type]??=[]).push(handler),capture=new Set(),actions=[],camera={id:'camera',nativeHash:'cam',type:'render',enabled:true},channels=new Map(),parents=new Map();
 const canvas={style:{},dataset:{},clientHeight:600,clientWidth:800,addEventListener:(t,h)=>on('canvas',t,h),getBoundingClientRect:()=>({left:0,top:0,width:800,height:600}),setPointerCapture:id=>capture.add(id),hasPointerCapture:id=>capture.has(id),releasePointerCapture:id=>{capture.delete(id);actions.push(['release',id]);},focus:()=>{}};
 Object.defineProperty(camera,'parent',{get:()=>parents.get('cam')});
 const e={cameraDrivers:null,frameNavigation:null,navigationScene:null,console,performance,Map,Set,Math,Promise,clearTimeout:()=>{},setTimeout:()=>1,Float64Array,nodes:[camera],camera,channels,parents,actions,capture,canvas,viewIndex:0,scene:{center:[0,0,0],scale:1},renderer:{},yaw:0,pitch:0,zoom:1,panX:0,panY:0,orbitOffset:[0,0,0],orbitPivot:[0,0,0],orbitDepth:3.2,orbitGeneration:0,cameraViewKey:'authoritative',heldPointers:new Set(),framePointerLock:null,frameEngineViewGesture:null,selectionBusy:false,boxDrag:null,gizmoSession:null,coreNumeric:null,editDrag:null,editFinishing:false,nativeIOBusy:false,elementMode:'object',selectionScope:'objects',selectedMeshes:[],selectionArea:'viewport',single:true,poseConstraints:new Map(),cameraNavigationRevisions:new Map(),playing:false,FRAME_TRANSFORM_FIELDS:['position','rotation','scale'],FrameMorph:{sceneChannels:()=>channels},FramePlugins:{dispatch:()=>false},FrameWasmCore,FrameViewWindows:{frame:queueMicrotask,onDocument:(t,h)=>on('document',t,h),onWindow:(t,h)=>on('window',t,h),detached:()=>false},nativeValue:(h,f)=>f==='type'?[2]:null,transformParent:h=>parents.get(h),frameViewKind:i=>i>=4?0:i,frameViewVisible:()=>true,frameSelectionOperation:()=> 'replace',rotatePoint:p=>p.slice(),inverseView:p=>p.slice(),projectOrbitPoint:p=>p.slice(),cameraFocal:()=>2.4,fallbackZoomPoint:()=>[0,0,0],pickWorldPoint:async()=>[0,0,0],deferHoverMaps:()=>{},draw:()=>{actions.push(['draw']);},frameEdgePointer:()=>actions.push(['edge']),frameUnlockPointer:()=>{actions.push(['unlock']);e.framePointerLock=null;},captureCamera:()=>[e.yaw,e.pitch,e.zoom,e.panX,e.panY,...e.orbitPivot,...e.orbitOffset,e.orbitDepth],restoreCamera:v=>{[e.yaw,e.pitch,e.zoom,e.panX,e.panY]=v;e.orbitOffset=v.slice(8,11);},editError:x=>{throw x;},selectElement:(...a)=>actions.push(['select',...a]),cameraPlacement:()=>({matrix:[]}),objectWorld:()=>[],viewStates:[],FM:{unpack:x=>x,rigid:x=>x,equal:(a,b)=>a.length===b.length&&a.every((v,i)=>v===b[i])},putFrame:()=>actions.push(['write']),syncPoseWorld:()=>{},notifyTransformUI:()=>{},closeMenu:()=>{},activateFrameView:i=>{e.viewIndex=i;return true;},renderViews:()=>actions.push(['layout']),$:()=>({hidden:true}),current:()=>null,document:{hidden:false}};
 e.isPathTracedView=()=>false;
 vm.createContext(e);
 const source=take(html,'function createFrameNodeLookup(','let frameLoadNodeIndex=')+'\nconst node=frameNodeByHash,objectReference=frameNodeByHash;\n'+fn(html,'frameTargetRows')+'\n'+take(html,'let drag=null,navigationMenuSuppressed=false;','function applyOrbit(state)')+'\n'+fn(html,'cameraConfig')+'\n'+fn(html,'cameraNavigationOwned')+'\n'+fn(html,'cancelCameraNavigation')+'\n'+fn(html,'storeCameraNavigation')+'\n'+fn(html,'applyOrbit')+'\n'+fn(html,'zoomAt')+'\n'+take(html,'let pendingWheel=null,wheelBusy=false','// Topological traversal')+'\n'+fn(html,'focusSpline')+'\n'+take(html,"onNavigation('pointerdown',async event=>{","function viewportConnectedDoubleClick(event){");
 // Execute exact production slices; reject an incomplete event-handler extraction.
 assert.ok(hasCode(source,"onNavigation('pointerdown',async event=>{"));
 assert.ok(hasCode(source,"onNavigation('wheel',event=>{"));
 assert.ok(!hasCode(source,'function viewportConnectedDoubleClick('));
 vm.runInContext(source,e);
 for(const [scope,types] of Object.entries({canvas:['pointerdown','pointermove','pointerup','pointercancel','lostpointercapture','wheel'],document:['pointerdown','pointermove','pointerup','pointercancel'],window:['blur','keydown']}))for(const type of types)assert.ok(handlers[scope][type]?.length,scope+':'+type);
 e.state=()=>vm.runInContext('({drag,touchNavigation,touchPointers,cancelledTouchPointers,pendingWheel,wheelBusy,wheelNavigation})',e);e.emit=async(scope,type,values={})=>{const event={pointerId:1,clientX:100,clientY:100,button:0,buttons:1,type,preventDefault(){},stopImmediatePropagation(){},...values};for(const h of handlers[scope][type]||[])await h(event);};
 e.key=(owner=camera,path='position',keys=new Map([[0,{value:[0,0,0],axes:[0]}]]))=>{channels.set(owner.id,new Map([[path,{keys,base:[0,0,0]}]]));};e.add=(id,type='group')=>{const n={id,nativeHash:id,type,params:{},enabled:true,get parent(){return e.parents.get(id)}};e.nodes.push(n);return n;};e.pose=()=>JSON.stringify([e.yaw,e.pitch,e.zoom,e.panX,e.panY,e.orbitOffset,e.orbitPivot,e.orbitDepth]);e.writes=()=>actions.filter(a=>a[0]==='write').length;return e;
}
async function cameraAnimationNavigationChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');const checks=[],test=async(name,run)=>{try{await run();checks.push({name,pass:true});}catch(error){checks.push({name,pass:false,error:error.stack});}};
 for(const path of ['position','rotation','scale'])await test('Paused partial '+path+' track owns the Camera navigation pose',()=>{const e=fixture(html);e.key(e.camera,path);assert.equal(e.cameraNavigationOwned(),true);e.playing=true;assert.equal(e.cameraNavigationOwned(),true);});
 await test('Empty and unrelated numeric/material/PLA tracks do not lock a manual camera',()=>{const e=fixture(html);for(const path of ['position','param:realtime','material:r','pla:0']){e.channels.clear();e.key(e.camera,path,path==='position'?new Map():undefined);assert.equal(e.cameraNavigationOwned(),false,path);}});
 await test('Animated effective parent, grandparent and Target dependencies own navigation',()=>{for(const target of [false,true]){const e=fixture(html),p=e.add('parent'),g=e.add('grandparent');if(target){p.type='target';p.params.object='cam';}else e.parents.set('cam',p.nativeHash);e.parents.set(p.nativeHash,g.nativeHash);e.key(g,'rotation');assert.equal(e.cameraNavigationOwned(),true);}});
 await test('Static targets and unrelated animation remain navigable; cycles terminate',()=>{const e=fixture(html),p=e.add('target','target'),other=e.add('other');p.params.object='cam';e.parents.set('target','cam');e.key(other);assert.equal(e.cameraNavigationOwned(),false);});
 await test('Enabled Camera transitions, deletion and track Undo/Redo update ownership immediately',()=>{const e=fixture(html);e.key();assert.ok(e.cameraNavigationOwned());e.camera.enabled=false;assert.equal(e.cameraNavigationOwned(),false);e.camera.enabled=true;const track=e.channels.get('camera');e.channels.delete('camera');assert.equal(e.cameraNavigationOwned(),false);e.channels.set('camera',track);assert.ok(e.cameraNavigationOwned());e.nodes=[];assert.equal(e.cameraNavigationOwned(),false);});
 await test('Other orthographic and additional Perspective instances remain independent',()=>{const e=fixture(html);e.key();for(const i of [1,2,3,4,5])assert.equal(e.cameraNavigationOwned(i),false);e.nodes=[];assert.equal(e.cameraNavigationOwned(0),false);});
 for(const button of [0,1,2])await test('Animated camera rejects pointer navigation button '+button+' before mutation/readback/write',async()=>{const e=fixture(html);e.key();let picks=0;e.pickWorldPoint=async()=>{picks++;return [0,0,0];};const before=e.pose();await e.emit('canvas','pointerdown',{button});await e.emit('canvas','pointermove',{button,clientX:190,clientY:160});await e.emit('canvas','pointerup',{button,clientX:190,clientY:160});assert.equal(e.pose(),before);assert.equal(picks,0);assert.equal(e.writes(),0);assert.equal(e.actions.filter(a=>a[0]==='edge').length,0);});
 await test('Animated camera still accepts ordinary selection taps',async()=>{const e=fixture(html);e.key();await e.emit('canvas','pointerdown');await e.emit('canvas','pointerup');assert.equal(e.actions.filter(a=>a[0]==='select').length,1);assert.equal(e.writes(),0);});
 await test('Wheel and keyboard focus are rejected before picks/bounds/mutation',async()=>{const e=fixture(html);e.key();e.pickWorldPoint=()=>{throw Error('unexpected GPU read');};const before=e.pose();await e.emit('canvas','wheel',{deltaY:100,deltaMode:0});e.focusSpline(null);e.zoomAt([0,0,0],100,100,2);assert.equal(e.pose(),before);assert.equal(e.state().pendingWheel,null);assert.equal(e.writes(),0);});
 for(const button of [0,1,2])await test('Unkeyed manual camera navigation button '+button+' still changes and commits',async()=>{const e=fixture(html),before=e.pose();await e.emit('canvas','pointerdown',{button});await e.emit('canvas','pointermove',{button,clientX:190,clientY:160});await e.emit('canvas','pointerup',{button,clientX:190,clientY:160});assert.notEqual(e.pose(),before);assert.equal(e.writes(),1);});
 await test('Animated camera does not block additional Perspective gesture or commit its matrix',async()=>{const e=fixture(html);e.key();e.viewIndex=4;const before=e.pose();await e.emit('canvas','pointerdown');await e.emit('canvas','pointermove',{clientX:190});await e.emit('canvas','pointerup',{clientX:190});assert.notEqual(e.pose(),before);assert.equal(e.writes(),0);});
 await test('Ownership switch cancels a held pointer, pending lock and middle restore without history',async()=>{const e=fixture(html);await e.emit('canvas','pointerdown',{button:1});e.heldPointers.add(1);e.framePointerLock={element:e.canvas};e.frameEngineViewGesture={camera:[]};e.key();const before=e.pose();await e.emit('canvas','pointermove',{button:1,clientX:250});assert.equal(e.pose(),before);assert.equal(e.state().drag,null);assert.equal(e.capture.size,0);assert.equal(e.heldPointers.size,0);assert.equal(e.framePointerLock,null);assert.equal(e.frameEngineViewGesture,null);assert.equal(e.cameraViewKey,'');await e.emit('canvas','pointerup',{button:1,clientX:250});assert.equal(e.writes(),0);});
 await test('Deferred orbit pick cannot revive cancelled animation-owned drag',async()=>{const e=fixture(html);let finish;e.pickWorldPoint=()=>new Promise(r=>finish=r);const task=e.emit('canvas','pointerdown');e.key();e.cancelCameraNavigation();finish([1,2,3]);await task;assert.equal(e.state().drag,null);assert.equal(e.writes(),0);assert.deepEqual(e.orbitPivot,[0,0,0]);});
 await test('Deferred wheel cannot mutate after ownership starts then ends',async()=>{const e=fixture(html);let finish;e.pickWorldPoint=()=>new Promise(r=>finish=r);await e.emit('canvas','wheel',{deltaY:100,deltaMode:0});const before=e.pose();e.key();e.cancelCameraNavigation();e.channels.clear();finish([0,0,0]);await new Promise(r=>setImmediate(r));assert.equal(e.pose(),before);assert.equal(e.state().wheelBusy,false);assert.equal(e.writes(),0);e.pickWorldPoint=async()=>[0,0,0];await e.emit('canvas','pointerdown',{button:1});await e.emit('canvas','pointermove',{button:1,clientX:250});await e.emit('canvas','pointerup',{button:1,clientX:250});assert.equal(e.writes(),1);});
 const touch=(e,id=1)=>({pointerType:'touch',pointerId:id,target:{closest:s=>s==='.view[data-view]'?{dataset:{view:'0'}}:null}});
 for(const multi of [false,true])await test('Animated camera rejects '+(multi?'pinch/pan':'touch orbit')+' without moving or committing',async()=>{const e=fixture(html);e.key();const before=e.pose();await e.emit('document','pointerdown',touch(e));if(multi)await e.emit('document','pointerdown',{...touch(e,2),clientX:200});await e.emit('document','pointermove',{...touch(e),clientX:300,clientY:200});await e.emit('document','pointerup',touch(e));if(multi)await e.emit('document','pointerup',touch(e,2));assert.equal(e.pose(),before);assert.equal(e.writes(),0);assert.equal(e.capture.size,0);});
 await test('Animated camera retains touch tap selection',async()=>{const e=fixture(html);e.key();await e.emit('document','pointerdown',touch(e));await e.emit('document','pointerup',touch(e));assert.equal(e.actions.filter(a=>a[0]==='select').length,1);});
 await test('Ownership switch releases all touch captures and ignores stale deltas',async()=>{const e=fixture(html);await e.emit('document','pointerdown',touch(e));await e.emit('document','pointerdown',{...touch(e,2),clientX:200});e.heldPointers.add(1).add(2);e.key();const before=e.pose();await e.emit('document','pointermove',{...touch(e),clientX:300});assert.equal(e.pose(),before);assert.equal(e.state().touchNavigation,null);assert.equal(e.state().touchPointers.size,0);assert.equal(e.capture.size,0);assert.equal(e.heldPointers.size,0);assert.equal(e.writes(),0);});
 for(const ending of ['pointercancel','blur','Escape','hidden'])await test('Multi-touch '+ending+' releases all captures and clears state',async()=>{const e=fixture(html);e.key();await e.emit('document','pointerdown',touch(e));await e.emit('document','pointerdown',{...touch(e,2),clientX:200});if(ending==='pointercancel')await e.emit('document','pointercancel',touch(e));else if(ending==='blur')await e.emit('window','blur');else if(ending==='Escape')await e.emit('window','keydown',{key:'Escape'});else{e.document.hidden=true;await e.emit('document','visibilitychange');}assert.equal(e.capture.size,0);assert.equal(e.state().touchPointers.size,0);assert.equal(e.state().touchNavigation,null);assert.equal(e.writes(),0);});
 await test('Blocked pinch remains a no-op after keys disappear between finger releases',async()=>{const e=fixture(html);e.key();const before=e.pose();await e.emit('document','pointerdown',touch(e));await e.emit('document','pointerdown',{...touch(e,2),clientX:200});await e.emit('document','pointerup',touch(e));e.channels.clear();await e.emit('document','pointerup',touch(e,2));assert.equal(e.pose(),before);assert.equal(e.writes(),0);assert.equal(e.capture.size,0);});
 async function contactRebase(source,dropThird=false){const e=fixture(source);e.key();const before=e.pose();await e.emit('document','pointerdown',touch(e));if(dropThird){await e.emit('document','pointerdown',{...touch(e,2),clientX:200});await e.emit('document','pointerdown',{...touch(e,3),clientX:300});}e.channels.clear();if(dropThird)await e.emit('document','pointerup',touch(e,3));else await e.emit('document','pointerdown',{...touch(e,2),clientX:200});await e.emit('document','pointermove',{...touch(e),clientX:50});await e.emit('document','pointerup',{...touch(e),clientX:50});await e.emit('document','pointerup',{...touch(e,2),clientX:200});return {e,before};}
 for(const dropThird of [false,true])await test('Blocked touch latch survives '+(dropThird?'three-to-two rebase':'second-finger admission')+' after keys disappear',async()=>{const {e,before}=await contactRebase(html,dropThird);assert.equal(e.pose(),before);assert.equal(e.writes(),0);assert.equal(e.capture.size,0);assert.equal(e.state().touchPointers.size,0);assert.equal(e.state().cancelledTouchPointers.size,0);});
 for(const dropThird of [false,true])await test('Negative control: old touch latch fails '+(dropThird?'three-to-two rebase':'second-finger admission'),async()=>{const broken=replaceCode(html,'const navigationBlocked=!!touchNavigation?.navigationBlocked||!!cancelledTouchPointers.size||owned,','const navigationBlocked=owned,');const {e,before}=await contactRebase(broken,dropThird);assert.notEqual(e.pose(),before);assert.equal(e.writes(),1);});
 for(const ending of ['pointerup','pointercancel'])await test('New paused ownership at touch '+ending+' invalidates cached manually moved camera',async()=>{const e=fixture(html);await e.emit('document','pointerdown',touch(e));await e.emit('document','pointermove',{...touch(e),clientX:200});assert.notEqual(e.yaw,0);e.key();await e.emit('document',ending,{...touch(e),clientX:200});assert.equal(e.cameraViewKey,'');assert.equal(e.state().touchNavigation,null);assert.equal(e.state().touchPointers.size,0);assert.equal(e.state().cancelledTouchPointers.size,0);assert.equal(e.capture.size,0);assert.equal(e.writes(),0);});
 await test('New paused ownership at touch rebase cancels and invalidates prior manual pose',async()=>{const e=fixture(html);await e.emit('document','pointerdown',touch(e));await e.emit('document','pointermove',{...touch(e),clientX:200});e.key();await e.emit('document','pointerdown',{...touch(e,2),clientX:300});assert.equal(e.cameraViewKey,'');assert.equal(e.state().touchNavigation,null);assert.equal(e.capture.size,0);assert.equal(e.state().cancelledTouchPointers.size,2);await e.emit('document','pointerup',touch(e));await e.emit('document','pointerup',touch(e,2));assert.equal(e.state().cancelledTouchPointers.size,0);assert.equal(e.writes(),0);});
 await test('Ownership-cancelled contacts block added fingers until every contact ends',async()=>{const e=fixture(html);await e.emit('document','pointerdown',touch(e));e.key();e.cancelCameraNavigation();e.channels.clear();assert.equal(e.capture.size,0);const before=e.pose();await e.emit('document','pointerdown',{...touch(e,2),clientX:200});await e.emit('document','pointermove',{...touch(e,2),clientX:300});await e.emit('document','pointerup',touch(e));await e.emit('document','pointerup',touch(e,2));assert.equal(e.pose(),before);assert.equal(e.writes(),0);assert.equal(e.state().cancelledTouchPointers.size,0);await e.emit('document','pointerdown',touch(e,3));await e.emit('document','pointermove',{...touch(e,3),clientX:250});await e.emit('document','pointerup',{...touch(e,3),clientX:250});assert.notEqual(e.pose(),before);assert.equal(e.writes(),1);});
 for(const ending of ['blur','hidden'])await test('Full '+ending+' terminates cancelled contact latch',async()=>{const e=fixture(html);await e.emit('document','pointerdown',touch(e));e.key();e.cancelCameraNavigation();e.channels.clear();assert.equal(e.state().cancelledTouchPointers.size,1);if(ending==='blur')await e.emit('window','blur');else{e.document.hidden=true;await e.emit('document','visibilitychange');e.document.hidden=false;}assert.equal(e.state().cancelledTouchPointers.size,0);const before=e.pose();await e.emit('document','pointerdown',touch(e,2));await e.emit('document','pointermove',{...touch(e,2),clientX:250});await e.emit('document','pointerup',{...touch(e,2),clientX:250});assert.notEqual(e.pose(),before);assert.equal(e.writes(),1);});
 for(const count of [2,3])await test('Ordinary '+count+'-finger gesture rebases and commits once',async()=>{const e=fixture(html),before=e.pose();for(let id=1;id<=count;id++)await e.emit('document','pointerdown',{...touch(e,id),clientX:id*100});if(count===3)await e.emit('document','pointerup',touch(e,3));await e.emit('document','pointermove',{...touch(e),clientX:50});await e.emit('document','pointerup',{...touch(e),clientX:50});await e.emit('document','pointerup',{...touch(e,2),clientX:200});assert.notEqual(e.pose(),before);assert.equal(e.writes(),1);assert.equal(e.capture.size,0);assert.equal(e.state().cancelledTouchPointers.size,0);});
 for(const ending of ['blur','hidden','Escape'])await test('Ownership before '+ending+' invalidates a manually moved touch camera before clearing state',async()=>{const e=fixture(html);await e.emit('document','pointerdown',touch(e));await e.emit('document','pointermove',{...touch(e),clientX:200});e.key();if(ending==='blur')await e.emit('window','blur');else if(ending==='Escape')await e.emit('window','keydown',{key:'Escape'});else{e.document.hidden=true;await e.emit('document','visibilitychange');}assert.equal(e.cameraViewKey,'');assert.equal(e.state().touchNavigation,null);assert.equal(e.state().touchPointers.size,0);assert.equal(e.capture.size,0);assert.equal(e.writes(),0);assert.equal(e.state().cancelledTouchPointers.size,ending==='Escape'?1:0);});
 await test('Per-check dependency index observes removal, reparent and cycles without stale ownership',()=>{const e=fixture(html),a=e.add('a'),b=e.add('b');e.parents.set('cam','a');e.parents.set('a','b');e.key(b);assert.equal(e.cameraNavigationOwned(),true);e.nodes=e.nodes.filter(n=>n!==b);assert.equal(e.cameraNavigationOwned(),false);e.nodes.push(b);assert.equal(e.cameraNavigationOwned(),true);e.parents.set('a','cam');assert.equal(e.cameraNavigationOwned(),false);e.parents.set('cam','b');assert.equal(e.cameraNavigationOwned(),true);e.channels.clear();assert.equal(e.cameraNavigationOwned(),false);});
 await test('5000-deep unkeyed chain and cycle use linear per-check lookup under CPU latency budgets',()=>{const e=fixture(html);e.key(e.add('unrelated'));let last='cam';for(let i=0;i<5000;i++){const n=e.add('deep'+i);e.parents.set(last,n.nativeHash);last=n.nativeHash;}const durations=[],start=performance.now();for(let i=0;i<100;i++){const at=performance.now();assert.equal(e.cameraNavigationOwned(),false);durations.push(performance.now()-at);}e.parents.set(last,'cam');assert.equal(e.cameraNavigationOwned(),false);const elapsedMs=performance.now()-start,maxMs=Math.max(...durations);assert.ok(elapsedMs<1500,'100 deep checks '+elapsedMs+' ms');assert.ok(maxMs<50,'deep check max '+maxMs+' ms');checks.push({name:'Deep dependency lookup wall time',pass:true,nodes:5001,depth:5000,operations:100,elapsedMs,maxMs,totalBudgetMs:1500,maxBudgetMs:50});});
 await test('Negative control: removing touch-release guard leaves same-pose Camera cache authoritative',async()=>{const gate='if(!touchNavigation?.navigationBlocked&&cameraNavigationOwned()){cancelCameraNavigation();cancelledTouchPointers.delete(event.pointerId);return;}';assert.ok(hasCode(html,gate));const e=fixture(replaceCode(html,gate,''));await e.emit('document','pointerdown',touch(e));await e.emit('document','pointermove',{...touch(e),clientX:200});e.key();await e.emit('document','pointerup',{...touch(e),clientX:200});assert.equal(e.cameraViewKey,'authoritative');assert.notEqual(e.yaw,0);assert.equal(e.writes(),0);});
 await test('Manual touch gesture remains live after keys removed',async()=>{const e=fixture(html);e.key();e.channels.clear();const before=e.pose();await e.emit('document','pointerdown',touch(e));await e.emit('document','pointermove',{...touch(e),clientX:300});await e.emit('document','pointerup',{...touch(e),clientX:300});assert.notEqual(e.pose(),before);assert.equal(e.writes(),1);});
 await test('Store fence prevents direct camera frame writes but leaves key/property authoring unchanged',()=>{const e=fixture(html);e.key();e.storeCameraNavigation();assert.equal(e.writes(),0);for(const name of ['animationTransform','animationFrame','animationWorld','animationFinish'])assert.ok(!fn(html,name).includes('cameraNavigationOwned'));});
 await test('Navigation commit retains its pose cache only when the evaluated Camera agrees',()=>{const e=fixture(html);e.objectWorld=()=>[1];e.cameraPlacement=()=>({matrix:[1]});e.storeCameraNavigation();assert.notEqual(e.cameraViewKey,'');assert.deepEqual(Array.from(e.viewStates[0]),e.captureCamera());e.cameraPlacement=()=>({matrix:[2]});e.storeCameraNavigation();assert.equal(e.cameraViewKey,'');});
 await test('Source wires draw ownership switch, API diagnostics and pre-mutation camera validation',()=>{assert.ok(hasCode(fn(html,'syncCameraView'),'function syncCameraView(){if(cameraNavigationOwned())cancelCameraNavigation();'));assert.ok(hasCode(html,'navigationOwnedByAnimation:cameraNavigationOwned()'));assert.ok(hasCode(html,"if(a.camera&&cameraNavigationOwned(0))fail('INVALID_ARGUMENT','Camera animation owns the main view')"));assert.ok(hasCode(html,'if(a.camera)applyNativeCamera(a.camera)'));assert.ok(html.indexOf('Camera animation owns the main view')<html.indexOf('activateFrameView(a.index)'));assert.ok(hasCode(html,'restoreCamera(v);viewStates[viewIndex]=captureCamera();deferHoverMaps()'));assert.ok(hasCode(fn(html,'applyNativeCamera'),'if(!preservePerspective)viewStates[0]=normalizedPerspective(v)'));});
 await test('Middle-layout native restore preserves animated main pose and restores other views',()=>{
  const before=[1,2,3,4,5,6,7,8,9,10,11,12],authored={state:before.slice()};
  const e={scene:{scale:1,center:[0,0,0]},viewStates:[before.slice(),[]],viewIndex:1,activeView:1,mainActiveView:1,
   single:false,viewShadings:[],viewShadingNames:['solid'],defaultViewShadings:['solid','solid','solid','solid'],
   shadingMode:'solid',elementMode:'object',orbitGeneration:0,authoredPerspective:authored,cameraRoll:0,
   rotatePoint:p=>p,defaultCamera:()=>Array(12).fill(0),restoreCamera:v=>{e.restored=v;},renderViews:()=>{},
   window:{dispatchEvent(){}},CustomEvent:class{}};
  vm.createContext(e);
  vm.runInContext(fn(html,'normalizedPerspective')+'\n'+fn(html,'applyNativeCamera'),e);
  const record=[0,0,2,0,0,0,0,0,0,0,-5,3,10,20,2,30,40,2,50,60,2,1,0];
  e.applyNativeCamera(record,true);
  assert.deepEqual(Array.from(e.viewStates[0]),before);
  assert.equal(e.authoredPerspective,authored);
  assert.equal(e.viewIndex,1);
  assert.equal(e.restored,e.viewStates[1]);
  assert.equal(e.viewStates[1][3],-10);
  e.applyNativeCamera(record);
  assert.equal(e.viewStates[0][10],8.2);
  assert.deepEqual(Array.from(e.authoredPerspective.values),record.slice(0,12));
  assert.deepEqual(Array.from(e.authoredPerspective.state),Array.from(e.viewStates[0]));
  assert.notEqual(e.authoredPerspective.state,e.viewStates[0]);
 });
 await test('A pending wheel pick limits individual pixel, line and page ticks before summing',async()=>{
  for(const [mode,ticks,pixels] of [[0,[260,260,260,260,260],1300],[1,[-20,-21,-22,-23],-1376],[2,[1,1,1],1800],[0,[1200,-200],800],[0,[310,-310],0]]){
    const e=fixture(html);let finish,picks=0;
    e.pickWorldPoint=()=>new Promise(resolve=>{finish=resolve;++picks;});
    for(const deltaY of ticks)await e.emit('canvas','wheel',{deltaMode:mode,deltaY});
    assert.equal(picks,1);finish([0,0,0]);await new Promise(r=>setImmediate(r));
    assert.ok(Math.abs(e.zoom-Math.exp(-pixels*.0015))<1e-10,'Wheel sum '+pixels+' px');
    assert.equal(e.writes(),pixels?1:0);assert.equal(e.state().wheelBusy,false);
  }
 });
 await test('Pending wheel preserves cursor order and only groups adjacent picks',async()=>{
  const e=fixture(html),serial=fixture(html),picks=[];
  let finish;
  e.pickWorldPoint=(x,y)=>{picks.push([x,y]);return picks.length===1?new Promise(r=>finish=r):[0,0,0];};
  for(const [x,y,deltaY] of [[100,130,120],[100,130,120],[330,240,-60],[330,240,-60],[100,130,60]]){
   await e.emit('canvas','wheel',{clientX:x,clientY:y,deltaMode:0,deltaY});
   serial.zoomAt([0,0,0],x,y,serial.zoom*Math.exp(-deltaY*.0015));
  }
  assert.equal(picks.length,1);finish([0,0,0]);await new Promise(r=>setImmediate(r));
  assert.deepEqual(picks,[[100,130],[330,240],[100,130]]);
  for(const k of ['zoom','panX','panY'])assert.ok(Math.abs(e[k]-serial[k])<1e-12,k);
  assert.equal(e.writes(),1);assert.equal(e.state().pendingWheel,null);assert.equal(e.state().wheelBusy,false);
 });
 await test('A cancelled wheel drops every queued ray and never publishes a late camera',async()=>{
  const e=fixture(html),pose=e.pose();let finish,picks=0;
  e.pickWorldPoint=()=>{picks++;return new Promise(r=>finish=r);};
  for(const x of [70,150,70])await e.emit('canvas','wheel',{clientX:x,deltaMode:0,deltaY:125});
  e.cancelCameraNavigation();finish([0,0,0]);await new Promise(r=>setImmediate(r));
  assert.equal(picks,1);assert.equal(e.writes(),0);assert.equal(e.pose(),pose);
  assert.equal(e.state().pendingWheel,null);assert.equal(e.state().wheelBusy,false);
 });
 await test('An empty navigation ray needs no GPU slot and still compares spline and plugin depth',async()=>{
  const e=fixture(html);
  e.scene.meshes=[{}];
  Object.assign(e,{shadingMode:'solid',frameReplicaViewportStale:()=>false,frameViewElement:()=>e.canvas,
   rayPickMeshes:()=>[],cameraRay:()=>({origin:[0,0,3],direction:[0,0,-1],clip:[0,10]}),
   isSurfaceShading:()=>true,navigationSurfaces:new Map(),FramePlugins:{dispatch:()=>({depth:2})},
   splineNavigationPoint:()=>({depth:1,point:[1,1,2]})});
  e.frameDatasetDiagnostics=true;
  vm.runInContext(fn(html,'createRayPick')+'\n'+take(html,'function navigationHit(point)','function fallbackZoomPoint('),e);
  assert.deepEqual(await e.pickWorldPoint(100,130),[1,1,2]);
  e.splineNavigationPoint=()=>({depth:3,point:[1,1,0]});
  assert.deepEqual(await e.pickWorldPoint(100,130),[0,0,1]);
  assert.equal(e.canvas.dataset.pickCandidates,'0');
 });
 await test('Wheel depth keeps the submitted origin and requires an exact current ray and geometry',async()=>{
  const e=fixture(html),s=e.scene;
  let depth=2,time=0,picks=0,released=0,dx=0;
  s.meshes=[{}];s.topologyRevision=1;s.center=[11,13,17];s.scale=.5;
  Object.assign(e,{shadingMode:'solid',performance:{now:()=>time},frameReplicaViewportStale:()=>false,
   poseEpoch:0,geometryPoseEpoch:0,visibilityEpoch:0,floatingOriginRebases:0,frameViewElement:()=>e.canvas,
   isSurfaceShading:()=>true,navigationSurfaces:new Map(),splineNavigationPoint:()=>null,
   cameraRay:()=>({origin:[dx,0,3],direction:[0,0,-1],clip:[0,100]}),
   GPUMapMode:{READ:1},checkSession(){},releaseGPU(){released++;},
   createRayPick:(_gpu,space,ray)=>({ray,encode(){picks++;},read:{
    async mapAsync(){if(picks===1){space.center=[500011,13,17];e.floatingOriginRebases++;}},
    getMappedRange:()=>new Float32Array([depth]).buffer,unmap(){}}})});
  e.renderer={pickPool:[],device:{queue:{submit(){}},createCommandEncoder:()=>({copyBufferToBuffer(){},finish(){}})}};
  vm.runInContext(take(html,'function navigationHit(point)','function fallbackZoomPoint('),e);
  const tick=()=>{time+=34;return e.pickWorldPoint(100,130,undefined,true);};
  assert.deepEqual(await tick(),[11,13,19]);
  const plan=e.navigationScene={scene:s,meshes:s.meshes,count:1,view:0,mode:e.shadingMode,epoch:0,ready:true};
  await tick();await tick();
  const warm=async()=>{assert.equal(plan.wheel.prime,true);await e.warmWheelDepth(e.renderer,plan);};
  await warm();
  const before=picks;
  assert.deepEqual(await tick(),[500011,13,19]);
  assert.equal(picks,before);
  for(const change of [()=>dx++,()=>s.topologyRevision++,()=>e.geometryPoseEpoch++,()=>e.visibilityEpoch++,
    ()=>plan.epoch=++e.poseEpoch,()=>e.floatingOriginRebases++,()=>time+=300]){
   await warm();const n=picks;
   change();depth++;
   assert.deepEqual(await tick(),[500011+2*dx,13,17+2*(3-depth)]);
   assert.equal(picks,n+1);
  }
  assert.equal(picks,released);
 });
 await test('Wheel starts its frame before the depth reply and uses the reserved frame exactly once',async()=>{
  const e=fixture(html);
  let finish,release,frames=0,draws=0;
  e.FrameViewWindows.frame=fn=>{frames++;release=fn;};
  e.pickWorldPoint=()=>new Promise(resolve=>{finish=resolve;});
  e.draw=(_full,_local,camera,frame)=>{assert.ok(camera&&frame);frame.then(()=>draws++);};
  await e.emit('canvas','wheel',{deltaMode:0,deltaY:80});
  assert.equal(frames,1);release();await Promise.resolve();assert.equal(draws,0);
  finish([0,0,0]);await new Promise(r=>setImmediate(r));
  assert.equal(draws,1);assert.equal(frames,1);assert.equal(e.writes(),1);
 });
 await test('Off-axis targets report depth without shifting the cursor and Ortho ignores depth',()=>{
  for(const view of [0,1,2,3]){
   const e=fixture(html),b=fixture(html);
   e.viewIndex=b.viewIndex=view;
   for(const zoom of [1.37,0.1,3,1]){
    e.zoomAt([0,0,0],120,305,zoom);
    b.zoomAt([0.04,0.01,view?1:0],120,305,zoom);
    assert.equal(e.pose(),b.pose());assert.equal(e.zoom,zoom);
   }
   assert.ok(Math.abs(e.panX)<1e-12&&Math.abs(e.panY)<1e-12);
  }
 });
 await test('Normal wheel still mutates and commits after asynchronous pick',async()=>{const e=fixture(html),before=e.pose();await e.emit('canvas','wheel',{deltaY:100,deltaMode:0});await new Promise(r=>setImmediate(r));assert.notEqual(e.pose(),before);assert.equal(e.writes(),1);assert.equal(e.state().wheelBusy,false);});
 await test('Blocked held gesture stays blocked when keys disappear until a fresh press',async()=>{const e=fixture(html);e.key();await e.emit('canvas','pointerdown',{button:1});e.channels.clear();const before=e.pose();await e.emit('canvas','pointermove',{button:1,clientX:250});await e.emit('canvas','pointerup',{button:1,clientX:250});assert.equal(e.pose(),before);assert.equal(e.writes(),0);await e.emit('canvas','pointerdown',{button:1});await e.emit('canvas','pointermove',{button:1,clientX:250});await e.emit('canvas','pointerup',{button:1,clientX:250});assert.notEqual(e.pose(),before);assert.equal(e.writes(),1);});
 await test('Repeated denied gestures create no camera writes or retained gesture state',async()=>{const e=fixture(html);e.key();for(let n=0;n<50;n++){await e.emit('canvas','pointerdown');await e.emit('canvas','pointermove',{clientX:220});await e.emit('canvas','pointerup',{clientX:220});}assert.equal(e.state().drag,null);assert.equal(e.writes(),0);assert.equal(e.cameraNavigationRevisions.size,0);});
 await test('Negative control: removing ownership predicate restores fighting manual mutation',async()=>{const broken=html.replace(fn(html,'cameraNavigationOwned'),'function cameraNavigationOwned(){return false;}');assert.notEqual(broken,html);const e=fixture(broken);e.key();const before=e.pose();await e.emit('canvas','pointerdown',{button:1});await e.emit('canvas','pointermove',{button:1,clientX:250});assert.notEqual(e.pose(),before);});
 await test('Negative control: removing async wheel gate admits a mutation after new keys',async()=>{const broken=replaceCode(replaceCode(html,'if(cameraNavigationOwned()){cancelCameraNavigation();break;}',''),'function zoomAt(point,x,y,value,frame){if(cameraNavigationOwned()){cancelCameraNavigation();return;}','function zoomAt(point,x,y,value,frame){');const e=fixture(broken);let finish;e.pickWorldPoint=()=>new Promise(r=>finish=r);await e.emit('canvas','wheel',{deltaY:100,deltaMode:0});const before=e.pose();e.key();finish([0,0,0]);await new Promise(r=>setImmediate(r));assert.notEqual(e.pose(),before);});
 await test('Negative control: removing the write fence permits animated native-matrix writes',()=>{const broken=replaceCode(html,'function storeCameraNavigation(){if(cameraNavigationOwned())return;','function storeCameraNavigation(){');const e=fixture(broken);e.key();e.storeCameraNavigation();assert.equal(e.writes(),1);});
 await test('10000 dependency ownership checks complete within 1500 ms CPU budget',()=>{const e=fixture(html);for(let i=0;i<1000;i++)e.add('unrelated'+i);const parent=e.add('parent');e.parents.set('cam','parent');e.key(parent);const start=performance.now();for(let i=0;i<10000;i++)assert.ok(e.cameraNavigationOwned());const ms=performance.now()-start;assert.ok(ms<1500,'ownership checks '+ms+' ms');checks.push({name:'Dependency lookup wall time',pass:true,operations:10000,elapsedMs:ms,budgetMs:1500});});
 return {pass:checks.every(c=>c.pass),checks,native:false,gpu:false};
}
  return {cameraAnimationNavigationChecks};
})(_imp1_performance);
export {cameraAnimationNavigationChecks};

// --- camera-shader-order.mjs ---
const {directiveOrder, viewportShaderModules, cameraShaderOrderChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Assemble affected shipped WGSL expressions and inspect global directive order.
// This is not a WGSL compiler, pipeline validation or GPU execution.






const sha=s=>createHash('sha256').update(s).digest('hex');
const evaluate=(source,env={})=>vm.runInNewContext('('+source+')',env,{timeout:1000});
const value=(s,anchor,env)=>evaluate(extractValue(s,anchor),env);
const scope=(s,anchor)=>{const m=/function\s+([A-Za-z_$][\w$]*)/.exec(anchor);assert.ok(m,anchor);return extractFunction(s,m[1]);};
function withoutComments(s){let out='',i=0;while(i<s.length){if(s.slice(i,i+2)==='//'){const end=s.indexOf('\n',i);i=end<0?s.length:end;out+=' ';continue;}if(s.slice(i,i+2)==='/*'){let n=1;i+=2;while(i<s.length&&n){if(s.slice(i,i+2)==='/*'){n++;i+=2;}else if(s.slice(i,i+2)==='*/'){n--;i+=2;}else i++;}assert.equal(n,0,'Unterminated WGSL comment');out+=' ';continue;}out+=s[i++];}return out;}
function directiveOrder(code){const clean=withoutComments(code),tokens=clean.match(/@[A-Za-z_][\w]*|[A-Za-z_][\w]*|[{}]/g)||[];let depth=0,declared=false;const directives=[];for(const token of tokens){if(token==='{'){depth++;continue;}if(token==='}'){depth--;continue;}if(depth!==0)continue;if(['fn','struct','var','override','const','alias','const_assert'].includes(token))declared=true;if(['enable','requires','diagnostic'].includes(token)){assert.equal(declared,false,'Global '+token+' directive follows a declaration');directives.push(token);}}assert.equal(depth,0,'Unbalanced WGSL braces');return directives;}
// Inspect the code passed to the viewport module, independent of comments and other JS object keys.
function viewportShaderModules(path, source, helper) {
 const modules = {
  'optics/plugin.js': [['Optics viewport', 'shader']],
  'cut/plugin.js': [['Cut local axes', 'axesShader'], ['Cut toolpath', 'pathShader']],
 }[path] || [];
 return modules.map(([label, variable]) => {
  const declaration = source.match(new RegExp('\\bconst\\s+' + variable + '\\s*='))?.[0];
  const call = source.match(new RegExp("createShaderModule\\(\\{\\s*label:\\s*'" + label + "',\\s*code:\\s*"))?.[0];
  assert.ok(declaration && call, label + ' viewport shader assembly');
  const context = {viewport: {cameraWGSL: helper}};
  return {name: label, code: value(source, call, {context, [variable]: value(source, declaration)})};
 });
}
function assemblies(html,plugins){
 const env={splineWireHighlightWGSL:evaluate(scope(html,'function splineWireHighlightWGSL('))};for(const name of ['CAMERA_RELATIVE_WGSL','PAGED_SCALAR_WGSL','POSE_WGSL','ENVIRONMENT_WGSL','NATIVE_LINE_GLOBALS','NATIVE_LINE_VARYINGS','NATIVE_STROKE_ORDER','NATIVE_LINE_VISIBILITY','NAVIGATION_DRAW_WGSL'])env[name]=value(html,'const '+name+'=');
 const main=value(html,'const shaderSource =',env),r={shaderSource:main},out=[];
 const add=(name,code)=>{assert.equal(typeof code,'string',name);out.push({name,code});};
 add('core/surface-grid-id-edge',main);
 add('core/wire-raster',value(html,"label:'wire diamond rasterization',code:",env));
 const nativeLines=value(scope(html,'async function createNativeSurfaceLines('),'const source=',env);add('core/native-surface-lines',nativeLines);
 add('core/native-filtered-lines',value(scope(html,'function nativeFilteredLinePipeline('),"label:'native filtered surface lines',code:",{...env,state:{source:nativeLines},filter:{shader:'fn pluginSurfaceKeep(world:vec3f)->bool{return true;}'}}));
 const bridge=scope(html,'async function preparePluginViewport('),uniform=value(bridge,'const uniform='),axisPalette=value(bridge,'const axisPalette='),frameViewportAxisColors=value(html,'const frameViewportAxisColors=');
 for(const stride of [3,4])add('core/plugin-helper-lines/'+stride,value(bridge,"label:entry.manifest.id+' helper lines',code:",{...env,uniform,helpers:{stride},axisPalette,frameViewportAxisColors}));
 add('core/plugin-warning',value(bridge,'const fragment=',{...env,r,uniform,v:{shader:'fn pluginSurface(local:vec3f,normal:vec3f,build:vec3f,settings:vec4f)->vec4f{return vec4f(1);}'}}));
 const feature=scope(html,'async function createFeatureHover(');
 for(const primitiveIndex of [false,true])add('core/feature/primitiveIndex='+primitiveIndex,value(feature,"label:'logical vertex and unique edge ID maps',code:",{...env,primitiveIndex}));
 add('core/spline-visibility',value(scope(html,'async function visibleSplinePoints('),'const code=',env));
 const snapAt=findCode(html,'const code=`${CAMERA_RELATIVE_WGSL}struct Params');assert.ok(snapAt);add('core/snap',value(html.slice(snapAt.start),'const code=',env));
 const box=scope(html,'async function createBoxPipelines('),common=value(box,'const common=',env),raster=value(box,'const raster=',env);
 for(const label of ['vertex mask and element reconstruction','GPU element selection overlay','object rectangle geometry intersection'])add('core/box/'+label,value(box,"label:'"+label+"',code:",{...env,common,raster}));
 add('core/cage',value(scope(html,'async function ensureSplinePipelines('),"label:'spline cage display',code:",env));
 const material=value(scope(html,'function materialProgram('),'const source=',{...env,r});add('core/material',material);
 add('core/navigation-surfaces',material+value(html,'const NAVIGATION_GEOMETRY_WGSL=',env));
 add('core/navigation-lines',value(html,'const NAVIGATION_LINES_WGSL=',env));
 add('core/connected-patch-lines',value(scope(html,'async function patchLineState('),"label:'connected local patch lines',code:",env));
 add('core/cloud',value(scope(html,'async function cloudPipeline('),'code:',{...env,r}));
 for(const wire of [false,true])add('core/replica/wire='+wire,value(scope(html,'function replicaPipeline('),"label:'shared geometry instanced surface',code:",{...env,r,wire}));
 add('core/plugin-fallback',value(scope(html,'function renderPluginSurfaceStyles('),"label:'native plugin fallback surface',code:",{...env,r}));
 const filtered=scope(html,'function filteredSurfacePipeline(');
 for(const isMaterial of [false,true])for(const style of [false,true])for(const transparent of [false,true])for(const wire of [false,true]){
  const input=isMaterial?'MaterialOutput':'Output',shade=isMaterial?'materialShade(input,front)':style?'vec4f(pluginStyle.rgb*(.55+.45*abs(normalize(input.normal).z)),pluginStyle.a)':'shade(input,front)',settings={...env,material:isMaterial,style,transparent,nativeWire:wire&&!style&&!transparent,input,shade,source:isMaterial?material:main,filter:{shader:'fn pluginSurfaceKeep(world:vec3f)->bool{return true;}'}};
  settings.body=value(filtered,',body=',settings);add(`core/filter/material=${isMaterial}/style=${style}/transparent=${transparent}/wire=${wire}`,value(filtered,',code=',settings));
 }
 const context={viewport:{cameraWGSL:env.CAMERA_RELATIVE_WGSL}};
 for(const [path,s]of Object.entries(plugins)){
  if(path.startsWith('atomic')){for(const name of ['RENDER_SHADER','PICK_SHADER'])add('plugin/atomic/'+name,value(s.slice(findCode(s,'{code:context.viewport.cameraWGSL+'+name).start),'code:',{context,[name]:value(s,'const '+name+'=')}));}
  else if(path.startsWith('mill')){const millPreviewRender=value(s,'const millPreviewRender=');add('plugin/mill',value(s,"'Mill compact preview',",{context,millPreviewRender}));}
  else if(path.startsWith('3d-printer')){const beadShader=value(s,'const beadShader='),previewShader=value(s,'const previewShader=',{beadShader});add('plugin/printer',value(s,"'Printer layer preview',",{context,previewShader}));}
  else if(path.startsWith('optics/')||path.startsWith('cut/')){for(const {name,code} of viewportShaderModules(path,s,env.CAMERA_RELATIVE_WGSL))add('plugin/'+name,code);}
  else {const shader=value(s,'const shader=');add('plugin/'+path.split('/')[0],value(s,'code:',{context,shader}));}
 }
 return {out,env,feature};
}
async function cameraShaderOrderChecks(root=new URL('../',import.meta.url)){
 const html=await readFile(new URL('index.html',root),'utf8'),paths=['atomic/plugin.js','mill/plugin.js','circuit/plugin.js','optics/plugin.js','3d-printer/plugin.js','cut/plugin.js'].filter(path=>pluginEnabled(path.split('/')[0])),plugins=Object.fromEntries(await Promise.all(paths.map(async p=>[p,await readFile(new URL('plugins/'+p,root),'utf8')]))),checks=[],test=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(e){checks.push({name,pass:false,error:e.stack});}},start=performance.now();let built;
 test('All affected shipped WGSL expressions assemble and have one shared helper after global directives',()=>{built=assemblies(html,plugins);assert.equal(built.out.length,39+paths.reduce((n,path)=>n+(path.startsWith('atomic')||path.startsWith('cut/')?2:1),0));for(const row of built.out){assert.equal((row.code.match(/fn frameCameraRelative\(/g)||[]).length,1,row.name);row.directives=directiveOrder(row.code);}});
 test('Primitive-index false and true source assemblies both retain their declared capability branch',()=>{assert.ok(built);for(const enabled of [false,true]){const code=built.out.find(r=>r.name==='core/feature/primitiveIndex='+enabled).code;assert.equal(code.includes('enable primitive_index;'),enabled);directiveOrder(code);if(enabled)assert.ok(code.indexOf('enable primitive_index;')<code.indexOf('fn frameCameraRelative('));}});
 test('Historical helper-before-enable fails for true; false remains valid without inventing a directive',()=>{const old=html.replace("${primitiveIndex?'enable primitive_index;':''}${CAMERA_RELATIVE_WGSL}","${CAMERA_RELATIVE_WGSL}${primitiveIndex?'enable primitive_index;':''}");assert.notEqual(old,html);const bad=assemblies(old,plugins).out;assert.throws(()=>directiveOrder(bad.find(r=>r.name==='core/feature/primitiveIndex=true').code),/directive follows/);assert.doesNotThrow(()=>directiveOrder(bad.find(r=>r.name==='core/feature/primitiveIndex=false').code));});
 test('Every assembled module rejects appended global directives and accepts a leading directive control',()=>{assert.ok(built);for(const row of built.out){for(const directive of ['enable primitive_index;','requires readonly_and_readwrite_storage_textures;','diagnostic(off, derivative_uniformity);'])assert.throws(()=>directiveOrder(row.code+'\n'+directive),/directive follows/,row.name);assert.doesNotThrow(()=>directiveOrder('diagnostic(off, derivative_uniformity);\n'+row.code));}});
 const elapsed=performance.now()-start;test('Completed source assembly and ordering controls fit1000ms CPU budget',()=>assert.ok(elapsed<1000,`${elapsed}ms`));
 return {pass:checks.every(c=>c.pass),checks,indexSHA256:sha(html),assemblies:built?.out.map(r=>({name:r.name,bytes:Buffer.byteLength(r.code),sha256:sha(r.code),directives:r.directives})),timings:[{name:'Affected WGSL assembly and directive-order controls',ms:elapsed,budgetMs:1000}],scope:'Affected core/derived/plugin shader assembly templates, both primitiveIndex branches and all16 material/style/transparency/wire flag combinations. Plugin-warning/filter callback bodies are declared inert fixtures. This is source ordering only, not WGSL compilation or validation of arbitrary external callback code.',native:false};
}
  return {directiveOrder, viewportShaderModules, cameraShaderOrderChecks};
})();
export {directiveOrder, viewportShaderModules, cameraShaderOrderChecks};

// --- camera-relative-depth.mjs ---
const {cameraRelativeDepthChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Source/CPU arithmetic contracts only. No browser, adapter or GPU request.







const f=Math.fround,sha=s=>createHash('sha256').update(s).digest('hex'),N=2**24-1;
const helper='fn frameCameraRelative(rotation:mat4x4f)->mat4x4f{var relative=rotation;relative[3].z=rotation[3].z-3.2;return relative;}\n';
const extract=(s,name,next)=>extractBetween(s,'function '+name+'(','function '+next+'(');
const identity=[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
function mul(m,p,fused=false){return Array.from({length:4},(_,r)=>fused?f(m[r]*p[0]+m[4+r]*p[1]+m[8+r]*p[2]+m[12+r]*p[3]):f(f(f(f(m[r]*p[0])+f(m[4+r]*p[1]))+f(m[8+r]*p[2]))+f(m[12+r]*p[3])));}
function relative(m){const r=m.slice();r[14]=f(r[14]-f(3.2));return r;}
function fixture(html,config={}){
 const e={scene:{center:[0,0,0],scale:2/Math.hypot(100,100,100)},clippingPlanes:()=>[.00047729253416249905,11.778522841737557],viewIndex:0,frameViewKind:i=>i>=4?0:i,yaw:0,pitch:0,cameraRoll:0,orbitOffset:[0,0,0],panX:0,panY:0,zoom:1,cameraFocal:()=>1/Math.tan(Math.PI/8),canvas:{clientWidth:744},elementMode:'object',shadingMode:'solid-isoparms',elementIds:{object:0},shadingIds:{'solid-isoparms':4},renderer:{boxSelection:null},...config};
 vm.createContext(e);vm.runInContext(extract(html,'rotatePoint','projectOrbitPoint')+extract(html,'cameraUniform','orthoGridData'),e);return e;
}
function project(e,p,{matrix=identity,stable=true,fused=false}={}){
 const u=Array.from(e.cameraUniform(744,760)),world=mul(matrix.map(f),[...p.map(f),1],fused),local=world.slice(0,3).map((v,i)=>f(f(v-u[16+i])*u[19])),q=mul(stable?relative(u.slice(0,16)):u.slice(0,16),[...local,1],fused),depth=stable?-q[2]:f(f(3.2)-q[2]),xy=[f(q[0]+u[22]),f(q[1]+u[23])],ortho=u[26]!==0,near=u[24],far=u[25],z=ortho?f(f(depth-near)/f(far-near)):f(f(f(far*depth)-f(near*far))/f(far-near)),w=ortho?1:depth,ndc=f(z/w);
 return {world,local,q,depth,xy,z,w,ndc,D24:Math.round(ndc*N),admitted:depth>=near&&depth<=far};
}
function idealDepth(e,p,m=identity){const w=Array.from({length:3},(_,r)=>m[r]*p[0]+m[4+r]*p[1]+m[8+r]*p[2]+m[12+r]),r=e.rotatePoint(w.map((v,i)=>(v-e.scene.center[i])*e.scene.scale));return 3.2-r[2]-e.orbitOffset[2];}
const close=(a,b,t=1e-12)=>assert.ok(Math.abs(a-b)<=t*Math.max(1,Math.abs(a),Math.abs(b)),`${a} != ${b}`);
async function cameraRelativeDepthChecks(root=new URL('../',import.meta.url)){
 const html=await readFile(new URL('index.html',root),'utf8'),paths=['atomic/plugin.js','mill/plugin.js','circuit/plugin.js','optics/plugin.js','3d-printer/plugin.js','cut/plugin.js'].filter(path=>pluginEnabled(path.split('/')[0])),plugins=Object.fromEntries(await Promise.all(paths.map(async p=>[p,await readFile(new URL('plugins/'+p,root),'utf8')]))),checks=[],rows=[],boundaries=[],timings=[],warnings=[];
 const test=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(error){checks.push({name,pass:false,error:error.stack});}};
 test('Shared helper is exact affine reordering, with no bias or comparator change',()=>{assert.equal(html.match(/const\s+CAMERA_RELATIVE_WGSL\s*=\s*`([\s\S]*?)`;/)?.[1],helper);assert.ok(hasCode(html,'get cameraWGSL(){return window.frameEngine.pluginCameraWGSL;}'));assert.ok(hasCode(html,'pluginCameraWGSL:CAMERA_RELATIVE_WGSL'));assert.equal((html.match(/\$\{\s*CAMERA_RELATIVE_WGSL\s*\}/g)||[]).length,10);assert.ok(hasCode(html,'code:CAMERA_RELATIVE_WGSL+uniform+`'));});
 test('Every direct core point projection and both inverse world reconstructions use the helper',()=>{assert.equal((html.match(/frameCameraRelative\((?:params|camera|c)\.rotation\)\s*\*\s*vec4f/g)||[]).length,19);assert.equal((html.match(/input\.viewPosition\.z\)-frameCameraRelative\(params\.rotation\)\[3\]\.xyz/g)||[]).length,2);assert.ok(html.includes('out.viewPosition = vec3f(viewXY, z);'));assert.ok(html.includes('let z = p.z;'));assert.ok(!/(?:let (?:depth|z)=3\.2-[pq]\.z|input\.viewPosition\.z\+3\.2)/.test(html));assert.ok(html.includes('(params.rotation * vec4f(worldNormal, 0.0)).xyz'));});
 function pluginContract(name,source,expected){
  assert.equal((source.match(/frameCameraRelative\((?:camera|query)\.rotation\)\s*\*\s*vec4f/g)||[]).length,expected,name);
  assert.ok(!/3\.2-(?:[pq]|point)\.z|3\.2-\(eye\+t\*direction\)\.z/.test(source),name);
 }
 test('Selected plugin projectors opt into identical helper, and missing-consumer negatives are rejected',()=>{
  for(const [path,source] of Object.entries(plugins)){
   assert.ok(source.includes('context.viewport.cameraWGSL'),path);
   const modules=viewportShaderModules(path,source,helper);
   for(const module of modules)assert.ok(module.code.includes(helper.trim()),module.name);
   const inputs=modules.length?modules:[{name:path,code:source}];
   for(const {name,code} of inputs){
    const count=path.startsWith('atomic')||path.startsWith('3d-printer')?2:1;
    pluginContract(name,code,count);
    assert.throws(()=>pluginContract(name,code.replace(/frameCameraRelative\(((?:camera|query)\.rotation)\)(?=\s*\*\s*vec4f)/,'$1'),count));
   }
  }
 });
 test('Atomic render/query rays and core inverse reconstruction use the same relative origin',()=>{const s=plugins['atomic/plugin.js'];for(const text of ['eye=vec3f(-camera.viewport.zw,0.)','-camera.clip.x);direction','eye-frameCameraRelative(camera.rotation)[3].xyz','let depth=-point.z','eye=vec3f(-query.viewport.zw,0.)','-query.clip.x);direction','eye-frameCameraRelative(query.rotation)[3].xyz','(centerDepth+eye.z)/max(.00001,-direction.z)','let hitDepth=-(eye+t*direction).z'])assert.ok(s.includes(text),text);assert.ok(s.includes('new Float32Array(80);data.set(view.camera,0);data.set(D.world(w.hash),36)'));assert.ok(s.includes('size:320,usage:GPUBufferUsage.UNIFORM'));});
 test('Public144 bytes and native camera convention remain unchanged, including appended Atomic query offsets',()=>{const body=extractFunction(html,'cameraUniform');assert.ok(hasCode(body,'return new Float32Array([...x,0,...y,0,...z,0,...orbitOffset,1'));assert.ok(hasCode(html,'size: 144, usage: GPUBufferUsage.UNIFORM'));assert.ok(hasCode(html,'device.queue.writeBuffer(r.uniform,140,new Float32Array([surfaceCurrent?1:0]))'));const e=fixture(html,{orbitOffset:[.1,-.2,3.2-.05*.011547005383792516]});const u=Array.from(e.cameraUniform(744,760));assert.equal(u.length,36);assert.equal(u[14],f(e.orbitOffset[2]));assert.deepEqual(u.slice(3,16).filter((v,i)=>[0,4,8,12].includes(i)),[0,0,0,1]);});
 const e=fixture(html);e.orbitOffset[2]=3.2-.05*e.scene.scale;
 test('Source-bound Float32 model reproduces native tiny gap cancellation and corrects front/face/rear order',()=>{for(const fused of [false,true]){const r=[-5e-6,0,5e-6].map(z=>({z,old:project(e,[0,0,z],{stable:false,fused}),stable:project(e,[0,0,z],{fused})}));assert.equal(new Set(r.map(x=>x.old.D24)).size,1);assert.ok(r[0].stable.D24<r[1].stable.D24&&r[1].stable.D24<r[2].stable.D24);assert.ok(r[2].stable.D24-r[1].stable.D24>1300);assert.ok(r.every(x=>x.stable.admitted));rows.push({name:'actual tiny entirely ahead bounds',fused,clip:Array.from(e.clippingPlanes()),rows:r});}});
 test('Shifted face rejects cage-only correction and preserves shared surface/cage ordering',()=>{const face=[0,0,.000011],rear=[0,0,.000016],oldFace=project(e,face,{stable:false}),stableFace=project(e,face),stableRear=project(e,rear);assert.ok(stableRear.D24<=oldFace.D24);assert.ok(stableRear.D24>stableFace.D24);rows.push({name:'shifted-face negative control',oldFace,stableFace,stableRear});});
 test('Nonuniform transformed, reflected and replica geometry preserves ordered gaps across camera motion and projection kinds',()=>{const matrices=[identity,[1.1,.2,-.1,0,-.3,.8,.2,0,.1,.3,1.3,0,.002,-.001,.003,1],[-1.2,0,.1,0,.1,.9,0,0,0,.1,1.4,0,-.002,.001,-.003,1]];let count=0;for(const view of [0,1,2,3,4])for(const yaw of [-.6,0,.6])for(const pitch of [-.3,0,.3])for(const matrix of matrices){const q=fixture(html,{viewIndex:view,yaw,pitch,cameraRoll:.27}),r=q.rotatePoint(matrix.slice(12,15).map(x=>x*q.scene.scale));q.orbitOffset=[.02,-.01,3.2-r[2]-.05*q.scene.scale];q.clippingPlanes=()=>[.0001,.002];const data=[-5e-6,0,5e-6].map(z=>({z,d:idealDepth(q,[0,0,z],matrix),p:project(q,[0,0,z],{matrix})})).sort((a,b)=>a.d-b.d);assert.ok(data[0].d<data[1].d&&data[1].d<data[2].d);assert.ok(data[0].p.depth<data[1].p.depth&&data[1].p.depth<data[2].p.depth);assert.ok(data[0].p.D24<data[1].p.D24&&data[1].p.D24<data[2].p.D24);assert.ok(data.every(v=>v.p.admitted));count++;}assert.equal(count,135);rows.push({name:'geometry/view sweep',cases:count});});
 test('Helper preserves XY, affine w, normals and exact-real projection algebra in ordinary views',()=>{let count=0;for(const view of [0,1,2,3,4])for(const yaw of [-.6,0,.6])for(const distance of [.05,3.2,1000]){const q=fixture(html,{viewIndex:view,yaw,pitch:.31,cameraRoll:.2,orbitOffset:[.17,-.11,3.2-distance],panX:.03,panY:-.04});const u=Array.from(q.cameraUniform(744,760)),m=u.slice(0,16),n=relative(m),p=[.013,-.027,.019,1];for(const fused of [false,true]){const old=mul(m,p,fused),next=mul(n,p,fused);assert.deepEqual(old.slice(0,2),next.slice(0,2));assert.equal(old[3],1);assert.equal(next[3],1);assert.deepEqual(mul(m,[...p.slice(0,3),0],fused),mul(n,[...p.slice(0,3),0],fused));}const exactM=m.slice();exactM[14]=m[14]-3.2;const zz=m[2]*p[0]+m[6]*p[1]+m[10]*p[2];close(-(zz+exactM[14]),3.2-(zz+m[14]));count++;}rows.push({name:'ordinary affine/XY cases',cases:count});});
 test('Near/far classification respects unchanged true planes where separated from the recorded base-error interval',()=>{let admitted=0;for(const distance of [.05,1,1000])for(const scale of [.011547005383792516,1])for(const ortho of [false,true]){const q=fixture(html,{scene:{center:[0,0,0],scale},viewIndex:ortho?2:0});q.orbitOffset[2]=3.2-distance*scale;const centerDepth=distance*scale,near=centerDepth*.8,far=centerDepth*1.2;q.clippingPlanes=()=>[near,far];const baseError=f(f(3.2)-f(q.orbitOffset[2]))-centerDepth,margin=Math.max(Math.abs(baseError)*4,far*2**-18);for(const boundary of [near,far])for(const delta of [-margin,0,margin]){const target=boundary+delta,z=(target-centerDepth)/(ortho?-scale:scale),old=project(q,[0,0,z],{stable:false}),stable=project(q,[0,0,z]),ideal=idealDepth(q,[0,0,z]),want=ideal>=near&&ideal<=far;if(delta!==0){assert.equal(stable.admitted,want);admitted++;}boundaries.push({distance,scale,ortho,boundary,delta,ideal,baseError,oldAdmitted:old.admitted,stableAdmitted:stable.admitted,trueAdmitted:want,stableDepth:stable.depth,near,far,classification:delta===0?'boundary diagnostic, not asserted exact under Float32':'finite-margin mandatory CPU control'});}}assert.equal(admitted,48);});
 test('Absolute camera-base error is retained and a true near-boundary discrepancy is reported, not waived',()=>{const u=Array.from(e.cameraUniform(744,760)),actual=f(f(3.2)-u[14]),ideal=.05*e.scene.scale;assert.ok(Math.abs(actual-ideal)>9e-8);assert.ok(boundaries.some(x=>x.delta===0&&x.stableAdmitted!==x.trueAdmitted));warnings.push({name:'retained absolute base error',normalized:actual-ideal,worldMillimeters:(actual-ideal)/e.scene.scale,note:'Uniform bytes are unchanged. Boundary diagnostic discrepancies are real CPU-model limitations, not native failures or passed exact-boundary assertions.'});});
 test('Coplanar/subprecision and model-transform-loss negatives remain unresolved without artificial bias',()=>{const face=project(e,[0,0,0]),same=project(e,[0,0,0]),sub=project(e,[0,0,1e-12]);assert.equal(face.D24,same.D24);assert.equal(face.D24,sub.D24);const m=identity.slice();m[14]=1e6;assert.equal(mul(m.map(f),[0,0,0,1])[2],mul(m.map(f),[0,0,5e-6,1])[2]);warnings.push('Exact coplanarity, subprecision depth ties and gaps already lost in world/model Float32 transforms are not repaired. No strict-less comparison or bias is introduced.');});
 test('Atomic eye/ray inverse and fragment hit depth match the relative surface convention in perspective and orthographic views',()=>{for(const ortho of [false,true]){const q=fixture(html,{viewIndex:ortho?2:0,orbitOffset:e.orbitOffset}),u=Array.from(q.cameraUniform(744,760)),r=relative(u.slice(0,16)),near=u[24],eye=[-u[22],-u[23],ortho?-near:0],direction=[0,0,-1],t=.0005775-(ortho?near:0),point=eye.map((v,i)=>f(v+f(t*direction[i]))),hit=-point[2];close(hit,f(.0005775),1e-10);const delta=eye.map((v,i)=>f(v-r[12+i])),wrong=eye.map((v,i)=>f(v-u[12+i]));assert.ok(Math.abs(delta[2]-wrong[2])>3);const fallback=f((hit+eye[2])/-direction[2]);close(fallback,f(t),1e-10);assert.equal(mul(r,[0,0,0,1])[2],r[14]);}});
 test('100000 completed CPU matrix projections stay within the existing500ms projection budget',()=>{const u=Array.from(e.cameraUniform(744,760)),start=performance.now();let sum=0;for(let i=0;i<100000;i++){const m=relative(u.slice(0,16));sum+=-mul(m,[.01,.02,(i%100)*1e-8,1])[2];}const ms=performance.now()-start;assert.ok(Number.isFinite(sum)&&ms<500,`${ms}ms`);timings.push({name:'100000 stable matrix/projection operations',ms,budgetMs:500,kind:'CPU model only; not native GPU frame time'});});
 const ordering=await cameraShaderOrderChecks(root);checks.push(...ordering.checks);timings.push(...ordering.timings);
 return {pass:checks.every(c=>c.pass),indexSHA256:sha(html),checks,rows,boundaries,timings,warnings,shaderAssemblies:ordering.assemblies,shaderOrderingScope:ordering.scope,native:false,shaderValidation:'Exact source and shader-consumer contracts only; no WGSL compiler or GPU executed.'};
}
  return {cameraRelativeDepthChecks};
})();
export {cameraRelativeDepthChecks};

// --- camera-view-state.mjs ---
const {cameraViewStateChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function cameraViewStateChecks(){
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
  const defValue=extractValue(html,'render:',findCode(html,'const definitions=').start);
  const [, , fields, {samples}]=Function('return ('+defValue+')')();
  assert.deepEqual(fields.renderer,['Path tracer','Viewport']);
  assert.deepEqual(Object.keys(fields).slice(0,3),['resolution x','resolution y','samples']);
  assert.equal(fields.samples,64);
  assert.deepEqual([samples.minimum,samples.maximum,samples.integer],[1,undefined,true]);
  assert.ok(!Object.hasOwn(fields,'denoiser')&&!Object.hasOwn(fields,'quality'));
  const codecCode=extractFunction(html,'createFrameSplineCodec');
  const codec=Function('definitions','defaults','FrameParameters',codecCode+';return createFrameSplineCodec(["render"]);')(
    {render:['Camera','camera',fields]},()=>({}),{validate(_,p){assert.ok(Number.isSafeInteger(p.samples)&&p.samples>=1);}});
  const roundTrip=params=>codec.decode(codec.encode({type:'render',params}).slice()).params;
  const base={'resolution x':123,'resolution y':77,samples:1024,renderer:'Path tracer',environment:'image','environment image':'sky',realtime:'off','realtime during navigation':false};
  assert.deepEqual(roundTrip(base),base);
  const vp={...base,renderer:'Viewport',samples:50000};
  assert.deepEqual(roundTrip(vp),vp);
  for(const legacy of ['Interactive PI','Interactive GI','Cached GI']){
    const migrated=roundTrip({...base,renderer:legacy,denoiser:'off',quality:85});
    assert.deepEqual(migrated,base);assert.deepEqual(roundTrip(migrated),base);
  }
  assert.throws(()=>roundTrip({...base,samples:0}));
  assert.throws(()=>roundTrip({...base,samples:1.5}));
  return {pass:true};
}
  return {cameraViewStateChecks};
})();
export {cameraViewStateChecks};

// --- camera-hash-coordinates.mjs ---
const {cameraHashCoordinateChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function cameraHashCoordinateChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');
 const checks=[],timings=[],check=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(e){checks.push({name,pass:false});throw e;}};
 try{
 const source=[extractFunction(html,'rotatePoint'),extractFunction(html,'inverseView'),extractFunction(html,'defaultCamera'),extractBetween(html,'function nativeCamera(){','function nativeSceneEvent(')].join('\n');
 const create=Function('FrameWasmCore','initial','raw','index','singleValue','changed',String.raw`
 let scene=structuredClone(initial),viewIndex=index,activeView=index,mainActiveView=index,single=singleValue,cameraRoll=0,orbitGeneration=0,elementMode='object',shadingMode='solid',yaw,pitch,zoom,panX,panY,orbitPivot,orbitOffset,orbitDepth;
 const frameViewKind=i=>i,defaultViewShadings=['solid','isoparms','isoparms','isoparms'],viewShadingNames=['solid','wireframe','solid-wire','isoparms','solid-isoparms'],viewShadings=defaultViewShadings.slice(),window={dispatchEvent(){}},CustomEvent=class{},renderViews=()=>{};
 const captureCamera=()=>[yaw,pitch,zoom,panX,panY,...orbitPivot,...orbitOffset,orbitDepth];
 function restoreCamera(v){[yaw,pitch,zoom,panX,panY]=v;orbitPivot=v.slice(5,8);orbitOffset=v.slice(8,11);orbitDepth=v[11];}
 `+source+String.raw`
 const viewStates=[raw.slice(),defaultCamera(1),defaultCamera(2),defaultCamera(3)];restoreCamera(viewStates[index]);if(changed)viewShadings[0]='wireframe';
 const perspective=()=>viewIndex===0?captureCamera():viewStates[0],eye=()=>{const v=perspective();return inverseView([-v[3]-v[8],-v[4]-v[9],3.2-v[10]],v[0],v[1],0).map((x,k)=>x/scene.scale+scene.center[k]);};
 return {save:nativeCamera,valid:validNativeCamera,eye,raw:perspective,project:p=>{const v=perspective(),q=rotatePoint(p.map((x,k)=>(x-scene.center[k])*scene.scale),v[0],v[1],0),z=3.2-q[2]-v[10];return [(q[0]+v[8]+v[3])/z,(q[1]+v[9]+v[4])/z];},point:p=>{const v=perspective(),e=eye(),q=inverseView(p,v[0],v[1],0);return q.map((x,k)=>e[k]+x/scene.scale);},load:(record,next)=>{scene=structuredClone(next);applyNativeCamera(record);},active:()=>viewIndex,shading:()=>viewShadings.slice()};
 `).bind(null,await loadActualBrowserFrameWasmCore());
 const close=(a,b,epsilon=1e-8)=>assert.ok(a.length===b.length&&a.every((v,k)=>Math.abs(v-b[k])<=epsilon*Math.max(1,Math.abs(v),Math.abs(b[k]))),JSON.stringify({a,b}));
 let maxProjectionError=0;const at=performance.now();
 for(let i=0;i<32;i++){
  const initial={center:[i*137-700,Math.sin(i)*900,500-i*83],scale:.01154700538*10**(i%5-2)},next={center:[300-i*29,200+i*47,-650+i*97],scale:initial.scale*(.31+(i%7)*.43)},raw=[-2+i*.13,-1.1+(i%9)*.23,.5+(i%5)*.4,.17*(i%3),-.29*(i%4),.3+i*.1,-.6+i*.03,.9-i*.02,-.7-i*.01,.2+i*.03,-1.4+(i%3)*.2,2.8+i*.1],index=i%4,f=create(initial,raw,index,index===0,i%3===1),points=[[-.3,.2,-2],[.7,-.5,-3],[0,0,-1],[-1,.8,-4],[.2,.3,-7]].map(f.point),before=points.map(f.project),eye=f.eye(),record=f.save();
  check('Case '+i+' records world eye, pivot, pan and depth from perspective view 0',()=>{assert.ok(f.valid(record));assert.ok([12,23,27].includes(record.length));close([...record.slice(8,11)],eye);close([...record.slice(5,8)],raw.slice(5,8).map((x,k)=>x/initial.scale+initial.center[k]));close([record[3],record[4],record[11]],[raw[3],raw[4],raw[11]].map(x=>x/initial.scale));close([...record.slice(0,3)],raw.slice(0,3));assert.equal(f.active(),index);});
  f.load(record,next);const after=points.map(f.project);for(let k=0;k<before.length;k++)for(let a=0;a<2;a++)maxProjectionError=Math.max(maxProjectionError,Math.abs(after[k][a]-before[k][a]));
  check('Case '+i+' changes normalization without changing projections or persisted camera',()=>{after.forEach((p,k)=>close(p,before[k],1e-7));close(f.eye(),eye);assert.deepEqual([...f.save().slice(0,12)],[...record.slice(0,12)]);close([...f.save()], [...record],1e-7);assert.equal(f.active(),index);});
 }
 const ms=performance.now()-at;timings.push({name:'32 complete camera encode/decode cycles and 160 world projections',ms,limit:200});check('Camera persistence metadata stays below its completed CPU budget',()=>assert.ok(ms<200));
 check('Validation rejects malformed records before camera mutation',()=>{const f=create({center:[0,0,0],scale:1},[-.7,.5,1,0,0,0,0,0,0,0,0,3.2],0,true,false),v=[...f.save()];for(const bad of [v.slice(0,11),[...v,1],v.map((x,i)=>i===8?NaN:x),v.map((x,i)=>i===11?0:x)])assert.ok(!f.valid(bad));});
 check('Negative control proves normalized legacy coordinates fail the world-space contract',()=>{const initial={center:[0,0,0],scale:.01},f=create(initial,[-.7,.5,1,0,0,0,0,0,0,0,0,3.2],0,true,false),point=[10,20,30],before=f.project(point),old=f.raw();f.load(old,{center:[50,50,50],scale:.04});assert.ok(f.project(point).some((v,k)=>Math.abs(v-before[k])>.01));});
 return{pass:true,checks,timings,maxProjectionError};
 }catch(e){return{pass:false,checks,timings,error:e.stack};}
}
  return {cameraHashCoordinateChecks};
})();
export {cameraHashCoordinateChecks};

// --- spline-palette.mjs ---
const {checkCageUniformColors, splinePaletteCPUChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  function checkCageUniformColors(html){
 const block=extractBetween(html,'const splineUniformValues=','function drawSplineDisplays(');
 const colors=[],[write,tangent]=Function('renderer',block+';return [writeSplineDisplayFrame,splineTangentColor];')({device:{queue:{writeBuffer:(_,offset,data)=>colors.push(Array.from(data.slice(16)))}}});
 const frame=new Float64Array([1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]),buffer={},tint=[.35,.28,.21,1];
 write(buffer,frame);write(buffer,frame,tint);write(buffer,frame,[...tint]);write(buffer,frame);write({},frame,tangent);
 assert.deepEqual(colors,[[.18095,.3542,.4158,1],tint,[.18095,.3542,.4158,1],[.435,.51,.565,1]].map(c=>c.map(Math.fround)));
 return true;
}
async function splinePaletteCPUChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 const check=(name,pass)=>{assert.ok(pass,name);checks.push({name,pass:true});};
 const highlight=Function('return ('+extractFunction(html,'splineWireHighlightWGSL')+')')(),shader=highlight('paletteEdges');
 check('Cage uniforms update tint independently of the transform and retain the editing palette',checkCageUniformColors(html));
 check('Native surface, transparent and fallback line shaders share the same cyan',!html.includes('.1645,.322,.378')&&shader.includes('vec3f(.18095,.3542,.4158)')&&countCode(html,'splineWireHighlightWGSL("splineEdges")')===2&&hasCode(html,'splineWireHighlightWGSL("splineWireEdges")')&&html.includes('pack4x8unorm(vec4f(.18095,.3542,.4158,1))'));
 const old=[.1645,.322,.378],next=[.18095,.3542,.4158],y=v=>v[0]*.2126+v[1]*.7152+v[2]*.0722;
 check('Cage RGB luminance increased by ten percent',y(next)/y(old)>1.099&&y(next)/y(old)<1.101&&next[0]<next[1]&&next[1]<next[2]);
 check('Selected and hovered edges keep their distinct bright green colors',html.includes('vec4f(.396,.929,.525,1)')&&html.includes('vec4f(.541,1,.671,1)')&&shader.includes('vec3f(.396,.929,.525)')&&shader.includes('vec3f(.541,1,.671)')&&shader.includes('(state&1u)!=0u')&&shader.includes('(state&2u)!=0u'));
 check('Point colors, tangent handles and shading icons remain unchanged',html.includes('vec4f(.659,.78,.863,1),vec4f(.349,.847,1,1)')&&/^\s*"ICO_SHADING_CAGE":.*#5ab1cf/m.test(html)&&/^\s*"ICO_SHADING_WIRE":.*#9a9a9a/m.test(html));
 return {pass:true,checks};
}
  return {checkCageUniformColors, splinePaletteCPUChecks};
})();
export {checkCageUniformColors, splinePaletteCPUChecks};

// --- spline-depth.mjs ---
const {splineCageShaderSource, splineDepthChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Source and CPU contracts only. No adapter is requested; this is not WGSL compilation.







const f=Math.fround,levels=2**24-1;
const depth=(z,n,far,bias=0,ortho=false)=>{z=f(z);n=f(n);far=f(far);const p=ortho?f(f(z-n)/f(far-n)):f(f(f(far*z)-f(n*far))/f(far-n)),w=ortho?1:z;return Math.round(f(f(p-f(f(bias)*w))/w)*levels);};
const lineOf=s=>s.slice(s.indexOf('@vertex fn line('),s.indexOf('@vertex fn point('));
const contract=s=>{const line=lineOf(s);assert.ok(line.includes('var p=project(vec3f(points[i*3u],points[i*3u+1u],points[i*3u+2u]));'));assert.ok(line.includes('return Out(p,vec2f(0),'));assert.ok(!/p(?:\.[xyzw]|\[)[^;]*=/.test(line));assert.ok(hasCode(s,"depthWriteEnabled:false,depthCompare:point===1?'always':'less-equal'"));};

async function splineCageShaderSource(html){
 const match=html.match(/const\s+CAMERA_RELATIVE_WGSL\s*=\s*`([\s\S]*?)`;/);assert.ok(match,'Missing reviewed camera helper');const helper=match[1];
 assert.equal(createHash('sha256').update(helper).digest('hex'),'caaa0268ee18b666e186c8beda691e21abbc0de606bf117d1b914a3c27b00a2a','Camera helper differs from reviewed source');
 const body=extractFunction(html,'ensureSplinePipelines');let code;
 const renderer={lineTargets:[],device:{createShaderModule:spec=>{assert.equal(spec.label,'spline cage display');code=spec.code;return spec;},createRenderPipelineAsync:async spec=>spec}};
 await Function('renderer','CAMERA_RELATIVE_WGSL','let splinePipelines=null,splinePipelinePromise=null;'+body+';return ensureSplinePipelines();')(renderer,helper);
 assert.equal(typeof code,'string');assert.ok(!code.includes('${'),'Unresolved cage shader interpolation');assert.equal(code.split(helper).length-1,1,'Cage shader must include the reviewed helper once');return code;
}

async function splineDepthChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');const checks=[],cases=[],timings=[],warnings=[];
 const check=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(error){checks.push({name,pass:false,error:error.stack});}};
 const body=extractFunction(html,'ensureSplinePipelines');let module,descriptors=[];const device={createShaderModule:o=>(module=o),createRenderPipelineAsync:async o=>(descriptors.push(o),o)},renderer={device,lineTargets:[{format:'bgra8unorm'}]};
 const helper=html.match(/const\s+CAMERA_RELATIVE_WGSL\s*=\s*`([\s\S]*?)`;/)?.[1];assert.ok(helper);
 const start=performance.now();await Function('renderer','CAMERA_RELATIVE_WGSL','let splinePipelines=null,splinePipelinePromise=null;'+body+';return ensureSplinePipelines();')(renderer,helper);timings.push({name:'Execute actual pipeline construction with inert device',ms:performance.now()-start,budgetMs:250});
 check('Native cage shader keeps geometric depth and less-equal testing',()=>contract(body));
 check('Native pipeline builder emits six unchanged roles, no additional depth pass/resource',()=>{assert.equal(descriptors.length,6);assert.equal(module.label,'spline cage display');for(let i=0;i<6;i++){const d=descriptors[i],point=i%3;assert.equal(d.vertex.entryPoint,point?'point':'line');assert.equal(d.depthStencil.format,'depth24plus');assert.equal(d.depthStencil.depthCompare,point===1?'always':'less-equal');assert.equal(d.primitive.topology,point?'triangle-list':'line-list');assert.equal(d.vertex.constants.orthographic,i>=3);}assert.ok(timings[0].ms<250);});
 check('Control-dot bias remains unchanged and is not included in this fix',()=>{assert.equal((body.match(/p\.z-=2e-6\*p\.w/g)||[]).length,1);assert.ok(body.slice(body.indexOf('@vertex fn point(')).includes('else{p.z-=2e-6*p.w;}'));});
 check('Opaque surfaces retain writes and precede original and replica cage draw',()=>{const r=extractFunction(html,'renderGeometry'),draw=extractFunction(html,'issueOpaqueMesh');assert.ok(hasCode(draw,'pass.drawIndexed(row.count)'));const issueAt=findCode(r,'issueOpaqueMesh(pass,opaqueMeshDraw(r,mesh),mesh)'),cageAt=findCode(r,'drawSplineDisplays(pass)');assert.ok(issueAt&&cageAt&&issueAt.start<cageAt.start);assert.ok(hasCode(html,"depthWriteEnabled:true,depthCompare:'less'"));const r2=extractFunction(html,'drawSplineDisplays')+'\n'+extractFunction(html,'encodeSplineDisplays');assert.ok(hasCode(r2,'group(pipelines[0],d.lines)')&&hasCode(r2,'pass.setBindGroup(0,cache.group);')&&hasCode(r2,'pass.draw(d.count)'));assert.ok(hasCode(r2,'scene.curveReplicas'));});
 check('Legacy 34-step and two-step pulls and disabled depth test fail source contracts',()=>{for(const bias of ['2e-6','1.1920929e-7'])assert.throws(()=>contract(body.replace('return Out(p,vec2f(0),color);',`p.z-=${bias}*p.w;return Out(p,vec2f(0),color);`)));assert.throws(()=>contract(replaceCode(body,"point===1?'always':'less-equal'","'always'")));});
 check('Fixed-ratio near/far and camera-distance sweep resolves ordinary front/rear pairs',()=>{for(const ratio of [5000,10000,100000])for(const far of [4,16,100,1000])for(const fraction of [.01,.1,.25,.5,.9]){const near=far/ratio,z=far*fraction,gap=z*.02,face=depth(z,near,far),rear=depth(z+gap,near,far),front=depth(z-gap,near,far),coplanar=depth(z,near,far);assert.ok(rear>=face&&front<=face);assert.equal(coplanar,face);cases.push({kind:'perspective fixed',ratio,near,far,z,gap,front,face,rear,coplanar,resolved:rear>face&&front<face,legacyRear:depth(z+gap,near,far,2e-6)});}assert.ok(cases.filter(c=>c.legacyRear<=c.face&&c.rear>c.face).length>=8);});
 check('Two-step thin-cover negative control leaks where zero lift remains occluded',()=>{for(const gap of [.005,.008]){const face=depth(8,.001,10),rear=depth(8+gap,.001,10),twoStep=depth(8+gap,.001,10,1.1920929e-7);assert.ok(rear>face&&twoStep<=face);cases.push({kind:'thin cover',near:.001,far:10,z:8,gap,face,rear,twoStep});}});
 check('Adaptive-near depth and orthographic depth retain front/rear order at distance',()=>{for(const z of [4,10,2500,100000])for(const ortho of [false,true]){const near=z*.6,far=z*1.4,gap=z*1e-5,face=depth(z,near,far,0,ortho),rear=depth(z+gap,near,far,0,ortho),front=depth(z-gap,near,far,0,ortho);assert.ok(front<face&&face<rear);cases.push({kind:ortho?'orthographic':'adaptive near',near,far,z,gap,face,rear,front});}});
 check('Large guide far with scene-safe close near retains local depth separation',()=>{for(const [near,far,z,gap]of [[1.12e-6,1020.001,.001,5e-6],[1.12e-6,1020.001,.005,5e-6],[1.12e-6,1020.001,.009,5e-6],[.0495,1020.05,.05,5e-6]]){const face=depth(z,near,far),rear=depth(z+gap,near,far),front=depth(z-gap,near,far);assert.ok(front<face&&face<rear);cases.push({kind:'scene-safe near under large guides',near,far,ratio:far/near,z,gap,front,face,rear});}const distantFace=depth(1000,1.12e-6,1020.001),distantRear=depth(1000.01,1.12e-6,1020.001);assert.equal(distantFace,distantRear);});
 check('Near/far clip boundaries remain geometric; no pull changes clip-space membership',()=>{for(const near of [.001,1,1465]){const far=near*10000;for(const ortho of [false,true]){assert.ok(depth(near*.99,near,far,0,ortho)<0);assert.equal(depth(near,near,far,0,ortho),0);assert.ok(Math.abs(depth(far,near,far,0,ortho)-levels)<=2);assert.ok(depth(far*1.01,near,far,0,ortho)>levels);}}});
 check('Coplanar and subprecision ties are explicitly unresolved, not reported as occluded',()=>{const face=depth(8,.001,10),same=depth(8,.001,10),subprecision=depth(8+1e-8,.001,10);assert.equal(face,same);assert.equal(face,subprecision);});
 check('Native dim palette and Enable artwork preserve shape and highlights',()=>{assert.ok(checkCageUniformColors(html));const entry=extractEntry(html,'"ICO_TREE_ENABLE":');const icon=JSON.parse(entry.slice(entry.indexOf(':')+1));assert.ok(icon.includes('width="9" height="9" rx="1" fill="#396d39"'));assert.ok(icon.includes('viewBox="0 0 16 16"'));assert.ok(!/(?:opacity|filter|transform)=/.test(icon));for(const s of ['vec4f(.396,.929,.525,1)','vec4f(.541,1,.671,1)'])assert.ok(hasCode(html,s));});
 check('100000 float32 projections fit completed CPU budget',()=>{const start=performance.now();let sum=0;for(let i=0;i<100000;i++)sum+=depth(4+(i%100)/100,.001,10);const ms=performance.now()-start;assert.ok(Number.isFinite(sum)&&ms<500);timings.push({name:'100000 float32 projections',ms,budgetMs:500});});
 check('Clipping planes preserve scene-safe close near formula',()=>{
  const clipFn=extractFunction(html,'calculateClippingPlanes');
  assert.ok(hasCode(clipFn,'return [orthographic?front:Math.min(Math.max(back/10000,front-padding),sceneNear),back];'));
 });
 return {pass:checks.every(c=>c.pass),indexSHA256:createHash('sha256').update(html).digest('hex'),checks,cases,timings,warnings,shaderValidation:'Source contract and inert builder validated. No WGSL compiler or GPU executed.'};
}
  return {splineCageShaderSource, splineDepthChecks};
})();
export {splineCageShaderSource, splineDepthChecks};

// --- spline-shader-source-contract.mjs ---
const {splineShaderSourceContractChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  // CPU-only assembly of the actual native cage shader helper. No Playwright or GPU execution.







async function splineShaderSourceContractChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');
 const checks=[],timings=[],check=async(name,fn)=>{try{await fn();checks.push({name,pass:true});}catch(error){checks.push({name,pass:false,error:error.stack});}};
 let code;
 await check('Actual builder emits complete reviewed shader with no unresolved template expressions',async()=>{code=await splineCageShaderSource(html);assert.ok(code.includes('fn frameCameraRelative('));assert.ok(code.includes('@vertex fn line('));assert.ok(code.includes('@vertex fn point('));assert.ok(!code.includes('${'));});
 await check('Raw template extraction retains unresolved helper and differs from assembled shader',async()=>{const body=extractFunction(html,'ensureSplinePipelines'),raw=body.match(/code\s*:\s*`([\s\S]*?)`/)[1];assert.ok(raw.includes('${CAMERA_RELATIVE_WGSL}'));assert.notEqual(raw,code);});
 await check('Missing and mutated reviewed helper fail before native compilation',async()=>{const missing=html.replace(/const\s+CAMERA_RELATIVE_WGSL\s*=\s*`[\s\S]*?`;/,'');assert.notEqual(missing,html);await assert.rejects(()=>splineCageShaderSource(missing),/Missing reviewed camera helper/);const mutated=html.replace('relative[3].z=rotation[3].z-3.2;','relative[3].z=rotation[3].z-3.1;');assert.notEqual(mutated,html);await assert.rejects(()=>splineCageShaderSource(mutated),/differs from reviewed source/);});
 await check('Escaped unresolved helper interpolation fails instead of reaching a relaxed compile check',async()=>{const body=extractFunction(html,'ensureSplinePipelines'),escaped=body.replace('${CAMERA_RELATIVE_WGSL}','\\${CAMERA_RELATIVE_WGSL}');assert.notEqual(body,escaped);await assert.rejects(()=>splineCageShaderSource(html.replace(body,escaped)),/Unresolved cage shader interpolation/);});
 await check('Current runtime builder body is authoritative, not a hand-copied substitute shader',async()=>{const witness='// SOURCE_ASSEMBLY_WITNESS\n',changed=html.replace('@vertex fn line(',witness+'@vertex fn line(');assert.notEqual(changed,html);assert.ok((await splineCageShaderSource(changed)).includes(witness));assert.ok(!code.includes(witness));});
 await check('Ten completed actual-builder assemblies fit 250ms CPU budget',async()=>{const start=performance.now();for(let i=0;i<10;i++)await splineCageShaderSource(html);const ms=performance.now()-start;timings.push({name:'Ten actual cage shader source assemblies',ms,budgetMs:250});assert.ok(ms<250);});
 return {pass:checks.every(c=>c.pass),checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),assembledShaderSHA256:code&&createHash('sha256').update(code).digest('hex'),native:false};
}
  return {splineShaderSourceContractChecks};
})();
export {splineShaderSourceContractChecks};

// --- polygon-line-mask.mjs ---
const {maskPixelCoordinates, projectMaskPoints, polygonLineMask} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Compare the actual shaded result with Solid at the identical camera. This
// includes antialiased polygon edges without treating shaded surfaces as lines.
function maskPixelCoordinates(mask,rect,screens){
 return screens.map(([x,y])=>[(x-rect.left)*mask.width/rect.width,(y-rect.top)*mask.height/rect.height]);
}
async function projectMaskPoints(page,mask,points){
 const {screens,rect}=await page.evaluate(points=>{const r=frameEngine.pluginView().rect;return {screens:points.map(p=>frameEngine.pluginProject(p)),rect:{left:r.left,top:r.top,width:r.width,height:r.height}};},points);
 return maskPixelCoordinates(mask,rect,screens);
}
async function polygonLineMask(page){
 const capture=phase=>page.evaluate(async phase=>{
  await frameEngine.draw(true);const r=frameEngine.renderer,d=r.device,width=r.width,height=r.height,stride=Math.ceil(width*4/256)*256,read=d.createBuffer({size:stride*height,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
  try{const e=d.createCommandEncoder();e.copyTextureToBuffer({texture:r.cachedColor},{buffer:read,bytesPerRow:stride},[width,height]);d.queue.submit([e.finish()]);await read.mapAsync(GPUMapMode.READ);const bytes=new Uint8Array(read.getMappedRange());if(phase==='lines'){window.__polygonLineCapture={bytes:bytes.slice(),draws:JSON.parse(document.querySelector('#frame-engine-canvas').dataset.surfaceLines||'null')};return;}
   const lines=window.__polygonLineCapture,pixels=[];for(let y=0;y<height;y++)for(let x=0;x<width;x++){const i=y*stride+x*4;if([0,1,2].some(k=>Math.abs(bytes[i+k]-lines.bytes[i+k])>8))pixels.push(y*width+x);}return {width,height,pixels,draws:lines.draws};
  }finally{read.unmap();read.destroy();}
 },phase);
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),shading=(await call('view.set')).shading;
 try{await capture('lines');await call('view.set',{shading:'solid'});await page.waitForFunction(()=>!frameEngine.renderer.materialState?.pending.size);return await capture('solid');}
 finally{await page.evaluate(()=>delete window.__polygonLineCapture);await call('view.set',{shading});}
}
  return {maskPixelCoordinates, projectMaskPoints, polygonLineMask};
})();
export {maskPixelCoordinates, projectMaskPoints, polygonLineMask};

// --- polygon-line-mask-contract.mjs ---
const {polygonLineMaskContractChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  function polygonLineMaskContractChecks(){
 const checks=[],test=(name,mask,rect,screens,expected)=>{const before=structuredClone(screens);assert.deepEqual(maskPixelCoordinates(mask,rect,screens),expected);assert.deepEqual(screens,before);checks.push({name,pass:true});};
 const rect={left:180,top:24,width:800,height:600},points=[[180,24],[280,174],[980,624]];
 test('DPR1 subtracts viewport origin',{width:800,height:600},rect,points,[[0,0],[100,150],[800,600]]);
 test('DPR2 maps CSS points into the physical mask',{width:1600,height:1200},rect,points,[[0,0],[200,300],[1600,1200]]);
 test('Fractional density follows actual backing dimensions',{width:1200,height:900},rect,points,[[0,0],[150,225],[1200,900]]);
 test('Independent horizontal and vertical backing scales',{width:1600,height:900},rect,points,[[0,0],[200,225],[1600,900]]);
 test('Negative viewport coordinates remain valid',{width:800,height:600},{left:-300,top:-200,width:400,height:300},[[-250,-125]],[[100,150]]);
 test('Outside probes remain outside instead of clamping onto a visible edge',{width:1600,height:1200},rect,[[179,23],[981,625]],[[-2,-2],[1602,1202]]);
 const correct=maskPixelCoordinates({width:1600,height:1200},rect,[[280,174]])[0];assert.notDeepEqual(correct,[280,174]);assert.notDeepEqual(correct,[560,348]);checks.push({name:'Negative controls reject CSS indexing and scaling without viewport translation',pass:true});
 assert.deepEqual(physicalPixelNeighborhoods([[280,174]],rect,{width:1600,height:1200}),[[279.5,173.5],[280,173.5],[280.5,173.5],[279.5,174],[280,174],[280.5,174],[279.5,174.5],[280,174.5],[280.5,174.5]]);checks.push({name:'DPR2 diagnostic neighborhoods visit adjacent physical pixels without gaps',pass:true});
 assert.deepEqual(physicalPixelNeighborhoods([[280,174]],rect,{width:800,height:600}),[[279,173],[280,173],[281,173],[279,174],[280,174],[281,174],[279,175],[280,175],[281,175]]);checks.push({name:'DPR1 diagnostic neighborhoods retain their original samples',pass:true});
 assert.notDeepEqual(physicalPixelNeighborhoods([[280,174]],rect,{width:1600,height:1200}),physicalPixelNeighborhoods([[280,174]],rect,{width:800,height:600}));checks.push({name:'Negative control rejects a CSS-pixel grid that skips DPR2 neighbours',pass:true});
 return {pass:true,checks,scope:'CPU physical-pixel coordinate contract; native pixels and visibility remain separate hardware gates'};
}
  return {polygonLineMaskContractChecks};
})();
export {polygonLineMaskContractChecks};

// --- corner-screenshot-evidence.mjs ---
const {representativeCorner, cornerScreenshotName, captureCornerEvidence, createCornerScreenshotCapture} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Test-only evidence. No scene, camera, API, shader or acceptance changes.



const representativeCorner=c=>c.distance===1000&&c.yaw===0&&c.phase===0;
function cornerScreenshotName(c){
 if(!representativeCorner(c)||!['uncovered','covered'].includes(c.visibility)||!Number.isFinite(c.dpr)||c.dpr<=0)throw Error('Invalid representative corner screenshot');
 return `spline-corner-dpr${c.dpr}-d1000-yaw0-phase0-${c.visibility}.png`;
}
async function captureCornerEvidence(page,captureScreenshot,caseInfo,visibility,now=()=>performance.now()){
 if(!captureScreenshot||!representativeCorner(caseInfo))return null;
 const started=now(),state=await page.evaluate(()=>({dpr:window.devicePixelRatio,backing:[frameEngine.renderer.width,frameEngine.renderer.height],frameId:frameEngine.renderer.lastFrameRaw?.id??null})),info={...caseInfo,visibility,...state},receipt=await captureScreenshot(info);
 return {...info,...receipt,elapsedMs:now()-started};
}
function createCornerScreenshotCapture(page,output){return async info=>{
 const name=cornerScreenshotName(info);await mkdir(output,{recursive:true});const bytes=await page.screenshot({path:fileURLToPath(new URL(name,output))});
 return {file:name,bytes:bytes.length,sha256:createHash('sha256').update(bytes).digest('hex')};
};}
  return {representativeCorner, cornerScreenshotName, captureCornerEvidence, createCornerScreenshotCapture};
})();
export {representativeCorner, cornerScreenshotName, captureCornerEvidence, createCornerScreenshotCapture};

// --- corner-screenshot-contract.mjs ---
const {cornerScreenshotContractChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function cornerScreenshotContractChecks(){
 const checks=[],check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 await check('Exactly the declared representative case is eligible, at actual DPR 1 and 2',async()=>{for(const dpr of [1,2]){const requests=[],page={evaluate:async()=>({dpr,backing:[1000*dpr,760*dpr],frameId:12})};for(const distance of [400,1000,2500])for(const yaw of [-.3,0,.3])for(const phase of [0,.5])for(const visibility of ['uncovered','covered'])await captureCornerEvidence(page,async info=>{requests.push(info);return {file:cornerScreenshotName(info),bytes:10,sha256:'mock'};},{distance,yaw,pitch:0,phase},visibility);assert.equal(requests.length,2);assert.deepEqual(requests.map(r=>r.visibility),['uncovered','covered']);assert.ok(requests.every(r=>r.dpr===dpr&&representativeCorner(r)));assert.equal(requests[0].backing[0],1000*dpr);}});
 await check('Evidence duration is explicit and measured independently of surrounding work',async()=>{let time=100;const r=await captureCornerEvidence({evaluate:async()=>({dpr:2})},async()=>{time+=73;return {file:'mock.png'};},{distance:1000,yaw:0,phase:0},'uncovered',()=>time);assert.equal(r.elapsedMs,73);assert.equal(r.file,'mock.png');});
 await check('Disabled capture does no page work; capture failure remains a failure',async()=>{assert.equal(await captureCornerEvidence({evaluate:()=>{throw Error('unexpected read');}},null,{distance:1000,yaw:0,phase:0},'uncovered'),null);await assert.rejects(captureCornerEvidence({evaluate:async()=>({dpr:1})},async()=>{throw Error('capture failed');},{distance:1000,yaw:0,phase:0},'uncovered'),/capture failed/);});
 await check('Naming rejects wrong case, unknown phase and invalid DPR',()=>{for(const c of [{distance:400,yaw:0,phase:0,visibility:'uncovered',dpr:1},{distance:1000,yaw:0,phase:.5,visibility:'covered',dpr:2},{distance:1000,yaw:0,phase:0,visibility:'other',dpr:1},{distance:1000,yaw:0,phase:0,visibility:'covered',dpr:NaN}])assert.throws(()=>cornerScreenshotName(c));assert.equal(cornerScreenshotName({distance:1000,yaw:0,phase:0,visibility:'covered',dpr:2}),'spline-corner-dpr2-d1000-yaw0-phase0-covered.png');});
 return {pass:true,checks,native:false,note:'Behavioral helper contract only. No screenshot or GPU run was performed.'};
}
  return {cornerScreenshotContractChecks};
})();
export {cornerScreenshotContractChecks};

// --- diagnostic-pixels-contract.mjs ---
const {diagnosticPixelsContractChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  const sha=b=>createHash('sha256').update(b).digest('hex');
async function diagnosticPixelsContractChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');
 const checks=[],timings=[];
 const check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 const catalogue=Function(extractStatement(html,'const commandCatalog=')+';return commandCatalog;')();
 const points=catalogue['diagnostics.pixels'][2].properties.points;
 assert.deepEqual(points.items,{type:'array',items:{type:'number'},maxItems:2,minItems:2});
 const apiLimit=points.maxItems;
 const bind=limit=>assert.equal(limit,apiLimit,'Test helper must match the actual shipped diagnostics.pixels maximum');
 await check('Batch maximum is bound to unchanged native schema maximum 64',()=>{bind(DIAGNOSTIC_PIXEL_LIMIT);assert.equal(apiLimit,64);for(const limit of [65,128,153])assert.throws(()=>bind(limit));});
 const mock=(limit=apiLimit)=>{const calls=[];let active=0,peak=0;return {calls,peak:()=>peak,async call(name,args){assert.equal(name,'diagnostics.pixels');assert.ok(args.points.length<=limit,'Request exceeds actual native pixel schema');active++;peak=Math.max(peak,active);calls.push(args);await Promise.resolve();active--;return {colors:args.points.map(p=>[p[0],p[1],17,255])};}};};
 await check('Empty, boundary, 153-point and large reads preserve exact order/options without mutating input',async()=>{for(const count of [0,1,25,48,64,65,128,153,257,4096]){const m=mock(),points=Array.from({length:count},(_,i)=>[i,-i]),before=JSON.stringify(points),r=await readDiagnosticPixels(m.call.bind(m),points,{presentation:true});assert.deepEqual(r.colors,points.map(p=>[p[0],p[1],17,255]));assert.equal(JSON.stringify(points),before);assert.ok(m.calls.every(c=>c.points.length>0&&c.points.length<=64&&c.presentation===true));assert.equal(m.calls.length,Math.ceil(count/64));assert.ok(m.peak()<=1);if(count===153)assert.deepEqual(m.calls.map(c=>c.points.length),[64,64,25]);}});
 await check('Direct oversized >64 request is rejected by the native schema mock',async()=>{const m=mock(),points=Array.from({length:153},(_,i)=>[i,0]);await assert.rejects(m.call('diagnostics.pixels',{points}),/exceeds actual native pixel schema/);});
 await check('Incomplete/missing response rejects instead of silently shortening a mask',async()=>{for(const result of [{colors:[]},{colors:null},{}])await assert.rejects(readDiagnosticPixels(async()=>result,[[1,2]]),/incomplete batch/);});
 await check('A failed second batch prevents a partial success and stops later requests',async()=>{let calls=0;await assert.rejects(readDiagnosticPixels(async(_,{points})=>{if(++calls===2)throw Error('deliberate second-batch failure');return {colors:points.map(()=>[0,0,0,255])};},Array.from({length:153},(_,i)=>[i,0])),/deliberate/);assert.equal(calls,2);});
 await check('1000 complete 153-point mock reads stay within 500 ms CPU budget',async()=>{const points=Array.from({length:153},(_,i)=>[i,0]),call=async(_,{points})=>({colors:points.map(p=>[p[0],0,0,255])}),start=performance.now();for(let i=0;i<1000;i++)assert.equal((await readDiagnosticPixels(call,points)).colors.length,153);const ms=performance.now()-start;timings.push({name:'1000 complete 153-point mock reads',ms,budgetMs:500});assert.ok(ms<500);});
 return {pass:true,checks,timings,apiLimit,indexSHA256:sha(html),native:false};
}
  return {diagnosticPixelsContractChecks};
})();
export {diagnosticPixelsContractChecks};

export const cameraLinesCpuStages = [
  {id: "perspectiveClippingCPU", run: perspectiveClippingChecks},
  {id: "cameraAnimationNavigation", run: cameraAnimationNavigationChecks},
  {id: "cameraRelativeDepthCPU", run: cameraRelativeDepthChecks},
  {id: "cameraViewState", run: cameraViewStateChecks},
  {id: "cameraHashCoordinates", run: cameraHashCoordinateChecks},
  {id: "splinePaletteCPU", run: splinePaletteCPUChecks},
  {id: "splineDepthCPU", run: splineDepthChecks},
  {id: "splineShaderSourceContractCPU", run: splineShaderSourceContractChecks},
  {id: "polygonLineMaskCPU", run: polygonLineMaskContractChecks},
  {id: "cornerScreenshotContractCPU", run: cornerScreenshotContractChecks},
  {id: "diagnosticPixelsContractCPU", run: diagnosticPixelsContractChecks},
];

export const cameraLinesCpuChecks = (options = {}) => runCPUSuite("camera-lines-cpu", cameraLinesCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("camera-lines-cpu", cameraLinesCpuStages, {cli: true, reportFile: "camera-lines-cpu.json"}));
}
