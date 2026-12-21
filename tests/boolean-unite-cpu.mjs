import {isMainModule, runCPUSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {fileURLToPath} from "node:url";
import {extractFunction} from "./source-extract.mjs";
import {loadFrameWasm} from "../native/wasm/frame_wasm_loader.mjs";

// --- unite-deviation.mjs ---
const {surfaceDeviation} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Compare the actual published surfaces. Samples are deterministic and stratified
// by triangle area. A query bin only indexes samples; distances are to triangles.
function surfaceDeviation({from,to,pitch,count=2048}){
  if(typeof from==='string')from=window.__uniteMeasurements[from];
  if(typeof to==='string')to=window.__uniteMeasurements[to];
  const p=from.vertices,t=from.indices,area=(i)=>{
    const a=3*t[i],b=3*t[i+1],c=3*t[i+2],x=p[b]-p[a],y=p[b+1]-p[a+1],z=p[b+2]-p[a+2];
    const X=p[c]-p[a],Y=p[c+1]-p[a+1],Z=p[c+2]-p[a+2];
    return Math.hypot(y*Z-z*Y,z*X-x*Z,x*Y-y*X);
  };
  let total=0;
  for(let i=0;i<t.length;i+=3)total+=area(i);
  let running=0,seed=0x84160db3;
  const random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)+.5)/4294967296;
  const samples=[];
  for(let i=0;i<t.length&&samples.length<count;i+=3){
    const size=area(i);running+=size;
    while(samples.length<count&&(samples.length+.5)*total/count<=running){
      const a=3*t[i],b=3*t[i+1],c=3*t[i+2],x=p[b]-p[a],y=p[b+1]-p[a+1],z=p[b+2]-p[a+2];
      const X=p[c]-p[a],Y=p[c+1]-p[a+1],Z=p[c+2]-p[a+2],u=Math.sqrt(random()),v=random()*u;
      samples.push({x:p[a]+(u-v)*x+v*X,y:p[a+1]+(u-v)*y+v*Y,z:p[a+2]+(u-v)*z+v*Z,
        nx:(y*Z-z*Y)/size,ny:(z*X-x*Z)/size,nz:(x*Y-y*X)/size,dist:Infinity,cos:0});
    }
  }
  const bounds=['x','y','z'].map(k=>Math.min(...samples.map(q=>q[k]))),v=to.vertices,f=to.indices;
  function search(missing,radius){
    const cells=new Map(),bin=12*pitch,r2=radius*radius,code=(x,y,z)=>(x+1024)+4096*((y+1024)+4096*(z+1024));
    const [ox,oy,oz]=bounds;
    for(const q of missing){
      const id=code(Math.floor((q.x-ox)/bin),Math.floor((q.y-oy)/bin),Math.floor((q.z-oz)/bin));
      let row=cells.get(id);if(!row)cells.set(id,row=[]);row.push(q);
    }
    for(let i=0;i<f.length;i+=3){
      const a=3*f[i],b=3*f[i+1],c=3*f[i+2];
      const ax=v[a],ay=v[a+1],az=v[a+2],bx=v[b],by=v[b+1],bz=v[b+2],cx=v[c],cy=v[c+1],cz=v[c+2];
      const x0=Math.min(ax,bx,cx)-radius,y0=Math.min(ay,by,cy)-radius,z0=Math.min(az,bz,cz)-radius;
      const x1=Math.max(ax,bx,cx)+radius,y1=Math.max(ay,by,cy)+radius,z1=Math.max(az,bz,cz)+radius;
      const I=Math.floor((x1-ox)/bin),J=Math.floor((y1-oy)/bin),K=Math.floor((z1-oz)/bin);
      const ux=bx-ax,uy=by-ay,uz=bz-az,vx=cx-ax,vy=cy-ay,vz=cz-az;
      const nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx,nn=nx*nx+ny*ny+nz*nz;if(!nn)continue;
      const uu=ux*ux+uy*uy+uz*uz,uv=ux*vx+uy*vy+uz*vz,vv=vx*vx+vy*vy+vz*vz;
      for(let k=Math.floor((z0-oz)/bin);k<=K;k++)for(let j=Math.floor((y0-oy)/bin);j<=J;j++)for(let h=Math.floor((x0-ox)/bin);h<=I;h++){
        const row=cells.get(code(h,j,k));if(!row)continue;
        for(const q of row){
          if(q.x<x0||q.y<y0||q.z<z0||q.x>x1||q.y>y1||q.z>z1)continue;
          const x=q.x-ax,y=q.y-ay,z=q.z-az,du=x*ux+y*uy+z*uz,dv=x*vx+y*vy+z*vz;
          const s=(vv*du-uv*dv)/nn,t=(uu*dv-uv*du)/nn,offset=x*nx+y*ny+z*nz;
          let d2=offset*offset/nn;
          if(d2>q.dist||d2>r2)continue;
          if(s<0||t<0||s+t>1){
            const edge=(px,py,pz,dx,dy,dz,l)=>{const r=Math.max(0,Math.min(1,(px*dx+py*dy+pz*dz)/l));
              return (px-r*dx)**2+(py-r*dy)**2+(pz-r*dz)**2;};
            d2=Math.min(edge(x,y,z,ux,uy,uz,uu),edge(x,y,z,vx,vy,vz,vv),
              edge(x-ux,y-uy,z-uz,vx-ux,vy-uy,vz-uz,(vx-ux)**2+(vy-uy)**2+(vz-uz)**2));
          }
          if(d2<=r2&&d2<q.dist){q.dist=d2;q.cos=(nx*q.nx+ny*q.ny+nz*q.nz)/Math.sqrt(nn);}
        }
      }
    }
  }
  let missing=samples;
  for(const scale of [1,3,10,32]){
    search(missing,scale*pitch);missing=missing.filter(q=>!Number.isFinite(q.dist));if(!missing.length)break;
  }
  if(missing.length)throw Error('Unresolved Unite distance samples: '+missing.length);
  const stats=values=>{values.sort((a,b)=>a-b);const at=f=>values[Math.floor((values.length-1)*f)];
    return {median:at(.5),p95:at(.95),p99:at(.99),max:values.at(-1)};};
  return {samples:samples.length,distanceMm:stats(samples.map(q=>Math.sqrt(q.dist))),
    normalDegrees:stats(samples.map(q=>Math.acos(Math.max(-1,Math.min(1,q.cos)))*180/Math.PI))};
}
  return {surfaceDeviation};
})();
export {surfaceDeviation};

