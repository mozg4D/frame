import {embeddedCore} from '../tools/embedded-core.mjs';
// Run after native\build-inventory.cmd --trace. No probes in shipping files.
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {readFile, writeFile} from 'node:fs/promises';
import {join} from 'node:path';
import {connectNativeBridge,repoRoot} from './native-test-harness.mjs';
import {atomicUngroup,explicitUngroup} from './ungroup-replay.mjs';
import {instrumentShell,documentBrowser} from './ungroup-trace-web.mjs';

const operation = 'scene.ungroup', symbol = 'frame::editor::editHierarchy';
const cases = {explicit:2,emptyIds:'empty',unknownGuid:'unknown',emptyGroup:0,
  repeat1:2,repeat2:2,repeat3:2,mixedTargets:null,nested:1,implicit:1};
const out = join(repoRoot,'native/build/trace');
const exe = join(out,'desktop/frame_native.exe');
const modulePath = join(out,'wasm/frame_core_io_wasm.wasm');
const fingerprint = bytes=>({bytes:Buffer.byteLength(bytes),sha256:createHash('sha256').update(bytes).digest('hex')});

async function desktop() {
  const events = [];
  let adapter;
  const api = await connectNativeBridge({executable:exe,mode:'desktop',onDiagnostic(line) {
    if (line.includes('[DX12] Adapter:')) adapter = line;
    if (!line.startsWith('[FrameNative] TRACE ')) return;
    const [,,phase,origin,...fields] = line.split(' ');
    const [tx,revision,selectionRevision,undo,objects,selected,removed,lifted] = fields.map(Number);
    events.push({phase,origin,tx,revision,selectionRevision,undo,objects,selected,removed,lifted});
  }});
  return {adapter,close:api.close,drain:()=>events.splice(0),
    call:(name,args)=>name==='api.batch' ? api.request({op:'call',tool:name,args}) : api.call(name,args),
    bypass:async()=> (await api.request({op:'testBypass'})).ok,
    unowned:async()=> (await api.request({op:'testUnowned'})).ok,
    skipPlanner:async()=>assert.ok((await api.request({op:'call',tool:operation,args:{},testSkipPlanner:true})).ok)
  };
}

// One outcome per attempted operation. A number is the expected number of
// lifted children. A rejected mixed selection must enter the shared planner.
function verify(events, {calls,atomic=false,rollback=false,early=false}) {
  const phases = atomic ? ['begin'] : [];
  for (const lifted of calls) {
    phases.push('dispatch');
    if (early) continue;
    phases.push('enter');
    if (lifted !== null) phases.push('apply',atomic?'stage':'commit');
  }
  if (atomic) phases.push(rollback?'rollback':'commit');
  assert.deepEqual(events.map(e=>e.phase),phases,'Unexpected dispatch, planner or publication sequence');
  const start = events[0], end = events.at(-1);
  let writes = 0, previous = start;
  for (const e of events) {
    assert.ok(Number.isSafeInteger(e.tx) && e.tx>0 && e.tx===start.tx,'Unowned or crossed transaction');
    assert.equal(e.origin,atomic?'api.batch':'api');
    assert.ok(Number.isSafeInteger(e.revision) && e.revision>=0);
    if (e.phase!=='rollback') assert.ok(e.revision>=previous.revision,'Revision went backwards');
    if (e.phase==='enter') {
      assert.equal(e.revision,previous.revision);
      assert.equal(e.undo,previous.undo);
      assert.equal(e.selected,previous.selected);
    }
    if (e.phase==='apply') {
      assert.equal(e.removed,1);
      assert.equal(e.lifted,calls[writes++]);
      assert.equal(e.selected,e.lifted);
    }
    assert.equal(e.objects,start.objects-(e.phase==='rollback'?0:writes),'Wrong object count');
    previous = e;
  }
  if (writes && !rollback) {
    assert.ok(end.revision>start.revision,'Commit did not advance the document revision');
    assert.equal(end.selected,calls.at(-1));
    // Both PWA and EXE merge atomic batches into one SceneStore HistoryEntry.
    assert.equal(end.undo,start.undo+1);
  } else {
    assert.equal(end.selected,start.selected);
    assert.equal(end.undo,start.undo);
    if (!writes) assert.equal(end.revision,start.revision);
  }
}

