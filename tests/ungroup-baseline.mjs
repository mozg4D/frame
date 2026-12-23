// Uninstrumented desktop pipe and headless WebGPU API round trips.
import assert from 'node:assert/strict';
import {readFileSync,writeFileSync} from 'node:fs';
import {cpus,release,totalmem} from 'node:os';
import {join} from 'node:path';
import {atomicUngroup,explicitUngroup} from './ungroup-replay.mjs';
import {counterReader,desktopHost,digest,driver,output,webHost,withBuilds} from './ungroup-baseline-hosts.mjs';

const quick = process.argv.includes('--quick');
const samples = quick ? 1 : 10;
const warmup = quick ? 1 : 2;
const hash = value=>digest(JSON.stringify(value));
const ms = n=>Number(n.toFixed(4));
function stats(values) {
  const sorted = [...values].sort((a,b)=>a-b);
  const n = sorted.length;
  const median = (sorted[Math.floor((n-1)/2)]+sorted[Math.floor(n/2)])/2;
  return {n,median:ms(median),p95:sorted[Math.ceil(n*.95)-1],worst:sorted.at(-1)};
}

// f0c7990 does not support explicit IDs on Windows. Time the same selected
// parent on both versions. Check the known explicit-ID split separately.
async function common(call) {
  await call('scene.new');
  const g = (await call('scene.create',{type:'group',name:'G'})).hash;
  const child = (await call('scene.create',{type:'group',name:'A',parent:g})).hash;
  await call('transform.set',{ids:[g],channel:'position',axis:0,value:42.25,coordinates:'world'});
  await call('scene.select',{ids:[g]});
  async function verify(lifted) {
    const {objects,selection}=await call('scene.inspect');
    assert.equal(objects.length,lifted?1:2);
    assert.deepEqual(selection.objects,[lifted?child:g]);
    const a = objects.find(o=>o.hash===child);
    assert.equal(a.parent,lifted?null:g);
    assert.equal(a.worldMatrix[12],42.25);
  }
  await verify(false);
  await call('scene.ungroup');
  await verify(true);
  await call('edit.history',{action:'undo'});
  await verify(false);
  return g;
}

function label(name,args,ok,aliases) {
  if (name==='edit.history') return args.action;
  if (name==='api.batch') return ok?'atomic.commit':'atomic.rollback';
  if (name==='scene.ungroup') {
    if (!ok) return !args.ids.length?'reject.empty':aliases.has(args.ids.at(-1))?'reject.mixed':'reject.unknown';
    if (!args.ids) return 'implicit';
    if (args.ids.length>1) return 'nested';
    return aliases.get(args.ids[0])==='Unrelated'?'emptyGroup':'explicit';
  }
  if (name==='scene.create') return 'create.'+args.type;
  return name;
}

async function replay(host,scenario) {
  const aliases = new Map();
  const inputs=[],states=[],durations={};
  const id = value=>value==null?null:aliases.get(value)??value;
  let replyBytes=0, camera, unexpected;
  async function call(name,args={}) {
    if (name==='scene.new') aliases.clear();
    const request=JSON.stringify([name,args],(_,v)=>typeof v==='string'?id(v):v);
    const start=performance.now();
    let result, error;
    try { result=await host.call(name,args); } catch (e) { error=e; }
    const elapsed=ms(performance.now()-start);
    const ok=!error && result?.ok!==false;
    const key=label(name,args,ok,aliases);
    (durations[key]??=[]).push(elapsed);
    inputs.push(request);
    if (error) {
      // Expected failures are caught inside the replay. Check the error
      // class after it returns so an assertion cannot satisfy assert.rejects.
      if (name!=='scene.ungroup' || !/group|object|argument|id|reference/i.test(error.message)) unexpected=error;
      states.push('rejected');
      throw error;
    }
    replyBytes+=Buffer.byteLength(JSON.stringify(result));
    if (name==='scene.create') {
      assert.ok(result.hash && !aliases.has(result.hash));
      aliases.set(result.hash,args.name);
    }
    if (name==='scene.inspect') {
      const {objects,selection,view}=result;
      camera??=view.camera;
      states.push({rows:objects.map(o=>[id(o.hash),id(o.parent),o.matrix,o.worldMatrix]),
        selected:selection.objects.map(id),viewport:selection.nativeObjects?.map(id)});
    }
    if (name==='api.batch') states.push([result.ok,result.rolledBack,result.completed,result.failedIndex]);
    return result;
  }
  await scenario(call);
  if (unexpected) throw unexpected;
  // Retain the full order and selection in state. Also compare hierarchy
  // and world matrices by stable fixture name across both hosts.
  const effects=states.map(s=>s.rows ? {
    objects:s.rows.map(([name,parent,,world])=>[name,parent,world]).sort(([a],[b])=>a.localeCompare(b)),
    selection:s.selected.toSorted()
  } : s);
  // Compare the whole ordered document. Only the duplicate copy of the
  // selection exposed by the browser viewport is host-specific.
  const document=hash(states.map(s=>s.rows?{rows:s.rows,selected:s.selected}:s));
  return {inputs:hash(inputs),state:hash(states),document,effects:hash(effects),camera:hash(camera),calls:inputs.length,
    requestBytes:inputs.reduce((n,v)=>n+Buffer.byteLength(v),0),replyBytes,durations,
    order:states[0].rows.map(r=>r[0]),selected:states.slice(1).find(s=>s.rows).selected};
}

