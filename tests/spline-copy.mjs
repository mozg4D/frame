// Exercise the actual Ctrl-copy adapter with the two WASM loaders. Geometry
// publication is isolated here. Pointer history runs in the browser suite.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFile} from 'node:fs/promises';
import {extractFunction, extractScript} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {loadFrameWasm} from '../native/wasm/frame_wasm_loader.mjs';

const html = await readFile(new URL('../index.html',import.meta.url),'utf8');
const core = await loadActualBrowserFrameWasmCore();
const loader = await loadFrameWasm(await readFile(new URL('../wasm/frame-core.wasm',import.meta.url)));
const K = Function('globalThis','return ('+extractScript(html,'frame-spline-kernel')+')')({frameWasm:core})();

function editor(source,frameWasm) {
  const names=['componentEdges','editPlan','prepareDragTopology'];
  if (source.includes('function copySplineEdges(')) names.push('copySplineEdges');
  const body=names.map(name=>extractFunction(source,name)).join('\n');
  const controls=Function('globalThis','K',body+`
    const edit={}, selection=()=>edit.selection, canvas={dataset:{}};
    const cells=d=>d.sourceCells||[], FrameSpline={cells}, cellCache=new WeakMap(), refresh=()=>{};
    const window={frameEngine:{noteSplineTopology(id,edges){edit.edges=edges;},setSplineDisplay(){return {then(){}};}}};
    return (base,d,keys,mode,kind)=>{
      edit.selection=new Set(keys);edit.edges=null;
      canvas.dataset.elementMode=mode;
      const g={data:base,n:{splineData:d},plan:editPlan(base,edit.selection)};
      prepareDragTopology(g,kind);
      return {d,selected:[...edit.selection],copies:edit.edges};
    };
  `)({frameWasm},()=>K);
  return (base,keys,mode='edge',kind='copy',d=structuredClone(base))=>controls(base,d,keys,mode,kind);
}

function fixture(pairs) {
  const d=K.createSplineData(),v=[],edges=[];
  for (const [a,b] of pairs) {
    while (v.length<=Math.max(a,b)) v.push(K.addSplineVertex(d,[v.length, v.length%3,0]));
    const id=K.addSplineSegment(d,K.addSplineSequence(d),v[a],v[b],[7.125,2,0],[-4,0,0]);
    Object.assign(d.segments[id],{boundary:false,soft:true,approximation:{angle:13}});
    edges.push(id);
  }
  d.freeHandles[v[0]]={in:[-3.125,0,0],out:[2.75,0,0]};
  return {d,v,edges};
}

const web=editor(html,core);
for (const frameWasm of [core,loader]) {
  const copy=editor(html,frameWasm);
  const {d,v,edges}=fixture([[1,2],[1,0],[2,3],[3,0]]);
  d.version=4;
  d.sourceCells=[{loops:[[1,0,2,3].map(i=>({edge:edges[i],reversed:i===1}))]}];
  const first=copy(d,edges), output=first.d, q=output.sequences.at(-1);
  assert.equal(q.closed,true);
  assert.equal(output.sequences.length,5);
  assert.deepEqual(q.segments,[0,2,3,1].map(i=>first.selected[i]));
  assert.deepEqual(output.sourceCells,d.sourceCells);
  assert.deepEqual(output.sequences.slice(0,4),d.sequences);
  assert.deepEqual([...first.copies.values()],first.selected);
  assert.equal(q.id,'q'+(d.next+4).toString(36));
  const span=output.segments[first.selected[1]];
  assert.deepEqual(span.ha,[-4,0,0]);
  assert.deepEqual(span.hb,[7.125,2,0]);
  assert.deepEqual([span.soft,span.boundary,span.approximation.angle],[true,false,13]);
  assert.deepEqual(output.freeHandles[span.a],d.freeHandles[v[0]]);
  assert.notEqual(output.freeHandles[span.a],output.freeHandles[v[0]]);
  assert.notEqual(span.approximation,output.segments[edges[1]].approximation);
  const repeated=copy(output,first.selected);
  assert.deepEqual(repeated.d.sequences.at(-1).segments,[0,2,3,1].map(i=>repeated.selected[i]));
  assert.equal(Object.keys(repeated.d.freeHandles).length,3);
  assert.deepEqual(repeated.d.sourceCells,d.sourceCells);
  const byPoint=copy(d,v.slice(0,3),'vertex');
  assert.equal(byPoint.selected.length,3);
  assert.deepEqual(byPoint.d.sequences.at(-1).segments,[...byPoint.copies.values()]);
  assert.equal(byPoint.d.sequences.at(-1).first,byPoint.selected[2]);
  assert.deepEqual(byPoint.d.freeHandles[byPoint.selected[0]],d.freeHandles[v[0]]);
  assert.deepEqual(copy(d,[v[0]],'vertex').d,d);

  const loose=fixture([[0,1],[2,3]]), point=K.addSplineVertex(loose.d,[9,9,9]);
  loose.d.freeHandles[point]={in:[1,2,3],out:[4,5,6]};
  const isolated=copy(loose.d,[loose.v[0],loose.v[1],point],'vertex');
  assert.equal(isolated.selected.length,3);
  assert.equal(isolated.copies.size,1);
  assert.deepEqual(isolated.d.vertices[isolated.selected[2]],[9,9,9]);
  assert.deepEqual(isolated.d.freeHandles[isolated.selected[2]],loose.d.freeHandles[point]);
  assert.notEqual(isolated.d.freeHandles[isolated.selected[2]],isolated.d.freeHandles[point]);
  assert.deepEqual(copy(loose.d,[loose.v[0],point],'vertex').d,loose.d);

  const shift=copy(d,edges.slice(0,3),'edge','extrude'), top=shift.d.segments[shift.selected[1]];
  assert.deepEqual([top.ha,top.hb],[[-4,0,0],[7.125,2,0]]);
  assert.deepEqual([top.soft,top.boundary,top.approximation.angle],[true,false,13]);
  assert.deepEqual(shift.d.freeHandles[top.a],d.freeHandles[v[0]]);
  assert.equal(shift.d.sourceCells,undefined);
  const path=shift.d.sequences.find(q=>q.id===top.sequence);
  assert.deepEqual(path.segments,[1,0,2].map(i=>shift.selected[i]));
  assert.equal(Object.keys(shift.d.segments).length,11);

  // A star with a long arm must leave every attached edge separate.
  // The disjoint pair of parallel spans beside it is one closed loop.
  const branch=fixture([[0,1],[5,6],[1,2],[2,3],[2,4],[5,6]]);
  const groups=copy(branch.d,branch.edges);
  const after=groups.d.sequences.slice(6);
  assert.deepEqual(after.map(q=>q.segments.length),[1,2,1,1,1]);
  assert.ok(after[1].closed);
  assert.deepEqual(after[1].segments,[groups.selected[1],groups.selected[5]]);

  for (const input of [[],[0],[0,0],[0,2],[0,1,2,0xffffffff]]) {
    const rows=Uint32Array.from(input);
    assert.throws(()=>frameWasm.splineCopyPlan(rows),/Invalid spline copy/);
    assert.deepEqual([...rows],input);
  }
  assert.throws(()=>frameWasm.splineCopyPlan(new Float32Array([0,1])),/Invalid spline copy/);
  const large=Uint32Array.from({length:2*8193},(_,i)=>i);
  frameWasm.splineCopyPlan(large);
  for(let i=0;i<large.length;i++)assert.equal(large[i],i>>>1);
}
// Exercise raw linear-memory checks independently of typed JS inputs.
const ex=loader.exports, memory=loader.memory, p=ex.frame_wasm_alloc(8);
assert(p);
try {
  new Uint32Array(memory.buffer,p,2).set([0,1]);
  for (const [ptr,count] of [[0,1],[p,0],[p+1,1],[p,0xffffffff],[memory.buffer.byteLength-4,1]]) {
    assert.equal(ex.frame_wasm_spline_copy_plan(ptr,count),0);
    assert.deepEqual([...new Uint32Array(memory.buffer,p,2)],[0,1]);
  }
  assert.equal(ex.frame_wasm_spline_copy_plan(p,1),1);
  assert.deepEqual([...new Uint32Array(memory.buffer,p,2)],[0,0]);
} finally {ex.frame_wasm_free(p);}
console.log('PASS copy plan, both loaders, V4, branches, handles, repeated selection and large scratch');

