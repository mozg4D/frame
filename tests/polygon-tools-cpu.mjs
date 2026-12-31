import {isMainModule, runCPUSuite, createCapturedConsole, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {extractScript} from "./source-extract.mjs";

// Polygon cut topology
export async function polygonCutTopologyChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
const {polygonKernel:cut}=await loadActualBrowserFrameWasmCore();
const vertices=[0,0,0,100,0,0,0,100,0,0,-100,0],indices=[0,1,2,1,0,3];
const screen=vertices.map((x,i)=>i%3===2?1:x);
// The shared edge is a UV seam. Each child must interpolate on its own side.
const uv=[0,0,1,0,0,1,11,0,10,0,10,-1];
for(const [name,line] of [
  ['two points on a shared edge',[[10,0],[60,0]]],
  ['reversed finite edge',[[60,0],[10,0]]],
  ['endpoint on a new triangulation spoke',[[25,25],[10,10]]],
  ['edge to interior',[[25,0],[5,28]]]
]){
  const r=cut({op:'lineCut',vertices,indices,screen,uv,line}),ids=line.map(([x,y])=>{
    const found=[];for(let i=0;i<r.vertices.length;i+=3)if(Math.hypot(r.vertices[i]-x,r.vertices[i+1]-y)<1e-5)found.push(i/3);
    assert.equal(found.length,1);return found[0];
  });
  const areas=[0,0];let incidence=0;
  for(let i=0;i<r.indices.length;i+=3){
    const source=r.sourceFaces[i/3],tri=Array.from(r.indices.slice(i,i+3)),p=tri.map(v=>r.vertices.slice(v*3,v*3+2));
    const area=((p[1][0]-p[0][0])*(p[2][1]-p[0][1])-(p[1][1]-p[0][1])*(p[2][0]-p[0][0]))/2;
    assert.ok(area>0);areas[source]+=area;if(ids.every(v=>tri.includes(v)))incidence++;
    for(let k=0;k<3;k++){
      assert.ok(Math.abs(r.uv[i*2+k*2]-(p[k][0]/100+(source?10:0)))<1e-5);
      assert.ok(Math.abs(r.uv[i*2+k*2+1]-p[k][1]/100)<1e-5);
    }
  }
  assert.equal(incidence,2);assert.deepEqual(areas,[5000,5000]);console.log('PASS '+name);
}

{
  const scope={op:'lineSamples',line:[[0,1],[50000,1]],rect:[0,0,50000,3],width:50000,height:3,
    faceBase:10,triangleCount:2,batch:511};
  let visited=0;
  const query=points=>{
    const ids=new Uint32Array(points.length/2);
    for(let i=0;i<ids.length;i++){
      const x=points[2*i];
      assert.equal(x,visited++ + .5);
      ids[i]=x<15000?10:x<20000?11:x<25000?12:x<30000?13:0;
    }
    return ids;
  };
  const runs=await cut({...scope,query});
  assert.equal(visited,50000);
  visited=0;
  assert.deepEqual(await cut({...scope,batch:65536,query}),runs);
  assert.equal(runs.byteLength,64);
  const view=new DataView(runs.buffer,runs.byteOffset,runs.byteLength);
  for(let i=0;i<2;i++){
    const off=32*i;
    assert.equal(view.getUint32(off,true),1);
    assert.equal(view.getUint32(off+4,true),i);
    assert.equal(view.getFloat64(off+8,true),(3+i)/10);
    assert.equal(view.getFloat64(off+16,true),(4+i)/10);
    assert.equal(view.getFloat64(off+24,true),1/50000);
  }
  const visible=points=>new Uint32Array(points.length/2).fill(11);
  const request={...scope,batch:1,width:100,height:100,rect:[0,0,100,100],query:visible};
  const clipped=await cut({...request,line:[[-50,1],[150,1],[150,2],[-50,2]]});
  assert.equal(clipped.byteLength,64);
  const range=new DataView(clipped.buffer,clipped.byteOffset,clipped.byteLength);
  assert.equal(range.getUint32(32,true),3);
  assert.equal(range.getFloat64(8,true),.25);
  assert.equal(range.getFloat64(16,true),.75);
  assert.equal(range.getFloat64(24,true),.005);
  assert.equal((await cut({...request,line:[[0,-1],[10,-1]],query:()=>assert.fail()})).length,0);
  const line=[[25,25],[10,10]],visibleLines=await cut({...request,line});
  const through=cut({op:'lineCut',vertices,indices,screen,uv,line});
  const only=cut({op:'lineCut',vertices,indices,screen,uv,line,visibleLines});
  for(const field of ['vertices','indices','uv','sourceFaces'])assert.deepEqual(only[field],through[field]);
  console.log('PASS full-density Line Cut, cross-batch visibility, clipping, IDs and exact endpoints');
}

for(const firstReversed of [false,true]){
  const indices=firstReversed?[1,0,3,0,1,2]:[0,1,2,1,0,3];
  const U=firstReversed?uv.slice(6).concat(uv.slice(0,6)):uv;
  const split=cut({op:'addPoint',vertices,indices,uv:U,edge:'0:1',t:.19});
  assert.deepEqual(Array.from(split.vertices.slice(-3)),[19,0,0]);
  for(let i=0;i<split.indices.length;i++)if(split.indices[i]===split.createdVertex){
    const source=split.sourceFaces[Math.floor(i/3)],offset=firstReversed===!!source?0:10;
    assert.ok(Math.abs(split.uv[i*2]-(offset+.19))<1e-6);assert.equal(split.uv[i*2+1],0);
  }
  console.log('PASS asymmetric Add Point, winding and UV seam '+firstReversed);
}
{
  // An unrelated pinched boundary must not disable a well-formed hole.
  const vertices=[-2,-2,0,2,-2,0,0,2,0,0,0,-3, 10,0,0,11,0,0,11,1,0,9,0,0,9,-1,0];
  const indices=[1,0,3,2,1,3,0,2,3,4,5,6,4,7,8];
  assert.equal(cut({op:'availability',vertices,indices}).closeHole,true);
  assert.deepEqual(cut({op:'boundary',vertices,indices,edge:'0:1'}).edges.sort(),['0:1','0:2','1:2']);
  const cap=cut({op:'closeHole',vertices,indices,edge:'0:1'});assert.deepEqual(Array.from(cap.indices.slice(-3)).sort(),[0,1,2]);
  assert.throws(()=>cut({op:'closeHole',vertices,indices,edge:'0:3'}),/closed boundary/);
  assert.throws(()=>cut({op:'closeHole',vertices,indices:[0,1,2]}),/already covered/);
  assert.deepEqual(cut({op:'boundary',vertices,indices:[0,1,2],edge:'0:1'}).edges,[]);
  console.log('PASS distinct closed holes, branched components and occupied boundaries');
}
{
  const vertices=[-10,0,0,0,0,0,1000,0,0,8,6,0],indices=[0,1,3,1,2,3];
  assert.deepEqual(cut({op:'loop',vertices,indices,edge:'0:1'}).edges,['0:1','1:2']);
  console.log('PASS unequal mesh edge lengths do not stop a straight loop');
}
for(const scale of [1e-11,1,1e10]){
  const vertices=[-1,-1,0,1,-1,0,1,1,0,-1,1,0,0,0,-1].map(v=>v*scale);
  const indices=[1,0,4,2,1,4,3,2,4,0,3,4],r=cut({op:'closeHole',vertices,indices});
  assert.equal(r.triangleCount,6);assert.equal(new Set(r.indices.slice(12)).size,4);
  console.log('PASS quadrilateral cap at scale '+scale);
}
    return finalizeCapturedScript("polygonCutTopology", _logs);
  })();
}

