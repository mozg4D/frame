// Compare complete authored edits, including the JS adapter and sequence splice.
// --bench times the browser and standalone adapters on identical cages.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {extractScript} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {loadFrameWasm} from '../native/wasm/frame_wasm_loader.mjs';

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const kernel=(source,frameWasm)=>Function('globalThis','return ('+extractScript(source,'frame-spline-kernel')+')')({frameWasm})();
const core=await loadActualBrowserFrameWasmCore(), web=kernel(html,core);
const loader=kernel(html,await loadFrameWasm());

function chain(n) {
  const d=web.createSplineData(), q=web.addSplineSequence(d), ids=[];
  let a=web.addSplineVertex(d,[0,0,0]);
  for(let i=1;i<=n;i++){
    const b=web.addSplineVertex(d,[12*i,0,0]);
    ids.push(web.addSplineSegment(d,q,a,b,[4,3,0],[-4,3,0]));
    a=b;
  }
  return {d,ids};
}

for(const K of [web,loader]){
  const a=chain(1),b=chain(2);
  b.d.approximation.angle=23;
  b.d.segments[b.ids[1]].approximation={angle:7};
  const free={in:[-1,0,0],out:[2,0,0]};
  b.d.freeHandles[b.d.sequences[0].first]=free;
  const mixed=K.merge([a.d,b.d]);
  assert.deepEqual(K.merge([]), K.createSplineData());
  assert.equal(mixed.version,2);
  assert.equal(mixed.sequences[1].id,'c1:'+b.d.sequences[0].id);
  const first='c1:'+b.d.sequences[0].first;
  assert.equal(mixed.sequences[1].first,first);
  assert.deepEqual(mixed.freeHandles[first],free);
  mixed.freeHandles[first].in[0]=17;
  assert.equal(free.in[0],-1);
  const triangle=chain(2).d,sequence=triangle.sequences[0];
  const last=triangle.segments[sequence.segments.at(-1)].b;
  triangle.vertices[last]=[12,12,0];
  for(const edge of Object.values(triangle.segments)){edge.ha=[0,0,0];edge.hb=[0,0,0];}
  K.addSplineSegment(triangle,sequence.id,last,sequence.first);
  sequence.closed=true;
  const plans=new WeakMap(), pair=K.merge([triangle,triangle],plans), plan=plans.get(pair);
  assert.equal(plan.diagnostics.independentSources,2);
  assert.deepEqual(plan.fills.map(f=>f.id),['source:0:0','source:1:0']);
  const [source]=K.buildSplineSurface.resolve(triangle).fills;
  for(const [i,fill] of plan.fills.entries()){
    assert.deepEqual(fill,{...source,id:'source:'+i+':0',
      loops:source.loops.map(loop=>loop.map(r=>({...r,edge:'c'+i+':'+r.edge})))});
  }

  assert.equal(mixed.segments['c0:'+a.ids[0]].approximation,undefined);
  assert.equal(mixed.segments['c1:'+b.ids[0]].approximation.angle,23);
  assert.equal(mixed.segments['c1:'+b.ids[1]].approximation.angle,7);
  assert.equal(b.d.segments[b.ids[0]].approximation,undefined);
  // A reversed edge can be first or follow another edge in the path.
  for(const count of [1,2]){
    const {d,ids}=chain(count),id=ids.at(-1),edge=d.segments[id],seq=d.sequences[0];
    [edge.a,edge.b]=[edge.b,edge.a];
    [edge.ha,edge.hb]=[edge.hb,edge.ha];
    const point=K.cubicPoint(K.segmentPoints(d,id),.25);
    const rim=[{edge:id,reversed:true},{edge:id,reversed:false}],hole=[];
    d.sourceCells=[{loops:[rim,hole]}];
    const r=K.splitSplineSegment(d,id,.25);
    assert.deepEqual(seq.segments,[...ids.slice(0,-1),r.right,id]);
    assert.deepEqual(d.vertices[r.vertex],point);
    assert.deepEqual(d.sourceCells[0].loops[0].map(ref=>[ref.edge,ref.reversed]),
      [[r.right,true],[id,true],[id,false],[r.right,false]]);
    assert.equal(d.sourceCells[0].loops[1],hole);
  }
  {
    const {d,ids:[id]}=chain(1),edge=d.segments[id],seq=d.sequences[0];
    delete d.segments[id];edge.id=seq.segments[0]='s5';d.segments.s5=edge;
    d.next=2; // v2, v3 and s5 are already in use.
    const {a,b}=edge;
    d.sourceCells=[[a,b,'x'],[b,'x',a],[b,a,'x'],[a,'x',b,'y']];
    const r=K.splitSplineSegment(d,'s5',.5);
    assert.deepEqual([r.vertex,r.right,d.next],['v4','s6',7]);
    assert.deepEqual(d.sourceCells,[[a,'v4',b,'x'],[b,'x',a,'v4'],[b,'v4',a,'x'],[a,'x',b,'y']]);
  }
  {
    const {d,ids}=chain(4096);
    const trap={ownKeys(){throw Error('Whole cage enumeration during direct Split');}};
    d.vertices=new Proxy(d.vertices,trap);
    d.segments=new Proxy(d.segments,trap);
    const from=d.segments[ids[0]].a;
    const r=K.splitSplineSegment(d,ids[2048],.37,from);
    assert.equal(d.sequences[1].first,r.vertex);
    const end=d.segments[d.sequences[1].segments[0]];
    assert.deepEqual([end.a,end.b],[r.vertex,from]);
    assert.equal(d.sequences[0].segments[2049],r.right);
  }
  {
    const {d,ids}=chain(2),from=d.segments[ids[1]].b;
    d.next=0xfffffffc;
    const before=structuredClone(d);
    assert.throws(()=>K.splitSplineSegment(d,ids[0],.37,from));
    assert.deepEqual(d,before);
    d.next=1;
    assert.equal(K.connectSplineVertices(d,from,d.segments[ids[0]].a),true);
    assert.equal(d.sequences[1].id,'q2');
    const linked=structuredClone(d);
    assert.equal(K.connectSplineVertices(d,d.segments[ids[0]].a,from),false);
    assert.deepEqual(d,linked);
  }
  for(const t of [0,5e-5,0.5,1]){
    const {d,ids}=chain(1),r=K.splitSplineSegment(d,ids[0],t);
    assert.equal(r.t,Math.min(.999999,Math.max(1e-6,t)));
    assert.ok(Math.abs(d.vertices[r.vertex][0]-12*r.t)<1e-13);
  }
}
console.log('PASS browser and standalone loader Split controls, sparse IDs, reversed sequences and rims');

