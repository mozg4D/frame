// Exercise the shipped gesture adapter and typed tangent transport without a GPU.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {readFile} from 'node:fs/promises';
import {extractBetween} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {loadFrameWasm} from '../native/wasm/frame_wasm_loader.mjs';

const html = await readFile(new URL('../index.html',import.meta.url),'utf8');
function editor(source, core, scale=1) {
  const code = extractBetween(source,'  function componentEdges(', '  function componentVertices(')
    + extractBetween(source,'  function editPlan(', '  function selectedControls(')
    + extractBetween(source,'  function tangentBase(', '  function weldSingle(');
  // Unit display scale here isolates transport from the screen-space drag delta.
  return Function('globalThis','preview','handleScale',code+'\nreturn {editPlan,applyTransform,moveSplineControls};')(
    {frameWasm:core},()=>{},scale);
}
function gesture(api,count=1,dense=true,keys=[]) {
  const data={vertices:{},segments:{},freeHandles:{}};
  for (let i=0;i<count;i++) {
    const v='v'+i;
    data.vertices[v]=[0,0,0];
    data.vertices['p'+i]=[1,0,0];
    data.vertices['q'+i]=[-1,0,0];
    data.segments['a'+i]={a:v,b:'p'+i,ha:[0,0,1],hb:[0,0,0]};
    data.segments['b'+i]={a:'q'+i,b:v,ha:[0,0,0],hb:[0,1,0]};
  }
  if (!keys.length) for (let i=0;i<(dense?count:1);i++) keys.push('h:a'+i+':ha');
  if (keys.includes('free:v0:in')) data.freeHandles.v0={in:[1,0,0],out:[0,-2,0]};
  const d=structuredClone(data), plan=api.editPlan(data,new Set(keys)), t={n:{splineData:d},data,plan};
  return {d,data,plan,t,move(x,y,z,independent=false) {
    t.independent=independent;
    api.applyTransform(t,[1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1]);
  }};
}
function close(a,b) {
  assert.equal(a.length,b.length);
  for(let i=0;i<a.length;i++) assert.ok(Math.abs(a[i]-b[i])<=1e-13*Math.max(1,Math.abs(b[i])),a+' vs '+b);
}
function controls(core) {
  const visits=[];
  const api=editor(html,{splineTransformControls:core.splineTransformControls,splineCarryHandles(data,base,pairs) {
    visits.push(pairs.length);
    core.splineCarryHandles(data,base,pairs);
  }});
  const t=gesture(api);
  t.data.freeHandles.v0={in:[3,0,0],out:[0,1e-10,0]};
  t.d.freeHandles=structuredClone(t.data.freeHandles);
  const original=structuredClone(t.data);
  t.move(0,0,-3);
  close(t.d.segments.b0.hb,[0,2,0]);
  close(t.d.freeHandles.v0.in,[-6,0,0]);
  close(t.d.freeHandles.v0.out,[0,2e-10,0]);
  assert.deepEqual([...t.plan.segments],['a0','b0']);
  t.move(1,0,-1,true);
  close(t.d.segments.b0.hb,[0,2,0]);
  assert.deepEqual(visits,[3]);
  t.move(0,3,-1);
  close(t.d.segments.b0.hb,[-6,0,0]);
  t.move(0,3,-1);
  close(t.d.segments.b0.hb,[-6,0,0]);
  assert.deepEqual(t.data,original);

  const f=gesture(api,1,true,['free:v0:in']);
  f.move(-1,2,0);
  close(f.d.freeHandles.v0.out,[4,0,0]);
  close(f.d.segments.a0.ha,[0,0,2]);
  close(f.d.segments.b0.hb,[-2,0,0]);
  const both=gesture(api,1,true,['h:a0:ha','h:b0:hb']);
  both.move(0,0,-1);
  close(both.d.segments.a0.ha,[0,0,0]);
  close(both.d.segments.b0.hb,[0,1,-1]);
  const mix=gesture(api,1,true,['h:a0:ha','free:v0:in']);
  mix.move(-1,2,0);
  close(mix.d.segments.a0.ha,[0,0,2]);
  close(mix.d.segments.b0.hb,[-2,0,0]);

  visits.length=0;
  for(const n of [1023,1024,1025,2051]){
    const many=gesture(api,n);
    many.move(0,0,-3);
    for(let i=0;i<n;i++)close(many.d.segments['b'+i].hb,[0,2,0]);
  }
  assert.deepEqual(visits,[1023,1024,1025,2051]);
  const sparse=gesture(api,2051,false);
  const untouched=sparse.d.segments.b2050.hb;
  sparse.move(0,0,-3);
  assert.equal(sparse.d.segments.b2050.hb,untouched);
  assert.equal(visits.at(-1),1);
  const carry=(a,b,c)=>{
    const data={segments:{a:{ha:b},b:{}}},base={segments:{a:{ha:a},b:{hb:c}}};
    core.splineCarryHandles(data,base,[[['segments','a','ha'],'segments','b','hb']]);
    return data.segments.b.hb;
  };
  for (const [a,b,c,want] of [
    [[0,0,0],[4,0,0],[0,1,0],[0,1,0]],
    [[0,1,0],[0,0,0],[1,0,0],[1,0,0]],
    [[1,0,0],[1,1e-9,0],[0,1,0],[-1e-9,1,0]],
    [[1,1,1],[-2,-2,-2],[1,1,1],[-2,-2,-2]],
  ]) {
    close(carry(a,b,c),want);
  }
  assert.throws(()=>carry([0,0,1],[0,NaN,1],[1,0,0]),/Invalid tangent data/);
  // 8,192 deterministic Float64 sibling vectors from the embedded WASM before
  // removing the extra staging array. WASM SHA-256: 4ufNq9vKnrL41Xh9ZWzzHf5PDy3dCGR2CFtuMXyvfFI=.
  let seed=72803;
  const vec=()=>Array.from({length:3},()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/2**32)-.5);
  const values=new Float64Array(8192*3);
  for(let j=0;j<values.length;j+=3)values.set(carry(vec(),vec(),vec()),j);
  assert.equal(createHash('sha256').update(values).digest('hex'),'2ce4a310f9edb9b3a35ef54942157bebf5279544c970093045b95d3e89797ffd');
}
function transforms(core) {
  const scale=.5/.5522847498307936,api=editor(html,core,scale);
  const keys=['v0','h:a0:ha','free:v0:in','h:a1:ha','free:v2:out'];
  const g=gesture(api,3,false,keys);
  for(const cage of [g.d,g.data]){
    cage.vertices.v0=[1,2,3];
    cage.vertices.v1=[5,-1,1];
    cage.freeHandles.v0={in:[1,2,3],out:[1,-1,2]};
    cage.freeHandles.v2={in:[2,-1,3],out:[-1,5,2]};
  }
  g.t.plan=api.editPlan(g.data,new Set(keys));
  const start=structuredClone(g.data);
  g.t.independent=true;
  const affine=[2,0,0,0,1,3,0,0,0,0,4,0,7,-2,.125,1];
  for(let i=0;i<2;i++){
    api.applyTransform(g.t,affine);
    close(g.d.vertices.v0,[11,4,12.125]);
    close(g.d.segments.a0.ha,[0,0,4]);
    close(g.d.segments.b0.hb,[1,3,0]);
    close(g.d.freeHandles.v0.in,[4,6,12]);
    close(g.d.freeHandles.v0.out,[1,-3,8]);
    close(g.d.vertices.v1,g.data.vertices.v1);
    close(g.d.segments.a1.ha,[11/scale,-4/scale,4+3.125/scale]);
    close(g.d.segments.b1.hb,g.data.segments.b1.hb);
    close(g.d.freeHandles.v2.in,g.data.freeHandles.v2.in);
    close(g.d.freeHandles.v2.out,[3+7/scale,15-2/scale,8+.125/scale]);
    assert.deepEqual(g.data,start);
  }
  api.moveSplineControls(g.t,[0,0,0],true);
  assert.deepEqual(g.d,start);
  const far=gesture(api);
  far.data.vertices.v0=far.d.vertices.v0=[1e16,1e16,1e16];
  const delta=[.25,-.5,.125],want=[.25/scale,-.5/scale,1+.125/scale];
  far.move(...delta,true);
  close(far.d.segments.a0.ha,want);
  api.moveSplineControls(far.t,delta,true);
  close(far.d.segments.a0.ha,want);
  far.d.unrelated=()=>{};
  api.moveSplineControls(far.t,[0,0,0],false);
  close(far.d.segments.a0.ha,[0,0,1]);
  assert.throws(()=>api.applyTransform(far.t,[1,2]),/Invalid spline transform/);
  assert.throws(()=>api.moveSplineControls(far.t,[NaN,0,0],false),/Invalid spline transform/);
  far.data.segments.a0.ha.push(99);
  assert.throws(()=>api.moveSplineControls(far.t,delta,false),/Invalid spline control/);
}
function bench(api,label) {
  for (const [count,dense] of [[1,false],[2048,false],[64,true],[256,true]]) {
    const g=gesture(api,count,dense);
    const start=performance.now();
    g.move(0,0,-3);
    const first=performance.now()-start;
    close(g.d.segments.b0.hb,[0,2,0]);
    const samples=[], repeats=count===1?1000:1;
    for(let i=0;i<14;i++) {
      const now=performance.now();
      for(let n=0;n<repeats;n++) g.move(1,0,-3);
      if (i>=3) samples.push((performance.now()-now)/repeats);
    }
    samples.sort((a,b)=>a-b);
    console.log({label,edges:count*2,drivers:dense?count:1,first,p50:samples[5],max:samples.at(-1)});
  }
}