async function block(host,scenario,counters) {
  const cold=await replay(host,scenario);
  const {durations:coldMs,replyBytes:firstReply,...fixture}=cold;
  async function repeat() {
    const {durations,replyBytes,...actual}=await replay(host,scenario);
    assert.deepEqual(actual,fixture,scenario.name+' changed across repetitions');
    return {durations,replyBytes};
  }
  for (let i=0;i<warmup;i++) await repeat();
  const ids=await host.pids();
  const before=await counters.read(ids);
  const start=performance.now();
  const raw={},responses=[];
  for (let i=0;i<samples;i++) {
    const {durations,replyBytes}=await repeat();
    responses.push(replyBytes);
    for (const [key,values] of Object.entries(durations)) (raw[key]??=[]).push(...values);
  }
  const wallMs=ms(performance.now()-start);
  const after=await counters.read(ids);
  assert.deepEqual(await host.pids(),ids,'Process set changed inside the measured block');
  const cpuMs=ms(after.cpuMs-before.cpuMs),gpuEngineMs=ms(after.gpuEngineMs-before.gpuEngineMs);
  const cpuCycles=after.cpuCycles-before.cpuCycles;
  assert.ok(cpuMs>=0 && gpuEngineMs>=0 && Number.isSafeInteger(cpuCycles) && cpuCycles>0);
  return {fixture,coldMs,raw,replyBytes:stats(responses),wallMs,cpuMs,cpuCycles,gpuEngineMs,before,after};
}

async function measure(build,backend,counters) {
  const host=await (backend==='web'?webHost:desktopHost)(build.dir);
  try {
    const t=performance.now();
    await host.call('scene.create',{type:'group',name:'First'});
    const firstCreate=ms(performance.now()-t);
    assert.equal((await host.call('diagnostics.frame')).coreSourceId,build.coreSourceId);
    await host.call('scene.new');
    await counters.read(await host.pids());
    const blocks={common:await block(host,common,counters)};
    const state=await host.call('scene.inspect');
    const viewportMatch=state.selection.nativeObjects?
      hash(state.selection.nativeObjects)===hash(state.selection.objects):null;
    if (build.label!=='original' && backend==='web') assert.equal(viewportMatch,true);
    const explicit=()=>host.call('scene.ungroup',{ids:state.selection.objects});
    const unsupported=backend==='desktop' && build.label==='original';
    if (unsupported) await assert.rejects(explicit,/Unknown parameter 'ids'/);
    else await explicit();
    if (build.label!=='original') {
      blocks.expanded=await block(host,explicitUngroup,counters);
      blocks.atomic=await block(host,atomicUngroup,counters);
    }
    const transfers=await host.transfers?.();
    if (transfers) for (const name of ['index.html','wasm/frame-core.wasm'])
      assert.equal(transfers.find(r=>r.file==='/'+name)?.body,build.files[name].bytes);
    return {build:build.label,backend,adapter:host.adapter,launchMs:ms(host.startup),firstCreate,
      viewportMatch,explicitAccepted:!unsupported,transfers,blocks};
  } finally { await host.close(); }
}

function summarize(runs) {
  const result={},fixtures=new Map(),cameras=new Map(),adapters=new Map();
  for (const run of runs) {
    const {build,backend,adapter}=run;
    if (!adapters.has(backend)) adapters.set(backend,adapter);
    assert.deepEqual(adapter,adapters.get(backend));
    for (const [name,{fixture,raw}] of Object.entries(run.blocks)) {
      const key=[build,backend,name].join('.');
      if (!fixtures.has(key)) fixtures.set(key,fixture);
      assert.deepEqual(fixture,fixtures.get(key),key+' changed after restart');
      if (!cameras.has(backend)) cameras.set(backend,fixture.camera);
      assert.equal(fixture.camera,cameras.get(backend),'Camera changed on '+backend);
      for (const [op,times] of Object.entries(raw)) (result[key+'.'+op]??=[]).push(...times);
    }
  }
  for (const name of ['common','expanded','atomic']) {
    const cases=runs.map(r=>r.blocks[name]?.fixture).filter(Boolean);
    const current=runs.filter(r=>r.build==='current').map(r=>r.blocks[name].fixture.document);
    assert.equal(new Set(current).size,1,name+' ordered document differs between current hosts');
    assert.equal(new Set(cases.map(f=>f.inputs)).size,1,name+' input mismatch');
    assert.equal(new Set(cases.map(f=>f.effects)).size,1,name+' hierarchy, transform or selection mismatch');
  }
  return Object.fromEntries(Object.entries(result).map(([key,times])=>[key,stats(times)]));
}

const machine={cpu:cpus()[0].model,threads:cpus().length,ram:totalmem(),windows:release(),node:process.version,gpu:driver()};
const sources=Object.fromEntries(['ungroup-replay.mjs','ungroup-baseline.mjs','ungroup-baseline-hosts.mjs','ungroup-counters.ps1',
  '../tools/browser.mjs','native-test-harness.mjs']
  .map(file=>[file,digest(readFileSync(new URL(file,import.meta.url),'utf8').replaceAll('\r\n','\n'))]));
await withBuilds(async builds=>{
  const counters=counterReader();
  const runs=[];
  try {
    for (const build of quick?builds:[...builds,...builds.toReversed()]) {
      for (const backend of ['web','desktop']) {
        const run=await measure(build,backend,counters);
        runs.push(run);
        console.log(build.label,backend,'launch',run.launchMs,'ms, common ungroup',stats(run.blocks.common.raw.implicit));
      }
    }
    const summary=summarize(runs);
    const report={machine,sources,builds:builds.map(({dir,...data})=>data),samples,warmup,summary,runs};
    const file=join(output,quick?'ungroup-quick.json':'ungroup-baseline.json');
    writeFileSync(file,JSON.stringify(report,null,2)+'\n');
    console.log('PASS',runs.length,'isolated launches,',Object.keys(summary).length,'timing series',file);
  } finally { counters.close(); }
});
