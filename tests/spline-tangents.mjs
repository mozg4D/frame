// U4. Default uses the rebuilt Web core. --headless or --desktop --binary=...
// exercises the public API. --bench also times the former JS on the same cages.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFile} from 'node:fs/promises';
import {connectNativeBridge, option} from './native-test-harness.mjs';
import {extractBetween} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {loadFrameWasm} from '../native/wasm/frame_wasm_loader.mjs';

const html = await readFile(new URL('../index.html',import.meta.url),'utf8');
const near = (a,b) => assert.ok(Math.abs(a-b) <= 1e-13*Math.max(1e-12,Math.abs(b)),a+' vs '+b);
function chain(count=3) {
  const vertices = {}, segments = {}, q = {id:'q1',first:'v0',segments:[],closed:false};
  for (let i=0;i<count;i++) {
    vertices['v'+i] = [50*i,0,0];
    if (!i) continue;
    const id = 's'+i;
    segments[id] = {id,a:'v'+(i-1),b:'v'+i,ha:[4,0,0],hb:[-2,0,0],sequence:q.id};
    q.segments.push(id);
  }
  return {version:4,next:2*count+10,approximation:{angle:10},vertices,segments,sequences:[q],freeHandles:{}};
}
function editor(core) {
  const code = extractBetween(html,'  function editSplineTangents(d, vertices, action) {','  function menuItems(vertices = tangentVertices())');
  return Function('globalThis',code+'\nreturn editSplineTangents;')({frameWasm:core});
}
function controls(core) {
  const {splineSetSoft}=core;
  assert.equal(splineSetSoft(chain(),['v1']).segments.s1.soft,true);
  let calls=0, edges=0, bytes=0, numeric=0;
  const edit=editor({splineTangents(part,...args) {
    calls++;
    edges=Object.keys(part.segments).length;
    return core.splineTangents(part,...args);
  },splineTangentEnds(rows,hard) {
    calls++;
    numeric++;
    bytes=rows.byteLength;
    edges=0;
    for(let j=1;j<rows.length;j+=5) if(rows[j]<2) edges++;
    core.splineTangentEnds(rows, hard);
  }});
  const d=chain(1024), independent=d.segments.s9;
  d.segments.s1.boundary=true;
  d.freeHandles.v0={in:[-2,0,0],out:[90,0,0]};
  edit(d,['v0','v0'],'equal');
  assert.equal(calls,1);
  assert.equal(edges,1);
  assert.equal(bytes,120);
  assert.equal(d.segments.s9,independent);
  assert.equal(d.segments.s1.boundary,true);
  assert.equal(d.segments.s1.soft,undefined);
  near(d.segments.s1.ha[0],3);
  near(d.freeHandles.v0.in[0],-3);
  near(d.freeHandles.v0.out[0],90);
  d.segments.s1.ha=[0,0,0];
  edit(d,['v0'],'equal');
  near(d.freeHandles.v0.in[0],-3);
  near(d.freeHandles.v0.out[0],90);
  edit(d,['v0'],'hard');
  assert.equal(d.segments.s1.soft,false);
  assert.deepEqual(d.freeHandles.v0,{in:[0,0,0],out:[0,0,0]});
  edit(d,['v1'],'soft');
  assert.equal(d.segments.s2.soft,true);
  assert.ok(d.segments.s1.hb[0]<0 && d.segments.s2.ha[0]>0);
  const t=chain(4);
  t.segments.s1.hb=[-2e-10,0,0];
  t.segments.s2.ha=[4e-10,0,0];
  edit(t,['v1'],'equal');
  near(t.segments.s1.hb[0],-3e-10);
  near(t.segments.s2.ha[0],3e-10);
  t.segments.s1.hb=[-3,0,0];
  t.segments.s2.ha=[0,4,0];
  t.segments.s3.a='v1';
  t.segments.s3.ha=[0,0,8];
  edit(t,['v1'],'equal');
  near(t.segments.s1.hb[0],-5);
  near(t.segments.s2.ha[1],5);
  near(t.segments.s3.ha[2],5);
  const f=chain();
  f.vertices.v9=[0,0,7];
  f.freeHandles.v9={in:[0,0,-7],out:[0,0,1]};
  edit(f,['v9'],'equal');
  near(f.freeHandles.v9.in[2],-4);
  near(f.freeHandles.v9.out[2],4);
  assert.equal(edges,0);
  edit(f,['v9'],'hard');
  assert.deepEqual(f.freeHandles.v9,{in:[0,0,0],out:[0,0,0]});
  assert.equal(calls,8);
  assert.equal(numeric,7);
  const bad=new Float64Array([0,2,1,0,0,0,0,2,0,0]);
  assert.throws(()=>core.splineTangentEnds(bad,true),/Invalid tangent ends/);
  assert.equal(bad[2],1);
  for(const x of [NaN,Infinity,-1,1.5]) {
    const invalid=new Float64Array([x,1,1,2,3]);
    assert.throws(()=>core.splineTangentEnds(invalid,false),/Invalid tangent ends/);
    assert.equal(invalid[4],3);
  }
  // Exercise the transient allocation above 64 KiB and return to small scratch.
  const large=chain(1024);
  edit(large,Object.keys(large.vertices),'equal');
  assert.equal(bytes,2046*40);
  near(large.segments.s1022.hb[0],-3);
  near(large.segments.s1023.ha[0],3);
  edit(large,['v1022'],'hard');
  assert.equal(bytes,80);
  near(large.segments.s1022.hb[0],0);
  near(large.segments.s1023.ha[0],0);
  const tiny=chain();
  tiny.vertices.v1=[1,0,0];
  tiny.vertices.v2=[2,0,0];
  tiny.segments.s1.ha=[0,1e-4,0];
  edit(tiny,['v0'],'soft');
  assert.deepEqual(tiny.segments.s1.ha,[0,1e-4,0]);
  tiny.segments.s1.ha=[0,1e-7,0];
  edit(tiny,['v0'],'soft');
  near(tiny.segments.s1.ha[0],1/3);
  tiny.segments.s2.a='v0';
  tiny.segments.s1.ha=tiny.segments.s2.ha=[1,0,0];
  tiny.segments.s1.hb=[0,1e-8,1e-8];
  tiny.segments.s2.hb=[0,0,0];
  edit(tiny,['v0'],'soft');
  near(tiny.segments.s1.ha[1],Math.SQRT1_2);
  near(tiny.segments.s1.ha[2],Math.SQRT1_2);
}
function bench(edit,label) {
  for (const n of [64,256,1024]) for (const sparse of [true,false]) {
    const fixture=chain(n), ids=sparse ? ['v1'] : Object.keys(fixture.vertices);
    const ms=[];
    for (let i=0;i<10;i++) {
      const d=structuredClone(fixture), start=performance.now();
      edit(d,ids,'equal');
      const elapsed=performance.now()-start;
      near(d.segments.s1.hb[0],-3);
      near(d.segments.s2.ha[0],3);
      if (i) ms.push(elapsed);
    }
    ms.sort((a,b)=>a-b);
    console.log({label,vertices:n,selected:ids.length,samples:ms.length,p50:ms[4],max:ms.at(-1)});
  }
}
async function publicCommands(call) {
  await call('scene.new');
  await call('scene.create',{type:'spline',name:'Tangent test'});
  const id=(await call('scene.inspect')).objects.find(o=>o.name==='Tangent test').hash;
  await call('spline.replace',{id,data:chain()});
  const read=async()=> (await call('spline.inspect',{id})).data;
  const history=action=>call('edit.history',{action});
  const check=async (incoming,outgoing)=>{
    const d=await read();
    near(d.segments.s1.hb[0],incoming);
    near(d.segments.s2.ha[0],outgoing);
    near(d.segments.s1.ha[0],4);
    near(d.segments.s2.hb[0],-2);
    assert.deepEqual(d.vertices.v1,[50,0,0]);
  };
  const apply=action=>call('spline.tangents',{id,vertices:['v1'],action});
  await check(-2,4);
  await apply('equal'); await check(-3,3);
  await apply('equal'); await history('undo'); await check(-2,4);
  await assert.rejects(call('spline.tangents',{id,vertices:['v1','missing'],action:'hard'}));
  await history('redo'); await check(-3,3);
  await apply('hard'); await check(0,0);
  await apply('soft');
  const softened=await read();
  assert.ok(softened.segments.s1.hb[0]<0 && softened.segments.s2.ha[0]>0);
  await history('undo'); await check(0,0);
  await history('undo'); await check(-3,3);
  const tiny=chain();
  tiny.segments.s1.ha=[0,1e-4,0];
  await call('spline.replace',{id,data:tiny});
  await call('spline.tangents',{id,vertices:['v0'],action:'soft'});
  const small=(await read()).segments.s1.ha;
  near(small[0],0);
  near(small[1],1e-4);
}

