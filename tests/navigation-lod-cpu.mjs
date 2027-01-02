import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import vm from 'node:vm';
import {extractFunction} from './source-extract.mjs';
import {isMainModule} from './test-policy.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';

// Use a manual clock so a slow test machine cannot turn a held drag into
// released input. Actual browser presentation is covered by navigationLod.
export async function navigationLodCPU() {
  const source = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  const begin = source.indexOf('function createFrameMeter(');
  const code = ['holdSceneFrame', 'draw', 'requestPatchLodFrame'].map(n => extractFunction(source, n, begin)).join('\n');
  const checks = [];
  function fixture() {
    let now = 100;
    const timers = [], frames = [];
    const gpu = {device: {queue: {onSubmittedWorkDone: () => Promise.resolve()}}};
    const space = {lodMotionUntil: 220};
    const env = {
      performance: {now: () => now}, scene: space, renderer: gpu, patchLodDelay: 120,
      surfaceProbeUI: {}, single: true, viewRevision: 0, splineLoadBatch: false, splineRecordBatch:null,
      cameraFrameRequested: false, sceneFrameDirty: false, pendingFrame: null,
      frameBatchContext: null, frameControlTurn: null, navigationScene: null, navigationRevision: 0,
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
  check('A control turn holds geometry until it settles and still permits navigation',
    ({env, request, advance, frames}) => {
      env.frameControlTurn = {};
      env.draw();
      assert.equal(frames.length, 0);
      assert.equal(env.sceneFrameDirty, true);
      request();
      advance(220);
      assert.equal(frames.length, 1);
      assert.equal(env.cameraFrameRequested, true);
    });
  check('A release hides the temporary pose from queued and new navigation frames',
    ({env, frames}) => {
      let renders=0;
      env.renderFrame=()=>{ ++renders; };
      env.draw(false,false,true);
      assert.equal(frames.length,1);
      env.frameControlTurn=-1;
      frames.shift()();
      assert.equal(renders,0);
      env.draw();
      env.draw(false,false,true);
      assert.equal(frames.length,0);
      env.frameControlTurn=0;
      env.draw(false);
      assert.equal(frames.length,1);
      frames.shift()();
      assert.equal(renders,1);
    });
  check('A grouped batch records one deferred draw for all mutations', ({env, frames}) => {
    env.frameBatchContext = {groupPresentation: true};
    env.draw();
    env.draw();
    assert.equal(env.frameBatchContext.drawRequested, true);
    assert.equal(frames.length, 0);
    env.frameBatchContext = null;
    env.draw();
    assert.equal(frames.length, 1);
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
      FrameWasmCore: {compileFastPatchTopology() { return {}; }},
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
  const FrameWasmCore = await loadActualBrowserFrameWasmCore();
  for (const active of [false, true]) {
    const {env, gpu} = fixture();
    const prior = {size:20, words:Uint32Array.of(1,2,5,10,1)}, next = {}, freed = [];
    const lod = {maskWords:5, cageEdgeIds:['a','b'], cageSubEdgeRefs:Uint32Array.of(0,0,1,7),
      splineLineStream:{}, splineWireEdges:prior, buffers:[prior]};
    const shown = active ? lod : {splineWireEdges: {}};
    const mesh = {buffers: [prior], splineWireEdges: shown.splineWireEdges,
      fastPatch: {activeLod: 8, lods: new Map([[8, shown]])}};
    const visible = mesh.splineWireEdges;
    let retired = 0, groups = 0, copied = 0;
    const upload = (dst, offset, values) => dst.words.set(values,offset/4);
    gpu.device.createCommandEncoder = () => ({
      copyBufferToBuffer(old,src,dst,at,n) {
        assert.equal(old,prior);
        assert.equal(dst,next);
        assert.deepEqual([src,at,n],[4,4,16]);
        upload(dst,at,old.words.subarray(src/4,(src+n)/4));
      },
      finish:()=>({})
    });
    gpu.device.queue = {writeBuffer:upload, submit(){copied++}};
    Object.assign(env, {
      FrameWasmCore, splineLineStreams: new WeakMap(), makeGPUBuffer: (_, {size}) => Object.assign(next,{size,words:new Uint32Array(size/4)}),
      GPUBufferUsage: {}, releaseGPU:b=>freed.push(b), writeBufferChunked(_, ...args){upload(...args)},
      meshRenderGroups: () => groups++, retireOrderedReplicas: () => retired++
    });
    vm.runInContext(wire, env);
    const display = {wireTable:new Uint32Array(4*8), wireSlots:[2,0,1,3],
      ranges:new Map([['a',{line:0,length:6}],['b',{line:12,length:12}]])};
    display.wireTable[7]=97;
    env.splineLineStreams.set(prior,lod.splineLineStream);
    env.applyFastPatchWireTable(gpu,mesh,lod,display);
    assert.equal(env.splineLineStreams.get(prior),lod.splineLineStream,'A borrowed mask keeps its ordered stream');
    assert.equal(env.splineLineStreams.get(next),lod.splineLineStream);
    assert.deepEqual(Array.from(next.words.subarray(0,8)),[7,2,5,10,1,3,4,3]);
    assert.deepEqual(next.words.subarray(8),display.wireTable);
    display.wireSlots[3]=0;
    env.applyFastPatchWireTable(gpu,mesh,lod,display);
    assert.deepEqual(Array.from(next.words.subarray(0,8)),[7,2,5,10,1,3,1,3]);
    assert.equal(copied,1);
    assert.equal(lod.splineWireEdges, next);
    assert.equal(mesh.splineWireEdges, active ? next : visible);
    assert.deepEqual(freed, [prior]);
    assert.equal(groups, Number(active));
    assert.equal(retired, Number(active));
    assert.equal(mesh.splineWireRevision || 0, Number(active));
    checks.push({name: 'Only a bound wire table invalidates occurrences, active=' + active, pass: true});
  }
  const lineSource = extractFunction(source, 'allocateDrawBinding', begin)+extractFunction(source, 'nativeSurfaceLineRow', begin);
  function lineFixture() {
    const writes = [], retired = [], allocations = [], groups = [];
    const pipeline = {getBindGroupLayout: () => ({})};
    const device = {
      limits:{minUniformBufferOffsetAlignment:256},
      queue: {writeBuffer: (buffer, offset, bytes) => writes.push({buffer, offset, data: [...bytes]})},
      createBindGroup(desc) { groups.push(desc); return desc; }
    };
    const gpu = {device, dummyTexture: {view: {}}, dummyReadBuffer: {}, dummyBuffer: {}};
    const state = {pipeline}, mesh = {objectFrame: {}, buffers: [], edgeCounts: [12],
      positions: {}, indices: {}, normals: {}, lines: {}, renderIndices: {}, count: 36, vertexCount: 8};
    const env = {
      GPUBufferUsage: {UNIFORM: 1, COPY_DST: 2},
      releaseGPU: b => { if(b.destroy) b.destroy(); else retired.push(b); },
      makeGPUBuffer: (device,desc) => {
        const buffer = {device,...desc};
        allocations.push(buffer);
        return buffer;
      }
    };
    vm.runInNewContext(lineSource, env);
    const render = (owner = mesh, part = owner) => env.nativeSurfaceLineRow(gpu, state, owner, part);
    return {gpu, state, mesh, writes, retired, allocations, groups, render,env};
  }
  {
    const {mesh, writes, retired, allocations, groups, render} = lineFixture();
    const owners = Array.from({length: 264}, () => ({...mesh, buffers: [], objectFrame: {}}));
    const uniforms = owners.map(m => render(m).counts);
    assert.equal(new Set(uniforms).size, owners.length);
    for (const [j, triangles] of [3, 12, 3, 12].entries()) {
      const positions = {}, lines = {};
      for (const [i, m] of owners.entries()) {
        Object.assign(m, {count: triangles * 3, faceBase: triangles * i, positions, lines});
        const row = render(m);
        assert.equal(row.counts, uniforms[i]);
        assert.equal(row.group.entries[0].resource.buffer, positions);
        assert.equal(row.group.entries[1].resource.buffer, lines);
        assert.equal(row.group.entries[3].resource, uniforms[i]);
        assert.equal(writes.at(-1).offset,uniforms[i].offset);
        assert.equal(writes.at(-1).buffer,uniforms[i].buffer);
        assert.deepEqual(writes.at(-1).data, [triangles * i + 1,0,12,triangles,0,0,0,0]);
        assert.equal(render(m), row);
      }
      assert.equal(writes.length, (j + 2) * owners.length);
    }
    assert.equal(allocations.length, Math.ceil(owners.length/256));
    assert.equal(new Set(uniforms.map(b=>[allocations.indexOf(b.buffer),b.offset].join(':'))).size,owners.length);
    assert.equal(groups.length, writes.length);
    assert.deepEqual(retired, []);
    checks.push({name: 'Preserve private line counts across 264 occurrence tier changes', pass: true});
  }
  {
    const {gpu, state, mesh, writes, render} = lineFixture();
    let row = render();
    for (const change of [() => mesh.normals = {}, () => mesh.splineWireEdges = {},
      () => gpu.dummyTexture.view = {}, () => state.pipeline = {...state.pipeline}]) {
      change();
      const next = render();
      assert.notEqual(next.group, row.group);
      assert.equal(next.counts, row.counts);
      assert.equal(writes.length, 1);
      row = next;
    }
    state.depthGuard = true;
    mesh.splineHighlightActive = true;
    mesh.faceBase = 900;
    assert.equal(render().group, row.group);
    assert.deepEqual(writes.at(-1).data, [901,0,12,12,0,1,0,1]);
    checks.push({name: 'Rebind replaced line inputs and update IDs, guard and highlight independently', pass: true});
  }
  for (const cause of ['owner', 'device', 'retired', 'paged']) {
    const {gpu, mesh, render, retired} = lineFixture();
    const row = render();
    let next;
    if (cause === 'owner') {
      next = render({...mesh, buffers: []});
      assert.deepEqual(retired, []);
      assert.equal(render(), row);
    } else if (cause === 'paged') {
      mesh.paged = true;
      mesh.positions = {view: {}};
      const part = {edgeCount: 4, normals: {}, renderIndices: {}, lines: {}, count: 12, faceStart: 4};
      next = render(mesh, part);
      const updated = render(mesh, {...part, lines: {}});
      assert.equal(updated.counts, next.counts);
      assert.equal(updated.group.entries[4].resource, mesh.positions.view);
      assert.notEqual(updated.group, next.group);
    } else {
      if (cause === 'device') gpu.device = {...gpu.device};
      if (cause === 'retired') mesh.buffers = [];
      mesh.lines = {};
      next = render();
      assert.equal(next.counts.page.device, gpu.device);
      assert.deepEqual(retired, cause === 'device' ? [row.counts.buffer] : []);
    }
    assert.notEqual(next.counts, row.counts);
    checks.push({name: 'Isolate native line uniforms across a change of ' + cause, pass: true});
  }
  {
    const {gpu, mesh, render, allocations, retired} = lineFixture();
    const row = render();
    const create = gpu.device.createBindGroup;
    gpu.device.createBindGroup = () => { throw Error('Assembly failure'); };
    mesh.lines = {};
    assert.throws(() => render(), /Assembly failure/);
    assert.deepEqual(retired, []);
    gpu.device = {...gpu.device};
    assert.throws(() => render(), /Assembly failure/);
    assert.deepEqual(retired, [allocations[1]]);
    assert.deepEqual(mesh.buffers, [row.counts]);
    assert.equal(mesh.nativeSurfaceLines, row);
    gpu.device.createBindGroup = create;
    assert.notEqual(render().counts, row.counts);
    assert.deepEqual(retired, [allocations[1], row.counts.buffer]);
    checks.push({name: 'Failed group assembly preserves the live line uniform until retry', pass: true});
  }
  const groupSource = extractFunction(source, 'meshRenderGroups', begin);
  function groupFixture() {
    const groups = [], pipeline = {getBindGroupLayout: () => ({})};
    const gpu = {pipeline, edgePipeline: {...pipeline}, dummyTexture: {view: {}}, meshModeBuffer: {},
      device: {createBindGroup(desc) { groups.push(desc); return desc; }}};
    const mesh = {objectFrame: {}, drawIds: new Map([[0, {}]]), connected: {flags: {}}};
    const tier = () => ({positions: {}, indices: {}, normals: {}, renderIndices: {}, splineWireEdges: {}});
    const env = {poseUniform() {}};
    vm.runInNewContext(groupSource, env);
    const bind = (lod, viewOnly = true) => {
      Object.assign(mesh, lod);
      env.meshRenderGroups(gpu, mesh, viewOnly);
      return [mesh.shadingBindGroup, mesh.edgeBindGroup];
    };
    const a = tier(), b = tier(), c = tier();
    return {gpu, mesh, groups, a, b, c, bind};
  }
  {
    const {gpu, mesh, groups, a, b, c, bind} = groupFixture();
    const [light, wire] = bind(a, false);
    const [far] = bind(b);
    assert.notEqual(far, light);
    for (let i = 0; i < 10; ++i) {
      const near = bind(a);
      assert.equal(near[0], light);
      assert.equal(near[1], wire);
      assert.equal(bind(b)[0], far);
    }
    assert.equal(groups.length, 4);
    bind(c);
    bind(a);
    assert.equal(groups.length, 8, 'Retain at most one previous tier per occurrence');
    assert.equal(gpu.meshRenderGroupStates.get(mesh).previous.previous, null);
    bind(c, false);
    bind(a);
    assert.equal(groups.length, 12, 'Only view changes may reuse the previous tier');
    checks.push({name: 'Alternate two live patch bind group pairs with a bounded cache', pass: true});
  }
  for (const key of ['positions', 'indices', 'renderIndices', 'splineWireEdges', 'normals',
    'frame', 'flags', 'base', 'mode', 'view', 'pipeline', 'edgePipeline', 'device', 'shading', 'edge']) {
    const {gpu, mesh, groups, a, b, bind} = groupFixture();
    const [oldShade, oldEdge] = bind(a);
    bind(b);
    if (key in a) a[key] = {};
    else if (key === 'frame') mesh.objectFrame = {};
    else if (key === 'flags') mesh.connected.flags = {};
    else if (key === 'base') mesh.drawIds.set(0, {});
    else if (key === 'view') gpu.dummyTexture.view = {};
    else if (key === 'mode') gpu.meshModeBuffer = {};
    else if (key === 'shading' || key === 'edge') mesh[key + 'BindGroup'] = {};
    else gpu[key] = {...gpu[key]};
    const [shade, edge] = bind(a);
    assert.notEqual(shade, oldShade);
    assert.notEqual(edge, oldEdge);
    assert.equal(groups.length, 6);
    assert.equal(shade.entries.find(e => e.binding === 4).resource.buffer, mesh.connected.flags);
    assert.equal(shade.entries.find(e => e.binding === 8).resource, mesh.drawIds.get(0));
    checks.push({name: 'Reject a stale previous tier after replacing ' + key, pass: true});
  }
  {
    const {gpu, mesh, groups, a, b, c, bind} = groupFixture();
    const [near] = bind(a), [far] = bind(b);
    const create = gpu.device.createBindGroup;
    let calls = 0;
    gpu.device.createBindGroup = desc => {
      if (++calls === 2) throw Error('Edge failure');
      return create(desc);
    };
    assert.throws(() => bind(c), /Edge failure/);
    assert.equal(mesh.shadingBindGroup, far);
    assert.equal(bind(a)[0], near);
    assert.equal(groups.length, 5);
    checks.push({name: 'An interrupted replacement keeps both valid tier groups', pass: true});
  }
  {
    const {gpu, mesh, render, writes, groups, env} = lineFixture();
    env.poseUniform=()=>{};
    Object.assign(gpu, {pipeline: {getBindGroupLayout: () => ({})},
      edgePipeline: {getBindGroupLayout: () => ({})}, meshModeBuffer: {}});
    Object.assign(mesh, {connected: {flags: {}}});
    vm.runInNewContext(groupSource, env);
    const near = {positions: {}, lines: {}, count: 144}, far = {positions: {}, lines: {}, count: 36};
    const bind = (tier, base) => {
      Object.assign(mesh, tier, {faceBase: base});
      env.meshRenderGroups(gpu, mesh, true);
      return render();
    };
    const a = bind(near, 100), b = bind(far, 50);
    for (const [tier, row, base] of [[near, a, 100], [far, b, 50], [near, a, 120]]) {
      const current = bind(tier, base);
      assert.equal(current.group, row.group);
      assert.equal(current.counts, a.counts);
      assert.deepEqual(writes.at(-1).data, [base+1,0,12,tier.count / 3,0,0,0,0]);
    }
    assert.equal(groups.length, 6);
    assert.equal(writes.length, 5);
    far.lines = {};
    assert.notEqual(bind(far, 80).group, b.group);
    assert.equal(groups.length, 7);
    env.releaseGPU(a.counts);
    mesh.buffers = [];
    const current=bind(near,80);
    assert.notEqual(current.group,a.group);
    assert.equal(mesh.shadingBindGroup.entries.find(e=>e.binding===8).resource,current.counts);
    assert.notEqual(bind(far, 80).counts, b.counts);
    assert.equal(groups.length, 13);
    checks.push({name: 'Reuse exact native lines without replaying old face ranges or retired counts', pass: true});
  }
  return {pass: true, checks};
}

if (isMainModule(import.meta.url)) {
  const {checks} = await navigationLodCPU();
  console.log('PASS navigation-lod-cpu (' + checks.length + ' checks)');
}
