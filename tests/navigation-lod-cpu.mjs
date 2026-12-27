import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import vm from 'node:vm';
import {extractFunction} from './source-extract.mjs';
import {isMainModule} from './test-policy.mjs';

// Use a manual clock so a slow test machine cannot turn a held drag into
// released input. Actual browser presentation is covered by navigationLod.
export async function navigationLodCPU() {
  const source = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  const begin = source.indexOf('function createFrameMeter(');
  const code = ['draw', 'requestPatchLodFrame'].map(n => extractFunction(source, n, begin)).join('\n');
  const checks = [];
  function fixture() {
    let now = 100;
    const timers = [], frames = [];
    const gpu = {device: {queue: {onSubmittedWorkDone: () => Promise.resolve()}}};
    const space = {lodMotionUntil: 220};
    const env = {
      performance: {now: () => now}, scene: space, renderer: gpu, patchLodDelay: 120,
      surfaceProbeUI: {}, single: true, viewRevision: 0, splineLoadBatch: false,
      cameraFrameRequested: false, sceneFrameDirty: false, pendingFrame: null,
      drag: {navigated: true}, touchNavigation: null, wheelBusy: false,
      setTimeout(fn, ms) { timers.push({fn, at: now + ms}); return timers.length; },
      FrameViewWindows: {size: 0, frame: fn => frames.push(fn)},
    };
    vm.runInNewContext(code, env);
    return {env, space, gpu, timers, frames,
      request: () => env.requestPatchLodFrame(gpu, space, 120),
      advance(t) {
        now = t;
        while (timers.length && timers[0].at <= t) timers.shift().fn();
      }};
  }
  const check = (name, run) => { run(fixture()); checks.push({name, pass: true}); };
  for (const cause of ['scene', 'device', 'retired']) {
    check('No scheduled draw after replacing ' + cause, ({env, gpu, request, advance, frames}) => {
      request();
      if (cause === 'scene') env.scene = {};
      if (cause === 'device') env.renderer = {};
      if (cause === 'retired') gpu.dead = true;
      advance(240);
      assert.equal(frames.length, 0);
    });
  }
  check('Only the last motion deadline is observed', ({space, request, advance, frames, timers}) => {
    request();
    space.lodMotionUntil = 320;
    request();
    assert.equal(timers.length, 1);
    advance(240);
    assert.equal(frames.length, 0);
    advance(320);
    assert.equal(frames.length, 1);
    assert.equal(space.lodFrameTimer, 0);
  });
  check('Camera settlement does not create input or force a geometry draw',
    ({env, space, request, advance, frames}) => {
      request();
      advance(220);
      assert.equal(frames.length, 1);
      assert.equal(space.lodMotionUntil, 220, 'A held pointer must not rearm motion');
      assert.equal(env.sceneFrameDirty, false);
    });
  const queue = extractFunction(source, 'runFastPatchLodQueue', begin);
  async function build(mode, interrupt, phase = 'upload') {
    const {env, gpu, space, frames, timers} = fixture();
    const fp = {mode, fullLod: 8, controlStamp: 7, autoLod: true, lods: new Map()};
    const mesh = {fastPatch: fp, buffers: []}, buffer = {}, released = [], errors = [];
    let scans = 0;
    space.meshes = [...Array(255).fill({}), mesh];
    for (const op of ['indexOf','includes']) space.meshes[op] = function(value) {
      scans++;
      return Array.prototype[op].call(this,value);
    };
    space.lodMotionUntil = 0;
    const change = step => { if (step === phase) interrupt({env, gpu, space, fp, mesh}); };
    Object.assign(env, {
      drag: null, pendingWheel: null, heldPointers: new Set(), gizmoSession: null, editDrag: null,
      fastPatchFullLodLocks: 0, splineLoadFinalizing: false, fastPatchLodTimer: 0, fastPatchLodBusy: false,
      fastPatchLodBuilding: new WeakSet(), fastPatchLodPending: new Map([[fp, {gpu, space, mesh, slot: 255, level: 2}]]),
      compileFastPatchTopology() { return {}; },
      async buildFastPatchLodGPU() { change('upload'); return {buffers: [buffer]}; },
      writeFastPatchInfo() {}, dispatchFastPatchLod() {},
      async computeFastPatchNormals(_gpu, _mesh, _lod, current) { change('normals'); return current(); },
      releaseGPU: b => released.push(b), editError: e => errors.push(e), scheduleFastPatchLodFlush() {}
    });
    vm.runInContext(queue, env);
    await env.runFastPatchLodQueue();
    assert.equal(env.fastPatchLodBusy, false);
    assert.equal(env.fastPatchLodBuilding.has(fp), false);
    return {env, space, fp, mesh, buffer, released, errors, frames, timers, scans};
  }
  for (const [cause, interrupt, phase] of [
    ['scene replacement', ({env}) => { env.scene = {}; }],
    ['renderer replacement', ({env}) => { env.renderer = {}; }],
    ['device retirement', ({gpu}) => { gpu.dead = true; }],
    ['owner removal', ({space}) => { space.meshes = []; }],
    ['topology replacement', ({fp}) => { fp.lods = new Map(); }],
    ['control edit', ({fp}) => { fp.controlStamp++; }, 'normals'],
    ['disabled LOD', ({fp}) => { fp.autoLod = false; }, 'normals']
  ]) {
    const result = await build(phase ? 'cad' : 'organic', interrupt, phase);
    assert.deepEqual(result.errors, [], cause);
    assert.equal(result.fp.lods.size, 0, cause);
    assert.deepEqual(result.mesh.buffers, [], cause);
    assert.deepEqual(result.released, [result.buffer], cause);
    checks.push({name: 'Retire an unfinished tier after ' + cause, pass: true});
  }
  const resumed = await build('cad', ({env, space}) => {
    env.drag = {navigated: true};
    space.lodMotionUntil = 200;
  }, 'normals');
  assert.equal(resumed.scans, 0, 'Unchanged slot does not scan all meshes');
  const moved = await build('cad', ({space}) => space.meshes.reverse());
  assert.equal(moved.scans, 1, 'Refresh the slot once if the owner moved');
  assert.equal(moved.fp.lods.get(2).controlStamp, 7);
  assert.deepEqual(moved.released, []);
  checks.push({name: 'Check the retained slot and follow a reordered owner', pass: true});
  assert.equal(resumed.fp.lods.get(2).controlStamp, 7);
  assert.deepEqual(resumed.mesh.buffers, [resumed.buffer]);
  assert.equal(resumed.frames.length, 0, 'Do not redraw for a ready tier during motion');
  assert.equal(resumed.timers.length, 1);
  assert.deepEqual(resumed.released, []);
  checks.push({name: 'Continuing input reuses a ready tier after motion settles', pass: true});
  const failed = await build('cad', () => { throw Error('Simulated normals failure'); }, 'normals');
  assert.equal(failed.errors[0]?.message, 'Simulated normals failure');
  assert.equal(failed.fp.lods.size, 0);
  assert.deepEqual(failed.released, [failed.buffer]);
  checks.push({name: 'Release staging buffers after a normals failure', pass: true});

  const wire = extractFunction(source, 'applyFastPatchWireTable', begin);
  for (const active of [false, true]) {
    const {env, gpu} = fixture();
    const prior = {size: 16}, next = {}, freed = [];
    const lod = {edgeCounts: [4], triangleCount: 2, triWireFlags: [0, 0],
      splineLineStream: {}, splineWireEdges: prior, buffers: [prior]};
    const shown = active ? lod : {splineWireEdges: {}};
    const mesh = {buffers: [prior], splineWireEdges: shown.splineWireEdges,
      fastPatch: {activeLod: 8, lods: new Map([[8, shown]])}};
    const visible = mesh.splineWireEdges;
    let retired = 0, groups = 0;
    Object.assign(env, {
      splineLineStreams: new WeakMap(), makeGPUBuffer: () => next, GPUBufferUsage: {},
      releaseGPU: b => freed.push(b), writeBufferChunked() {},
      meshRenderGroups: () => groups++, retireOrderedReplicas: () => retired++
    });
    vm.runInContext(wire, env);
    env.applyFastPatchWireTable(gpu, mesh, lod, {wireTable: new Uint32Array(8), wireSlots: []});
    assert.equal(lod.splineWireEdges, next);
    assert.equal(mesh.splineWireEdges, active ? next : visible);
    assert.deepEqual(freed, [prior]);
    assert.equal(groups, Number(active));
    assert.equal(retired, Number(active));
    assert.equal(mesh.splineWireRevision || 0, Number(active));
    checks.push({name: 'Only a bound wire table invalidates occurrences, active=' + active, pass: true});
  }
  return {pass: true, checks};
}

if (isMainModule(import.meta.url)) {
  const {checks} = await navigationLodCPU();
  console.log('PASS navigation-lod-cpu (' + checks.length + ' checks)');
}