// --- boolean-kernel.mjs ---
const {booleanKernelChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function booleanKernelChecks(){
  const wasm=await loadFrameWasm(await readFile(new URL('../wasm/frame-core.wasm',import.meta.url)));
  const checks=[];
  function check(name,run){run();checks.push({name,pass:true});}
  const pos=Float32Array.of(0,0,0,2,0,0,0,2,0,0,0,2);
  const faces=[0,2,1,0,1,3,1,2,3,2,0,3];
  const validate=(p,ix,closed=true)=>wasm.booleanFloatCheck(p,Uint32Array.from(ix),closed);

  check('Exact Float32 validation rejects invalid positions, triangles and edge winding',()=>{
    for(const point of [[-0,0,0],[NaN,0,0],[0,Infinity,0]])
      assert.equal(validate(Float32Array.of(...pos,...point),faces),null);
    for(const ix of [[0,1,1],[0,1,8],[0,1,2,0,2,1],[0,1,2,2,0,3]])
      assert.equal(validate(pos,ix,false),null);
    assert.equal(validate(Float32Array.of(0,0,0,1,1,1,2,2,2),[0,1,2],false),null);
    assert.equal(validate(Float32Array.of(...pos,0,3,4),[0,1,2,1,0,3,0,1,4],false),null);
    assert.equal(validate(pos,faces.slice(3)),null);
    assert.equal(validate(pos,faces.slice(3),false).boundaryEdges,3);
    assert.ok(validate(Float32Array.of(...pos,2**-149,0,0),faces).topologyValid);
  });

  check('Shared edges retain the first directed corner across multiple bitset words',()=>{
    const vertices=[],indices=[];
    for(let copy=0;copy<5;copy++){
      vertices.push(...pos.map((v,i)=>v+(i%3===0?copy*4:0)));
      indices.push(...faces.map(v=>v+copy*4));
    }
    const checked=validate(Float32Array.from(vertices),indices),seen=new Set();
    assert.ok(checked.topologyValid);
    for(let i=0;i<indices.length;i++){
      const a=indices[i],b=indices[i-i%3+(i+1)%3],edge=[Math.min(a,b),Math.max(a,b)].join(',');
      assert.equal((checked.repeatCorners[i>>>5]>>>(i&31))&1,Number(seen.has(edge)));
      seen.add(edge);
    }
    assert.equal(seen.size,30);
  });

  check('Repaired winding and nonmanifold input keep stable edge IDs and face neighbors',()=>{
    function verify(p,ix){
      const offset=31,base=wasm.booleanTopoCheck(p,Uint32Array.from(ix),offset,[]);
      const edges=new Map(),queries=[],expected=[];
      for(let i=0;i<base.triV.length;i++){
        const a=base.triV[i],b=base.triV[i-i%3+(i+1)%3],key=[Math.min(a,b),Math.max(a,b)].join(',');
        if(!edges.has(key))edges.set(key,{id:edges.size,incidents:[]});
        assert.equal(base.triE[i],edges.get(key).id);
        edges.get(key).incidents.push({a,b,face:Math.floor(i/3)});
      }
      for(const {incidents} of edges.values())for(const [j,{a,b,face}] of incidents.entries()){
        const neighbor=j<2?incidents[1-j]?.face:-1;
        queries.push([offset+b,offset+a,face]);
        expected.push(neighbor??-1);
      }
      const checked=wasm.booleanTopoCheck(p,Uint32Array.from(ix),offset,queries);
      for(let i=0;i<expected.length;i++)assert.equal(checked.answers[i],expected[i]);
      return checked.stats;
    }
    assert.ok(verify(pos,[0,1,2,...faces.slice(3)]).windingRepairs>0);
    assert.equal(verify(Float32Array.of(...pos,0,3,4),[...faces,0,1,4]).nonManifoldEdges,1);
  });

  check('A classification ray partitions only the branches it reaches',()=>{
    const rpos=[],ids=[];
    for(let i=0;i<192;i++){rpos.push(i,0,0,i+.5,1,0,i,0,1);ids.push(i*3,i*3+1,i*3+2);}
    const checked=wasm.booleanRayLeavesCheck(Float64Array.from(rpos),Uint32Array.from(ids),[
      [-1,-1,-1,-1,-1,-1],
      [.05,-1,.1,1e-8,1,1e-8]
    ]);
    assert.equal(checked.initialNodes,1);
    assert.equal(checked.results[0].leaves.length,0);
    assert.equal(checked.results[0].afterNodes,1);
    assert.ok(checked.results[1].leaves.length>0);
    assert.ok(checked.results[1].afterNodes>1&&checked.results[1].afterNodes<15);
  });

  check('Constrained flips preserve triangle order and reject crossing constraints',()=>{
    const points=[[0,0],[4,0],[4,3],[0,3],[2,0],[.8,1.6],[3.2,.7],[2.9,2.4],[1,2.6]].map(([x,y])=>({x,y}));
    const outer=[0,4,1,2,3],seg=[[5,2],[5,6],[5,7],[5,4],[6,1]];
    assert.deepEqual(wasm.booleanTriangulatePslg(points,outer,seg),{ok:true,tris:[[0,4,5],[1,2,6],[4,1,6],[5,8,3],[3,0,5],[2,3,8],[6,5,4],[5,6,7],[6,2,7],[5,7,2],[2,8,5]]});
    assert.equal(wasm.booleanTriangulatePslg(points.slice(0,4),[0,1,2,3],[[0,2],[1,3]]).ok,false);
  });
  return {pass:true,checks};
}
  return {booleanKernelChecks};
})();
export {booleanKernelChecks};

