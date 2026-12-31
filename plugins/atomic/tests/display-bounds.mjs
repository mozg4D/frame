// Actual runtime methods with deterministic borrowed-device models. No WGSL executes here.
import assert from 'node:assert/strict';
import vm from 'node:vm';
import { readFile } from 'node:fs/promises';
import { createHash } from 'node:crypto';
import {
  extractBetween,
  extractFunction,
  extractValue,
  hasCode,
  replaceCode,
} from '../../../tests/source-extract.mjs';
import { isMainModule, runCPUSuite } from '../../../tests/test-policy.mjs';

const sha = s => createHash('sha256').update(s).digest('hex');
const plain = x => JSON.parse(JSON.stringify(x));
const f = Math.fround;
const I = () => [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];

const NEP_SHADER_TOKEN_SHA256 = '19b000138aea24d73e39a6daa611574b08bffd557e9d845436ce523c32e01114';
const NEP_MODEL_BASE64_SHA256 = '0e6f3c1c8dd10330e5ee08eee2693b2c51df3d264a92c628c7f87af62074b274';

const PHYSICS_LAYOUT_ENTRIES = Array.from({ length: 10 }, (_, binding) => ({
  binding,
  visibility: 4,
  type: binding === 6 || binding === 9
    ? 'uniform'
    : binding === 8 ? 'read-only-storage' : 'storage',
}));

const SERIAL_SIGNATURES = [
  'beginForces[]',
  'beginStep[]',
  'beginVisual[]',
  'buildDrawArgs[]',
  'buildNeighborMap[["CACHE_FORCES",0]]',
  'buildNeighborMap[["CACHE_FORCES",1]]',
  'checkRebuild[]',
  'clearGrid[]',
  'descriptors[["CACHE_FORCES",0],["INTERPOLATE_RADIAL",1]]',
  'descriptors[["CACHE_FORCES",1],["INTERPOLATE_RADIAL",1]]',
  'directedForces[["CACHE_FORCES",0],["INTERPOLATE_RADIAL",1]]',
  'directedForces[["CACHE_FORCES",1],["INTERPOLATE_RADIAL",1]]',
  'driftAtoms[]',
  'endStep[]',
  'findNeighbors[]',
  'finishKick[]',
  'finishNeighbors[]',
  'gatherChemicalCoop[["CACHE_FORCES",0],["INTERPOLATE_RADIAL",1]]',
  'gatherChemicalCoop[["CACHE_FORCES",1],["INTERPOLATE_RADIAL",1]]',
  'gatherForces[["CACHE_FORCES",0],["INTERPOLATE_RADIAL",1]]',
  'gatherForces[["CACHE_FORCES",1],["INTERPOLATE_RADIAL",1]]',
  'initRadialTable[]',
  'initialRest[]',
  'insertGrid[]',
  'visualize[]',
];

const ALL_VARIANT_SIGNATURES = [
  ...SERIAL_SIGNATURES,
  'applyForcesCoop[["CACHE_FORCES",0],["INTERPOLATE_RADIAL",1]]',
  'applyForcesCoop[["CACHE_FORCES",1],["INTERPOLATE_RADIAL",1]]',
  'descriptorsCoop[["CACHE_FORCES",0],["INTERPOLATE_RADIAL",1]]',
  'descriptorsCoop[["CACHE_FORCES",1],["INTERPOLATE_RADIAL",1]]',
  'directedForcesCoop[["CACHE_FORCES",0],["INTERPOLATE_RADIAL",1]]',
  'directedForcesCoop[["CACHE_FORCES",1],["INTERPOLATE_RADIAL",1]]',
].sort();

function wgslTokenDigest(code) {
  const noComments = code.replace(/\/\/[^\n]*/g, '');
  const tokens = noComments.match(
    /[A-Za-z_]\w*|\d+\.\d*(?:e[+-]?\d+)?|\.\d+(?:e[+-]?\d+)?|\d+e[+-]?\d+|0x[0-9a-fA-F]+u?|\d+u?|==|!=|<=|>=|<<|>>|&&|\|\||\+=|-=|\*=|\/=|&=|\|=|\^=|->|[{}()[\];,<>=!+\-*/%&|^~:@.]/gi
  ) || [];
  return sha(tokens.join(' '));
}

function assertNepShaderAndModelIdentity(source) {
  const gpuShader = vm.runInNewContext(extractValue(source, 'const GPU_SHADER ='));
  const modelBase64 = vm.runInNewContext(extractValue(source, 'const NEP89_MODEL_GZIP_BASE64 ='));
  assert.equal(wgslTokenDigest(gpuShader), NEP_SHADER_TOKEN_SHA256);
  assert.equal(sha(modelBase64), NEP_MODEL_BASE64_SHA256);
}

function nextFloat32(v, d) {
  const f32 = new Float32Array([v]), u32 = new Uint32Array(f32.buffer);
  if (!v) u32[0] = d < 0 ? 0x80000001 : 1;
  else u32[0] += v > 0 ? d : -d;
  return f32[0];
}

