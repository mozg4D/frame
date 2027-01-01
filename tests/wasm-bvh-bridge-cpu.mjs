import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {extractFunction} from './source-extract.mjs';
import {isMainModule, printSuiteResult} from './test-policy.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';

function closedParts(buffer = new ArrayBuffer(256), start = 0) {
  const part = (T, offset, values) => {
    const view = new T(buffer, start + offset, values.length);
    view.set(values);
    return view;
  };
  const positions = part(Float32Array, 8, [0,0,0, 2,0,0, 0,2,0, 0,0,2]);
  const pack = part(Uint32Array, 72, [0,11, 1,22, 2,33, 3,44]);
  const tris = part(Uint32Array, 120, [0,2,1, 0,1,3, 0,3,2, 1,2,3]);
  const empty = new Uint32Array(0);
  return [positions, [pack,empty,pack], [tris.subarray(0,6),empty,tris.subarray(6)],
    part(Uint32Array, 192, [40,77,100]), part(Uint32Array, 216, [6,0,6])];
}

async function workerProbe(core, html) {
  const runtime = Object.create(WebAssembly), live = new Set();
  const state = {step: 0, fail: 0, grow: 0, live};
  runtime.Instance = function(mod, imports) {
    const {exports: ex} = new WebAssembly.Instance(mod, imports);
    state.ex = ex;
    return {exports: {
      ...ex,
      frame_wasm_alloc(n) {
        if (++state.step === state.fail) return 0;
        const p = ex.frame_wasm_alloc(n);
        if (p) live.add(p);
        if (state.step === state.grow) ex.memory.grow(1);
        return p;
      },
      frame_wasm_free(p) {
        if (p) assert.ok(live.delete(p), 'Unexpected BLAS input free');
        ex.frame_wasm_free(p);
      }
    }};
  };
  const self = {postMessage(result, transfer) {
    if (result.ok) assert.deepEqual(transfer, [result.nodes.buffer, result.triGeom.buffer, result.triShading.buffer]);
    state.result = result;
  }};
  const script = html.match(/<script id="frame-bvh-worker" type="text\/plain">([\s\S]*?)<\/script>/)[1];
  const create = Function('globalThis', 'Worker', 'URL', 'bvhWorkerSource',
    'let bvhWorkerURL;\n' + extractFunction(html, 'makeBVHWorker') + '\nreturn makeBVHWorker();');
  const worker = create({frameWasm: core}, class {
    constructor(blob) { this.blob = blob; }
    postMessage(data) { this.init = data; }
  }, {createObjectURL: blob => blob}, script);
  Function('self', 'WebAssembly', await worker.blob.text())(self, runtime);
  self.onmessage({data: worker.init});
  state.run = ([positions, packedNormals, renderIndices, partFaceStarts, partCounts]) => {
    state.step = 0;
    state.result = null;
    self.onmessage({data: {id: 17, positions, packedNormals, renderIndices, partFaceStarts, partCounts}});
    assert.equal(live.size, 0, 'BLAS input leaked on allocation ' + state.step);
    const {id, ok, wasmUsed, ...value} = state.result;
    assert.equal(id, 17);
    if (!ok) throw Error(value.error);
    assert.equal(wasmUsed, true);
    return value;
  };
  return state;
}

async function unavailableWorker(core, html, dense, expected) {
  const pool = html.slice(html.indexOf('  let bvhWorkerURL = null;'), html.indexOf('  // --- WGSL Shaders ---'));
  const workerScript = html.match(/<script id="frame-bvh-worker" type="text\/plain">([\s\S]*?)<\/script>/)[1];
  // Exercise the actual transfer and queue code. A failed WASM instantiation
  // returns the detached buffers to the main kernel without another readback.
  let attempts = 0, transfers = 0, retired = 0;
  class Unavailable {
    constructor() {
      attempts++;
      const target = {postMessage: (data, transfer) => {
        const reply = structuredClone(data, {transfer});
        transfers++;
        queueMicrotask(() => this.onmessage({data:reply}));
      }};
      Function('self','createWorkerWasmRuntime',workerScript)(target, () => null);
      this.target = target;
    }
    postMessage(args, transfer) {
      const data = structuredClone(args, {transfer});
      queueMicrotask(() => this.target.onmessage({data}));
    }
    terminate() { retired++; }
  }
  const start = Function('globalThis','navigator','Worker','bvhWorkerSource',pool +
    '\nreturn {run:buildBLASAsync, queue:()=>[bvhActiveWorkers,bvhWaiters.length,bvhPool.length]};');
  const scope = start({frameWasm:core},{hardwareConcurrency:2},Unavailable,workerScript);
  const first = structuredClone(dense);
  const second = structuredClone(dense);
  const [a, b] = await Promise.all([scope.run(...first,4096),scope.run(...second,4096)]);
  for (const key of Object.keys(expected)) {
    assert.deepEqual(a[key], expected[key]);
    assert.deepEqual(b[key], expected[key]);
  }
  assert.equal(first[0].byteLength,0);
  assert.ok(second[0].byteLength>0);
  assert.deepEqual([attempts,transfers,retired],[1,1,1]);
  assert.deepEqual(scope.queue(), [0,0,0]);
}