// Spline line cut
export async function splineLineCutCPUChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
    globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),K=Function('return ('+extractScript(html,'frame-spline-kernel')+')')()();
const cut=globalThis.frameWasm.splineLineCut;
const projection={frame:[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],cx:0,cy:0,pixels:1,ortho:true,near:.01,far:100};
const loop=(data,points)=>{const q=K.addSplineSequence(data,true),v=points.map(p=>K.addSplineVertex(data,p));return v.map((a,i)=>K.addSplineSegment(data,q,a,v[(i+1)%v.length]));};
const square=()=>{const d=K.createSplineData();loop(d,[[-50,-50,0],[50,-50,0],[50,50,0],[-50,50,0]]);return d;},cells=d=>K.buildSplineSurface.resolve(d).fills;
const checks=[],test=(name,fn)=>{fn();checks.push(name);console.log('PASS '+name);};
test('Finite straight cut splits one filled cell in two and preserves input',()=>{const d=square(),before=JSON.stringify(d),r=cut(d,{projection,line:[[0,-100],[0,100]]});assert.equal(r.vertices.length,2);assert.equal(r.segments.length,1);assert.equal(cells(r.data).length,2);assert.equal(JSON.stringify(d),before);assert.equal(K.validateSpline(r.data).ok,true);});
test('Repeated seam and missed finite cut are no-ops',()=>{const r=cut(square(),{projection,line:[[0,-100],[0,100]]});assert.equal(cut(r.data,{projection,line:[[0,-100],[0,100]]}).changed,false);assert.equal(cut(square(),{projection,line:[[0,-100],[0,-80]]}).changed,false);});
test('Polyline keeps its interior bend and divides the cell',()=>{const r=cut(square(),{projection,line:[[-100,0],[0,20],[100,0]]});assert.equal(r.segments.length,2);assert.equal(r.vertices.length,3);assert.equal(cells(r.data).length,2);assert.ok(Object.values(r.data.vertices).some(p=>Math.abs(p[0])<1e-9&&Math.abs(p[1]+20)<1e-9));});
test('Multiple intersections on a straight edge keep their exact positions',()=>{const r=cut(square(),{projection,line:[[-20,-80],[-20,80],[20,80],[20,-80]]});assert.equal(r.vertices.length,4);for(const id of r.vertices)assert.ok(Math.abs(Math.abs(r.data.vertices[id][0])-20)<1e-9);assert.equal(cells(r.data).length,3);});
test('Hole remains empty and gets no bridging segment',()=>{const d=square();loop(d,[[-15,-15,0],[15,-15,0],[15,15,0],[-15,15,0]]);const r=cut(d,{projection,line:[[0,-100],[0,100]]});assert.equal(r.vertices.length,4);assert.equal(r.segments.length,2);for(const id of r.segments){const e=r.data.segments[id],y=(r.data.vertices[e.a][1]+r.data.vertices[e.b][1])/2;assert.ok(Math.abs(y)>15);}assert.equal(cells(r.data).reduce((s,c)=>s+c.area,0),9100);});
test('Cubic split preserves every sampled point and inherited segment flags',()=>{const d=K.createSplineData(),q=K.addSplineSequence(d),a=K.addSplineVertex(d,[-60,-10,0]),b=K.addSplineVertex(d,[60,10,0]),edge=K.addSplineSegment(d,q,a,b,[35,60,0],[-35,-30,0]);d.segments[edge].boundary=true;const cp=K.segmentPoints(d,edge),plan=cut(d,{projection,line:[[0,-100],[0,100]],planOnly:true}),r=cut(d,{plan});assert.equal(r.vertices.length,1);const t=plan.hits[0].t,right=Object.keys(r.data.segments).find(id=>id!==edge);for(let i=0;i<=100;i++){const u=i/100,p=K.cubicPoint(cp,u),actual=K.cubicPoint(K.segmentPoints(r.data,u<=t?edge:right),u<=t?u/t:(u-t)/(1-t));assert.ok(p.every((v,k)=>Math.abs(v-actual[k])<1e-9));}assert.equal(r.data.segments[right].boundary,true);});
test('Explicit segment restriction subdivides only requested edge',()=>{const d=square(),edge=Object.keys(d.segments)[0],r=cut(d,{projection,line:[[0,-100],[0,100]],segments:[edge],cells:[]});assert.equal(r.vertices.length,1);assert.equal(r.segments.length,0);assert.equal(cells(r.data).length,1);});
test('Two existing corners connect directly and continued interior strokes reuse the bend',()=>{
  const d=square(),diag=cut(d,{projection,line:[[-50,-50],[50,50]]});
  assert.equal(diag.vertices.length,0);assert.equal(diag.segments.length,1);assert.equal(cells(diag.data).length,2);
  const first=cut(d,{projection,line:[[-50,6],[0,10]]}),second=cut(first.data,{projection,line:[[0,10],[50,17]]});
  const at=Object.entries(second.data.vertices).filter(([,p])=>Math.hypot(p[0],p[1]+10,p[2])<1e-7);
  assert.equal(at.length,1);assert.equal(Object.values(second.data.segments).filter(e=>[e.a,e.b].includes(at[0][0])).length,2);assert.equal(cells(second.data).length,2);
});
test('Interior endpoints on a spatial quad lie on its resolved surface',()=>{
  const d=K.createSplineData();loop(d,[[-1,-1,0],[1,-1,.4],[1,1,1],[-1,1,-.4]]);
  assert.equal(cells(d).length,1);assert.equal(cells(d)[0].planar,false);
  const r=cut(d,{projection,line:[[-.4,.2],[.4,-.2]]});
  assert.equal(r.vertices.length,2);assert.equal(r.segments.length,1);
  for(const [i,id] of r.vertices.entries()){const p=r.data.vertices[id];assert.ok(Math.abs(p[0]-(i?.4:-.4))<1e-5);assert.ok(Math.abs(p[1]-(i?.2:-.2))<1e-5);assert.ok(p[2]>=-.4&&p[2]<=1);}
});
test('Visibility filters prevent hidden edits and bridges',()=>{const d=square(),plan=cut(d,{projection,line:[[0,-100],[0,100]],planOnly:true}),r=cut(d,{plan,visible:plan.points.map(()=>0)});assert.equal(r.changed,false);assert.deepEqual(r.data,d);});
test('Perspective homogeneous projection cuts a depth-varying cubic',()=>{const d=K.createSplineData(),q=K.addSplineSequence(d),a=K.addSplineVertex(d,[-2,0,-2]),b=K.addSplineVertex(d,[2,0,1]);K.addSplineSegment(d,q,a,b,[1,1,1],[-1,-1,-1]);const r=cut(d,{projection:{...projection,ortho:false},line:[[0,-100],[0,100]]});assert.equal(r.vertices.length,1);assert.ok(Math.abs(r.data.vertices[r.vertices[0]][0])<1e-8);});
console.log(JSON.stringify({pass:true,checks:checks.length}));
    return finalizeCapturedScript("splineLineCutCPU", _logs);
  })();
}

export const polygonToolsCpuStages = [
  {id: "polygonCutTopology", run: polygonCutTopologyChecks},
  {id: "splineLineCutCPU", run: splineLineCutCPUChecks},
];

export const polygonToolsCpuChecks = (options = {}) => runCPUSuite("polygon-tools-cpu", polygonToolsCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("polygon-tools-cpu", polygonToolsCpuStages, {cli: true, reportFile: "polygon-tools-cpu.json"}));
}