function createBoundsFakeDevice(elements) {
  const d = {
    features: new Set(),
    limits: { maxBufferSize: 2 ** 30, maxStorageBufferBindingSize: 2 ** 28 },
    buffers: [],
    requests: [],
    events: [],
    held: [],
    hold: false,
    rejectMap: false,
    invalidBounds: false,
    rejectCompile: false,
    failSubmit: false,
    failFinish: false,
    scopeError: null,
  };
  d.createBuffer = spec => {
    const b = {
      ...spec,
      data: new ArrayBuffer(spec.size),
      mapState: 'unmapped',
      destroyCount: 0,
      async mapAsync() {
        assert.equal(b.mapState, 'unmapped');
        if (d.rejectMap && b.label === 'Atomic bounds readback') {
          d.rejectMap = false;
          throw Error('fixture map rejected');
        }
        b.mapState = 'pending';
        if (d.hold && b.label === 'Atomic bounds readback') {
          await new Promise((resolve, reject) => d.held.push({ b, resolve, reject }));
        }
        if (b.destroyCount) throw new DOMException('destroyed', 'AbortError');
        b.mapState = 'mapped';
      },
      getMappedRange(offset = 0, size = b.size) {
        assert.equal(b.mapState, 'mapped');
        return b.data.slice(offset, offset + size);
      },
      unmap() { b.mapState = 'unmapped'; },
      destroy() {
        b.destroyCount++;
        b.mapState = 'unmapped';
        for (const p of d.held.filter(p => p.b === b)) {
          p.reject(new DOMException('destroyed', 'AbortError'));
        }
        d.held = d.held.filter(p => p.b !== b);
      },
    };
    d.buffers.push(b);
    return b;
  };
  d.release = () => {
    d.hold = false;
    for (const p of d.held.splice(0)) p.resolve();
  };
  d.createShaderModule = spec => ({ spec, getCompilationInfo: async () => ({ messages: [] }) });
  d.createComputePipelineAsync = async spec => {
    d.requests.push(spec);
    if (d.rejectCompile) {
      d.rejectCompile = false;
      throw Error('fixture compile rejected');
    }
    return {
      entry: spec.compute.entryPoint,
      getBindGroupLayout: () => ({ entry: spec.compute.entryPoint }),
    };
  };
  d.createBindGroup = spec => ({ spec });
  d.pushErrorScope = () => {};
  d.popErrorScope = async () => d.scopeError;

  const radius = elements.slice().sort((a, b) => a.type - b.type).map(e => f(0.68 * e.r));
  function reduce(entry, group) {
    const b = Object.fromEntries(group.spec.entries.map(e => [e.binding, e.resource.buffer]));
    const out = new Float32Array(b[1].data);
    const input = new Float32Array(b[entry === 'atomBounds' ? 0 : 3].data);
    const origin = entry === 'atomBounds' ? new Float32Array(b[2].data) : null;
    const stride = entry === 'atomBounds' ? 16 : 8, count = input.length / stride;
    for (let at = 0; at < out.length; at += 8) {
      out.set([Infinity, Infinity, Infinity, 0, -Infinity, -Infinity, -Infinity, 0], at);
      const end = Math.min(count, (at / 8 + 1) * 128);
      for (let i = (at / 8) * 128; i < end; i++) {
        const o = i * stride;
        if (entry === 'atomBounds') {
          const r = radius[input[o + 3] >>> 1];
          for (let k = 0; k < 3; k++) {
            const p = f(input[o + k] + origin[k]);
            out[at + k] = Math.min(out[at + k], nextFloat32(f(p - r), -1));
            out[at + 4 + k] = Math.max(out[at + 4 + k], nextFloat32(f(p + r), 1));
          }
        } else {
          for (let k = 0; k < 3; k++) {
            out[at + k] = Math.min(out[at + k], input[o + k]);
            out[at + 4 + k] = Math.max(out[at + 4 + k], input[o + 4 + k]);
          }
          out[at + 3] = Math.max(out[at + 3], input[o + 3]);
          out[at + 7] = Math.max(out[at + 7], input[o + 7]);
        }
      }
    }
    if (d.invalidBounds && out.length === 8) out[3] = 1;
  }

  d.createCommandEncoder = () => {
    const ops = [];
    return {
      copyBufferToBuffer(a, ao, b, bo, n) {
        ops.push(() => {
          assert(!a.destroyCount && !b.destroyCount, 'copy owns live buffers');
          assert(ao + n <= a.size && bo + n <= b.size);
          new Uint8Array(b.data, bo, n).set(new Uint8Array(a.data, ao, n));
          d.events.push(['copy', a.label, b.label, n]);
        });
      },
      beginComputePass() {
        let p, g;
        return {
          setPipeline(x) { p = x; },
          setBindGroup(_, x) { g = x; },
          dispatchWorkgroups(x, y = 1) {
            ops.push(() => {
              d.events.push(['dispatch', p.entry, x, y]);
              if (['atomBounds', 'mergeBounds'].includes(p.entry)) reduce(p.entry, g);
            });
          },
          end() {},
        };
      },
      finish() {
        if (d.failFinish) {
          d.failFinish = false;
          throw Error('fixture finish rejected');
        }
        return ops;
      },
    };
  };
  d.queue = {
    writeBuffer(b, offset, data) {
      assert(!b.destroyCount);
      const bytes = new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
      new Uint8Array(b.data, offset, bytes.length).set(bytes);
    },
    submit(commands) {
      if (d.failSubmit) {
        d.failSubmit = false;
        throw Error('fixture submit rejected');
      }
      for (const command of commands) {
        for (const op of command) op();
      }
      d.events.push(['submit']);
    },
    onSubmittedWorkDone: async () => {},
  };
  return d;
}

const spin = async (predicate, limit = 1000) => {
  for (let i = 0; i < limit && !predicate(); i++) await Promise.resolve();
  assert(predicate(), 'bounded async progress');
};

