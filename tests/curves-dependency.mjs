// Run against the embedded WASM core. Optional --baseline=<git-sha>
// compares the original JS solver on the same tracks. For a prior WASM
// implementation, also supply --baseline-wasm=<matching frame-core.wasm>.
// --hosts --binary=<exe> opens isolated hardware PWA and EXE sequentially.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync} from 'node:fs';
import {join} from 'node:path';
import {extractFunction} from './source-extract.mjs';
import {instantiateBrowserFrameWasmCore,loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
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

function benchmark(info,baseline,plot) {
  const median=times=>times.sort((a,b)=>a-b)[times.length>>1],before=[],after=[];
  // Alternate order. Discard two warmup rounds, then median seven groups.
  for (let i=0;i<9;i++) {
    const order=i%2?[[plot,after],[baseline,before]]:[[baseline,before],[plot,after]];
    for (const [run,times] of order) {
      const start=performance.now();
      for(let j=0;j<10;j++) run();
      if(i>=2) times.push((performance.now()-start)/10);
    }
  }
  console.log({...info,baselineMedianMs:median(before),candidateMedianMs:median(after)});
}

function compare(baseline,plot) {
  const fixtures = [
    ['square',channels(square)],['line',channels(line)],['repeat',channels(repeated)],
    ['sparse',channels(square,[-1.5,1.2,21,200.5])],
    ['bezier',channels(square,[0,37,154,200],false,true)],
    ['readout',channels(square.map(v=>Float64Array.from(v)),[-2,.1,8,8.002],true)],
    ['sine',channels(Array.from({length:201},(_,i)=>[i,Math.sin(i*6*Math.PI/200),Math.cos(i/50)]),undefined,true)],
    ['grid',channels(Array.from({length:256},(_,i)=>[i%16,i>>4,i]),undefined,true)]
  ];
  let seed=13579;
  const random=()=>((seed=Math.imul(1664525,seed)+1013904223>>>0)/2**32);
  for (let i=0;i<12;i++) {
    const points=Array.from({length:i*4+5},()=>[random(),random(),random()]);
    fixtures.push(['seed'+i,channels(points,points.map((_,k)=>k*3),i%3===0,i%3===1)]);
  }
  for (const [name,tracks] of fixtures) {
    for (const mode of ['2d','3d']) {
      const candidate=plot(tracks,mode),prior=baseline(tracks,mode);
      if(tracks[0].readOnly) assert.deepEqual(candidate,prior,name+' '+mode);
      else {
        // Sampling density now follows the geometry. Compare all authored
        // inputs against the original solver, independently of tessellation.
        const authored=result=>result.points.filter(p=>tracks[0].t.keys.has(p.frame)).map(p=>[p.frame,...p.v]);
        assert.deepEqual(authored(candidate),authored(prior),name+' '+mode);
      }
    }
  }
  for (const [name,mode] of [['bezier','2d'],['bezier','3d'],['sine','3d']]) {
    const tracks=fixtures.find(([id])=>id===name)[1],{points,triangles}=plot(tracks,mode);
    benchmark({name,mode,samples:points.length,triangles:triangles.length},()=>baseline(tracks,mode),()=>plot(tracks,mode));
  }
}

export function checkCurvesMath(core,baselineHtml,baselineCore=core) {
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
  const frames=[-1.5,.5,4.25,409],sparse=plot(channels(square,frames));
  assert.deepEqual(sparse.points.filter(p=>frames.includes(p.frame)).map(p=>p.v),square);
  assert.ok(sparse.points.every((p,i)=>(frames.includes(p.frame)||Number.isInteger(p.frame))&&
    (!i||p.frame>sparse.points[i-1].frame)&&p.v.every(Number.isFinite)));
  assert.deepEqual(sparse.points.slice(0,5).map(p=>p.frame),[-1.5,-1,0,.5,1]);
  // These four samples form a cyclic isosceles trapezoid. Certify
  // deterministic winding and diagonal for both generated and exact keys.
  const circle=channels([[-3,0,0],[3,0,3]],[0,3]);
  Object.assign(circle[0].t.keys.get(0),{interp:'soft',tout:[1,1,1],hout:[2,3,1]});
  Object.assign(circle[0].t.keys.get(3),{interp:'soft',tin:[1,1,1],hin:[-2,3,-1]});
  const cyclic=plot(circle);
  assert.deepEqual(cyclic.points.map(p=>p.frame),[0,1,2,3]);
  assert.deepEqual(cyclic.triangles,[[0,3,1],[3,2,1]]);
  assert.deepEqual(plot(circle),cyclic);
  const exact=channels([[-3,0,0],[-1,2,1],[1,2,2],[3,0,3]]);
  assert.deepEqual(plot(exact).triangles,[[1,0,3],[2,1,3]]);
  const length=49152;
  const cubic=(out,inc,a,b)=>{
    const tracks=channels([[0,0,0],[0,0,0]],[0,length]);
    Object.assign(tracks[0].t.keys.get(0),{interp:'soft',tout:[out,0],hout:[a,0]});
    Object.assign(tracks[0].t.keys.get(length),{interp:'soft',tin:[inc,0],hin:[b,0]});
    return plot(tracks,'2d');
  };
  function checkInterpolation({points,bounds},exact){
    assert.equal(points[0].frame,0);assert.equal(points.at(-1).frame,length);
    let error=0;
    for(let f=0,k=1;f<=length;f++){
      while(points[k].frame<f) ++k;
      const a=points[k-1],b=points[k],t=(f-a.frame)/(b.frame-a.frame);
      error=Math.max(error,Math.abs((1-t)*a.v[0]+t*b.v[0]-exact(f/length)));
    }
    assert.ok(error<=bounds[0].span*1e-4,'Normalized approximation error '+error/bounds[0].span);
  }
  // S with its exact center on the chord. A midpoint test alone misses both extrema.
  const inflection=cubic(length/3,length/3,1,-1);
  assert.ok(inflection.points.length>200&&inflection.bounds[0].lo<-.2886&&inflection.bounds[0].hi>.2886);
  checkInterpolation(inflection,t=>3*t*(1-t)*(1-2*t));
  // Time(u)=u^3 compresses the peak into the first 4% of the interval.
  const early=cubic(0,length,1,0);
  assert.ok(early.points.find(p=>p.v[0]>.4444).frame<length*.04);
  checkInterpolation(early,t=>{const u=Math.cbrt(t);return 3*u*(1-u)**2;});
  const steady=[[7,8,9],[7,8,9],[7,8,9]],huge=2**53;
  assert.deepEqual(plot(channels(steady,[-huge,0,huge])).points.map(p=>p.frame),[-huge,0,huge]);
  const hold=channels([[0,0,0],[1,0,0],[1,0,0]],[0,huge,huge+2]);
  hold[0].t.keys.get(0).interp='step';
  assert.deepEqual(plot(hold,'2d').points.map(p=>[p.frame,p.v[0]]),[[0,0],[huge-1,0],[huge,1],[huge+2,1]]);
  const skew=channels([[0,1e16,0],[Number.MIN_VALUE,1e16+2,0]],[-huge,huge],false,true);
  const close=plot(skew,'2d');
  assert.ok(close.points.every((p,i)=>p.v.every(Number.isFinite)&&(!i||p.frame>close.points[i-1].frame)));
  assert.equal(close.points.at(-1).frame,huge);
  const a=channels(square.map(v=>new Float64Array(v)),[0,1,2,4],true)[0];
  const b=channels([[0,4,0],[0,NaN,0],[0,1,0],[0,8,0]],[0,1,3,4],true)[1];
  const c=channels([[0,0,4],[0,0,5]],[0,5])[2];
  c.t.kind='discrete';
  const mixed=[a,b,c];
  assert.deepEqual(plot(mixed).points.map(p=>[p.frame,...p.v]),[[0,0,4,4],[4,0,8,4]]);
  assert.deepEqual(plot([c,b,a]).points.map(p=>[p.frame,...p.v]),[[0,4,4,0],[4,4,8,0]]);
  const repeatedXY=channels(Array.from({length:2049},(_,i)=>[...square[i%4].slice(0,2),i]),undefined,true);
  const dense=plot(repeatedXY);
  assert.equal(dense.points.length,2049);
  assert.deepEqual(dense.triangles,[[0,1,3],[1,2,3]]);
  const masked=channels(square,[0,.125,.375,2]);
  masked[0].t.keys.get(.125).axes=[1];
  masked[0].t.keys.get(.375).axes=[2];
  assert.deepEqual(plot(masked,'2d').points.map(p=>p.frame),[0,.125,1,2]);
  assert.deepEqual(plot(masked).points.map(p=>p.frame),[0,.125,.375,1,2]);
  if (baselineHtml) {
    const original=dependency(baselineHtml,baselineCore);
    assert.deepEqual(plot(mixed),original(mixed));
    assert.deepEqual(plot([c,b,a]),original([c,b,a]));
    assert.deepEqual(dense,original(repeatedXY));
    assert.deepEqual(plot(masked).points,original(masked).points);
    assert.deepEqual(plot(exact),original(exact));
    assert.deepEqual(plot(quantized),original(quantized));
    compare(original,plot);
  }
}

function valueFit(html,core) {
  const names=['frameHasAxis','frameSortedFrames','frameCurveValueBounds'];
  if (html.includes('function frameCurvesValueRange(')) names.push('frameCurvesValueRange');
  if (html.includes('function frameBezierNumber('))
    names.push('frameKeyNumbers','frameBezierNumber','frameSegmentControl');
  const code=names.map(name=>extractFunction(html,name)).join('\n');
  return new Function('globalThis',code+'\nreturn frameCurveValueBounds;')({frameWasm:core});
}

export function checkCurveFit(core,baselineHtml,baselineCore=core) {
  const fit=valueFit(readFileSync(join(repoRoot,'index.html'),'utf8'),core);
  const peak=(a,b,dt=1)=>({axis:0,t:{kind:'number',keys:new Map([
    [0,{v:[0],interp:'soft',tout:[dt],hout:[a]}],
    [3,{v:[0],interp:'soft',tin:[dt],hin:[b]}]
  ])}});
  assert.deepEqual(fit(peak(100,100)),{v0:-12,v1:87});
  assert.deepEqual(fit(peak(-100,-100)),{v0:-87,v1:12});
  assert.deepEqual(fit(peak(100,100,3)),{v0:-6,v1:43.5}); // proportional handle clamp
  assert.deepEqual(fit(peak(100,100),[0,3]),{v0:-.66,v1:.66});
  const discrete=peak(100,100);
  discrete.t.kind='discrete';
  assert.deepEqual(fit(discrete),{v0:-.66,v1:.66});
  const rightStep=peak(0,100);
  rightStep.t.keys.get(0).interp='hard';
  rightStep.t.keys.get(3).interp='step';
  const incoming=fit(rightStep),height=400/9;
  assert.ok(Math.abs(incoming.v0+.16*height)<1e-11&&Math.abs(incoming.v1-1.16*height)<1e-11);
  rightStep.t.keys.get(0).interp='step';
  assert.deepEqual(fit(rightStep),{v0:-.66,v1:.66});
  const readout=channels([[2],[NaN],[12]].map(v=>new Float64Array(v)),[0,1,2],true)[0];
  const limits=fit(readout);
  assert.ok(Math.abs(limits.v0-.4)<1e-12&&Math.abs(limits.v1-13.6)<1e-12);
  assert.deepEqual(fit(channels([])[0]),{v0:-1.32,v1:1.32});
  const two=fit(peak(100,-100)),extent=100/Math.sqrt(12)*1.32;
  assert.ok(Math.abs(two.v0+extent)<1e-12&&Math.abs(two.v1-extent)<1e-12);
  if (baselineHtml) {
    const old=valueFit(baselineHtml,baselineCore);
    for (const [a,b,dt] of [[100,100,1],[1,-4,1],[0,1,2],[-50,20,5],[100,-100,1]]) {
      const ch=peak(a,b,dt),expected=old(ch),actual=fit(ch);
      for (const k of ['v0','v1']) assert.ok(Math.abs(expected[k]-actual[k])<1e-11,k);
    }
    const keys=new Map(Array.from({length:201},(_,i)=>[i,{v:[i%5],interp:'soft',tout:[.25],tin:[.25],hout:[7],hin:[-8]}]));
    const ch={axis:0,t:{kind:'number',keys}};
    for(const k of ['v0','v1']) assert.ok(Math.abs(old(ch)[k]-fit(ch)[k])<1e-11,k);
    benchmark({mode:'Time Fit',keys:keys.size},()=>old(ch),()=>fit(ch));
  }
}

export function checkCurveViewport(core) {
  const view={f0:0,f1:100,v0:-2,v1:6},ranges=new Map([['y',{v0:10,v1:30}]]);
  const m={width:1000,height:120,x:250,y:30,dx:100,dy:30};
  const time=(op,extra={})=>core.curvesMotion('time',op,{...m,...extra},view,ranges);
  const pan=time('pan');
  assert.deepEqual(pan.view,{f0:-10,f1:90,v0:0,v1:8});
  assert.deepEqual(pan.ranges.get('y'),{v0:15,v1:35});
  const wheel=time('wheel',{dy:200});
  assert.ok(Math.abs(wheel.view.f0+(Math.exp(.1)-1)*25)<1e-12);
  const v=wheel.ranges.get('y');
  assert.ok(Math.abs(v.v0*.25+v.v1*.75-25)<1e-12);
  assert.equal(time('wheel',{shift:true}).view.f0,0);
  assert.equal(time('wheel',{ctrl:true}).view.v0,-2);
  assert.equal(time('zoom',{bottom:true}).view.v0,-2);
  const wide=time('zoom',{dx:-7000,dy:7000}),narrow=time('zoom',{dx:5600,dy:-6400});
  assert.ok(wide.view.f1-wide.view.f0>1e15&&wide.view.v1-wide.view.v0>1e15);
  const width=narrow.view.f1-narrow.view.f0,height=narrow.view.v1-narrow.view.v0;
  assert.ok(width>0&&width<1e-8&&height>0&&height<1e-11);
  assert.deepEqual(time('zoom',{dx:1e300,dy:1e300}),{view,ranges});
  assert.deepEqual(time('pan',{dx:0,dy:0}),{view,ranges});
  assert.equal(core.curvesMotion('time','wheel',m,view,
    new Map(Array.from({length:8192},(_,i)=>[i,{v0:i,v1:i+10}]))).ranges.size,8192);
  const [tinyLo,tinyHi]=core.curvesFit(3,2e-30,3e-30);
  assert.ok(0<tinyLo&&tinyLo<2e-30&&tinyHi>3e-30&&tinyHi<4e-30);
  assert.ok(core.curvesFit(3,1.55e308,1.6e308).every(Number.isFinite));
  const live=new Map([...ranges].map(([id,r])=>[id,{...r}]));
  const member=live.get('y');
  const moved=core.curvesMotion('time','pan',m,view,live,live);
  assert.equal(moved.ranges,live);assert.equal(member,live.get('y'));
  assert.deepEqual(moved.ranges,pan.ranges);
  assert.ok(Number.isFinite(core.curvesGrid(4,-Number.MAX_VALUE,Number.MAX_VALUE,1).step));
  const fine=core.curvesGrid(4,0,100,50000);
  assert.ok(fine.lines.length>900&&fine.lines.filter(l=>l.label).length>400);
  for(const [lo,hi] of [[1e16,1e16+4],[0,Number.MIN_VALUE],[-Number.MAX_VALUE,Number.MAX_VALUE]]){
    const grid=core.curvesGrid(3,lo,hi,900);
    assert.ok(grid.step>0&&grid.lines.length>0);
    assert.ok(grid.lines.every((t,i)=>Number.isFinite(t.value)&&t.pixel>=0&&t.pixel<=900&&
      (!i||grid.lines[i-1].value<t.value)));
  }
  const state=new Uint32Array([1,2,0,1,2,3,0,0]);
  assert.equal(core.curvesView(state,3,128,null).status,0);
  assert.deepEqual(Array.from(state.subarray(2,5)),[1,0,2]);
  const paint=(values,mode,previous)=>core.curvesDependency(
    channels(values).slice(0,mode).map(({t,axis})=>({t,axis,frames:[...t.keys.keys()],base:0})),
    {width:1000,height:120,state:previous});
  const p=paint(square,2);
  assert.deepEqual(p.view,{x0:-100,x1:1100,y0:-140,y1:1140});
  assert.ok(Math.abs(p.points[2].x-1000*11/12)<1e-10);
  const q=core.curvesMotion('2d','pan',m,p.view);
  assert.deepEqual([q.x0,q.x1,q.y0,q.y1],[-220,980,180,1460]);
  const z=core.curvesMotion('2d','zoom',m,q);
  assert.ok(z.x1-z.x0<1200&&z.y1-z.y0>1280);
  const surface=paint(square,3);
  assert.equal(surface.triangles.length,2);
  assert.equal(surface.grid.length,40);
  assert.deepEqual([surface.points[0].x,surface.points[0].y],[surface.corners[0].x,surface.corners[0].y]);
  assert.ok(surface.triangles.every(t=>t.rgba>>>24===219));
  const turn=core.curvesMotion('3d','orbit',{...m,dy:300},surface.orbit);
  assert.ok(turn.pitch>3&&turn.yaw< -1.5);
  const orbit=core.curvesMotion('3d','wheel',{...m,dy:-5000},turn);
  assert.ok(orbit.zoom>100);
  const ride=paint(line,3,orbit);
  assert.equal(ride.triangles.length,0);
  assert.ok(ride.points.every(v=>[v.x,v.y,v.floorX,v.floorY].every(Number.isFinite)));
  assert.deepEqual(core.curvesMotion('3d','wheel',{...m,dy:1e300},turn),turn);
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
  const baseline=option('baseline'),priorWasm=option('baseline-wasm');
  if (baseline) assert.match(baseline,/^[a-f0-9]{7,40}$/i);
  const old=baseline&&execFileSync('git',['show',baseline+':index.html'],{cwd:repoRoot,encoding:'utf8',maxBuffer:32<<20});
  if (priorWasm) assert.ok(old,'--baseline-wasm requires a matching --baseline=<git-sha>');
  if (old&&!old.includes('function frameCurvesTriangulate2D('))
    assert.ok(priorWasm,'Supply --baseline-wasm to compare against an earlier WASM solver');
  const core=await loadActualBrowserFrameWasmCore();
  const before=priorWasm?await instantiateBrowserFrameWasmCore(old,readFileSync(priorWasm)):core;
  if (old) console.log({baseline,isolatedBaselineWasm:before!==core});
  checkCurvesMath(core,old,before);
  checkCurveFit(core,old,before);
  checkCurveViewport(core);
  console.log('PASS Curves embedded WASM');
  if(process.argv.includes('--hosts')) await hosts();
}