if(process.argv.includes('--bench')){
  let seed=8384;
  const random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/2**32)-.5;
  const t=[0,1,.5,5e-5,1e-12,-3,8,-Infinity,Infinity,.007];
  for(let i=0;i<8192;i++){
    const {d,ids:[id]}=chain(1),edge=d.segments[id],v=()=>Array.from({length:3},()=>random()*10**((i%17)-7));
    d.vertices[edge.a]=v(); d.vertices[edge.b]=v();
    edge.ha=i%3?v():[0,0,0];edge.hb=i%3?v():[0,0,0];
    d.motionFrames=i%9===0;d.next=72;edge.soft=false;edge.boundary=true;
    const parameter=t[i%11]??(random()+.5),want=structuredClone(d);
    assert.deepEqual(web.splitSplineSegment(d,id,parameter),loader.splitSplineSegment(want,id,parameter));
    assert.deepEqual(d,want);
  }
  console.log('PASS 8192 browser/loader edits');
  for(const [edges,selected,repeats] of [[2,1,512],[64,1,64],[4096,1,4],[128,128,8],[512,512,2]]){
    const times=[[],[]];
    for(let i=0;i<12;i++)for(const side of (i%2?[1,0]:[0,1])){
      const K=side?web:loader, batch=Array.from({length:repeats},()=>chain(edges));
      const calls=core.diagnostics().stats.splineAuthorOps,start=performance.now();
      for(const {d,ids} of batch)
        for(let j=0;j<selected;j++)K.splitSplineSegment(d,ids[edges-j-1],.37);
      const ms=(performance.now()-start)/repeats;
      assert.equal(core.diagnostics().stats.splineAuthorOps-calls,side*selected*repeats);
      if(i>=3)times[side].push(ms);
    }
    const [standalone,browser]=times.map(row=>row.sort((a,b)=>a-b)[4]);
    console.log({edges,selected,samples:9,standalone,browser,unit:'ms per edit'});
  }
}