const core=await loadActualBrowserFrameWasmCore(),native=await loadFrameWasm();
controls(core);
controls(native);
transforms(core);
transforms(native);
// One direct packet crosses the old threshold, including malformed pointer guards.
const {frame_wasm_alloc:alloc,frame_wasm_free:free,frame_wasm_spline_carry_handles:apply}=native.exports;
const count=2051,ptr=alloc(count*72)>>>0;
assert.ok(ptr);
try{
  const f=new Float64Array(native.memory.buffer,ptr,count*9);
  const transform=native.exports.frame_wasm_spline_transform_v1;
  f.set([.25,-.5,.125,0,0,1,1e16,1e16,1e16]);
  const snapshot=f.slice(0,9);
  for(const bad of [[ptr,4,0,0,1,1],[ptr,3,0,0,0,1],[ptr,3,0,0,1,0],[ptr,3,0,0,1,NaN],
                    [ptr,3,0,0,0xffffffff,1],[ptr+4,3,0,0,1,1],[native.memory.buffer.byteLength-8,3,0,0,1,1]])
    assert.equal(transform(...bad),0);
  assert.deepEqual(f.slice(0,9),snapshot);
  assert.equal(transform(ptr,3,0,0,1,1),1);
  close(f.slice(3,6),[.25,-.5,1.125]);
  for(let i=0;i<count;i++)f.set([0,0,1,0,0,-2,0,1,0],i*9);
  assert.equal(apply(ptr,0),0);
  assert.equal(apply(ptr+4,count),0);
  assert.equal(apply(ptr,0xffffffff),0);
  assert.equal(apply(ptr,count),1);
  for(let i=0;i<count;i++)close(f.subarray(i*9+6,i*9+9),[0,2,0]);
}finally{free(ptr);}
if(process.argv.includes('--bench'))bench(editor(html,core),'WASM including gesture adapter');
console.log('PASS tangent carry');
