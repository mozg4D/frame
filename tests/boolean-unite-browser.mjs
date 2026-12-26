import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript, pluginEnabled} from "./test-policy.mjs";
import {mkdir, writeFile, readFile, access} from "node:fs/promises";
import {join, basename, resolve} from "node:path";
import {root, launch, ready} from "../tools/browser.mjs";
import assert from "node:assert/strict";
import {fileURLToPath} from "node:url";
import vm from "node:vm";
import {createHash} from "node:crypto";
import {physicalPixelNeighborhoods} from "./view-suite.js";
import {surfaceDeviation} from "./boolean-unite-cpu.mjs";
import {upperToolbarChecks} from "./file-io-browser.mjs";
import {box} from "./box-fixture.mjs";
import {loadFrameWasm} from "../native/wasm/frame_wasm_loader.mjs";

// --- engineering-fixtures.mjs ---
const {revolve, engineeringFixtures, binarySTL} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Deterministic engineering STL fixtures: independent analytic meshes, no Frame generators.
function revolve(profile,steps=64){
 const vertices=[],indices=[];for(const [r,y]of profile)for(let i=0;i<steps;i++){const t=i/steps*Math.PI*2;vertices.push(r*Math.cos(t),y,r*Math.sin(t));}
 const tri=(a,b,c)=>{const p=vertices.slice(a*3,a*3+3),q=vertices.slice(b*3,b*3+3),r=vertices.slice(c*3,c*3+3),u=q.map((x,k)=>x-p[k]),v=r.map((x,k)=>x-p[k]);if(Math.hypot(u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0])>1e-9)indices.push(a,b,c);};
 for(let j=0;j<profile.length;j++)for(let i=0;i<steps;i++){const a=j*steps+i,b=j*steps+(i+1)%steps,c=((j+1)%profile.length)*steps+(i+1)%steps,d=((j+1)%profile.length)*steps+i;tri(a,b,c);tri(a,c,d);}return {vertices,indices};
}
function prism(contour,depth){
 const vertices=contour.flatMap(([x,y])=>[x,y,-depth/2]).concat(contour.flatMap(([x,y])=>[x,y,depth/2])),indices=[],n=contour.length,left=Array.from({length:n},(_,i)=>i),cross=(a,b,c)=>(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
 for(let guard=0;left.length>2&&guard<n*n;guard++)for(let j=0;j<left.length;j++){const a=left[(j+left.length-1)%left.length],b=left[j],c=left[(j+1)%left.length];if(cross(contour[a],contour[b],contour[c])<=0)continue;const inside=left.some(k=>![a,b,c].includes(k)&&cross(contour[a],contour[b],contour[k])>=0&&cross(contour[b],contour[c],contour[k])>=0&&cross(contour[c],contour[a],contour[k])>=0);if(inside)continue;indices.push(a,c,b,a+n,b+n,c+n);left.splice(j,1);break;}
 if(left.length>2)throw Error('Fixture triangulation failed');for(let a=0;a<n;a++){const b=(a+1)%n;indices.push(a,b,b+n,a,b+n,a+n);}return {vertices,indices};
}
function engineeringFixtures(){return [
 ['mounting-block',prism([[-40,-25],[40,-25],[40,25],[-40,25]],30)],
 ['tapered-bracket',prism([[-40,-30],[40,-30],[15,30],[-20,30]],20)],
 ['L-bracket',prism([[0,0],[70,0],[70,12],[12,12],[12,60],[0,60]],18)],
 ['chamfered-plate',prism([[-30,-30],[30,-30],[40,-20],[40,20],[30,30],[-30,30],[-40,20],[-40,-20]],12)],
 ['dowel-pin',revolve([[0,-40],[12,-40],[12,40],[0,40]])],
 ['taper-pin',revolve([[0,-35],[18,-35],[9,35],[0,35]])],
 ['bearing-sleeve',revolve([[10,-25],[18,-25],[18,25],[10,25]])],
 ['washer',revolve([[10,-3],[30,-3],[30,3],[10,3]])],
 ['stepped-shaft',revolve([[0,-50],[12,-50],[12,-10],[22,-10],[22,15],[14,15],[14,50],[0,50]])],
 ['flanged-bushing',revolve([[10,-30],[18,-30],[18,15],[32,15],[32,25],[10,25]])],
 ['belt-pulley',revolve([[8,-18],[28,-18],[28,-12],[22,-7],[22,7],[28,12],[28,18],[8,18]])],
 ['hex-spacer',revolve([[8,-20],[24,-20],[24,20],[8,20]],6)]
 ].map(([name,mesh])=>({name,...mesh}));}
function binarySTL({vertices,indices}){const bytes=Buffer.alloc(84+indices.length/3*50);bytes.writeUInt32LE(indices.length/3,80);for(let f=0;f<indices.length/3;f++)for(let j=0;j<3;j++){const i=indices[f*3+j];for(let k=0;k<3;k++)bytes.writeFloatLE(vertices[i*3+k],96+f*50+j*12+k*4);}return bytes;}
  return {revolve, engineeringFixtures, binarySTL};
})();
export {revolve, engineeringFixtures, binarySTL};

// --- boolean-progress.mjs ---
const {booleanProgressOperation} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function booleanProgressOperation(page,name,fn,check){
 await page.evaluate(()=>{const start=performance.now();window.__booleanRows=[];window.__booleanObserver=new MutationObserver(()=>{const el=document.getElementById('frame-boolean-progress');if(!el)return;const r=el.getBoundingClientRect(),f=document.getElementById('frame-engine-host').getBoundingClientRect();__booleanRows.push({text:el.textContent,ms:performance.now()-start,top:r.top,statusTop:f.top+8,height:r.height});});__booleanObserver.observe(document.getElementById('frame-engine-host'),{subtree:true,childList:true,characterData:true});});
 const started=performance.now();let value;try{value=await fn();const ms=performance.now()-started,result=await page.evaluate(()=>({rows:__booleanRows,remaining:!!document.getElementById('frame-boolean-progress')}));check(name+' completed-operation latency',ms<45000,{ms,limit:45000});check(name+' delayed progress placement and cleanup',!result.remaining&&result.rows.every(r=>r.ms>=2900&&r.top===r.statusTop&&r.height<=20&&/^Boolean · .+ · [0-9]+s$/.test(r.text))&&(ms<3400||result.rows.length>0),{ms,...result});return {value,timing:{name,ms,limit:45000,progressUpdates:result.rows.length}};}finally{await page.evaluate(()=>{__booleanObserver.disconnect();delete window.__booleanObserver;delete window.__booleanRows;});}
}
  return {booleanProgressOperation};
})();
export {booleanProgressOperation};

// --- engineering.mjs ---
const {closedRevolve, engineeringChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  function closedRevolve(profile,segments){const input=revolve(profile,segments),vertices=[],map=new Map(),ids=[];for(let i=0;i<input.vertices.length;i+=3){const p=input.vertices.slice(i,i+3),key=p.map(v=>Math.round(v*1e6)).join(':');let id=map.get(key);if(id===undefined){id=vertices.length/3;map.set(key,id);vertices.push(...p);}ids.push(id);}const indices=[];for(let i=0;i<input.indices.length;i+=3){const tri=input.indices.slice(i,i+3).map(v=>ids[v]);if(new Set(tri).size===3)indices.push(...tri);}return {vertices,indices};}
async function engineeringChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name);};
 try{
  await mkdir(join(root,'tests/results/engineering'),{recursive:true});
  for(const f of engineeringFixtures()){
   const bytes=binarySTL(f);await writeFile(join(root,'tests/results/engineering',f.name+'.stl'),bytes);const state=await call('scene.open',{name:f.name+'.stl',base64:bytes.toString('base64')}),n=state.objects.find(n=>n.mesh),before=await call('diagnostics.mesh',{id:n.hash,geometry:true}),patch=await call('mesh.toSplinePatch',{id:n.hash}),after=patch.mesh?await call('diagnostics.mesh',{id:patch.hash,geometry:true}):null,extent=Math.max(...before.bounds.max.map((v,k)=>v-before.bounds.min[k])),volumeError=after?Math.abs(Math.abs(after.signedVolume)/Math.abs(before.signedVolume)-1):Infinity;
   check('STL recognition '+f.name,!patch.buildError&&patch.type==='spline_patch'&&patch.sources.length===1&&after?.finite&&after.indicesValid&&after.triangles>0&&volumeError<.08&&['min','max'].every(key=>before.bounds[key].every((v,k)=>Math.abs(v-after.bounds[key][k])<extent*.04)),{inputTriangles:before.triangles,outputTriangles:after?.triangles,volumeError,patch});
   await call('edit.history',{action:'undo'});const undo=await call('diagnostics.mesh',{id:n.hash,geometry:true});check('STL exact Undo '+f.name,undo.positionsSHA256===before.positionsSHA256&&undo.indicesSHA256===before.indicesSHA256);
  }
  // Two independently tessellated smooth engineering bodies, 786k input triangles.
  const profile=Array.from({length:129},(_,i)=>{const t=i/128*Math.PI;return [40*Math.sin(t),40*Math.cos(t)];}),mesh=closedRevolve(profile,1536),s=await call('scene.inspect');await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});
  const a=await call('mesh.create',mesh),b=await call('mesh.create',mesh);await call('scene.select',{ids:[b.hash]});await call('transform.set',{channel:'position',axis:0,value:30});let boolean;
  for(const op of ['union','subtract','intersect']){const run=await booleanProgressOperation(page,'Dense Boolean '+op,()=>!boolean?call('scene.create',{type:'boolean',inputs:[a.hash,b.hash],params:{op}}):call('scene.update',{id:boolean.hash,params:{op}}),check);boolean=run.value;timings.push(run.timing);const geometry=await call('diagnostics.mesh',{id:boolean.hash,geometry:true}),sphere=4/3*Math.PI*40**3,intersection=Math.PI*(4*40+30)*(2*40-30)**2/12,expected=op==='union'?2*sphere-intersection:op==='subtract'?sphere-intersection:intersection;
   check('Heavy surface Boolean '+op,!boolean.buildError&&boolean.evaluation?.report.trusted&&geometry.finite&&geometry.indicesValid&&Math.abs(Math.abs(geometry.signedVolume)/expected-1)<.07,{report:boolean.evaluation?.report,volume:geometry.signedVolume,expected});
   const topology=await page.evaluate(async hash=>{const {indices}=await frameEngine.readGeometry(hash),edges=new Map();for(let i=0;i<indices.length;i+=3)for(let k=0;k<3;k++){const a=indices[i+k],b=indices[i+(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b);edges.set(key,(edges.get(key)||0)+1);}return {bad:[...edges.values()].filter(v=>v!==2).length};},boolean.hash);check('Heavy surface Boolean closed topology '+op,topology.bad===0,topology);
  }
  await call('scene.delete',{ids:[boolean.hash]});const dense=closedRevolve(profile,1920),largeA=await call('mesh.create',dense),largeB=await call('mesh.create',dense);await call('scene.select',{ids:[largeB.hash]});await call('transform.set',{channel:'position',axis:0,value:300});const started=performance.now(),large=await call('scene.create',{type:'boolean',inputs:[largeA.hash,largeB.hash],params:{op:'union'}}),g=await call('diagnostics.mesh',{id:large.hash,geometry:true});
  check('Million triangle disjoint Boolean shares GPU path',!large.buildError&&large.evaluation?.report.backend==='webgpu-disjoint'&&large.evaluation.report.readbackBytes===0&&g.finite&&g.indicesValid,{report:large.evaluation?.report,wallMs:performance.now()-started,triangles:g.triangles});
  return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,error:e.stack};}
}
  return {closedRevolve, engineeringChecks};
})();
export {closedRevolve, engineeringChecks};

// --- boolean-gpu-grid.mjs ---
const {booleanGpuGridChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function booleanGpuGridChecks(page,{dense=false,rounds=1}={}){
  const checks=[],timings=[];
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+' '+JSON.stringify(detail));};
  const call=(name,args)=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const adapter=await page.evaluate(()=>{const a=frameEngine.renderer.device.adapterInfo;return {vendor:a.vendor,architecture:a.architecture,hardware:!a.isFallbackAdapter,dpr:devicePixelRatio};});
  const dpr=Number(process.env.FRAME_DPR||1);
  check('Hardware WebGPU at DPR '+dpr,adapter.hardware&&adapter.dpr===dpr,adapter);
  const rings=dense?128:48,steps=dense?1536:192;
  const profile=Array.from({length:rings+1},(_,i)=>[40*Math.sin(Math.PI*i/rings),40*Math.cos(Math.PI*i/rings)]);
  const mesh=closedRevolve(profile,steps);
  let a=await call('mesh.create',mesh),b=await call('mesh.create',mesh);
  await call('transform.apply',{ids:[b.hash],position:[30,0,0]});
  const paint=await call('material.create',{name:'Cutter'});
  await call('material.assign',{id:b.hash,material:paint.uid});
  await page.evaluate(()=>{
    window.__gridTest={worker:FrameGeometry.worker,enabled:false};
    FrameGeometry.worker=async function(op,args,transfers,session,progress,filter){
      if(op!=='boolean'||args.cmd!=='run')return __gridTest.worker(...arguments);
      __gridTest.filter=filter;
      async function failAllocation(boxes){
        const device=frameEngine.renderer.device,create=device.createBuffer;
        device.createBuffer=function(desc){
          if(desc.label==='Boolean occupancy grid'){__gridTest.failed=true;throw Error('Test grid allocation failure');}
          return create.call(this,desc);
        };
        try{return await filter(boxes);}finally{device.createBuffer=create;}
      }
      const dispatch=__gridTest.enabled==='fallback'?failAllocation:__gridTest.enabled?filter:null;
      const result=await __gridTest.worker(op,args,transfers,session,progress,dispatch);
      __gridTest.result=result;return result;
    };
  });
  try{
    const reference=new Map();let owner;
    async function run(op,enabled,layout='crossing'){
      await page.evaluate(enabled=>{__gridTest.enabled=enabled;__gridTest.result=null;},enabled);
      const started=performance.now();
      owner=owner?await call('scene.update',{id:owner.hash,params:{op}}):await call('scene.create',{type:'boolean',inputs:[a.hash,b.hash],params:{op}});
      const ms=performance.now()-started,report=owner.evaluation?.report;
      check(layout+' '+op+' '+(enabled?'GPU':'CPU')+' publishes within budget',!owner.buildError&&report?.trusted&&report.watertight&&ms<45000,{ms,error:owner.buildError,report:report?.postTransfer});
      check('Selected '+(enabled===true?'hybrid':'CPU')+' backend',report.backend===(enabled===true?'webgpu-grid-cpu':'frame-wasm-r6'),report.backend);
      if(layout==='coplanar')check('Coplanar patches enter the exact resolver',report.coplanarPairs>0,report.coplanarPairs);
      else check('Curved or contained operands skip the planar cache',report.coplanarPairs===0&&report.patchCacheMs===0,{pairs:report.coplanarPairs,ms:report.patchCacheMs});
      if(enabled===true&&layout==='contained')check('Containment survives an empty candidate set',report.gpuFilter.candidateTriangles===0,report.gpuFilter);
      const hashes=await page.evaluate(async()=>{
        const result=__gridTest.result;
        return Promise.all(['positions','indices','faceMaterials','seamPositions','seamIndices','displayEdges'].map(async k=>{
          const bytes=await crypto.subtle.digest('SHA-256',result[k]);
          return Array.from(new Uint8Array(bytes),v=>v.toString(16).padStart(2,'0')).join('');
        }));
      });
      const key=layout+' '+op;
      if(reference.has(key))assert.deepEqual(hashes,reference.get(key),key+' geometry, materials and seam bytes');
      else reference.set(key,hashes);
      timings.push({layout,op,backend:report.backend,ms,discoveryMs:report.discoveryMs,...report.gpuFilter});
      if(enabled===true&&layout==='crossing')check('GPU prunes crossing operands and returns only face bits',report.gpuFilter.candidateTriangles<report.gpuFilter.inputTriangles/2&&report.gpuFilter.readbackBytes===2*Math.ceil(mesh.indices.length/3/32)*4,report.gpuFilter);
    }
    for(let i=0;i<rounds;i++)for(const enabled of (i%2?[true,false]:[false,true]))for(const op of ['union','subtract','intersect'])await run(op,enabled);
    if(!dense){
      await run('subtract','fallback');
      check('GPU allocation failure completes through CPU',await page.evaluate(()=>__gridTest.failed));
      await call('transform.apply',{ids:[b.hash],position:[0,0,0],size:[32,32,32]});
      // Change the operation after the placement update to require a fresh evaluation.
      await run('union',false,'contained');
      for(const enabled of [false,true])for(const op of ['subtract','intersect'])await run(op,enabled,'contained');
      await call('scene.delete',{ids:[owner.hash]});owner=null;
      const block=engineeringFixtures()[0];
      function body(sphereX,blockX,blockY){
        const vertices=mesh.vertices.map((v,i)=>i%3===0?v+sphereX:v);
        const offset=vertices.length/3;
        return {vertices:vertices.concat(block.vertices.map((v,i)=>v+[blockX,blockY,0][i%3])),indices:mesh.indices.concat(block.indices.map(i=>i+offset))};
      }
      a=await call('mesh.create',body(-200,0,0));b=await call('mesh.create',body(200,15,10));
      for(const enabled of [false,true])for(const op of ['union','subtract','intersect'])await run(op,enabled,'coplanar');
    }
    const grid=await page.evaluate(async()=>{
      // Check fine-word boundaries, coarse cells, large/small operands in both
      // orders, zero-width boxes, and a non-multiple-of-32 final mask word.
      const points=Array.from({length:128},(_,i)=>[[i,(i*3)%128,i],[i,(i*3)%128,i]]);
      const spans=[[[31,0,0],[32,127,127]],[[63,0,0],[64,127,1]],[[95,0,0],[96,127,127]],...points.slice(28,68)];
      const pack=v=>v[0]+(v[1]<<7)+(v[2]<<14),boxes=rows=>Uint32Array.from(rows.flatMap(row=>row.map(pack)));
      const masks=await __gridTest.filter([boxes(points),boxes(spans)]);
      let overlaps=0,misses=0;
      for(const [a,p] of points.entries())for(const [b,s] of spans.entries())if(p[0].every((v,k)=>v<=s[1][k]&&s[0][k]<=p[1][k])){
        overlaps++;if(!(masks[0][a>>5]>>>(a&31)&1)||!(masks[1][b>>5]>>>(b&31)&1))misses++;
      }
      const pointCandidates=points.filter((_,i)=>masks[0][i>>5]>>>(i&31)&1).length;
      return {overlaps,misses,pointCandidates};
    });
    check('Every overlapping grid box survives in both operands',grid.overlaps>40&&!grid.misses&&grid.pointCandidates<128,grid);
    return {pass:true,checks,timings,adapter};
  }finally{await page.evaluate(()=>{FrameGeometry.worker=__gridTest.worker;delete window.__gridTest;});}
}
  return {booleanGpuGridChecks};
})();
export {booleanGpuGridChecks};