export async function wasmBVHBridgeCPU() {
  const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  const core = await loadActualBrowserFrameWasmCore(), probe = await workerProbe(core, html);
  const build = args => core.buildChildPairBLAS(...args);
  const checks = [], check = name => checks.push({name, pass: true});
  const parts = closedParts(), expected = build(parts);
  assert.equal(expected.isClosed, true);
  assert.equal(expected.inward, false);
  for (const [size,offset] of [[1e-9,0],[.125,1e5]]) {
    const p=closedParts();
    p[0]=p[0].map((v,i)=>size*v+(i%3===0?-offset:offset));
    const closed=build(p);
    assert.equal(closed.isClosed,true);
    assert.equal(closed.inward,false);
    for (const idx of p[2]) for(let i=0;i<idx.length;i+=3) [idx[i+1],idx[i+2]]=[idx[i+2],idx[i+1]];
    const inside=build(p);
    assert.equal(inside.isClosed,true);
    assert.equal(inside.inward,true);
    assert.deepEqual(probe.run(p),inside);
    p[4][2]-=3;
    p[2][2]=p[2][2].slice(0,-3);
    assert.equal(build(p).isClosed,false);
  }
  check('Tiny and translated volumes preserve their outside across reversed winding and open faces');
  assert.equal(expected.triCount, 4);
  assert.deepEqual([expected.boundsMin, expected.boundsMax], [[0,0,0],[2,2,2]]);
  const faces = Array.from({length: 4}, (_, i) => [...expected.triShading.slice(i*4, i*4+4)]).sort((a,b) => a[3]-b[3]);
  assert.deepEqual(faces, [[11,33,22,40], [11,22,44,41], [11,44,33,100], [22,33,44,101]]);
  assert.deepEqual(probe.run(parts), expected);
  assert.deepEqual(probe.run(closedParts(new SharedArrayBuffer(256))), expected);
  check('Main and worker preserve closed bounds, face bases, packed normals and empty middle parts');

  const n = 4096, pos = new Float32Array(9*n), normals = new Uint32Array(6*n), ids = new Uint32Array(3*n);
  for (let i = 0; i < n; i++) {
    const x = i % 64, y = Math.floor(i / 64);
    pos.set([x,y,0, x+.6,y,0, x,y+.7,.4], 9*i);
    for (let k = i*3; k < i*3+3; k++) {
      ids[k] = normals[2*k] = k;
      normals[2*k+1] = k+69;
    }
  }
  const dense = [pos, [normals], [ids], [1], [ids.length]], tree = build(dense);
  assert.equal(tree.triCount, n);
  assert.deepEqual(probe.run(dense), tree);
  check('The 4096-triangle worker boundary preserves all node, geometry and shading data');

  await unavailableWorker(core,html,dense,tree);
  check('An unavailable worker returns transferred geometry and releases queued builds to the main WASM kernel');

  const empty = new Uint32Array(0);
  for (const args of [[new Float32Array(0),[],[],[],[]], [parts[0],[empty],[empty],[0],[0]]]) {
    const result = build(args);
    assert.equal(result.triCount, 0);
    assert.deepEqual(probe.run(args), result);
  }
  const badCount = closedParts(), badIndex = closedParts(), badVertex = closedParts();
  badCount[4][2] = 9;
  badIndex[2][2][1] = 8;
  badVertex[1][0][4] = 5;
  for (const run of [build, probe.run]) {
    assert.throws(() => run(badCount), /part index range/);
    assert.throws(() => run(badIndex), /render index exceeds/);
    assert.throws(() => run(badVertex), /logical vertex index/);
    assert.deepEqual(run(parts), expected);
  }
  check('Empty inputs and three native rejection paths allow the next valid request');

  for (probe.fail = 1; probe.fail <= 4; probe.fail++) assert.throws(() => probe.run(parts), /WASM OOM/);
  probe.fail = 0;
  assert.deepEqual(probe.run(parts), expected);
  check('All four allocation failures release previously allocated inputs');

  const ex = probe.ex, ptr = ex.frame_wasm_alloc(256);
  assert.ok(ptr);
  try {
    for (probe.grow = 1; probe.grow <= 4; probe.grow++) {
      const bytes = new Uint8Array(ex.memory.buffer, ptr, 256).fill(0x5a);
      const input = closedParts(ex.memory.buffer, ptr), original = bytes.slice();
      assert.deepEqual(probe.run(input), expected);
      assert.deepEqual(new Uint8Array(ex.memory.buffer, ptr, 256), original);
    }
  } finally {
    ex.frame_wasm_free(ptr);
  }
  check('Heap aliases and sentinel bytes survive growth at every allocation');
  return {pass: true, checks};
}

if (isMainModule(import.meta.url)) {
  const start = performance.now();
  printSuiteResult('wasm-bvh-bridge-cpu', await wasmBVHBridgeCPU(), performance.now() - start);
}