if (process.argv.includes('--headless')) {
  const {launch,ready}=await import('../tools/browser.mjs');
  const session=await launch({headless:true});
  try {
    await ready(session.page);
    const adapter=await session.page.evaluate(()=>{
      const info=frameEngine.renderer.device.adapterInfo;
      return [info.vendor,info.architecture,info.device,info.description,info.isFallbackAdapter];
    });
    assert.ok(adapter.slice(0,4).some(Boolean) && !adapter[4] && !/swiftshader|llvmpipe|software|basic render|lavapipe/i.test(adapter.join(' ')));
    console.log({adapter});
    await publicCommands((name,args={})=>session.page.evaluate(([t,a])=>frameAI.call(t,a),[name,args]));
  } finally { await session.close(); }
} else if (option('binary')) {
  const session=await connectNativeBridge({executable:option('binary'),mode:process.argv.includes('--desktop')?'desktop':'cpu-core'});
  try { await publicCommands((name,args={})=>session.call(name,args)); }
  finally { assert.equal((await session.close()).code,0); }
} else {
  const core=await loadActualBrowserFrameWasmCore();
  controls(core);
  controls(await loadFrameWasm(await readFile(new URL('../wasm/frame-core.wasm',import.meta.url))));
  if (process.argv.includes('--bench')) {
    const base='3ecd7abf7c57a7b9bfc8384f3e93ca443b079123';
    const old=execFileSync('git',['show',base+':index.html'],{encoding:'utf8',maxBuffer:16*1024*1024});
    const legacy=extractBetween(old,'  function tangentStar(d, v) {','  function menuItems(vertices = tangentVertices())');
    bench(Function(legacy+'\nreturn equalTangents;')(),'U3z JS');
    if (option('packed')) {
      assert.match(option('packed'),/^[a-f0-9]{7,40}$/);
      const packed=execFileSync('git',['show',option('packed')+':index.html'],{encoding:'utf8',maxBuffer:16*1024*1024});
      const sparse=extractBetween(packed,'  function editSplineTangents(d, vertices, action) {','  function menuItems(vertices = tangentVertices())');
      bench(Function('globalThis',sparse+'\nreturn editSplineTangents;')({frameWasm:core}),'WASM with cage packing');
    }
    bench(editor(core),'WASM including adapter');
  }
}
console.log('PASS U4 spline tangents');
