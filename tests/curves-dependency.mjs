// Run against a rebuilt wasm/frame-core.wasm. Optional --baseline=<git-sha>
// compares the original JS solver on the same tracks. --hosts --binary=<exe>
// also opens isolated hardware PWA and native editors, sequentially.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync} from 'node:fs';
import {join} from 'node:path';
import {extractFunction} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {isMainModule} from './test-policy.mjs';
import {option,repoRoot} from './native-test-harness.mjs';

const square = [[0,0,0],[1000,0,2000],[1000,1000,3000],[0,1000,1000]];
const line = [[0,0,1],[1,1,2],[2,2,3],[3,3,4]];
const repeated = [...square,[0,0,9000]];

function channels(values,frames = values.map((_,i)=>i),readOnly=false,soft=false) {
  const keys = new Map(values.map((v,i)=>[frames[i],{v,interp:soft?'soft':'hard',auto:[soft,soft,soft]}]));
  const t = {kind:'number',dimensions:3,keys};
  return [0,1,2].map(axis=>({t,axis,path:'position',readOnly}));
}

function dependency(html,core) {
  const names = ['frameCurveDimensions','frameKeyNumbers','frameHasAxis','frameSortedFrames','frameBaseNumbers',
    'frameSampleCurveComponent','frameCurvesChannelLabel','frameCurvesNormalizeDepAxes','frameCurvesDependencyData'];
  if (html.includes('function frameCurvesTriangulate2D(')) names.push('frameCurvesTriangulate2D');
  const code = names.map(name=>extractFunction(html,name)).join('\n');
  const state = {};
  const run = new Function('globalThis','frameCurves',code+'\nreturn frameCurvesDependencyData;')({frameWasm:core},state);
  return (tracks,mode='3d',axes=[0,1,2])=>{
    state.depAxes=axes;
    const data=run(tracks,mode);
    if (!data) return null;
    const {bounds,points,triangles}=data;
    return {bounds,points,triangles};
  };
}

function median(times) {
  return times.sort((a,b)=>a-b)[times.length>>1];
}

function compare(baseline,plot) {
  const fixtures = [
    ['square',channels(square)],['line',channels(line)],['repeat',channels(repeated)],
    ['sparse',channels(square,[-1.5,1.2,21,200.5])],
    ['bezier',channels(square,[0,37,154,200],false,true)],
    ['readout',channels(square.map(v=>Float64Array.from(v)),[-2,.1,8,8.002],true)]
  ];
  let seed=13579;
  const random=()=>((seed=Math.imul(1664525,seed)+1013904223>>>0)/2**32);
  for (let i=0;i<12;i++) {
    const points=Array.from({length:i*4+5},()=>[random(),random(),random()]);
    fixtures.push(['seed'+i,channels(points,points.map((_,k)=>k*3),i%3===0,i%3===1)]);
  }
  for (const [name,tracks] of fixtures) {
    for (const mode of ['2d','3d']) assert.deepEqual(plot(tracks,mode),baseline(tracks,mode),name+' '+mode);
  }
  for (const mode of ['2d','3d']) {
    const tracks=fixtures[4][1], js=[], wasm=[];
    const bench=fn=>{
      const start=performance.now();
      for(let i=0;i<10;i++) fn(tracks,mode);
      return (performance.now()-start)/10;
    };
    for(let i=0;i<9;i++) {
      const order=i%2?[[plot,wasm],[baseline,js]]:[[baseline,js],[plot,wasm]];
      for(const [fn,times] of order) { const ms=bench(fn); if(i>=2) times.push(ms); }
    }
    const {points,triangles}=plot(tracks,mode);
    console.log({mode,samples:points.length,triangles:triangles.length,jsMedianMs:median(js),wasmMedianMs:median(wasm)});
  }
}