// --- boolean-isoparms.mjs ---
const {booleanIsoparmsChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function booleanIsoparmsChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));console.log('PASS '+name);};
 const measure=async(name,fn)=>{const start=performance.now(),result=await fn(),ms=performance.now()-start;timings.push({name,ms,limit:5000});check(name+' completes within 5 s',ms<5000,{ms});return result;};
 const display=async(hash,label,length)=>{
  const stats=await page.evaluate(async hash=>{
   const mesh=frameEngine.scene.meshes.find(m=>m.hashId===hash),d=frameEngine.splineDisplays.get(hash),{vertices:p,indices:ix}=await frameEngine.readGeometry(hash),key=(a,b)=>[a.join(','),b.join(',')].sort().join('|'),edges=new Set();
   for(let i=0;i<ix.length;i+=3)for(let k=0;k<3;k++)edges.add(key(Array.from(p.subarray(ix[i+k]*3,ix[i+k]*3+3)),Array.from(p.subarray(ix[i+(k+1)%3]*3,ix[i+(k+1)%3]*3+3))));
   let missing=0,diagonals=0,length=0;const values=d?.lineValues||[];
   for(let i=0;i<values.length;i+=6){const a=Array.from(values.slice(i,i+3)),b=Array.from(values.slice(i+3,i+6));if(!edges.has(key(a,b)))missing++;if(a.filter((v,k)=>v!==b[k]).length!==1)diagonals++;length+=Math.hypot(...a.map((v,k)=>v-b[k]));}
   return {segments:values.length/6,missing,diagonals,length,storage:mesh.paged?'texture':'buffer'};
  },hash);
  check(label+' preserves the complete canonical cage without triangulation',stats.segments>0&&stats.missing===0&&stats.diagonals===0&&Math.abs(stats.length-length)<1e-5,stats);return stats;
 };
 const pixels=async(hash,label)=>{
  await call('scene.select',{ids:[]});await page.mouse.move(5,5);await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms',focus:hash});await call('diagnostics.frame',{frames:2});
  const observed=await page.evaluate(hash=>{const r=frameEngine.renderer,rect=frameEngine.pluginView().rect,m=frameEngine.scene.meshes.find(m=>m.hashId===hash),w=m?.frameWords?.[19]||0,tint=w?[w&255,(w>>8)&255,(w>>16)&255]:[46,90,106];return {tint,screens:[[40,65,20],[100,65,20],[70,30,20],[70,100,20]].map(p=>frameEngine.pluginProject(p)),rect:{width:rect.width,height:rect.height},backing:{width:r.width,height:r.height}};},hash),points=physicalPixelNeighborhoods(observed.screens,observed.rect,observed.backing),{colors}=await call('diagnostics.pixels',{points}),visible=Array.from({length:4},(_,i)=>colors.slice(i*9,i*9+9).some(c=>observed.tint.every((v,k)=>Math.abs(c[k]-v)<=2)));
  check(label+' draws all four cyan outline strokes',visible.every(Boolean),visible);
 };
 try{
  const wasm=await loadFrameWasm(await readFile(new URL('../wasm/frame-core.wasm',import.meta.url)));
  for(const scale of [1,1e-8]){
   const p=Float32Array.from([0,0,0,2,0,0,4,0,0,0,2,0,2,2,0,4,2,0],v=>v*scale),ix=new Uint32Array([0,1,4,0,4,3,1,2,5,1,5,4]),guides=Float32Array.from([0,0,0,4,0,0],v=>v*scale),seam=Float32Array.from([2,0,0,2,2,0],v=>v*scale),result=wasm.booleanDisplayEdges(p,ix,guides,new Uint32Array([0,2]),seam,new Uint32Array([0,1])),keys=Array.from({length:result.length/2},(_,i)=>[result[i*2],result[i*2+1]].sort().join(':')).sort();
   check('Worker retains split source/seam edges at scale '+scale,JSON.stringify(keys)===JSON.stringify(['0:1','1:2','1:4']),keys);
   const away=Float32Array.from(guides,(v,i)=>i%3===2?scale*1e-4:v),negative=wasm.booleanDisplayEdges(p,ix,away,new Uint32Array([0,2]),new Float32Array(0),new Uint32Array(0));check('Worker rejects a separate nearby guide at scale '+scale,negative.length===0,Array.from(negative));
  }
  const adapter=await page.evaluate(()=>{const a=frameEngine.renderer.device.adapterInfo;return {vendor:a.vendor,architecture:a.architecture,isFallbackAdapter:a.isFallbackAdapter,dpr:devicePixelRatio};});check('Uses hardware WebGPU at requested DPR',adapter.isFallbackAdapter===false&&!/swiftshader|llvmpipe|software/i.test(JSON.stringify(adapter))&&adapter.dpr===Number(process.env.FRAME_DPR||1),adapter);
  let inner;
  for(const [op,length]of [['subtract',1620],['union',2400],['intersect',840]]){
   await call('scene.new');await call('view.set',{index:2,single:true,shading:'solid-isoparms'});const a=await call('scene.create',{type:'cube'}),b=await call('scene.create',{type:'cube'});await call('transform.apply',{ids:[b.hash],position:[40,30,20]});
   inner=await measure(op,()=>call('scene.create',{type:'boolean',inputs:[a.hash,b.hash],params:{op}}));check(op+' retains trusted closed geometry',!inner.buildError&&inner.evaluation.report.trusted&&inner.evaluation.report.watertight,inner.evaluation.report.postTransfer);await display(inner.hash,op,length);
  }
  await pixels(inner.hash,'Buffer Boolean');
  const raw=await page.evaluate(async hash=>{const g=await frameEngine.readGeometry(hash);return {vertices:Array.from(g.vertices),indices:Array.from(g.indices),data:frameEngine.splineDisplays.get(hash).data};},inner.hash),copy=await call('mesh.create',{vertices:raw.vertices,indices:raw.indices,storage:'texture'});
  await page.evaluate(([hash,data])=>frameEngine.setSplineDisplay(hash,data,true),[copy.hash,raw.data]);await call('scene.update',{id:inner.hash,visible:false});const paged=await display(copy.hash,'Paged Boolean geometry',840);check('Paged regression uses texture storage',paged.storage==='texture',paged);await pixels(copy.hash,'Paged Boolean geometry');await call('scene.delete',{ids:[copy.hash]});await call('scene.update',{id:inner.hash,visible:true});
  const cutter=await call('scene.create',{type:'cube',params:{'size x':20,'size y':200,'size z':200}});await call('transform.apply',{ids:[cutter.hash],position:[60,0,0]});const outer=await measure('Nested cut',()=>call('scene.create',{type:'boolean',inputs:[inner.hash,cutter.hash],params:{op:'subtract'}}));await display(outer.hash,'Nested cut',1360);
  const far=await call('scene.create',{type:'cube'});await call('transform.apply',{ids:[far.hash],position:[300,0,0]});const union=await measure('Disjoint nested union',()=>call('scene.create',{type:'boolean',inputs:[outer.hash,far.hash],params:{op:'union'}}));check('Disjoint union retains the GPU fast path',union.evaluation.report.backend==='webgpu-disjoint',union.evaluation.report);await display(union.hash,'Disjoint nested union',2560);
  const saved=await call('scene.export',{includeData:true});await measure('Reopen Boolean HASH',()=>call('scene.open',{base64:saved.base64,name:'boolean-isoparms.hash'}));await display(union.hash,'HASH reopen',2560);
  const frames=await call('diagnostics.frame',{frames:5});check('Boolean line frame budget',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<50&&f.gpuMs<50),frames.frames);
  return {pass:true,checks,timings,frames,adapter};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}
  return {booleanIsoparmsChecks};
})();
export {booleanIsoparmsChecks};

// --- boolean-threading.mjs ---
const {booleanThreadingChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function booleanThreadingChecks(page){
  const mesh=closedRevolve(Array.from({length:81},(_,i)=>[40*Math.sin(i*Math.PI/80),40*Math.cos(i*Math.PI/80)]),512);
  const results=await page.evaluate(async mesh=>{
    const native=window.Worker,descriptor=Object.getOwnPropertyDescriptor(navigator,'hardwareConcurrency');
    const vertices=Float32Array.from(mesh.vertices),indices=Uint32Array.from(mesh.indices);
    const tetraPos=Float32Array.of(0,0,0,2,0,0,0,2,0,0,0,2),tetraIx=Uint32Array.of(0,2,1,0,1,3,1,2,3,2,0,3);
    const rows=[];let cores=3,fail='',active=0,peak=0,helpers=0,created=0,side=null,onSceneRun;
    Object.defineProperty(navigator,'hardwareConcurrency',{configurable:true,get:()=>cores});
    window.Worker=class extends native{
      constructor(url,options){
        const name=options?.name,helper=name==='Frame Boolean operand';
        if(helper&&fail==='launch')throw Error('Injected helper launch failure');
        super(url,options);
        this.tracked=helper||name==='Frame Boolean';this.helper=helper;
        if(this.tracked){created++;active++;peak=Math.max(peak,active);}
      }
      postMessage(data,...rest){
        if(data.parallelSide)side=data.parallelSide;
        if(data.cmd==='prepareOperand'){
          helpers++;
          if(fail==='error'){
            setTimeout(()=>this.dispatchEvent(new ErrorEvent('error',{cancelable:true,message:'Injected helper failure'})),0);
            return;
          }
        }
        if(onSceneRun&&this.tracked&&!this.helper&&data.cmd==='run'){
          onSceneRun(()=>super.postMessage(data,...rest));return;
        }
        super.postMessage(data,...rest);
      }
      terminate(){if(this.tracked){active--;this.tracked=false;}super.terminate();}
    };
    function matrix(x,mirror=false){return [mirror?-1:1,0,0,0,0,1,0,0,0,0,1,0,x,0,0,1];}
    async function run(smaller,small=false){
      // Both operands share input buffers. The helper also sees a reflected transform.
      const p=(small?tetraPos:vertices).slice(),ix=(small?tetraIx:indices).slice();
      const matA=new Uint32Array(ix.length/3).fill(1),matB=new Uint32Array(ix.length/3).fill(2);
      const a={positions:p,indices:ix,faceMaterials:matA,matrix:matrix(0)};
      const b={positions:p,indices:ix,faceMaterials:matB,matrix:matrix(small?8:30,true)};
      const partsA=[a],partsB=[b];
      if(!small)(smaller==='A'?partsB:partsA).push({positions:tetraPos,indices:tetraIx,matrix:matrix(90)});
      const r=await FrameGeometry.worker('boolean',{cmd:'run',op:1,partsA,partsB,cagePoints:p,cageLines:Uint32Array.of(0,2)},[p.buffer,ix.buffer,matA.buffer,matB.buffer]);
      const hashes={};
      for(const k of ['positions','indices','faceMaterials','seamPositions','seamIndices','displayEdges']){
        hashes[k]=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',r[k]))).join(',');
      }
      return {workers:r.report.preparationWorkers,trusted:r.report.trusted,watertight:r.report.watertight,post:r.report.postTransfer,hashes};
    }
    try{
      for(const smaller of ['A','B'])for(const [count,failure] of [[2,''],[3,''],...(smaller==='A'?[[3,'launch'],[3,'error']]:[])]){
        FrameGeometry.worker.clearBooleanPool();
        cores=count;fail=failure;helpers=0;peak=0;created=0;side=null;
        const r=await run(smaller),pooled=active;
        FrameGeometry.worker.clearBooleanPool();
        rows.push({smaller,count,failure,helpers,peak,created,pooled,side,active,r});
      }
      const batches=[];
      FrameGeometry.worker.clearBooleanPool();
      cores=3;fail='';helpers=0;peak=0;created=0;
      const together=await Promise.all([run('A'),run('A',true),run('B',true)]),mixedPooled=active;
      FrameGeometry.worker.clearBooleanPool();
      const mixed={peak,created,pooled:mixedPooled,active,helpers,workers:together.map(r=>r.workers)};
      for(const count of [1,2,3,4]){
        FrameGeometry.worker.clearBooleanPool();
        cores=count;fail='';helpers=0;peak=0;created=0;side=null;
        const invalid=FrameGeometry.worker('boolean',{cmd:'run',op:1,positionsA:tetraPos,indicesA:Uint32Array.of(0,1,99),positionsB:tetraPos,indicesB:tetraIx});
        const settled=await Promise.allSettled([invalid,...Array.from({length:4},()=>run('A',true))]),pooled=active,firstCreated=created;
        created=0;
        const warm=await Promise.all(Array.from({length:Math.max(1,count-1)},()=>run('A',true))),reusedCreated=created;
        FrameGeometry.worker.clearBooleanPool();
        batches.push({count,peak,firstCreated,reusedCreated,pooled,active,helpers,status:settled.map(x=>x.status),valid:settled.slice(1).every(x=>x.value?.trusted&&x.value.workers===1)&&warm.every(x=>x.trusted&&x.workers===1)});
      }
      FrameGeometry.worker.clearBooleanPool();
      cores=3;fail='';helpers=0;peak=0;created=0;side=null;
      const coldDense=await run('A'),coldCreated=created,warmActive=active;
      created=0;helpers=0;
      const warmDense=await run('A'),warmCreated=created,warmHelpers=helpers;
      FrameGeometry.worker.clearBooleanPool();
      FrameGeometry.worker.booleanIdleMs=50;
      await Promise.all([run('A',true),run('B',true)]);
      const beforeIdleActive=active;
      await new Promise(resolve=>setTimeout(resolve,130));
      const idle={coldWorkers:coldDense.workers,warmWorkers:warmDense.workers,coldCreated,warmCreated,warmHelpers,warmActive,beforeIdleActive,afterIdleActive:active};
      delete FrameGeometry.worker.booleanIdleMs;
      FrameGeometry.worker.clearBooleanPool();
      cores=4;fail='';helpers=0;peak=0;created=0;
      await frameAI.call('scene.new');
      const owners=[];
      for(let i=0;i<3;i++){
        const a=await frameAI.call('scene.create',{type:'cube'}),b=await frameAI.call('scene.create',{type:'cube'});
        await frameAI.call('transform.apply',{ids:[a.hash],position:[i*300,0,0]});
        await frameAI.call('transform.apply',{ids:[b.hash],position:[i*300+40,30,20]});
        owners.push(await frameAI.call('scene.create',{type:'boolean',inputs:[a.hash,b.hash],params:{op:'subtract'}}));
      }
      FrameGeometry.worker.clearBooleanPool();
      peak=0;created=0;
      for(const s of FrameSpline.states.values())s.signature=null;
      // Hold each real job until all independent owners have submitted theirs.
      // A serial scheduler is released by the timeout and fails the overlap assertion.
      const pending=[];let overlap=0;
      const release=()=>{
        if(!onSceneRun)return;
        onSceneRun=null;overlap=pending.length;
        for(const post of pending.splice(0))post();
      };
      onSceneRun=post=>{pending.push(post);if(pending.length===owners.length)release();};
      const timeout=setTimeout(release,3000);
      try{FrameSpline.request();await FrameSpline.flush();}finally{clearTimeout(timeout);release();}
      const sceneBatch={overlap,peak,created,pooled:active,valid:owners.every(o=>frameEngine.scene.meshes.some(m=>m.hashId===o.hash&&m.triangleCount>0))};
      await frameAI.call('scene.new');
      return {rows,batches,mixed,idle,sceneBatch};
    }finally{
      delete FrameGeometry.worker.booleanIdleMs;
      FrameGeometry.worker.clearBooleanPool();
      window.Worker=native;
      if(descriptor)Object.defineProperty(navigator,'hardwareConcurrency',descriptor);
      else delete navigator.hardwareConcurrency;
    }
  },mesh);
  const checks=[],refs={};
  for(const {smaller,count,failure,helpers,peak,created,pooled,side,active,r} of results.rows){
    assert(r.trusted&&r.watertight);assert.equal(active,0);
    const successful=count>2&&!failure;
    assert.equal(r.workers,successful?2:1);assert.equal(helpers,successful||failure==='error'?1:0);
    assert.equal(peak,helpers?2:1);assert.equal(created,helpers?2:1);assert.equal(pooled,successful?2:1);assert.equal(side,helpers?smaller:null);
    const exact={hashes:r.hashes,post:r.post};
    if(refs[smaller])assert.deepEqual(exact,refs[smaller]);else refs[smaller]=exact;
    checks.push({name:'Operand '+smaller+', '+count+' logical CPUs'+(failure?', helper '+failure+' failure':''),pass:true});
  }
  for(const {count,peak,firstCreated,reusedCreated,pooled,active,helpers,status,valid} of results.batches){
    const limit=Math.max(1,count-1);
    assert.deepEqual(status,['rejected','fulfilled','fulfilled','fulfilled','fulfilled']);
    assert(valid);assert.equal(helpers,0);assert.equal(active,0);assert.equal(peak,limit);assert.equal(firstCreated,limit);assert.equal(pooled,limit);assert.equal(reusedCreated,0);
    checks.push({name:'Concurrent Booleans reuse up to '+limit+' pooled workers on '+count+' logical CPUs',pass:true});
  }
  assert.deepEqual(results.mixed,{peak:2,created:2,pooled:2,active:0,helpers:1,workers:[2,1,1]});
  checks.push({name:'Dense and small jobs share the same two pooled worker slots on three logical CPUs',pass:true});
  assert.deepEqual(results.idle,{coldWorkers:2,warmWorkers:2,coldCreated:2,warmCreated:0,warmHelpers:1,warmActive:2,beforeIdleActive:2,afterIdleActive:0});
  checks.push({name:'Warm Boolean worker pool reuses coordinator and helper workers and retires them after the idle timer',pass:true});
  assert.deepEqual(results.sceneBatch,{overlap:3,peak:3,created:3,pooled:3,valid:true});
  checks.push({name:'Multi-Boolean scene evaluates independent Boolean owners concurrently across available CPU cores',pass:true});
  return {pass:true,checks};
}
  return {booleanThreadingChecks};
})();
export {booleanThreadingChecks};

