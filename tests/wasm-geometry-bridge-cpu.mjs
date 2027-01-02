import assert from 'node:assert/strict';
import {readFileSync, readdirSync} from 'node:fs';
import {embeddedCore} from '../tools/embedded-core.mjs';
import {loadFrameWasm} from '../native/wasm/frame_wasm_loader.mjs';
import {isMainModule, printSuiteResult} from './test-policy.mjs';
import {createActualBrowserFrameWasmBridge, loadActualBrowserFrameWasmBridge, measureParts} from './wasm-browser-core.mjs';

// The standalone linker emits no Emscripten JS fixups. Every i32 address
// needs unsigned interpretation before arithmetic, including worker aliases.
function checkAddresses(html, core) {
  const dir = new URL('../native/wasm/', import.meta.url);
  const symbols = readdirSync(dir).filter(f => f.endsWith('.cpp')).flatMap(file =>
    [...readFileSync(new URL(file, dir), 'utf8').matchAll(/FRAME_WASM_EXPORT\s+[^;(]*\*\s*(frame_wasm_\w+)\s*\(/g)].map(m => m[1]));
  assert.ok(symbols.includes('frame_wasm_alloc') && symbols.includes('frame_wasm_bytes_ptr'));
  const aliases = [...html.matchAll(new RegExp('\\b([A-Za-z_]\\w*):\\s*ex\\.(?:'+symbols.join('|')+')\\b(?!\\s*\\()', 'g'))];
  const calls = symbols.concat(aliases.map(m => 'api\\.'+m[1]));
  for (const match of html.matchAll(new RegExp('\\b(?:'+calls.join('|')+')\\s*\\(', 'g'))) {
    let p = match.index + match[0].length, depth = 1;
    for (; depth && p < html.length; ++p) {
      if (html[p] === '(') depth++;
      else if (html[p] === ')') depth--;
    }
    // A direct unsigned word index also removes the sign bit. Restrict it
    // to aligned structs read through Uint32Array, never byte pointers.
    const words = /^frame_wasm_browser_(?:click|navigation)_v1\($/.test(match[0]);
    assert.match(html.slice(p,p+12), words ? /^\s*>>>\s*2\b/ : /^\s*>>>\s*0\b/,
                 match[0]+' returns a signed i32');
    if (words) {
      const name = html.slice(match.index - 26, match.index).match(/const (\w+)=ex\.$/)?.[1];
      assert.ok(name && html.slice(p,p+244).includes('memU32['+name+']'));
      const high = (2 ** 31 + 16) | 0;
      assert.equal((high >>> 2) * Uint32Array.BYTES_PER_ELEMENT, 2 ** 31 + 16);
    }
  }
  assert.equal(/\((?:raw|\w+Ptr)\s*\+\s*\d+\)\s*&\s*~/.test(html), false);

  // Model the upper half with a tiny buffer, leaving the actual JS binding
  // untouched. Its offsets (including WASI writes) must be unsigned.
  const memory = {buffer:new ArrayBuffer(128)}, base = 2 ** 31, high = n => (base+n)|0;
  const offset = p => {
    assert.ok(p >= base && p < base + memory.buffer.byteLength);
    return p - base;
  };
  const Bytes = new Proxy(Uint8Array,{construct(target,args) {
    if (args[0] === memory.buffer) args[1] = offset(args[1]);
    return Reflect.construct(target,args);
  }});
  class View extends DataView {
    setUint32(p,...args) { super.setUint32(offset(p),...args); }
    setBigUint64(p,...args) { super.setBigUint64(offset(p),...args); }
  }
  let wasi;
  const runtime = {Instance:class {
    constructor(_module,imports) {
      wasi = imports.wasi_snapshot_preview1;
      this.exports = {memory,frame_wasm_alloc:()=>high(16),frame_wasm_bytes_len:()=>3,
        frame_wasm_bytes_ptr:()=>high(16),frame_wasm_bytes_free(){},
        frame_wasm_last_error_ptr:()=>high(16),frame_wasm_last_error_len:()=>3};
    }
  }};
  const worker = new Function('WebAssembly','Uint8Array','DataView',
    core.workerRuntimeSource()+';return createWorkerWasmRuntime({})')(runtime,Bytes,View);
  const data = Uint8Array.of(65,66,67);
  assert.equal(worker.alloc(data), base+16);
  assert.deepEqual(worker.takeBytes(1), data);
  assert.equal(worker.err(), 'ABC');
  wasi.fd_write(0,0,0,high(24));
  wasi.environ_sizes_get(high(28),high(32));
  wasi.clock_time_get(1,0,high(40));
}

function checkMemorySection(bytes) {
  let pos = 8;
  const read = () => {
    let value = 0, scale = 1;
    while (pos < bytes.length) {
      const byte = bytes[pos++];
      value += (byte & 127) * scale;
      if (byte < 128) return value;
      scale *= 128;
    }
    throw Error('Truncated WASM size');
  };
  while (pos < bytes.length) {
    const section = bytes[pos++], length = read();
    if (section === 5) {
      assert.equal(read(), 1);
      assert.equal(read(), 1);
      read();
      assert.equal(read(), Math.floor(0xffffffff / 65536));
      return;
    }
    pos += length;
  }
  assert.fail('Missing WASM memory declaration');
}

// Interpose on JS-facing allocations only. The shipped module still executes every kernel.
async function allocatorProbe() {
  const live = new Set(), runtime = Object.create(WebAssembly);
  const state = {step: 0, fail: 0, grow: 0, live, leases: new Set(), packets: []};
  runtime.instantiate = async (mod, imports) => {
    const {exports: ex} = await WebAssembly.instantiate(mod, imports);
    state.ex = ex;
    const capture = fn => (handle, p, n) => {
      state.packets.push(new Uint8Array(ex.memory.buffer, p, n).slice());
      if (state.packets.length === state.fault) throw Error('Kernel fault');
      const h = fn(handle, p, n);
      if (state.growBetween) ex.memory.grow(1);
      return h;
    };
    return {exports: {
      ...ex,
      frame_wasm_spline_samples_v1(p,rows,kind,out,capacity) {
        const n=ex.frame_wasm_spline_samples_v1(p,rows,kind,out,capacity);
        if(kind===0&&state.knotBatches){state.knotBatches.push(rows);ex.memory.grow(1);}
        if(kind&&state.sampleBatches){state.sampleBatches.push(rows);ex.memory.grow(1);}
        return n;
      },
      frame_wasm_clearance_plan_v1(p,n) {
        const h = ex.frame_wasm_clearance_plan_v1(p,n) >>> 0;
        if (h) {
          assert.ok(!state.leases.has(h));
          state.leases.add(h);
          if (state.growBetween) ex.memory.grow(1);
        }
        return h;
      },
      frame_wasm_clearance_measure_v1: capture(ex.frame_wasm_clearance_measure_v1),
      frame_wasm_bytes_free(h) {
        state.leases.delete(h >>> 0);
        ex.frame_wasm_bytes_free(h);
      },
      frame_wasm_alloc(size) {
        if (++state.step === state.fail) return 0;
        const p = ex.frame_wasm_alloc(size);
        if (p) live.add(p);
        if (state.step === state.grow) ex.memory.grow(1);
        return p;
      },
      frame_wasm_free(p) {
        if (p) assert.ok(live.delete(p), 'Unexpected free');
        ex.frame_wasm_free(p);
      }
    }};
  };
  Object.assign(state, await createActualBrowserFrameWasmBridge(runtime));
  assert.equal(live.size, 0);
  return state;
}

// Exercise the shipped editor bridge, including the serialized worker factory.
export async function wasmGeometryBridgeCPU() {
  const {core,measureClearance: measure} = await loadActualBrowserFrameWasmBridge(), checks = [];
  const loader = await loadFrameWasm(core.compiledModule());
  const check = name => checks.push({name, pass: true});
  const html = readFileSync(new URL('../index.html', import.meta.url), 'utf8');
  checkAddresses(html, core);
  checkMemorySection(embeddedCore(html));
  check('Standalone wasm32 uses all addressable pages and unsigned offsets across worker and host bindings');
  const identity = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
  const a = {
    id: 'AΩ', worldMatrix: identity,
    positions: Float32Array.of(999, -100,0,-5, 100,0,-5, 100,0,5, -100,0,5, 999).subarray(1, 13),
    indices: Uint32Array.of(999, 0,1,2, 0,2,3, 999).subarray(1, 7)
  };
  const b = {
    id: 'β', positions: Float32Array.of(-5,0,-100, 5,0,-100, 5,0,100, -5,0,100), indices: Uint32Array.of(0,1,2, 0,2,3),
    worldMatrix: [2,0,0,0, 0,2,0,0, 0,0,2,0, 0,4.5,0,1]
  };
  const options = {direction: [0,1,0], hasSweep: true, travelMin: 1, travelMax: 10, clearanceMargin: 1, tolerance: 1e-5};
  const near = (value, expected) => assert.ok(Math.abs(value - expected) < 1e-5, String(value));
  const query = (op, first, opts = {}) => measureParts(op, opts,
    [{meshes: first}, {meshes: [b]}], !!opts.direction);
  const other = (await createActualBrowserFrameWasmBridge(WebAssembly, html, core.compiledModule())).measureClearance;
  const shiftedMesh = {...a, worldMatrix: identity.slice()};
  shiftedMesh.worldMatrix[13] = 1;
  for (const mode of ['constructor','toString','__proto__','unknown','projection\0']) {
    const invalid=measure.plan({mode});
    assert.deepEqual(invalid,{status:2,error:'mode must be all, projection, closest or swept'});
  }
  const gap = query(measure, [shiftedMesh]);
  assert.deepEqual(query(other, [shiftedMesh]), gap);
  assert.ok(!gap.closest.intersecting && gap.closest.pairsChecked === 1);
  near(gap.distance, 3.5);
  assert.equal(gap.distanceMeters, gap.distance * .001);
  assert.equal(gap.distanceMm, gap.distance);
  assert.deepEqual([gap.a, gap.b], [gap.closest.pointA, gap.closest.pointB].map(v => v.map(x => x * .001)));
  near(gap.closest.pointA[1], 1);
  near(gap.closest.pointB[1], 4.5);
  assert.deepEqual([gap.closest.fromId, gap.closest.toId, gap.closest.occurrenceA, gap.closest.occurrenceB],
    [a.id, b.id, a.id+'#0', b.id+'#0']);
  assert.ok(!('gap' in gap) && !('sweep' in gap));
  for (const id of ['ascii\0tail','a'.repeat(20),'a'.repeat(21),'A\ufeff\u{1f680}','\ufeffΩ','Ω'.repeat(2049)]) {
    const row=query(measure,[{...a,id},{...shiftedMesh,id}]).closest;
    assert.deepEqual([row.fromId,row.occurrenceA],[id,id+'#1']);
  }
  check('Closest points preserve shifted subarrays, scale, Unicode and occurrence identity');
  const {sweep} = query(measure, [a], options);
  assert.deepEqual(query(other, [a], options).sweep, sweep);
  assert.ok(sweep.valid && !sweep.clear && sweep.firstContact.hit && sweep.minClearance.hit);
  assert.deepEqual([sweep.travelMin, sweep.travelMax, sweep.clearanceMargin], [1, 10, 1]);
  near(sweep.firstContact.travel, 3.5);
  near(sweep.minClearance.travel, 4.5);
  assert.deepEqual([sweep.firstContact.fromOccurrence, sweep.firstContact.toOccurrence], [a.id+'#0', b.id+'#0']);
  check('Swept contact uses the requested direction, range, margin and tolerance');
  for (const extra of [
    {excludedIds: [b.id]},
    {excludedPairTuples: [[a.id,b.id]], excludedPairRaw: [b.id + '|' + a.id]}
  ]) {
    const out = query(measure,[a],{...options,...extra});
    assert.ok(!('closest' in out) && !('distance' in out));
    assert.deepEqual([out.sweep.valid,out.sweep.pairsChecked,out.sweep.excludedPairs], [false,0,1]);
    assert.deepEqual([out.sweep.firstContact,out.sweep.minClearance], [null,null]);
  }
  near(query(measure, [a]).distance, 4.5);
  check('Excluded owner and reversed pair skip the only candidate without leaking into the next call');

  for (const BufferType of [ArrayBuffer, SharedArrayBuffer]) {
    const bytes = new Uint8Array(new BufferType(96)).fill(0xff);
    const positions = new Float32Array(bytes.buffer, 8, 12), indices = new Uint32Array(bytes.buffer, 64, 6);
    positions.set(a.positions);
    indices.set(a.indices);
    const original = bytes.slice();
    const source = {...a, positions, indices};
    const copy = {...source, id: 'C', worldMatrix: identity.slice()};
    copy.worldMatrix[13] = 2;
    const move = () => query(measure,[source,copy],{...options,excludedIds:[a.id]}).sweep;
    const first = move();
    assert.equal(first.firstContact.fromOccurrence, copy.id+'#1');
    near(first.firstContact.travel, 1.5);
    assert.deepEqual(bytes, original);
    for (let k = 1; k < positions.length; k += 3) positions[k] -= 1;
    near(move().firstContact.travel, 2.5);
    check(BufferType.name + ' preserves aliased position and index ranges and reads the latest edit');
  }

  const model = {reference: {vertices: {a: [0,0,0], b: [2,0,0], c: [0,2,0]}}, morphs: []};
  const before = core.diagnostics().stats.morphOps;
  assert.deepEqual(core.morphEvaluate(model, []), model.reference.vertices);
  const split = core.morphAdaptPolygon(model, ['a','b','c'],
    Float32Array.of(0,0,0, 2,0,0, 0,2,0, 1,0,0), Uint32Array.of(0,3,2, 3,1,2));
  assert.deepEqual(split.vertexIds.slice(0, 3), ['a','b','c']);
  assert.deepEqual(split.nextReference.vertices[split.vertexIds[3]], [1,0,0]);
  assert.equal(core.diagnostics().stats.morphOps, before + 2);
  check('Morph replays point maps, accepts separate polygon buffers and counts each call once');

  const probe = await allocatorProbe(), ex = probe.ex;
  const pair = () => query(probe.measureClearance,[a],options);
  const expected = query(measure,[a],options), ops = probe.core.diagnostics().stats.geometryOps;
  const released = () => {
    assert.equal(probe.live.size,0);
    assert.equal(probe.leases.size,0);
  };
  Object.assign(probe, {step: 0, packets: [], growBetween: true});
  assert.deepEqual(pair(), expected);
  assert.equal(probe.packets.length, 1);
  assert.equal(probe.step, 2); // One options packet and one readback for the whole measurement.
  released();
  assert.equal(probe.core.diagnostics().stats.geometryOps, ops + 1);
  assert.deepEqual(query(probe.measureClearance,[a]).closest,expected.closest);
  check('A single editor call returns both clearance results across memory growth');
  for (const [mode,hasSweep] of [['closest',false],['projection',true],['all',true]]) {
    Object.assign(probe,{packets:[],step:0});
    const measured=query(probe.measureClearance,[a],{...options,mode,hasSweep});
    assert.deepEqual(measured.closest,mode==='projection'?undefined:expected.closest);
    assert.deepEqual(measured.sweep,hasSweep?expected.sweep:undefined);
    assert.deepEqual([measured.intervalA,measured.intervalB,measured.gap,measured.reverseGap,
      measured.projectionOverlap,measured.signedGapMeters,measured.overlap],[[0,0],[4.5,4.5],4.5,-4.5,0,4.5*.001,false]);
    assert.equal(probe.packets.length,1);
    assert.equal(probe.step,2);
    released();
  }
  const merged = measureParts(probe.measureClearance,{direction:options.direction},[
    {meshes:[a],boxes:[{world:identity,min:[0,-1,0],max:[0,1,0]}]},
    {meshes:[b],boxes:[{world:identity,min:[0,3,0],max:[0,6,0]}]}],true);
  assert.deepEqual([merged.intervalA,merged.intervalB,merged.gap,merged.reverseGap,merged.signedGapMeters],
    [[-1,1],[3,6],2,-7,.002]);
  check('Directional clearance reuses transformed vertices and merges conservative ranges in the same packet');
  const reflected = {...a, id:'mirror', worldMatrix:[-1,0,0,0, .25,2,0,0, 0,0,1.5,0, 3,1,0,1]};
  const full = query(probe.measureClearance,[a,{...reflected,positions:a.positions.slice(),indices:a.indices.slice()}],options);
  const fullSize = probe.packets.at(-1).length;
  assert.deepEqual(query(probe.measureClearance,[a,reflected],options),full);
  assert.equal(full.closest.fromId,'mirror');
  const compact = probe.packets.at(-1);
  assert.equal(fullSize-compact.length, a.positions.byteLength+a.indices.byteLength);
  const view = new DataView(compact.buffer, compact.byteOffset, compact.byteLength);
  const marker = compact.findIndex((v,i) => v===255 && view.getUint32(i,true)===0xffffffff);
  assert.ok(marker>0);
  const solve = ex.frame_wasm_clearance_measure_v1;
  const bad = ex.frame_wasm_alloc(compact.length);
  try {
    const good = compact.slice();
    view.setUint32(marker+4,1,true); // The second occurrence cannot refer to itself.
    for (const [ptr,length] of [[bad,compact.length],[bad,compact.length-1],[0,compact.length]]) {
      const lease = probe.measureClearance.plan(options);
      const handle = lease.handle;
      try {
        new Uint8Array(ex.memory.buffer,bad,compact.length).set(ptr===bad&&length===compact.length?compact:good);
        assert.equal(solve(handle,ptr,length),0);
        new Uint8Array(ex.memory.buffer,bad,good.length).set(good);
        assert.equal(solve(handle,bad,good.length),0,'Rejected query retains no plan');
      } finally { lease.close(); lease.close(); }
      assert.equal(ex.frame_wasm_bytes_len(handle),0);
      assert.equal(solve(handle,bad,good.length),0,'Released handle cannot be reused');
    }
  } finally { ex.frame_wasm_free(bad); }
  released();
  check('Editor copies borrow one source, preserve nonuniform reflected poses and reject circular references');
  const abandoned = probe.measureClearance.plan({...options,excludedIds:[a.id]});
  const heldQuery = abandoned.handle;
  try {
    assert.deepEqual(pair(),expected);
    assert.equal(probe.leases.size,1);
    assert.ok(ex.frame_wasm_bytes_len(heldQuery)>0);
  } finally { abandoned.close(); }
  assert.equal(ex.frame_wasm_bytes_len(heldQuery),0);
  for(const side of [0,1]) {
    const parts=[{meshes:[a]},{meshes:[b]}];
    parts[side]={};
    assert.throws(() => measureParts(probe.measureClearance,options,parts,true),/NO_GEOMETRY:/);
    released();
  }
  for (const invoke of [pair, () => query(probe.measureClearance,[a]),
      () => query(probe.measureClearance,[a],{...options,mode:'projection'})]) {
    Object.assign(probe,{packets:[],growBetween:false,fault:1});
    assert.throws(invoke,/Kernel fault/);
    released();
  }
  for (const fail of [1,2]) {
    Object.assign(probe,{step:0,fault:0,fail});
    assert.throws(pair,/Frame WASM OOM/);
    released();
  }
  probe.fail=0;
  assert.deepEqual(pair(),expected);
  released();
  check('Editor clearance releases pending, failed and completed measurements without stale exclusions');

  const adapt = (pos, idx) => probe.core.morphAdaptPolygon(model, ['a','b','c'], pos, idx);
  const positions = Float32Array.of(0,0,0, 2,0,0, 0,2,0, 1,0,0), indices = Uint32Array.of(0,3,2, 3,1,2);
  for (const fail of [1,2,3]) {
    Object.assign(probe, {step: 0, fail});
    assert.throws(() => adapt(positions, indices), /Frame WASM OOM/);
    assert.equal(probe.live.size, 0, 'Leaked input before allocation ' + fail);
    probe.fail = 0;
    assert.deepEqual(adapt(positions, indices), split);
  }
  check('Morph releases each partially allocated request and can immediately retry');

  const ptr = ex.frame_wasm_alloc(128);
  assert.ok(ptr);
  try {
    for (const grow of [1,2,3]) {
      const bytes = new Uint8Array(ex.memory.buffer, ptr, 128).fill(0x5a);
      const pos = new Float32Array(ex.memory.buffer, ptr + 8, 12), idx = new Uint32Array(ex.memory.buffer, ptr + 72, 6);
      pos.set(positions);
      idx.set(indices);
      const original = bytes.slice();
      Object.assign(probe, {step: 0, grow});
      assert.deepEqual(adapt(pos, idx), split);
      assert.deepEqual(new Uint8Array(ex.memory.buffer, ptr, 128), original);
      assert.equal(probe.live.size, 0);
    }
  } finally {
    ex.frame_wasm_free(ptr);
  }
  check('Morph preserves offset heap inputs and sentinel bytes across memory growth');

  const count = 19;
  const bounds = Array.from({length:6},(_,j) => Float32Array.from({length:count+1},(_,i) => j%3 + i*3 + (j>2 ? 1 : 0)));
  const base = core.buildTLAS(...bounds, count);
  const tlas = input => probe.core.buildTLAS(...input, count);
  Object.assign(probe, {step:0, fail:1, grow:0});
  assert.throws(() => tlas(bounds), /OOM/);
  assert.equal(probe.live.size, 0);
  Object.assign(probe, {step:0, fail:0, grow:1});
  const span = ex.frame_wasm_alloc(6*(count+1)*4 + 16);
  assert.ok(span);
  try {
    const store = new Uint8Array(ex.memory.buffer,span,6*(count+1)*4 + 16).fill(0x3c);
    const views = bounds.map((axis,i) => {
      const arr = new Float32Array(store.buffer, span+8+i*(count+1)*4, count+1);
      arr.set(axis);
      return arr;
    });
    const copy = store.slice();
    assert.deepEqual(tlas(views), base);
    assert.equal(probe.step,1);
    assert.equal(probe.live.size,0);
    assert.deepEqual(new Uint8Array(ex.memory.buffer,span,copy.length), copy);
  } finally { ex.frame_wasm_free(span); }
  assert.throws(() => tlas([...bounds.slice(0,5),bounds[5].subarray(0,count-1)]), /TLAS/);
  assert.throws(() => probe.core.buildTLAS(...bounds,-1), /TLAS/);
  assert.throws(() => probe.core.buildTLAS(...bounds,0x100000000), /TLAS/);
  assert.equal(probe.core.buildTLAS(...bounds,0).nodeCount,1);
  assert.equal(probe.step,1);
  assert.deepEqual(tlas(bounds),base);
  assert.equal(probe.live.size,0);
  check('TLAS uses one allocation, preserves six offset heap views across growth and rejects short arrays before copying');

  const source = core.splineWorkerRuntimeSource();
  const worker = Function(source + ';return mod=>createWorkerSplineBridge(createWorkerWasmRuntime(mod));')()(core.compiledModule());
  const boxCage = worker.splinePrimitive('cube', {'size x':2, 'size y':3, 'size z':4}, false).data;
  const face = worker.resolveCage(boxCage).fills[0];
  assert.equal(core.buildSplineSurface(boxCage,{cells:{fills:[face]}}).indices.length, 6);
  assert.equal('buildSplineSurface' in worker,false);
  assert.doesNotMatch(source,/buildSplineSurface|frame_wasm_spline_build_surface/);
  assert.equal(/frame_wasm_clearance_(plan|measure)_v1/.test(source), false, 'Editor-only mesh serializers in worker');
  check('Worker resolves cells for the editor without carrying mesh serializers or a surface builder');
  const bolt = {type:'DIN 7985 H', size:'M3', length:10, 'angle approximation':12};
  {
    const shape = type => core.splinePrimitive('bolt', {...bolt, type, length:20}, true).data;
    const extent = data => [0,1,2].map(i => {
      const axis=Object.values(data.vertices).map(p => p[i]);
      return Math.max(...axis)-Math.min(...axis);
    });
    const imported=shape('DIN 7985');
    assert.deepEqual(imported, shape('DIN 912'));
    assert.deepEqual(extent(imported), [5.5,23,5.5]);
    assert.deepEqual(extent(shape('DIN 7985 H')), [6,22.4,6]);
    check('Imported M3 x 20 geometry matches its effective hardware row, including the head');
  }
  for (const [type, params] of [
    ['bolt', bolt], ['bolt', {...bolt, type:'DIN 912'}], ['nut', {type:'regular', size:'M5'}],
    ['washer', {type:'DIN 9021', size:'M5'}], ['cube', {'size x':7.125, 'size y':11, 'size z':15}],
    ['cylinder', {height:8, diameter:6}], ['tube', {height:9, 'inner diameter':3, 'outer diameter':8}],
    ['sphere', {diameter:4}], ['capsule', {'cylinder height':3, 'total height':7, diameter:4}]
  ]) {
    const single = core.splinePrimitive(type, params, true);
    const resolved = single.resolved ?? core.resolveCage(single.data);
    for (const bridge of [core, worker, loader]) {
      const result = bridge.splinePrimitive(type, params, true, true);
      assert.deepEqual(result.data, single.data);
      assert.deepEqual(result.resolved, resolved, type + ' combined cells differ from standalone resolution');
    }
  }
  const shifted = core.splinePrimitive('cube', {'size x':0, 'size y':0, 'size z':0}, true);
  for (const point of Object.values(shifted.data.vertices)) assert.deepEqual(point, [0,0,0]);
  Object.assign(probe, {step:0, fail:1, grow:0});
  assert.throws(() => probe.core.splinePrimitive('bolt', bolt, true, true), /OOM/);
  Object.assign(probe, {step:0, fail:0, grow:1});
  assert.deepEqual(probe.core.splinePrimitive('bolt', bolt, true, true), core.splinePrimitive('bolt', bolt, true, true));
  assert.equal(probe.step, 1);
  assert.equal(probe.live.size, 0);
  check('Primitive bridge preserves authored origins and complete cell plans in one allocation across heap growth');
  const {data,resolved} = core.splinePrimitive('bolt', bolt, true, true);
  for (const fill of resolved.fills) Object.freeze(fill);
  const planOpts = {mode:'cad',cacheParameters:true,captureSubdivKey:true,controls:true};
  assert.throws(() => probe.core.compileFastPatchTopology(data,resolved,{...planOpts,bytes:1}), /capacity/);
  assert.equal(probe.live.size,0);
  const plan = core.compileFastPatchTopology(data,resolved,planOpts);
  assert.equal(plan.cageSubEdgeRefs.length, plan.lineStream[0]);
  assert.ok(plan.cageSubEdgeRefs instanceof Uint32Array && plan.cageSubEdgeRefs.length);
  // A bolt has deferred caps. Exercise full rebuilds there and sparse
  // recomputation on a closed sphere with a real adjacency table.
  const sphere = core.splinePrimitive('sphere',{diameter:10},true,true);
  const lod = core.compileFastPatchTopology(sphere.data,sphere.resolved,planOpts);
  assert.ok(lod.incidence && lod.parameters.length);
  const jobs = {edges:Uint32Array.of(0),cells:lod.incidence.cells.slice(0,lod.incidence.starts[1])};
  assert.equal(jobs.cells.length,2);
  const replay = {lod,jobs}, cached = {lod,jobs,parameters:lod.parameters,vertexCount:lod.cageVertIds.length};
  const calls = [
    m => m.fastPatchSubdivKey(data,resolved.fills,false,plan),
    m => m.fastPatchHardEdges(data,resolved.fills,plan.edgeMap,plan.edgeSubdivs,plan.edgeVertOffset,plan.edgeEndpoints),
    m => m.compileFastPatchTopology(data,resolved,planOpts),
    m => m.fastPatchHardEdges(sphere.data,sphere.resolved.fills,lod.edgeMap,lod.edgeSubdivs,
                              lod.edgeVertOffset,lod.edgeEndpoints,replay),
    m => m.fastPatchHardEdges(sphere.data,sphere.resolved.fills,lod.edgeMap,lod.edgeSubdivs,
                              lod.edgeVertOffset,lod.edgeEndpoints,cached),
    m => m.compileFastPatchTopology(sphere.data,sphere.resolved,{...planOpts,reuse:replay})
  ];
  for(const run of calls) {
    const expected = run(core);
    assert.deepEqual(run(loader),expected);
    Object.assign(probe,{step:0,fail:1,grow:0});
    assert.throws(()=>run(probe.core),/OOM/);
    assert.equal(probe.live.size,0);
    Object.assign(probe,{step:0,fail:0,grow:1});
    assert.deepEqual(run(probe.core),expected);
    assert.equal(probe.step,1);
    assert.equal(probe.live.size,0);
  }
  const oversized=lod.edgeSubdivs.slice();
  oversized[0]=0xffffffff;
  assert.throws(()=>probe.core.fastPatchHardEdges(sphere.data,sphere.resolved.fills,lod.edgeMap,oversized,
                              lod.edgeVertOffset,lod.edgeEndpoints),/Invalid FastPatch subdivision row/);
  const stale = {...cached,parameters:new Float64Array(lod.parameters.length).fill(NaN)};
  assert.throws(()=>probe.core.fastPatchHardEdges(sphere.data,sphere.resolved.fills,lod.edgeMap,lod.edgeSubdivs,
                              lod.edgeVertOffset,lod.edgeEndpoints,stale),/Invalid FastPatch parameter/);
  assert.equal(probe.live.size,0);
  // Grow inside allocation while every edge and incidence row belongs to
  // the old memory buffer. No packet span may escape the synchronous call.
  for (const partial of [false,true]) {
    const rows=[lod.edgeSubdivs,lod.edgeVertOffset,lod.edgeEndpoints,lod.patchHardEdges,
      lod.incidence.starts,lod.incidence.cells,jobs.cells];
    const ptr=ex.frame_wasm_alloc(rows.reduce((n,r)=>n+r.byteLength,0));
    assert.ok(ptr);
    try {
      const before=ex.memory.buffer;
      let at=ptr;
      const [counts,offsets,ends,hard,starts,cells,dirty]=rows.map(r=>{
        const view=new Uint32Array(before,at,r.length);
        view.set(r);
        at+=r.byteLength;
        return view;
      });
      probe.step=0;
      const stored=partial?{jobs:{cells:dirty},lod:{incidence:{starts,cells},patchHardEdges:hard}}:null;
      const result=probe.core.fastPatchHardEdges(sphere.data,sphere.resolved.fills,lod.edgeMap,counts,offsets,ends,stored);
      assert.notEqual(before,ex.memory.buffer);
      assert.equal(probe.live.size,0);
      ex.memory.grow(1);
      assert.deepEqual(result,lod.patchHardEdges);
    } finally { ex.frame_wasm_free(ptr); }
  }
  {
    const fresh=await allocatorProbe(), {ex}=fresh;
    const points=lod.cageVertIds.flatMap(id=>[...sphere.data.vertices[id]]);
    const handles=lod.cageEdgeIds.flatMap(id=>{
      const e=sphere.data.segments[id];
      return e?[...e.ha,...e.hb]:[0,0,0,0,0,0];
    });
    const bytes=8*(points.length+handles.length),p=ex.frame_wasm_alloc(bytes+lod.edgeEndpoints.byteLength);
    try {
      const before=ex.memory.buffer, pos=new Float64Array(before,p,points.length);
      const controls=new Float64Array(before,p+pos.byteLength,handles.length);
      const ends=new Uint32Array(before,p+bytes,lod.edgeEndpoints.length);
      pos.set(points);controls.set(handles);ends.set(lod.edgeEndpoints);
      const fp={...lod,data:sphere.data,edgeEndpoints:ends,localOrigin:lod.bounds.origin,
        cageVerts:new Float32Array(lod.cageVerts.length),cageEdges:new Float32Array(lod.cageEdges.length)};
      Object.assign(fresh,{step:0,fail:1,grow:0});
      assert.throws(()=>fresh.core.packPatchControls(fp,null,pos,controls),/OOM/);
      assert.ok(fp.cageVerts.every(x=>x===0)&&fp.cageEdges.every(x=>x===0));
      Object.assign(fresh,{step:0,fail:0,grow:1});
      assert.deepEqual(fresh.core.packPatchControls(fp,null,pos,controls),lod.bounds);
      assert.notEqual(before,ex.memory.buffer);
      assert.deepEqual(fp.cageVerts,lod.cageVerts);
      assert.deepEqual(fp.cageEdges,lod.cageEdges);
      assert.equal(fresh.live.size,0);
    } finally {ex.frame_wasm_free(p);}
  }
  {
    const fresh=await allocatorProbe(),ids=lod.cageEdgeIds,edgeSubdivs=Uint32Array.from({length:709},(_,i)=>
      i===355?1025:i===398?5001:i%7+1);
    const fp={data:sphere.data,cageEdgeIds:Array.from(edgeSubdivs,(_,i)=>ids[i%ids.length])};
    const n=edgeSubdivs.reduce((a,b)=>a+b-1,0),values=new Float64Array(n+1).fill(-1);
    Object.assign(fresh,{step:0,grow:1,knotBatches:[]});
    fresh.core.fastPatchKnots(fp,{edgeSubdivs},null,0,edgeSubdivs.length,values.subarray(0,n));
    assert.equal(values[n],-1);
    assert.ok(fresh.knotBatches.some(rows=>rows>1));
    assert.equal(fresh.knotBatches.reduce((a,b)=>a+b,0),edgeSubdivs.filter(n=>n>1).length);
    fresh.sampleBatches=[];
    const requests=fp.cageEdgeIds.map((id,i)=>({id,count:edgeSubdivs[i],kind:1}));
    const sampled=fresh.core.sampleSplineEdges(sphere.data,requests);
    assert.ok(fresh.sampleBatches.some(n=>n>1));
    assert.equal(fresh.sampleBatches.reduce((a,b)=>a+b,0),requests.length);
    let k=0;
    for(let i=0;i<edgeSubdivs.length;i++){
      const count=edgeSubdivs[i],row=sampled[i];
      assert.equal(row.length,count+1);
      for(let j=1;j<count;j++)assert.equal(values[k++],row[j].t);
    }
    assert.equal(k,n);
    assert.equal(fresh.live.size,1,'Only the shared spline scratch allocation remains');
    check('Batched CAD interiors survive allocation and per-call memory growth with varying row lengths');
  }
  const scratch = ex.frame_wasm_alloc(96);
  try {
    const id = Object.keys(data.vertices)[0], xyz = new Float64Array(ex.memory.buffer,scratch+8,3);
    xyz.set(data.vertices[id]);
    const borrowed = {...data,vertices:{...data.vertices,[id]:xyz}};
    probe.step=0;
    assert.deepEqual(probe.core.compileFastPatchTopology(borrowed,resolved,planOpts),plan);
  } finally { ex.frame_wasm_free(scratch); }
  const invalid = entries => probe.core.compileFastPatchTopology(data,resolved,{...planOpts,reuse:{lod:plan,jobs:{edges:entries}}});
  assert.throws(()=>invalid({length:0xffffffff}), /address/);
  assert.throws(()=>probe.core.compileFastPatchTopology(data,resolved,{...planOpts,
    reuse:{lod:{...plan,edgeSubdivs:plan.edgeSubdivs.subarray(1)}}}), /Incomplete/);
  assert.equal(probe.live.size,0);
  check('Fast Patch plans, partial keys, hard edges and wire survive growth and allocation faults in one input block');
  const allowance = 2 ** 21, fits = () => probe.core.organicPatchFits(16,1,4,4,false,allowance,2 ** 33);
  assert.ok(fits());
  const held = ex.frame_wasm_alloc(allowance);
  assert.ok(held);
  try {
    assert.equal(fits(),false);
    ex.memory.grow(1);
    assert.equal(fits(),false);
  } finally { ex.frame_wasm_free(held); }
  assert.ok(fits());
  check('Patch admission counts live allocations and recovers after a temporary buffer is released');
  const disjoint = Float32Array.of(9,25000,0,25001,0,25000,1,35000,0,35000,1,35001,0).subarray(1);
  const loops = Float64Array.from([9,...disjoint]).subarray(1), sizes = Uint32Array.of(9,3,0,3).subarray(1);
  const expectedUV = {bounds:{min:[25000,0],max:[35001,1]},uvArea:1,flippedCount:1,outOfUnitRangeCount:6,islandCount:2};
  for (const m of [core,loader]) {
    assert.deepEqual(m.uvStats(disjoint,2),expectedUV);
    assert.deepEqual(m.uvStats(loops,0,sizes),expectedUV);
    assert.equal(m.uvStats(disjoint,1).islandCount,1);
    assert.deepEqual(m.uvStats(new Float32Array(),0),m.uvStats(new Float64Array(),0,new Uint32Array(2)));
    const v = 1e12;
    assert.equal(m.uvStats(Float64Array.of(v,v,v+1,v,v,v+1),0,Uint32Array.of(3)).uvArea,.5);
    assert.throws(()=>m.uvStats(disjoint,3),/UV/);
    assert.throws(()=>m.uvStats(loops,2),/UV/);
    assert.throws(()=>m.uvStats(loops,0,Uint32Array.of(3,2)),/UV/);
    assert.throws(()=>m.uvStats(Float32Array.of(NaN,1,2,3,4,5),1),/UV/);
  }
  Object.assign(probe,{step:0,fail:1,grow:0});
  assert.throws(()=>probe.core.uvStats(loops,0,sizes),/OOM/);
  const uvPtr = ex.frame_wasm_alloc(128);
  try {
    const vertices = new Float64Array(ex.memory.buffer,uvPtr+8,loops.length);
    const counts = new Uint32Array(ex.memory.buffer,uvPtr+108,sizes.length);
    vertices.set(loops); counts.set(sizes);
    Object.assign(probe,{step:0,fail:0,grow:1});
    assert.deepEqual(probe.core.uvStats(vertices,0,counts),expectedUV);
    assert.equal(probe.step,0);
    assert.deepEqual(probe.core.uvStats(vertices,0,sizes),expectedUV);
    assert.equal(probe.step,1);
    assert.equal(ex.frame_wasm_uv_stats(uvPtr+2,1),0);
    assert.equal(ex.frame_wasm_uv_stats(uvPtr,0xffffffff),0);
    assert.equal(ex.frame_wasm_uv_cell_stats(uvPtr,6,uvPtr+1,3),0);
  } finally { ex.frame_wasm_free(uvPtr); }
  assert.equal(probe.live.size,0);
  check('UV statistics retain distant islands, shifted and borrowed views, precise loop areas and allocation failures');
  for (const [kind, params, faces] of [
    ['cube', {'size x': 40, 'size y': 40, 'size z': 40}, 6],
    ['sphere', {diameter: 100}, 8],
  ]) {
    const cage = core.splinePrimitive(kind, params).data;
    const cell = core.resolveCage(cage).fills[0];
    const options = {angle:10, cells:{fills:[cell]}};
    const expected = core.buildSplineSurface(cage, options).report.fillReports[0];
    assert.equal(expected.builder === 'frame-planar', kind === 'cube');
    assert.ok(expected.triangles > 0);
    assert.deepEqual(worker.resolveCage(cage).fills[0], cell);
    for (const bridge of [core, loader]) {
      const {fillReports, triangles} = bridge.buildSplineSurface(cage, {angle: 10}).report;
      assert.equal(fillReports.length, faces);
      assert.equal(fillReports.reduce((n, r) => n + r.triangles, 0), triangles);
      assert.deepEqual(fillReports[0], expected);
      assert.deepEqual(bridge.buildSplineSurface(cage, options).report.fillReports[0], expected);
    }
    check(kind + ' worker cells agree with the editor and complete surface reports match the loader');
  }
  return {pass: true, checks};
}

if (isMainModule(import.meta.url)) {
  const start = performance.now();
  printSuiteResult('wasm-geometry-bridge-cpu', await wasmGeometryBridgeCPU(), performance.now() - start);
}