function checkerControls(events) {
  const expectFailure = (bad,pattern)=>assert.throws(()=>verify(bad,{calls:[2]}),pattern);
  for (const phase of ['dispatch','enter','apply','commit']) {
    expectFailure(events.filter(e=>e.phase!==phase),/sequence/);
    expectFailure(events.flatMap(e=>e.phase===phase?[e,e]:[e]),/sequence/);
  }
  for (const tx of [0,events[0].tx+1])
    expectFailure(events.map(e=>e.phase==='apply'?{...e,tx}:e),/transaction/);
  expectFailure(events.map(e=>({...e,revision:events[0].revision})),/did not advance/);
}

async function replay(host,backend) {
  const {call,drain} = host;
  const captures = [];
  const observations = await explicitUngroup(async(name,args)=>{
    await drain();
    try { return await call(name,args); }
    finally {
      // Validate outside the replay so assert.rejects cannot swallow a
      // broken trace when the underlying command is expected to fail.
      if (name===operation) captures.push(await drain());
      if (name==='scene.inspect') assert.deepEqual(await drain(),[],'Read changed history');
    }
  });
  const expected = Object.values(cases);
  assert.equal(captures.length,expected.length);
  const transactions = new Set();
  function check(events, spec) {
    verify(events,spec);
    assert.ok(!transactions.has(events[0].tx),'Reused transaction');
    transactions.add(events[0].tx);
  }
  for (const [i,count] of expected.entries()) {
    const early = typeof count==='string';
    // The Windows bridge resolves unknown GUIDs before CommandBus dispatch.
    if (backend==='DX12' && count==='unknown') assert.deepEqual(captures[i],[]);
    else check(captures[i],{calls:[count],early});
  }
  checkerControls(captures[0]);

  const batches = [];
  const {snapshot,initial,x,b,y} = await atomicUngroup(async(name,args)=>{
    await drain();
    const result = await call(name,args);
    if (name==='api.batch') batches.push(await drain());
    return result;
  });
  assert.equal(batches.length,2);
  const [success,rollback] = batches;
  check(success,{calls:[1,1],atomic:true});
  check(rollback,{calls:[1,null],atomic:true,rollback:true});

  // A real write via a direct host call must be observed and rejected even
  // though it gives the exact expected result and can be undone.
  async function negative(run,expectedPhases) {
    await drain();
    await run();
    const events = await drain();
    assert.deepEqual(events.map(e=>e.phase),expectedPhases);
    if (expectedPhases[0]==='enter') assert.ok(events.every(e=>e.tx===0 && e.origin==='direct'));
    const state = await snapshot();
    assert.deepEqual(state.selected,[x]);
    assert.deepEqual(state.objects.map(o=>o.hash).sort(),[b,x,y].sort());
    assert.ok(!state.objects.find(o=>o.hash===x).parent);
    assert.throws(()=>verify(events,{calls:[1]}),/sequence/);
    if (expectedPhases.includes('commit')) {
      await call('edit.history',{action:'undo'});
      assert.deepEqual(await snapshot(),initial);
    } else assert.equal(events.at(-1).undo,events[0].undo);
    return events;
  }
  const bypass = await negative(async()=>assert.ok(await host.bypass()),['enter','apply','commit']);
  const substitute = await negative(host.skipPlanner,['dispatch','apply','commit']);
  const unowned = host.unowned ? await negative(async()=>assert.ok(await host.unowned()),['enter','unowned']) : undefined;
  return {backend,adapter:host.adapter,observations,captures,success,rollback,bypass,substitute,unowned};
}

const cmake = spawnSync(join(repoRoot,'native/.toolchain/cmake/bin/cmake.exe'),['-P','native/cmake/CoreId.cmake'],
  {cwd:repoRoot,encoding:'utf8'});