if (process.argv.includes('--bench')) {
  // Count module pages after warming the largest input. This observes
  // linear-memory growth only, not live C++ heap bytes or browser RSS.
  const rows=new Uint32Array(2*32768), pages=[];
  for(let i=0;i<12;i++){
    for(let j=0;j<rows.length;j++)rows[j]=j;
    loader.splineCopyPlan(rows);
    assert.equal(rows.at(-1),32767);
    if(i>=2)pages.push(memory.buffer.byteLength/65536);
  }
  console.log({isolatedEdges:32768,callsAfterWarmup:pages.length,wasmPages:pages});
  const oldSource=execFileSync('git',['show','84cb06ccded4986d0487ed80246c2552d8e5e290:index.html'],
    {encoding:'utf8',maxBuffer:16*1024*1024});
  const old=editor(oldSource,core);
  let seed=419;
  const rand=n=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)%n);
  for(let i=0;i<512;i++){
    const size=2+rand(18);
    const pairs=Array.from({length:size},(_,j)=>rand(2)?[j,j+1]:[j+1,j]);
    if (i%3===1) pairs.push([size,0]);
    if (i%3===2) pairs.push([1,size+1]);
    if (i%4===1) pairs.push([size+2,size+3]);
    for(let j=pairs.length-1;j>0;j--){
      const k=rand(j+1);[pairs[j],pairs[k]]=[pairs[k],pairs[j]];
    }
    const {d,edges}=fixture(pairs);
    const before=old(d,edges), after=web(d,edges);
    assert.deepEqual(after,before,'copy of '+JSON.stringify(pairs));
  }
  console.log('PASS 512 U3ad adapter comparisons');
  for(const [edges,selected,isolated,repeats] of [[2,1,false,128],[1024,1,false,2],[128,128,false,4],[64,64,true,1]]){
    const f=fixture(Array.from({length:edges},(_,i)=>isolated?[2*i,2*i+1]:[i,i+1]));
    const keys=f.edges.slice(0,selected), times=[[],[]], calls=[];
    for(let i=0;i<12;i++)for(const side of (i%2?[1,0]:[0,1])){
      const edit=side?web:old, batch=Array.from({length:repeats},()=>structuredClone(f.d));
      const n=core.diagnostics().stats.splineAuthorOps, start=performance.now();
      for(const d of batch)edit(f.d,keys,'edge','copy',d);
      const elapsed=(performance.now()-start)/repeats;
      calls[side]=(core.diagnostics().stats.splineAuthorOps-n)/repeats;
      if(i>=3)times[side].push(elapsed);
    }
    assert.deepEqual(calls,[isolated?selected:1,1]);
    const [prior,compact]=times.map(v=>v.sort((a,b)=>a-b)[4]);
    console.log({edges,selected,isolated,calls,bytes:selected*8,samples:9,prior,compact,unit:'ms per drag preparation'});
  }
}