// --- boolean-patch-feedback.mjs ---
const {booleanPatchFeedbackChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function booleanPatchFeedbackChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
 const measure=async(name,fn)=>{const start=performance.now(),result=await fn(),ms=performance.now()-start;timings.push({name,ms,limit:5000});check(name+' completes within 5 s',ms<5000,{ms});return result;};
 const current=()=>page.evaluate(()=>({busy:FrameSpline.busy,meshes:frameEngine.scene.meshes.map(m=>({hash:m.hashId,source:m.replicaSource?.hashId,triangles:m.triangleCount,version:m.version})),states:[...FrameSpline.states].map(([id,s])=>({id,report:s.report,signature:!!s.signature}))}));
 const closed=hash=>page.evaluate(async hash=>{const {indices}=await frameEngine.readGeometry(hash),edges=new Map();for(let i=0;i<indices.length;i+=3)for(let k=0;k<3;k++){const a=indices[i+k],b=indices[i+(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b),row=edges.get(key)||[0,0];row[0]++;row[1]+=a<b?1:-1;edges.set(key,row);}return {edges:edges.size,defects:[...edges.values()].filter(([count,sign])=>count!==2||sign).length};},hash);
 try{
  const adapter=await page.evaluate(()=>{const a=frameEngine.renderer.device.adapterInfo;return Object.fromEntries(['vendor','architecture','description','isFallbackAdapter'].map(k=>[k,a[k]]));});
  const expectedDpr=Number(process.env.FRAME_DPR||1),dpr=await page.evaluate(()=>devicePixelRatio);check('Uses native hardware WebGPU at DPR '+expectedDpr,adapter.isFallbackAdapter===false&&!/swiftshader|llvmpipe|software/i.test(JSON.stringify(adapter))&&dpr===expectedDpr,{...adapter,dpr});
  const fixture=await readFile(new URL('scenes/boolean-meltus8.hash',import.meta.url)),opened=await measure('Open supplied meltus8',()=>call('scene.open',{base64:fixture.toString('base64'),name:'meltus8.hash'}));
  const boolean=opened.objects.find(o=>o.type==='boolean'),source=opened.objects.find(o=>o.hash==='adc2e59e31c93b41eac59158a1d3c12d'),tool=opened.objects.find(o=>o.hash===source.parent),cutterGroup=opened.objects.find(o=>o.hash===tool.parent);
  check('Supplied four-cutter Boolean builds a closed surface',!boolean.buildError&&boolean.evaluation.report.trusted&&boolean.evaluation.report.watertight,boolean.evaluation.report.postTransfer);
  await call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',focus:boolean.hash});
  // Read the first completed native frame without forcing a corrective repaint.
  const pixels=await page.evaluate(async()=>{const r=frameEngine.renderer,d=r.device,w=r.width,h=r.height,stride=Math.ceil(w*4/256)*256,b=d.createBuffer({size:stride*h,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});try{const e=d.createCommandEncoder();e.copyTextureToBuffer({texture:r.cachedColor},{buffer:b,bytesPerRow:stride},[w,h]);d.queue.submit([e.finish()]);await b.mapAsync(GPUMapMode.READ);const bytes=new Uint8Array(b.getMappedRange());const rect=frameEngine.pluginView().rect,sx=w/rect.width,sy=h/rect.height;let black=0;for(let y=Math.floor(150*sy);y<Math.min(Math.ceil(810*sy),h);y++)for(let x=Math.floor(270*sx);x<Math.min(Math.ceil(760*sx),w);x++){const at=y*stride+x*4;if(bytes[at]<3&&bytes[at+1]<3&&bytes[at+2]<3)black++;}b.unmap();return {black};}finally{b.destroy();}});
  check('First Isoparms frame hides internal Boolean triangulation',pixels.black<50,pixels);
  await call('scene.update',{id:boolean.hash,parent:''});const whole=await call('scene.inspect');await call('scene.delete',{ids:whole.objects.filter(o=>!o.parent&&o.hash!==boolean.hash).map(o=>o.hash)});
  await call('scene.select',{ids:[source.hash],mode:'object'});await page.locator('#tabAttributes').click();const field=page.locator('#attrContent input[data-field="angle approximation"]'),before=await current(),version=before.meshes.find(m=>m.hash===tool.hash).version;
  await measure('Native approximation field commit',async()=>{await field.fill('20');await field.press('Tab');await page.waitForFunction(([hash,version])=>frameEngine.scene.meshes.find(m=>m.hashId===hash)?.version>version&&!FrameSpline.busy,[tool.hash,version],{timeout:5000});});
  const changed=await current(),mesh=changed.meshes.find(m=>m.hash===tool.hash),copies=changed.meshes.filter(m=>m.source===tool.hash),output=changed.meshes.find(m=>m.hash===boolean.hash),report=changed.states.find(s=>s.id===boolean.id)?.report;
  const beforeOutput=before.meshes.find(m=>m.hash===boolean.hash);
  check('One UI edit refreshes every cutter before Boolean',mesh.triangles===156&&copies.length===3&&copies.every(m=>m.triangles===156)&&output.triangles>0&&output.triangles<beforeOutput.triangles&&report.postTransfer.triangles===output.triangles&&report.postTransfer.boundaryEdges===0&&report.postTransfer.nonManifoldEdges===0,{mesh,copies,output,beforeOutput,report:report.postTransfer});
  await call('scene.update',{id:source.hash,params:{'angle approximation':10}});const grouped=await call('diagnostics.mesh',{id:boolean.hash,geometry:true});
  const state=await call('scene.inspect'),cutters=state.objects.filter(o=>o.parent===cutterGroup.hash),remaining=await call('scene.create',{type:'group',name:'Remaining cuts'});
  for(const cutter of cutters.slice(1))await call('scene.update',{id:cutter.hash,parent:remaining.hash});
  const outer=await measure('Create nested second cut',()=>call('scene.create',{type:'boolean',name:'Second cut',inputs:[boolean.hash,remaining.hash],params:{op:'subtract'}}));
  check('Nested four-hole cut matches grouped cut volume',!outer.buildError&&outer.evaluation.report.trusted&&Math.abs(Math.abs((await call('diagnostics.mesh',{id:outer.hash,geometry:true})).signedVolume/grouped.signedVolume)-1)<1e-5,outer.evaluation.report.postTransfer);
  for(const angle of [30,7,5,10]){
   await measure('Nested cut approximation '+angle,()=>call('scene.update',{id:source.hash,params:{'angle approximation':angle}}));const s=await call('scene.inspect'),booleans=s.objects.filter(o=>o.type==='boolean');
   check('Both Boolean results publish current topology at '+angle,booleans.length===2&&booleans.every(o=>!o.buildError&&o.evaluation.report.trusted&&o.evaluation.report.watertight&&o.mesh.triangles===o.evaluation.report.postTransfer.triangles),booleans.map(o=>({name:o.name,error:o.buildError,triangles:o.mesh?.triangles,report:o.evaluation?.report?.postTransfer})));
   const topology=await closed(outer.hash);check('Nested result has no gaps or winding defects at '+angle,topology.defects===0,topology);
  }
  const final=await call('diagnostics.mesh',{id:outer.hash,geometry:true});await call('edit.history',{action:'undo'});const undone=await call('scene.inspect');check('Approximation Undo rebuilds both Boolean levels',undone.objects.find(o=>o.hash===source.hash).params['angle approximation']===5&&undone.objects.filter(o=>o.type==='boolean').every(o=>!o.buildError&&o.evaluation.report.trusted));await call('edit.history',{action:'redo'});const redone=await call('diagnostics.mesh',{id:outer.hash,geometry:true});check('Approximation Redo restores exact nested geometry',redone.positionsSHA256===final.positionsSHA256&&redone.indicesSHA256===final.indicesSHA256);
  const saved=await call('scene.export',{includeData:true}),reopened=await measure('Reopen nested Boolean HASH',()=>call('scene.open',{base64:saved.base64,name:'nested.hash'}));
  check('HASH rebuild preserves both nested Boolean results',reopened.objects.filter(o=>o.type==='boolean').every(o=>!o.buildError&&o.evaluation.report.trusted&&o.evaluation.report.watertight));
  const topology=await closed(outer.hash);check('Rebuilt nested surface retains closed topology',topology.defects===0,topology);
  return {pass:true,checks,timings,adapter,fixtureSHA256:createHash('sha256').update(fixture).digest('hex')};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}
  return {booleanPatchFeedbackChecks};
})();
export {booleanPatchFeedbackChecks};

// --- unite-regions.mjs ---
const {regionKernelChecks, regionBrowserChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  // A gridded plate with two through-holes and an open notch. All coordinates of
// the oblique affine transform are exact dyadic floats at the fixture vertices.
function plate(){
  const nx=36,ny=24,h=5,step=2,vertices=[],indices=[],ids=new Map(),local=new Map();
  const boxes=[[4,6,10,15],[17,8,23,18],[31,14,36,20]];
  const solid=(x,y)=>x>=0&&x<nx&&y>=0&&y<ny&&!boxes.some(([a,b,c,d])=>x>=a&&x<c&&y>=b&&y<d);
  function id(x,y,k){
    const key=x+64*(y+32*k);if(ids.has(key))return ids.get(key);
    const i=vertices.length/3;ids.set(key,i);
    const X=step*x,Y=step*y,Z=k*h,p=[X+.25*Y+.125*Z,Y+.125*Z,Z+.125*X-.25*Y];
    vertices.push(...p);local.set(p.join(','),[x,y,k]);return i;
  }
  const quad=(a,b,c,d)=>indices.push(a,b,c,a,c,d);
  for(let y=0;y<ny;y++)for(let x=0;x<nx;x++){
    if(!solid(x,y))continue;
    const xy=[[x,y],[x+1,y],[x+1,y+1],[x,y+1]],lo=xy.map(p=>id(...p,0)),hi=xy.map(p=>id(...p,1));
    quad(hi[0],hi[1],hi[2],hi[3]);quad(lo[3],lo[2],lo[1],lo[0]);
    const neighbor=[[x,y-1],[x+1,y],[x,y+1],[x-1,y]];
    for(let k=0;k<4;k++)if(!solid(...neighbor[k])){const j=(k+1)%4;quad(lo[k],lo[j],hi[j],hi[k]);}
  }
  function inner(mesh){
    let count=0;
    for(let i=0;i<mesh.vertices.length;i+=3){
      const [x,y]=local.get(Array.from(mesh.vertices.slice(i,i+3)).join(','));
      if(solid(x,y)&&solid(x-1,y)&&solid(x-1,y-1)&&solid(x,y-1))count++;
    }
    return count;
  }
  return {vertices,indices,inner};
}
function roundedTube(){
  const vertices=[],indices=[],sides=32,stations=35;
  for(let s=0;s<stations;s++)for(let i=0;i<sides;i++){
    const z=s*.75,neck=1-.28*Math.exp(-((z-13)**2)/2.5);
    const angle=(2*Math.PI*i/sides)+.014*Math.sin(s*1.37);
    vertices.push(4.5*neck*Math.cos(angle),3.3*neck*Math.sin(angle),z);
  }
  for(let s=1;s<stations;s++)for(let i=0;i<sides;i++){
    const a=(s-1)*sides+i,b=(s-1)*sides+(i+1)%sides;
    indices.push(a,b,b+sides,a,b+sides,a+sides);
  }
  for(let i=1;i<sides-1;i++){
    const cap=(stations-1)*sides;indices.push(0,i+1,i,cap,cap+i,cap+i+1);
  }
  return {vertices,indices};
}
function drum(sides){
  const vertices=[],indices=[],cap=2*sides;
  for(const z of [0,5])for(let i=0;i<sides;i++){
    const a=2*Math.PI*i/sides;vertices.push(12*Math.cos(a),12*Math.sin(a),z);
  }
  vertices.push(0,0,0,0,0,5);
  for(let i=0;i<sides;i++){
    const j=(i+1)%sides;
    indices.push(i,j,j+sides,i,j+sides,i+sides,cap,j,i,cap+1,i+sides,j+sides);
  }
  return {vertices:new Float32Array(vertices),indices};
}
function audit(mesh){
  const t=mesh.indices,p=mesh.vertices,n=p.length/3,edges=new Map(),next=new Map();
  let volume=0;
  for(let i=0;i<t.length;i+=3){
    for(let j=0;j<3;j++){
      const a=t[i+j],b=t[i+(j+1)%3],c=t[i+(j+2)%3],k=a*n+b;
      assert.ok(!edges.has(k),'Duplicated directed edge');edges.set(k,true);next.set(k,c);
    }
    const [a,b,c]=Array.from(t.slice(i,i+3),v=>3*v);
    const dx=p[b]-p[a],dy=p[b+1]-p[a+1],dz=p[b+2]-p[a+2],ex=p[c]-p[a],ey=p[c+1]-p[a+1],ez=p[c+2]-p[a+2];
    const nx=dy*ez-dz*ey,ny=dz*ex-dx*ez,nz=dx*ey-dy*ex;assert.ok(nx*nx+ny*ny+nz*nz>0);
    volume+=(p[a]*nx+p[a+1]*ny+p[a+2]*nz)/6;
  }
  const fans=new Set(),visited=new Set();
  for(const k of edges.keys()){
    const a=Math.floor(k/n),b=k%n;assert.ok(edges.has(b*n+a),'Open edge');
    if(visited.has(k))continue;
    assert.ok(!fans.has(a),'Disconnected vertex fan');fans.add(a);
    let e=k;do{visited.add(e);e=a*n+next.get(e);}while(!visited.has(e));assert.equal(e,k);
  }
  return volume;
}
async function nativeFit(){
  const {loadFrameWasm}=await import('../native/wasm/frame_wasm_loader.mjs');
  const wasm=await loadFrameWasm(await readFile(new URL('../wasm/frame-core.wasm',import.meta.url)));
  const api=wasm.uniteKernel();
  return (input,pitch,optimize)=>{
    const s=api.begin_surface(),ptr=api.malloc(24);
    try{
      api.resize_surface(s,input.vertices.length/3,input.indices.length);
      new Float32Array(api.memory.buffer,api.surface_vertices(s),input.vertices.length).set(input.vertices);
      new Uint32Array(api.memory.buffer,api.surface_indices(s),input.indices.length).set(input.indices);
      new Uint32Array(api.memory.buffer,ptr,2).fill(0);
      api.refine_contour(s,0,0,0,0,pitch,optimize,ptr);api.surface_counts(s,ptr+8);
      const [planar,strips,nv,ni]=new Uint32Array(api.memory.buffer,ptr,6);
      return {vertices:new Float32Array(api.memory.buffer,api.surface_vertices(s),3*nv).slice(),
        indices:new Uint32Array(api.memory.buffer,api.surface_indices(s),ni).slice(),planar,strips};
    }finally{api.free(ptr);api.end_surface(s);}
  };
}
async function regionKernelChecks(){
  const fit=await nativeFit(),p=plate(),oldVolume=audit(p),plateRows=[];
  for(const optimize of [0,75]){
    const q=fit(p,.75,optimize),volume=audit(q),inner=p.inner(q);
    plateRows.push({optimize,faces:q.indices.length/3,inner,removed:q.planar,strips:q.strips});
    assert.ok(Math.abs(volume-oldVolume)<1e-7*Math.abs(oldVolume),'Preserve the plate and both through-holes');
    assert.equal(q.indices.length/3,68);
    assert.equal(inner,0,'Every interior sample on both exactly flat faces can be removed');
  }
  const caps=drum(256),coarse=fit(caps,1,0);
  assert.ok(coarse.planar>=2&&Math.abs(audit(caps)-audit(coarse))<1e-7);
  for(let i=0;i<coarse.vertices.length;i+=3)assert.ok(Math.hypot(coarse.vertices[i],coarse.vertices[i+1])>11.99,'Remove high-valence cap hubs');
  const tube=roundedTube(),q=fit(tube,.8,75);
  const deviation=[surfaceDeviation({from:tube,to:q,pitch:.8}),surfaceDeviation({from:q,to:tube,pitch:.8})];
  assert.ok(audit(q)>0&&q.strips>0&&q.indices.length<tube.indices.length*.70);
  assert.ok(deviation.every(m=>m.distanceMm.max<.115&&m.normalDegrees.p95<14),'Retain the changing transverse profile at the neck');
  console.log('Constrained flats and longitudinal profiles',JSON.stringify({plate:plateRows,drumFaces:coarse.indices.length/3,tube:{raw:tube.indices.length/3,faces:q.indices.length/3,
    removed:q.strips,distance:deviation.map(m=>m.distanceMm.max),normal:deviation.map(m=>m.normalDegrees.p95)}}));
}
function measurePlate(mesh){
  const p=mesh.vertices,t=mesh.indices,xy=[],holes=[[8,12,20,30],[34,16,46,36],[62,28,72,40]];
  const clearance=(x,y)=>Math.min(x,y,72-x,48-y,...holes.map(([a,b,c,d])=>
    Math.hypot(Math.max(0,a-x,x-c),Math.max(0,b-y,y-d))));
  let inner=0,inner3mm=0;
  for(let i=0;i<p.length;i+=3){
    const X=p[i],Y=p[i+1],Z=p[i+2],z=(Z-.125*X+.28125*Y)/1.01953125,y=Y-.125*z,x=X-.25*y-.125*z;
    xy.push([x,y,z]);
    if(Math.min(Math.abs(z),Math.abs(z-5))<.1){const d=clearance(x,y);if(d>3)inner3mm++;if(d>6)inner++;}
  }
  function hits(x,y){
    const z=[];
    for(let i=0;i<t.length;i+=3){
      const a=xy[t[i]],b=xy[t[i+1]],c=xy[t[i+2]];
      const bx=b[0]-a[0],by=b[1]-a[1],cx=c[0]-a[0],cy=c[1]-a[1],d=bx*cy-by*cx;
      if(Math.abs(d)<1e-10)continue;
      const u=((x-a[0])*cy-(y-a[1])*cx)/d,v=(bx*(y-a[1])-by*(x-a[0]))/d;
      if(u>=0&&v>=0&&u+v<=1)z.push(a[2]+u*(b[2]-a[2])+v*(c[2]-a[2]));
    }
    return z.sort((a,b)=>a-b);
  }
  let samples=0,maxFlatErrorMm=0;
  const toNormalMm=1.01953125/Math.hypot(1,.125,.28125);
  for(let x=1.17;x<72;x+=1.5)for(let y=1.31;y<48;y+=1.5){
    if(clearance(x,y)<=6)continue;
    const z=hits(x,y);assert.equal(z.length,2,'One crossing on each broad face');
    maxFlatErrorMm=Math.max(maxFlatErrorMm,toNormalMm*Math.max(Math.abs(z[0]),Math.abs(z[1]-5)));samples+=2;
  }
  for(const [x,y] of [[14,21],[40,26],[67,34]])assert.equal(hits(x,y).length,0,'Both holes and the notch stay open');
  assert.ok(audit(mesh)>0);
  return {inner,inner3mm,faces:t.length/3,samples,maxFlatErrorMm};
}
// Build through normal Frame entry points as well: the sampled slanted plate
// exposes grid-phase noise which the purely planar kernel proof cannot exercise.
async function regionBrowserChecks(page,call){
  await call('scene.new');
  const {vertices,indices}=plate(),source=await call('mesh.create',{vertices,indices});
  const params={resolution:112,smoothing:1.2,optimize:75,fast:true};
  const owner=await call('scene.create',{type:'unite',inputs:[source.hash],params});
  assert.ifError(owner.buildError);
  const inspect=async()=>measurePlate(await page.evaluate(async id=>{
    const {vertices,indices}=await frameEngine.readGeometry(id);
    return {vertices:Array.from(vertices),indices:Array.from(indices)};
  },owner.hash));
  const fast=await inspect(),final=await call('scene.update',{id:owner.hash,params:{fast:false}});
  assert.ifError(final.buildError);const quality=await inspect(),report=final.evaluation.report;
  console.log('Sampled slanted plate',JSON.stringify({fast,quality,planar:report.planarVerticesRemoved,strips:report.stripVerticesRemoved}));
  assert.ok(report.reusedField&&report.reusedTessellation&&report.planarVerticesRemoved>0&&report.stripVerticesRemoved>0);
  assert.equal(quality.inner,0,'Keep every remaining vertex near a contour or a rounded transition');
  const preview=owner.evaluation.report;
  assert.equal(preview.globalCollapses,0);
  assert.ok(quality.inner3mm<50);
  assert.ok(quality.faces<fast.faces&&quality.samples>500&&quality.maxFlatErrorMm<.15);
}
  return {regionKernelChecks, regionBrowserChecks};
})();
export {regionKernelChecks, regionBrowserChecks};