assert.equal(cmake.status,0,cmake.error?.message || cmake.stderr);
const coreSourceId = cmake.stderr.trim();
assert.match(coreSourceId,/^[a-f0-9]{64}$/);
const [image,wasm,map,symbols,html,release] = await Promise.all([
  exe,modulePath,exe.replace(/\.exe$/,'.map'),modulePath+'.symbols',
  ...['index.html','Frame.exe'].map(path=>join(repoRoot,path))
].map(path=>readFile(path)));
const production = embeddedCore(html);
const shell = instrumentShell(html,wasm);
const stamp = image.readUInt32LE(image.readUInt32LE(60)+8);
assert.ok(map.subarray(0,256).includes('Timestamp is '+stamp.toString(16)+' '));
assert.match(map.toString(),/\?editHierarchy@editor@frame@@.*frame_scene:ungroup.cpp.obj/);
assert.ok(symbols.includes(symbol+'('),'Expected planner or its inlined sort helpers');
const exportsOf = bytes=>WebAssembly.Module.exports(new WebAssembly.Module(bytes)).map(e=>e.name);
const exports = exportsOf(wasm), shipped = exportsOf(production);
const probes = ['frame_test_gesture_count','frame_test_ungroup_entries','frame_test_history','frame_test_selection_applied'];
for (const name of ['frame_wasm_edit_hierarchy_v1','frame_wasm_move_rows_v1',
  'frame_wasm_order_selection_v1','frame_wasm_browser_click_v1','frame_wasm_change_parent_v1',
  'frame_wasm_browser_navigation_v1','frame_wasm_browser_marquee_v1','frame_wasm_browser_drop_zone_v1',
  'frame_wasm_write_owner_payload_v1',
  'frame_wasm_target_links_v1','frame_wasm_target_order_v2','frame_wasm_freeze_targets_v1','frame_wasm_target_orient',
  'frame_wasm_write_parents_v1','frame_wasm_write_owner_links_v1','frame_wasm_write_selection_v1',
  'frame_wasm_write_row_order_v1',
  'frame_wasm_position_v1','frame_wasm_replay_position_v1','frame_wasm_inspect_groups_v1','frame_wasm_place_hierarchy_v1',...probes]) {
  assert.ok(exports.includes(name) && symbols.includes(':'+name));
}
assert.deepEqual(exports.filter(e=>!probes.includes(e)).sort(),shipped.sort());
assert.ok(!shipped.some(e=>e.startsWith('frame_test_')));
for (const name of ['testBypass','testUnowned','testSkipPlanner'])
  assert.ok(image.includes(name) && !release.includes(name));
assert.ok(!html.includes('window.testTrace'));
const builds = Object.fromEntries(Object.entries({image,wasm,map,symbols,shell,html,release,production})
  .map(([key,value])=>[key,fingerprint(value)]));
async function run(host,backend) {
  try {
    if (backend==='DX12') assert.ok(host.adapter && !/warp|software/i.test(host.adapter));
    assert.equal((await host.call('diagnostics.frame')).coreSourceId,coreSourceId);
    const result = await replay(host,backend);
    console.log('PASS',backend,operation,'replay, atomic commit, rollback and bypass controls',host.adapter);
    return result;
  } finally {
    const exit = await host.close();
    if (backend==='DX12') assert.ok(exit.quitAcknowledged && exit.code===0,JSON.stringify(exit));
  }
}
const web = await run(await documentBrowser({shell}),'WebGPU');
const native = await run(await desktop(),'DX12');
assert.deepEqual(web.observations,native.observations);
// The unknown GUID is resolved at different boundaries, before any write.
// Ignore host-local transaction IDs, revision counters and journal depth.
const effects = events=>events.map(({phase,origin,objects,selected,removed,lifted})=>
  ({phase,origin,objects,selected,removed,lifted}));
for (const [i,events] of web.captures.entries())
  if (Object.values(cases)[i]!=='unknown') assert.deepEqual(effects(events),effects(native.captures[i]));
for (const key of ['success','rollback','bypass','substitute'])
  assert.deepEqual(effects(web[key]),effects(native[key]));
const report = {operation,symbol,coreSourceId,builds,cases:Object.keys(cases),web,native};
await writeFile(join(out,'ungroup.json'),JSON.stringify(report,null,2)+'\n');
console.log('PASS paired effects and shared source identity',coreSourceId);