// --- boolean-material-groups.mjs ---
export async function booleanMaterialGroupsChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const boolMaterialsSrc=extractFunction(html,'installBooleanMaterials');
const mesh={hashId:'result'},copy={replicaSource:mesh},other={},sets=new Map(),released=[];
const env={scene:{meshes:[mesh,copy,other]},polygonResources:sets,renderer:{device:{queue:{
 writeBuffer(buffer,offset,words){assert.equal(offset,0);buffer.words=words.slice();}
}}},GPUBufferUsage:{STORAGE:1,COPY_SRC:2,COPY_DST:4},FrameHash:{newId:()=>String(++serial)},
 makeGPUBuffer:(_device,descriptor)=>({size:descriptor.size}),setPolygonRecord(mask,buffer,byteLength){sets.set(mask,{resource:buffer,byteLength});},
 releaseGPU:buffer=>released.push(buffer),appearanceRevision:0,refreshMaterialOwners:rows=>assert.deepEqual(rows,[mesh,copy]),draw(){}};
let serial=0;
const install=Function('env',`with(env){${boolMaterialsSrc};return installBooleanMaterials;}`)(env);
const registry=[null,...Array.from({length:173},(_,i)=>'material-'+i)];
for(const count of [0,1,31,32,33,11349,0]){
 const prior=[...sets.values()].map(s=>s.resource),before=released.length;
 const faces=Uint16Array.from({length:count},(_,i)=>i%9?(35+i*73)%182:0),result={faceMaterials:faces,report:{}};
 install({nativeHash:'result'},result,registry);
 assert.deepEqual(released.slice(before),prior);
 const tags=mesh.booleanMaterialTags,ids=[...new Set(faces)].filter(id=>registry[id]);
 assert.deepEqual(tags.map(t=>t.materialUID),ids.map(id=>registry[id]));
 for(const [i,id] of ids.entries()){
  const record=sets.get(tags[i].mask),expected=new Uint32Array(Math.ceil(count/32));
  for(const [f,value] of faces.entries())if(value===id)expected[f>>>5]|=1<<(f&31);
  assert.equal(record.generatedOwner,mesh);assert.equal(record.byteLength,Math.ceil(count/8));
  assert.deepEqual(record.resource.words,expected);
 }
 const histogram=registry.slice(1).map((uid,i)=>({uid,triangles:faces.reduce((n,x)=>n+(x===i+1),0)})).filter(m=>m.triangles);
 assert.deepEqual(result.report.materials,histogram);
}
console.log('Boolean material coverage, mask order, histogram and retirement match exhaustive face scans.');
    return finalizeCapturedScript("booleanMaterialGroups", _logs, _exitCode);
  })();
}

export const booleanUniteCpuStages = [
  {id: "booleanKernelCPU", run: booleanKernelChecks},
  {id: "booleanMaterialGroups", run: booleanMaterialGroupsChecks},
];

export const booleanUniteCpuChecks = (options = {}) => runCPUSuite("boolean-unite-cpu", booleanUniteCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("boolean-unite-cpu", booleanUniteCpuStages, {cli: true, reportFile: "boolean-unite-cpu.json"}));
}