export function checkCurvesMath(core,baselineHtml) {
  const plot=dependency(readFileSync(join(repoRoot,'index.html'),'utf8'),core);
  assert.equal(plot(channels(square).slice(0,2)),null);
  const flat=plot(channels(square),'2d',[1,0]);
  assert.deepEqual(flat.points.map(p=>p.v),square.map(([x,y])=>[y,x]));
  assert.deepEqual(flat.triangles,[]);
  const surface=plot(channels(repeated));
  assert.deepEqual(surface.triangles,[[0,1,3],[1,2,3]]);
  assert.equal(surface.points.at(-1).nz,1);
  assert.deepEqual(surface.bounds[2],{lo:0,hi:9000,span:9000});
  assert.deepEqual(plot(channels(line)).triangles,[]);
  const quantized=channels([[0,0,0],[.000049,.000049,6],[1,0,0],[0,1,0]]);
  assert.deepEqual(plot(quantized).triangles,[[0,2,3]]);
  assert.deepEqual(plot(channels([[0,0,1],[1,1,1],[2,2.00001,1]])).triangles,[]);
  assert.deepEqual(plot(channels([[42,0,0]])).bounds[0],{lo:42,hi:42,span:4.2});
  assert.deepEqual(plot(channels([])).bounds,Array(3).fill({lo:0,hi:1,span:1}));
  const sparse=plot(channels(square,[-1.5,.5,4.25,409]));
  assert.equal(sparse.points.length,141);
  assert.deepEqual(sparse.points.slice(0,5).map(p=>p.frame),[-1.5,-1,.5,2,4.25]);
  const a=channels(square.map(v=>new Float64Array(v)),[0,1,2,4],true)[0];
  const b=channels([[0,4,0],[0,NaN,0],[0,1,0],[0,8,0]],[0,1,3,4],true)[1];
  const c=channels([[0,0,4],[0,0,5]],[0,5])[2];
  c.t.kind='discrete';
  const mixed=[a,b,c];
  assert.deepEqual(plot(mixed).points.map(p=>[p.frame,...p.v]),[[0,0,4,4],[4,0,8,4]]);
  const masked=channels(square,[0,.125,.375,2]);
  masked[0].t.keys.get(.125).axes=[1];
  masked[0].t.keys.get(.375).axes=[2];
  assert.deepEqual(plot(masked,'2d').points.map(p=>p.frame),[0,.125,1,2]);
  assert.deepEqual(plot(masked).points.map(p=>p.frame),[0,.125,.375,1,2]);
  if (baselineHtml) {
    const original=dependency(baselineHtml,core);
    assert.deepEqual(plot(mixed),original(mixed));
    assert.deepEqual(plot(masked),original(masked));
    assert.deepEqual(plot(quantized),original(quantized));
    compare(original,plot);
  }
}

export async function checkCurvesHost(api) {
  const call=(tool,args={})=>api.call(tool,args);
  await call('scene.new');
  const {hash:id}=await call('scene.create',{type:'group',name:'Curves'});
  const view=async (mode,axes,samples,triangles)=>{
    await call('curves.view',{open:true,mode,axes,fit:true});
    const s=await call('curves.inspect');
    assert.deepEqual([s.open,s.mode,s.axes,s.samples,s.triangles],[true,mode,axes,samples,triangles]);
  };
  const key=(frame,value)=>call('animation.key',{id,path:'position',frame,value,interpolation:'hard'});
  try {
    for (const [frame,value] of square.entries()) await key(frame,value);
    await view('2d',[0,1],4,0);
    await view('3d',[0,1,2],4,2);
    await key(4,repeated[4]);
    await view('3d',[0,1,2],5,2);
    for (const [frame,value] of [...line,[4,4,50]].entries()) await key(frame,value);
    await view('3d',[0,1,2],5,0);
  } finally { await call('curves.view',{open:false}); }
}

async function hosts() {
  const {webHost}=await import('./ungroup-baseline-hosts.mjs');
  const {connectNativeBridge}=await import('./native-test-harness.mjs');
  const web=await webHost(repoRoot);
  try { await checkCurvesHost(web); console.log('PASS Curves PWA',web.adapter); }
  finally { await web.close(); }
  const executable=option('binary',join(repoRoot,'Frame.exe'));
  let adapter;
  const exe=await connectNativeBridge({executable,mode:'desktop',onDiagnostic:s=>{if(s.includes('[DX12] Adapter:'))adapter=s;}});
  try {
    assert.ok(adapter&&!/warp|software/i.test(adapter),'Expected hardware DX12');
    await checkCurvesHost(exe);
    console.log('PASS Curves EXE',adapter);
  } finally {
    const result=await exe.close();
    assert.ok(result.quitAcknowledged && result.code===0);
  }
}

if (isMainModule(import.meta.url)) {
  const baseline=option('baseline');
  if (baseline) assert.match(baseline,/^[a-f0-9]{7,40}$/i);
  const old=baseline&&execFileSync('git',['show',baseline+':index.html'],{cwd:repoRoot,encoding:'utf8',maxBuffer:32<<20});
  checkCurvesMath(await loadActualBrowserFrameWasmCore(),old);
  console.log('PASS Curves embedded WASM');
  if(process.argv.includes('--hosts')) await hosts();
}