// --- unite-generator.mjs ---
const {uniteGeneratorChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  function box(lo,hi,storage='auto'){
  const [x,y,z]=lo,[X,Y,Z]=hi;
  return {vertices:[x,y,z,X,y,z,X,Y,z,x,Y,z,x,y,Z,X,y,Z,X,Y,Z,x,Y,Z],
    indices:[2,1,0,3,2,0,4,5,6,4,6,7,0,1,5,0,5,4,1,2,6,1,6,5,2,3,7,2,7,6,3,0,4,3,4,7],storage};
}
async function audit(page,id,probes){
  return page.evaluate(async({id,probes})=>{
    const {vertices:v,indices:t}=await frameEngine.readGeometry(id),edges=new Map(),hits=probes.map(()=>0);let sixVolume=0;
    for(let i=0;i<t.length;i+=3){
      const a=t[i],b=t[i+1],c=t[i+2],n=v.length/3;
      for(const [u,w] of [[a,b],[b,c],[c,a]]){
        const k=Math.min(u,w)*n+Math.max(u,w),entry=edges.get(k)||[0,0];entry[0]++;entry[1]+=u<w?1:-1;edges.set(k,entry);
      }
      const A=a*3,B=b*3,C=c*3,by=v[B+1]-v[A+1],bz=v[B+2]-v[A+2],cy=v[C+1]-v[A+1],cz=v[C+2]-v[A+2],det=by*cz-bz*cy;
      sixVolume+=v[A]*det+v[A+1]*(bz*(v[C]-v[A])-(v[B]-v[A])*cz)+v[A+2]*((v[B]-v[A])*cy-by*(v[C]-v[A]));
      if(!det)continue;
      for(const [j,[x,y,z]] of probes.entries()){
        const dy=y-v[A+1],dz=z-v[A+2],u=(dy*cz-dz*cy)/det,w=(by*dz-bz*dy)/det;
        if(u>=0&&w>=0&&u+w<=1&&x<v[A]+u*(v[B]-v[A])+w*(v[C]-v[A]))hits[j]++;
      }
    }
    return {manifold:[...edges.values()].every(([n,balance])=>n===2&&balance===0),inside:hits.map(h=>!!(h%2)),volume:sixVolume/6,faces:t.length/3};
  },{id,probes});
}
async function uniteGeneratorChecks(page){
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const inspect=async()=>(await call('scene.inspect')).objects;
  const controls=page.locator('#attrContent [data-field]');
  for(const tab of ['#tabObjects','#tabMaterials']){
    await page.locator(tab).click();await page.locator('#btnUnite').click();
    assert.equal(await page.locator('#tabAttributes').getAttribute('aria-selected'),'true');
    assert.deepEqual(await controls.evaluateAll(es=>es.map(e=>e.dataset.field)),['resolution','smoothing','optimize','fast']);
    assert.ok(await controls.first().isVisible());
  }
  await call('scene.new');
  await upperToolbarChecks(page,(name,pass,detail)=>assert.ok(pass,name+' '+JSON.stringify(detail)));
  const cam=page.locator('#btnRender');
  await cam.click();let rows=await inspect();assert.deepEqual(rows.map(r=>r.type),['render']);
  const rect=await cam.boundingBox(),x=rect.x+rect.width/2,y=rect.y+rect.height/2;
  await page.mouse.move(x,y);await page.mouse.down();await page.mouse.move(x,y+8,{steps:4});
  const target=page.getByRole('menuitem',{name:'Target',exact:true});await target.waitFor();
  assert.equal(await page.locator('#menu button').count(),1);
  const menuBox=await page.locator('#menu').evaluate(menu=>{
    const r=menu.getBoundingClientRect(),button=menu.firstElementChild.getBoundingClientRect();
    return [r.width,r.height,button.width,button.height,menu.scrollWidth-menu.clientWidth,menu.scrollHeight-menu.clientHeight,getComputedStyle(menu).overflow];
  });
  assert.deepEqual(menuBox,[32,32,32,32,0,0,'clip']);
  assert.ok(await cam.evaluate(c=>parseFloat(getComputedStyle(c,'::after').borderBottomWidth)>=9));
  const option=await target.boundingBox();await page.mouse.move(option.x+16,option.y+16,{steps:3});await page.mouse.up();
  rows=await inspect();assert.deepEqual(rows.map(r=>r.type).sort(),['render','target']);
  await cam.focus();await page.keyboard.press('ArrowDown');await target.waitFor();await page.keyboard.press('Escape');
  assert.equal(await target.isVisible(),false);
  await page.mouse.move(x,y);await page.mouse.down();await page.mouse.move(x,y+9);await target.waitFor();
  await page.mouse.move(x+90,y+65);await page.mouse.up();assert.equal(await target.isVisible(),false);
  const touch=await page.context().newCDPSession(page);
  try{
    await touch.send('Emulation.setTouchEmulationEnabled',{enabled:true,maxTouchPoints:1});
    const dispatch=(type,x,y)=>touch.send('Input.dispatchTouchEvent',{type,touchPoints:type==='touchEnd'?[]:[{x,y,id:1}]});
    await dispatch('touchStart',x,y);await dispatch('touchMove',x,y+10);await target.waitFor();
    await dispatch('touchMove',option.x+16,option.y+16);await dispatch('touchEnd');
  }finally{await touch.send('Emulation.setTouchEmulationEnabled',{enabled:false});await touch.detach();}
  assert.deepEqual((await inspect()).map(o=>o.type).sort(),['render','target','target']);
  await page.locator('#btnUnite').click();
  rows=await inspect();const empty=rows.find(r=>r.type==='unite');assert.equal(empty.params.resolution,512);assert.equal(empty.sources.length,0);
  assert.equal(await page.locator('#tabAttributes').getAttribute('aria-selected'),'true');
  assert.deepEqual(await page.locator('#attrContent [data-field]').evaluateAll(es=>es.map(e=>e.dataset.field)),['resolution','smoothing','optimize','fast']);
  assert.ok(!/cell size/i.test(await page.locator('#attrContent').innerText()));
  assert.ok(rows.every(r=>!r.parent));assert.equal(await page.locator('#btnBoolean + #btnUnite').count(),1);
  const operand=await call('mesh.create',{name:'Dragged box',...box([0,0,0],[5,5,5])});
  const from=await page.locator('#row-'+operand.id+' .ob-name').boundingBox(),to=await page.locator('#row-'+empty.id).boundingBox();
  await page.mouse.move(from.x+8,from.y+6);await page.mouse.down();await page.mouse.move(from.x+18,from.y+6,{steps:3});
  await page.mouse.move(to.x+46,to.y+8,{steps:5});await page.mouse.up();
  rows=await inspect();assert.equal(rows.find(r=>r.hash===operand.hash).parent,empty.hash);
  assert.ok(rows.find(r=>r.hash===empty.hash).evaluation.report.triangles>=12);
  await copyInputs(page,call,empty,operand);
  console.log('Camera click, drag to Target, keyboard and empty Unite passed');
  await call('scene.new');
  const a=await call('mesh.create',box([0,0,0],[10,10,10]));
  const b=await call('mesh.create',box([6,.8,.5],[15,9,9.4],'texture'));
  const cavity=await call('mesh.create',box([7,2,2],[9,8,8]));
  const island=await call('mesh.create',box([7.5,4,4],[8.5,6,6]));
  const g=await call('scene.create',{type:'group'});
  await call('scene.update',{id:island.hash,parent:g.hash});
  let u=await call('scene.create',{type:'unite',inputs:[a.hash,b.hash,cavity.hash,g.hash],params:{resolution:64}});
  assert.ifError(u.buildError);assert.equal(u.evaluation?.report?.nestingLevels,3,JSON.stringify(u));
  assert.equal(u.evaluation.report.backend,'WebGPU / WASM');
  assert.ok(u.evaluation.report.extraction==='hermite-mdc-gpu-qef'&&u.evaluation.report.triangles>0);
  const probes=[[1,3.123,4.27],[6.5,4.13,5.24],[7.3,4.31,5.11],[8,4.97,5.31],[12,4.53,4.71],[16,4.23,5.36]];
  const expected=[true,true,false,true,true,false];
  const result=await audit(page,u.hash,probes);assert.ok(result.manifold);assert.deepEqual(result.inside,expected);
  const coplanar=await call('scene.update',{id:u.hash,params:{fast:false}});
  assert.ifError(coplanar.buildError);assert.ok(coplanar.evaluation.report.triangles<=result.faces);
  const compact=await audit(page,u.hash,probes);
  assert.ok(compact.manifold&&Math.abs(compact.volume-result.volume)<result.volume*.01);assert.deepEqual(compact.inside,expected);
  await call('scene.update',{id:u.hash,params:{fast:true}});
  const volume=1000+5*8.2*8.9-2*6*6+1*2*2;
  assert.ok(Math.abs(result.volume/volume-1)<.01);
  let visible=await page.evaluate(()=>frameEngine.scene.meshes.filter(m=>m.frameVisible!==false).map(m=>m.hashId));
  assert.deepEqual(visible,[u.hash]);
  console.log('Solid overlaps, closed cavity, island, grouped and texture-backed inputs passed',u.evaluation.report);
  const exactOptimized=await call('scene.update',{id:u.hash,params:{optimize:75}});
  assert.ifError(exactOptimized.buildError);
  const planar=await audit(page,u.hash,probes);assert.deepEqual(planar.inside,expected);
  assert.ok(planar.manifold&&planar.faces<=result.faces&&Math.abs(planar.volume/volume-1)<.015);
  u=exactOptimized;
  const created=u.evaluation.report.totalMs;
  await call('transform.apply',{ids:[u.hash],position:[17,3,2]});
  u=(await inspect()).find(r=>r.hash===u.hash);assert.equal(u.evaluation.report.totalMs,created);
  await call('scene.update',{id:u.hash,enabled:false});
  visible=await page.evaluate(()=>frameEngine.scene.meshes.filter(m=>m.frameVisible!==false).map(m=>m.hashId));
  assert.ok(visible.includes(a.hash)&&!visible.includes(u.hash));
  await call('scene.update',{id:u.hash,enabled:true});
  await call('scene.update',{id:u.hash,params:{resolution:72}});
  assert.ok((await audit(page,u.hash,probes)).manifold);
  const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'unite.hash',base64:saved.base64});
  rows=await inspect();u=rows.find(r=>r.type==='unite');assert.equal(u.params.resolution,72);assert.ifError(u.buildError);
  assert.deepEqual((await audit(page,u.hash,probes)).inside,expected);
  const mesh=await call('scene.convert',{id:u.hash});assert.equal(mesh.type,'mesh');assert.deepEqual((await inspect()).map(o=>o.type),['mesh']);
  assert.deepEqual((await audit(page,mesh.hash,probes)).inside,expected);
  await page.keyboard.press('Control+z');await page.waitForFunction(()=>nodes.some(n=>n.type==='unite'));
  rows=await inspect();const restored=rows.find(n=>n.type==='unite');assert.ifError(restored.buildError);
  assert.deepEqual((await audit(page,restored.hash,probes)).inside,expected);
  await page.keyboard.press('Control+y');await page.waitForFunction(()=>nodes.length===1&&nodes[0].type==='mesh');
  console.log('Transforms, disable/enable, resolution, HASH and editable Undo/Redo passed');
  await call('scene.new');
  const shear=(geometry)=>{for(let i=0;i<geometry.vertices.length;i+=3)geometry.vertices[i]+=.07*geometry.vertices[i+1];return geometry;};
  const bodies=[];
  for(const [lo,hi] of [[[0,0,0],[10,10,10]],[[6,.8,.5],[15,9,9.4]],[[7,2,2],[9,8,8]],[[7.5,4,4],[8.5,6,6]]]){
    const geometry=shear(box(lo,hi));geometry.indices.push(...geometry.indices.slice(0,3).reverse(),0,0,0);
    const m=await call('mesh.create',geometry);bodies.push(m.hash);
  }
  const general=await call('scene.create',{type:'unite',inputs:bodies,params:{resolution:120}});
  assert.ifError(general.buildError);assert.equal(general.evaluation.report.backend,'WebGPU / WASM');
  const skewProbes=probes.map(([x,y,z])=>[x+.07*y,y,z]);
  const generalResult=await audit(page,general.hash,skewProbes);
  assert.ok(generalResult.manifold);assert.deepEqual(generalResult.inside,expected);assert.ok(Math.abs(generalResult.volume/volume-1)<.005);
  const multiSlab=await call('scene.update',{id:general.hash,params:{resolution:384}});
  assert.ifError(multiSlab.buildError);assert.equal(multiSlab.evaluation.report.backend,'WebGPU / WASM');
  assert.ok(multiSlab.evaluation.report.gpuScratchBytes>180*1024*1024,JSON.stringify(multiSlab.evaluation.report));
  const multiSlabResult=await audit(page,general.hash,skewProbes);
  assert.ok(multiSlabResult.manifold);assert.deepEqual(multiSlabResult.inside,expected);assert.ok(Math.abs(multiSlabResult.volume/volume-1)<.002);
  await call('transform.apply',{ids:[bodies[1]],position:[20,0,0]});
  const moved=await audit(page,general.hash,[skewProbes[4]]);
  assert.deepEqual(moved.inside,[false]);
  await call('scene.new');
  const left=await call('mesh.create',box([0,0,0],[5,5,5])),right=await call('mesh.create',box([5,0,0],[10,5,5]));
  const faceContact=await call('scene.create',{type:'unite',inputs:[left.hash,right.hash],params:{resolution:48}});
  assert.ifError(faceContact.buildError);
  const contact=await audit(page,faceContact.hash,[[4.95,2.17,2.52],[5.05,2.17,2.52]]);
  assert.ok(contact.manifold);assert.deepEqual(contact.inside,[true,true]);assert.ok(Math.abs(contact.volume/250-1)<.01);
  await call('scene.new');
  const source=await call('scene.create',{type:'cube'}),instance=await call('scene.create',{type:'instance',params:{object:source.hash}});
  const owner=await call('scene.create',{type:'unite',inputs:[instance.hash],params:{resolution:32}});
  assert.ifError(owner.buildError);assert.ok(owner.evaluation.report.triangles);
  const width=id=>page.evaluate(async id=>{const {vertices}=await frameEngine.readGeometry(id);let min=Infinity,max=-Infinity;for(let i=0;i<vertices.length;i+=3){min=Math.min(min,vertices[i]);max=Math.max(max,vertices[i]);}return max-min;},id);
  assert.ok(Math.abs((await width(owner.hash))-100)<.05);
  await call('scene.update',{id:source.hash,params:{'size x':37}});
  const changed=(await inspect()).find(n=>n.hash===owner.hash);
  assert.ifError(changed.buildError);assert.ok(Math.abs((await width(owner.hash))-37)<.05);
  const helper=await call('scene.create',{type:'target',parent:owner.hash});
  await call('scene.convert',{id:owner.hash});const remaining=await inspect();
  assert.equal(remaining.find(r=>r.hash===helper.hash).parent,owner.hash);assert.ok(remaining.some(r=>r.hash===source.hash));
  console.log('Sampled dirty shells, edited operands, native cube and linked Instance passed');
  await surfaceControls(page,call);
  return {pass:true,checks:[{name:'Camera click, pointer and touch Target gestures',pass:true},
    {name:'Unite hierarchy, publication, fill, editable and persistence',pass:true},
    {name:'Surface attributes, sharp features, sub-cell components and final topology',pass:true}],timings:[]};
}
async function copyInputs(page,call,owner,input){
  // Read only the already published result. An API settle/flush here could
  // accidentally make the test itself schedule the missing rebuild.
  await call('scene.update',{id:owner.hash,params:{fast:false,optimize:75}});
  const published=n=>page.waitForFunction(({hash,n})=>{
    const u=frameNodeByHash(hash);
    return FrameSpline.states.get(u.id)?.report?.inputTriangles===n;
  },{hash:owner.hash,n},{timeout:12000});
  const select=id=>call('scene.select',{ids:[id],mode:'object'});
  await select(input.hash);await page.locator('#frame-engine-canvas').focus();
  await page.keyboard.press('Control+d');await published(24);
  await page.keyboard.press('Control+z');await published(12);
  await page.keyboard.press('Control+y');await published(24);
  await select(input.hash);await page.keyboard.press('Control+c');
  await select(owner.hash);await page.keyboard.press('Control+v');await published(36);
  let copy=await page.evaluate(()=>current().nativeHash);
  assert.equal((await call('scene.inspect')).objects.find(n=>n.hash===copy).parent,owner.hash);
  await select(input.hash);
  const handle=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move0')?.suggested);
  assert.ok(handle,'Copy drag requires an object move handle');
  await page.keyboard.down('Control');
  try{
    await page.mouse.move(...handle);await page.mouse.down();await page.mouse.move(handle[0]+65,handle[1],{steps:8});
    await page.waitForFunction(()=>current()?.name==='Dragged box'&&nodes.filter(n=>n.name==='Dragged box').length===4);
    await page.mouse.move(handle[0]+87,handle[1],{steps:3});
    await page.waitForFunction(id=>{
      const u=frameNodeByHash(id),r=FrameSpline.states.get(u.id)?.report;
      return r?.inputTriangles===48&&r.fast===true&&u.params.fast===false;
    },owner.hash,{timeout:12000});
    await page.mouse.up();
  }finally{await page.keyboard.up('Control');}
  await published(48);
  await page.waitForFunction(id=>FrameSpline.states.get(frameNodeByHash(id).id)?.report?.fast===false,owner.hash);
  const extent=await page.evaluate(async id=>{
    const {vertices}=await frameEngine.readGeometry(id);let lo=Infinity,hi=-Infinity;
    for(let i=0;i<vertices.length;i+=3){lo=Math.min(lo,vertices[i]);hi=Math.max(hi,vertices[i]);}return hi-lo;
  },owner.hash);
  assert.ok(extent>5.1,'The released drag must publish the displaced copy');
  await page.keyboard.press('Control+z');await published(36);
  await page.keyboard.press('Control+y');await published(48);
  await select(input.hash);await call('edit.copy');
  const receiver=await page.context().newPage();
  try{
    await receiver.goto(page.url());await ready(receiver);
    const command=(name,args={})=>receiver.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
    await command('scene.new');const dest=await command('scene.create',{type:'unite'});
    await command('transform.apply',{ids:[dest.hash],position:[13,4,2]});
    await command('scene.select',{ids:[dest.hash],mode:'object'});
    const pasted=await command('edit.paste');
    assert.equal(pasted.objects[0].parent,dest.hash);
    const hits=await frontAt(receiver,dest.hash,[[-1.8,.7]]);assert.ok(Math.abs(hits[0]+13)<.05,JSON.stringify(hits));
    await command('edit.copy');const sibling=await command('edit.paste');assert.equal(sibling.objects[0].parent,dest.hash);
    assert.equal((await command('scene.inspect')).objects.find(n=>n.hash===dest.hash).evaluation.report.inputTriangles,24);
  }finally{await receiver.close();await page.bringToFront();}
  console.log('Duplicate, local and cross-tab Paste, Ctrl-drag, Undo and Redo published automatically');
}

async function frontAt(page,hash,samples){
  return page.evaluate(async({hash,samples})=>{
    const {vertices:p,indices:t}=await frameEngine.readGeometry(hash);
    return samples.map(([y,z])=>{
      let first=Infinity;
      for(let i=0;i<t.length;i+=3){
        const a=t[i]*3,b=t[i+1]*3,c=t[i+2]*3;
        const by=p[b+1]-p[a+1],bz=p[b+2]-p[a+2],cy=p[c+1]-p[a+1],cz=p[c+2]-p[a+2],det=by*cz-bz*cy;
        if(!det)continue;
        const u=((y-p[a+1])*cz-(z-p[a+2])*cy)/det,v=(by*(z-p[a+2])-bz*(y-p[a+1]))/det;
        if(u>=0&&v>=0&&u+v<=1)first=Math.min(first,p[a]+u*(p[b]-p[a])+v*(p[c]-p[a]));
      }
      return first;
    });
  },{hash,samples});
}
async function cornerChecks(page,call){
  await call('scene.new');
  const material=await call('mesh.create',box([0,0,0],[20,20,20]));
  const cavity=await call('mesh.create',box([5,5,5],[15,15,15]));
  const u=await call('scene.create',{type:'unite',inputs:[material.hash,cavity.hash],params:{resolution:64}});
  const probes=[[.25,.25,9.731],[1.2,1.2,9.731],[5.25,5.25,9.731],[6.2,6.2,9.731]];
  assert.deepEqual((await audit(page,u.hash,probes)).inside,[true,true,false,false]);
  const flat=[[4.131,9.731],[8.473,7.217],[17.236,15.491]],edge=[[.25,9.731]];
  const cut=[];
  for(const smoothing of [.6,1.2,2.0]){
    const result=await call('scene.update',{id:u.hash,params:{smoothing,optimize:75}});assert.ifError(result.buildError);
    const [x]=await frontAt(page,u.hash,edge);cut.push(x);
    for(const v of await frontAt(page,u.hash,flat))assert.ok(Math.abs(v)<.05,'Flat plane drift '+v);
  }
  const rounded=await audit(page,u.hash,probes);assert.ok(rounded.manifold);
  assert.deepEqual(rounded.inside,[false,true,true,false]);assert.ok(cut[2]>cut[1]&&cut[1]>cut[0]&&cut[2]<2.2,JSON.stringify(cut));
  const [nearTangent,onPlane]=await frontAt(page,u.hash,[[1.8,9.731],[3.0,9.731]]);
  assert.ok(nearTangent>=-.05&&nearTangent<.15&&Math.abs(onPlane)<.05,JSON.stringify({nearTangent,onPlane}));
  const physical=[];
  for(const resolution of [48,96]){
    const settings=await call('scene.update',{id:u.hash,params:{smoothing:1.8,resolution}});
    assert.ifError(settings.buildError);physical.push(...await frontAt(page,u.hash,[[.35,9.731]]));
  }
  assert.ok(physical[0]>.3&&Math.abs(physical[0]-physical[1])<.25,JSON.stringify(physical));
  await call('scene.new');
  const wedge=box([0,0,0],[20,20,20]);for(let i=0;i<wedge.vertices.length;i+=3)wedge.vertices[i]+=.37*wedge.vertices[i+1]+.21*wedge.vertices[i+2];
  const w=await call('mesh.create',wedge),sampled=await call('scene.create',{type:'unite',inputs:[w.hash],params:{resolution:64}});
  const ray=[[4.136,8.241],[8.713,9.532],[13.247,7.847],[15.131,15.349]];
  const curves=[];
  for(const resolution of [64,128]){
    const raw=await call('scene.update',{id:sampled.hash,params:{smoothing:0,resolution,optimize:0}});
    const pitch=raw.evaluation.report.pitch,wedgeEdge=[[.20,9.731],[.45,9.731]];
    const originalEdge=await frontAt(page,sampled.hash,wedgeEdge);
    const filtered=await call('scene.update',{id:sampled.hash,params:{smoothing:2,optimize:0}});
    assert.ifError(filtered.buildError);
    const curve=await frontAt(page,sampled.hash,wedgeEdge);curves.push(curve);
    assert.ok(curve.every((v,i)=>v>originalEdge[i]+.05),JSON.stringify({originalEdge,curve}));
    let fastFaces;
    for(const fast of [true,false]){
      const trial=await call('scene.update',{id:sampled.hash,params:{smoothing:2,optimize:75,fast}});
      assert.ifError(trial.buildError);assert.ok(trial.evaluation.report.reusedVolume&&trial.evaluation.report.reusedField);
      if(fast)fastFaces=trial.evaluation.report.triangles;else assert.ok(trial.evaluation.report.triangles<fastFaces);
      const hits=await frontAt(page,sampled.hash,ray);
      const error=Math.max(...hits.map((x,i)=>Math.abs(x-.37*ray[i][0]-.21*ray[i][1])));
      assert.ok(error<pitch*.10,'Oblique plane deviation '+error);assert.ok((await audit(page,sampled.hash,[])).manifold);
    }
  }
  assert.ok(curves[0].every((v,i)=>Math.abs(v-curves[1][i])<.22),JSON.stringify(curves));
  console.log('Physical rounding on convex, concave and oblique faces',JSON.stringify({cut,physical,curves}));
  await call('scene.new');
  const shear=([x,y,z])=>[x+.27*y+.11*z,y,z];
  const shells=[];
  for(const [lo,hi] of [[[0,0,0],[20,16,10]],[[5,7,2],[15,7.8,8]],[[0,18,0],[20,18.75,10]]]){
    const b=box(lo,hi);for(let i=0;i<b.vertices.length;i+=3)b.vertices.splice(i,3,...shear(b.vertices.slice(i,i+3)));
    shells.push((await call('mesh.create',b)).hash);
  }
  const thin=await call('scene.create',{type:'unite',inputs:shells,params:{resolution:128}});
  const points=[[10,6.8,5],[10,7.4,5],[10,8,5],[10,17.8,5],[10,18.35,5],[10,18.95,5]].map(shear);
  for(const smoothing of [0,.75,2.5]){
    for(const fast of [true,false]){
      const state=await call('scene.update',{id:thin.hash,params:{smoothing,optimize:75,fast}});
      assert.ifError(state.buildError);const result=await audit(page,thin.hash,points);
      assert.ok(result.manifold);assert.deepEqual(result.inside,[true,false,true,false,true,false]);
    }
  }
  console.log('Thin wall and slit retained in both modes at 0, 0.75 and 2.5 mm');
}

