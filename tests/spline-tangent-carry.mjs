// U4. Execute the browser's gesture adapter with a built core, without GPU/UI.
// --bench compares the complete transform path against the U3z implementation.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFile} from 'node:fs/promises';
import {extractBetween} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {loadFrameWasm} from '../native/wasm/frame_wasm_loader.mjs';

const html = await readFile(new URL('../index.html',import.meta.url),'utf8');
function editor(source, core) {
  const code = extractBetween(source,'  function componentEdges(', '  function componentVertices(')
    + extractBetween(source,'  function editPlan(', '  function selectedControls(')
    + extractBetween(source,'  function tangentBase(', '  function weldSingle(');
  // Unit display scale here isolates transport from the screen-space drag delta.
  return Function('globalThis','preview','handleScale',code+'\nreturn {editPlan,applyTransform};')(
    {frameWasm:core},()=>{},1);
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
  return {d,data,plan,move(x,y,z,independent=false) {
    t.independent=independent;
    api.applyTransform(t,[1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1]);
  }};
}
function close(a,b) {
  assert.equal(a.length,b.length);
  for(let i=0;i<a.length;i++) assert.ok(Math.abs(a[i]-b[i])<=1e-13*Math.max(1,Math.abs(b[i])),a+' vs '+b);
}
function controls(core) {
  const batches=[];
  const api=editor(html,{splineCarryHandles(rows,n) {
    batches.push(n);
    assert.ok(rows.byteLength<=1024*72);
    core.splineCarryHandles(rows,n);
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
  assert.deepEqual(batches,[3]);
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

  batches.length=0;
  const many=gesture(api,2051);
  many.move(0,0,-3);
  assert.deepEqual(batches,[1024,1024,3]);
  close(many.d.segments.b2050.hb,[0,2,0]);
  const sparse=gesture(api,2051,false);
  const untouched=sparse.d.segments.b2050.hb;
  sparse.move(0,0,-3);
  assert.equal(sparse.d.segments.b2050.hb,untouched);
  assert.equal(batches.at(-1),1);
  for (const [a,b,c,want] of [
    [[0,0,0],[4,0,0],[0,1,0],[0,1,0]],
    [[0,1,0],[0,0,0],[1,0,0],[1,0,0]],
    [[1,0,0],[1,1e-9,0],[0,1,0],[-1e-9,1,0]],
    [[1,1,1],[-2,-2,-2],[1,1,1],[-2,-2,-2]],
  ]) {
    const rows=new Float64Array([...a,...b,...c]);
    core.splineCarryHandles(rows);
    close(rows.slice(6),want);
  }
  assert.throws(()=>core.splineCarryHandles(new Float64Array(8)),/Invalid tangent batch/);
  assert.throws(()=>core.splineCarryHandles(new Float64Array(9).fill(NaN)),/Invalid tangent data/);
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

const core=await loadActualBrowserFrameWasmCore();
controls(core);
controls(await loadFrameWasm(await readFile(new URL('../wasm/frame-core.wasm',import.meta.url))));
if (process.argv.includes('--bench')) {
  const base='3ecd7abf7c57a7b9bfc8384f3e93ca443b079123';
  const old=execFileSync('git',['show',base+':index.html'],{encoding:'utf8',maxBuffer:16*1024*1024});
  const oracle=Function(extractBetween(old,'  function carryTangent(', '  function coupleTangents(')+'\nreturn carryTangent;')();
  let seed=72803;
  for(let i=0;i<8;i++) {
    const r=Float64Array.from({length:9*1024},()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/2**32)-.5);
    const data=r.slice();
    core.splineCarryHandles(data);
    for(let j=0;j<r.length;j+=9)
      close(data.slice(j+6,j+9),oracle(...[0,3,6].map(k=>Array.from(r.slice(j+k,j+k+3)))));
  }
  console.log('PASS 8192 random U3z comparisons');
  bench(editor(old,null),'U3z JS');
  bench(editor(html,core),'WASM including gesture adapter');
}
console.log('PASS U4 tangent carry');