export async function atomicMaterialReadinessChecks({
  pluginURL = new URL('../plugin.js', import.meta.url),
  indexURL = new URL('../../../index.html', import.meta.url),
} = {}) {
  const proposed = await readFile(pluginURL, 'utf8');
  const indexSHA256 = sha(await readFile(indexURL));
  const pluginSHA256 = sha(proposed);
  const checks = [];
  const test = async (name, fn) => {
    await fn();
    checks.push({ name: 'Atomic material readiness: ' + name, pass: true });
  };

  function klass(source) {
    const classCode = extractBetween(source, 'class GPUCarbon {', 'GPUCarbon.elementTypes =');
    const C = vm.runInNewContext('(' + classCode.trim() + ')', {
      performance,
      setTimeout: callback => { callback(); return 0; },
      Float32Array, Float64Array, Uint32Array, ArrayBuffer, Map, WeakMap, Promise, Math,
      GPUShaderStage: { COMPUTE: 4 },
      GPUBufferUsage: {
        STORAGE: 1, COPY_DST: 2, COPY_SRC: 4, UNIFORM: 8,
        MAP_READ: 16, QUERY_RESOLVE: 32, INDIRECT: 64,
      },
      GPUMapMode: { READ: 1 },
    });
    C.modelLoads = 0;
    C.loadModel = async () => { C.modelLoads++; return new Float32Array(600); };
    C.elementTypes = new Map([[1, 3], [6, 0], [8, 2]]);
    return C;
  }

  function readinessDevice({ hold = false, rejectEntry = null } = {}) {
    const d = {
      features: new Set(),
      limits: { maxStorageBufferBindingSize: 2 ** 28, maxBufferSize: 2 ** 30 },
      requests: [], buffers: [], passes: [],
      submissions: 0, scopePush: 0, scopePop: 0, destroyCalls: 0, moduleInfoCalls: 0,
    };
    d.createShaderModule = descriptor => ({
      descriptor,
      getCompilationInfo: async () => { d.moduleInfoCalls++; return { messages: [] }; },
    });
    d.createBindGroupLayout = x => ({ kind: 'layout', descriptor: x });
    d.createPipelineLayout = x => ({ kind: 'pipelineLayout', descriptor: x });
    d.createBindGroup = x => ({ descriptor: x });
    d.createComputePipelineAsync = x => {
      const r = {
        entryPoint: x.compute.entryPoint,
        constants: { ...x.compute.constants },
        module: x.compute.module,
        layout: x.layout,
        settled: false,
      };
      const pipeline = { request: r };
      d.requests.push(r);
      const deferred = ['descriptorsCoop', 'directedForcesCoop', 'applyForcesCoop'].includes(r.entryPoint);
      return new Promise((resolve, reject) => {
        r.resolve = () => { r.settled = true; resolve(pipeline); };
        r.reject = e => { r.settled = true; reject(e); };
        if (rejectEntry === r.entryPoint) {
          rejectEntry = null;
          r.reject(d.failure);
        } else if (hold && deferred) {
          r.held = true;
        } else {
          r.resolve();
        }
      });
    };
    d.failure = Error('fixture native compilation failed');
    d.releaseHeld = () => {
      for (const r of d.requests) {
        if (r.held && !r.settled) r.resolve();
      }
    };
    d.createBuffer = x => {
      const b = {
        size: x.size,
        mapState: 'unmapped',
        destroyed: false,
        async mapAsync() { b.mapState = 'mapped'; },
        getMappedRange(offset = 0, size = b.size) { return new ArrayBuffer(Math.max(80, size)); },
        unmap() { b.mapState = 'unmapped'; },
        destroy() { b.destroyed = true; },
      };
      d.buffers.push(b);
      return b;
    };
    d.queue = { writeBuffer() {}, submit() { d.submissions++; }, async onSubmittedWorkDone() {} };
    d.pushErrorScope = () => { d.scopePush++; };
    d.popErrorScope = async () => { d.scopePop++; return null; };
    d.destroy = () => { d.destroyCalls++; throw Error('Borrowed device must not be destroyed'); };
    d.createCommandEncoder = () => ({
      copyBufferToBuffer() {},
      clearBuffer() {},
      beginComputePass() {
        const entries = [];
        d.passes.push(entries);
        return {
          setBindGroup() {},
          setPipeline(p) {
            assert(p && p.request?.settled, 'Only ready pipelines may be dispatched');
            entries.push(p.request.entryPoint);
          },
          dispatchWorkgroups() {},
          end() {},
        };
      },
      finish() { return {}; },
    });
    return d;
  }

  const signatures = d => d.requests
    .map(r => r.entryPoint + JSON.stringify(Object.entries(r.constants).sort()))
    .sort();
  const create = async (C, d) => C.create('fixture shader identity', d);
  async function small(C, d) {
    const g = await create(C, d);
    await g.set([
      { id: 1, z: 8, p: [0, 0, 0] },
      { id: 2, z: 1, p: [1, 0, 0] },
      { id: 3, z: 1, p: [0, 1, 0] },
    ]);
    return g;
  }
  function prepareTune(g) {
    g.n = 8192;
    g.autoTune = true;
    g.tuned = false;
    g.asleep = false;
    g.yields = 0;
    g.yieldGpuWork = async () => { g.yields++; };
    g.evaluateArgs = [];
    g.evaluate = async (...a) => { g.evaluateArgs.push(a); };
  }

  try {
    await test('Borrowed device uses the pinned solver layout, model and shader', async () => {
      const C = klass(proposed), d = readinessDevice(), g = await create(C, d);
      assert.equal(d.moduleInfoCalls, 1);
      assertNepShaderAndModelIdentity(proposed);
      assert.deepEqual(
        Array.from(g.layout.descriptor.entries, e => ({
          binding: e.binding, visibility: e.visibility, type: e.buffer.type,
        })),
        PHYSICS_LAYOUT_ENTRIES
      );
      assert.equal(g.pipelineLayout.descriptor.bindGroupLayouts[0], g.layout);
      for (const r of d.requests) {
        assert.equal(r.layout, g.pipelineLayout);
        assert.equal(r.module, g.shaderModule);
      }
      assert.equal(d.destroyCalls, 0);
    });

    await test('Small cold world prepares 25 serial/common pipelines and defers all six cooperative entries', async () => {
      const C = klass(proposed), d = readinessDevice(), g = await small(C, d);
      assert.equal(d.requests.length, SERIAL_SIGNATURES.length);
      assert.deepEqual(signatures(d), SERIAL_SIGNATURES);
      assert.equal(
        d.requests.filter(r => ['descriptorsCoop', 'directedForcesCoop', 'applyForcesCoop'].includes(r.entryPoint)).length,
        0
      );
      assert.equal(g.n, 3);
      assert.equal(g.stepsDone, 0);
      assert.equal(g.tuned, undefined);
      assert(Number.isFinite(g.pipelineCount));
      assert.equal(d.destroyCalls, 0);
    });

    await test('Deferred solver setup initializes the radial table before constraints without computing forces or neighbors', async () => {
      const C = klass(proposed), d = readinessDevice(), g = await create(C, d);
      await g.set([{ id: 1, z: 6, p: [0, 0, 0] }], 0.5, 1, { deferForces: true });
      assert.deepEqual(d.passes.flat(), ['initRadialTable']);
      assert.equal(g.dirtyPhysics, true);
      assert.equal(g.stepsDone, 0);
      await g.evaluate(true);
      assert.deepEqual(
        d.passes.flat().slice(1),
        [...g.forceSequence, 'initialRest', 'beginVisual', 'visualize', 'buildDrawArgs']
      );
    });

    await test('Two concurrent worlds share serial readiness/cache/module/layout and load model once; another device stays independent', async () => {
      const C = klass(proposed), d = readinessDevice();
      const [a, b] = await Promise.all([create(C, d), create(C, d)]);
      assert.equal(d.requests.length, SERIAL_SIGNATURES.length);
      assert.equal(C.modelLoads, 1);
      for (const key of ['variants', 'kernelLoads', 'pipelineCache', 'shaderModule', 'layout', 'pipelineLayout']) {
        assert.equal(a[key], b[key]);
      }
      assert.notEqual(a, b);
      const other = readinessDevice(), c = await create(C, other);
      assert.equal(other.requests.length, SERIAL_SIGNATURES.length);
      assert.notEqual(c.shaderModule, a.shaderModule);
      assert.notEqual(c.variants, a.variants);
    });

    await test('Per-pipeline sorted constant key preserves existing promise and native pipeline identity', async () => {
      const C = klass(proposed), d = readinessDevice(), g = await create(C, d);
      const before = d.requests.length;
      const key = 'descriptors|12:CACHE_FORCES:1;18:INTERPOLATE_RADIAL:1';
      const cached = g.pipelineCache.get(key);
      const [a, b] = await Promise.all([
        g.makePipeline('descriptors', { INTERPOLATE_RADIAL: 1, CACHE_FORCES: 1 }),
        g.makePipeline('descriptors', { CACHE_FORCES: 1, INTERPOLATE_RADIAL: 1 }),
      ]);
      assert.equal(a, b);
      assert.equal(g.pipelineCache.get(key), cached);
      assert.equal(d.requests.length, before);
    });

    await test('Small/asleep/disabled/already-tuned guard creates no cooperative pipelines or profile passes', async () => {
      for (const mutation of [g => g.n = 8191, g => g.asleep = true, g => g.autoTune = false, g => g.tuned = true]) {
        const C = klass(proposed), d = readinessDevice(), g = await small(C, d);
        prepareTune(g);
        mutation(g);
        const before = d.passes.length;
        await g.tuneKernels();
        assert.equal(d.requests.length, SERIAL_SIGNATURES.length);
        assert.equal(d.passes.length, before);
      }
    });

    await test('8192 guard awaits all six missing cooperative pipelines; profiling refreshes forces without forcing a neighbor rebuild', async () => {
      const C = klass(proposed), d = readinessDevice({ hold: true }), g = await small(C, d);
      prepareTune(g);
      const before = d.passes.length, a = g.tuneKernels(), b = g.tuneKernels();
      await spin(() => d.requests.length === ALL_VARIANT_SIGNATURES.length, 200);
      assert.equal(d.passes.length, before);
      assert.equal(g.tuned, false);
      d.releaseHeld();
      await Promise.all([a, b]);
      assert.equal(d.scopePush, d.scopePop);
      assert.equal(d.passes.length - before, 12);
      assert.equal(g.yields, 12);
      assert.deepEqual(g.evaluateArgs, [[]]);
      assert.equal(d.requests.length, ALL_VARIANT_SIGNATURES.length);
      for (const p of Object.values(g.kernelProfiles)) {
        assert.equal(p.serial.length, 2);
        assert.equal(p.cooperative.length, 2);
      }
      const phases = d.passes.slice(before);
      assert.deepEqual(phases.slice(0, 4).map(x => x[0]), ['descriptors', 'descriptorsCoop', 'descriptorsCoop', 'descriptors']);
      assert.deepEqual(phases.slice(4, 8).map(x => x[0]), ['directedForces', 'directedForcesCoop', 'directedForcesCoop', 'directedForces']);
      assert.deepEqual(
        phases.slice(8, 12).map(x => x.join(',')),
        ['gatherForces', 'gatherChemicalCoop,applyForcesCoop', 'gatherChemicalCoop,applyForcesCoop', 'gatherForces']
      );
    });

    await test('All early guards are rechecked after shared asynchronous readiness', async () => {
      for (const mutation of [g => g.n = 8191, g => g.asleep = true, g => g.autoTune = false, g => g.tuned = true]) {
        const C = klass(proposed), d = readinessDevice({ hold: true }), g = await small(C, d);
        prepareTune(g);
        const before = d.passes.length, p = g.tuneKernels();
        await spin(() => d.requests.length === ALL_VARIANT_SIGNATURES.length, 200);
        mutation(g);
        d.releaseHeld();
        await p;
        assert.equal(d.passes.length, before);
        assert.equal(g.evaluateArgs.length, 0);
      }
    });

    await test('Cross-world cooperative readiness shares six native requests; variant tables match full baseline descriptors', async () => {
      const C = klass(proposed), d = readinessDevice({ hold: true });
      const [a, b] = await Promise.all([create(C, d), create(C, d)]);
      const x = a.ensureMaterialKernels(true), y = b.ensureMaterialKernels(true);
      await spin(() => d.requests.length === ALL_VARIANT_SIGNATURES.length, 200);
      assert.equal(a.kernelLoads.nepCooperative, b.kernelLoads.nepCooperative);
      d.releaseHeld();
      await Promise.all([x, y]);
      assert.equal(d.requests.length, ALL_VARIANT_SIGNATURES.length);
      for (const v of ['cached', 'stream', 'coopCached', 'coopStream']) {
        for (const n of ['descriptors', 'directedForces', 'gatherChemical', 'gatherForces']) {
          assert(a.variants[v][n]?.request?.settled);
        }
      }
      assert.deepEqual(signatures(d), ALL_VARIANT_SIGNATURES);
      assert(Number.isFinite(a.pipelineCount) && Number.isFinite(b.pipelineCount));
    });

    await test('Rejected cooperative group clears only failed group/key; original error, no poisoned tuned flag, retry preserves successful promises', async () => {
      const C = klass(proposed), d = readinessDevice({ rejectEntry: 'descriptorsCoop' }), g = await small(C, d);
      prepareTune(g);
      const before = d.passes.length;
      await assert.rejects(g.tuneKernels(), e => e === d.failure);
      assert.equal(g.tuned, false);
      assert.equal(d.passes.length, before);
      assert.equal(g.kernelLoads.nepCooperative, undefined);
      const key = 'directedForcesCoop|12:CACHE_FORCES:1;18:INTERPOLATE_RADIAL:1';
      const good = g.pipelineCache.get(key);
      assert(good);
      await g.tuneKernels();
      assert.equal(g.tuned, true);
      assert.equal(d.requests.length, ALL_VARIANT_SIGNATURES.length + 1);
      assert.equal(g.pipelineCache.get(key), good);
      assert(Number.isFinite(g.pipelineCount));
      assert.equal(d.destroyCalls, 0);
    });

    await test('Older failed group cannot delete a replacement readiness promise', async () => {
      const C = klass(proposed), d = readinessDevice(), g = await create(C, d);
      let reject;
      const p = g.loadKernels('fixture', () => new Promise((_, r) => { reject = r; }));
      const replacement = Promise.resolve('replacement');
      g.kernelLoads.fixture = replacement;
      reject(d.failure);
      await assert.rejects(p, e => e === d.failure);
      assert.equal(g.kernelLoads.fixture, replacement);
    });

    await test('Capacity kind 16 has both serial modes ready before tuning; all tuned mode combinations retain ready stream dispatch', async () => {
      const C = klass(proposed), d = readinessDevice(), g = await small(C, d);
      await g.growCapacity(16);
      assert.equal(g.cacheForces, false);
      assert.equal(d.requests.length, SERIAL_SIGNATURES.length);
      await g.execute([...g.forceSequence, 'initialRest']);
      await g.ensureMaterialKernels(true);
      for (const cache of [true, false]) {
        for (let bits = 0; bits < 8; bits++) {
          g.cacheForces = cache;
          g.kernelModes = {
            descriptors: !!(bits & 1),
            directedForces: !!(bits & 2),
            gatherForces: !!(bits & 4),
          };
          g.configureKernels();
          await g.execute([...g.forceSequence, 'initialRest']);
          for (const name of g.forceSequence) assert(g.pipelines[name]?.request?.settled);
        }
      }
      g.cacheForces = true;
      await g.growCapacity(16);
      assert.equal(g.cacheForces, false);
      await g.execute([...g.forceSequence, 'initialRest']);
      assert.equal(d.requests.length, ALL_VARIANT_SIGNATURES.length);
      assert.equal(d.destroyCalls, 0);
    });

    await test('Actual stride growth can switch cache to stream without new compilation or missing pipeline', async () => {
      const C = klass(proposed), d = readinessDevice(), g = await small(C, d);
      g.model = new Float32Array(1);
      d.limits.maxStorageBufferBindingSize = 1300;
      d.limits.maxBufferSize = 4096;
      g.cacheForces = true;
      g.configureKernels();
      await g.growCapacity(1);
      assert.equal(g.stride, 96);
      assert.equal(g.cacheForces, false);
      assert.equal(d.requests.length, SERIAL_SIGNATURES.length);
      await g.execute([...g.forceSequence, 'initialRest']);
      assert.equal(d.destroyCalls, 0);
    });

    return {
      pass: checks.length === 13,
      checks,
      indexSHA256,
      pluginSHA256,
      scope: 'CPU fake borrowed-device readiness/dispatch contracts; no shader execution or numerical physics claim',
    };
  } catch (error) {
    return { pass: false, checks, indexSHA256, pluginSHA256, error: error.stack || String(error) };
  }
}