async function surfaceControls(page,call){
  const combine=(parts)=>{
    const vertices=[],indices=[];
    for(const part of parts){const base=vertices.length/3;vertices.push(...part.vertices);indices.push(...part.indices.map(i=>i+base));}
    return {vertices,indices};
  };
  const inverted=part=>({...part,indices:part.indices.slice().reverse()});
  // Feed final surface sheets directly to cover debris born during contouring.
  // A nested void in a discarded speck goes with it, a void in the body survives.
  const boundary=combine([box([0,0,0],[8,8,8]),inverted(box([2,2,2],[2.6,2.6,2.6])),
    box([2.1,2.1,2.1],[2.3,2.3,2.3]),box([12,0,0],[12.6,.6,.6]),inverted(box([12.1,.1,.1],[12.4,.4,.4])),
    box([16,0,0],[17,.5,.5]),box([19,0,0],[22,.1,.1])]);
  const filtered=await page.evaluate(async({vertices,indices})=>{
    await frameWasm.ready;
    const mod=frameWasm.compiledModule();
    let memRef=null;
    const {exports:ex}=new WebAssembly.Instance(mod,{env:{emscripten_notify_memory_growth(){}},wasi_snapshot_preview1:{
      fd_close:()=>0,fd_write:(_f,_i,_l,nw)=>{if(memRef&&nw)new DataView(memRef.buffer).setUint32(nw,0,true);return 0;},
      fd_seek:()=>0,fd_read:()=>0,environ_sizes_get:(cp,bp)=>{if(memRef){const d=new DataView(memRef.buffer);d.setUint32(cp,0,true);d.setUint32(bp,0,true);}return 0;},
      environ_get:()=>0,proc_exit:c=>{throw Error('WASM exit '+c);},clock_time_get:()=>0
    }});
    memRef=ex.memory;ex._initialize?.();
    const mesh=ex.frame_wasm_unite_begin_surface(),ptr=ex.frame_wasm_alloc(32);
    try{
      ex.frame_wasm_unite_resize_surface(mesh,vertices.length/3,indices.length);
      new Float32Array(ex.memory.buffer,ex.frame_wasm_unite_surface_vertices(mesh),vertices.length).set(vertices);
      new Uint32Array(ex.memory.buffer,ex.frame_wasm_unite_surface_indices(mesh),indices.length).set(indices);
      ex.frame_wasm_unite_finish_surface(mesh,1,ptr);ex.frame_wasm_unite_surface_counts(mesh,ptr+16);
      const stats=new Uint32Array(ex.memory.buffer,ptr,8);
      return {input:stats[0],discarded:stats[1],result:stats[5]/3};
    }finally{ex.frame_wasm_free(ptr);ex.frame_wasm_unite_end_surface(mesh);}
  },boundary);
  assert.deepEqual(filtered,{input:84,discarded:2,result:48});
  await call('scene.new');
  const solids=combine([
    box([0,0,0],[16,8,8]),box([2,9,1],[2.5,9.5,1.5]),box([2.1,9.1,1.1],[2.4,9.4,1.4]),
    box([6,9.5,1],[8.2,11.2,2.8]),box([10,9.5,1],[13.5,11.2,2.8]),box([12,7.8,1],[13.5,9.0,2.5]),
    box([2.5,1.5,1.5],[4.8,3.8,3.8]),box([3.4,2.4,2.4],[3.8,2.8,2.8])
  ]);
  const source=await call('mesh.create',solids);
  const initial=await call('scene.create',{type:'unite',inputs:[source.hash],params:{resolution:16}});
  const probes=[[2.04,9.23,1.28],[2.2,9.22,1.27],[7.1,10.35,1.9],[11.75,10.35,1.9],
    [12.75,8.4,1.75],[3.1,2.6,2.6],[3.6,2.6,2.6],[1.2,1.2,1.2]];
  const inside=[false,false,true,true,true,false,false,true],raw=await audit(page,initial.hash,probes);
  assert.ifError(initial.buildError);assert.equal(initial.evaluation.report.droppedInputSolids,2);
  assert.deepEqual(raw.inside,inside);assert.ok(raw.manifold);
  await page.locator('#tabAttributes').click();
  for(const key of ['smoothing','optimize']){
    const input=page.locator('#attrContent input[data-field="'+key+'"]');await input.fill(key==='smoothing'?'.45':'100');await input.press('Enter');
  }
  const owner=(await call('scene.inspect')).objects.find(n=>n.hash===initial.hash);
  assert.deepEqual(owner.params,{resolution:16,smoothing:.45,optimize:100,fast:true});assert.ifError(owner.buildError);
  for(const name of ['smoothing','optimize']){
    const field=await call('fields.read',{owner:owner.hash,field:'param:'+name});assert.equal(field.unit,name==='smoothing'?'mm':'%');assert.equal(field.access,'read-write');
  }
  await page.locator('#attrContent input:focus').evaluateAll(es=>es.forEach(e=>e.blur()));
  await page.keyboard.press('Control+z');await page.waitForFunction(id=>frameNodeByHash(id).params.optimize===0,owner.hash);
  assert.equal((await call('scene.inspect')).objects.find(n=>n.hash===owner.hash).params.smoothing,.45);
  await page.keyboard.press('Control+y');await page.waitForFunction(id=>frameNodeByHash(id).params.optimize===100,owner.hash);
  const redone=(await call('scene.inspect')).objects.find(n=>n.hash===owner.hash);
  assert.ifError(redone.buildError);assert.ok(redone.evaluation.report.triangles>0);
  const exact=await audit(page,owner.hash,probes);assert.ok(exact.manifold);assert.deepEqual(exact.inside,inside);
  assert.ok(Math.abs(raw.volume-exact.volume)<raw.volume*.15,JSON.stringify({raw,exact}));assert.equal(exact.faces,redone.evaluation.report.triangles);
  assert.ok(exact.faces<redone.evaluation.report.rawTriangles);
  const toggle=page.locator('#attrContent button[data-field="fast"]');
  assert.equal(await toggle.getAttribute('aria-pressed'),'true');await toggle.click();
  const final=(await call('scene.inspect')).objects.find(n=>n.hash===owner.hash);
  assert.equal(final.params.fast,false);assert.ok(final.evaluation.report.reusedField);
  assert.ok(final.evaluation.report.triangles<=exact.faces);assert.ok((await audit(page,owner.hash,probes)).manifold);
  const file=await call('scene.export',{includeData:true});await call('scene.open',{name:'unite-controls.hash',base64:file.base64});
  const loaded=(await call('scene.inspect')).objects.find(n=>n.type==='unite');assert.deepEqual(loaded.params,final.params);
  await assert.rejects(call('scene.update',{id:loaded.hash,params:{optimize:101}}));
  const oldFile=await page.evaluate(async id=>{
    const n=frameNodeByHash(id);n.params={resolution:n.params.resolution};frameSyncEngineVisibility();
    return (await frameAI.call('scene.export',{includeData:true})).base64;
  },loaded.hash);
  await call('scene.open',{name:'legacy-unite.hash',base64:oldFile});
  assert.deepEqual((await call('scene.inspect')).objects.find(n=>n.type==='unite').params,{resolution:16,smoothing:0,optimize:0,fast:true});
  const percentFile=await page.evaluate(async()=>{
    const n=nodes.find(n=>n.type==='unite');n.params={resolution:16,smoothing:50,optimize:25};frameSyncEngineVisibility();
    return (await frameAI.call('scene.export',{includeData:true})).base64;
  });
  await call('scene.open',{name:'percent-unite.hash',base64:percentFile});
  const migrated=(await call('scene.inspect')).objects.find(n=>n.type==='unite');
  assert.equal(migrated.params.fast,true);assert.ok(Math.abs(migrated.params.smoothing-.325)<1e-8,JSON.stringify(migrated.params));
  await call('scene.new');
  const dust=await call('mesh.create',combine([box([0,0,0],[.4,.4,.4]),box([16,0,0],[16.4,.4,.4])]));
  const cleared=await call('scene.create',{type:'unite',inputs:[dust.hash],params:{resolution:8}});
  assert.ifError(cleared.buildError);assert.equal(cleared.evaluation.report.triangles,0);assert.equal(cleared.evaluation.report.droppedInputSolids,2);
  await call('scene.new');
  // A smooth closed surface with a small, deterministic radial ripple.
  const vertices=[0,0,-10],indices=[],rings=17,sides=32;
  for(let j=1;j<=rings;j++){
    const theta=Math.PI*j/(rings+1);
    for(let i=0;i<sides;i++){
      const phi=i*2*Math.PI/sides,r=10+.18*Math.sin(8*theta)*Math.cos(9*phi);
      vertices.push(r*Math.sin(theta)*Math.cos(phi),r*Math.sin(theta)*Math.sin(phi),-r*Math.cos(theta));
    }
  }
  const end=vertices.length/3;vertices.push(0,0,10);
  for(let i=0;i<sides;i++){
    const a=1+i,b=1+(i+1)%sides;indices.push(0,b,a);
    for(let j=0;j<rings-1;j++){const A=a+j*sides,B=b+j*sides;indices.push(A,B,B+sides,A,B+sides,A+sides);}
    indices.push(a+(rings-1)*sides,b+(rings-1)*sides,end);
  }
  const sphere=await call('mesh.create',{vertices,indices}),u=await call('scene.create',{type:'unite',inputs:[sphere.hash],params:{resolution:60}});
  assert.ifError(u.buildError);
  const roughness=id=>page.evaluate(async id=>{
    const {vertices:v,indices:t}=await frameEngine.readGeometry(id),axis=new Float64Array(v.length),lap=new Float64Array(v.length),degree=new Uint32Array(v.length/3);
    for(let i=0;i<t.length;i+=3){
      const a=t[i]*3,b=t[i+1]*3,c=t[i+2]*3,dx=v[b]-v[a],dy=v[b+1]-v[a+1],dz=v[b+2]-v[a+2],ex=v[c]-v[a],ey=v[c+1]-v[a+1],ez=v[c+2]-v[a+2];
      const n=[dy*ez-dz*ey,dz*ex-dx*ez,dx*ey-dy*ex],l=Math.hypot(...n);
      for(let j=0;j<3;j++){const p=t[i+j]*3,q=t[i+(j+1)%3]*3;degree[p/3]++;for(let k=0;k<3;k++){axis[p+k]+=n[k]/l;lap[p+k]+=v[q+k]-v[p+k];}}
    }
    let sum=0;for(let i=0;i<v.length;i+=3){const len=Math.hypot(axis[i],axis[i+1],axis[i+2]);if(len)sum+=((lap[i]*axis[i]+lap[i+1]*axis[i+1]+lap[i+2]*axis[i+2])/(degree[i/3]*len))**2;}
    return Math.sqrt(sum/degree.length);
  },id);
  const before=await audit(page,u.hash,[]),noise=await roughness(u.hash);
  const rounded=await call('scene.update',{id:u.hash,params:{smoothing:.50}});
  assert.ifError(rounded.buildError);assert.ok(rounded.evaluation.report.triangles>0);
  const afterNoise=await roughness(u.hash);assert.ok(afterNoise<noise,'roughness '+noise+' -> '+afterNoise);
  const reduced=await call('scene.update',{id:u.hash,params:{optimize:75}});
  assert.ifError(reduced.buildError);
  const after=await audit(page,u.hash,[[0,.713,.627],[15,.457,.319]]);
  assert.ok(after.manifold);assert.deepEqual(after.inside,[true,false]);assert.ok(after.faces<before.faces*.65,JSON.stringify(reduced.evaluation.report));
  assert.ok(Math.abs(after.volume/before.volume-1)<.015);
  console.log('Sub-cell solids, retained cavities and ribs, numeric attributes, field smoothing and adaptive tessellation passed',
    {before:before.faces,after:after.faces,noise,afterNoise});
  await cornerChecks(page,call);
  await regionKernelChecks();await regionBrowserChecks(page,call);
}
  return {uniteGeneratorChecks};
})();
export {uniteGeneratorChecks};

// --- unite-quality-gpu.mjs ---
const {uniteQualityGpuChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  const F=Math.fround;
const qadd=(a,b)=>F(F(a)+F(b)),qsub=(a,b)=>F(F(a)-F(b)),qmul=(a,b)=>F(F(a)*F(b)),qdiv=(a,b)=>F(F(a)/F(b)),qsqrt=a=>F(Math.sqrt(F(a)));
const ROW_START=[0,4,7,9],EIGHT_EPS=F(8*2**-23),ORTHO_TOL=F(2e-7);

function qhypot2(a,b){const s=Math.max(Math.abs(a),Math.abs(b));if(!s)return F(0);const x=qdiv(a,s),y=qdiv(b,s);return qmul(s,qsqrt(qadd(qmul(x,x),qmul(y,y))));}
function qhypot3(a,b,c){const s=Math.max(Math.abs(a),Math.abs(b),Math.abs(c));if(!s)return F(0);const x=qdiv(a,s),y=qdiv(b,s),z=qdiv(c,s);return qmul(s,qsqrt(qadd(qadd(qmul(x,x),qmul(y,y)),qmul(z,z))));}

function qefCreate(n){return {data:new Float32Array(n*16),count:new Uint32Array(n)};}
function qefReset(pool,id,cx=0,cy=0,cz=0){const b=id*16;pool.data.fill(0,b,b+16);pool.data[b+13]=F(cx);pool.data[b+14]=F(cy);pool.data[b+15]=F(cz);pool.count[id]=0;}
function qefAppend(data,base,work){
  for(let k=0;k<4;k++){
    const below=work[k];if(below===0)continue;
    const idx=base+ROW_START[k],diag=data[idx],r=qhypot2(diag,below),c=qdiv(diag,r),s=qdiv(below,r);
    data[idx]=r;work[k]=0;
    for(let j=k+1;j<4;j++){const e=idx+j-k,top=data[e],bot=work[j];data[e]=qadd(qmul(c,top),qmul(s,bot));work[j]=qsub(qmul(c,bot),qmul(s,top));}
  }
}
function qefAddPlane(pool,id,px,py,pz,nx,ny,nz,work){
  px=F(px);py=F(py);pz=F(pz);nx=F(nx);ny=F(ny);nz=F(nz);
  const b=id*16,d=pool.data,x=qsub(px,d[b+13]),y=qsub(py,d[b+14]),z=qsub(pz,d[b+15]),cnt=++pool.count[id];
  if(cnt===1){d[b+10]=x;d[b+11]=y;d[b+12]=z;}
  else{d[b+10]=qadd(d[b+10],qdiv(qsub(x,d[b+10]),cnt));d[b+11]=qadd(d[b+11],qdiv(qsub(y,d[b+11]),cnt));d[b+12]=qadd(d[b+12],qdiv(qsub(z,d[b+12]),cnt));}
  work[0]=nx;work[1]=ny;work[2]=nz;work[3]=qadd(qadd(qmul(nx,x),qmul(ny,y)),qmul(nz,z));
  qefAppend(d,b,work);
}
function qefMerge(dstPool,dstId,srcPool,srcId,work){
  const sCnt=srcPool.count[srcId];if(!sCnt)return;
  const dCnt=dstPool.count[dstId],tot=dCnt+sCnt;dstPool.count[dstId]=tot;
  const dd=dstPool.data,sd=srcPool.data,dst=dstId*16,src=srcId*16;
  const dx=qsub(sd[src+13],dd[dst+13]),dy=qsub(sd[src+14],dd[dst+14]),dz=qsub(sd[src+15],dd[dst+15]);
  const mx=qadd(sd[src+10],dx),my=qadd(sd[src+11],dy),mz=qadd(sd[src+12],dz);
  if(!dCnt){dd[dst+10]=mx;dd[dst+11]=my;dd[dst+12]=mz;}
  else{const w=qdiv(sCnt,tot);dd[dst+10]=qadd(dd[dst+10],qmul(w,qsub(mx,dd[dst+10])));dd[dst+11]=qadd(dd[dst+11],qmul(w,qsub(my,dd[dst+11])));dd[dst+12]=qadd(dd[dst+12],qmul(w,qsub(mz,dd[dst+12])));}
  for(let r=0;r<4;r++){
    work[0]=0;work[1]=0;work[2]=0;work[3]=0;
    const rb=src+ROW_START[r];for(let c=r;c<4;c++)work[c]=sd[rb+c-r];
    if(r<3)work[3]=qadd(work[3],qadd(qadd(qmul(work[0],dx),qmul(work[1],dy)),qmul(work[2],dz)));
    qefAppend(dd,dst,work);
  }
}
function qefEval(pool,id,x,y,z){
  const d=pool.data,b=id*16;
  const e0=qsub(qadd(qadd(qmul(d[b],x),qmul(d[b+1],y)),qmul(d[b+2],z)),d[b+3]);
  const e1=qsub(qadd(qmul(d[b+4],y),qmul(d[b+5],z)),d[b+6]);
  const e2=qsub(qmul(d[b+7],z),d[b+8]);
  return qadd(qadd(qmul(e0,e0),qmul(e1,e1)),qadd(qmul(e2,e2),qmul(d[b+9],d[b+9])));
}
function qefSolveCPU(pool,id,halfSize,relCutoff=1e-5){
  halfSize=F(halfSize);relCutoff=F(relCutoff);
  const count=pool.count[id];if(!count)return [0,0,0,0,0,0,0,0];
  const d=pool.data,base=id*16,w=new Float32Array(64);
  const A=4,V=13,RHS=22,SIGMA=25,CAND=28,DELTA=31,BEST=34,MEAN=37,BASE_R=40,BASE_B=49;
  const cdot=(p,q)=>qadd(qadd(qmul(w[A+p],w[A+q]),qmul(w[A+3+p],w[A+3+q])),qmul(w[A+6+p],w[A+6+q]));
  w[BASE_R]=d[base];w[BASE_R+1]=d[base+1];w[BASE_R+2]=d[base+2];
  w[BASE_R+3]=0;w[BASE_R+4]=d[base+4];w[BASE_R+5]=d[base+5];
  w[BASE_R+6]=0;w[BASE_R+7]=0;w[BASE_R+8]=d[base+7];
  w[BASE_B]=d[base+3];w[BASE_B+1]=d[base+6];w[BASE_B+2]=d[base+8];
  w[MEAN]=d[base+10];w[MEAN+1]=d[base+11];w[MEAN+2]=d[base+12];
  let scale=F(0);
  for(let r=0;r<3;r++){const k=BASE_R+r*3;scale=Math.max(scale,Math.abs(w[BASE_B+r]),qmul(qadd(qadd(Math.abs(w[k]),Math.abs(w[k+1])),Math.abs(w[k+2])),halfSize));}
  const tieAbs=qmul(qmul(EIGHT_EPS,scale),qmul(EIGHT_EPS,scale));
  let bestE=Infinity,bestD=Infinity,rank=0,sMax=0,sMin=0;
  for(let act=0;act<27;act++){
    const sx=act%3,sy=Math.floor(act/3)%3,sz=Math.floor(act/9);
    w[CAND]=sx===0?w[MEAN]:sx===1?F(-halfSize):halfSize;
    w[CAND+1]=sy===0?w[MEAN+1]:sy===1?F(-halfSize):halfSize;
    w[CAND+2]=sz===0?w[MEAN+2]:sz===1?F(-halfSize):halfSize;
    for(let r=0;r<3;r++){
      const k=BASE_R+r*3,a=A+r*3;
      w[a]=sx===0?w[k]:0;w[a+1]=sy===0?w[k+1]:0;w[a+2]=sz===0?w[k+2]:0;
      w[RHS+r]=qsub(w[BASE_B+r],qadd(qadd(qmul(w[k],w[CAND]),qmul(w[k+1],w[CAND+1])),qmul(w[k+2],w[CAND+2])));
    }
    w.fill(0,V,V+9);w[V]=1;w[V+4]=1;w[V+8]=1;
    for(let sweep=0;sweep<16;sweep++){
      let ch=false;
      for(let p=0;p<2;p++)for(let q=p+1;q<3;q++){
        const al=cdot(p,p),be=cdot(q,q);if(!al||!be)continue;
        const ga=cdot(p,q),lim=qmul(ORTHO_TOL,qmul(qsqrt(al),qsqrt(be)));if(Math.abs(ga)<=lim)continue;
        const de=qmul(qsub(be,al),F(0.5)),den=qadd(Math.abs(de),qhypot2(de,ga)),mag=qdiv(Math.abs(ga),den);
        const tan=de===0?F(1):((de>0)===(ga>0)?mag:F(-mag)),c=qdiv(1,qsqrt(qadd(1,qmul(tan,tan)))),s=qmul(c,tan);
        for(let r=0;r<3;r++){const ap=A+r*3+p,aq=A+r*3+q,x=w[ap],y=w[aq];w[ap]=qsub(qmul(c,x),qmul(s,y));w[aq]=qadd(qmul(s,x),qmul(c,y));const vp=V+r*3+p,vq=V+r*3+q,vx=w[vp],vy=w[vq];w[vp]=qsub(qmul(c,vx),qmul(s,vy));w[vq]=qadd(qmul(s,vx),qmul(c,vy));}
        ch=true;
      }
      if(!ch)break;
    }
    let m=F(0);for(let c=0;c<3;c++){w[SIGMA+c]=qhypot3(w[A+c],w[A+3+c],w[A+6+c]);m=Math.max(m,w[SIGMA+c]);}
    w[DELTA]=0;w[DELTA+1]=0;w[DELTA+2]=0;
    let rk=0;if(m>0){const cut=qmul(relCutoff,m);for(let c=0;c<3;c++){const s=w[SIGMA+c];if(!s||s<cut)continue;rk++;const proj=qadd(qadd(qmul(qdiv(w[A+c],s),w[RHS]),qmul(qdiv(w[A+3+c],s),w[RHS+1])),qmul(qdiv(w[A+6+c],s),w[RHS+2]));const coef=qdiv(proj,s);for(let r=0;r<3;r++)w[DELTA+r]=qadd(w[DELTA+r],qmul(w[V+r*3+c],coef));}}
    if(act===0){rank=rk;sMax=Math.max(w[SIGMA],w[SIGMA+1],w[SIGMA+2]);sMin=Math.min(w[SIGMA],w[SIGMA+1],w[SIGMA+2]);}
    if(sx===0)w[CAND]=qadd(w[CAND],w[DELTA]);if(sy===0)w[CAND+1]=qadd(w[CAND+1],w[DELTA+1]);if(sz===0)w[CAND+2]=qadd(w[CAND+2],w[DELTA+2]);
    const x=w[CAND],y=w[CAND+1],z=w[CAND+2];
    if(!Number.isFinite(x)||!Number.isFinite(y)||!Number.isFinite(z)||Math.abs(x)>halfSize||Math.abs(y)>halfSize||Math.abs(z)>halfSize)continue;
    const e=qefEval(pool,id,x,y,z),dx=qsub(x,w[MEAN]),dy=qsub(y,w[MEAN+1]),dz=qsub(z,w[MEAN+2]),dist=qadd(qadd(qmul(dx,dx),qmul(dy,dy)),qmul(dz,dz));
    let take=bestE===Infinity;if(!take){const tie=qadd(tieAbs,qmul(EIGHT_EPS,Math.max(e,bestE)));take=e<qsub(bestE,tie)||(Math.abs(qsub(e,bestE))<=tie&&dist<bestD);}
    if(take){bestE=e;bestD=dist;w[BEST]=x;w[BEST+1]=y;w[BEST+2]=z;}
  }
  return [w[BEST],w[BEST+1],w[BEST+2],bestE,qsqrt(qdiv(bestE,count)),sMax,sMin,rank];
}

function unit(v){const l=Math.hypot(...v)||1;return [F(v[0]/l),F(v[1]/l),F(v[2]/l)];}

function rotatedBox(lo,hi,rx,ry,rz,tx=0,ty=0,tz=0){
  const cx=Math.cos(rx),sx=Math.sin(rx),cy=Math.cos(ry),sy=Math.sin(ry),cz=Math.cos(rz),sz=Math.sin(rz);
  const rot=([x,y,z])=>{
    const y1=cx*y-sx*z,z1=sx*y+cx*z;
    const x2=cy*x+sy*z1,z2=-sy*x+cy*z1;
    return [F(cz*x2-sz*y1+tx),F(sz*x2+cz*y1+ty),F(z2+tz)];
  };
  const corners=[];
  for(let k=0;k<2;k++)for(let j=0;j<2;j++)for(let i=0;i<2;i++)corners.push(...rot([i?hi[0]:lo[0],j?hi[1]:lo[1],k?hi[2]:lo[2]]));
  return {vertices:corners,indices:[0,2,3,0,3,1,4,5,7,4,7,6,0,1,5,0,5,4,2,6,7,2,7,3,0,4,6,0,6,2,1,3,7,1,7,5]};
}
function rotatedCylinder(radius,height,sides,rx,ry,tx=0,ty=0,tz=0){
  const vertices=[],indices=[];
  const cx=Math.cos(rx),sx=Math.sin(rx),cy=Math.cos(ry),sy=Math.sin(ry);
  const xform=([x,y,z])=>{const y1=cx*y-sx*z,z1=sx*y+cx*z;return [F(cy*x+sy*z1+tx),F(y1+ty),F(-sy*x+cy*z1+tz)];};
  for(const z of [0,height])for(let i=0;i<sides;i++){const a=2*Math.PI*i/sides;vertices.push(...xform([radius*Math.cos(a),radius*Math.sin(a),z]));}
  const c0=vertices.length/3;vertices.push(...xform([0,0,0]));
  const c1=vertices.length/3;vertices.push(...xform([0,0,height]));
  for(let i=0;i<sides;i++){
    const j=(i+1)%sides;
    indices.push(i,j,j+sides,i,j+sides,i+sides,c0,j,i,c1,i+sides,j+sides);
  }
  return {vertices,indices};
}
function sphereMesh(radius,subdivisions=2,tx=0,ty=0,tz=0){
  const verts=[0,0,-1, 1,0,0, 0,1,0, -1,0,0, 0,-1,0, 0,0,1];
  let tris=[0,2,1,0,3,2,0,4,3,0,1,4,5,1,2,5,2,3,5,3,4,5,4,1];
  for(let s=0;s<subdivisions;s++){
    const midCache=new Map(),next=[];
    const mid=(a,b)=>{
      const k=a<b?a+':'+b:b+':'+a;if(midCache.has(k))return midCache.get(k);
      const x=verts[3*a]+verts[3*b],y=verts[3*a+1]+verts[3*b+1],z=verts[3*a+2]+verts[3*b+2],l=Math.hypot(x,y,z);
      const id=verts.length/3;verts.push(x/l,y/l,z/l);midCache.set(k,id);return id;
    };
    for(let i=0;i<tris.length;i+=3){
      const a=tris[i],b=tris[i+1],c=tris[i+2],ab=mid(a,b),bc=mid(b,c),ca=mid(c,a);
      next.push(a,ab,ca,ab,b,bc,ca,bc,c,ab,bc,ca);
    }
    tris=next;
  }
  const vertices=[];for(let i=0;i<verts.length;i+=3)vertices.push(F(verts[i]*radius+tx),F(verts[i+1]*radius+ty),F(verts[i+2]*radius+tz));
  return {vertices,indices:tris};
}

function manifoldAudit(vertices,indices,probes=[]){
  const nv=vertices.length/3,slots=new Uint32Array(2**Math.ceil(Math.log2(Math.max(8,indices.length)))),mate=new Uint32Array(indices.length);
  const next=c=>c%3===2?c-2:c+1;
  let sixVol=0,minArea2=Infinity;
  for(let i=0;i<indices.length;i+=3){
    for(let j=0;j<3;j++){
      const c=i+j,a=indices[c],b=indices[next(c)],lo=Math.min(a,b),hi=Math.max(a,b);
      let h=(Math.imul(lo+1,0x9e3779b1)^Math.imul(hi+1,0x85ebca6b));h=Math.imul(h^(h>>>16),0x7feb352d);
      let k=(h^(h>>>15))&(slots.length-1);
      while(slots[k]){
        const p=slots[k]-1,x=indices[p],y=indices[next(p)];
        if(Math.min(x,y)===lo&&Math.max(x,y)===hi){if(mate[p]||x===a)mate[p]=0xffffffff;else{mate[p]=c+1;mate[c]=p+1;}break;}
        k=(k+1)&(slots.length-1);
      }
      if(!slots[k])slots[k]=c+1;
    }
    const a=indices[i]*3,b=indices[i+1]*3,c=indices[i+2]*3;
    const ux=vertices[b]-vertices[a],uy=vertices[b+1]-vertices[a+1],uz=vertices[b+2]-vertices[a+2];
    const vx=vertices[c]-vertices[a],vy=vertices[c+1]-vertices[a+1],vz=vertices[c+2]-vertices[a+2];
    const nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx;
    minArea2=Math.min(minArea2,nx*nx+ny*ny+nz*nz);
    sixVol+=(vertices[a]-vertices[0])*nx+(vertices[a+1]-vertices[1])*ny+(vertices[a+2]-vertices[2])*nz;
  }
  let badEdges=0,badVertexLinks=0;
  for(const e of slots)if(e&&(!mate[e-1]||mate[e-1]===0xffffffff))badEdges++;
  if(!badEdges){
    const seen=new Uint8Array(indices.length),fan=new Uint8Array(nv);
    for(let i=0;i<indices.length;i++)if(!seen[i]){
      const v=indices[i];if(fan[v])badVertexLinks++;fan[v]=1;
      let c=i;do{seen[c]=1;c=next(mate[c]-1);}while(!seen[c]);
    }
  }
  const inside=probes.map(([px,py,pz])=>{
    let w=0;
    for(let i=0;i<indices.length;i+=3){
      const a=indices[i]*3,b=indices[i+1]*3,c=indices[i+2]*3;
      const ax=vertices[a]-px,ay=vertices[a+1]-py,az=vertices[a+2]-pz,bx=vertices[b]-px,by=vertices[b+1]-py,bz=vertices[b+2]-pz,cx=vertices[c]-px,cy=vertices[c+1]-py,cz=vertices[c+2]-pz;
      const la=Math.hypot(ax,ay,az),lb=Math.hypot(bx,by,bz),lc=Math.hypot(cx,cy,cz);
      const det=ax*(by*cz-bz*cy)+ay*(bz*cx-bx*cz)+az*(bx*cy-by*cx);
      const dotSum=la*lb*lc+lc*(ax*bx+ay*by+az*bz)+la*(bx*cx+by*cy+bz*cz)+lb*(cx*ax+cy*ay+cz*az);
      w+=Math.atan2(det,dotSum);
    }
    return w>Math.PI;
  });
  return {badEdges,badVertexLinks,minArea2,volume:sixVol/6,inside,manifold:badEdges===0&&badVertexLinks===0&&minArea2>0&&sixVol>0};
}

async function uniteQualityGpuChecks(page){
  const checks=[],timings=[],errors=[];
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const onErr=e=>errors.push(e.message);
  page.on('pageerror',onErr);
  try{
    await page.evaluate(()=>{
      const d=frameEngine.renderer.device;
      if(d.adapterInfo.isFallbackAdapter)throw Error('Hardware WebGPU adapter required');
      window.__qGpuErrs=[];d.addEventListener('uncapturederror',e=>__qGpuErrs.push(e.error.message));
    });

    // 1. Differential GPU vs CPU QR-QEF test across 8 deterministic cases.
    const pool=qefCreate(8),work=new Float32Array(64),meta=new Uint32Array(8*4),metaView=new DataView(meta.buffer);
    const setMeta=(id,half,cut)=>{meta[4*id]=pool.count[id];metaView.setFloat32(4*(4*id+1),F(half),true);metaView.setFloat32(4*(4*id+2),F(cut),true);};
    // Case 0: Rank-1 plane
    qefReset(pool,0,0,0,0);qefAddPlane(pool,0,0,0,0.2,0,0,1,work);qefAddPlane(pool,0,0.2,0.1,0.2,0,0,1,work);setMeta(0,0.5,1e-5);
    // Case 1: Rank-2 crease
    qefReset(pool,1,0,0,0);qefAddPlane(pool,1,0.2,0,0,1,0,0,work);qefAddPlane(pool,1,0,-0.15,0,0,1,0,work);setMeta(1,0.5,1e-5);
    // Case 2: Rank-3 corner
    qefReset(pool,2,0,0,0);qefAddPlane(pool,2,0.2,0,0,1,0,0,work);qefAddPlane(pool,2,0,-0.15,0,0,1,0,work);qefAddPlane(pool,2,0,0,0.1,0,0,1,work);setMeta(2,0.5,1e-5);
    // Case 3: Antipodal normals
    qefReset(pool,3,0,0,0);qefAddPlane(pool,3,0.1,0,0,1,0,0,work);qefAddPlane(pool,3,-0.1,0,0,-1,0,0,work);setMeta(3,0.5,1e-5);
    // Case 4: Shallow feature (1e-5 tilt retained at cutoff=1e-5)
    const sn=unit([1,2e-4,0]);
    qefReset(pool,4,0,0,0);qefAddPlane(pool,4,0.1,0,0,1,0,0,work);qefAddPlane(pool,4,0.1,0.3,0,...sn,work);setMeta(4,0.5,1e-5);
    // Case 5: Active-set box boundary minimum (unconstrained minimizer outside [-0.5,0.5]^3)
    const nSlant=unit([1,0.2,0]),nSlant2=unit([1,-0.2,0]);
    qefReset(pool,5,0,0,0);qefAddPlane(pool,5,1.2,0,0,...nSlant,work);qefAddPlane(pool,5,1.2,0,0,...nSlant2,work);setMeta(5,0.5,1e-5);
    // Case 6: Large offset (500, -300, 200) mm
    qefReset(pool,6,500,-300,200);qefAddPlane(pool,6,500.25,-300,200,1,0,0,work);qefAddPlane(pool,6,500,-300.125,200,0,1,0,work);qefAddPlane(pool,6,500,-300,200.3,0,0,1,work);setMeta(6,0.5,1e-5);
    // Case 7: Shifted child qefMerge
    const child=qefCreate(2);
    qefReset(child,0,500.25,-299.75,200.25);qefAddPlane(child,0,500.35,-299.75,200.25,1,0,0,work);
    qefReset(child,1,499.75,-300.25,199.75);qefAddPlane(child,1,499.75,-300.125,199.75,0,1,0,work);qefAddPlane(child,1,499.75,-300.25,200.1,0,0,1,work);
    qefReset(pool,7,500,-300,200);qefMerge(pool,7,child,0,work);qefMerge(pool,7,child,1,work);setMeta(7,1.0,1e-5);

    const cpuQef=Array.from({length:8},(_,i)=>qefSolveCPU(pool,i,i===7?1.0:0.5,1e-5));
    const qefStart=performance.now();
    const gpuQef=await page.evaluate(async({d,m})=>{
      const r=await frameEngine.unite.solveQefGPU(new Float32Array(d),new Uint32Array(m),8);
      return Array.from(r.solutions);
    },{d:Array.from(pool.data),m:Array.from(meta)});
    timings.push({name:'GPU QR QEF batch (8 cases)',ms:performance.now()-qefStart});
    let maxPosDiff=0,maxErrDiff=0;
    for(let i=0;i<8;i++){
      const c=cpuQef[i],g=gpuQef.slice(8*i,8*i+8);
      const pd=Math.hypot(c[0]-g[0],c[1]-g[1],c[2]-g[2]),ed=Math.abs(c[4]-g[4]);
      maxPosDiff=Math.max(maxPosDiff,pd);maxErrDiff=Math.max(maxErrDiff,ed);
      check(`QEF differential case ${i} rank and position`,g[7]===c[7]&&pd<1e-4&&ed<1e-4,{i,cpu:c,gpu:g,pd,ed});
    }
    check('GPU QR QEF matches strict f32 CPU reference',maxPosDiff<1e-4&&maxErrDiff<1e-4,{maxPosDiff,maxErrDiff});

    // 2. Differential GPU SDF Relaxation tests (Newton raw grad, flip backtrack, rollback, thin wall, locks, sphere) via real sparse SDF.
    const relaxStart=performance.now();
    const relaxRes=await page.evaluate(async()=>{
      const packSparseField=(origin,pitch,dims,fn)=>{
        const [nx,ny,nz]=dims,tx=Math.ceil(nx/8),ty=Math.ceil(ny/8),tz=Math.ceil(nz/8),tiles=tx*ty*tz;
        const map=new Int32Array(tiles),bricks=[];
        for(let bz=0;bz<tz;bz++)for(let by=0;by<ty;by++)for(let bx=0;bx<tx;bx++){
          let allPos=true,allNeg=true;
          const vals=new Int16Array(512);
          for(let lz=0;lz<8;lz++){
            const z=bz*8+lz,pz=origin[2]+Math.min(nz-1,z)*pitch;
            for(let ly=0;ly<8;ly++){
              const y=by*8+ly,py=origin[1]+Math.min(ny-1,y)*pitch;
              for(let lx=0;lx<8;lx++){
                const x=bx*8+lx,px=origin[0]+Math.min(nx-1,x)*pitch;
                const phi=fn(px,py,pz);
                const s=Math.max(-4095,Math.min(4095,Math.round((-phi/pitch)*4095)));
                vals[lx+((ly+(lz<<3))<<3)]=s;
                if(s!==-4095)allNeg=false;
                if(s!==4095)allPos=false;
              }
            }
          }
          const ti=bx+tx*(by+ty*bz);
          if(allPos)map[ti]=-2;
          else if(allNeg)map[ti]=-1;
          else{map[ti]=bricks.length;bricks.push(vals);}
        }
        const out=new Int32Array(4+tiles+bricks.length*256);
        out[0]=tx;out[1]=ty;out[2]=tz;out[3]=tiles;
        out.set(map,4);
        for(let i=0;i<bricks.length;i++){
          const src=bricks[i],base=4+tiles+i*256;
          for(let j=0;j<256;j++)out[base+j]=(src[2*j]&0xffff)|(src[2*j+1]<<16);
        }
        return {fieldMode:0,origin,pitch,dims,packedField:out};
      };

      const linZField=packSparseField([-1,-1,-3],1,[8,8,8],(_x,_y,z)=>0.25*z);
      const planeZField=packSparseField([-1,-1,-2],1,[8,8,8],(_x,_y,z)=>z);
      const slabZField=packSparseField([-1,-1,-0.8],0.2,[20,20,12],(_x,_y,z)=>Math.abs(z)-0.1);
      const absZField=packSparseField([-1,-1,-1],1,[8,8,8],(_x,_y,z)=>Math.abs(z));

      // A. Raw non-unit gradient phi=0.25*z -> 1-step projection lands at z=0.
      const patchP=new Float32Array([0,0,0, 2,0,0, 2,2,0, 0,2,0, 1,1,0.08]);
      const patchI=new Uint32Array([0,1,4, 1,2,4, 2,3,4, 3,0,4]);
      const newtonProp=new Float32Array(patchP);
      const newton=await frameEngine.unite.relaxMeshGPU({positions:patchP,indices:patchI,vertexLocks:new Uint8Array([1,1,1,1,0])},
        linZField,{proposals:newtonProp,projectionIterations:1,epsilonMm:0.1,projectionToleranceMm:1e-5,maxStepMm:1});

      // B. Pure Jacobi flip backtrack (displacement 0.32 <= stepLimit 0.36, x=2.07 flips triangle across x=2) & 1-attempt rollback.
      const flipStart=new Float32Array([0,0,0, 2,0,0, 2,2,0, 0,2,0, 1.75,1,0]);
      const flipProp=new Float32Array(flipStart);flipProp[12]=2.07;
      const backtracked=await frameEngine.unite.relaxMeshGPU({positions:flipStart,indices:patchI,vertexLocks:new Uint8Array([1,1,1,1,0])},
        planeZField,{proposals:flipProp,projectionIterations:1,epsilonMm:0.2,maxBacktracks:6,maxStepMm:4,minAreaRatio:0.05});
      const rolledBack=await frameEngine.unite.relaxMeshGPU({positions:flipStart,indices:patchI,vertexLocks:new Uint8Array([1,1,1,1,0])},
        planeZField,{proposals:flipProp,projectionIterations:1,epsilonMm:0.2,maxBacktracks:1,maxStepMm:4,minAreaRatio:0.05});

      // C. Opposite thin-wall normal guard: center on +0.1 wall pushed to -0.15 across z=0.
      const wallP=new Float32Array([0,0,0.1, 2,0,0.1, 2,2,0.1, 0,2,0.1, 1,1,0.1]);
      const wallProp=new Float32Array(wallP);wallProp[14]=-0.15;
      const thinWall=await frameEngine.unite.relaxMeshGPU({positions:wallP,indices:patchI,vertexLocks:new Uint8Array([1,1,1,1,0])},
        slabZField,{proposals:wallProp,projectionIterations:2,epsilonMm:0.05,maxBacktracks:2,maxStepMm:2,retainFailedProposals:false});

      // D. Corner/crease freezing + retainFailedProposals with mixed valid/invalid vertex.
      const mixP=new Float32Array([0,0,0, 2,0,0, 2,2,0, 0,2,0, 0.7,1,0, 1.3,1,0]);
      const mixI=new Uint32Array([0,1,5, 0,5,4, 0,4,3, 3,4,2, 4,5,2, 1,2,5]);
      const mixCls=new Uint8Array([0,1,0,1,2,2]);
      const mixProp=new Float32Array(mixP);mixProp[12]=0.9;mixProp[15]=1.1;mixProp[17]=-0.5;
      const mixed=await frameEngine.unite.relaxMeshGPU({positions:mixP,indices:mixI,vertexClass:mixCls},
        absZField,{proposals:mixProp,projectionIterations:1,epsilonMm:0.05,maxBacktracks:2,maxStepMm:2,retainFailedProposals:true});

      // E. Sphere relaxation with tangential jitter -> accepted, watertight, low distance via real sparse SDF.
      const sv=[0,0,-1, 1,0,0, 0,1,0, -1,0,0, 0,-1,0, 0,0,1];
      let st=[0,2,1,0,3,2,0,4,3,0,1,4,5,1,2,5,2,3,5,3,4,5,4,1];
      for(let s=0;s<3;s++){
        const mc=new Map(),nxt=[];
        const mid=(a,b)=>{const k=a<b?a+':'+b:b+':'+a;if(mc.has(k))return mc.get(k);const x=sv[3*a]+sv[3*b],y=sv[3*a+1]+sv[3*b+1],z=sv[3*a+2]+sv[3*b+2],l=Math.hypot(x,y,z),id=sv.length/3;sv.push(x/l,y/l,z/l);mc.set(k,id);return id;};
        for(let i=0;i<st.length;i+=3){const a=st[i],b=st[i+1],c=st[i+2],ab=mid(a,b),bc=mid(b,c),ca=mid(c,a);nxt.push(a,ab,ca,ab,b,bc,ca,bc,c,ab,bc,ca);}
        st=nxt;
      }
      const sp=new Float32Array(sv.length);
      for(let i=0;i<sv.length;i+=3){
        const j=0.05*Math.sin(i*1.7),nx=sv[i]+j,ny=sv[i+1]-j,nz=sv[i+2],l=Math.hypot(nx,ny,nz);
        sp[i]=10*nx/l;sp[i+1]=10*ny/l;sp[i+2]=10*nz/l;
      }
      const sphereField=packSparseField([-13.5,-13.5,-13.5],0.5,[54,54,54],(x,y,z)=>Math.hypot(x,y,z)-10);
      const sphereRelax=await frameEngine.unite.relaxMeshGPU({positions:sp,indices:new Uint32Array(st)},
        sphereField,{iterations:3,damping:0.35,epsilonMm:0.25,maxBacktracks:6});

      return {
        newtonZ:newton.positions[14],newtonStats:newton.stats,
        btStats:backtracked.stats,rbStats:rolledBack.stats,rbSame:rolledBack.positions[12]===flipStart[12],
        thinStats:thinWall.stats,
        mixStats:mixed.stats,mixP12:mixed.positions[12],mixP15:mixed.positions[15],mixCornerMoved:mixed.positions[0]!==mixP[0]||mixed.positions[3]!==mixP[3],
        sphereStats:sphereRelax.stats
      };
    });
    timings.push({name:'GPU SDF relaxation kernel suite',ms:performance.now()-relaxStart});
    check('Raw-gradient Newton projects onto z=0 in 1 step',relaxRes.newtonStats.acceptedIterations===1&&Math.abs(relaxRes.newtonZ)<1e-5,relaxRes);
    check('Jacobi flip triggers half-step backtrack and accepts',relaxRes.btStats.acceptedIterations===1&&relaxRes.btStats.attempts===2&&relaxRes.btStats.failureCounts[3]>=1,relaxRes.btStats);
    check('1-attempt exhaustion rolls back to exact input and re-measures retained mesh',relaxRes.rbStats.acceptedIterations===0&&relaxRes.rbStats.rolledBackIterations===1&&relaxRes.rbSame&&relaxRes.rbStats.finalSampleValidationPassed,relaxRes.rbStats);
    check('Thin-wall opposite normal guard rejects cross-sheet snap',relaxRes.thinStats.acceptedIterations===0&&relaxRes.thinStats.rolledBackIterations===1,relaxRes.thinStats);
    check('Corners/creases freeze and retainFailedProposals keeps valid neighbor move',relaxRes.mixStats.frozenCorners===2&&relaxRes.mixStats.frozenCreases===2&&relaxRes.mixStats.retainedProjectionAttempts>=1&&!relaxRes.mixCornerMoved&&relaxRes.mixP12>0.7&&relaxRes.mixP15===Math.fround(1.3),relaxRes);
    check('Smooth sphere relaxes cleanly on GPU within epsilonMm',relaxRes.sphereStats.acceptedIterations===3&&relaxRes.sphereStats.finalSampleValidationPassed&&!relaxRes.sphereStats.certifiedHausdorff,relaxRes.sphereStats);

    // 3. End-to-end Browser Frame Unite checks across rotated, offset, smooth-relaxed & thin/cavity/island scenes.
    await call('scene.new');
    const c1=await call('mesh.create',rotatedBox([-5,-5,-5],[5,5,5],0.47,0.33,0.19,0,0,0));
    const c2=await call('mesh.create',rotatedBox([-5,-5,-5],[5,5,5],-0.29,0.52,-0.11,4.5,1.2,-0.8));
    const t0=performance.now();
    const uCubes=await call('scene.create',{type:'unite',inputs:[c1.hash,c2.hash],params:{resolution:64,smoothing:0,optimize:0,fast:true}});
    timings.push({name:'Rotated intersecting cubes Unite (res 64, Hermite MDC)',ms:performance.now()-t0});
    assert.ifError(uCubes.buildError);
    const cubesMesh=await page.evaluate(async id=>({v:Array.from((await frameEngine.readGeometry(id)).vertices),i:Array.from((await frameEngine.readGeometry(id)).indices)}),uCubes.hash);
    const cubesAudit=manifoldAudit(cubesMesh.v,cubesMesh.i,[[0,0,0],[4.5,1.2,-0.8],[2.25,0.6,-0.4],[25,0,0]]);
    check('Rotated intersecting cubes use Hermite GPU QEF and are watertight',
      uCubes.evaluation.report.extraction==='hermite-mdc-gpu-qef'&&uCubes.evaluation.report.hermiteDirectHits>0&&cubesAudit.manifold,
      {report:uCubes.evaluation.report,audit:cubesAudit});
    assert.deepEqual(cubesAudit.inside,[true,true,true,false]);

    await call('scene.new');
    const cyl=await call('mesh.create',rotatedCylinder(6,14,24,0.38,-0.27,500,-300,200));
    const offsetBox=await call('mesh.create',rotatedBox([-4,-4,-4],[10,4,10],0.2,-0.15,0.4,500,-300,200));
    const uOffset=await call('scene.create',{type:'unite',inputs:[cyl.hash,offsetBox.hash],params:{resolution:64,smoothing:0,optimize:50,fast:true}});
    assert.ifError(uOffset.buildError);
    const offMesh=await page.evaluate(async id=>({v:Array.from((await frameEngine.readGeometry(id)).vertices),i:Array.from((await frameEngine.readGeometry(id)).indices)}),uOffset.hash);
    const offAudit=manifoldAudit(offMesh.v,offMesh.i,[[500,-300,202],[505,-298,203],[530,-300,200]]);
    check('Large-offset (500,-300,200) rotated cylinder + box stays accurate and manifold',
      uOffset.evaluation.report.extraction==='hermite-mdc-gpu-qef'&&offAudit.manifold&&offAudit.volume>1500,
      {report:uOffset.evaluation.report,audit:offAudit});
    assert.deepEqual(offAudit.inside,[true,true,false]);

    await call('scene.new');
    const sp=await call('mesh.create',sphereMesh(8,2,0,0,0));
    const sp2=await call('mesh.create',sphereMesh(7,2,8.5,0,0));
    const uSmooth=await call('scene.create',{type:'unite',inputs:[sp.hash,sp2.hash],params:{resolution:48,smoothing:1.5,optimize:25,fast:false}});
    assert.ifError(uSmooth.buildError);
    const smMesh=await page.evaluate(async id=>({v:Array.from((await frameEngine.readGeometry(id)).vertices),i:Array.from((await frameEngine.readGeometry(id)).indices)}),uSmooth.hash);
    const smAudit=manifoldAudit(smMesh.v,smMesh.i,[[0,0,0],[8.5,0,0],[4.5,0,0],[30,0,0]]);
    check('Smooth rounded union executes GPU relaxation in Quality mode cleanly',
      uSmooth.evaluation.report.relax?.backend==='WebGPU'&&uSmooth.evaluation.report.relax.acceptedIterations>=1&&uSmooth.evaluation.report.relax.finalSampleValidationPassed&&smAudit.manifold,
      {report:uSmooth.evaluation.report,audit:smAudit});
    assert.deepEqual(smAudit.inside,[true,true,true,false]);

    await call('scene.new');
    const outer=await call('mesh.create',rotatedBox([0,0,0],[20,16,10],0,0,0));
    const cavity=await call('mesh.create',rotatedBox([4,4,2],[12,12,8],0,0,0));
    const island=await call('mesh.create',rotatedBox([6,6,3.5],[10,10,6.5],0,0,0));
    const slit=await call('mesh.create',rotatedBox([14,6,2],[19,6.9,8],0,0,0));
    const wall=await call('mesh.create',rotatedBox([0,17.2,0],[20,18.1,10],0,0,0));
    const complex=await call('scene.create',{type:'unite',inputs:[outer.hash,cavity.hash,island.hash,slit.hash,wall.hash],params:{resolution:96,smoothing:0,optimize:0,fast:true}});
    assert.ifError(complex.buildError);
    const complexProbes=[[2,2,5],[5,5,5],[8,8,5],[16.5,6.45,5],[10,17.65,5],[10,16.6,5]];
    const cmpMesh=await page.evaluate(async id=>({v:Array.from((await frameEngine.readGeometry(id)).vertices),i:Array.from((await frameEngine.readGeometry(id)).indices)}),complex.hash);
    const cmpAudit=manifoldAudit(cmpMesh.v,cmpMesh.i,complexProbes);
    check('Cavity, island, thin wall and slit preserved cleanly',cmpAudit.manifold,[cmpAudit,complex.evaluation.report]);
    assert.deepEqual(cmpAudit.inside,[true,false,true,false,true,false]);
    const complexSmooth=await call('scene.update',{id:complex.hash,params:{smoothing:0.5,fast:false}});
    assert.ifError(complexSmooth.buildError);
    const inspected=(await call('scene.inspect')).objects.find(o=>o.hash===complex.hash);
    const cmsMesh=await page.evaluate(async id=>({v:Array.from((await frameEngine.readGeometry(id)).vertices),i:Array.from((await frameEngine.readGeometry(id)).indices)}),complex.hash);
    const cmsAudit=manifoldAudit(cmsMesh.v,cmsMesh.i,complexProbes);
    check('Complex scene Quality smooth remains watertight with report metadata',cmsAudit.manifold&&!!inspected.evaluation?.report?.backend,[cmsAudit,inspected.evaluation?.report]);
    assert.deepEqual(cmsAudit.inside,[true,false,true,false,true,false]);

    const auditId=id=>page.evaluate(async id=>{
      const {vertices:v,indices}=await frameEngine.readGeometry(id),nv=v.length/3,invalid=0xffffffff;
      const slots=new Uint32Array(2**Math.ceil(Math.log2(Math.max(4,indices.length)))),mate=new Uint32Array(indices.length),next=c=>c%3===2?c-2:c+1;
      let sixVol=0,minArea2=Infinity;
      for(let i=0;i<indices.length;i+=3){
        for(let j=0;j<3;j++){
          const c=i+j,a=indices[c],b=indices[next(c)],lo=Math.min(a,b),hi=Math.max(a,b);
          let h=Math.imul(lo+1,0x9e3779b1)^Math.imul(hi+1,0x85ebca6b);h=Math.imul(h^(h>>>16),0x7feb352d);
          let k=(h^(h>>>15))&(slots.length-1);
          while(slots[k]){const p=slots[k]-1,x=indices[p],y=indices[next(p)];if(Math.min(x,y)===lo&&Math.max(x,y)===hi){if(mate[p]||x===a)mate[p]=invalid;else{mate[p]=c+1;mate[c]=p+1;}break;}k=(k+1)&(slots.length-1);}
          if(!slots[k])slots[k]=c+1;
        }
        const a=indices[i]*3,b=indices[i+1]*3,c=indices[i+2]*3;
        const ux=v[b]-v[a],uy=v[b+1]-v[a+1],uz=v[b+2]-v[a+2],vx=v[c]-v[a],vy=v[c+1]-v[a+1],vz=v[c+2]-v[a+2];
        const nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx;
        minArea2=Math.min(minArea2,nx*nx+ny*ny+nz*nz);
        sixVol+=(v[a]-v[0])*nx+(v[a+1]-v[1])*ny+(v[a+2]-v[2])*nz;
      }
      let badEdges=0,badVertexLinks=0;
      for(const e of slots)if(e&&(!mate[e-1]||mate[e-1]===invalid))badEdges++;
      if(!badEdges){const seen=new Uint8Array(indices.length),fan=new Uint8Array(nv);for(let i=0;i<indices.length;i++)if(!seen[i]){const vv=indices[i];if(fan[vv])badVertexLinks++;fan[vv]=1;let c=i;do{seen[c]=1;c=next(mate[c]-1);}while(!seen[c]);}}
      let lx=1e30,hx=-1e30,ly=1e30,hy=-1e30,lz=1e30,hz=-1e30;
      for(let i=0;i<v.length;i+=3){const x=v[i],y=v[i+1],z=v[i+2];if(x<lx)lx=x;if(x>hx)hx=x;if(y<ly)ly=y;if(y>hy)hy=y;if(z<lz)lz=z;if(z>hz)hz=z;}
      return {badEdges,badVertexLinks,minArea2,volume:sixVol/6,faces:indices.length/3,size:[hx-lx,hy-ly,hz-lz],manifold:badEdges===0&&badVertexLinks===0&&minArea2>0&&sixVol>0};
    },id);

    // 4. Stock Car under Unite (res 512): Hermite MDC + uniform clean reduction + Quality rounding relaxation.
    await call('scene.new');
    const car=await call('scene.create',{type:'car'});
    const tCar0=performance.now();
    const uCar0=await call('scene.create',{type:'unite',inputs:[car.hash],params:{resolution:512,smoothing:0,optimize:0,fast:true}});
    timings.push({name:'Stock Car Unite (res 512, s=0, Hermite MDC)',ms:performance.now()-tCar0});
    assert.ifError(uCar0.buildError);
    const car0Audit=await auditId(uCar0.hash);
    check('Stock Car res 512 s=0 uses Hermite GPU QEF cleanly without dense fallback',
      uCar0.evaluation.report.extraction==='hermite-mdc-gpu-qef'&&car0Audit.manifold&&uCar0.evaluation.report.triangles<400000&&uCar0.evaluation.report.mdc?.octreeMerges>50000&&car0Audit.size[0]<=4196&&car0Audit.size[1]<=1522,
      {report:uCar0.evaluation.report,audit:car0Audit});

    const tCarQ=performance.now();
    const uCarQual=await call('scene.update',{id:uCar0.hash,params:{smoothing:50,optimize:50,fast:false}});
    timings.push({name:'Stock Car Unite (res 512, s=50, opt=50, Quality)',ms:performance.now()-tCarQ});
    assert.ifError(uCarQual.buildError);
    const carQAudit=await auditId(uCarQual.hash);
    check('Stock Car res 512 Quality rounding accepts GPU relaxation cleanly',
      carQAudit.manifold&&uCarQual.evaluation.report.relax?.acceptedIterations>=1&&uCarQual.evaluation.report.relax?.finalSampleValidationPassed,
      {report:uCarQual.evaluation.report,audit:carQAudit});

    // 5. Stock Sphere under Unite (res 512, s=5, Fast & Quality+Optimize).
    await call('scene.new');
    const stockSp=await call('scene.create',{type:'sphere'});
    const tSp0=performance.now();
    const uSp5=await call('scene.create',{type:'unite',inputs:[stockSp.hash],params:{resolution:512,smoothing:5,optimize:0,fast:true}});
    timings.push({name:'Stock Sphere Unite (res 512, s=5, Fast)',ms:performance.now()-tSp0});
    assert.ifError(uSp5.buildError);
    const sp5Audit=await auditId(uSp5.hash);
    check('Stock Sphere res 512 s=5 Fast completes under 4s and is watertight',
      uSp5.evaluation.report.buildMs<4000&&sp5Audit.manifold,
      {report:uSp5.evaluation.report,audit:sp5Audit});

    const tSpQ=performance.now();
    const uSpQ=await call('scene.update',{id:uSp5.hash,params:{optimize:50,fast:false}});
    timings.push({name:'Stock Sphere Unite (res 512, s=5, opt=50, Quality)',ms:performance.now()-tSpQ});
    assert.ifError(uSpQ.buildError);
    const spQAudit=await auditId(uSpQ.hash);
    check('Stock Sphere res 512 s=5 opt=50 Quality optimizes cleanly and accepts GPU relax',
      uSpQ.evaluation.report.triangles<120000&&spQAudit.manifold&&uSpQ.evaluation.report.relax?.acceptedIterations>=1&&uSpQ.evaluation.report.relax?.finalSampleValidationPassed,
      {report:uSpQ.evaluation.report,audit:spQAudit});

    const gpuErrors=await page.evaluate(()=>__qGpuErrs);
    check('Zero GPU uncaptured errors and zero page errors',gpuErrors.length===0&&errors.length===0,{gpuErrors,errors});
    return {pass:true,checks,timings};
  }finally{page.off('pageerror',onErr);}
}
  return {uniteQualityGpuChecks};
})();
export {uniteQualityGpuChecks};