export async function atomicDisplayBoundsChecks({
  pluginURL = new URL('../plugin.js', import.meta.url),
  indexURL = new URL('../../../index.html', import.meta.url),
} = {}) {
  const source = await readFile(pluginURL, 'utf8');
  const html = await readFile(indexURL, 'utf8');
  const checks = [], timings = [], witnesses = {};
  const elements = JSON.parse(extractValue(source, 'const ELEMENTS ='));
  const shader = extractBetween(source, 'const ATOMIC_BOUNDS_SHADER', 'class GPUCarbon {');
  const previewSource = extractFunction(source, 'preview');

  function runtime(d, override = source) {
    const klass = extractBetween(override, 'class GPUCarbon {', 'GPUCarbon.elementTypes =');
    const env = {
      performance, DOMException, setTimeout, console,
      Float32Array, Float64Array, Uint32Array, ArrayBuffer, Map, WeakMap, Set, Promise, Math,
      ELEMENTS: elements, device: d,
      GPUBufferUsage: { STORAGE: 1, COPY_DST: 2, COPY_SRC: 4, UNIFORM: 8, MAP_READ: 16, INDIRECT: 32 },
      GPUMapMode: { READ: 1 },
      GPUShaderStage: { COMPUTE: 4 },
    };
    vm.createContext(env);
    vm.runInContext(
      `${shader}\n${klass};\nGPUCarbon.elementTypes = new Map(ELEMENTS.map(e => [e.z, e.type]));\nglobalThis.C = GPUCarbon;\n${previewSource};\nglobalThis.preview = preview;`,
      env
    );
    return env;
  }

  const atoms = (n = 3) => Array.from({ length: n }, (_, i) => ({
    id: i + 1,
    z: [6, 55, 1][i % 3],
    p: [i * 2 - 5, Math.sin(i) * 7, i * 3 + 2],
    v: [0, 0, 0],
  }));
  const start = async (n = 3, override = source) => {
    const d = createBoundsFakeDevice(elements), e = runtime(d, override);
    const g = await e.preview(atoms(n), new e.C(d));
    return { d, e, g };
  };
  const statePositions = g => {
    const data = new Float32Array(g.buffers[0].data);
    return Array.from({ length: g.n }, (_, i) => Array.from(data.subarray(16 * i, 16 * i + 3)));
  };
  function move(d, g, delta) {
    g.prepareDisplayWrite();
    const a = new Float32Array(g.buffers[0].data);
    for (let i = 0; i < g.n; i++) {
      for (let k = 0; k < 3; k++) a[16 * i + k] = f(a[16 * i + k] + delta[k]);
    }
  }
  const test = async (name, fn) => {
    try {
      await fn();
      checks.push({ name, pass: true });
    } catch (error) {
      checks.push({ name, pass: false, error: error.stack });
    }
  };

  await test('Source binds fresh owner bounds, excludes row-only bounds, and preserves default editor bounds', () => {
    const editorBlock = extractBetween(source, 'E.register({', 'context.operations.register(');
    const hookExpr = extractValue(editorBlock, 'bounds:');
    const node = { type: 'atomic', nativeHash: 'a' }, row = { type: 'atomic_fixed' };
    const fresh = { min: [1, 2, 3], max: [4, 5, 6] }, author = { min: [-1, -2, -3], max: [0, 0, 0] };
    const worlds = new Map([['a', { gpu: { displayBounds: fresh } }]]);
    const fn = new Function(
      'find', 'worlds', 'bounds', 'isRow', 'rowBounds',
      'return ' + hookExpr
    )(h => (h === 'a' ? node : row), worlds, () => author, n => n.type === 'atomic_fixed', () => author);
    assert.equal(fn('a', true), fresh);
    assert.equal(fn('a'), author);
    assert.equal(fn('r', true), false);
    assert.equal(fn('r'), author);
    worlds.clear();
    assert.equal(fn('a', true), false);
    witnesses.hook = sha(hookExpr);
  });

  await test('GPU reduction has hierarchical bounded storage, radius parity and outward Float32 boundaries', () => {
    assert(hasCode(shader, 'Math.fround(.68*e.r)'));
    for (const text of ['@workgroup_size(128)', 'kind=u32(atoms[i].p.w)>>1u', 'down(lo.x)', 'up(hi.x)', 'mergeBounds', 'b.lo.w=1.']) {
      assert(shader.includes(text), text);
    }
    assert(hasCode(source, 'size:32,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ'));
    assert(!shader.includes('NEP') && !shader.includes('atomicAdd'));
    for (const n of [1, 128, 129, 1_048_576, 10_000_000]) {
      let count = Math.ceil(n / 128), bytes = 48, levels = 0;
      while (true) {
        bytes += count * 32;
        levels++;
        if (count === 1) break;
        count = Math.ceil(count / 128);
      }
      assert(bytes < Math.ceil(n / 128) * 33 + 128);
      witnesses['storage' + n] = { bytes, levels, lazyEditAtomBytes: n * 64 };
    }
  });

  await test('Initial preview has exactly one atom array; initial GPU bounds enclose all current species radii', async () => {
    const { d, g } = await start(257);
    assert.equal(g.buffers[0], g.displayAtoms);
    assert.equal(g.residentBytes, g.stateBytes + 96 + g.boundsState.bytes);
    assert.equal(d.buffers.filter(b => b.size === g.stateBytes).length, 1);
    const local = statePositions(g);
    for (let i = 0; i < g.n; i++) {
      for (let k = 0; k < 3; k++) {
        const p = f(local[i][k] + f(g.origin[k]));
        const r = f(0.68 * elements.find(e => e.z === g.atoms[i].z).r);
        assert(g.displayBounds.min[k] <= p - r && g.displayBounds.max[k] >= p + r);
      }
    }
    assert(Object.isFrozen(g.displayBounds) && Object.isFrozen(g.displayBounds.min));
    g.release();
  });

  await test('Held reduction leaves old displayed positions, bounds and serial together; commit replaces them together', async () => {
    const { d, g } = await start();
    const oldBox = g.displayBounds, oldSerial = g.displaySerial;
    const oldBytes = Buffer.from(g.displayAtoms.data).toString('hex');
    const oldCount = d.buffers.length;
    move(d, g, [100, -300, 5000]);
    assert.notEqual(g.buffers[0], g.displayAtoms);
    assert.equal(d.buffers.length, oldCount + 1);
    d.hold = true;
    const p = g.publishDisplaySnapshot();
    await spin(() => d.held.length === 1);
    assert.equal(g.displayBounds, oldBox);
    assert.equal(g.displaySerial, oldSerial);
    assert.equal(Buffer.from(g.displayAtoms.data).toString('hex'), oldBytes);
    d.release();
    await p;
    assert.notEqual(g.displayBounds, oldBox);
    assert.equal(g.displaySerial, oldSerial + 1);
    assert.notEqual(Buffer.from(g.displayAtoms.data).toString('hex'), oldBytes);
    const count = d.buffers.length, positions = Buffer.from(g.displayAtoms.data).toString('hex');
    g.prepareDisplayWrite();
    assert.equal(d.buffers.length, count);
    assert.equal(Buffer.from(g.displayAtoms.data).toString('hex'), positions);
    witnesses.motion = { before: oldBox, after: g.displayBounds };
    g.release();
    assert(d.buffers.every(b => b.destroyCount === 1));
  });

  await test('Twenty repeated edited publications reuse bounded scratch and working arrays; do not mutate authoring atom positions', async () => {
    const { d, g } = await start(513), author = plain(g.atoms);
    move(d, g, [1, 2, 3]);
    await g.publishDisplaySnapshot();
    const count = d.buffers.length, bytes = g.residentBytes, t = performance.now();
    for (let i = 0; i < 20; i++) {
      move(d, g, [i * 0.01, -0.2, 0.3]);
      await g.publishDisplaySnapshot();
      assert.equal(d.buffers.length, count);
      assert.equal(g.residentBytes, bytes);
    }
    assert.deepEqual(plain(g.atoms), author);
    timings.push({ name: '20 fake-device 513-atom publication lifecycle operations', ms: performance.now() - t, budgetMs: 2000 });
    assert(timings.at(-1).ms < 2000);
    g.release();
  });

  await test('Invalid reduction or rejected map retains the entire last successful snapshot', async () => {
    for (const key of ['invalidBounds', 'rejectMap']) {
      const { d, g } = await start();
      const old = g.displayBounds, serial = g.displaySerial;
      const bytes = Buffer.from(g.displayAtoms.data).toString('hex');
      move(d, g, [0, 0, 9000]);
      d[key] = true;
      await assert.rejects(g.publishDisplaySnapshot(), /bounds|map rejected/i);
      assert.equal(g.displayBounds, old);
      assert.equal(g.displaySerial, serial);
      assert.equal(Buffer.from(g.displayAtoms.data).toString('hex'), bytes);
      assert.equal(g.boundsState.read.mapState, 'unmapped');
      d[key] = false;
      await g.publishDisplaySnapshot();
      assert(g.displayBounds.max[2] > 9000);
      g.release();
    }
  });

  await test('Retirement during held map rejects stale publication and releases each owned buffer once', async () => {
    const { d, g } = await start();
    move(d, g, [0, 0, 9000]);
    d.hold = true;
    const p = g.publishDisplaySnapshot();
    await spin(() => d.held.length === 1);
    g.release();
    await assert.rejects(p, e => e.name === 'AbortError');
    assert.equal(g.displayBounds, null);
    assert.equal(g.displayAtoms, null);
    assert.equal(g.boundsState, null);
    assert(d.buffers.every(b => b.destroyCount === 1));
  });

  await test('Failed replacement preview leaves the previous owner snapshot alive and paired', async () => {
    const { d, e, g } = await start();
    const box = g.displayBounds, buffer = g.displayAtoms, serial = g.displaySerial;
    d.rejectMap = true;
    await assert.rejects(e.preview(atoms(4), g), /map rejected/);
    assert.equal(g.displayBounds, box);
    assert.equal(g.displayAtoms, buffer);
    assert.equal(g.displaySerial, serial);
    assert.equal(buffer.destroyCount, 0);
    assert(hasCode(source, 'const prior=w.gpu;w.gpu=await preview(atoms,prior);prior.release();'));
    g.release();
    assert(d.buffers.every(b => b.destroyCount === 1));
  });

  await test('Rejected compilation does not poison the per-device cache; retirement during compile cannot allocate later', async () => {
    const d = createBoundsFakeDevice(elements), e = runtime(d), g = new e.C(d);
    g.n = 3;
    g.stateBytes = 192;
    d.rejectCompile = true;
    await assert.rejects(g.prepareDisplayBounds(), /compile rejected/);
    assert.equal(g.boundsState, undefined);
    await g.prepareDisplayBounds();
    assert(g.boundsState);
    g.releaseDisplayBounds();
    const other = new e.C(d);
    other.n = 2;
    const pending = other.prepareDisplayBounds();
    other.releaseDisplayBounds();
    await assert.rejects(pending, x => x.name === 'AbortError');
    assert.equal(other.boundsState, null);
    assert(d.buffers.every(b => b.destroyCount === 1));
  });

  await test('Copy encoding/submission exceptions retain the old display pair and clean newly allocated destinations', async () => {
    for (const key of ['failFinish', 'failSubmit']) {
      const { d, g } = await start();
      const box = g.displayBounds, serial = g.displaySerial;
      const bytes = Buffer.from(g.displayAtoms.data).toString('hex');
      move(d, g, [0, 0, 2000]);
      const state = await g.prepareDisplayBounds();
      const encoder = d.createCommandEncoder();
      g.encodeDisplayBounds(encoder, state);
      d.queue.submit([encoder.finish()]);
      const next = await g.readDisplayBounds(state);
      d[key] = true;
      assert.throws(() => g.commitDisplayBounds(state, next), /fixture/);
      assert.equal(g.displayBounds, box);
      assert.equal(g.displaySerial, serial);
      assert.equal(Buffer.from(g.displayAtoms.data).toString('hex'), bytes);
      g.release();
    }
  });

  await test('Actual solver execute shares the metadata and bounds fence, with no early display publication', async () => {
    const { d, e, g } = await start();
    move(d, g, [0, 0, 4000]);
    g.trackDisplayBounds = true;
    g.buffers[4] = d.createBuffer({ size: 64 });
    g.buffers[6] = d.createBuffer({ size: 96 });
    g.packetUniform = d.createBuffer({ size: 96 });
    g.readback = d.createBuffer({ size: 80 });
    g.dispatchWork = () => {};
    const old = g.displayBounds, serial = g.displaySerial;
    d.hold = true;
    const pending = e.C.prototype.execute.call(g, [], true);
    await spin(() => d.held.length === 1);
    assert.equal(g.displayBounds, old);
    assert.equal(g.displaySerial, serial);
    d.release();
    await pending;
    assert(g.displayBounds.max[2] > 4000);
    assert.equal(g.displaySerial, serial + 1);
    g.packetUniform.destroy();
    g.readback.destroy();
    g.release();
  });

  await test('Intermediate solver work leaves the last display intact and publication copies only mapped live bonds', async () => {
    const d = createBoundsFakeDevice(elements), { C } = runtime(d), g = new C(d);
    g.n = 3;
    g.stateBytes = 64 * g.n;
    g.bcap = 24;
    g.trackDisplayBounds = true;
    g.buffers = Array.from({ length: 7 }, (_, i) =>
      d.createBuffer({ label: 'solver ' + i, size: [g.stateBytes, 16, 16, 16, 64, 16 * g.bcap, 96][i] })
    );
    g.radialTable = g.buffers[3];
    g.drawArgs = d.createBuffer({ size: 16 });
    g.packetUniform = d.createBuffer({ size: 96 });
    g.readback = d.createBuffer({ size: 80 });
    g.dispatchWork = () => {};
    new Uint8Array(g.buffers[5].data).fill(1);
    await g.execute([], false);
    assert.equal(g.displaySerial, undefined);
    assert.equal(g.boundsState, undefined);
    new Uint32Array(g.buffers[4].data)[4] = 2;
    new Uint32Array(g.drawArgs.data).set([6, 2, 0, 0]);
    await g.execute([]);
    assert.equal(g.displaySerial, 1);
    assert.deepEqual(Array.from(new Uint32Array(g.displayArgs.data)), [6, 2, 0, 0]);
    assert.deepEqual(d.events.filter(e => e[0] === 'copy' && e[1] === 'solver 5').map(e => e[3]), [32]);
    assert(new Uint8Array(g.displayBonds.data).subarray(0, 32).every(v => v === 1));
    assert(new Uint8Array(g.displayBonds.data).subarray(32).every(v => v === 0));
    g.bondCount = g.bcap + 1;
    await g.publishDisplaySnapshot();
    assert.deepEqual(d.events.filter(e => e[0] === 'copy' && e[1] === 'solver 5').map(e => e[3]), [32, 16 * g.bcap]);
    g.release();
    assert(d.buffers.every(b => b.destroyCount === 1));
  });

  await test('Solver guard/error cannot publish an unvalidated bounds snapshot', async () => {
    const { d, e, g } = await start();
    move(d, g, [0, 0, 4000]);
    g.trackDisplayBounds = true;
    g.buffers[4] = d.createBuffer({ size: 64 });
    new Uint32Array(g.buffers[4].data)[0] = 2;
    g.buffers[6] = d.createBuffer({ size: 96 });
    g.packetUniform = d.createBuffer({ size: 96 });
    g.readback = d.createBuffer({ size: 80 });
    g.dispatchWork = () => {};
    const old = g.displayBounds, serial = g.displaySerial;
    await assert.rejects(e.C.prototype.execute.call(g, [], true), /guard 2/);
    assert.equal(g.displayBounds, old);
    assert.equal(g.displaySerial, serial);
    assert.equal(g.boundsState.read.mapState, 'unmapped');
    g.packetUniform.destroy();
    g.readback.destroy();
    g.release();
  });

  const {loadActualBrowserFrameWasmCore} = await import('../../../tests/wasm-browser-core.mjs');
  const FrameWasmCore = await loadActualBrowserFrameWasmCore();
  function clipRuntime({
    box, matrix = I(), hidden = false, disabled = false,
    kind = 'atomic', otherHook = null, sourceHTML = html, view = 0,
  } = {}) {
    const n = { nativeHash: 'a', type: kind, visible: !hidden, enabled: !disabled };
    const v = { bounds: { min: [-1, -1, -1], max: [1, 1, 1] }, enabledAffectsVisibility: false };
    const owner = {
      viewport: v,
      editor: { bounds: otherHook || ((_, clipping) => (clipping ? box : { min: [-2, -2, -2], max: [2, 2, 2] })) },
    };
    const env = {
      frameNavigation: null, navigationScene: null, flushReplicaPublication: () => false,
      Float32Array, Math, nodes: [n],
      FramePlugins: { owner: () => owner, dispatch: (_, h) => owner.editor.bounds(h) },
      objectWorld: () => matrix,
      helperShown: () => n.visible,
      lightShown: () => n.enabled || v.enabledAffectsVisibility === false,
      frameSoloContains: () => true,
      scene: { meshes: [], boundsMin: [-1, -1, -1], boundsMax: [1, 1, 1], center: [0, 0, 0], scale: 1 },
      splineDisplays: new Map(), renderClipCache: null, poseEpoch: 0,
      viewIndex: view, yaw: 0, pitch: 0, cameraRoll: 0, orbitOffset: [0, 0, 0],
      frameViewKind: i => (i >= 4 ? 0 : i),
      movingMeshes: () => null, replicaDisplay: () => null, splineShown: () => false, splineBounds: () => null,
      panX: 0, panY: 0, zoom: 1,
      canvas: { clientWidth: 100, getBoundingClientRect: () => ({ left: 0, top: 0, width: 100, height: 100 }) },
      perspectiveFov: 90, cameraFocal: () => 1, inverseView: p => p,
      renderer: { boxSelection: null },
      elementMode: 'object', shadingMode: 'solid', elementIds: { object: 0 }, FrameWasmCore, shadingInfo: () => FrameWasmCore.viewShading(0),
    };
    vm.createContext(env);
    for (const [a, b] of [
      ['function createFrameNodeLookup(', 'const frameNodeByReference'],
      ['function pluginViewport(', 'async function preparePluginViewport('],
      ['function rotatePoint(', 'function projectOrbitPoint('],
      ['function clippingPlanes(', 'function cameraFrame('],
      ['function cameraRay(', 'function normalizedBox('],
      ['function cameraUniform(', 'function orthoGridData('],
    ]) {
      vm.runInContext(extractBetween(sourceHTML, a, b), env);
    }
    vm.runInContext(extractFunction(sourceHTML, 'transformedBox'), env);
    return env;
  }

  await test('Transformed moving live boxes extend far; stale authoring and omitted-owner negative controls both fail', async () => {
    const { d, g } = await start(), stale = g.displayBounds;
    const matrix = [1.3, 0.2, -0.4, 0, -0.5, -2.1, 0.7, 0, 0.8, 0.3, 3.2, 0, 100, -200, 300, 1];
    move(d, g, [120, -80, 5000]);
    await g.publishDisplaySnapshot();
    const e = clipRuntime({ box: g.displayBounds, matrix });
    const bad = clipRuntime({ box: stale, matrix });
    const removed = clipRuntime({
      box: g.displayBounds, matrix,
      sourceHTML: replaceCode(html, 'add(pluginBounds(n.nativeHash,n,true));', '{};'),
    });
    const good = Array.from(e.clippingPlanes());
    assert(good[1] > bad.clippingPlanes()[1] * 5);
    assert(good[1] > removed.clippingPlanes()[1] * 5);
    const raw = e.pluginBounds('a', e.nodes[0], true);
    for (const z of [raw.min[2], raw.max[2]]) assert(3.2 + z < good[1]);
    assert.deepEqual(Array.from(e.cameraRay(50, 50).clip), good);
    assert.equal(e.cameraUniform(100, 100)[25], f(good[1]));
    witnesses.transformed = {
      matrix, good,
      stale: Array.from(bad.clippingPlanes()),
      omitted: Array.from(removed.clippingPlanes()),
    };
    g.release();
  });

  await test('Clipping purpose uses GPU Float32 affine frames plus derived error; default editor transforms remain exact legacy behavior', () => {
    const box = { min: [-9, -7, -6], max: [3, 8, 12] };
    const matrix = [1.00000003, 0.7, -0.9, 0, 2.3, -4.7, 0.11, 0, -0.8, 0.6, 1.9, 0, 1e8 + 0.25, -2e7 - 0.3, 3e7 + 0.5, 1];
    const e = clipRuntime({ box, matrix }), b = e.pluginBounds('a', e.nodes[0], true);
    for (let i = 0; i < 1000; i++) {
      const p = box.min.map((x, k) => x + (box.max[k] - x) * (((i * (k * 17 + 31)) % 997) / 997));
      for (let k = 0; k < 3; k++) {
        const gpu = f(f(f(f(matrix[k]) * f(p[0])) + f(f(matrix[4 + k]) * f(p[1]))) + f(f(matrix[8 + k]) * f(p[2])));
        const final = f(gpu + f(matrix[12 + k]));
        assert(final >= b.min[k] && final <= b.max[k]);
      }
    }
    assert.deepEqual(
      plain(e.pluginBounds('a', e.nodes[0])),
      plain(e.transformedBox({ min: [-2, -2, -2], max: [2, 2, 2] }, matrix))
    );
  });

  await test('Hidden owner is excluded; green-disabled visible Atomic still contributes; empty owner/rows use explicit false', () => {
    const box = { min: [-1, -1, 20000], max: [1, 1, 20010] };
    const visible = clipRuntime({ box }), hidden = clipRuntime({ box, hidden: true });
    const disabled = clipRuntime({ box, disabled: true });
    const empty = clipRuntime({ box: false }), row = clipRuntime({ box: false, kind: 'atomic_fixed' });
    assert(visible.clippingPlanes()[1] > 20000);
    assert.deepEqual(Array.from(disabled.clippingPlanes()), Array.from(visible.clippingPlanes()));
    assert.deepEqual(Array.from(hidden.clippingPlanes()), Array.from(empty.clippingPlanes()));
    assert.deepEqual(Array.from(row.clippingPlanes()), Array.from(empty.clippingPlanes()));
    const bad = clipRuntime({
      box, hidden: true,
      sourceHTML: replaceCode(html, 'pluginViewport(n)&&pluginShown(n)', 'pluginViewport(n)'),
    });
    assert(bad.clippingPlanes()[1] > 20000);
  });

  await test('Other plugin bounds hooks retain null fallback and ordinary default semantics', () => {
    const fallback = clipRuntime({ otherHook: () => null });
    const dynamic = { min: [0, 0, 15000], max: [1, 1, 15001] };
    const custom = clipRuntime({ otherHook: () => dynamic });
    assert(fallback.pluginBounds('a', fallback.nodes[0], true));
    assert(custom.clippingPlanes()[1] > 15000);
    assert.deepEqual(plain(custom.pluginBounds('a')), plain(custom.transformedBox(dynamic, I())));
  });

  await test('Original close/inside-camera geometry and behind-camera guide policy survive Atomic box replacement', () => {
    for (const box of [{ min: [-0.01, -0.01, 0], max: [0.01, 0.01, 0] }, { min: [-0.01, -0.01, -0.01], max: [0.01, 0.01, 0.01] }]) {
      const e = clipRuntime({ box });
      e.orbitOffset = [0, 0, box.min[2] === 0 ? 3.15 : 3.199];
      const witness = box.min[2] === 0 ? 0.05 : 0.001, p = e.clippingPlanes();
      assert(p[0] < witness && p[1] > 1000);
      for (const view of [0, 7]) {
        e.viewIndex = view;
        assert.equal(e.cameraUniform(100, 100)[24], f(e.clippingPlanes()[0]));
      }
    }
    const behind = clipRuntime({ box: { min: [-1, -1, -100], max: [1, 1, -90] } });
    assert(behind.clippingPlanes()[0] > 0 && behind.clippingPlanes()[1] > 1000);
  });

  await test('Navigation clips cached metadata only, even with million-atom metadata; no CPU atom scan/readback/allocation', async () => {
    const { d, g } = await start(), e = clipRuntime({ box: g.displayBounds });
    const count = d.buffers.length, events = d.events.length;
    g.n = 1_048_576;
    Object.defineProperty(g, 'atoms', { get() { throw Error('No atom reads in navigation'); } });
    const t = performance.now();
    for (let i = 0; i < 10000; i++) e.clippingPlanes();
    const ms = performance.now() - t;
    timings.push({ name: '10000 clipping evaluations using cached Atomic metadata', ms, budgetMs: 1800 });
    assert(ms < 1800);
    assert.equal(d.buffers.length, count);
    assert.equal(d.events.length, events);
    g.release();
  });

  await test('Source negative controls detect early copy, in-place preview edit, missing radius and unguarded commit', () => {
    const assertPolicy = s => {
      assert(hasCode(s, 'if(displayState)this.encodeDisplayBounds(end,displayState);else if(publish)this.publishDisplay(end);'));
      assert(hasCode(s, 'if(displayState)this.commitDisplayBounds(displayState,displayBounds,this.bondCount);'));
      assert(hasCode(s, 'g.prepareDisplayWrite();const matrix='));
      assert(hasCode(s, 'g.prepareDisplayWrite();fixedPipeline'));
      assert(hasCode(s, 'await g.publishDisplaySnapshot(e)'));
      assert(hasCode(s, 'this.boundsState!==state||(this.displayGeneration||0)!==state.generation'));
      assert(hasCode(s, 'Math.fround(.68*e.r)'));
    };
    assertPolicy(source);
    for (const [a, b] of [
      ['if(displayState)this.encodeDisplayBounds(end,displayState);else if(publish)this.publishDisplay(end);', 'if(publish)this.publishDisplay(end);'],
      ['g.prepareDisplayWrite();const matrix=', 'const matrix='],
      ['g.prepareDisplayWrite();fixedPipeline', 'fixedPipeline'],
      ['await g.publishDisplaySnapshot(e)', 'g.publishDisplay(e)'],
      ['this.boundsState!==state||(this.displayGeneration||0)!==state.generation', 'false'],
      ['Math.fround(.68*e.r)', '0'],
    ]) {
      const bad = replaceCode(source, a, b, { all: true });
      assert.notEqual(bad, source);
      assert.throws(() => assertPolicy(bad));
    }
  });

  await test('Behavioral source negative: removing lazy separation exposes changed atoms behind unchanged bounds during a held map', async () => {
    const needle = 'if(!this.preview||this.buffers[0]!==this.displayAtoms)return;';
    const broken = replaceCode(source, needle, 'return; ' + needle);
    const { d, g } = await start(3, broken), box = g.displayBounds;
    const bytes = Buffer.from(g.displayAtoms.data).toString('hex');
    move(d, g, [0, 0, 4000]);
    d.hold = true;
    const pending = g.publishDisplaySnapshot();
    await spin(() => d.held.length === 1);
    assert.equal(g.displayBounds, box);
    assert.notEqual(Buffer.from(g.displayAtoms.data).toString('hex'), bytes, 'Negative must expose the stale-bound display');
    d.release();
    await pending;
    g.release();
  });

  await test('Behavioral source negative: publishing before the solver fence exposes a mismatched serial and box', async () => {
    const needle = 'if(displayState)this.encodeDisplayBounds(end,displayState);else if(publish)this.publishDisplay(end);';
    const broken = replaceCode(source, needle, 'if(publish)this.publishDisplay(end);if(displayState)this.encodeDisplayBounds(end,displayState);');
    const { d, e, g } = await start(3, broken);
    move(d, g, [0, 0, 4000]);
    g.trackDisplayBounds = true;
    g.buffers[4] = d.createBuffer({ size: 64 });
    g.buffers[6] = d.createBuffer({ size: 96 });
    g.packetUniform = d.createBuffer({ size: 96 });
    g.readback = d.createBuffer({ size: 80 });
    g.dispatchWork = () => {};
    const box = g.displayBounds, serial = g.displaySerial;
    d.hold = true;
    const pending = e.C.prototype.execute.call(g, [], true);
    await spin(() => d.held.length === 1);
    assert.equal(g.displayBounds, box);
    assert(g.displaySerial > serial, 'Negative must publish before bounds');
    d.release();
    await pending;
    g.packetUniform.destroy();
    g.readback.destroy();
    g.release();
  });

  await test('NEP shader, model, persistence paths and picking/raster sphere math remain unchanged; native replicas remain mesh/curve-only', async () => {
    assertNepShaderAndModelIdentity(source);
    const reducer = extractBetween(source, 'async prepareDisplayBounds()', 'releaseRetired()');
    assert(!/record\(|setRecord|snapshotAll|readAtoms|val\(n,\s*P\)/.test(reducer));
    const render = extractValue(source, 'const RENDER_SHADER =');
    assert(render.includes('let radius=palette[i].w') && render.includes('if(depth<camera.clip.x||depth>camera.clip.y)'));
    assert(hasCode(source, 'data.set(view.camera,0)') && hasCode(html, 'camera:Array.from(new Float32Array(cameraUniform('));
    const replicas = extractFunction(html, 'syncReplicas');
    assert(hasCode(replicas, 'curveSources=') && !replicas.includes('renderPluginViewports'));
  });

  return {
    pass: checks.every(c => c.pass),
    status: 'CPU lifecycle/math/source only; native WGSL/rendering/performance UNRUN',
    indexSHA256: sha(html),
    pluginSHA256: sha(source),
    checks,
    timings,
    witnesses,
  };
}

if (isMainModule(import.meta.url)) {
  await runCPUSuite('atomic-bounds-cpu', [
    { id: 'atomicMaterialReadinessCPU', run: () => atomicMaterialReadinessChecks() },
    { id: 'atomicDisplayBoundsCPU', run: () => atomicDisplayBoundsChecks() },
  ], { cli: true, reportFile: 'atomic-bounds-cpu.json' });
}