// --- removed-volume.mjs ---
const {removedVolumeSourceChecks, removedVolumeChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function removedVolumeSourceChecks(){
 const checks=[],check=(name,pass)=>{checks.push({name,pass:!!pass});if(!pass)throw Error(name);};
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),worker=await readFile(new URL('../frame-sw.js',import.meta.url),'utf8'),printer=pluginEnabled('3d-printer')?await readFile(new URL('../plugins/3d-printer/plugin.js',import.meta.url),'utf8'):null;
 check('Legacy direct polygon union engine and normalized-volume loader are absent',!(/\buniteMeshes\b|prepareVolume|frame-volume|volumeBakeShader|volumeQueryShader|volumeJob|volumeBinary/i.test(html)));
 if(printer!==null)check('Printer owns only its direct LDI path',!(/prepareVolume|prepare-volume|normalizedVolume|volumeStatus|acquireVolume|disposeVolume/.test(printer)));
 check('Offline core no longer requests the removed WASM asset',!worker.includes('kernels/'));
 for(const path of ['tests/unite-fixtures.mjs','tests/unite-run.mjs','tools/build-volume.ps1','kernels/volume-0e3a6b442b66860e3000.wasm']){let exists=true;try{await access(new URL('../'+path,import.meta.url));}catch{exists=false;}check('Removed dependency is absent: '+path,!exists);}
 return {pass:true,checks};
}
async function removedVolumeChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const measure=async(name,limit,fn)=>{const at=performance.now(),result=await fn(),ms=performance.now()-at;timings.push({name,ms,limit});check(name+' complete-operation latency',ms<limit,{ms,limit});return result;};
 const rejects=async(name,fn)=>{let error;try{await fn();}catch(e){error={code:e.code,message:e.message};}check(name,!!error,error);};
 try{
  const source=await removedVolumeSourceChecks();checks.push(...source.checks);
  await call('scene.new');const mesh=await call('mesh.create',{name:'Existing polygon output',...box(40,20,40)}),appearance=await call('material.create',{name:'Existing material',params:{h:20,s:70,l:50}});await call('material.assign',{id:mesh.hash,material:appearance.uid});
  const original=await call('diagnostics.mesh',{id:mesh.hash,geometry:true}),materials=await call('diagnostics.appearance',{id:mesh.hash});
  check('Removed tool is absent from discovery',!(await page.evaluate(()=>frameAI.listTools())).some(t=>t.name==='geometry.unite'));
  check('Removed engine and loader are absent',await page.evaluate(()=>typeof frameEngine.uniteMeshes==='undefined'&&typeof frameEngine.prepareVolume==='undefined'&&!document.querySelector('#frame-volume-module,#frame-volume-kernel')));
  await call('scene.select',{ids:[mesh.hash],mode:'object'});await page.locator('#row-'+mesh.id+' .ob-name').click({button:'right'});check('Object menu remains usable without Unite',await page.getByRole('menuitem').count()>0&&await page.getByRole('menuitem',{name:'Unite',exact:true}).count()===0);await page.keyboard.press('Escape');
  for(const mode of ['vertex','edge','polygon']){await call('scene.select',{ids:[mesh.hash],mode});await page.locator('#frame-engine-canvas').click({button:'right',position:{x:220,y:200}});check(mode+' menu retains native editing without Unite',await page.getByRole('menuitem',{name:'Line Cut',exact:true}).isVisible()&&await page.getByRole('menuitem',{name:'Unite',exact:true}).count()===0);await page.keyboard.press('Escape');}
  const before=JSON.stringify((await call('scene.inspect')).objects);await rejects('Removed geometry call rejects',()=>call('geometry.unite',{ids:[mesh.hash]}));check('Removed geometry call leaves scene unchanged',JSON.stringify((await call('scene.inspect')).objects)===before);
  const saved=await call('scene.export',{includeData:true});await measure('Existing polygon HASH round trip',2500,()=>call('scene.open',{name:'existing-polygon.hash',base64:saved.base64}));
  const restored=await call('diagnostics.mesh',{id:mesh.hash,geometry:true});check('Existing polygon geometry survives unchanged',original.positionsSHA256===restored.positionsSHA256&&original.indicesSHA256===restored.indicesSHA256);check('Existing polygon material survives unchanged',JSON.stringify(materials)===JSON.stringify(await call('diagnostics.appearance',{id:mesh.hash})));
  if(pluginEnabled('3d-printer')){
  const waitForSlice=async(call,id,limit=15000)=>{const t=performance.now();let s;do{s=await call('plugins.command',{id,operation:'status'});if(s.state!=='running')return s;await new Promise(r=>setTimeout(r,5));}while(performance.now()-t<limit);throw Error('LDI timed out: '+JSON.stringify(s));};
  const printer=await call('plugins.create',{plugin:'3d-printer'});await call('scene.update',{id:printer.hash,params:{'Line width':2,'Layer height':2,'Initial layer height':2}});const command=(operation,args={})=>call('plugins.command',{id:printer.hash,operation,args});
  const operations=(await call('plugins.describe',{plugin:'3d-printer'})).operations,slice=operations.find(o=>o.id==='slice');check('Printer discovers only direct Slice',!operations.some(o=>o.id==='prepare-volume')&&slice.inputSchema.additionalProperties===false&&Object.keys(slice.inputSchema.properties).length===0);
  const printerBefore=JSON.stringify((await call('scene.inspect')).objects);await rejects('Removed Printer operation rejects',()=>command('prepare-volume'));await rejects('Removed normalized Slice option rejects',()=>command('slice',{prepareVolume:true}));await rejects('Removed filling rule rejects',()=>command('slice',{fillRule:'union'}));check('Removed Printer arguments publish no job or scene mutation',(await command('status')).state==='idle'&&JSON.stringify((await call('scene.inspect')).objects)===printerBefore);
  const result=await measure('Direct Printer LDI Slice',3000,async()=>{await command('slice');return waitForSlice(call,printer.hash);});check('Direct Slice retains native LDI diagnostics',result.state==='complete'&&result.result.representation==='orthogonal-ldi'&&result.result.metadataReadBytes===56&&result.result.intervals>0&&!('preparation'in result)&&!('preparation'in result.result),result);
  const raw=await call('diagnostics.mesh',{id:mesh.hash,geometry:true});check('Direct Slice never rewrites source polygons',original.positionsSHA256===raw.positionsSHA256&&original.indicesSHA256===raw.indicesSHA256);
  }
  await call('scene.new');return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack||error.message};}
}
  return {removedVolumeSourceChecks, removedVolumeChecks};
})();
export {removedVolumeSourceChecks, removedVolumeChecks};

async function distantUniteChecks(page){
  const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const cube=(half)=>({
    vertices:[-1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1].map(v=>v*half),
    indices:[0,2,1,0,3,2,4,5,6,4,6,7,1,2,6,1,6,5,0,4,7,0,7,3,3,7,6,3,6,2,0,1,5,0,5,4],
  });
  const tr=(x,y,z)=>[1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1];
  const inspect=async()=> (await call('scene.inspect')).objects;
  const checkBounds=(diag,center,side,originVol,originTris,label)=>{
    check(label+' finite & valid',diag.finite&&diag.indicesValid&&diag.triangles===originTris,{tris:diag.triangles,originTris});
    for(let k=0;k<3;k++){
      const span=diag.bounds.max[k]-diag.bounds.min[k];
      const mid=(diag.bounds.min[k]+diag.bounds.max[k])*0.5;
      check(`${label} axis ${k} span`,Math.abs(span-side)<0.05,{span,side,bounds:diag.bounds});
      check(`${label} axis ${k} center`,Math.abs(mid-center[k])<1e-2,{mid,want:center[k],bounds:diag.bounds});
    }
    check(label+' volume',Math.abs(diag.signedVolume-originVol)<=0.02*Math.abs(originVol),{vol:diag.signedVolume,originVol});
  };
  const checkNormals=async(id,label)=>{
    const n=await call('diagnostics.normals',{id,corners:[0,1,2,3,4,5]});
    check(label+' normals finite unit',n.invalidAliases===0&&n.logicalVertexMismatches===0&&n.samples.every(s=>s.normal.every(Number.isFinite)&&Math.abs(Math.hypot(...s.normal)-1)<1e-2),n);
  };
  for(const side of [0.4,2.0]){
    await call('scene.new');
    const D=(await call('mesh.create',{name:'D',...cube(side*0.5)})).hash;
    const U=(await call('scene.create',{type:'unite',inputs:[D],params:{resolution:32,smoothing:0,optimize:0,fast:true}})).hash;
    const oObj=(await inspect()).find(o=>o.hash===U);
    const oDiag=await call('diagnostics.mesh',{id:U,geometry:true});
    check(`origin ${side}mm built`,!oObj.buildError&&!oObj.evaluation?.empty&&oDiag.triangles>0,oObj);
    const cases=[
      {name:'owner+10kmX',move:'owner',pos:[1e7,0,0]},
      {name:'operand+10kmX',move:'operand',pos:[1e7,0,0]},
      {name:'operand-10kmX',move:'operand',pos:[-1e7,0,0]},
      {name:'operand+10kmY',move:'operand',pos:[0,1e7,0]},
    ];
    for(const tc of cases){
      await call('scene.new');
      const d=(await call('mesh.create',{name:'D',...cube(side*0.5)})).hash;
      const u=(await call('scene.create',{type:'unite',inputs:[d],params:{resolution:32,smoothing:0,optimize:0,fast:true}})).hash;
      await call('transform.setLiveBatch',{coordinates:'world',items:[{id:tc.move==='owner'?u:d,matrix:tr(...tc.pos)}]});
      const objs=await inspect(),uo=objs.find(o=>o.hash===u),dObj=objs.find(o=>o.hash===d);
      check(`${side}mm ${tc.name} authored frames intact`,
        uo.worldMatrix[12]===(tc.move==='owner'?tc.pos[0]:0)&&uo.worldMatrix[13]===(tc.move==='owner'?tc.pos[1]:0)&&
        dObj.worldMatrix[12]===tc.pos[0]&&dObj.worldMatrix[13]===tc.pos[1],{uo:uo.worldMatrix,dObj:dObj.worldMatrix});
      check(`${side}mm ${tc.name} no error`,!uo.buildError&&!uo.evaluation?.empty,uo.evaluation);
      const diag=await call('diagnostics.mesh',{id:u,geometry:true});
      checkBounds(diag,tc.pos,side,oDiag.signedVolume,oDiag.triangles,`${side}mm ${tc.name} immediate`);
      await checkNormals(u,`${side}mm ${tc.name}`);
      if(side===0.4&&tc.name==='operand+10kmX'){
        await call('scene.update',{id:u,params:{resolution:40}});
        await call('scene.update',{id:u,params:{resolution:32}});
        checkBounds(await call('diagnostics.mesh',{id:u,geometry:true}),tc.pos,side,oDiag.signedVolume,oDiag.triangles,'0.4mm rebuilt');
        const saved=await call('scene.export',{includeData:true});
        await call('scene.open',{name:'distant-unite.hash',base64:saved.base64});
        checkBounds(await call('diagnostics.mesh',{id:u,geometry:true}),tc.pos,side,oDiag.signedVolume,oDiag.triangles,'0.4mm reopened');
        // Sibling probe cube at 10,000,001 mm -> exact 0.6 mm gap
        const probe=(await call('mesh.create',{name:'Probe',...cube(0.2)})).hash;
        await call('transform.setLiveBatch',{coordinates:'world',items:[{id:probe,matrix:tr(10000001,0,0)}]});
        const gap=await call('measure.gap',{from:[u],to:[probe]});
        check('0.4mm measure.gap exact 0.6mm',gap.closest&&Math.abs(gap.closest.distance-0.6)<0.05,gap);
        await call('scene.delete',{ids:[probe]});
        // Instance referencing distant Unite (offset applied ONCE)
        const inst=(await call('scene.create',{type:'instance',params:{object:u}})).hash;
        await call('transform.setLiveBatch',{coordinates:'world',items:[{id:inst,matrix:tr(1e7,1000,0)}]});
        const instObj=(await inspect()).find(o=>o.hash===inst);
        check('0.4mm instance bounds offset applied once',instObj.bounds&&
          Math.abs((instObj.bounds.min[0]+instObj.bounds.max[0])*0.5-1e7)<1e-2&&
          Math.abs((instObj.bounds.min[1]+instObj.bounds.max[1])*0.5-1000)<1e-2&&
          Math.abs((instObj.bounds.max[0]-instObj.bounds.min[0])-0.4)<0.05,instObj.bounds);
        await call('scene.delete',{ids:[inst]});
        // GLB export round trip
        const glb=await call('scene.export',{format:'glb',includeData:true});
        await call('scene.open',{name:'distant-unite.glb',base64:glb.base64});
        const glbMesh=(await inspect()).find(o=>o.mesh);
        check('0.4mm GLB reopened mesh',!!glbMesh,glbMesh);
        checkBounds(await call('diagnostics.mesh',{id:glbMesh.hash,geometry:true}),tc.pos,side,oDiag.signedVolume,oDiag.triangles,'0.4mm GLB reopened');
        // Re-open HASH and verify Make Editable + Undo + Redo + HASH save/reopen of baked mesh
        await call('scene.open',{name:'distant-unite.hash',base64:saved.base64});
        const baked=await call('scene.convert',{id:u});
        check('0.4mm bake converted to mesh',baked.type==='mesh',baked);
        checkBounds(await call('diagnostics.mesh',{id:baked.hash,geometry:true}),tc.pos,side,oDiag.signedVolume,oDiag.triangles,'0.4mm baked');
        await call('edit.history',{action:'undo'});
        await page.evaluate(()=>FrameSpline.flush());
        checkBounds(await call('diagnostics.mesh',{id:u,geometry:true}),tc.pos,side,oDiag.signedVolume,oDiag.triangles,'0.4mm bake undo');
        await call('edit.history',{action:'redo'});
        await page.evaluate(()=>FrameSpline.flush());
        checkBounds(await call('diagnostics.mesh',{id:baked.hash,geometry:true}),tc.pos,side,oDiag.signedVolume,oDiag.triangles,'0.4mm bake redo');
        const bakedSaved=await call('scene.export',{includeData:true});
        await call('scene.open',{name:'distant-unite-baked.hash',base64:bakedSaved.base64});
        checkBounds(await call('diagnostics.mesh',{id:baked.hash,geometry:true}),tc.pos,side,oDiag.signedVolume,oDiag.triangles,'0.4mm baked reopened');
        // Symmetry of distant Unite (C3-DELTA 4b: mirror at -10km; conjugation cancels localOrigin cleanly)
        await call('scene.open',{name:'distant-unite.hash',base64:saved.base64});
        const sym=(await call('scene.create',{type:'symmetry',inputs:[u],params:{X:true}})).hash;
        await page.evaluate(()=>FrameSpline.flush());
        const symObj=(await inspect()).find(o=>o.hash===sym);
        check('0.4mm symmetry mirror spans -10km to +10km',symObj.bounds&&
          Math.abs(symObj.bounds.min[0]+10000000.2)<0.05&&
          Math.abs(symObj.bounds.max[0]-10000000.2)<0.05&&
          Math.abs(symObj.bounds.center[0])<1e-2&&
          Math.abs((symObj.bounds.max[1]-symObj.bounds.min[1])-0.4)<0.05,symObj.bounds);
        // scene.connect on converted distant Unite mesh + nearby cube (+10km + 1mm) -> 1.4mm span at +10km (C3-DELTA 4b)
        await call('scene.open',{name:'distant-unite.hash',base64:saved.base64});
        const bakedForConn=await call('scene.convert',{id:u});
        const cProbe=(await call('mesh.create',{name:'CProbe',...cube(0.2)})).hash;
        await call('transform.setLiveBatch',{coordinates:'world',items:[{id:cProbe,matrix:tr(10000001,0,0)}]});
        const connRes=await call('scene.connect',{ids:[bakedForConn.hash,cProbe]});
        const connHash=connRes.objects?.[0]?.hash;
        check('0.4mm scene.connect succeeded',!!connHash,connRes);
        const cDiag=await call('diagnostics.mesh',{id:connHash,geometry:true});
        check('0.4mm scene.connect preserves 1.4mm span at +10km',
          cDiag.bounds&&cDiag.bounds.min[0]>9999999.5&&cDiag.bounds.max[0]<10000001.5&&
          Math.abs((cDiag.bounds.max[0]-cDiag.bounds.min[0])-1.4)<0.1,cDiag.bounds);
        await call('edit.history',{action:'undo'});
        await page.evaluate(()=>FrameSpline.flush());
        checkBounds(await call('diagnostics.mesh',{id:bakedForConn.hash,geometry:true}),tc.pos,side,oDiag.signedVolume,oDiag.triangles,'0.4mm connect undo');
      }
    }
  }
  // Genuine empty sub-cell debris control (0.4 mm cubes 10 km apart -> both < 1 voxel at res=32)
  await call('scene.new');
  const e0=(await call('mesh.create',{name:'E0',...cube(0.2)})).hash;
  const e1=(await call('mesh.create',{name:'E1',...cube(0.2)})).hash;
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:e1,matrix:tr(1e7,0,0)}]});
  const eu=(await call('scene.create',{type:'unite',inputs:[e0,e1],params:{resolution:32,smoothing:0,optimize:0,fast:true}})).hash;
  const euObj=(await inspect()).find(o=>o.hash===eu);
  check('Genuine sub-cell debris stays empty cleanly',!euObj.buildError&&euObj.evaluation?.empty&&euObj.evaluation?.report?.triangles===0,euObj.evaluation);
  return {pass:true,checks,timings};
}

async function distantSplineGenChecks(page){
  const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const tr=(x,y,z)=>[1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1];
  const distX=1e7,side=0.4;
  // 1) Planar Extrude at origin with 0.4 mm Square child at X = +10 km
  await call('scene.new');
  const sqE=(await call('scene.create',{type:'square',params:{'side 1':side,'side 2':side}})).hash;
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:sqE,matrix:tr(distX,0,0)}]});
  const ext=(await call('scene.create',{type:'extrude',inputs:[sqE],params:{offset:side}})).hash;
  await page.evaluate(()=>FrameSpline.flush());
  const eMeshLo=await page.evaluate(h=>{const m=frameEngine.scene.meshes.find(x=>x.hashId===h&&!x.replicaMatrix);return m?.localOrigin||null;},ext);
  const eDiag=await call('diagnostics.mesh',{id:ext,geometry:true});
  check('distant planar Extrude has localOrigin near +10km',Array.isArray(eMeshLo)&&Math.abs(eMeshLo[0]-distX)<1,eMeshLo);
  check('distant planar Extrude spans 0.4mm on all 3 axes',
    eDiag.finite&&eDiag.triangles>=12&&
    Math.abs((eDiag.bounds.max[0]-eDiag.bounds.min[0])-side)<0.02&&
    Math.abs((eDiag.bounds.max[1]-eDiag.bounds.min[1])-side)<0.02&&
    Math.abs((eDiag.bounds.max[2]-eDiag.bounds.min[2])-side)<0.02&&
    Math.abs(eDiag.signedVolume-0.064)<0.005,eDiag);
  // 2) SplinePatch FastPatch at origin with 0.4 mm Square child at X = +10 km
  await call('scene.new');
  const sqP=(await call('scene.create',{type:'square',params:{'side 1':side,'side 2':side}})).hash;
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:sqP,matrix:tr(distX,0,0)}]});
  const pat=(await call('scene.create',{type:'spline_patch',inputs:[sqP]})).hash;
  await page.evaluate(()=>FrameSpline.flush());
  const pMeshLo=await page.evaluate(h=>{const m=frameEngine.scene.meshes.find(x=>x.hashId===h&&!x.replicaMatrix);return m?.localOrigin||null;},pat);
  const pDiag=await call('diagnostics.mesh',{id:pat,geometry:true});
  check('distant SplinePatch FastPatch has localOrigin near +10km',Array.isArray(pMeshLo)&&Math.abs(pMeshLo[0]-distX)<1,pMeshLo);
  check('distant SplinePatch FastPatch spans 0.4mm x 0.4mm with valid tris',
    pDiag.finite&&pDiag.triangles>=2&&
    Math.abs((pDiag.bounds.max[0]-pDiag.bounds.min[0])-side)<0.02&&
    Math.abs((pDiag.bounds.max[1]-pDiag.bounds.min[1])-side)<0.02,pDiag);
  return {pass:true,checks,timings};
}

export const booleanUniteBrowserStages = [
  {id: "engineering", run: engineeringChecks},
  {id: "booleanGpuGrid", run: booleanGpuGridChecks},
  {id: "booleanIsoparms", run: booleanIsoparmsChecks},
  {id: "booleanThreading", run: booleanThreadingChecks, isolated: true},
  {id: "booleanPatchFeedback", run: booleanPatchFeedbackChecks},
  {id: "uniteGenerator", run: uniteGeneratorChecks, isolated: true},
  {id: "distantUnite", run: distantUniteChecks, isolated: true},
  {id: "distantSplineGen", run: distantSplineGenChecks, isolated: true},
  {id: "uniteQualityGpu", run: uniteQualityGpuChecks},
  {id: "removedVolume", run: removedVolumeChecks},
];

export const booleanUniteBrowserChecks = (options = {}) => runBrowserSuite("boolean-unite-browser", booleanUniteBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("boolean-unite-browser", booleanUniteBrowserStages, {cli: true, reportFile: "boolean-unite-browser.json"}));
}
