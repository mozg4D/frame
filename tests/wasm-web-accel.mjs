import {projectView} from './scene-command-plan.mjs';
import {profile as splineProfile} from './spline-profile.mjs';
// Comprehensive head-to-head parity, error-contract, memory-stability, and performance
// benchmark suite for all 9 Web CPU-JS -> C++23 WASM acceleration subsystems in the embedded core.
import assert from 'node:assert/strict';
import {FramePolygonKernel as jsPolygonKernel} from './reference/polygon.mjs';
import {H as FrameHash} from './hash-codec-fixture.mjs';
import {extractFunction, extractScript, extractStatement} from './source-extract.mjs';
import * as jsUv from './reference/uv.mjs';
import {buildReferenceSplinePrimitive} from './reference/spline_primitives.mjs';
import * as ptHelpers from './reference/path_tracer.mjs';
import {loadActualBrowserFrameWasmBridge, loadActualBrowserFrameWasmCore, measureParts, decodeWorkerGltf, decodeWorkerFile} from './wasm-browser-core.mjs';
import {createHash} from 'node:crypto';
import {inflateSync} from 'node:zlib';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';
import { loadFrameWasm } from '../native/wasm/frame_wasm_loader.mjs';
import { printSuiteResult } from './test-policy.mjs';

// Float64 fixtures are hashed in row order. Quantization keeps comparisons
// independent of the last arithmetic bits in trigonometric functions.
const splineDigest = values => createHash('sha256').update(Float64Array.from(values)).digest('base64');
function splineKnots(core, [a, p, q, b], angle) {
    const ha = p.map((x, k) => x - a[k]), hb = q.map((x, k) => x - b[k]);
    const data = { vertices: {a, b}, segments: {s: {a:'a', b:'b', ha, hb}} };
    return core.sampleSplineSegment(data, 's', {angle})
        .map(({t, stationary, precisionLimited}) => ({t, stationary, precisionLimited}));
}
const ORGANIC_DENSITY_STEPS = 16;

// Feed the production track representation to the actual editor adapters.
function testTrack(raw) {
    return {
        keys: new Map(raw.map(k => [k.frame, {
            v:k.value, interp:k.mode, auto:[k.auto], tin:k.tin, tout:k.tout, hin:[k.hin], hout:[k.hout]
        }]))
    };
}
function controlOf(core, raw, segment) {
    const t = testTrack(raw);
    return core.animSegmentControlTrack(t, [...t.keys.keys()], segment, 0);
}
function samplesOf(core, raw, kind, min, max, base, times) {
    const t = testTrack(raw), frames = [...t.keys.keys()];
    Object.assign(t, {kind, min, max, base});
    return Float64Array.from(times, f => core.animSampleTrack(t, f, 1, () => frames, () => [base]));
}

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const HTML = fs.readFileSync(path.join(ROOT, 'index.html'), 'utf8');

function checkDrawOrder({wireMasks, triangleCount, uniqueEdges, lineStream, cageSubEdgeRefs, cageEdgeIds}) {
    const first = 1 + triangleCount, blocks = Math.ceil(uniqueEdges / 32);
    assert.equal(wireMasks.length, first + blocks*2);
    assert.equal(wireMasks[0], 1);
    assert.equal(lineStream.length, 5 + cageSubEdgeRefs.length);
    assert.deepEqual(Array.from(lineStream.subarray(0,5)), [cageSubEdgeRefs.length, 1, 0, 0, 0]);
    const refs = [];
    for (let b=0; b<blocks; ++b) {
        let bits = wireMasks[first+b];
        assert.equal(wireMasks[first+blocks+b], bits ? 1+refs.length/2 : 0, 'First cage rank per block');
        while (bits) {
            const e = b*32 + 31-Math.clz32(bits & -bits), k = refs.length;
            assert.ok(e < uniqueEdges);
            assert.equal(lineStream[5+k], 2*e);
            assert.equal(lineStream[6+k], 2*e+1);
            const id = cageEdgeIds[cageSubEdgeRefs[k]];
            assert.notEqual(id, undefined);
            refs.push(e, [id, cageSubEdgeRefs[k+1]]);
            bits &= bits-1;
        }
    }
    assert.equal(refs.length, cageSubEdgeRefs.length);
    return {refs, flags:wireMasks.subarray(1,first), rankStart:first+blocks};
}

function bench(fn, warmup = 1, runs = 3) {
    let res;
    for (let i = 0; i < warmup; i++) res = fn();
    const times = [];
    for (let i = 0; i < runs; i++) {
        const t0 = performance.now();
        res = fn();
        times.push(performance.now() - t0);
    }
    times.sort((a, b) => a - b);
    return { res, ms: times[times.length >> 1] };
}

function makeGridMesh(nx, ny, scale = 100) {
    const vCount = (nx + 1) * (ny + 1);
    const positions = new Float32Array(vCount * 3);
    for (let y = 0; y <= ny; y++) {
        for (let x = 0; x <= nx; x++) {
            const i = (y * (nx + 1) + x) * 3;
            const u = x / nx, v = y / ny;
            positions[i] = (u - 0.5) * scale;
            positions[i + 1] = Math.sin(u * Math.PI * 3) * Math.cos(v * Math.PI * 2) * scale * 0.15;
            positions[i + 2] = (v - 0.5) * scale;
        }
    }
    const indices = new Uint32Array(nx * ny * 6);
    let p = 0;
    for (let y = 0; y < ny; y++) {
        for (let x = 0; x < nx; x++) {
            const a = y * (nx + 1) + x;
            const b = a + 1;
            const c = a + (nx + 1);
            const d = c + 1;
            indices[p++] = a; indices[p++] = c; indices[p++] = b;
            indices[p++] = b; indices[p++] = c; indices[p++] = d;
        }
    }
    return { positions, indices };
}

function makeClosedSphereMesh(rings = 64, segs = 128, r = 50) {
    const pos = [], idx = [];
    for (let j = 0; j <= rings; j++) {
        const theta = (j / rings) * Math.PI;
        const y = Math.cos(theta) * r, sr = Math.sin(theta) * r;
        for (let i = 0; i < segs; i++) {
            const phi = (i / segs) * Math.PI * 2;
            pos.push(Math.cos(phi) * sr, y, Math.sin(phi) * sr);
        }
    }
    for (let j = 0; j < rings; j++) {
        for (let i = 0; i < segs; i++) {
            const ni = (i + 1) % segs;
            const a = j * segs + i, b = j * segs + ni;
            const c = (j + 1) * segs + i, d = (j + 1) * segs + ni;
            if (j > 0) idx.push(a, b, d);
            if (j < rings - 1) idx.push(a, d, c);
        }
    }
    return { positions: Float32Array.from(pos), indices: Uint32Array.from(idx) };
}

function makeClosedBoxMesh(s = 10) {
    return {
        positions: Float32Array.from([
            0,0,0, s,0,0, s,s,0, 0,s,0,
            0,0,s, s,0,s, s,s,s, 0,s,s,
        ]),
        indices: Uint32Array.from([
            0,2,1, 0,3,2, 4,5,6, 4,6,7,
            0,1,5, 0,5,4, 3,6,2, 3,7,6,
            0,4,7, 0,7,3, 1,2,6, 1,6,5,
        ]),
    };
}

// Extract exact JS reference functions directly from index.html
function extractBetween(startMarker, endMarker) {
    const a = HTML.indexOf(startMarker);
    assert(a >= 0, `Start marker not found: ${startMarker}`);
    const b = HTML.indexOf(endMarker, a + startMarker.length);
    assert(b > a, `End marker not found: ${endMarker}`);
    return HTML.slice(a, b);
}

// Run the shipped worker body and its runtime. Intercept only its area output
// so tests can inspect the CDF in place without exposing it to the editor.
function surfaceHarness(core, positions, indices, columns) {
    let packet, runtime, cumulative, areaBuilds = 0;
    const create = new Function(core.workerRuntimeSource() + ';return createWorkerWasmRuntime;')();
    const worker = extractBetween('function surfaceWorker(){', 'function disposeSurfaceSampler(');
    const receive = new Function('createWorkerWasmRuntime', 'postMessage',
        'let onmessage;' + worker + ';surfaceWorker();return data=>onmessage({data});')(module => {
        runtime = create(module);
        const { ex, mem } = runtime;
        return { ...runtime, ex: { ...ex, frame_wasm_surface_sample_areas(...args) {
            areaBuilds++;
            const ok = ex.frame_wasm_surface_sample_areas(...args);
            if (ok) cumulative = new Float64Array(mem.buffer, args[5], args[3]).slice();
            return ok;
        } } };
    }, message => { packet = message; });
    const request = data => {
        packet = undefined;
        receive({ id: 1, ...data });
        assert.equal(packet?.id, 1, 'Surface worker did not respond');
        if (packet.error) throw Error(packet.error);
        return packet.result;
    };
    request({ op: 'prepare', positions, indices, module: core.compiledModule() });
    const sample = (first, count, seed, measure = { key: 'base', columns }) => request({ first, count, seed, measure });
    sample(0, 1, 0);
    return { sample, get cumulative() { return cumulative; }, get total() { return cumulative.at(-1); },
        get areaBuilds() { return areaBuilds; }, get bytes() { return runtime.mem.buffer.byteLength; } };
}

function extractJsReferences() {
    // BVH and HDR references live in reference/path_tracer.mjs.
    // 7. FramePlants pure-JS reference (with frameWasm disabled and raw-RGBA OffscreenCanvas stub for bark())
    const plantsSrc = fs.readFileSync(new URL('./reference/plants.js', import.meta.url), 'utf8');
    const plantsSandbox = {
        globalThis: {},
        Math, Number, Object, Array, Map, Set, WeakMap, Promise, Error, String,
        Float32Array, Float64Array, Int32Array, Uint32Array, Uint16Array, Uint8Array, Uint8ClampedArray,
        ImageData: class ImageData {
            constructor(data, width, height) { this.data = data; this.width = width; this.height = height; }
        },
        OffscreenCanvas: class OffscreenCanvas {
            constructor(w, h) { this.width = w; this.height = h; this._img = null; }
            getContext() { return { putImageData: (img) => { this._img = img; } }; }
            async convertToBlob() {
                const raw = Uint8Array.from(this._img.data);
                return { arrayBuffer: async () => raw.buffer };
            }
        },
    };
    plantsSandbox.globalThis = plantsSandbox;
    vm.runInNewContext(plantsSrc + '\nglobalThis.__plants = FramePlants;', plantsSandbox);

    return {
        jsBuildBLAS: ptHelpers.buildChildPairBLAS,
        jsBuildTLAS: ptHelpers.buildTLAS,
        jsDecodeRGBE: ptHelpers.decodeRGBE,
        jsF32ToF16: ptHelpers.f32ToF16,
        jsPolygonKernel,
        jsUvComputeStats: jsUv.uvComputeStats,
        jsUvProjectPoints3D: jsUv.uvProjectPoints3D,
        jsPlants: plantsSandbox.__plants,
    };
}

function assertCloseArray(a, b, tol, label) {
    assert.equal(a.length, b.length, `${label}: length mismatch ${a.length} vs ${b.length}`);
    let maxErr = 0, worstIdx = -1;
    for (let i = 0; i < a.length; i++) {
        const d = Math.abs(a[i] - b[i]);
        if (d > maxErr || !Number.isFinite(d)) { maxErr = d; worstIdx = i; }
    }
    assert(maxErr <= tol, `${label}: maxErr=${maxErr} > ${tol} at [${worstIdx}] (${a[worstIdx]} vs ${b[worstIdx]})`);
}

function assertBitExact(a, b, label) {
    assert.equal(a.length, b.length, `${label}: length mismatch ${a.length} vs ${b.length}`);
    const ua = new Uint8Array(a.buffer, a.byteOffset, a.byteLength);
    const ub = new Uint8Array(b.buffer, b.byteOffset, b.byteLength);
    for (let i = 0; i < ua.length; i++) {
        if (ua[i] !== ub[i]) {
            throw new assert.AssertionError({ message: `${label}: byte diff at ${i} (${ua[i]} vs ${ub[i]})` });
        }
    }
}

function makeSyntheticRGBE(W, H, rle = true) {
    const header = Buffer.from(`#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y ${H} +X ${W}\n`, 'ascii');
    const chunks = [header];
    for (let y = 0; y < H; y++) {
        const row = new Uint8Array(W * 4);
        for (let x = 0; x < W; x++) {
            const o = x * 4;
            row[o] = (x * 3 + y) & 255;
            row[o + 1] = ((x + y * 5) >> 1) & 255;
            row[o + 2] = (128 + ((x ^ y) & 63)) & 255;
            row[o + 3] = (x === 0 && y === 0) ? 0 : (128 + ((y * 7) % 12));
        }
        if (rle) {
            chunks.push(Uint8Array.from([2, 2, (W >> 8) & 255, W & 255]));
            for (let ch = 0; ch < 4; ch++) {
                let x = 0;
                while (x < W) {
                    const n = Math.min(127, W - x);
                    const blk = new Uint8Array(1 + n);
                    blk[0] = n;
                    for (let k = 0; k < n; k++) blk[1 + k] = row[(x + k) * 4 + ch];
                    chunks.push(blk);
                    x += n;
                }
            }
        } else {
            chunks.push(row);
        }
    }
    return Buffer.concat(chunks);
}

async function main() {
    const loader = await loadFrameWasm();
    const core = await loadActualBrowserFrameWasmCore();
    const refs = extractJsReferences();
    const plain = (x) => JSON.parse(JSON.stringify(x));
    const results = [];

    // =========================================================================
    // 1. Path Tracer BVH2 BLAS Builder
    // =========================================================================
    {
        const box = makeClosedBoxMesh(20);
        const boxPacked = new Uint32Array((box.positions.length / 3) * 2);
        for (let i = 0; i < box.positions.length / 3; i++) { boxPacked[i * 2] = i; boxPacked[i * 2 + 1] = 0x12340000 | i; }
        const wBox = core.buildChildPairBLAS(box.positions, [boxPacked], [box.indices], [0], [box.indices.length]);
        const jBox = refs.jsBuildBLAS(box.positions, [boxPacked], [box.indices], [0], [box.indices.length]);
        assert.equal(wBox.isClosed, true);
        assert.equal(wBox.isClosed, jBox.isClosed);
        assert.equal(wBox.triCount, jBox.triCount);
        assert.equal(wBox.nodeCount, jBox.nodeCount);
        assertBitExact(wBox.nodes, jBox.nodes, 'BLAS box nodes');
        assertBitExact(wBox.triGeom, jBox.triGeom, 'BLAS box triGeom');
        assertBitExact(wBox.triShading, jBox.triShading, 'BLAS box triShading');

        // Multi-part dense sphere (~16k tris)
        const sph = makeClosedSphereMesh(64, 128, 50);
        const halfIdx = ((sph.indices.length / 6) | 0) * 3;
        const p0Idx = sph.indices.slice(0, halfIdx), p1Idx = sph.indices.slice(halfIdx);
        const packed = new Uint32Array((sph.positions.length / 3) * 2);
        for (let i = 0; i < sph.positions.length / 3; i++) { packed[i * 2] = i; packed[i * 2 + 1] = (i * 2654435761) >>> 0; }
        const bJs = bench(() => refs.jsBuildBLAS(sph.positions, [packed, packed], [p0Idx, p1Idx], [0, halfIdx / 3], [p0Idx.length, p1Idx.length]));
        const bWasm = bench(() => core.buildChildPairBLAS(sph.positions, [packed, packed], [p0Idx, p1Idx], [0, halfIdx / 3], [p0Idx.length, p1Idx.length]));
        assert.equal(bWasm.res.isClosed, bJs.res.isClosed);
        assert.equal(bWasm.res.triCount, bJs.res.triCount);
        assertCloseArray(bWasm.res.boundsMin, bJs.res.boundsMin, 1e-6, 'BLAS sphere boundsMin');
        assertCloseArray(bWasm.res.boundsMax, bJs.res.boundsMax, 1e-6, 'BLAS sphere boundsMax');
        assert(Math.abs(bWasm.res.nodeCount - bJs.res.nodeCount) <= 4, `BLAS sphere nodeCount ${bWasm.res.nodeCount} vs ${bJs.res.nodeCount}`);
        // Also verify loader wrapper matches core bit-for-bit
        const lBox = loader.buildChildPairBLAS(box.positions, [boxPacked], [box.indices], [0], [box.indices.length]);
        assertBitExact(lBox.nodes, wBox.nodes, 'BLAS loader vs core');
        results.push({ name: 'BVH BLAS (16k tris)', jsMs: bJs.ms, wasmMs: bWasm.ms });
    }

    // =========================================================================
    // 2. Path Tracer BVH2 TLAS Builder
    // =========================================================================
    {
        for (const count of [0, 1, 2, 37, 4000]) {
            const minX = new Float32Array(count), minY = new Float32Array(count), minZ = new Float32Array(count);
            const maxX = new Float32Array(count), maxY = new Float32Array(count), maxZ = new Float32Array(count);
            let s = 1234567;
            const rnd = () => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return s / 4294967296; };
            for (let i = 0; i < count; i++) {
                const x = (rnd() - 0.5) * 1000, y = (rnd() - 0.5) * 1000, z = (rnd() - 0.5) * 1000;
                const r = 1 + rnd() * 20;
                minX[i] = x - r; minY[i] = y - r; minZ[i] = z - r;
                maxX[i] = x + r; maxY[i] = y + r; maxZ[i] = z + r;
            }
            const bJs = bench(() => refs.jsBuildTLAS(minX, minY, minZ, maxX, maxY, maxZ, count), count === 4000 ? 1 : 0, count === 4000 ? 5 : 1);
            const bWasm = bench(() => core.buildTLAS(minX, minY, minZ, maxX, maxY, maxZ, count), count === 4000 ? 1 : 0, count === 4000 ? 5 : 1);
            if (count <= 2) {
                assert.equal(bWasm.res.nodeCount, bJs.res.nodeCount, `TLAS(${count}) nodeCount`);
                assertBitExact(bWasm.res.nodes, bJs.res.nodes, `TLAS(${count}) nodes`);
                assertBitExact(bWasm.res.order, bJs.res.order, `TLAS(${count}) order`);
                assertBitExact(bWasm.res.parents, bJs.res.parents, `TLAS(${count}) parents`);
                assertBitExact(bWasm.res.childSide, bJs.res.childSide, `TLAS(${count}) childSide`);
                assertBitExact(bWasm.res.leafNode, bJs.res.leafNode, `TLAS(${count}) leafNode`);
                assertBitExact(bWasm.res.leafSide, bJs.res.leafSide, `TLAS(${count}) leafSide`);
            } else {
                // Verify complete TLAS structural, refit-link, and bounding-box invariants
                const t = bWasm.res, wWords = new Uint32Array(t.nodes.buffer, t.nodes.byteOffset, t.nodes.length);
                assert.equal(t.order.length, count);
                const seen = new Uint8Array(count);
                for (let k = 0; k < count; k++) {
                    const id = t.order[k];
                    assert(id < count && !seen[id], `TLAS(${count}) bad order[${k}]=${id}`);
                    seen[id] = 1;
                    const ln = t.leafNode[k], ls = t.leafSide[k];
                    assert(ln >= 0 && ln < t.nodeCount && (ls === 0 || ls === 1));
                    const off = ln * 16 + ls * 8;
                    const first = wWords[off + 3], cnt = wWords[off + 7];
                    assert(cnt > 0 && k >= first && k < first + cnt, `TLAS(${count}) leaf link mismatch`);
                    assert(t.nodes[off] <= minX[id] + 1e-5 && t.nodes[off + 4] >= maxX[id] - 1e-5);
                    assert(t.nodes[off + 1] <= minY[id] + 1e-5 && t.nodes[off + 5] >= maxY[id] - 1e-5);
                    assert(t.nodes[off + 2] <= minZ[id] + 1e-5 && t.nodes[off + 6] >= maxZ[id] - 1e-5);
                }
                assert.equal(t.parents[0], -1);
                for (let n = 1; n < t.nodeCount; n++) {
                    const p = t.parents[n], side = t.childSide[n];
                    assert(p >= 0 && p < t.nodeCount && (side === 0 || side === 1));
                    assert.equal(wWords[p * 16 + side * 8 + 3], n);
                    assert.equal(wWords[p * 16 + side * 8 + 7], 0);
                }
            }
            if (count === 4000) results.push({ name: 'BVH TLAS (4k instances)', jsMs: bJs.ms, wasmMs: bWasm.ms });
        }
    }

    // =========================================================================
    // 3. Radiance HDR RGBE Decoder + Env Float16 & 2D CDF Packer
    // =========================================================================
    {
        const W = 512, H = 256;
        const rleBytes = makeSyntheticRGBE(W, H, true);
        const rawBytes = makeSyntheticRGBE(64, 32, false);
        assertBitExact(core.decodeRGBE(rawBytes).data, refs.jsDecodeRGBE(rawBytes).data, 'RGBE raw');
        const bDecJs = bench(() => refs.jsDecodeRGBE(rleBytes));
        const bDecWasm = bench(() => core.decodeRGBE(rleBytes));
        assert.equal(bDecWasm.res.width, W);
        assert.equal(bDecWasm.res.height, H);
        assertBitExact(bDecWasm.res.data, bDecJs.res.data, 'RGBE RLE 512x256');
        for (const rle of [false, true]) {
            const bytes = makeSyntheticRGBE(1025, 513, rle);
            const full = refs.jsDecodeRGBE(bytes);
            const pixels = new Float32Array(512 * 256 * 4);
            for (let y = 0; y < 256; ++y) {
                const sy = Math.floor((y + 0.5) * full.height / 256);
                for (let x = 0; x < 512; ++x) {
                    const sx = Math.floor((x + 0.5) * full.width / 512);
                    const i = (sy * full.width + sx) * 4;
                    pixels.set(full.data.subarray(i, i + 4), (y * 512 + x) * 4);
                }
            }
            for (const codec of [core, loader]) {
                const sampled = codec.decodeRGBE(bytes, true);
                assert.deepEqual([sampled.width, sampled.height], [512, 256]);
                assertBitExact(codec.decodeRGBE(bytes).data, full.data, 'RGBE full resolution');
                assertBitExact(sampled.data, pixels, 'RGBE camera pixel centers and independent output');
                // The last row is skipped during sampling, but must still be validated.
                assert.throws(() => codec.decodeRGBE(bytes.subarray(0, -1), true), /Invalid RGBE/);
            }
        }
        for (const [w,h,rle] of [[65537,1,false],[16385,1,true],[1,8193,false]]) {
            const raw = makeSyntheticRGBE(w,h,rle), full = core.decodeRGBE(raw), sample = core.decodeRGBE(raw,true);
            assert.deepEqual([full.width,full.height,sample.width,sample.height],[w,h,Math.min(512,w),Math.min(256,h)]);
            const n = sample.width * sample.height;
            for (let i = 0; i < n; ++i)
                assert.equal(sample.data[i*4+1],full.data[4*Math.floor((i+.5)*w*h/n)+1]);
            assert.throws(() => core.decodeRGBE(raw.subarray(0,-1),true), /Invalid RGBE/);
        }
        assert.throws(() => core.decodeRGBE(Buffer.from('#?RGBE\n\n-Y 1 +X 2147483649\n1234')), /Invalid RGBE/);
        assert.throws(() => core.decodeRGBE(new Uint8Array([1, 2, 3, 4, 5, 6, 7, 8, 9, 10])), /Invalid RGBE/);
        results.push({ name: 'HDR RGBE Decode (512x256)', jsMs: bDecJs.ms, wasmMs: bDecWasm.ms });

        const jsPackEnv = (floatData, w, h) => {
            const half = new Uint16Array(w * h * 4);
            const marginal = new Float32Array(h);
            const conditional = new Float32Array(h * w);
            let totalWeight = 0;
            for (let y = 0; y < h; y++) {
                const sinT = Math.max(1e-4, Math.sin((y + 0.5) * Math.PI / h));
                let rowSum = 0;
                for (let x = 0; x < w; x++) {
                    const at = (y * w + x) * 4;
                    const r = floatData[at], g = floatData[at + 1], b = floatData[at + 2];
                    half[at] = refs.jsF32ToF16(r); half[at + 1] = refs.jsF32ToF16(g); half[at + 2] = refs.jsF32ToF16(b); half[at + 3] = 0x3c00;
                    const wt = Math.max(1e-4, (0.2126 * r + 0.7152 * g + 0.0722 * b)) * sinT;
                    rowSum += wt;
                    conditional[y * w + x] = rowSum;
                }
                if (rowSum > 0) {
                    const inv = 1 / rowSum;
                    for (let x = 0; x < w; x++) conditional[y * w + x] *= inv;
                    conditional[y * w + w - 1] = 1;
                }
                totalWeight += rowSum;
                marginal[y] = totalWeight;
            }
            if (totalWeight > 0) {
                const inv = 1 / totalWeight;
                for (let y = 0; y < h; y++) marginal[y] *= inv;
                marginal[h - 1] = 1;
            }
            const cdf = new Float32Array((h + h * w + 3) & ~3);
            cdf.set(marginal, 0);
            cdf.set(conditional, h);
            return { half, cdf, totalWeight };
        };
        const bPackJs = bench(() => jsPackEnv(bDecWasm.res.data, W, H));
        const bPackWasm = bench(() => core.packEnvF16Cdf(bDecWasm.res.data, W, H));
        assertBitExact(bPackWasm.res.half, bPackJs.res.half, 'Env Float16 pack');
        assertCloseArray(bPackWasm.res.cdf, bPackJs.res.cdf, 1e-6, 'Env 2D CDF');
        assert(Math.abs(bPackWasm.res.totalWeight - bPackJs.res.totalWeight) / bPackJs.res.totalWeight < 1e-12);
        results.push({ name: 'Env Float16+CDF (512x256)', jsMs: bPackJs.ms, wasmMs: bPackWasm.ms });
    }

    // =========================================================================
    // 4. XPBD/Verlet Spline Cage Physics + Higham Polar Handle Rotation
    // =========================================================================
    {
        // Closed form for semi-implicit Euler with h=1/8, g=-64, mass=2, no drag.
        // Every number here is exactly representable. Vertex 1 has zero mass.
        const drop=core.createPhysicsCage(Float64Array.of(0,100,0, 1,20,0),new Uint32Array(),new Float64Array());
        try {
            core.bindPhysics({version:1,enabled:true,masses:{moving:2},gravity:[0,-64,0],substeps:1,damping:0},
                ['moving','fixed'],drop.handle);
            for(let n=1;n<=6;n++){
                core.splinePhysicsStep(drop,1/8);
                const fall=n*(n+1)/2;
                assert.deepEqual([...drop.outPos],[0,100-fall,0, 1,20,0]);
                assert.equal(drop.step,n);
                assert.equal(drop.maxDisplacement,fall);
                assert.equal(drop.kineticEnergy,64*n*n);
            }
            core.resetPhysicsCage(drop);
            assert.deepEqual([...drop.outPos],[0,100,0, 1,20,0]);
            assert.equal(drop.kineticEnergy,0);
        } finally { core.releasePhysicsCage(drop); }

        // Fixed samples of the earlier 17-column sinusoidal cage, independent
        // of differences between JavaScript engines' trigonometric libraries.
        const depth=[0,1.917702154416812,3.365883939231586,3.989979946416218,3.637189707302727,
            2.3938885764158258,0.5644800322394689,-1.4031329107584793,-3.027209981231713,
            -3.910120470660388,-3.835697098652554,-2.8221613022815677,-1.1176619927957034,
            0.8604799523512621,2.6279463948751562,3.7519999070989556,3.957432986493527];
        const makeSplineNode = () => {
            const nx=depth.length-1,ny=16;
            const vertices = {}, segments = {}, masses = {};
            for (let y = 0; y <= ny; y++) {
                for (let x = 0; x <= nx; x++) {
                    const id = `v_${x}_${y}`;
                    vertices[id] = [x * 10, 100 - y * 10, depth[x]];
                    masses[id] = y === 0 ? 0 : 1.0;
                }
            }
            let eId = 0;
            for (let y = 0; y <= ny; y++) {
                for (let x = 0; x <= nx; x++) {
                    if (x < nx) segments[`e${eId++}`] = { a: `v_${x}_${y}`, b: `v_${x + 1}_${y}`, ha: [3, 0.5, 0.2], hb: [-3, -0.5, 0.2] };
                    if (y < ny) segments[`e${eId++}`] = { a: `v_${x}_${y}`, b: `v_${x}_${y + 1}`, ha: [0.1, -3, 0.3], hb: [-0.1, 3, -0.3] };
                }
            }
            return {
                type: 'spline_patch',
                nativeHash: 'phys_test',
                splineData: { vertices, segments },
                tags: [],
                physics: {
                    version: 1, enabled: true, masses, defaultMass: 1, gravity: [500, -9810, -200],
                    damping: 0.04, stiffness: 0.88, bendStiffness: 0.3, followStiffness: 0.05, substeps: 6,
                    groundY: 20,
                    colliders: [
                        { type: 'sphere', center: [nx * 5, 55, 0], radius: 18 },
                        { type: 'capsule', a: [20, 40, -10], b: [nx * 10 - 20, 40, 10], radius: 10 },
                    ],
                },
            };
        };

        const owner=makeSplineNode(),nodeWasm=makeSplineNode();
        const adapter=Function('window','globalThis','FrameSpline',
            extractStatement(HTML,'window.FrameSplinePhysics=')+';return window.FrameSplinePhysics;')(
                {},{frameWasm:core},{sourceNode:n=>n,request(){}});
        // Direct core calls and the real PWA adapter must publish identical data.
        const vIds = Object.keys(nodeWasm.splineData.vertices);
        const eIds = Object.keys(nodeWasm.splineData.segments);
        const vCount = vIds.length, eCount = eIds.length;
        const vMap = new Map(vIds.map((id, i) => [id, i]));
        const restPos = new Float64Array(vCount*3), edges = new Uint32Array(eCount*2), handles = new Float64Array(eCount*6);
        for(let i=0;i<vCount;i++)restPos.set(nodeWasm.splineData.vertices[vIds[i]],3*i);
        for(let i=0;i<eCount;i++) {
            const e=nodeWasm.splineData.segments[eIds[i]];
            edges.set([vMap.get(e.a),vMap.get(e.b)],2*i);
            handles.set(e.ha,6*i);handles.set(e.hb,6*i+3);
        }
        const st=core.createPhysicsCage(restPos,edges,handles);
        // Frozen solver outputs from 99c68fe. Compare every particle and both
        // handles at the original 1e-4 mm precision in explicit little-endian order.
        const digest=values=>{
            const data=Buffer.alloc(values.length*4);
            for(let i=0;i<values.length;i++){
                assert(Number.isFinite(values[i]),'Non-finite physics coordinate '+i);
                data.writeInt32LE(Math.round(values[i]*1e4),i*4);
            }
            return createHash('sha256').update(data).digest('base64');
        };
        const checkpoints=[
            [1,13622522780.517963,427.91596755630644,
                'T/OAEl8ElOPc8fsRul2LuYrbh0pGXKLQwx1gJgVxWrs=','N9fEcjkodAP3sCFnJerhAvqPy7P2ubtjWkItJ/0q2os='],
            [10,39419623.014858924,80.8248912355447,
                'S4pm0S32acglnm3fpFDPb/RuD8u/mKCN+hJ06VZTgdE=','un6UwoucCxLq4kKgq3sUUhJGRXeD72U5T3raBZNtUtY='],
            [30,897717.5379024947,80.39686884599223,
                'DPTQQaJxGgVKAWWa/PDtEv3HrH5fyTA05dmhyEcxCZs=','3eKWpXkwis5kH9xIZkhvaWOImdPIXtnrFkdEYc/8Tkc=']
        ];
        let coreMs=0,hostMs=0;
        try {
            const masses=core.bindPhysics(nodeWasm.physics,vIds,st.handle);
            assert.deepEqual(masses,{vertexCount:vCount,dynamicVertices:272,pinnedVertices:17});
            for(const [frame,ke,disp,positions,controls] of checkpoints){
                const first=st.step;
                const t0=performance.now();
                for(let i=first;i<frame;i++)core.splinePhysicsStep(st,1/60);
                coreMs+=performance.now()-t0;
                const t1=performance.now();
                let receipt;
                for(let i=first;i<frame;i++)receipt=adapter.stepNode(owner,1/60);
                hostMs+=performance.now()-t1;
                assert.equal(st.step,frame);
                assert.equal(receipt.step,frame);
                assert.equal(receipt.kineticEnergy,st.kineticEnergy);
                assert.equal(receipt.maxDisplacement,st.maxDisplacement);
                assert(Math.abs(st.kineticEnergy-ke)/ke<1e-9);
                assert(Math.abs(st.maxDisplacement-disp)<1e-6);
                assert.equal(digest(st.outPos),positions,'Physics positions, frame '+frame);
                assert.equal(digest(st.outHandles),controls,'Physics handles, frame '+frame);
                for(let i=0;i<vCount;i++){
                    const p=owner.splineData.vertices[vIds[i]];
                    for(let k=0;k<3;k++)assert.equal(p[k],st.outPos[i*3+k]);
                }
                for(let i=0;i<eCount;i++){
                    const e=owner.splineData.segments[eIds[i]];
                    for(let k=0;k<3;k++){
                        assert.equal(e.ha[k],st.outHandles[i*6+k]);
                        assert.equal(e.hb[k],st.outHandles[i*6+k+3]);
                    }
                }
            }
        } finally {
            adapter.forget(owner);
            core.releasePhysicsCage(st);
        }
        results.push({name:'XPBD Physics (289v x 30 steps)',wasmMs:coreMs});
        results.push({name:'XPBD with PWA cage publication',wasmMs:hostMs});
    }

    // =========================================================================
    // 5. Polygon Soft Selection Geodesic Dijkstra & Mesh Delete Compaction
    // =========================================================================
    {
        const grid = makeGridMesh(100, 100, 200); // 10,201 verts, 20,000 tris
        const seeds = [5050, 2525];
        const radius = 55.0;
        const mat = [1.5, 0.2, 0, 0,  -0.1, 0.8, 0.3, 0,  0, -0.2, 1.2, 0,  10, 20, 30, 1];

        const soft = { op: 'soft', vertices: grid.positions, indices: grid.indices, seeds, radius, matrix: mat };
        const bSoftJs = bench(() => refs.jsPolygonKernel(soft).weights);
        const bSoftWasm = bench(() => core.polygonKernel(soft).weights);
        const identity = { ...soft, matrix: null };
        const wNoMat = core.polygonKernel(identity).weights;
        const jNoMat = refs.jsPolygonKernel(identity).weights;
        assertCloseArray(wNoMat, jNoMat, 1e-6, 'Soft Selection weights (identity)');
        assertCloseArray(bSoftWasm.res, bSoftJs.res, 1e-6, 'Soft Selection weights (matrix) retained after next call');
        for (const radius of [-1, Infinity]) assert.throws(() => core.polygonKernel({ ...soft, radius }), /positive radius/);
        results.push({ name: 'Soft Selection Dijkstra (20k tris)', jsMs: bSoftJs.ms, wasmMs: bSoftWasm.ms });

        // Mesh Delete (vertex / edge / polygon / unchanged) with UVs
        const triCount = grid.indices.length / 3;
        const uv = new Float32Array(triCount * 6);
        for (let i = 0; i < uv.length; i++) uv[i] = (i % 97) / 97;

        const remFaces = Array.from({ length: 3000 }, (_, i) => i * 5);
        const remove = { op: 'delete', mode: 'polygon', vertices: grid.positions, indices: grid.indices, uv, removeFaces: remFaces };
        const bDelJs = bench(() => refs.jsPolygonKernel(remove));
        const bDelWasm = bench(() => core.polygonKernel(remove));
        assert.equal(bDelWasm.res.vertexCount, bDelJs.res.vertexCount);
        assert.equal(bDelWasm.res.triangleCount, bDelJs.res.triangleCount);
        assertBitExact(bDelWasm.res.vertices, bDelJs.res.vertices, 'MeshDelete polygon vertices');
        assertBitExact(bDelWasm.res.indices, bDelJs.res.indices, 'MeshDelete polygon indices');
        assertBitExact(bDelWasm.res.uv, bDelJs.res.uv, 'MeshDelete polygon uv');
        assertBitExact(bDelWasm.res.sourceFaces, bDelJs.res.sourceFaces, 'MeshDelete polygon sourceFaces');
        results.push({ name: 'Mesh Delete Compact (20k tris)', jsMs: bDelJs.ms, wasmMs: bDelWasm.ms });

        // Vertex mode + Edge mode + Unchanged no-op
        for (const selection of [
            { mode: 'vertex', removeVertices: [0, 1, 5050, 5051, 9999] },
            { mode: 'edge', removeEdges: ['0:1', '5050:5051', '5050:5151'] }
        ]) {
            const request = { op: 'delete', vertices: grid.positions, indices: grid.indices, uv, ...selection };
            const expected = refs.jsPolygonKernel(request), actual = core.polygonKernel(request);
            for (const field of ['vertices', 'indices', 'uv', 'sourceFaces'])
                assertBitExact(actual[field], expected[field], 'MeshDelete ' + selection.mode + ' ' + field);
        }
        const dNoop = core.polygonKernel({ ...remove, removeFaces: [] });
        assert.strictEqual(dNoop.vertices, grid.positions);
        assert.strictEqual(dNoop.indices, grid.indices);
        assert.strictEqual(dNoop.uv, uv);
        assert.equal(dNoop.triangleCount, triCount);
        assert.equal(dNoop.vertexCount, grid.positions.length / 3);

        // All 7 newly unified FramePolygonKernel operations (availability, boundary, loop, addPoint, closeHole, bridge, lineCut)
        const box = makeClosedBoxMesh(20);
        const avClosedJs = refs.jsPolygonKernel({ op: 'availability', vertices: box.positions, indices: box.indices });
        const avClosedWasm = core.polygonKernel({ op: 'availability', vertices: box.positions, indices: box.indices });
        assert.deepEqual(plain(avClosedWasm), plain(avClosedJs), 'Polygon availability (closed)');

        // Open box (drop top 2 triangles -> 4-edge hole)
        const openBoxIdx = box.indices.slice(0, 30);
        const openBoxUv = new Float32Array((openBoxIdx.length / 3) * 6);
        for (let i = 0; i < openBoxUv.length; i++) openBoxUv[i] = ((i * 7) % 31) / 31;
        const avOpenJs = refs.jsPolygonKernel({ op: 'availability', vertices: box.positions, indices: openBoxIdx });
        const avOpenWasm = core.polygonKernel({ op: 'availability', vertices: box.positions, indices: openBoxIdx });
        assert.deepEqual(plain(avOpenWasm), plain(avOpenJs), 'Polygon availability (open hole)');
        assert.equal(avOpenWasm.closeHole, true);

        // Boundary & Loop edge walks (openBoxIdx dropped last 2 tris [1,2,6], [1,6,5] -> hole on 1:2:6:5)
        const bndReq = { op: 'boundary', vertices: box.positions, indices: openBoxIdx, edge: '1:2' };
        assert.deepEqual(plain(core.polygonKernel(bndReq)), plain(refs.jsPolygonKernel(bndReq)), 'Polygon boundary walk');
        assert.deepEqual(plain(loader.polygonKernel(bndReq)), plain(refs.jsPolygonKernel(bndReq)), 'Polygon boundary walk (loader)');
        assert.equal(core.polygonKernel(bndReq).edges.length, 4);

        const gLoop = makeGridMesh(20, 20, 40);
        const loopReq = { op: 'loop', vertices: gLoop.positions, indices: gLoop.indices, edge: `${21 * 5 + 3}:${21 * 5 + 4}` };
        assert.deepEqual(plain(core.polygonKernel(loopReq)), plain(refs.jsPolygonKernel(loopReq)), 'Polygon quad-like edge loop');

        // AddPoint (edge split + face insert with UVs)
        const apEdgeReq = { op: 'addPoint', vertices: box.positions, indices: openBoxIdx, uv: openBoxUv, edge: '0:1', t: 0.35 };
        const apEdgeJs = refs.jsPolygonKernel(apEdgeReq), apEdgeWasm = core.polygonKernel(apEdgeReq);
        assert.equal(apEdgeWasm.createdVertex, apEdgeJs.createdVertex, 'AddPoint edge createdVertex');
        assertCloseArray(apEdgeWasm.vertices, apEdgeJs.vertices, 1e-6, 'AddPoint edge vertices');
        assertBitExact(apEdgeWasm.indices, apEdgeJs.indices, 'AddPoint edge indices');
        assertCloseArray(apEdgeWasm.uv, apEdgeJs.uv, 1e-6, 'AddPoint edge uv');
        assertBitExact(apEdgeWasm.sourceFaces, apEdgeJs.sourceFaces, 'AddPoint edge sourceFaces');

        const apFaceReq = { op: 'addPoint', vertices: box.positions, indices: openBoxIdx, uv: openBoxUv, face: 2, barycentric: [0.25, 0.5, 0.25] };
        const apFaceJs = refs.jsPolygonKernel(apFaceReq), apFaceWasm = core.polygonKernel(apFaceReq);
        assert.equal(apFaceWasm.createdVertex, apFaceJs.createdVertex, 'AddPoint face createdVertex');
        assertCloseArray(apFaceWasm.vertices, apFaceJs.vertices, 1e-6, 'AddPoint face vertices');
        assertBitExact(apFaceWasm.indices, apFaceJs.indices, 'AddPoint face indices');
        assertCloseArray(apFaceWasm.uv, apFaceJs.uv, 1e-6, 'AddPoint face uv');
        assertBitExact(apFaceWasm.sourceFaces, apFaceJs.sourceFaces, 'AddPoint face sourceFaces');

        // CloseHole
        const chReq = { op: 'closeHole', vertices: box.positions, indices: openBoxIdx, uv: openBoxUv, edge: '1:2', selectedFaces: [4, 5] };
        const chJs = refs.jsPolygonKernel(chReq), chWasm = core.polygonKernel(chReq);
        assert.equal(chWasm.triangleCount, chJs.triangleCount, 'CloseHole triangleCount');
        assertBitExact(chWasm.indices, chJs.indices, 'CloseHole indices');
        assertCloseArray(chWasm.uv, chJs.uv, 1e-6, 'CloseHole uv');
        assertBitExact(chWasm.sourceFaces, chJs.sourceFaces, 'CloseHole sourceFaces');

        // Bridge (2-edge pair + multi-edge closed hole loop)
        const twoQuadsPos = Float32Array.from([
            0,0,0, 10,0,0, 10,0,10, 0,0,10,
            0,20,0, 10,20,0, 10,20,10, 0,20,10,
        ]);
        const twoQuadsIdx = Uint32Array.from([0,1,2, 0,2,3,  4,6,5, 4,7,6]);
        const twoQuadsUv = new Float32Array(24);
        for (let i = 0; i < 24; i++) twoQuadsUv[i] = (i % 7) / 7;
        const brPairReq = { op: 'bridge', vertices: twoQuadsPos, indices: twoQuadsIdx, uv: twoQuadsUv, edges: ['0:1', '4:5'] };
        const brPairJs = refs.jsPolygonKernel(brPairReq), brPairWasm = core.polygonKernel(brPairReq);
        assertBitExact(brPairWasm.indices, brPairJs.indices, 'Bridge pair indices');
        assertCloseArray(brPairWasm.uv, brPairJs.uv, 1e-6, 'Bridge pair uv');
        assertBitExact(brPairWasm.sourceFaces, brPairJs.sourceFaces, 'Bridge pair sourceFaces');

        const brRingReq = {
            op: 'bridge', vertices: twoQuadsPos, indices: twoQuadsIdx, uv: twoQuadsUv,
            edges: ['0:1','1:2','2:3','0:3', '4:5','5:6','6:7','4:7'],
        };
        const brRingJs = refs.jsPolygonKernel(brRingReq), brRingWasm = core.polygonKernel(brRingReq);
        assert.equal(brRingWasm.triangleCount, brRingJs.triangleCount, 'Bridge ring triangleCount');
        assertBitExact(brRingWasm.indices, brRingJs.indices, 'Bridge ring indices');
        assertBitExact(brRingWasm.sourceFaces, brRingJs.sourceFaces, 'Bridge ring sourceFaces');

        // LineCut (screen + projection + UVs benchmark on 5,000-tri grid)
        const cutGrid = makeGridMesh(50, 50, 100); // 5,000 tris
        const cutVCount = cutGrid.positions.length / 3;
        const cutUv = new Float32Array((cutGrid.indices.length / 3) * 6);
        for (let i = 0; i < cutUv.length; i++) cutUv[i] = (i % 53) / 53;
        const cutScreen = new Float64Array(cutVCount * 3);
        for (let i = 0; i < cutVCount; i++) {
            cutScreen[i * 3]     = cutGrid.positions[i * 3] * 4 + 400;
            cutScreen[i * 3 + 1] = cutGrid.positions[i * 3 + 2] * 4 + 300;
            cutScreen[i * 3 + 2] = 1;
        }
        const cutReq = {
            op: 'lineCut',
            vertices: cutGrid.positions,
            indices: cutGrid.indices,
            uv: cutUv,
            screen: cutScreen,
            line: [[210, 130], [590, 470]],
        };
        const bCutJs = bench(() => refs.jsPolygonKernel({ ...cutReq }));
        const bCutWasm = bench(() => core.polygonKernel({ ...cutReq }));
        assert.equal(bCutWasm.res.vertexCount, bCutJs.res.vertexCount, 'LineCut vertexCount');
        assert.equal(bCutWasm.res.triangleCount, bCutJs.res.triangleCount, 'LineCut triangleCount');
        assertCloseArray(bCutWasm.res.vertices, bCutJs.res.vertices, 1e-5, 'LineCut vertices');
        assertBitExact(bCutWasm.res.indices, bCutJs.res.indices, 'LineCut indices');
        assertCloseArray(bCutWasm.res.uv, bCutJs.res.uv, 1e-5, 'LineCut uv');
        assertBitExact(bCutWasm.res.sourceFaces, bCutJs.res.sourceFaces, 'LineCut sourceFaces');

        // Also test 3x4 perspective projection LineCut mode
        const projCutReq = {
            op: 'lineCut',
            vertices: cutGrid.positions,
            indices: cutGrid.indices,
            uv: cutUv,
            projection: {
                matrix: [0.02, 0, 0,  0, 0, 0.02,  0, -0.02, 0,  0, 0, 0],
                rect: [0, 0, 800, 600],
                offset: [0, 0, 0],
                orthographic: false,
                zoom: 1,
                focal: 2.4,
            },
            line: [[240, 160], [560, 440]],
        };
        const pjCut = refs.jsPolygonKernel({ ...projCutReq });
        const pwCut = core.polygonKernel({ ...projCutReq });
        assert.equal(pwCut.vertexCount, pjCut.vertexCount, 'LineCut perspective vertexCount');
        assert.equal(pwCut.triangleCount, pjCut.triangleCount, 'LineCut perspective triangleCount');
        assertCloseArray(pwCut.vertices, pjCut.vertices, 1e-5, 'LineCut perspective vertices');
        assertBitExact(pwCut.indices, pjCut.indices, 'LineCut perspective indices');
        results.push({ name: 'Polygon LineCut (5k tris)', jsMs: bCutJs.ms, wasmMs: bCutWasm.ms });
    }

    // =========================================================================
    // 6. Surface Cloner CDF Area Weighting & LCG Sampling
    // =========================================================================
    {
        const grid = makeGridMesh(100, 100, 100); // 20k tris
        const cols9 = [1.0, 0.1, 0.0,  -0.05, 0.85, 0.2,  0.0, -0.1, 0.75];
        const jsAreas = (pos, idx, m) => {
            const cum = new Float64Array(idx.length / 3);
            let total = 0;
            for (let i = 0; i < idx.length; i += 3) {
                const a = idx[i] * 3, b = idx[i + 1] * 3, c = idx[i + 2] * 3;
                const ux = pos[b] - pos[a], uy = pos[b + 1] - pos[a + 1], uz = pos[b + 2] - pos[a + 2];
                const vx = pos[c] - pos[a], vy = pos[c + 1] - pos[a + 1], vz = pos[c + 2] - pos[a + 2];
                const x = uy * vz - uz * vy, y = uz * vx - ux * vz, z = ux * vy - uy * vx;
                total += Math.hypot(m[0] * x + m[3] * y + m[6] * z, m[1] * x + m[4] * y + m[7] * z, m[2] * x + m[5] * y + m[8] * z);
                cum[i / 3] = total;
            }
            return { total, cumulative: cum };
        };
        const jsLcgAdvance = (seedIn, draws) => {
            let a = 1664525, b = 1013904223, mul = 1, add = 0;
            let n = BigInt(draws);
            while (n > 0n) {
                if (n & 1n) {
                    add = (Math.imul(a, add) + b) >>> 0;
                    mul = Math.imul(mul, a) >>> 0;
                }
                b = (Math.imul(a, b) + b) >>> 0;
                a = Math.imul(a, a) >>> 0;
                n >>= 1n;
            }
            return (Math.imul(mul, seedIn >>> 0) + add) >>> 0;
        };
        const jsSampleRange = (pos, idx, cum, total, first, stride, count, seedIn) => {
            const out = new Float64Array(count * 6);
            let seed = jsLcgAdvance(seedIn, 3n * BigInt(first));
            const rand = () => { seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0; return seed / 4294967296; };
            for (let i = 0; i < count; i++) {
                const area = rand() * total;
                let lo = 0, hi = cum.length - 1;
                while (lo < hi) { const mid = (lo + hi) >>> 1; if (cum[mid] <= area) lo = mid + 1; else hi = mid; }
                const a = idx[lo * 3] * 3, b = idx[lo * 3 + 1] * 3, c = idx[lo * 3 + 2] * 3, u = Math.sqrt(rand()), v = rand();
                const ux = pos[b] - pos[a], uy = pos[b + 1] - pos[a + 1], uz = pos[b + 2] - pos[a + 2];
                const vx = pos[c] - pos[a], vy = pos[c + 1] - pos[a + 1], vz = pos[c + 2] - pos[a + 2];
                const nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, l = Math.hypot(nx, ny, nz);
                for (let k = 0; k < 3; k++) {
                    out[i * 6 + k] = pos[a + k] * (1 - u) + pos[b + k] * u * (1 - v) + pos[c + k] * u * v;
                }
                if (l > 0) { out[i * 6 + 3] = nx / l; out[i * 6 + 4] = ny / l; out[i * 6 + 5] = nz / l; }
                else { out[i * 6 + 3] = 0; out[i * 6 + 4] = 1; out[i * 6 + 5] = 0; }
                if (stride > 1) seed = jsLcgAdvance(seed, 3n * BigInt(stride - 1));
            }
            return out;
        };
        const aJs = jsAreas(grid.positions, grid.indices, cols9);
        const aWasm = surfaceHarness(core, grid.positions, grid.indices, cols9);
        assert(Math.abs(aWasm.total - aJs.total) / aJs.total < 1e-13);
        assertCloseArray(aWasm.cumulative, aJs.cumulative, 1e-9, 'Surface Cloner CDF');

        const bSampJs = bench(() => jsSampleRange(grid.positions, grid.indices, aJs.cumulative, aJs.total, 0, 1, 50000, 42));
        const bSampWasm = bench(() => aWasm.sample(0, 50000, 42));
        assertCloseArray(bSampWasm.res, bSampJs.res, 1e-11, 'Surface Cloner 50k samples');
        // Prefix stability: first 100 samples of 50k == 100-sample run
        const s100 = aWasm.sample(0, 100, 42);
        assertBitExact(s100, bSampWasm.res.subarray(0, 600), 'Surface Cloner prefix stability');
        assert.equal(aWasm.areaBuilds, 1, 'Unchanged measure should reuse worker-owned CDF');
        assert.throws(() => aWasm.sample(0, 100, 42, { key: 'zero', columns: Array(9).fill(0) }), /nondegenerate/);
        assertBitExact(aWasm.sample(0, 100, 42), s100, 'Failed changes must invalidate a partly overwritten CDF');
        assert.equal(aWasm.areaBuilds, 3);
        results.push({ name: 'Surface Cloner (50k samples)', jsMs: bSampJs.ms, wasmMs: bSampWasm.ms });

        // Bounded range/continuation sampler, asymmetric uneven-area mesh with degenerate tri,
        // seed 0, high logical offset, two source families, reflected+nonuniform transform & 9-draw PSR independence.
        const mat4Mul = (a, b) => {
            const r = new Float64Array(16);
            for (let c = 0; c < 4; c++) for (let row = 0; row < 4; row++) {
                let s = 0;
                for (let k = 0; k < 4; k++) s += a[k * 4 + row] * b[c * 4 + k];
                r[c * 4 + row] = s;
            }
            return r;
        };
        const mat4Inv = (m) => {
            const c0 = [m[0], m[1], m[2]], c1 = [m[4], m[5], m[6]], c2 = [m[8], m[9], m[10]];
            const cross = (u, v) => [u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0]];
            const dot = (u, v) => u[0]*v[0]+u[1]*v[1]+u[2]*v[2];
            const r0 = cross(c1, c2), r1 = cross(c2, c0), r2 = cross(c0, c1), det = dot(c0, r0);
            const o = Float64Array.from([1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]);
            for (let k = 0; k < 3; k++) { o[k*4] = r0[k]/det; o[k*4+1] = r1[k]/det; o[k*4+2] = r2[k]/det; }
            for (let row = 0; row < 3; row++) o[12+row] = -(o[row]*m[12]+o[4+row]*m[13]+o[8+row]*m[14]);
            return o;
        };
        const refSurfaceFrame = (world, distributor, sample) => {
            const inv = mat4Inv(world), toCloner = mat4Inv(distributor);
            const cross = (u, v) => [u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0]];
            const dot = (u, v) => u[0]*v[0]+u[1]*v[1]+u[2]*v[2];
            const unit = v => { const l = Math.hypot(...v); return l > 1e-12 ? v.map(x => x / l) : [0, 1, 0]; };
            const pt = (m, v, w = 1) => [0,1,2].map(r => m[r]*v[0]+m[4+r]*v[1]+m[8+r]*v[2]+m[12+r]*w);
            const point = pt(world, sample.subarray(0, 3), 1), normal = Array.from(sample.subarray(3, 6));
            const y = unit([0,4,8].map(j => dot(normal, inv.subarray(j, j+3))));
            const nx = unit(normal), up = Math.abs(nx[1]) < 0.95 ? [0,1,0] : [0,0,1];
            const cz = unit(cross(nx, up)), localTan = cross(cz, nx);
            const cr = cross(pt(world, localTan, 0), y), cl = Math.hypot(...cr);
            const z = cl > 1e-12 ? cr.map(x => x / cl) : unit(cross(Math.abs(y[0]) < 0.8 ? [1,0,0] : [0,0,1], y));
            const x = cross(y, z);
            const wf = Float64Array.from([...x, 0, ...y, 0, ...z, 0, ...point, 1]);
            return mat4Mul(toCloner, wf);
        };
        const refApplyPsr = (frame, p, index) => {
            let s = jsLcgAdvance(p.seed >>> 0, 9n * BigInt(index));
            const randSym = () => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return s / 2147483648 - 1; };
            const rx = randSym() * p['random angle x'] * Math.PI / 180;
            const ry = randSym() * p['random angle y'] * Math.PI / 180;
            const rz = randSym() * p['random angle z'] * Math.PI / 180;
            const rotX = Float64Array.from([1,0,0,0, 0,Math.cos(rx),Math.sin(rx),0, 0,-Math.sin(rx),Math.cos(rx),0, 0,0,0,1]);
            const rotY = Float64Array.from([Math.cos(ry),0,-Math.sin(ry),0, 0,1,0,0, Math.sin(ry),0,Math.cos(ry),0, 0,0,0,1]);
            const rotZ = Float64Array.from([Math.cos(rz),Math.sin(rz),0,0, -Math.sin(rz),Math.cos(rz),0,0, 0,0,1,0, 0,0,0,1]);
            const v = mat4Mul(mat4Mul(rotX, rotY), rotZ);
            const sx0 = Math.max(1e-6, 1 + randSym() * p['random scale x'] / 100);
            const sy0 = Math.max(1e-6, 1 + randSym() * p['random scale y'] / 100);
            const sz0 = Math.max(1e-6, 1 + randSym() * p['random scale z'] / 100);
            const sx = sx0, sy = p['uniform scale'] ? sx0 : sy0, sz = p['uniform scale'] ? sx0 : sz0;
            for (let k = 0; k < 3; k++) { v[k] *= sx; v[4+k] *= sy; v[8+k] *= sz; }
            const out = mat4Mul(frame, v);
            out[12] += randSym() * p['random position x'];
            out[13] += randSym() * p['random position y'];
            out[14] += randSym() * p['random position z'];
            return out;
        };

        // 5 asymmetric triangles: areas ~0.25, ~100, 0 (degenerate), ~1, ~5
        const asymPos = Float32Array.from([
            0.2, 0.1, -0.3,   0.9, 0.1, -0.3,   0.2, 0.8142857, 0.1,  // small (~0.25)
            2.0, -1.0, 1.0,   16.1421, -1.0, 1.0,  3.5, 13.1421, 5.2, // huge (~100)
            5.0, 5.0, 5.0,    6.0, 6.0, 6.0,    7.0, 7.0, 7.0,        // degenerate (0)
            -3.0, 2.0, -4.0,  -1.2, 2.3, -4.0,  -2.9, 3.1, -3.5,      // medium-small (~1)
            -10.0, 0.5, 2.0,  -6.5, 0.8, 2.2,   -9.8, 3.3, 4.1,       // medium (~5)
        ]);
        const asymIdx = Uint32Array.from([0,1,2, 3,4,5, 6,7,8, 9,10,11, 12,13,14]);
        // Reflected (det < 0) + nonuniform scale + rotation + translation
        const rxT = 0.41, ryT = -0.63, rzT = 0.27;
        const tRot = mat4Mul(
            mat4Mul(Float64Array.from([1,0,0,0, 0,Math.cos(rxT),Math.sin(rxT),0, 0,-Math.sin(rxT),Math.cos(rxT),0, 0,0,0,1]),
                    Float64Array.from([Math.cos(ryT),0,-Math.sin(ryT),0, 0,1,0,0, Math.sin(ryT),0,Math.cos(ryT),0, 0,0,0,1])),
            Float64Array.from([Math.cos(rzT),Math.sin(rzT),0,0, -Math.sin(rzT),Math.cos(rzT),0,0, 0,0,1,0, 0,0,0,1])
        );
        const targetWorld = mat4Mul(tRot, Float64Array.from([-1.5,0,0,0, 0,0.7,0,0, 0,0,2.3,0, 12.5,-4.25,8.75,1]));
        const clonerWorld = Float64Array.from([0.8,0.6,0,0, -0.6,0.8,0,0, 0,0,1,0, -3.0,7.5,2.25,1]);
        const axesW = [0, 4, 8].map(k => Array.from(targetWorld.subarray(k, k + 3)));
        const cross3 = (u, v) => [u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0]];
        const cof = [0, 1, 2].map(i => cross3(axesW[(i + 1) % 3], axesW[(i + 2) % 3]));
        const maxCof = Math.max(...cof.map(v => Math.hypot(...v)));
        const asymCols9 = cof.flatMap(v => v.map(x => x / maxCof));

        const asymAreas = surfaceHarness(core, asymPos, asymIdx, asymCols9);
        const loaderAreas = surfaceHarness(loader, asymPos, asymIdx, asymCols9);
        const asymJsAreas = jsAreas(asymPos, asymIdx, asymCols9);
        assertCloseArray(asymAreas.cumulative, asymJsAreas.cumulative, 1e-12, 'Asymmetric surface CDF');

        for (const seed of [0, 42, 0xfffffffe]) {
            const full700 = asymAreas.sample(0, 700, seed);
            const loader700 = loaderAreas.sample(0, 700, seed);
            assertBitExact(full700, loader700, `Surface range browser vs loader seed=${seed}`);
            const ref700 = jsSampleRange(asymPos, asymIdx, asymAreas.cumulative, asymAreas.total, 0, 1, 700, seed);
            assertCloseArray(full700, ref700, 1e-11, `Surface range vs JS ref seed=${seed}`);

            // Partitioned chunks crossing batch boundaries (256)
            const chunkSizes = [1, 17, 256, 257, 169];
            const stitched = new Float64Array(700 * 6);
            let off = 0;
            for (const sz of chunkSizes) {
                const part = asymAreas.sample(off, sz, seed);
                stitched.set(part, off * 6);
                off += sz;
            }
            assertBitExact(stitched, full700, `Partitioned surface samples seed=${seed}`);

            // Prefix stability (count edit 700 -> 300)
            const prefix300 = asymAreas.sample(0, 300, seed);
            assertBitExact(prefix300, full700.subarray(0, 300 * 6), `Surface range prefix seed=${seed}`);

            // The worker returns contiguous pages. The native placement iterator below
            // selects the two alternating source families within each page.
            for (let first = 0; first < 2; ++first) {
                const expected = jsSampleRange(asymPos, asymIdx, asymAreas.cumulative, asymAreas.total, first, 2, 350, seed);
                for (let i = 0; i < 350; i++) {
                    const base = (first + 2 * i) * 6;
                    assertCloseArray(full700.subarray(base, base + 6), expected.subarray(i * 6, i * 6 + 6), 1e-11, 'Family sample');
                }
            }
        }
        for (const first of [10000007, 2 ** 32 + 7, Number.MAX_SAFE_INTEGER - 16]) {
            const expected = jsSampleRange(asymPos, asymIdx, asymAreas.cumulative, asymAreas.total, first, 1, 16, 0);
            assertCloseArray(asymAreas.sample(first, 16, 0), expected, 1e-11, 'High-offset surface range');
        }

        // Reflected+nonuniform target + non-identity Cloner + random PSR through Mode 5 clonerPlacements
        const psrParams = {
            type: 'object', seed: 0,
            'random position x': 3.5, 'random position y': -2.0, 'random position z': 1.25,
            'random angle x': 37, 'random angle y': -53, 'random angle z': 19,
            'uniform scale': false,
            'random scale x': 25, 'random scale y': 12, 'random scale z': 30,
        };
        const full600 = asymAreas.sample(0, 600, 0);
        for (const stride of [1, 2]) for (let first = 0; first < stride; first++) {
            const dist = {
                length: 600,
                surface: {
                    world: targetWorld,
                    distributor: clonerWorld,
                    writeSample(idx, dst, base) { dst.set(full600.subarray(idx * 6, idx * 6 + 6), base); },
                },
            };
            const next = core.clonerPlacements(psrParams, dist, first, stride);
            const leaf = Float64Array.of(-1.5,0,0,0, .25,1,0,0, 0,0,.5,0, 17,23,41,1);
            const composed = core.clonerPlacements(psrParams, dist, first, stride, leaf);
            for (let idx = first; idx < 600; idx += stride) {
                const actual = next();
                const expected = refApplyPsr(refSurfaceFrame(targetWorld, clonerWorld, full600.subarray(idx * 6, idx * 6 + 6)), psrParams, idx);
                const row = composed();
                for(let axis=0;axis<3;++axis){
                    assert.equal(row[axis],actual[axis]*-1.5);
                    assert.equal(row[axis+4],actual[axis]*.25+actual[axis+4]);
                    assert.equal(row[axis+8],actual[axis+8]*.5);
                    assert.equal(row[axis+12],actual[axis]*17+actual[axis+4]*23+actual[axis+8]*41+actual[axis+12]);
                }
                assertCloseArray(actual, expected, 1e-10, `Mode 5 surface frame + PSR stride=${stride} idx=${idx}`);
            }
        }

        // Ensure production surfaceWorker no longer has the 10M cutoff or duplicate JS fallback sampler
        const swSrc = extractBetween('function surfaceWorker(){', 'function disposeSurfaceSampler(');
        assert(!/10000000|MAX_CHUNK/.test(swSrc), 'surfaceWorker must not retain the 10M WASM cutoff');
        assert(!/1664525/.test(swSrc), 'surfaceWorker must not retain a duplicate JS LCG sampler');

        // 6b. Shared C++23 ClonerPathPlan (Mode 6 clonerPlacements)
        assert.equal(typeof core.createClonerPath, 'function', 'browser FrameWasmCore missing createClonerPath');
        assert.equal(typeof loader.createClonerPath, 'function', 'frame_wasm_loader missing createClonerPath');

        const refPathTransform = (m, p) => [
            m[0]*p[0] + m[4]*p[1] + m[8]*p[2]  + m[12],
            m[1]*p[0] + m[5]*p[1] + m[9]*p[2]  + m[13],
            m[2]*p[0] + m[6]*p[1] + m[10]*p[2] + m[14],
        ];
        const refPathFrame = (a, b, s, e, d, tangent) => {
            const dx = b[0]-a[0], dy = b[1]-a[1], dz = b[2]-a[2];
            const t = e > s ? (d - s) / (e - s) : 0;
            const pt = [a[0]+dx*t, a[1]+dy*t, a[2]+dz*t];
            if (!tangent) return Float64Array.from([1,0,0,0, 0,1,0,0, 0,0,1,0, pt[0],pt[1],pt[2],1]);
            const dl = Math.hypot(dx, dy, dz);
            const x = dl > 0 ? [dx/dl, dy/dl, dz/dl] : [1, 0, 0];
            const up = Math.abs(x[1]) < 0.95 ? [0, 1, 0] : [0, 0, 1];
            const cr = [x[1]*up[2]-x[2]*up[1], x[2]*up[0]-x[0]*up[2], x[0]*up[1]-x[1]*up[0]];
            const cl = Math.hypot(...cr);
            const z = cl > 1e-12 ? cr.map(v => v/cl) : [0, 0, 1];
            const y = [z[1]*x[2]-z[2]*x[1], z[2]*x[0]-z[0]*x[2], z[0]*x[1]-z[1]*x[0]];
            return Float64Array.from([x[0],x[1],x[2],0, y[0],y[1],y[2],0, z[0],z[1],z[2],0, pt[0],pt[1],pt[2],1]);
        };
        const refBuildPathPlan = (seqs, rel, step, offset, tangent) => {
            const rows = [];
            let total = 0;
            for (const seq of seqs) {
                const pts = [];
                for (const p of seq.points) {
                    const q = refPathTransform(rel, p);
                    if (!pts.length || q.some((v, i) => v !== pts.at(-1)[i])) pts.push(q);
                }
                if (pts.length < 2) continue;
                const lens = [0];
                for (let i = 1; i < pts.length; i++) {
                    lens.push(lens.at(-1) + Math.hypot(pts[i][0]-pts[i-1][0], pts[i][1]-pts[i-1][1], pts[i][2]-pts[i-1][2]));
                }
                const dist = lens.at(-1);
                if (!(dist > 0 && Number.isFinite(dist))) throw Error('Bad path length');
                const nom = Math.max(1, Math.floor(dist / step + 1e-10) + (seq.closed ? 0 : 1));
                let first = 0, end = nom;
                if (!seq.closed) {
                    const bound = isEnd => {
                        let lo = 0, hi = nom;
                        while (lo < hi) {
                            const mid = lo + Math.floor((hi - lo) / 2);
                            const dv = mid * step + offset;
                            if (isEnd ? dv > dist + 1e-9 : dv >= 0) hi = mid;
                            else lo = mid + 1;
                        }
                        return lo;
                    };
                    first = bound(false); end = bound(true);
                }
                if (end > first) { rows.push({ pts, lens, dist, closed: seq.closed, first, start: total }); total += end - first; }
            }
            return {
                length: total,
                at(idx) {
                    let a = 0, b = rows.length - 1;
                    while (a < b) { const j = a + Math.ceil((b - a) / 2); if (rows[j].start <= idx) a = j; else b = j - 1; }
                    const row = rows[a];
                    let d = (row.first + (idx - row.start)) * step + offset;
                    if (row.closed) d = ((d % row.dist) + row.dist) % row.dist;
                    let lo = 1, hi = row.pts.length - 1;
                    while (lo < hi) { const j = lo + Math.floor((hi - lo) / 2); if (row.lens[j] < d) lo = j + 1; else hi = j; }
                    return refPathFrame(row.pts[lo - 1], row.pts[lo], row.lens[lo - 1], row.lens[lo], d, tangent);
                }
            };
        };

        const pathSeqs = [
            { closed: false, points: [[0,0,0],[5e-11,0,0],[60,0,0],[120,40,15],[180,40,-10]] },
            { closed: true,  points: [[0,0,0],[45,0,0],[45,45,0],[0,45,0],[0,0,0]] },
        ];
        const pathRel = Float64Array.from([
            0.7,0.5,-0.2,0,  -0.4,0.8,0.3,0,  0.3,-0.1,1.1,0,  11.5,-7.25,4.5,1
        ]);
        const pathStep = 1.25, pathOffset = -0.75; // >256 placements across open + closed sequences
        for (const tangent of [false, true]) {
            const pPlan = core.createClonerPath(pathSeqs, pathRel, pathStep, pathOffset, tangent);
            const lPlan = loader.createClonerPath(pathSeqs, pathRel, pathStep, pathOffset, tangent);
            const ref = refBuildPathPlan(pathSeqs, pathRel, pathStep, pathOffset, tangent);
            try {
                assert.equal(pPlan.length, ref.length, `ClonerPathPlan length tangent=${tangent}`);
                assert.equal(lPlan.length, ref.length, `Loader ClonerPathPlan length tangent=${tangent}`);
                assert.ok(pPlan.length > 260, 'ClonerPathPlan must cross 256-placement WASM batch boundary');
                const pParams = {
                    type: 'object', align: tangent ? 'tangent' : 'parallel', seed: 0,
                    'random position x': 2.5, 'random position y': 1.25, 'random position z': 0.75,
                    'random angle x': 25, 'random angle y': 40, 'random angle z': 15,
                    'uniform scale': false,
                    'random scale x': 18, 'random scale y': 9, 'random scale z': 22,
                };
                for (const stride of [1, 2]) for (let first = 0; first < stride; first++) {
                    const nextC = core.clonerPlacements(pParams, { length: pPlan.length, pathHandle: pPlan.handle }, first, stride);
                    const nextL = loader.clonerPlacements(pParams, { length: lPlan.length, pathHandle: lPlan.handle }, first, stride);
                    for (let idx = first; idx < pPlan.length; idx += stride) {
                        const gotC = nextC();
                        const gotL = nextL();
                        const exp = refApplyPsr(ref.at(idx), pParams, idx);
                        assertCloseArray(gotC, exp, 1e-12, `Mode 6 ClonerPathPlan core tangent=${tangent} s=${stride} i=${idx}`);
                        assertBitExact(gotC, gotL, `Mode 6 ClonerPathPlan core vs loader tangent=${tangent} s=${stride} i=${idx}`);
                    }
                }
            } finally {
                pPlan.dispose();
                lPlan.dispose();
            }
        }
        // Invalid inputs rejected cleanly
        assert.throws(() => core.createClonerPath(pathSeqs, pathRel, 0, 0, false));
        assert.throws(() => core.createClonerPath(pathSeqs, pathRel, -1, 0, false));
        assert.throws(() => core.createClonerPath(pathSeqs, pathRel, 1, Infinity, false));
        // Only identical endpoints collapse. Even short paths retain their tangent and spacing.
        const identity = Float64Array.from([1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]);
        for (const api of [core, loader]) for (const [length, step, count] of [[0, 1, 0], [1e-12, 1, 1], [1e-12, 5e-13, 3]]) {
            const plan = api.createClonerPath([{ closed: false, points: [[0,0,0],[0,length,0]] }], identity, step, 0, true);
            try {
                assert.equal(plan.length, count);
                if (!count) continue;
                const next = api.clonerPlacements({ type: 'object', align: 'tangent' }, { length: count, pathHandle: plan.handle }, 0, 1);
                for (let i = 0; i < count; ++i) {
                    const m = next();
                    assert.equal(m[1], 1);
                    assert.equal(m[13], i * step);
                }
            } finally { plan.dispose(); }
        }
        // Ensure production frameClonerPathPlan no longer duplicates JS binary search / arc-length table
        const pathPlanSrc = extractBetween('function frameClonerPathPlan(', 'function clonerDraftFits(');
        assert(!/while\(lo<hi\)|lengths\.push/.test(pathPlanSrc), 'frameClonerPathPlan must delegate to WASM ClonerPathPlan');
    }

    // =========================================================================
    // 7. Draw the complete boundary of a 51,200-triangle Organic plan.
    // =========================================================================
    {
        const {data} = core.splinePrimitive('square', {'side 1':100, 'side 2':100}, true, true);
        const resolved = core.resolveCage(data), n = 160;
        const {res:plan, ms} = bench(() => core.compileFastPatchTopology(data, resolved, {mode:'organic', subdiv:n}));
        const {indices, lines, uniqueEdges, vertexCount, triangleCount, lineStream} = plan;
        assert.equal(vertexCount, (n+1)**2);
        assert.equal(uniqueEdges, 3*n*n + 2*n);
        assert.equal(triangleCount, 2*n*n);
        const {flags, refs} = checkDrawOrder(plan);
        assert.equal(refs.length, 8*n);
        assert.equal(new Set(plan.cageSubEdgeRefs.filter((_,i) => !(i%2))).size, 4);
        assert.equal(flags.reduce((sum,x) => sum + (x&1) + (x>>1&1) + (x>>2&1), 0), 4*n);
        // SHA of the same topology on embedded core sha256-B7B7Je7HRTgZJ245giuxhM6JYSYygHFeLeLps8xkUlE=.
        const hash = createHash('sha256');
        for (const row of [indices, lines, lineStream, flags]) hash.update(row);
        assert.equal(hash.digest('base64'), '6JlYRhipY785TXq6EUL4FO49vmkL81B3ZDUdshCeuwQ=');
        results.push({ name:'FastPatch Organic topology and wire (51k tris)', wasmMs:ms });
    }

    // =========================================================================
    // 8. Mesh UV Unwrap (all 6 Web methods) & UV Stats
    // =========================================================================
    {
        const grid = makeGridMesh(80, 80, 100); // 12,800 tris
        const T = grid.indices.length / 3;
        const makeLoops3D = (subset) => subset.map(f => {
            const i0 = grid.indices[f * 3] * 3, i1 = grid.indices[f * 3 + 1] * 3, i2 = grid.indices[f * 3 + 2] * 3;
            return [
                [grid.positions[i0], grid.positions[i0 + 1], grid.positions[i0 + 2]],
                [grid.positions[i1], grid.positions[i1 + 1], grid.positions[i1 + 2]],
                [grid.positions[i2], grid.positions[i2 + 1], grid.positions[i2 + 2]],
            ];
        });
        const allFaces = Array.from({ length: T }, (_, i) => i);
        const subFaces = Array.from({ length: 500 }, (_, i) => i * 7);

        for (const method of ['atlas', 'box', 'planar', 'cylindrical', 'spherical', 'grid']) {
            const axis = method === 'planar' ? 'z' : method === 'cylindrical' ? 'x' : 'y';
            const jRes = refs.jsUvProjectPoints3D(makeLoops3D(subFaces), method, axis, 0.015, 1.25);
            const jFlat = new Float32Array(subFaces.length * 6);
            for (let i = 0; i < subFaces.length; i++) {
                jFlat[i * 6] = jRes[i][0][0]; jFlat[i * 6 + 1] = jRes[i][0][1];
                jFlat[i * 6 + 2] = jRes[i][1][0]; jFlat[i * 6 + 3] = jRes[i][1][1];
                jFlat[i * 6 + 4] = jRes[i][2][0]; jFlat[i * 6 + 5] = jRes[i][2][1];
            }
            const projected = core.uvUnwrapMesh(grid.positions, grid.indices, method, axis, 0.015, 1.25, subFaces);
            const wFlat = new Float32Array(subFaces.length * 6);
            subFaces.forEach((face,i)=>wFlat.set(projected.uv.subarray(face*6,face*6+6),i*6));
            assert.deepEqual(projected.stats, core.uvStats(projected.uv,T));
            if (method !== 'atlas') {
                assertCloseArray(wFlat, jFlat, 1e-5, `UV unwrap (${method})`);
            } else {
                // On symmetric grids, equal-height rects can tie-break differently in shelf-pack;
                // verify exact bounds, area, flipped, outOfRange, islandCount, and per-tri area preservation.
                const jStatsA = refs.jsUvComputeStats(jRes);
                const wStatsA = core.uvStats(wFlat, subFaces.length);
                assert.equal(wStatsA.flippedCount, jStatsA.flippedCount, 'UV atlas flipped');
                assert.equal(wStatsA.outOfUnitRangeCount, 0, 'UV atlas in [0,1]^2');
                assert.equal(wStatsA.islandCount, jStatsA.islandCount, 'UV atlas islands');
                assert(Math.abs(wStatsA.uvArea - jStatsA.uvArea) < 1e-5, `UV atlas area ${wStatsA.uvArea} vs ${jStatsA.uvArea}`);
                // Also verify strict coordinate match on an asymmetric mesh with distinct triangle sizes
                const asymPos = Float32Array.from([0,0,0, 10,0,0, 0,7,0,  0,0,0, 0,0,15, 4,11,0]);
                const asymIdx = Uint32Array.from([0,1,2, 3,4,5]);
                const aj = refs.jsUvProjectPoints3D([[[0,0,0],[10,0,0],[0,7,0]], [[0,0,0],[0,0,15],[4,11,0]]], 'atlas', 'y', 0.015, 1);
                const ajFlat = Float32Array.from(aj.flat(2));
                const {uv:awFlat} = core.uvUnwrapMesh(asymPos, asymIdx, 'atlas', 'y', 0.015, 1, null);
                assertCloseArray(awFlat, ajFlat, 1e-6, 'UV unwrap (atlas asymmetric)');
            }

            // Compare uvStats on unwrapped output
            const jLoops = [];
            for (let i = 0; i < subFaces.length; i++) {
                const o = i * 6;
                jLoops.push([[wFlat[o], wFlat[o + 1]], [wFlat[o + 2], wFlat[o + 3]], [wFlat[o + 4], wFlat[o + 5]]]);
            }
            const jsSt = refs.jsUvComputeStats(jLoops);
            const wSt = core.uvStats(wFlat, subFaces.length);
            assert.equal(wSt.flippedCount, jsSt.flippedCount, `UV stats flipped (${method})`);
            assert.equal(wSt.outOfUnitRangeCount, jsSt.outOfUnitRangeCount, `UV stats outOfRange (${method})`);
            assert.equal(wSt.islandCount, jsSt.islandCount, `UV stats islands (${method})`);
            assert(Math.abs(wSt.uvArea - jsSt.uvArea) < 1e-5, `UV stats area (${method})`);
            assertCloseArray(wSt.bounds.min, jsSt.bounds.min, 1e-6, `UV stats min (${method})`);
            assertCloseArray(wSt.bounds.max, jsSt.bounds.max, 1e-6, `UV stats max (${method})`);
        }

        {
            const max=3.4028234663852886e38,min=2**-149;
            const params=[
                [0,0,50,0,50,0,0,0,4,0,0,0,0,50,100,0,1,1.5,0,1],
                [220,3,10,300,46,22,17.5,35,3,1,2,0,2,55,12.5,-15,-1,2.42,37,.001],
                [360,.00001,51,max*100,100,100,100,max*100,1,2,3,4,3,100,0,-max*100,-1,4,100,max],
                [29,100,0,1e-6,47.001,0,0,0,2,3,1,0,0,50,25,-0,-1,1,0,min]
            ].map(v=>Float64Array.from(v));
            const layers=new Map([['c',4100],['n',8193],['normal:c',12289]]);
            const maps=[undefined,['c','','','','','','n'],['c'],['c','','','','','','n']];
            const read=(i,field)=>field==='parameters'?params[i]:maps[i];
            let actual;
            assert.deepEqual(Array.from(core.studioFill(0),l=>l.sharp),[56,48,64]);
            assert.deepEqual(Array.from(core.studioFill(1),l=>l.energy),[.62430,.91043]);
            assert.equal(core.studioFill(300).length,0);
            core.materialProfiles([0,1,2,3],read,layers,data=>actual=data.slice());
            core.materialProfiles([0],(_id,k)=>k==='parameters'?params[0].subarray(0,8):undefined,layers,data=>{
                assert.deepEqual(data.slice(28,56),actual.slice(28,56),'short HASH rows use canonical numeric defaults');
            });
            assert.deepEqual(actual.slice(0,28),new Float32Array(28),'slot zero remains the no-binding sentinel');
            let traced;
            core.materialProfiles([0,1,2,3],read,layers,(values,flags)=>{
                traced=values.slice();
                assert.equal(flags,31,'PT combined material flags');
            },new Map([['c',true]]));
            assert.deepEqual(traced.slice(0,32),traced.slice(32,64),'PT slot zero is the shaded default');
            const words=new Uint32Array(traced.buffer);
            for(let i=0;i<params.length;i++){
                const v=params[i],l=v[2]/100,a=v[1]/100*Math.min(l,1-l);
                const rgb=[0,8,4].map(n=>{const k=(n+v[0]/30)%12;return (l-a*Math.max(Math.min(k-3,9-k,1),-1))**2.2;});
                const expected=Float32Array.from([...rgb,v[3]/100,v[4]/100,v[5]/100,1-v[6]/100,v[7]/100,
                    i?4100:0,0,0,0,0,0,!i?0:i===2?12289:8193,0,...v.slice(8,12),v[14]/100,v[12],v[13]/100,
                    v[15]/100,i===2?1:v[16],v[19],v[17],v[18]/100]);
                assert.deepEqual(actual.slice((i+1)*28,(i+2)*28),expected,'exact GPU material profile '+i);
                const pt=Float32Array.from([...expected.slice(0,20),v[12],v[13]/100,v[14]/100,v[15]/100,
                    i===2?1:v[16],0,v[17],v[18]/100,v[19],0,0,0]);
                pt[6]=v[6]/100;
                new Uint32Array(pt.buffer)[29]=[0,25,30,26][i];
                assert.deepEqual(words.slice((i+1)*32,(i+2)*32),new Uint32Array(pt.buffer),'exact PT material words '+i);
            }
            core.materialProfiles([1],(id,key)=>key==='maps'?['c','c']:read(id,key),layers,
                (_,flags)=>assert.equal(flags,57,'PT identifies the shared alpha channel'),null);
        }
        const finishes=[{h:0},{h:-0},{sssRadius:1e-9},{h:0,map:'A'},{h:0},{h:0,map:'A'},{h:0,map:'B'}];
        assert.deepEqual([...core.materialCleanupPlan(finishes,0xffffffff,null,m=>m.map,[4,5,1,3,2,6,0]).remap],
            [[3,5],[0,4]],'stable material order, map identities, signed zero and the last Float64 field');
        const materialLayout={ranges:[[5,32],[37,6],[0,5]]},bits=new Uint32Array(2);
        core.patchMask(materialLayout,bits,[1,2]);
        assert.deepEqual([...bits],[31,0x7e0]);
        assert.deepEqual(core.patchMask(materialLayout,bits),[1,2]);
        bits[0]|=32;
        assert.deepEqual(core.patchMask(materialLayout,bits),[],'partial masks cannot claim the complete cell');
        core.patchMask(materialLayout,bits,[0]);
        assert.deepEqual([...bits],[0xffffffe0,31]);
        assert.throws(()=>core.patchMask(materialLayout,bits,[3]),/material layout/);
        {
            const rows=[
                {start:2,count:2,material:1},
                {start:22,count:16,material:70000},
                {start:32,count:33,material:3},
                {start:66,count:3,material:70000},
                {start:47,count:7},{start:58,count:0,material:21}
            ];
            const groups=[];
            core.materialMasks(rows,1,69,(id,words)=>groups.push([id,...words()]));
            assert.deepEqual(groups,[[70000,0xffc00000,63,28],[3,0,0xffffffff,1]]);
            assert.throws(()=>core.materialMasks([{start:92,count:4,material:17}],1,95,()=>{}),/face range/);
            for(let first=0;first<32;first++){
                const slots=core.materialSlots(70,first,8);
                try{
                    slots.overlay(Uint32Array.of(0xffffffff),0,17);
                    slots.reset(5);
                    for(const [id,...words]of groups)
                        slots.overlay(Uint32Array.from(words),0,id);
                    assert.deepEqual(slots.snapshot(),Uint32Array.from({length:70},(_,i)=>{
                        const f=first+i;
                        if(f>=32&&f<65)return 3;
                        if(f>=22&&f<32||f>=66&&f<69)return 70000;
                        return 5;
                    }),'Compound masks, rightmost wins across word and range boundaries');
                }finally{slots.close();}
            }
        }
        const patch=[[[0,0,13],[9,0,-29]],[[3,4,0],[2,4,-3],[0,0,0]],[[0,0,0],[2,0,0],[2,1,0],[0,1,0]],
            [[1,2,3],[2,4,6],[3,6,9],[2,4,9],[0,1,1]]];
        for (const method of ['atlas','box','planar','cylindrical','spherical','grid']) for (const axis of ['x','y','z']) {
            const expected=jsUv.uvProjectPoints3D(patch,method,axis,.015,1.25);
            const actual=core.uvUnwrapCells(patch,method,axis,.015,1.25);
            assertCloseArray(actual.flat(2),expected.flat(2),1e-12,'UV cells '+method+' '+axis);
            const stats=core.uvStats(Float64Array.from(actual.flat(2)),0,Uint32Array.from(actual,loop=>loop.length));
            const reference=jsUv.uvComputeStats(expected);
            assert.equal(stats.islandCount,reference.islandCount);
            assert.equal(stats.flippedCount,reference.flippedCount);
            assert(Math.abs(stats.uvArea-reference.uvArea)<1e-10);
        }
        {
            const vertices=Float32Array.of(0,0,0, 1,0,0, 0,1,0),indices=Uint32Array.of(0,1,2,0,1,2,0,1,2);
            const old=new Float32Array(20).fill(-3),target=old.subarray(1,19);
            const run=faces=>core.uvUnwrapMesh(vertices,indices,'grid','z',.125,1,faces,target);
            const projected=run([2,0,2]);
            assert.deepEqual(projected.uv,Float32Array.of(.5625,.0625,.9375,.0625,.75,.4375,
                -3,-3,-3,-3,-3,-3, .0625,.5625,.4375,.5625,.25,.9375));
            assert.deepEqual(projected.stats,core.uvStats(target,3));
            const saved=old.slice();
            assert.deepEqual(run([]).uv,saved.subarray(1,19));
            for(const id of [3,-1,2**32,1.5,NaN])assert.throws(()=>run([1,id]),/UV element/);
            assert.deepEqual(old,saved,'Invalid UV unwrap cannot publish partial edits');
        }
        const edited=Float64Array.of(.125,.25,.75,.5);
        core.uvTransform(edited,{scale:[2,1],translate:[.25,0],pivot:[0,0]});
        assert.deepEqual(edited,Float64Array.of(.5,.25,1.75,.5));
        assert.throws(()=>core.uvTransform(edited,{scale:[1e40,1]}),/UV scale/);
        assert.deepEqual(edited,Float64Array.of(.5,.25,1.75,.5),'Invalid transforms do not mutate the input');
        {
            const raw=Float32Array.of(33,-0,0,1,0,0,1, 1,1,2,1,1,2,34), corners=raw.subarray(1,13);
            const tr=core.uvTransform(corners,{scale:2,flipV:true,pivot:[1,1]},[1,1]);
            assert.equal(tr.changed,true);
            assert.deepEqual(raw,Float32Array.of(33,-0,0,1,0,0,1, 1,1,3,1,1,-1,34));
            assert.deepEqual(tr.stats,core.uvStats(corners,2));
            const prior=raw.slice();
            assert.equal(core.uvTransform(corners,{translate:[2,3]},[]).changed,false);
            assert.equal(core.uvTransform(corners,{}).changed,false);
            for(const face of [-1,2,1.5,2**32,Infinity,NaN])
                assert.throws(()=>core.uvTransform(corners,{translate:[2,3]},[1,face]),/UV element/);
            for(const invalid of [{scale:[]},{translate:[]},{pivot:[1]},{scale:[1,2,3]},{padding:1}])
                assert.throws(()=>core.uvTransform(corners,invalid),/UV/);
            assert.deepEqual(raw,prior,'Invalid or empty selections keep every component, including negative zero');
            const huge=Float32Array.of(0,0,1,0,1e30,1);
            assert.throws(()=>core.uvTransform(huge,{pivot:[0,0],scale:[1e30,1]}),/finite/);
            assert.deepEqual(huge,Float32Array.of(0,0,1,0,1e30,1),'Overflow after valid corners is atomic');
        }

        // The last authored cell must keep its ID even when earlier cells have no UVs.
        const uv=Float32Array.of(.125,.125,.875,.125,.875,.875,.125,.875), counts=new Uint32Array(2001);
        counts[2000]=4;
        const texture={width:1,height:1,data:Uint8Array.of(7,17,27,255)};
        const png=Buffer.from(core.uvTemplate(uv,counts,64,64,0,0xff203040,1,6,texture));
        const raw=inflateSync(png.subarray(41,41+png.readUInt32BE(33)));
        const pixel=(x,y)=>raw.readUInt32BE((4*64+1)*y+1+x*4);
        assert.equal(pixel(0,0),0x07111bff,'UV template samples the supplied texture');
        assert.equal(pixel(17,27),0xffffffff,'Cell 2000 is labeled');
        assert.throws(()=>core.uvTemplate(uv,Uint32Array.of(5),64,64,0,0,1,4),/UV layout/);
        assert.throws(()=>core.uvTemplate(uv,counts,0x7fffffff,0x7fffffff,0,0,1,4),/memory/);

        // Full 12.8k-tri atlas unwrap + stats benchmark
        const bUvJs = bench(() => {
            const proj = refs.jsUvProjectPoints3D(makeLoops3D(allFaces), 'atlas', 'y', 0.01, 1);
            return refs.jsUvComputeStats(proj);
        });
        const bUvWasm = bench(() => {
            return core.uvUnwrapMesh(grid.positions, grid.indices, 'atlas', 'y', 0.01, 1, null).stats;
        });
        assert.equal(bUvWasm.res.islandCount, bUvJs.res.islandCount);
        results.push({ name: 'UV Atlas+Stats (12.8k tris)', jsMs: bUvJs.ms, wasmMs: bUvWasm.ms });
    }

    // =========================================================================
    // 9. Zero-Copy Web-Contract PLY / VTK / OBJ / STL Importers (ALL real fixtures!)
    //    Legacy JS parseVTKSource / parsePLYSource / parseOBJSource retired in Phase 5b-1.
    // =========================================================================
    {
        for (const retired of [
            'function parseVTKSource(', 'function parsePLYSource(', 'function parseOBJSource(',
            'function triangulatePolygon(', 'function parseDXF(', 'async function readMeshPackage(',
            'function packageXML(', 'function packagePath('
        ]) {
            assert.equal(HTML.includes(retired), false, `Superseded Phase 5b-1 JS parser still in index.html: ${retired}`);
        }

        const plyDir = path.join(ROOT, 'tests/scenes/ply');
        const plyFiles = fs.readdirSync(plyDir).filter(f => f.endsWith('.ply'));
        let plyWasmTotal = 0;
        for (const f of plyFiles) {
            const buf = fs.readFileSync(path.join(plyDir, f));
            const t1 = performance.now(); const w = await decodeWorkerFile(core,'ply', buf); plyWasmTotal += performance.now() - t1;
            const l = await decodeWorkerFile(loader,'ply', buf);
            assert(w.vertexCount > 0 && w.triangleCount > 0, `PLY ${f} non-empty`);
            assert.equal(l.vertexCount, w.vertexCount, `PLY ${f} loader vertexCount`);
            assert.equal(l.triangleCount, w.triangleCount, `PLY ${f} loader triangleCount`);
            assertBitExact(l.vertices, w.vertices, `PLY ${f} loader vs core vertices`);
            assertBitExact(l.indices, w.indices, `PLY ${f} loader vs core indices`);
        }
        await assert.rejects(() => decodeWorkerFile(core,'ply', Buffer.from('bad\n')), /Missing PLY header|Invalid PLY/);
        results.push({ name: `PLY Import (${plyFiles.length} fixtures)`, wasmMs: plyWasmTotal });

        const vtkDir = path.join(ROOT, 'tests/scenes/print-formats/vtk');
        const vtkFiles = fs.readdirSync(vtkDir).filter(f => f.endsWith('.vtk'));
        let vtkWasmTotal = 0;
        for (const f of vtkFiles) {
            const buf = fs.readFileSync(path.join(vtkDir, f));
            const t1 = performance.now(); const w = await decodeWorkerFile(core,'vtk', buf); vtkWasmTotal += performance.now() - t1;
            const l = await decodeWorkerFile(loader,'vtk', buf);
            assert(w.vertexCount > 0 && w.triangleCount > 0, `VTK ${f} non-empty`);
            assert.equal(l.vertexCount, w.vertexCount, `VTK ${f} loader vertexCount`);
            assert.equal(l.triangleCount, w.triangleCount, `VTK ${f} loader triangleCount`);
            assertBitExact(l.vertices, w.vertices, `VTK ${f} loader vs core vertices`);
            assertBitExact(l.indices, w.indices, `VTK ${f} loader vs core indices`);
        }
        await assert.rejects(() => decodeWorkerFile(core,'vtk', Buffer.from('not vtk\n')), /Invalid VTK signature/);
        results.push({ name: `VTK Import (${vtkFiles.length} fixtures)`, wasmMs: vtkWasmTotal });

        const objDir = path.join(ROOT, 'tests/scenes/obj-import');
        const objFiles = fs.readdirSync(objDir).filter(f => f.endsWith('.obj'));
        let objWasmTotal = 0;
        for (const f of objFiles) {
            const buf = fs.readFileSync(path.join(objDir, f));
            const t1 = performance.now(); const {raw:w} = await decodeWorkerFile(core,'obj',buf); objWasmTotal += performance.now() - t1;
            const {raw:l} = await decodeWorkerFile(loader,'obj',buf);
            assert(w.vertexCount > 0 && w.triangleCount > 0, `OBJ ${f} non-empty`);
            assertBitExact(l.vertices, w.vertices, `OBJ ${f} loader vs core vertices`);
            assertBitExact(l.indices, w.indices, `OBJ ${f} loader vs core indices`);
            if (w.uv) assertBitExact(l.uv, w.uv, `OBJ ${f} loader vs core uv`);
            else assert.equal(l.uv, null, `OBJ ${f} loader unexpected uv`);
            assert.deepEqual(l.ranges, w.ranges, `OBJ ${f} ranges`);
        }
        // Synthetic OBJ with backslash line continuation + mtllib + lazy UV backfill
        const trickyObj = Buffer.from('mtllib test mat.mtl\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nusemtl wood\nf 1 2 3\nvt 0.25 0.75\nusemtl metal\nf 1 \\\n3/1 4\n', 'utf8');
        const {raw:tw,materials} = await decodeWorkerFile(core,'obj',trickyObj,uri=>{
            assert.equal(uri,'test mat.mtl');
            return Buffer.from('newmtl metal\nPm 1\nnewmtl wood\nKd 1 0 0\n');
        });
        assert.equal(tw.vertexCount, 4);
        assert.equal(tw.triangleCount, 2);
        assert.deepEqual(materials.map(m=>m.name),['wood','metal']);
        assert.deepEqual(tw.ranges,[{start:0,count:1,material:0},{start:1,count:1,material:1}]);
        assertCloseArray(tw.uv, Float32Array.of(0, 0, 0, 0, 0, 0, 0, 0, 0.25, 0.25, 0, 0), 1e-6, 'OBJ tricky uv');
        await assert.rejects(() => decodeWorkerFile(core,'obj', Buffer.from('# empty\n')), /OBJ has no polygon faces/);
        results.push({ name: `OBJ Import (${objFiles.length} fixtures)`, wasmMs: objWasmTotal });

        // Binary & ASCII STL Import (Z-up -> Y-up, -0.0 canonicalization, padded binary, NaN contract, 10k-tri benchmark)
        const asciiStl = Buffer.from([
            'solid test_part',
            '  facet normal 0 0 1',
            '    outer loop',
            '      vertex -0.0 0.0 0.0',
            '      vertex 10.5 0.0 2.25',
            '      vertex 0.0 8.75 -0.0',
            '    endloop',
            '  endfacet',
            '  facet normal 0 0 1',
            '    outer loop',
            '      vertex 10.5 0.0 2.25',
            '      vertex 10.5 8.75 2.25',
            '      vertex 0.0 8.75 0.0',
            '    endloop',
            '  endfacet',
            'endsolid test_part',
        ].join('\n'), 'utf8');
        const ascii = await decodeWorkerFile(core,'stl', asciiStl);
        assert.equal(ascii.vertexCount, 4);
        assert.equal(ascii.triangleCount, 2);
        assertBitExact(ascii.vertices, Float32Array.of(0,0,0, 10.5,2.25,0, 0,0,-8.75, 10.5,2.25,-8.75), 'ASCII STL axes');
        assertBitExact(ascii.indices, Uint32Array.of(0,1,2,1,3,2), 'ASCII STL winding');
        const named = asciiStl.toString().replaceAll('test_part','part '.repeat(1024))
            .replaceAll('10.5', '+1.05e1').replaceAll('0.0 ', '.0 ').replaceAll('\n','\r\n');
        const paired = await decodeWorkerFile(core,'stl', Buffer.from('\uFEFF'+named+'\r\n'+named));
        assertBitExact(paired.vertices, ascii.vertices, 'long names, decimals and multiple solid sections');
        assertBitExact(paired.indices, Uint32Array.of(...ascii.indices,...ascii.indices), 'both sections retained');
        for (const invalid of [asciiStl.toString().split('endsolid')[0], named + '\nsolid cut\nfacet normal 0 0 1',
            'vertex 0 0 0\nvertex 2 0 0\nvertex 0 3 0\n', named.replace('+1.05e1','1.0.5')])
            await assert.rejects(() => decodeWorkerFile(core,'stl',Buffer.from(invalid)),/STL/);

        const makeBinaryStl = (nx, ny, padBytes = 0) => {
            const tris = nx * ny * 2;
            const buf = new ArrayBuffer(84 + tris * 50 + padBytes);
            const dv = new DataView(buf);
            // Put 'solid ' in binary header to verify non-ASCII-facet binary detection + padded binary support
            const hdr = Buffer.from('solid binary_cad_export');
            new Uint8Array(buf, 0, hdr.length).set(hdr);
            dv.setUint32(80, tris, true);
            let off = 84;
            const writeTri = (ax, ay, az, bx, by, bz, cx, cy, cz) => {
                dv.setFloat32(off + 12, ax, true); dv.setFloat32(off + 16, ay, true); dv.setFloat32(off + 20, az, true);
                dv.setFloat32(off + 24, bx, true); dv.setFloat32(off + 28, by, true);
                dv.setFloat32(off + 32, bz, true);
                dv.setFloat32(off + 36, cx, true); dv.setFloat32(off + 40, cy, true); dv.setFloat32(off + 44, cz, true);
                off += 50;
            };
            for (let y = 0; y < ny; y++) {
                for (let x = 0; x < nx; x++) {
                    const x0 = x * 2.5, x1 = (x + 1) * 2.5, y0 = y * 2.5, y1 = (y + 1) * 2.5;
                    const z00 = Math.sin(x * 0.2) * Math.cos(y * 0.2), z10 = Math.sin((x + 1) * 0.2) * Math.cos(y * 0.2);
                    const z01 = Math.sin(x * 0.2) * Math.cos((y + 1) * 0.2), z11 = Math.sin((x + 1) * 0.2) * Math.cos((y + 1) * 0.2);
                    writeTri(x0, y0, z00, x1, y0, z10, x1, y1, z11);
                    writeTri(x0, y0, z00, x1, y1, z11, x0, y1, z01);
                }
            }
            return new Uint8Array(buf);
        };
        const paddedStl = makeBinaryStl(4, 4, 16);
        const digestSTL = mesh => createHash('sha256').update(mesh.vertices).update(mesh.indices).digest('hex');
        const padded = await decodeWorkerFile(core,'stl', paddedStl);
        assert.equal(digestSTL(padded), 'd35418a1a14d7537144135b8d2b0f5b11e078578988b16d5c31832ae4d42c5c8', 'padded little-endian STL');
        const swapped = Buffer.from(paddedStl.slice(0,-16));
        swapped.subarray(80,84).swap32();
        for(let offset=84; offset<swapped.length; offset+=50) swapped.subarray(offset,offset+48).swap32();
        assert.equal(digestSTL(await decodeWorkerFile(core,'stl',swapped)),digestSTL(padded),'swapped count and coordinates');
        const bigStl = makeBinaryStl(75, 75);
        await decodeWorkerFile(core,'stl',bigStl);
        const times = [];
        let res;
        for(let i=0;i<3;i++){
            const start = performance.now();
            res = await decodeWorkerFile(core,'stl',bigStl);
            times.push(performance.now()-start);
        }
        const bStlWasm = {res,ms:times.sort((a,b)=>a-b)[1]};
        assert.equal(bStlWasm.res.vertexCount, 5776);
        assert.equal(bStlWasm.res.triangleCount, 11250);
        assert.equal(digestSTL(bStlWasm.res), '583f3f2c0ffdedab660139f5a5f55e5f13da34d7e967324fe444cea0ed4da432', 'all welded positions and indices');
        results.push({ name: 'STL Binary Import+Weld (11k tris)', wasmMs: bStlWasm.ms });
    }

    // =========================================================================
    // 10. FramePlants Procedural Generator (All 16 Presets + Preview + 192x192 Bark)
    // =========================================================================
    {
        const presetIds = Object.keys(refs.jsPlants.presets);
        assert.equal(presetIds.length, 16, 'Expected 16 FramePlants presets');
        let plantsJsMs = 0, plantsWasmMs = 0;
        for (const id of presetIds) {
            const rawParams = { ...refs.jsPlants.fields, ...refs.jsPlants.presets[id], type: id };
            const s = refs.jsPlants.settings(rawParams);
            const t0 = performance.now();
            const jPlant = refs.jsPlants.makePlant(s, true);
            plantsJsMs += performance.now() - t0;

            const t1 = performance.now();
            const wPlant = core.makePlant(s, true);
            plantsWasmMs += performance.now() - t1;

            assert.equal(wPlant.vertexCount, jPlant.vertexCount, `Plant(${id}) vertexCount`);
            assert.equal(wPlant.triangleCount, jPlant.triangleCount, `Plant(${id}) triangleCount`);
            assert.equal(wPlant.baseMaterial, jPlant.baseMaterial, `Plant(${id}) baseMaterial`);
            assert.deepEqual(plain(wPlant.ranges), plain(jPlant.ranges), `Plant(${id}) ranges`);
            assert(Math.abs(wPlant.diameter - jPlant.diameter) <= 1e-4, `Plant(${id}) diameter ${wPlant.diameter} vs ${jPlant.diameter}`);
            assertBitExact(wPlant.indices, jPlant.indices, `Plant(${id}) indices`);
            assertCloseArray(wPlant.vertices, jPlant.vertices, 1e-3, `Plant(${id}) vertices`);
            assertCloseArray(wPlant.uv, jPlant.uv, 1e-4, `Plant(${id}) uv`);
            if (jPlant.preview) {
                assert(wPlant.preview, `Plant(${id}) missing preview`);
                assertCloseArray(wPlant.preview, jPlant.preview, 1e-3, `Plant(${id}) preview`);
            } else {
                assert.equal(wPlant.preview, null, `Plant(${id}) unexpected preview`);
            }
        }
        // Without preview + empty growth=0 + loader wrapper check
        const oakNoPrev = core.makePlant(refs.jsPlants.settings({ ...refs.jsPlants.fields, type: 'oak' }), false);
        assert.equal(oakNoPrev.preview, null);
        const lPlant = loader.makePlant(refs.jsPlants.settings({ ...refs.jsPlants.fields, type: 'pine' }), true);
        assert(lPlant.triangleCount > 100 && lPlant.preview && lPlant.preview.length > 0);
        const emptyTree = core.makePlant(refs.jsPlants.settings({ ...refs.jsPlants.fields, type: 'oak', growth: 0 }), true);
        assert.equal(emptyTree.vertexCount, 0);
        assert.equal(emptyTree.triangleCount, 0);
        const emptyGrass = core.makePlant(refs.jsPlants.settings({ ...refs.jsPlants.fields, type: 'grass', 'leaf density': 0 }), true);
        assert.equal(emptyGrass.triangleCount, 0);
        results.push({ name: 'FramePlants (all 16 presets)', jsMs: plantsJsMs, wasmMs: plantsWasmMs });

        // 192x192 procedural bark albedo + normal RGBA pixels
        const [jsBarkColor, jsBarkNormal] = await refs.jsPlants.bark();
        const bBarkWasm = bench(() => core.plantBarkPixels());
        assert.equal(bBarkWasm.res.color.length, 192 * 192 * 4);
        assert.equal(bBarkWasm.res.normal.length, 192 * 192 * 4);
        assertCloseArray(bBarkWasm.res.color, jsBarkColor, 1, 'Plant bark 192x192 color');
        assertCloseArray(bBarkWasm.res.normal, jsBarkNormal, 1, 'Plant bark 192x192 normal');
        const lBark = loader.plantBarkPixels();
        assertBitExact(lBark.color, bBarkWasm.res.color, 'Bark loader vs core');
    }

    // =========================================================================
    // 11. Adaptive Spline Sampling & Organic Edge Density
    // =========================================================================
    {
        // Source hygiene: superseded JS math must stay removed from index.html.
        const kernelMatch = HTML.match(/<script id="frame-spline-kernel"[^>]*>([\s\S]*?)<\/script>/);
        assert.ok(kernelMatch, 'Missing frame-spline-kernel in index.html');
        const kernelSrc = kernelMatch[1];
        for (const removed of ['function balanceChordTurns(', 'function splineTurnIntegral(', 'function stationaryParameters(', 'function splineBreaks(']) {
            assert.equal(kernelSrc.includes(removed), false, `Superseded JS math still present in frame-spline-kernel: ${removed}`);
        }
        const engineMatch = HTML.match(/<script id="frame-native-engine"[^>]*>([\s\S]*?)<\/script>/);
        assert.ok(engineMatch, 'Missing frame-native-engine in index.html');
        assert.equal(engineMatch[1].includes('function organicDensity('), false, 'Superseded organicDensity still present in frame-native-engine');

        // Collinear, reversed and curved Beziers exercise the production sampler.
        const straightCases = [
            [[0,0,0], [10,0,0], [0,0,0], [0,0,0]],                         // straight zero handles
            [[0,0,0], [10,0,0], [3,0,0], [-3,0,0]],                        // collinear monotone
            [[0,0,0], [10,0,0], [-2,0,0], [0,0,0]],                        // non-monotone reversed ha
            [[0,0,0], [10,0,0], [12,0,0], [0,0,0]],                        // out-of-range overshooting ha
            [[0,0,0], [10,0,0], [3,2,0], [-3,2,0]],                        // curved
            [[5,5,5], [5,5,5], [0,0,0], [0,0,0]],                          // degenerate zero-length
            [[1,2,3], [4,6,8], [1,4/3,5/3], [-1,-4/3,-5/3]],               // 3D collinear monotone
            [[1,2,3], [4,6,8], [1,4/3,5/3], [-1,-4/3,-5/3 + 1e-6]],        // tiny 3D bow
        ];
        for (const [index, [p0, p3, ha, hb]] of straightCases.entries()) {
            const cp = [p0, [p0[0]+ha[0], p0[1]+ha[1], p0[2]+ha[2]], [p3[0]+hb[0], p3[1]+hb[1], p3[2]+hb[2]], p3];
            const sample = splineKnots(core, cp, 10);
            assert.deepEqual(splineKnots(loader, cp, 10), sample);
            if ([0,1,5,6].includes(index)) assert.deepEqual(sample.map(b=>b.t), [0,1]);
            if (ha[1]===2) assert(sample.length>2);
        }

        // Analytic roots of the quadratic velocity, including a repeated root.
        const offset = Math.sqrt(5) / 10;
        const expectedStationary = [[.5], [.5], [.5-offset,.5+offset], [], []];
        const statCurves = [[0,1,0,1],[0,1,1,0],[0,2,-1,1],[1,1,1,1],[0,1e-10,2e-10,2e-10]].map(xs => xs.map(x => [x,0,0]));
        // x'(t) = 3(t-a)(t-b). Both minima used to fit between probe samples.
        for (const [a,b] of [[.47,.471], [.4,.4001], [.4999,.5001], [.0001,.001]]) {
            statCurves.push([0,a*b,2*a*b-(a+b)/2,3*a*b-1.5*(a+b)+1].map(x => [x,-2*x,x/2]));
            expectedStationary.push([a,b]);
        }
        let seed = 7369;
        const rand = () => ((seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0) / 2 ** 32);
        for (let i = 0; i < 384; i++) {
            const pts = Array.from({length: 4}, () => Array.from({length: 3}, () => rand() * 4 - 2));
            if (i % 2 === 0) for (let k = 0; k < 4; k++) pts[k][i % 3] = k * (i % 4 ? -1 : 1) + (i % 7 ? 0 : 1e12);
            statCurves.push(pts);
        }
        let maxStatErr = 0;
        for (let i = 0; i < statCurves.length; i++) {
            const cp = statCurves[i];
            const jr = expectedStationary[i] || [];
            const cr = splineKnots(core, cp, 10).filter(b => b.stationary).map(b => b.t);
            const lr = splineKnots(loader, cp, 10).filter(b => b.stationary).map(b => b.t);
            assert.equal(cr.length, jr.length, `stationaryParams count mismatch at curve ${i}`);
            assert.deepEqual(lr, cr, `stationaryParams loader vs core mismatch at curve ${i}`);
            for (let k = 0; k < jr.length; k++) {
                const err = Math.abs(cr[k] - jr[k]);
                if (err > maxStatErr) maxStatErr = err;
                assert.ok(err <= 1e-11, `stationaryParams err ${err} at curve ${i}[${k}]`);
            }
        }

        // Integrated turns and density rows were independently computed by
        // tests/reference/spline_sampling.mjs (Git blob 15d6f71faa125d1f9d824ae9b4dae25d5ef13c14).
        const kArc = 4 * (Math.SQRT2 - 1) / 3;
        const turnCurves = [
            [[0,0,0],[10,0,0],[10,10,0],[0,10,0]],                         // semicircle (> pi/2)
            [[1,0,0],[1,kArc,0],[kArc,1,0],[0,1,0]],                       // quarter circle (~ pi/2)
            [[0,0,0],[1,0,0],[2,0,0],[3,0,0]],                             // straight
            [[0,0,0],[10,3,0],[20,-3,0],[30,0,0]],                         // mild inflection (< pi/2)
            [[0,0,0],[50,0,0],[-50,2,0],[0,4,0]],                          // loop / tight turn (> pi)
            [[146.972,-9.03,.904],[149.797,36.63,-2.313],[163.929,107.56,-9.098],[157.84,188.783,-12.784]], // uneven inflection
        ];
        const turnDegrees = [180,90,0,50.460019687888355,351.1424314648028,13.947665556659489];
        for (const [index, cp] of turnCurves.entries()) {
            const turn = turnDegrees[index];
            for(const angle of [1,5,10,15,30,90]){
                const breaks = splineKnots(core, cp, angle);
                assert.deepEqual(splineKnots(loader, cp, angle), breaks);
                assert.equal(breaks[0].t,0);
                assert.equal(breaks.at(-1).t,1);
                assert.ok(breaks.every((b,i)=>!i||b.t>breaks[i-1].t));
                assert.ok((breaks.length-1)*angle >= turn-1e-8, 'Sampler covers the integrated turn');
            }
        }
        const breakCurves = [
            { name: 'quarter-arc', cp: [[10,0,0],[10,10*kArc,0],[10*kArc,10,0],[0,10,0]] },
            { name: 'half-arc', cp: [[0,0,0],[0,40/3,0],[20,40/3,0],[20,0,0]] },
            { name: 'helix-3d', cp: [[10,0,0],[10,10*kArc,2],[10*kArc,10,4],[0,10,6]] },
            { name: 'uneven-1', cp: [[146.972,-9.03,.904],[149.797,36.63,-2.313],[163.929,107.56,-9.098],[157.84,188.783,-12.784]] },
            { name: 'uneven-2', cp: [[243.097,195.086,-14.737],[239.933,237.298,-16.653],[219.646,276.861,-16.114],[219.737,287.809,-16.331]] },
            { name: 'uneven-3', cp: [[0,0,0],[0,14,0],[29,13,0],[30,10,0]] },
            { name: 'near-stat-spike', cp: [[0,0,0],[1e-7,0,0],[5,10,0],[10,0,0]] },
            { name: 'near-stat-prec-lim', cp: [[0,0,0],[1e-17,1e-17,0],[10,10,0],[20,0,0]] },
            { name: 'tiny-1e-10', cp: [[0,0,0],[0,1e-10,0],[1e-10,1e-10,0],[1e-10,0,0]] },
            { name: 'large-1e6', cp: [[0,0,0],[0,1e6,0],[1e6,1e6,0],[1e6,0,0]] },
            { name: 'tight-hairpin', cp: [[0,0,0],[500,1,0],[-500,-1,0.5],[0,0,1]] },
            { name: 'near-stat-high-turn', cp: [[0,0,0],[1e-7,1e-8,0],[-100,1e-4,0],[1e-6,0,0]] },
        ];
        const testAngles = [1, 5, 10, 15, 30, 90];
        let maxBreakCount = 0;
        const chordTurnDegs = (cp, breaks) => {
            const pts = core.splinePoints([cp], breaks.map(b => b.t));
            const out = [];
            for (let i = 2; i < pts.length; i++) {
                const u = [pts[i-1][0]-pts[i-2][0], pts[i-1][1]-pts[i-2][1], pts[i-1][2]-pts[i-2][2]];
                const v = [pts[i][0]-pts[i-1][0], pts[i][1]-pts[i-1][1], pts[i][2]-pts[i-1][2]];
                const du = Math.hypot(u[0], u[1], u[2]), dv = Math.hypot(v[0], v[1], v[2]);
                if (!(du > 0 && dv > 0)) { out.push(0); continue; }
                const cs = Math.max(-1, Math.min(1, (u[0]*v[0] + u[1]*v[1] + u[2]*v[2]) / (du * dv)));
                out.push(Math.acos(cs) * 180 / Math.PI);
            }
            return out;
        };
        // Check knot times (1e-11), flags, counts and chord turns (1e-5 degrees).
        // A short handle used to create a row of knots at t = 2^-22 when
        // integration stopped before resolving the first turn.
        const wasmStart = performance.now();
        const knots = [], turns = [];
        for (const c of breakCurves) {
            const rel = c.cp.map(p => p.map((v,j) => v-c.cp[0][j]));
            for (const angle of testAngles) {
                const cr = splineKnots(core, c.cp, angle);
                assert.deepEqual(splineKnots(loader, c.cp, angle), cr, c.name);
                maxBreakCount = Math.max(maxBreakCount, cr.length);
                assert.equal(cr[0].t, 0);
                assert.equal(cr.at(-1).t, 1);
                knots.push(cr.length);
                for (let k = 0; k < cr.length; ++k) {
                    const b = cr[k];
                    assert.deepEqual(Object.keys(b).sort(), ['precisionLimited', 'stationary', 't']);
                    assert.ok(!k || b.t > cr[k-1].t, c.name);
                    knots.push(Math.round(b.t*1e11), +!!b.stationary, +!!b.precisionLimited);
                }
                if (c.name === 'near-stat-spike' && angle === 90) {
                    assert.equal(cr.length, 5);
                    const points = core.splinePoints([rel], cr.map(b => b.t));
                    assert.ok(points.every((p, i) => !i || p[0] > points[i-1][0]));
                    assert.ok(chordTurnDegs(rel, cr).every(turn => turn > 0 && turn <= angle));
                }
                for (const turn of chordTurnDegs(rel, cr)) {
                    assert.ok(turn >= 0 && turn <= 180, c.name);
                    turns.push(Math.round(turn*1e5));
                }
            }
        }
        assert.equal(splineDigest(knots), 'S5s0RbFI/JT40wVhlD7XhLDSu8/RejQTboo/Ot1AhzA=', 'CAD knot times and flags');
        assert.equal(splineDigest(turns), 'lGcDivu6V1V/FVgmTvSMwlPV9L4Yk+Ux+YGwxSRgOxQ=', 'CAD chord turns');
        // Bit-exact scale invariance across 16 orders of magnitude (tiny-1e-10 == unit == large-1e6)
        const unitArcCp = [[0,0,0],[0,1,0],[1,1,0],[1,0,0]];
        const tinyArcCp = breakCurves.find(c => c.name === 'tiny-1e-10').cp;
        const largeArcCp = breakCurves.find(c => c.name === 'large-1e6').cp;
        for (const angle of testAngles) {
            const u = splineKnots(core, unitArcCp, angle);
            const t = splineKnots(core, tinyArcCp, angle);
            const l = splineKnots(core, largeArcCp, angle);
            assert.deepEqual(t, u, `adaptiveBreaks scale invariance tiny-1e-10 vs unit (angle=${angle})`);
            assert.deepEqual(l, u, `adaptiveBreaks scale invariance large-1e6 vs unit (angle=${angle})`);
            assert.ok(t.every(b => !b.stationary), `tiny-1e-10 must have no false stationary points (angle=${angle})`);
        }
        const wasmSplineMs = performance.now() - wasmStart;

        // Translation invariance (allowing IEEE-754 cancellation when shifting decimal coords by 1e4)
        const shift = [1e4, -2e4, 5e3];
        const baseCp = breakCurves[3].cp;
        const shiftedCp = baseCp.map(p => [p[0]+shift[0], p[1]+shift[1], p[2]+shift[2]]);
        const baseBreaks = splineKnots(core, baseCp, 5);
        const shiftedBreaks = splineKnots(core, shiftedCp, 5);
        assert.equal(shiftedBreaks.length, baseBreaks.length, 'Translation invariance count');
        for (let k = 0; k < baseBreaks.length; k++) {
            assert.equal(shiftedBreaks[k].stationary, baseBreaks[k].stationary, 'Translation invariance stationary');
            assert.equal(shiftedBreaks[k].precisionLimited, baseBreaks[k].precisionLimited, 'Translation invariance precisionLimited');
            assert.ok(Math.abs(shiftedBreaks[k].t - baseBreaks[k].t) <= 1e-12, `Translation invariance t[${k}]`);
        }

        // Invalid input throws
        assert.throws(() => splineKnots(core, [[NaN,0,0],[1,0,0],[2,0,0],[3,0,0]], 10));
        assert.throws(() => splineKnots(loader, [[0,0,0],[Infinity,0,0],[2,0,0],[3,0,0]], 10));

        // Independent projected chords, hard-line parameter inversion, clip
        // depth and tie order must agree in the shipping picker.
        for (const host of [core,loader]) {
            const controls = [[0,0,0],[0,0,0],[100,0,0],[100,0,0]];
            const camera = {frame:[1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1],cx:0,cy:0,pixels:1,ortho:true};
            const edge = {a:'a',b:'b',ha:[0,0,0],hb:[0,0,0]};
            const data = {vertices:{a:controls[0],b:controls[3]},segments:{s:edge}};
            const screen = Float64Array.of(0,0,3.2, 50,0,3.2, 100,0,3.2);
            const samples = [{t:0},{t:.5},{t:1}];
            const pick = (x,y=0,d=10,z=Infinity) => host.pickSplineEdge(data,'s',samples,screen,camera,x,y,d,z);
            for (const t of [0,.001,.1,.37,.5,.93,1]) {
                const x = 100*t*t*(3-2*t), hit = pick(x);
                assert.ok(hit && Math.abs(hit.t-t)<1e-11 && hit.distance<1e-10);
                assert.ok(Math.abs(hit.point[0]-x)<1e-10);
            }
            assert.equal(pick(50,11),null);
            assert.equal(pick(50,0,0,2),null);
            assert.ok(pick(50,0,0,4));
            camera.frame[14]=6;
            assert.equal(pick(50),null);
            camera.frame[14]=0;
            edge.ha[0]=100;edge.hb[0]=-100;
            assert.equal(pick(50).t,.5,'retain a stationary knot');
            const points = host.splinePoints(Array(401).fill(controls),[.1,.5,.9]);
            assert.equal(points.length,1203);
            for(const [i,x] of [[0,2.8],[1,50],[2,97.2]])assert.ok(Math.abs(points[1200+i][0]-x)<1e-12);
            // Perspective x(t) = 900*t/(1+8*t), giving x(.5)=90.
            camera.ortho=false;camera.pixels=9;camera.frame[14]=2.2;
            edge.ha=[100/3,0,-8/3];edge.hb=[-100/3,0,8/3];
            data.vertices.b=[100,0,-8];screen.set([0,0,1,90,0,5,100,0,9]);
            const perspective=pick(90);
            assert.ok(Math.abs(perspective.t-.5)<1e-12 && Math.abs(perspective.screen[2]-5)<1e-12);
        }

        // Organic density tables feed the same shader for full and incident edits.
        const orgVerts=[[0,0,0],[10,0,0],[10,12,3],[0,15,-2],[25,5,1]];
        const orgSpecs = [
            { a: 0, b: 1, ha: [2, 5, 1], hb: [-2, 4, -1] },      // curved
            { a: 1, b: 2, ha: [0, 0, 0], hb: [-3, -6, 2] },      // zero start handle
            { a: 2, b: 3, ha: [4, -5, 3], hb: [0, 0, 0] },       // zero end handle
            { a: 3, b: 4, ha: [0, 0, 0], hb: [0, 0, 0] },        // straight early-out
            { a: 0, b: 4, ha: [8, 12, -4], hb: [-9, 7, 6] },     // asymmetric 3D
        ];
        const edgeCount = orgSpecs.length;
        const organic=()=>({mode:'organic',data:{vertices:orgVerts,segments:orgSpecs},
            cageVertIds:Object.keys(orgVerts),cageEdgeIds:Object.keys(orgSpecs),
            edgeEndpoints:Uint32Array.from(orgSpecs.flatMap(e=>[e.a,e.b])),
            cageVerts:new Float32Array(4*orgVerts.length),cageEdges:new Float32Array(24*edgeCount)});
        const full=organic(),other=organic();
        full.bounds=core.packPatchControls(full);
        other.bounds=loader.packPatchControls(other);
        assert.deepEqual(other.bounds,full.bounds);
        const cBatch=full.cageEdges,lBatch=other.cageEdges;
        assertBitExact(lBatch,cBatch,'Organic density batch, loader vs browser');
        // Packed values from the original full-table operation, S18 c11834c84399.
        assert.equal(createHash('sha256').update(cBatch).digest('hex'),
            'eb1f7edb4831b344e20902cc9309abcb9491c06c26c1f01a56006634bcb0d68c');
        for(let i=0;i<edgeCount;++i){
            const offset=8*edgeCount+i*ORGANIC_DENSITY_STEPS;
            const row=cBatch.subarray(offset,offset+ORGANIC_DENSITY_STEPS);
            if(i===3){assert.ok(row.every(x=>x===0),'straight span marker');continue;}
            assert.equal(row.at(-1),1);
            assert.ok(row.every((x,j)=>x>(j?row[j-1]:0)));
        }
        for(const api of [core,loader]){
            const fp=organic(),rows=fp.cageEdges;
            fp.bounds=full.bounds;
            rows.fill(-1);
            api.packPatchControls(fp,{edges:[4,3,1],verts:[0,1,2,3,4]});
            for(let i=0;i<edgeCount;i++){
                const offset=8*edgeCount+i*ORGANIC_DENSITY_STEPS;
                const row=rows.subarray(offset,offset+ORGANIC_DENSITY_STEPS);
                if(i===0||i===2)assert.ok(row.every(x=>x===-1),'Untouched rows remain in place');
                else assertBitExact(row,cBatch.subarray(offset,offset+row.length),'Sparse density row '+i);
            }
            for(const i of [0,2])api.packPatchControls(fp,{edges:[i],verts:[i,i+1]});
            assertBitExact(rows,cBatch,'Sparse, single-edited and complete Organic rows agree');
            assertBitExact(fp.cageVerts,full.cageVerts,'Compact vertex rows retain global endpoints');
            assert.throws(()=>api.packPatchControls(fp,{edges:[1,edgeCount],verts:[1,2]}));
            assert.throws(()=>api.packPatchControls(fp,{edges:[0],verts:[0]}));
            assert.throws(()=>api.packPatchControls(fp,{edges:[0],verts:[1,0]}));
            assertBitExact(rows,cBatch,'Out-of-range incident edge cannot publish a partial update');
        }

        results.push({
            name: 'Adaptive Spline + Organic Density',
            wasmMs: wasmSplineMs,
            maxStatErr,
            maxBreakCount,
        });
    }

    // =========================================================================
    // 11b. FastPatch Topology Planning, Hard Edges, SubdivKey & Source Hygiene
    // =========================================================================
    {
        const prevWasm = globalThis.frameWasm;
        globalThis.frameWasm = core;
        try {
            const K = Function('return (' + extractScript(HTML, 'frame-spline-kernel') + ')')()();

            // Measure both endpoints independently of edge order or winding.
            function meanOuterDiagonal(data, fills) {
                let sum = 0;
                for (const {loops} of fills) {
                    const lo = [Infinity,Infinity,Infinity], hi = lo.map(x=>-x);
                    for (const {edge} of loops[0]) {
                        const {a,b} = data.segments[edge];
                        for (const id of [a,b]) for (let i=0;i<3;i++) {
                            lo[i] = Math.min(lo[i], data.vertices[id][i]);
                            hi[i] = Math.max(hi[i], data.vertices[id][i]);
                        }
                    }
                    sum += Math.hypot(...hi.map((x,i)=>x-lo[i]));
                }
                return sum / fills.length;
            }
            // The archived JS planner provided the wire arrays and ranges
            // (tests/reference/fast_patch_topology.mjs, Git blob bc1950551f600156b5506749f8b9c0605cedf28e).
            // Check dimensions separately so a failure names the affected part.
            function planDigest(plan, key = '') {
                const hash = createHash('sha256');
                const {refs,flags,rankStart} = checkDrawOrder(plan);
                // The archived signature predates the precomputed ranks. Verify
                // those above, then reproduce its zero-initialized rank tail.
                const masks = plan.wireMasks.slice();
                masks.fill(0,rankStart);
                hash.update(FrameHash.values.encode([
                    key, plan.mode, plan.subdiv, plan.rawSubdiv, plan.maxEdgeSubdiv, plan.closed,
                    plan.vertexCount, plan.triangleCount, plan.aliasCount, plan.gpuCellCount,
                    plan.uniqueEdges, plan.knotCount, plan.cageVertIds, plan.cageEdgeIds,
                    refs, plan.faceRanges, plan.cellRanges
                ]));
                const incidence = plan.incidence;
                for (const row of [plan.edgeEndpoints, plan.edgeSubdivs, plan.edgeVertOffset,
                    plan.patchHardEdges, plan.cellDefs, plan.aliasTasks, plan.indices, plan.renderIndices,
                    plan.lines, masks, flags, plan.lineStream,
                    incidence?.starts, incidence?.cells, incidence?.offsets, plan.parameters, plan.uv]) {
                    if (!row) { hash.update('-'); continue; }
                    hash.update(row.constructor.name + '/' + row.length + '/');
                    hash.update(row);
                }
                return hash.digest('base64');
            }
            // Vertices, triangles, aliases and all serialized rows. The pentagon UV
            // row uses the embedded WASM bytes after a 1e-6 comparison.
            // sha256-zcGcajIRWpGUEo26aq4QC3sVL/MbEduM006JkSUOzzc=
            const expectedPlans = {
                'digon-3d-cad': [97,167,97,'2Ef3Mq8+b43n2MaG6xkkHpuqhgRJW46OA5SayX2+ysw='],
                'digon-3d-org': [22,30,22,'mXibP0kGKrFGrz3eDMmRy6h/HgoIff5oGuWgG3mVQms='],
                'tri-cad': [66,100,66,'OVQu67fIDrcglGXYCV6fMWNChHVTUtqIk05V3oa2Qjk='],
                'tri-org': [21,25,21,'yg3V7K6s4ZQWQotyQMs1bH4CWKSiRDKtP5yHBZXDU5c='],
                'quad-cad': [50,78,50,'mLBOXlBi/9UWqGPsLUMUwKo6w0AwG0a5KvXGtZpH/R8='],
                'quad-org': [49,72,49,'B3dyasVrxJtvFXT6b/RCunaeUInLnzy4RNwaWS6kPCw='],
                'quad-org-expanded-lod': [1089,2048,1089,'ogCVcycW3AR6PYUdYVWdud8vXvzzCBSWJn5XToFKSQ0='],
                'quad-cad-lod05': [26,30,26,'up34Vi+WWxn3JGSUKQfYSVBQSDynwjWDkAOKlgxBbkQ='],
                'quad-org-lod025': [9,8,9,'iH45u/ouG22JcOCTGVT10Nsum1n7BtreGdQzdOAx3dA='],
                'pent-cad': [334,553,334,'5regABGVwfXH3ScGkxFnB5wHBj9rMcCtfUye/v2iVCE='],
                'pent-org': [61,90,61,'+dnJrmgpTRoBwbZzJceTQKsAHEidG86UtNcTijU0xYo='],
                'pent-org-odd': [56,85,56,'XqUvtnPZmQVcSAXNP2cDbCDBh6yeuorbQyWamH1bxoE='],
                'graded-turn-0': [377,682,377,'DLz1DZ+mkj+fBSgsB2rC4RtkPkxIy5t3Wpm+ArZFdQE='],
                'graded-turn-1': [377,682,377,'O+pQWIt2JJE9CLhAuNWleoSTcV+uzWkZ/5zZwue86nU='],
                'graded-turn-2': [377,682,377,'0zv6wE/erIPLxnlSUYXIPEDrgjZ4mTxxzftNNsCyukU='],
                'graded-turn-3': [377,682,377,'6tos0vycTPPJP+O0whFE9QAZubX2l9BeNUtPHhfYj9w='],
                'twisted-quad-cad': [20,34,20,'7gA7Kx788FLFpKb77ePcPxCVHYFkeKHN9apo82MLN2c='],
                'collinear-6-cad': [27,32,27,'4v02HwT0GyQaqjvhI/8vBGVK0FS5p4ZY/2VWubISkDg='],
                'flat-octagon-cad': [8,6,8,'7PWZM5TnMcK0uobejqs10Hulq92bcoIq9/ZDIJzouEw='],
                'flat-circle-cad': [36,34,36,'p4gn+LAnjsRBPsXdVufFM8/vRJnAH+EnQlMwarH4G1c='],
                'flat-concave-L-cad': [6,4,6,'mHGoSXilyLsn2pfYvY/7QbvETgSMz8LJzxLV66SQsBg='],
                'flat-hole-cad': [8,8,8,'7AxWQsS4B8ybEP1MNRKeCBXE4XbsqUUizNduJWviOCo='],
                'flat-hole-org': [32,32,32,'xgtZzUlF4M9UrokqrdQVIesRNvdgwh7Gi6/Le4Glogs='],
                'quad-uv-byIndex': [50,78,50,'SxiRSN/9w5HQZrRzFaT3zrCWjOdTGNB2r9qYxbWTxqE='],
                'pent-uv-byKey': [334,553,334,'8rIG7z4/f7dEm7S0jXQJMl3RDKiYPsrf0FhrJjuSLs4='],
                'quad-ring-empty': [50,78,50,'MtpYve7SeOlznjcsoQHI/R2NLPQahibQekQZsOOFYiU='],
                'quad-ring-one': [50,78,50,'Wn//yzfAsuZGzdcG6EOSvycfWe+Lb/92q9I5pSo7B9s='],
                'cold': [160,278,170,'B9YhY+/3hIABYVARxWMrOumDFzMxUdRC31vcgkX8Sjk='],
                'unique': [98462,195847,126061,'p7gDWe3W2N+1AP1ljvWQVhn0far8woeX6oh4HBP3OvY='],
            };
            function checkPlan(plan, name, data, average, key = '') {
                const [vertices, triangles, aliases, expected] = expectedPlans[name];
                assert.equal(plan.vertexCount, vertices, name);
                assert.equal(plan.triangleCount, triangles, name);
                assert.equal(plan.aliasCount, aliases, name);
                assert.ok(Math.abs(plan.avgPatchSize - average) <= 1e-12, name + ' outer diagonal');
                assert.equal(plan.indices.length, 3 * triangles);
                assert.equal(plan.renderIndices.length, 3 * triangles);
                assert.equal(plan.edgeSubdivs.length, Object.keys(data.segments).length, name + ' authored edges');
                assert.equal(plan.edgeEndpoints.length, 2 * plan.cageEdgeIds.length);
                assert.ok(plan.indices.every(v => v < vertices), name + ' logical vertex');
                assert.ok(plan.renderIndices.every(v => v < aliases), name + ' shading alias');
                assert.equal(planDigest(plan, key), expected, name + ' topology, wire rows, masks and parameters');
            }

            const makeLoopCage = (pts, handles = null, approxAngle = 10) => {
                const d = K.createSplineData({ angle: approxAngle });
                const q = K.addSplineSequence(d, true);
                const vs = pts.map(p => K.addSplineVertex(d, p));
                for (let i = 0; i < vs.length; i++) {
                    const [ha, hb] = handles ? handles[i] : [[0,0,0], [0,0,0]];
                    K.addSplineSegment(d, q, vs[i], vs[(i + 1) % vs.length], ha, hb);
                }
                const fills = [{ loops: [d.sequences[0].segments.map(edge => ({ edge, reversed: false }))] }];
                return { data: d, resolved: { fills } };
            };

            // A 3-4-5 triangle keeps its full extent when the closing edge
            // is stored in reverse. Its highest point then ends two edges.
            const right = makeLoopCage([[0,0,0],[3,0,0],[0,4,0]]);
            const closing = right.resolved.fills[0].loops[0][2];
            const edge = right.data.segments[closing.edge];
            for (const reversed of [false,true]) {
                if (reversed) [edge.a,edge.b] = [edge.b,edge.a];
                closing.reversed = reversed;
                assert.equal(meanOuterDiagonal(right.data, right.resolved.fills), 5);
                for (const host of [core,loader])
                    assert.equal(host.compileFastPatchTopology(right.data, right.resolved, {mode:'cad'}).avgPatchSize, 5);
            }
            const fpCases = [];
            // 2-, 3-, 4-, 5-sided curved cells in both CAD & Organic
            const digon = makeLoopCage([[0,0,0],[20,0,0]], [[[6,-10,5],[-6,-10,5]], [[-6,10,0],[6,10,0]]]);
            fpCases.push(['digon-3d-cad', digon, { mode: 'cad' }]);
            fpCases.push(['digon-3d-org', digon, { mode: 'organic', subdiv: 6 }]);
            const tri = makeLoopCage([[0,0,0],[12,0,0],[6,10,4]], [[[3,-2,3],[-3,-2,3]], [[-1,4,2],[1,-4,2]], [[-3,-3,1],[3,2,1]]]);
            fpCases.push(['tri-cad', tri, { mode: 'cad' }]);
            fpCases.push(['tri-org', tri, { mode: 'organic', subdiv: 5 }]);
            const quad = makeLoopCage([[0,0,0],[10,0,0],[10,10,3],[0,10,0]], [[[3,0,2],[-3,0,2]], [[0,3,2],[0,-3,1]], [[-3,0,1],[3,0,2]], [[0,-3,0],[0,3,0]]]);
            fpCases.push(['quad-cad', quad, { mode: 'cad' }]);
            fpCases.push(['quad-org', quad, { mode: 'organic', subdiv: 6 }]);
            fpCases.push(['quad-org-expanded-lod', quad, { mode: 'organic', subdiv: 257, lodScale: 0.125 }]);
            for (const host of [core, loader]) {
                const MiB = 1 << 20;
                assert.equal(host.organicPatchFits(1450, 1, 4, 4, false, 1024*MiB, 128*MiB), true);
                assert.equal(host.organicPatchFits(1450, 1, 4, 4, false, 1024*MiB, 64*MiB), false);
                assert.equal(host.organicPatchFits(1450, 1, 4, 4, false, 128*MiB, 128*MiB), false);
                for (const subdiv of [1.5, -1, 2**32, 2**32-1]) {
                    assert.throws(() => host.compileFastPatchTopology(quad.data, quad.resolved,
                        {mode:'organic', subdiv, lodScale:0.001}), /subdivision/);
                }
                const full = host.compileFastPatchTopology(quad.data, quad.resolved, {mode:'organic', subdiv:257});
                assert.equal(full.triangleCount, 2*257*257);
                assert.equal(full.aliasCount, 258*258);
            }
            fpCases.push(['quad-cad-lod05', quad, { mode: 'cad', lodScale: 0.5 }]);
            fpCases.push(['quad-org-lod025', quad, { mode: 'organic', subdiv: 8, lodScale: 0.25 }]);
            const pent = makeLoopCage(
                Array.from({ length: 5 }, (_, k) => [10 * Math.cos(2 * Math.PI * k / 5), 10 * Math.sin(2 * Math.PI * k / 5), k % 2 ? 3 : 0]),
                Array.from({ length: 5 }, (_, k) => [[0, 0, k % 2 ? 2 : -2], [0, 0, k % 2 ? -2 : 2]])
            );
            fpCases.push(['pent-cad', pent, { mode: 'cad' }]);
            fpCases.push(['pent-org', pent, { mode: 'organic', subdiv: 6 }]);
            fpCases.push(['pent-org-odd', pent, { mode: 'organic', subdiv: 5 }]);
            // Graded corner all 4 turns
            for (let turn = 0; turn < 4; turn++) {
                const h = 13.60827634879543;
                const base = [[100,0,0],[100,100,0],[149.71893645610234,100,100],[100,0,100]];
                const d = K.createSplineData({ angle: 10 });
                const v = base.map((_, i) => K.addSplineVertex(d, base[(i + turn) % 4]));
                for (let i = 0; i < 4; i++) {
                    const k = (i + turn) % 4, q = K.addSplineSequence(d, false);
                    const id = K.addSplineSegment(d, q, v[i], v[(i + 1) % 4], k === 2 ? [h, -2 * h, h] : [0,0,0], k === 1 ? [h, h, -2 * h] : [0,0,0]);
                    d.segments[id].soft = k === 1 || k === 2;
                    d.segments[id].approximation = { angle: k === 2 ? 2 : 10 };
                }
                const fills = [{ loops: [Object.keys(d.segments).map(edge => ({ edge, reversed: false }))] }];
                fpCases.push([`graded-turn-${turn}`, { data: d, resolved: { fills } }, { mode: 'cad' }]);
            }
            // Twisted straight quad
            const twisted = makeLoopCage([[0,0,0],[10,0,0],[10,10,6],[0,10,0]]);
            fpCases.push(['twisted-quad-cad', twisted, { mode: 'cad' }]);
            // Collinear 6-sided collapse (virtualEdges)
            const col6 = makeLoopCage(
                [[0,0,0],[5,0,0],[10,0,0],[10,10,4],[5,10,4],[0,10,4]],
                [[[0,0,0],[0,0,0]], [[0,0,0],[0,0,0]], [[0,3,5],[0,-3,1]], [[0,0,0],[0,0,0]], [[0,0,0],[0,0,0]], [[0,-3,1],[0,3,5]]]
            );
            fpCases.push(['collinear-6-cad', col6, { mode: 'cad' }]);
            // Flat caps: octagon, 4-edge circle, concave L, quad with square hole
            const oct = makeLoopCage(Array.from({ length: 8 }, (_, k) => [10 * Math.cos(2 * Math.PI * k / 8), 10 * Math.sin(2 * Math.PI * k / 8), 0]));
            fpCases.push(['flat-octagon-cad', oct, { mode: 'cad' }]);
            const kArc = 4 * (Math.SQRT2 - 1) / 3 * 10;
            const circ = makeLoopCage(
                [[10,0,0],[0,10,0],[-10,0,0],[0,-10,0]],
                [[[0,kArc,0],[kArc,0,0]], [[-kArc,0,0],[0,kArc,0]], [[0,-kArc,0],[-kArc,0,0]], [[kArc,0,0],[0,-kArc,0]]]
            );
            fpCases.push(['flat-circle-cad', circ, { mode: 'cad' }]);
            const lShape = makeLoopCage([[0,0,0],[10,0,0],[10,4,0],[4,4,0],[4,10,0],[0,10,0]]);
            fpCases.push(['flat-concave-L-cad', lShape, { mode: 'cad' }]);
            const holeData = K.createSplineData({ angle: 10 });
            const qOuter = K.addSplineSequence(holeData, true);
            const ov = [[-10,-10,0],[10,-10,0],[10,10,0],[-10,10,0]].map(p => K.addSplineVertex(holeData, p));
            for (let i = 0; i < 4; i++) K.addSplineSegment(holeData, qOuter, ov[i], ov[(i + 1) % 4]);
            const qInner = K.addSplineSequence(holeData, true);
            const iv = [[-4,-4,0],[-4,4,0],[4,4,0],[4,-4,0]].map(p => K.addSplineVertex(holeData, p));
            for (let i = 0; i < 4; i++) K.addSplineSegment(holeData, qInner, iv[i], iv[(i + 1) % 4]);
            const holeCase = {
                data: holeData,
                resolved: { fills: [{ loops: [holeData.sequences[0].segments.map(edge => ({ edge, reversed: false })), holeData.sequences[1].segments.map(edge => ({ edge, reversed: false }))] }] }
            };
            fpCases.push(['flat-hole-cad', holeCase, { mode: 'cad' }]);
            fpCases.push(['flat-hole-org', holeCase, { mode: 'organic', subdiv: 4 }]);
            // Custom patchUV (byIndex and byKey)
            fpCases.push(['quad-uv-byIndex', quad, { mode: 'cad', patchUV: { byIndex: [[[0.1,0.2],[0.9,0.2],[0.8,0.9],[0.2,0.8]]], byKey: new Map() } }]);
            const pentEdgeKey = [...new Set(pent.resolved.fills[0].loops.flatMap(l => l.map(r => r.edge)))].sort().join('|');
            fpCases.push(['pent-uv-byKey', pent, { mode: 'cad', patchUV: { byIndex: [], byKey: new Map([[pentEdgeKey, [[0,0],[1,0],[1,0.5],[0.5,1],[0,0.5]]]]) } }]);
            // ringEdges empty array truthiness & non-empty
            fpCases.push(['quad-ring-empty', quad, { mode: 'cad', ringEdges: [] }]);
            const qSeg0 = Object.keys(quad.data.segments)[0];
            fpCases.push(['quad-ring-one', quad, { mode: 'cad', ringEdges: [qSeg0] }]);

            for (const [name, fx, opts] of fpCases) {
                const planOpts = {...opts, captureSubdivKey:true, controls:true};
                const gotC = core.compileFastPatchTopology(fx.data, fx.resolved, planOpts);
                const gotL = loader.compileFastPatchTopology(fx.data, fx.resolved, planOpts);
                const average = meanOuterDiagonal(fx.data, fx.resolved.fills);
                const { edgeSubdivs, cellCodes } = core.fastPatchSubdivKey(fx.data, fx.resolved.fills, !!opts.patchUV);
                for (const plan of [gotC, gotL]) {
                    const fp={...plan,data:fx.data,localOrigin:plan.bounds.origin,
                      cageVerts:new Float32Array(plan.cageVerts.length),cageEdges:new Float32Array(plan.cageEdges.length)};
                    const points=Float64Array.from(plan.cageVertIds.flatMap(id=>[...fx.data.vertices[id]]));
                    const handles=Float64Array.from(Object.values(fx.data.segments).flatMap(s=>[...s.ha,...s.hb]));
                    for(const args of [[],[null,points,handles]]){
                      fp.cageVerts.fill(-42);fp.cageEdges.fill(-42);
                      const bounds=core.packPatchControls(fp,...args);
                      assertBitExact(fp.cageVerts,plan.cageVerts,'Compiled and live vertices '+name);
                      assertBitExact(fp.cageEdges,plan.cageEdges,'Compiled and live handles, virtual edges and densities '+name);
                      assert.deepEqual(bounds,plan.bounds);
                    }
                    if (opts.mode === 'organic') assert.equal(plan.cellCodes, undefined);
                    else {
                        assert.deepEqual(plan.edgeSubdivs, edgeSubdivs, 'Compiled CAD edge counts ' + name);
                        assert.deepEqual(plan.cellCodes, cellCodes, 'Compiled CAD cell codes ' + name);
                    }
                }
                const gotKey = opts.mode === 'organic' ? `O:${opts.subdiv || 0}`
                    : `A:${Array.from(edgeSubdivs).join(',')}|${Array.from(cellCodes, c => c === 255 ? 'C' : String(c)).join(',')}`;
                checkPlan(gotC, name, fx.data, average, gotKey);
                checkPlan(gotL, name, fx.data, average, gotKey);
            }

            // Reuse vs cold bit-exactness + standalone hardEdges (cold + partial reuse)
            {
                const d2 = K.createSplineData({ angle: 10 });
                const pts = [[0,0,0],[10,0,0],[10,10,0],[0,10,0],[20,0,5],[20,10,5]];
                const vs = pts.map(p => K.addSplineVertex(d2, p));
                const q0 = K.addSplineSequence(d2, false);
                const e0 = K.addSplineSegment(d2, q0, vs[0], vs[1], [3,0,2], [-3,0,2]);
                const e1 = K.addSplineSegment(d2, q0, vs[1], vs[2], [0,3,3], [0,-3,3]);
                const e2 = K.addSplineSegment(d2, q0, vs[2], vs[3], [-3,0,2], [3,0,2]);
                const e3 = K.addSplineSegment(d2, q0, vs[3], vs[0], [0,-3,1], [0,3,1]);
                const e4 = K.addSplineSegment(d2, q0, vs[1], vs[4], [3,0,-2], [-3,0,-2]);
                const e5 = K.addSplineSegment(d2, q0, vs[4], vs[5], [0,3,1], [0,-3,1]);
                const e6 = K.addSplineSegment(d2, q0, vs[5], vs[2], [-3,0,-2], [3,0,-2]);
                const res2 = { fills: [
                    { loops: [[{ edge: e0, reversed: false }, { edge: e1, reversed: false }, { edge: e2, reversed: false }, { edge: e3, reversed: false }]] },
                    { loops: [[{ edge: e4, reversed: false }, { edge: e5, reversed: false }, { edge: e6, reversed: false }, { edge: e1, reversed: true }]] },
                ] };
                const coldGot = core.compileFastPatchTopology(d2, res2, { mode: 'cad', cacheParameters: true });
                const average = meanOuterDiagonal(d2, res2.fills);
                checkPlan(coldGot, 'cold', d2, average);
                const shifted = structuredClone(d2);
                shifted.segments[e0].hb[0] += .2; // Same row lengths, new knots and a hard seam.
                for (const host of [core,loader]) {
                    const fresh = host.compileFastPatchTopology(shifted, res2, {mode:'cad', cacheParameters:true});
                    assert.deepEqual(fresh.edgeSubdivs, coldGot.edgeSubdivs);
                    assert.notDeepEqual(fresh.parameters, coldGot.parameters);
                    assert.notDeepEqual(fresh.patchHardEdges, coldGot.patchHardEdges);
                    const warm = host.fastPatchSubdivKey(shifted, res2.fills, false, coldGot);
                    assert.deepEqual(warm.parameters, fresh.parameters, 'Warm CAD preserves exact interior knots');
                    assert.deepEqual(warm.patchHardEdges, fresh.patchHardEdges, 'Warm CAD evaluates fresh crease pairs');
                    for (const field of ['edgeSubdivs','edgeVertOffset']) {
                        const stale = {...coldGot,[field]:coldGot[field].slice()};
                        stale[field][1]++;
                        assert.equal(host.fastPatchSubdivKey(shifted, res2.fills, false, stale).parameters, undefined,
                            'A changed layout cannot reuse prior ' + field);
                    }
                }
                {
                    // The first 8.8 nm turn of this 860 mm part vanishes on narrowing to Float32.
                    const strip = K.createSplineData({angle:120}), sequence = K.addSplineSequence(strip,true);
                    const ids = [[860,400,0],[860,400.12,0],[0,400.12,0],[0,400,0]].map(p=>K.addSplineVertex(strip,p));
                    const curve = K.addSplineSegment(strip,sequence,ids[0],ids[1],[.002,0,0],[0,-.04,0]);
                    strip.segments[curve].approximation={angle:8};
                    for(let i=1;i<ids.length;i++) K.addSplineSegment(strip,sequence,ids[i],ids[(i+1)%ids.length]);
                    const cells=core.resolveCage(strip);
                    for(const api of [core,loader]){
                        const plan=api.compileFastPatchTopology(strip,cells,{mode:'cad',controls:true});
                        assert.equal(plan.triangleCount,13);
                        assert.deepEqual(Array.from(plan.bounds.origin),[860,400,0]);
                        const fp={...plan,data:strip,localOrigin:plan.bounds.origin};
                        const x=strip.vertices[ids[0]][0];
                        strip.vertices[ids[0]][0]=x+.001;
                        const held=api.packPatchControls(fp,null,null,null,true);
                        assert.equal(held.origin,fp.localOrigin);
                        assert.ok(Math.abs(fp.cageVerts[0]-.001)<1e-8);
                        const key=api.fastPatchSubdivKey(strip,cells.fills,false,plan);
                        const released=api.packPatchControls(fp,null,null,null,true,key.origin);
                        assert.deepEqual(Array.from(released.origin),[x+.001,400,0]);
                        assert.equal(fp.cageVerts[0],0);
                        const cold=api.compileFastPatchTopology(strip,cells,{mode:'cad',controls:true});
                        assertBitExact(fp.cageVerts,cold.cageVerts,'An angular bend has the same packed controls after a drag');
                        assert.deepEqual(released,cold.bounds);
                        const direct=api.packPatchControls(fp);
                        assert.deepEqual(direct.origin,cold.bounds.origin,'An animation upload preserves the settled angular origin');
                        const moved=Float64Array.from(fp.cageVertIds.flatMap(id=>strip.vertices[id]));
                        const handles=Float64Array.from(fp.cageEdgeIds.flatMap(id=>{
                            const e=strip.segments[id];
                            return [...e.ha,...e.hb];
                        }));
                        for(let j=0;j<moved.length;j+=3)moved[j]+=3000;
                        const flat=api.packPatchControls(fp,null,moved,handles);
                        assert.deepEqual(Array.from(flat.origin),[x+.001+3000,400,0]);
                        assertBitExact(fp.cageVerts,cold.cageVerts,'Unplanned motion reuses the precision test on flat input');
                        strip.vertices[ids[0]][0]=x;
                    }
                }
                const packedOrigin=(lo,hi)=>core.packPatchControls({mode:'cad',data:{vertices:[lo,hi]},
                    edgeEndpoints:new Uint32Array(),cageVertIds:[0,1],cageEdgeIds:[],cageVerts:new Float32Array(8),cageEdges:new Float32Array()}).origin;
                assert.equal(packedOrigin([-1000, -4, -3], [29000, 4, 3]), null);
                assert.deepEqual(Array.from(packedOrigin([9999000, -1000, -1000], [10029000, 29000, 1000])),
                    [10014000, 14000, 0], 'Large distant assemblies retain sub-millimetre positions');
                assert.deepEqual(Array.from(packedOrigin([21000, 0, 0], [21000.1, 0, 0])),
                    [21000.05, 0, 0], 'Near tiny parts retain the relative precision bound');
                // Projected from the five retained fields of each original CAD,
                // Organic and planar ring row. The reference module's SHA-256
                // is /crS8azT8nfscXOZQMiWL98vVdQmRguFPhZU6v8PWqc=.
                const samples = a => a.flatMap(s => [s.t, s.bezierT, ...s.position]);
                const displayRows = Function('FrameWasmCore',extractFunction(HTML,'sampledDisplaySegments')+';return sampledDisplaySegments;')(core);
                const keys = [...coldGot.edgeMap.keys()];
                const adaptive = core.sampleSplineEdges(d2,keys.map(id=>({id,kind:1,count:0})));
                const replay = (plan,edgeSubdivs=null) => displayRows(d2,keys,{mode:'cad',plan,edgeSubdivs,edgeMap:plan.edgeMap}).map(r=>r.samples);
                assert.deepEqual(replay(coldGot), adaptive, 'Cold CAD samples reuse exact plan knots');
                assert.deepEqual(replay({...coldGot,parameters:null}), adaptive, 'Uncached CAD still samples adaptively');
                const ring = structuredClone(d2);
                for (const p of Object.values(ring.vertices)) p[0] += 1e7;
                const cp = K.segmentPoints(ring,e0), ts = [0, 2 ** -20, .2, .791, .999, 1];
                const [,ringRows] = core.sampleSplineEdges(ring,[
                    {id:e0,kind:4,count:2,offset:0}, {id:e0,kind:4,count:ts.length-1,offset:2}
                ],Float64Array.of(.4,1,...ts.slice(1)));
                assert.deepEqual(ringRows.map(row => row.t), ts);
                assert.deepEqual(ringRows[0].position, cp[0]);
                assert.deepEqual(ringRows.at(-1).position, cp[3]);
                assert.equal(splineDigest(samples(ringRows)), 'ivQ6ZnU5ZhJH9beYyUtxmBHkWaRHwEgcKP/vL/K10hI=',
                    'Planar Extrude rings keep exact relative coordinates and parameters');
                for (const invalid of [0, 1, NaN]) {
                    const parameters = coldGot.parameters.slice();
                    parameters[0] = invalid;
                    assert.throws(() => replay({...coldGot, parameters}), /Invalid patch edge/);
                    assert.throws(() => replay({...coldGot, parameters},coldGot.edgeSubdivs), /Invalid patch edge/);
                }
                // CAD and Organic positions and times are rounded to 1e-9.
                const cad = {
                    0: 'PNF4NwNSrvTfbvqPdnbtSh/xAnHAKvwjn3uXcBJiCgk=',
                    1: 'Zbm7VOVmaQ+9V5ogJ1/vqm6S6fqfVPqw0RuhBnrkxis=',
                    4: 'ao0dSPq7dtWIYTNeZuPV0+Ls7aQaYvoTwAfVIz5sAHs=',
                    23: 'Hzm/Ts8BuaiCF73mULPs4ZLKK9yhXnMKSZ8JyMdON5U=',
                    256: '2+e6ZRUUic9hED4T5RHXmS4hsNbawXuHJp3aaI8uw6Q=',
                };
                const organic = {
                    1: 'Zbm7VOVmaQ+9V5ogJ1/vqm6S6fqfVPqw0RuhBnrkxis=',
                    4: 'fXBBE/coUB47WMVJHdz4O7hiNtE9eOXP0bo2sukJ1Xg=',
                    23: '5p8eg/BUCVlnvO14OUrT1K1FQOzf7eBWzBk0hxsuQ9s=',
                    256: 'SXKJug2vqam/lEk7hPjYbLSbC8kpusrt7r0dNZ81JmM='
                };
                for (const count of [0, 1, 4, 23, 256]) {
                    const [held] = core.sampleSplineEdges(d2, [{id:e0,count,kind:1}]);
                    const out = new Float64Array(held.length-2);
                    core.fastPatchKnots({data:d2,cageEdgeIds:[e0]}, {edgeSubdivs:[held.length-1]}, null, 0, 1, out);
                    assert.deepEqual([...out], held.slice(1,-1).map(row => row.t));
                    assert.equal(splineDigest(samples(held).map(x => Math.round(x*1e9))), cad[count], 'Held CAD cage line');
                    if (!count) continue;
                    const [rows] = core.sampleSplineEdges(d2, [{id:e0,count,kind:2}]);
                    assert.equal(rows.length, count + 1);
                    assert.equal(splineDigest(samples(rows).map(x => Math.round(x*1e9))), organic[count], 'Organic cage line');
                }
                const fp = {edgeMap: coldGot.edgeMap, edgeEndpoints: coldGot.edgeEndpoints, controlStamp: 3};
                const lod = {...coldGot, controlStamp: 3};
                const selected = core.fastPatchJobs(fp, lod, [e0, e2, e0]);
                assert.deepEqual(Array.from(selected.edges), [0, 2]);
                assert.deepEqual(Array.from(selected.cells), [0]);
                assert.equal(selected.verts.length, 4);
                assert.equal(selected.aliases, lod.incidence.offsets[2]);
                const row = [0, Math.min(128, selected.aliases), 0, Math.min(128, lod.incidence.offsets[3])];
                assert.deepEqual(Array.from(selected.ranges.slice(0, 4)), row);
                assert.equal(core.fastPatchJobs(fp, lod, [e1]), null, 'Both cells need a complete pass');
                assert.equal(core.fastPatchJobs(fp, lod, ['missing']), null);
                const dirty = {...lod, controlStamp: 4};
                assert.equal(core.fastPatchJobs(fp, dirty, [e0]), null);
                assert.ok(core.fastPatchJobs(fp, dirty, [e0], true));
                const offsets = Uint32Array.of(7, 3, 136, 260, 140, 264);
                const spread = {...lod, incidence: {...lod.incidence, offsets}};
                assert.deepEqual(Array.from(core.fastPatchJobs(fp, spread, [e0]).ranges),
                    [7,128,3,128,135,1,131,128,263,0,259,1], 'One writer per alias and corner');
                offsets[3] = 3 + 256 * 128;
                assert.equal(core.fastPatchJobs(fp, spread, [e0]).ranges.length, 1024);
                offsets[3]++;
                const extended = core.fastPatchJobs(fp, spread, [e0]);
                assert.equal(extended.ranges.length, 4 * 257);
                assert.deepEqual(Array.from(extended.ranges.slice(-4)), [7 + 256 * 128, 0, 3 + 256 * 128, 1]);
                assert.equal(core.fastPatchJobs(fp, {...spread, storageWords: 4 + 4 * 256}, [e0]), null, 'Respect actual GPU binding size');
                offsets[3] = 3 + 65536 * 128 + 1;
                assert.equal(core.fastPatchJobs(fp, spread, [e0]).ranges.length, 4 * 65537, 'More ranges than one dispatch dimension');
                {
                    const count = 1400, sequence = Array.from({length:count}, (_,i)=>i);
                    const map = new Map(sequence.map(i => [i,i]));
                    const endpoints = Uint32Array.from(sequence.flatMap(i=>[i,i+1]));
                    const incidence = {starts: Uint32Array.from([...sequence,count]), cells: Uint32Array.from(sequence),
                        offsets: Uint32Array.from([...sequence,count].flatMap(i=>[140*i,260*i]))};
                    const topology = {edgeEndpoints:endpoints, edgeMap:map, controlStamp:3};
                    const wide = {...lod, gpuCellCount:count+1, incidence};
                    const result = core.fastPatchJobs(topology, wide, [count-1,...sequence,count-1]);
                    assert.equal(result.edges.length,count);
                    assert.equal(result.verts.length,count+1);
                    assert.deepEqual([...result.edges],sequence,'Deduplicate unsorted controls in authored order');
                    assert.deepEqual([...result.cells],sequence,'Authored order independent of gesture order');
                    assert.equal(result.aliases,140*count);
                    assert.equal(result.ranges.length,12*count);
                    assert.deepEqual([...result.ranges.slice(-4)],[140*(count-1)+256,0,260*(count-1)+256,4]);
                    assert.equal(core.fastPatchJobs(topology, {...wide,gpuCellCount:count},sequence), null);
                }
                const reuseArg = { jobs: { edges: [0, 2], cells: [0] }, lod: coldGot };
                const reuseGot = core.compileFastPatchTopology(d2, res2, { mode: 'cad', cacheParameters: true, reuse: reuseArg });
                checkPlan(reuseGot, 'cold', d2, average);
                const heCold = core.fastPatchHardEdges(d2, res2.fills, coldGot.edgeMap, coldGot.edgeSubdivs, coldGot.edgeVertOffset, coldGot.edgeEndpoints, null);
                const hePart = core.fastPatchHardEdges(d2, res2.fills, coldGot.edgeMap, coldGot.edgeSubdivs, coldGot.edgeVertOffset, coldGot.edgeEndpoints, reuseArg);
                assertBitExact(heCold, coldGot.patchHardEdges, 'fastPatchHardEdges cold');
                assert.strictEqual(hePart, coldGot.patchHardEdges, 'Unchanged fans retain their original typed row');
                const args = [shifted, res2.fills, coldGot.edgeMap, coldGot.edgeSubdivs, coldGot.edgeVertOffset, coldGot.edgeEndpoints];
                for (const host of [core, loader])
                    assertBitExact(host.fastPatchHardEdges(...args, reuseArg), host.fastPatchHardEdges(...args),
                        'A changed seam is recomputed with both owners');
            }

            // Real 2,304-cell CAD input with reversed boundary spans.
            {
                const uniqueHashBytes = fs.readFileSync(path.join(ROOT, 'tests/scenes/unique-patches.hash'));
                const uReader = FrameHash.reader(new Blob([uniqueHashBytes]));
                const uIdx = await uReader.index();
                let spl1Blob = null;
                for (const [, rec] of uIdx) {
                    if (rec.type === 0) {
                        const val = await uReader.read(rec);
                        if (val instanceof Uint8Array && val.length > 8) {
                            const magic = new DataView(val.buffer, val.byteOffset, val.byteLength).getUint32(0, true);
                            if (magic === 0x31504C53 && (val[4] === 0 || val[4] === 8)) { spl1Blob = val; break; }
                        }
                    }
                }
                assert.ok(spl1Blob, 'Could not find SPL1 cage in unique-patches.hash');
                const uData = core.decodeSplineShape(spl1Blob).data;
                const uResolved = uData.sourceCells?.length ? { fills: uData.sourceCells } : K.buildSplineSurface.resolve(uData);
                assert.equal(uResolved.fills.length, 2304, 'unique-patches.hash should contain 2,304 cells');
                const bFpWasm = bench(() => core.compileFastPatchTopology(uData, uResolved, { mode: 'cad' }), 0, 1);
                const average = meanOuterDiagonal(uData, uResolved.fills);
                assert.ok(average > 29.729018965978355, 'The older first-endpoint estimate missed an extreme vertex');
                checkPlan(bFpWasm.res, 'unique', uData, average);
                const plan = bFpWasm.res, lod = {...plan, controlStamp: 1};
                const {parameters} = core.fastPatchSubdivKey(uData,uResolved.fills,false,lod);
                assert.equal(parameters?.length,plan.knotCount);
                const middle = plan.cageVertIds[Math.floor(plan.cageVertIds.length / 2)];
                const incident = Object.keys(uData.segments).filter(key => {
                    const e = uData.segments[key];
                    return e.a === middle || e.b === middle;
                });
                const jobs = core.fastPatchJobs(lod, lod, incident);
                assert.ok(jobs?.cells.length > 0 && jobs.cells.length < uResolved.fills.length);
                const args = [uData, uResolved.fills, plan.edgeMap, plan.edgeSubdivs, plan.edgeVertOffset, plan.edgeEndpoints];
                const p = uData.vertices[middle], height = p[1];
                try {
                    for (const offset of [.1, 4.4, 0]) {
                        p[1] = height + offset;
                        const hard = core.fastPatchHardEdges(...args, {jobs, lod});
                        assertBitExact(hard, core.fastPatchHardEdges(...args), 'Sparse angular fans match all 2,304 cells');
                        const vertexCount=plan.cageVertIds.length;
                        const knots=new Float64Array(jobs.edges.reduce((a,e)=>a+plan.edgeSubdivs[e]-1,0));
                        core.fastPatchKnots({data:uData,cageEdgeIds:plan.cageEdgeIds}, plan, jobs.edges, 0, jobs.edges.length, knots);
                        let k=0;
                        for(const e of jobs.edges){
                          const first=plan.edgeVertOffset[e]-vertexCount;
                          for(let j=1;j<plan.edgeSubdivs[e];j++)parameters[first+j-1]=knots[k++];
                        }
                        assert.equal(k,knots.length);
                        assertBitExact(core.fastPatchHardEdges(...args,{jobs,lod,parameters,vertexCount}),hard,
                            'The live parameter rows match independent seam evaluation');
                        lod.patchHardEdges = hard;
                    }
                } finally { p[1] = height; }
                results.push({ name: 'FastPatch Topology (2,304 cells)', wasmMs: bFpWasm.ms });
            }

            // Source hygiene: deleted JS helpers and retired QuickJS cad-plan must stay absent
            for (const sym of [
                'function fastPatchJobs(', 'fastPatchEdgeSubdiv', 'cadEdgeKnots', 'cadEdgeSamples', 'organicEdgeSamples',
                'function fastPatchBezEval(', 'function fastPatchBezDeriv(',
                'fastPatchIsCanonical', 'fastPatchEdgeIsStraight', 'fastPatchBezTangent',
                'fastPatchOrganicEffectiveSubdiv', 'fastPatchCellIsPlanar',
                'fastPatchCollapseCollinearSides', 'fastPatchUseFlatCap',
                'fastPatchQuadTwistMin', 'fastPatchClosedOrient', 'fastPatchPentMVC',
            ]) {
                assert.ok(!HTML.includes(sym), `Superseded JS helper ${sym} must be removed from index.html`);
            }
            for (const rel of [
                'native/src/geometry/pwa_cage.hpp',
                'native/src/geometry/pwa_cage.cpp',
                'native/src/geometry/pwa_cage.js',
                'native/cmake/pack_cage.py',
                'native/cmake/PwaCage.cmake',
            ]) {
                assert.ok(!fs.existsSync(path.join(ROOT, rel)), `Retired QuickJS file ${rel} must not exist`);
            }
        } finally {
            globalThis.frameWasm = prevWasm;
        }
    }

    // =========================================================================
    // 11c. Subsystem 19: Spline Profile Primitives (SPR1)
    // =========================================================================
    {
        const browserCore = await loadActualBrowserFrameWasmCore();
        const primCases = [
            ['square-rect', 'square', { 'side 1': 40, 'side 2': 24, 'angle approximation': 10 }, false],
            ['square-offset', 'square', { 'side 1': 40, 'side 2': 24, 'angle approximation': 10 }, true],
            ['square-zero', 'square', { 'side 1': 0, 'side 2': 15 }, false],
            ['circle-std', 'circle', { diameter: 32, 'angle approximation': 6 }, false],
            ['circle-subdiv', 'circle', { diameter: 18, subdivs: 12 }, false],
            ['poly-3', 'polyhedron', { faces: 3, diameter: 20 }, false],
            ['poly-6', 'polyhedron', { faces: 6, diameter: 30 }, false],
            ['poly-80', 'polyhedron', { faces: 80, diameter: 50 }, false],
            ['helix-default', 'helix', { 'start diameter': 20, 'end diameter': 20, turns: 3, pitch: 5 }, false],
            ['helix-conical', 'helix', { 'start diameter': 10, 'end diameter': 30, turns: 2.5, pitch: 6 }, false],
            ['helix-150-turns', 'helix', { 'start diameter': 12, 'end diameter': 18, turns: 150, pitch: 1.5 }, false],
            ['helix-min-turns', 'helix', { 'start diameter': 10, 'end diameter': 10, turns: 0.001, pitch: 5 }, false],
            ['helix-zero-diam', 'helix', { 'start diameter': 0, 'end diameter': 0, turns: 1, pitch: 4 }, false],
            ['gear-6', 'gear', { teeth: 6, module: 2, 'bore diameter': 0 }, false],
            ['gear-20-bore', 'gear', { teeth: 20, module: 2, 'bore diameter': 8 }, false],
            ['gear-40-m15', 'gear', { teeth: 40, module: 1.5, 'bore diameter': 12 }, false],
            ['gear-60-m3-clamped-bore', 'gear', { teeth: 60, module: 3, 'bore diameter': 999 }, false],
            ['pulley-GT2-20', 'pulley', { profile: 'GT2', teeth: 20, 'bore diameter': 5 }, false],
            ['pulley-GT3-8', 'pulley', { profile: 'GT3', teeth: 8, 'bore diameter': 0 }, false],
            ['pulley-GT5-24-bore', 'pulley', { profile: 'GT5', teeth: 24, 'bore diameter': 10 }, false],
            ['pulley-H3M-16-bore', 'pulley', { profile: 'H3M', teeth: 16, 'bore diameter': 6 }, false],
            ['pulley-H5M-60-bore', 'pulley', { profile: 'H5M', teeth: 60, 'bore diameter': 20 }, false],
        ];
        const comparePrim = (actual, expected, label) => {
            assert.equal(actual.version, expected.version, `${label} version`);
            assert.deepEqual(actual.approximation, expected.approximation, `${label} approximation`);
            assert.equal(actual.next, expected.next, `${label} next`);
            const ek = Object.keys(expected.vertices), ak = Object.keys(actual.vertices);
            assert.deepEqual(ak, ek, `${label} vertex ids`);
            let maxDelta = 0;
            for (const id of ek) {
                for (let k = 0; k < 3; k++) {
                    const d = Math.abs(actual.vertices[id][k] - expected.vertices[id][k]);
                    maxDelta = Math.max(maxDelta, d);
                    assert.ok(d <= 1e-12, `${label} vertex ${id}[${k}] delta=${d}`);
                }
            }
            const esk = Object.keys(expected.segments), ask = Object.keys(actual.segments);
            assert.deepEqual(ask, esk, `${label} segment ids`);
            for (const id of esk) {
                const es = expected.segments[id], as = actual.segments[id];
                assert.equal(as.id, es.id, `${label} seg ${id} id`);
                assert.equal(as.a, es.a, `${label} seg ${id} a`);
                assert.equal(as.b, es.b, `${label} seg ${id} b`);
                assert.equal(as.sequence, es.sequence, `${label} seg ${id} sequence`);
                assert.equal(!!as.soft, !!es.soft, `${label} seg ${id} soft`);
                for (const hk of ['ha', 'hb']) {
                    for (let k = 0; k < 3; k++) {
                        const d = Math.abs(as[hk][k] - es[hk][k]);
                        maxDelta = Math.max(maxDelta, d);
                        assert.ok(d <= 1e-12, `${label} seg ${id}.${hk}[${k}] delta=${d}`);
                    }
                }
            }
            assert.deepEqual(actual.sequences, expected.sequences, `${label} sequences`);
            assert.deepEqual(actual.freeHandles, {}, `${label} freeHandles`);
            return maxDelta;
        };
        let jsPrimMs = 0, wasmPrimMs = 0, maxPrimDelta = 0;
        for (const [name, type, params, applyOffset] of primCases) {
            const t0 = performance.now();
            const exp = buildReferenceSplinePrimitive(type, params, applyOffset);
            jsPrimMs += performance.now() - t0;
            const t1 = performance.now();
            const gotCore = core.splinePrimitive(type, params, applyOffset).data;
            wasmPrimMs += performance.now() - t1;
            const gotLoader = loader.splinePrimitive(type, params, applyOffset).data;
            const gotBrowser = browserCore.splinePrimitive(type, params, applyOffset).data;
            maxPrimDelta = Math.max(maxPrimDelta, comparePrim(gotCore, exp, `prim core ${name}`));
            comparePrim(gotLoader, exp, `prim loader ${name}`);
            comparePrim(gotBrowser, exp, `prim browser ${name}`);
        }
        for (const host of [loader, browserCore]) {
            for (const [type, key] of [['gear', 'teeth'], ['pulley', 'teeth'], ['helix', 'turns'], ['polyhedron', 'faces']])
                assert.throws(() => host.splinePrimitive(type, { [key]: 1e100 }), /expansion storage/i);
            const helix = host.splinePrimitive('helix', { turns: 257.25, pitch: 1 }).data;
            assert.equal(Object.keys(helix.segments).length, 1029, 'a rejected allocation leaves the next profile intact');
            const runBelt = (args, mode = 'surface') => {
                const h = host.editorSession();
                let step = host.editorSessionExec(h, 0, {
                    name: 'belt.route',
                    args: mode ? { ...args, create: { mode } } : args
                }, FrameHash.values);
                let cage = null;
                while (step.status === 1) {
                    const req = step.requests[0];
                    if (req.params?.phase === 'apply' && req.blob) cage = host.decodeSplineShape(req.blob).data;
                    step = host.editorSessionExec(h, 1, {
                        execId: step.execId,
                        replies: step.requests.map(({ slot, kind }) => ({
                            slot, kind, ok: true,
                            data: { hash: 'b1'.repeat(16), name: 'Belt', type: mode === 'spline' ? 'spline' : 'spline_patch' }
                        }))
                    }, FrameHash.values);
                }
                return { ok: step.ok, data: step.data, cage };
            };
            const line = { rollers: [], startAttachment: [0, 0, 0], endAttachment: [100, 0, 0] };
            const wide = runBelt({ ...line, section: { width: .001 }, approxAngleDeg: 90 }, 'surface');
            assert.ok(wide.ok && wide.cage);
            const coordinates = Object.values(wide.cage.vertices).map(p => p[1]);
            assert.equal(Math.max(...coordinates) - Math.min(...coordinates), .001);
            assert.equal(runBelt({ ...line, initialTwistDeg: 1e100 }, 'surface').ok, false);
            assert.equal(runBelt({ rollers: [{ center: [0, 0, 0], pitchRadius: 0 }] }, null).ok, false);
        }
        assert.ok(browserCore.diagnostics().stats.splinePrimitives >= primCases.length, 'browser splinePrimitives stat incremented');
        results.push({ name: 'Spline Profile Primitives (22)', jsMs: jsPrimMs, wasmMs: wasmPrimMs, maxPrimDelta });
        if (process.argv.includes('--verbose')) {
            console.log(`Spline primitives parity: 22 cases, maxDelta=${maxPrimDelta.toExponential(2)}`);
        }
    }

    // =========================================================================
    // 11d. Subsystem 20: Spatial Cage Topology Resolver (CGR1/CGO1/CGN0)
    // =========================================================================
    {
        const K = Function('return (' + extractScript(HTML, 'frame-spline-kernel') + ')')()();
        K.attachWasm(core);

        const makeBoxCage = (sx = 30, sy = 55, sz = 80) => {
            const d = K.createSplineData({ angle: 10 });
            const pts = [
                [0,0,0],[sx,0,0],[sx,sy,0],[0,sy,0],
                [0,0,sz],[sx,0,sz],[sx,sy,sz],[0,sy,sz],
            ];
            const v = pts.map(p => K.addSplineVertex(d, p));
            const pairs = [[0,1],[1,2],[2,3],[3,0],[4,5],[5,6],[6,7],[7,4],[0,4],[1,5],[2,6],[3,7]];
            for (const [a, b] of pairs) K.addSplineSegment(d, K.addSplineSequence(d, false), v[a], v[b]);
            return d;
        };
        const makeRingCage = (rings) => {
            const d = K.createSplineData({ angle: 10 });
            for (const [pts, reverse] of rings) {
                const ordered = reverse ? pts.slice().reverse() : pts;
                const vs = ordered.map(p => K.addSplineVertex(d, p));
                const q = K.addSplineSequence(d, true);
                for (let i = 0; i < vs.length; i++) K.addSplineSegment(d, q, vs[i], vs[(i + 1) % vs.length]);
            }
            return d;
        };
        const makeSq = (r, z = 0) => [[-r,-r,z],[r,-r,z],[r,r,z],[-r,r,z]];
        const makeTranslatedRings = (ringCount, delta = [0, 0, 20], deform = false) => {
            const d = K.createSplineData({ angle: 10 });
            for (let i = 0; i < ringCount; i++) {
                const ox = i * 30, oy = 0;
                const bot = [[ox,oy,0],[ox+10,oy,0],[ox+10,oy+10,0],[ox,oy+10,0]].map(p => K.addSplineVertex(d, p));
                const top = [[ox+delta[0],oy+delta[1],delta[2]],[ox+10+delta[0],oy+delta[1],delta[2]],[ox+10+delta[0],oy+10+delta[1],delta[2]],[ox+delta[0],oy+10+delta[1],delta[2]]].map(p => K.addSplineVertex(d, p));
                const qb = K.addSplineSequence(d, true), qt = K.addSplineSequence(d, true);
                for (let k = 0; k < 4; k++) {
                    const sb = K.addSplineSegment(d, qb, bot[k], bot[(k + 1) % 4]);
                    const st = K.addSplineSegment(d, qt, top[k], top[(k + 1) % 4]);
                    if (deform && i === 0 && k === 0) d.segments[st].ha = [0, 2, 0];
                    void sb;
                }
                for (let k = 0; k < 4; k++) K.addSplineSegment(d, K.addSplineSequence(d, false), bot[k], top[k]);
            }
            return d;
        };

        // These signatures were captured before removing the independent JS resolver.
        // Preserve ordered topology, winding, absent vs null fields and relative area precision.
        function cageSignature(res) {
            const field = value => value === undefined ? '_' : value;
            const number = n => n == null ? field(n) : Number(n.toPrecision(10));
            const cell = f => [f.id, f.planar, f.sides, number(f.area),
                f.loops.map(loop => loop.map(r => [r.edge, r.reversed]))];
            const d = res.diagnostics;
            const summary = [
                res.sourceClosed, res.status, res.fills.map(cell), res.holes,
                res.discarded.map(cell), res.shell.map(cell), res.boundaryEdges,
                res.unusedEdges, field(res.ringHardEdges),
                ...['reason', 'planes', 'planarRegions', 'planarHoles', 'planarRule',
                    'planarCycleShortcut', 'internalPlanarPartitionsSkipped', 'ambiguousSelection',
                    'forcedSelection', 'ignoredAmbiguousCells', 'independentSearches', 'partial',
                    'eulerCharacteristic', 'components', 'pinchedVertices', 'vertexManifold',
                    'coincidentSpans', 'translatedRings', 'supportedSides', 'planarSideLimit',
                    'unresolvedBoundary'].map(key => field(d[key])),
                number(d.score), number(d.genus),
            ];
            return createHash('sha256').update(FrameHash.values.encode(summary)).digest('hex');
        }
        function checkCage(res, name, fills, boundary, signature) {
            assert.equal(res.fills.length, fills, name + ' fill count');
            assert.equal(res.boundaryEdges.length, boundary, name + ' boundary edge count');
            assert.equal(cageSignature(res), signature, name + ' topology and diagnostics');
        }

        // 1. Standard cages
        const closedCube = makeBoxCage(30, 55, 80);
        const borderCube = structuredClone(closedCube);
        for (const s of Object.values(borderCube.segments)) if (borderCube.vertices[s.a][2] === 80 && borderCube.vertices[s.b][2] === 80) s.boundary = true;
        const rings2 = makeRingCage([[makeSq(20), false], [makeSq(10), true]]);
        const rings3 = makeRingCage([[makeSq(30), false], [makeSq(20), false], [makeSq(10), true]]);
        const rings4 = makeRingCage([[makeSq(40), true], [makeSq(30), false], [makeSq(20), true], [makeSq(10), false]]);
        const curved2 = (() => {
            const d = K.createSplineData({ angle: 10 }), q = K.addSplineSequence(d, true);
            const v0 = K.addSplineVertex(d, [0,0,0]), v1 = K.addSplineVertex(d, [20,0,0]);
            K.addSplineSegment(d, q, v0, v1, [6,-10,5], [-6,-10,5]);
            K.addSplineSegment(d, q, v1, v0, [-6,10,0], [6,10,0]);
            return d;
        })();
        const curved5 = (() => {
            const d = K.createSplineData({ angle: 10 }), q = K.addSplineSequence(d, true);
            const vs = Array.from({ length: 5 }, (_, k) => K.addSplineVertex(d, [10 * Math.cos(2*Math.PI*k/5), 10 * Math.sin(2*Math.PI*k/5), k % 2 ? 3 : 0]));
            for (let k = 0; k < 5; k++) K.addSplineSegment(d, q, vs[k], vs[(k + 1) % 5], [0,0,k%2?2:-2], [0,0,k%2?-2:2]);
            return d;
        })();
        const collinearPart = (() => {
            const d = makeRingCage([[[[0,0,0],[10,0,0],[20,0,0],[20,10,0],[10,10,0],[0,10,0]], false]]);
            const vs = Object.keys(d.vertices);
            K.addSplineSegment(d, K.addSplineSequence(d, false), vs[1], vs[4]);
            return d;
        })();
        const doubleBox = (() => {
            const d = makeBoxCage(10, 10, 10);
            const v = [[20,0,0],[20,10,0],[20,0,10],[20,10,10]].map(p => K.addSplineVertex(d, p));
            const base = Object.keys(d.vertices);
            for (const [a, b] of [[base[1],v[0]],[base[2],v[1]],[base[5],v[2]],[base[6],v[3]],[v[0],v[1]],[v[1],v[3]],[v[3],v[2]],[v[2],v[0]]]) {
                K.addSplineSegment(d, K.addSplineSequence(d, false), a, b);
            }
            return d;
        })();
        const openTrough = (() => {
            const d = makeBoxCage(10, 10, 10);
            for (const s of Object.values(d.segments)) {
                if (d.vertices[s.a][1] === 10 && d.vertices[s.b][1] === 10) s.boundary = true;
            }
            return d;
        })();
        const pinchedCube = makeBoxCage(30, 55, 80);
        { const ids = Object.keys(pinchedCube.vertices); K.weldSplineVertices(pinchedCube, ids[0], ids[6]); }
        const dupCube = makeBoxCage(30, 55, 80);
        {
            const s0 = Object.values(dupCube.segments)[0];
            const sid = K.addSplineSegment(dupCube, K.addSplineSequence(dupCube, false), s0.a, s0.b, s0.ha, s0.hb);
            const curvedA = K.addSplineSegment(dupCube, K.addSplineSequence(dupCube, false), s0.a, s0.b, [0, 3, 2], [0, 3, 2]);
            K.addSplineSegment(dupCube, K.addSplineSequence(dupCube, false), s0.a, s0.b, [0, 3, 2], [0, 3, 2]);
            void sid; void curvedA;
        }
        const resolverFeedback = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/scenes/resolver-feedback.json'), 'utf8')).data;
        delete resolverFeedback.sourceCells;
        const corner333 = (() => {
            const d = K.createSplineData({ angle: 10 });
            const key = (x, y, z) => `${x},${y},${z}`, map = new Map();
            const gv = (x, y, z) => { const k = key(x,y,z); if (!map.has(k)) map.set(k, K.addSplineVertex(d, [x*10, y*10, z*10])); return map.get(k); };
            const addEdge = (a, b) => K.addSplineSegment(d, K.addSplineSequence(d, false), a, b);
            for (let i = 0; i < 3; i++) for (let j = 0; j < 3; j++) {
                addEdge(gv(i,0,j), gv(i+1,0,j)); addEdge(gv(i,0,j), gv(i,0,j+1));
            }
            for (let j = 0; j < 3; j++) addEdge(gv(3,0,j), gv(3,0,j+1));
            for (let i = 0; i < 3; i++) addEdge(gv(i,0,3), gv(i+1,0,3));
            return d;
        })();

        const resolveCases = [
            ['closed-cube', closedCube, 6, 0, '0ac69f943b5e8c1865cadcb21d2f0afad6ebefd7fe54d3eb6b032106b6bff7ec', 6],
            ['border-cube', borderCube, 5, 4, '214836ac0acf7321938f41a0dacc3455fa287ce4bd1aef8d6846f23cb3260b94', 5],
            ['rings-2-hole', rings2, 1, 8, '29c3c276a486d8f48c7b8b5f0da5618c274d0c85c82b4ebe0a003c63b93cc380', 0],
            ['rings-3-nested', rings3, 2, 12, '4d2ab133eae0f9b1c710792ed1d19beacbdc15c058a1047747c70dd2f553463e', 1],
            ['rings-4-mixed', rings4, 2, 16, 'd5cf76ec8d9747a92ab64d0556166267ba34b3df946471b07cc7583958f4408a', 0],
            ['curved-2-sided', curved2, 1, 2, 'e418a7c66d73c91e6f0646f5b78b47db6eea7f285daad421ced456451245361d', 0],
            ['curved-5-sided', curved5, 1, 5, '6c7b6089343915dfb04afe2bdda676460e5f57d7b67c580689ff72adec6da036', 0],
            ['collinear-partition', collinearPart, 2, 6, '5487fe02c5c2ec89cd7eb2e358ffecd5af7c6ca25dab253775826aff36a9f18c', 2],
            ['double-box-2x1x1', doubleBox, 10, 0, 'd99b66a3658a9b34a6061ad4a11806c67e3b69bf7679cf17bcd77245641c5faa', 10],
            ['open-trough', openTrough, 5, 4, 'f67babedee2586650a14c30ed38a3dbdd1b68fd1957f13f80ad81922ff6d6019', 5],
            ['grid-3x3-sheet', corner333, 9, 12, 'f7572eab47d7496fa61694c317e075655d4c46835ee3aa2f711936dfc4afe6d9', 9],
            ['pinched-fans', pinchedCube, 6, 0, 'bef3e1d0381a4f32f41d0ee09a84dd50edaab310df317e87779f81f9146edb08', 3],
            ['coincident-spans', dupCube, 4, 6, 'bad36a3a1b46c833023fad09e7aa398c957d2ca4e32dfa81c05ef653d70cfe9b', 4],
            ['resolver-feedback-14', resolverFeedback, 14, 0, '483ce99ff88a402b22ba4df4877dbc8e25d57d084b8971f86a5d12b6a01f12dc', 14],
        ];

        const checkKinds = (data, fills, name, flat, translation = 0, ruled = 0) => {
            const report = K.classifySurfaceKinds(data, fills);
            assert.equal(report.gpuCells, flat + translation + ruled, name);
            for (const [key, count] of Object.entries({flat,translation,ruled}))
                assert.equal(report.knownSurfaceKinds[key], count, name + ' ' + key);
        };
        const translated = makeRingCage([[[[0,0,0],[10,0,0],[10,0,5],[0,0,5]],false]]);
        for (const i of [0, 2]) {
            const edge = Object.values(translated.segments)[i];
            edge.ha = [0,3,0]; edge.hb = [0,3,0];
        }
        const singleQuad = (data, planar) => [{planar,loops:[Object.keys(data.segments).map(edge=>({edge}))]}];
        checkKinds(translated, singleQuad(translated, false), 'Translated arc', 0, 1);
        const ruled = makeRingCage([[makeSq(5),false]]);
        Object.values(ruled.segments)[0].ha = [2,1e-10,0];
        checkKinds(ruled, singleQuad(ruled, true), 'Ruled rails at planar tolerance', 0, 0, 1);
        const small = {sequences: [], get vertices() { throw Error('Small cage packed twice'); }};
        for (const host of [core, loader]) assert.equal(host.translatedRingCells(small), null);

        let wasmResMs = 0;
        for (const [name, cage, fills, boundary, signature, flat] of resolveCases) {
            const t0 = performance.now();
            const resolved = core.resolveCage(cage);
            wasmResMs += performance.now() - t0;
            checkCage(resolved, name, fills, boundary, signature);
            checkCage(loader.resolveCage(cage), name + ' loader', fills, boundary, signature);
            checkKinds(cage, resolved.fills, name, flat);
            const edited = structuredClone(cage);
            Object.values(edited.vertices)[0][0] += 0.125;
            checkKinds(edited, resolved.fills, name + ' changed controls', flat);
        }

        // A subdivided straight side still contributes only one spatial side.
        for (const count of [29, 30, 2048]) {
            const points = Array.from({length: count + 1}, (_, i) => [i, 0, 0]);
            points.push([count, 17, 4], [0, 17, 0]);
            for (const reverse of [false, true]) {
                const cage = makeRingCage([[points, reverse]]);
                for (const host of [core, loader]) {
                    const resolved = host.resolveCage(cage);
                    assert.equal(resolved.fills.length, 1);
                    assert.equal(resolved.fills[0].loops[0].length, points.length);
                }
            }
        }

        // Selection-key reuse & coincidentSpans suppression
        {
            const first = core.resolveCage(closedCube);
            assert.ok(first._selectionKey, 'first resolve emits _selectionKey');
            const reused = core.resolveCage(closedCube, first);
            assert.equal(reused.diagnostics.selectionReused, true, 'reuse sets selectionReused=true');
            assert.equal(reused.diagnostics.searchNodes, 0, 'reuse sets searchNodes=0');
            assert.equal(reused.fills.length, first.fills.length, 'reuse preserves fills');
            const dupFirst = core.resolveCage(dupCube);
            assert.ok(dupFirst.diagnostics.coincidentSpans > 0, 'dupCube reports coincidentSpans');
            const dupSecond = core.resolveCage(dupCube, dupFirst);
            assert.ok(!dupSecond.diagnostics.selectionReused, 'coincidentSpans suppresses selection reuse');
        }

        // Dense >= 1000-sequence translatedRingCells: perpendicular, sheared, deformed
        {
            const ringPerp = makeTranslatedRings(200, [0, 0, 20], false); // 200 * 6 = 1200 sequences
            const ringShear = makeTranslatedRings(200, [5, 0, 20], false);
            const ringDeform = makeTranslatedRings(200, [0, 0, 20], true);
            assert.ok(ringPerp.sequences.length >= 1000);
            for (const [label, data, signature] of [
                ['perp', ringPerp, 'fd385b54b2224f26bddd3db358220659d8cb91329d8ba9d6d513af5065bb68b1'],
                ['sheared', ringShear, 'f45ccba88b2630ccdf3f207688cef13cd7cc2a905d642e90db89b3b82b232900'],
            ]) {
                for (const host of [core, loader])
                    checkCage(host.translatedRingCells(data), label, 1200, 0, signature);
            }
            assert.ok(Array.isArray(core.translatedRingCells(ringPerp).ringHardEdges), 'perp has ringHardEdges array');
            const shRes = core.translatedRingCells(ringShear);
            assert.equal(shRes.ringHardEdges, null, 'sheared ringHardEdges === null');
            assert.equal(shRes.fills[0].area, undefined, 'sheared wall face area === undefined');
            for (const host of [core, loader]) assert.equal(host.translatedRingCells(ringDeform), null, 'deformed ring returns null');
        }

        // Real 2,304-cell unique-patches.hash cage without sourceCells
        {
            const uniqueHashBytes = fs.readFileSync(path.join(ROOT, 'tests/scenes/unique-patches.hash'));
            const uReader = FrameHash.reader(new Blob([uniqueHashBytes]));
            const uIdx = await uReader.index();
            let spl1Blob = null;
            for (const [, rec] of uIdx) {
                if (rec.type === 0) {
                    const val = await uReader.read(rec);
                    if (val instanceof Uint8Array && val.length > 8 && new DataView(val.buffer, val.byteOffset, val.byteLength).getUint32(0, true) === 0x31504C53 && (val[4] === 0 || val[4] === 8)) {
                        spl1Blob = val; break;
                    }
                }
            }
            assert.ok(spl1Blob, 'unique-patches.hash contains SPL1 cage');
            const uData = core.decodeSplineShape(spl1Blob).data;
            delete uData.sourceCells;
            const bWasm = bench(() => core.resolveCage(uData), 0, 1);
            checkCage(bWasm.res, 'unique-patches.hash', 2304, 192, 'a75cef4614ab9d2b1664c5d9f04719d6dbdca811cb76dd343e14b7e605567f82');
            const flat = core.resolveCage(closedCube).fills;
            checkKinds(closedCube, Array.from({length: 4608}, (_, i) => flat[i % flat.length]), 'paged quad classification', 4608);
            results.push({ name: 'Cage Resolver (2,304 cells)', wasmMs: bWasm.ms });
        }

        // Source hygiene for retired spline primitive & cage resolver symbols
        for (const sym of ['function fitPulleyFlank(', 'function resolvePinchedFans(', 'createFrameCageCells', 'extractCells:',
            'const ConstructedSurface=', 'function nestPlanarRegions(', 'function extrusionMesh(', 'function directExtrusions(',
            'function profileNormal(', 'function sweepFields(', 'function refinePlanarOffsetFixedCubics(']) {
            assert.ok(!HTML.includes(sym), `Retired symbol ${sym} must not remain in index.html`);
        }
        for (const rel of ['native/src/geometry/pwa_cage.hpp', 'native/src/geometry/pwa_cage.cpp', 'native/src/geometry/pwa_cage.js',
            'native/cmake/pack_cage.py', 'native/cmake/PwaCage.cmake']) {
            assert.ok(!fs.existsSync(path.join(ROOT, rel)), `Retired QuickJS file ${rel} must not exist`);
        }
        for (const rel of ['native/CMakeLists.txt', 'native/tests/CMakeLists.txt', 'native/cmake/CoreId.cmake']) {
            const txt = fs.readFileSync(path.join(ROOT, rel), 'utf8');
            for (const tok of ['quickjs', 'PwaCage', 'pack_cage', 'pwa_cage']) {
                assert.ok(!txt.includes(tok), `Retired token ${tok} must not remain in ${rel}`);
            }
        }

        assert.ok(core.diagnostics().stats.cageResolves >= resolveCases.length, 'browser cageResolves stat incremented');
        results.push({ name: 'Cage Resolver (14 cases)', wasmMs: wasmResMs });
    }

    // =========================================================================
    // 21. Spline Outline through the production geometry kernel
    // =========================================================================
    {
        const browserCore = await loadActualBrowserFrameWasmCore();
        let wasmMs = 0;
        // Exact 20/20 SHA-256 verification against tests/outline-reference.json via the shared browser WASM binding
        {
            const ref = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/outline-reference.json'), 'utf8'));
            const inputs = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/scenes/outline-inputs.json'), 'utf8')).inputs;
            const sha256 = (s) => createHash('sha256').update(s).digest('hex');
            let matched = 0, lastText = null, d = null, ids = null, prepared = null;
            const beforeOut = browserCore.diagnostics().stats.splineOutlines;
            try { for (const entry of ref.entries) {
                if (lastText !== entry.text) {
                    lastText = entry.text;
                    d = inputs[lastText];
                    assert.ok(d, `Missing outline input fixture ${lastText}`);
                    ids = Object.keys(d.segments);
                    if (prepared) browserCore.splineOutlineFree(prepared);
                    prepared = browserCore.splineOutlinePrepare(d, ids);
                }
                const t0 = performance.now();
                const res = browserCore.splineOutlineApply(prepared, { distance: entry.distance });
                wasmMs += performance.now() - t0;
                const hash = sha256(JSON.stringify(res.data));
                assert.equal(hash, entry.sha256, `Outline SHA-256 mismatch for "${entry.text}" (${entry.distance} mm)`);
                assert.equal(Object.keys(res.data.vertices).length, entry.vertices, `Outline vertex count for "${entry.text}" (${entry.distance} mm)`);
                assert.equal(Object.keys(res.data.segments).length, entry.segments, `Outline segment count for "${entry.text}" (${entry.distance} mm)`);
                matched++;
            }} finally { if (prepared) browserCore.splineOutlineFree(prepared); }
            assert.equal(matched, 20, 'All 20 outline-reference.json hashes matched');
            assert.ok(browserCore.diagnostics().stats.splineOutlines > beforeOut, 'browserCore splineOutlines stat incremented');
            if (process.argv.includes('--verbose')) console.log(`Outline 20/20 SHA-256 exact match in ${wasmMs.toFixed(1)} ms`);
        }
        results.push({ name: 'Spline Outline (20/20 SHA-256)', wasmMs });
    }

    // =========================================================================
    // 22. Spline Generators (Extrude/Lathe/Sweep/Direct/Ordered/Reuse/Merge)
    // =========================================================================
    {
        const browserCore = await loadActualBrowserFrameWasmCore();
        const loader = await loadFrameWasm();
        const K = Function('return(' + extractScript(HTML, 'frame-spline-kernel') + ')')()();
        K.attachWasm(core);
        // Fingerprints captured from the independent pre-migration generators.
        // Keep every XYZ point and both tangent vectors per segment at 1e-10.
        const expected = {
            'extrude-contour-neg': [8, 12, 0, 0, "df3c4001a85d51d4029715b8d8d8e37be79800da0fef5116a7da703d1354ac06"],
            'extrude-open-cap': [8, 12, 0, 0, "5705597d8146102dc8b3db23f884f01fe04223e313a5f122f170726b6dd47482"],
            'extrude-fillet-round': [16, 28, 0, 0, "4f3bc6082af35b73dc3ab4d4a6b07c791e67b7172d09b6eacf17ea5f6e96a54f"],
            'extrude-open-profile': [6, 7, 0, 0, "f044d3766a05904774a7ebcc55ec61f1631e8d7247dd2034461cde19492b405e"],
            'extrude-multi-merge': [16, 24, 0, 0, "ad340630ae2c08fda3fcdaa8949ad400f4ea82c068ff638800c8deefbbc3b5b0"],
            'extrude-direct-single': [8, 12, 36, 24, "43e438ca969f224bb44c5908fcfab04a233ff2872ebfc3fd7ad84f69b3a2d5b5"],
            'extrude-direct-multi': [16, 24, 456, 240, "ad340630ae2c08fda3fcdaa8949ad400f4ea82c068ff638800c8deefbbc3b5b0"],
            'lathe-90-flat': [6, 9, 0, 0, "f3777011a5c3a4080c43601b218f053752007c9756cf8457f20a90c07c7b4dcc"],
            'lathe-360-circle': [10, 24, 0, 0, "91253554c018c04c0d5c9544b9063f197dff27e41538c1d5869f4508a04a788c"],
            'lathe-180-helix-axis': [15, 22, 0, 0, "7154e345d330f814c40148bb89fe19914990989ecbecdee7adf2e6f151c464b2"],
            'lathe-multi': [16, 32, 0, 0, "13ce63c118c8cbfcc9a2da2a0d00661027851f131d1d44ccd6b948c0f9e03e7c"],
            'sweep-tangent': [20, 36, 0, 0, "df76a731c38ec75cf452dcf21435a78870a7f0d8a247167d35ea6b4c1ec3df9d"],
            'sweep-tangent-swap': [20, 36, 0, 0, "d2185b479b133cf162acda7581fa4c80c781a52126d0b63dbe6d624d90327bd1"],
            'sweep-parallel': [20, 36, 0, 0, "b76193418ff8a3325fa26c62be0c2dc727d73a80c3b6f5dd74c18bc240cf23d4"],
            'sweep-poly-helix': [30, 54, 0, 0, "d0595286f7535a9f50919e2379bbab4a1ea2c777f067d9169112d8b752b20f17"],
        };
        function fingerprint({data, surface}) {
            const vertices = Object.values(data.vertices), segments = Object.values(data.segments);
            const values = [...vertices, ...segments.flatMap(s => [s.ha, s.hb])]
                .flatMap(v => Array.from(v, x => Math.round(x * 1e10)));
            assert.ok(values.every(Number.isSafeInteger));
            return [vertices.length, segments.length, surface?.indices.length ?? 0, surface?.vertices.length ?? 0,
                createHash('sha256').update(values.join(',')).digest('hex')];
        }
        const sq = core.splinePrimitive('square', { 'side 1': 20, 'side 2': 10 },true).data;
        const circ = core.splinePrimitive('circle', { diameter: 20 },true).data;
        const poly = core.splinePrimitive('polyhedron', { diameter: 20, faces: 6 },true).data;
        const helix = core.splinePrimitive('helix', { 'start diameter': 20, 'end diameter': 20, turns: 1, pitch: 10 },true).data;
        const ring = core.splinePrimitive('circle', { diameter: 10 },true).data;
        const openArc = (() => {
            const d = K.createSplineData({ angle: 10 });
            const q = K.addSplineSequence(d, false);
            const a = K.addSplineVertex(d, [0, 0, 0]), b = K.addSplineVertex(d, [10, 0, 0]), c = K.addSplineVertex(d, [15, 10, 0]);
            K.addSplineSegment(d, q, a, b, [3, 0, 0], [-3, 0, 0]);
            K.addSplineSegment(d, q, b, c, [2, 3, 0], [-1, -3, 0]);
            return d;
        })();
        const translatedAxis = [1,0,0,0, 0,1,0,0, 0,0,1,0, 25,0,0,1];
        const genCases = [
            ['extrude-contour-neg', 'extrude', [sq], { offset: -20 }, null, false],
            ['extrude-open-cap', 'extrude', [circ], { offset: 20, 'end cap': false }, null, false],
            ['extrude-fillet-round', 'extrude', [sq], { offset: 40, 'start fillet': 4, 'start fillet type': 'round', 'end fillet': 3 }, null, false],
            ['extrude-open-profile', 'extrude', [openArc], { offset: 15 }, null, false],
            ['extrude-multi-merge', 'extrude', [circ, sq], { offset: 20 }, null, false],
            ['extrude-direct-single', 'extrude', [sq], { offset: 20 }, null, true],
            ['extrude-direct-multi', 'extrude', [circ, sq], { offset: 20 }, null, true],
            ['lathe-90-flat', 'lathe', [sq], { angle: 90 }, null, false],
            ['lathe-360-circle', 'lathe', [circ], { angle: 360 }, null, false],
            ['lathe-180-helix-axis', 'lathe', [helix], { angle: 180 }, translatedAxis, false],
            ['lathe-multi', 'lathe', [circ, ring], { angle: 180 }, null, false],
            ['sweep-tangent', 'sweep', [circ, helix], { movement: 'tangent' }, null, false],
            ['sweep-tangent-swap', 'sweep', [helix, circ], { movement: 'tangent' }, null, false],
            ['sweep-parallel', 'sweep', [sq, helix], { movement: 'parallel' }, null, false],
            ['sweep-poly-helix', 'sweep', [poly, helix], { movement: 'tangent' }, null, false],
        ];
        let wasmMs = 0;
        for (const host of [core, loader, browserCore]) {
            const pair = host.generateSplineCage('spline_patch', [sq, sq], {resolve: true});
            const [face] = host.resolveCage(sq).fills;
            assert.ok(face.area > 0, 'planar merge fixture carries a Float64 area');
            assert.equal(pair.resolved.diagnostics.independentSources, 2);
            assert.deepEqual(pair.resolved.fills, [0, 1].map(i => ({
                ...face, id: 'source:' + i + ':0',
                loops: face.loops.map(loop => loop.map(ref => ({...ref, edge: 'c' + i + ':' + ref.edge})))
            })), 'merged areas, orientations, source IDs and loop references');
        }
        const beforeGen = browserCore.diagnostics().stats.splineGenerators;
        for (const [label, type, inputs, params, axis, direct] of genCases) {
            const t1 = performance.now();
            const gotCore = core.generateSplineCage(type, inputs, params, axis, direct);
            wasmMs += performance.now() - t1;
            const gotLoader = loader.generateSplineCage(type, inputs, params, axis, direct);
            const gotBrowser = browserCore.generateSplineCage(type, inputs, params, axis, direct);
            if (label === 'sweep-tangent' || label === 'sweep-tangent-swap') {
                // The helix meets the rim of this circle, away from its center.
                // Both input orders must preserve the joint and the axis of this section.
                const points = Object.values(gotCore.data.vertices);
                const rim = Object.values(circ.vertices), rail = Object.values(helix.vertices);
                const at = (i, j) => points[inputs[0] === circ ? j * rail.length + i : i * rim.length + j];
                const distance = (a, b) => Math.hypot(...a.map((x, k) => x - b[k]));
                const joint = rail.findIndex(p => rim.some(q => distance(p, q) < 1e-12));
                assert.ok(joint >= 0);
                const anchor = rim.findIndex(p => distance(p, rail[joint]) < 1e-12);
                for (const [i, p] of rail.entries()) assert.ok(distance(at(i, anchor), p) < 1e-12);
                const center = [0, 1, 2].map(k => rim.reduce((sum, _, j) => sum + at(joint, j)[k], 0) / rim.length);
                assert.ok(Math.hypot(...center) < 1e-12, 'the rim joint must not rotate the section center off the axis');
            }
            for (const [host, result] of [['core', gotCore], ['loader', gotLoader], ['browser', gotBrowser]]) {
                assert.deepEqual(fingerprint(result), expected[label], `${label} ${host} geometry`);
                assert.deepEqual(result.data, gotCore.data, `${label} ${host} topology and authored data`);
            }
        }
        // Single and multi-profile requests share the same generator and byte-budgeted cache.
        {
            const pRes = core.generateSplineCage('extrude', [sq], { offset: 25 }, null, true);
            assert.ok(pRes && pRes.profileToken > 0 && pRes.surface.indices.length === 36, 'direct Extrude square');
            assert.deepEqual(Array.from(pRes.parameters), Array(12).fill(1), 'explicit bottom, top and rail parameters');
            for (let n = 0; n < 12; n++) {
                const profile = core.splinePrimitive('square', { 'side 1': 17+n, 'side 2': 18 }, true).data;
                core.generateSplineCage('extrude', [profile], { offset: 25 }, null, true);
            }
            const reused = core.reusePlanarExtrusion(pRes.profileToken, { offset: -15 });
            assert.ok(reused && reused.surface.report.profileReused === true && reused.surface.indices.length === 36, 'reuse after many small profiles');
            const rebuilt = core.generateSplineCage('extrude', [sq], { offset: -15 }, null, true);
            assert.deepEqual(Array.from(reused.top), Object.entries(rebuilt.data.vertices).filter(([id]) => id.startsWith('top:')).flatMap(([,p]) => p));
            for (const key of ['vertices', 'indices', 'patchHardEdges']) assert.deepEqual(reused.surface[key], rebuilt.surface[key]);
            assert.equal(core.reusePlanarExtrusion(0xffffffff, { offset: 10 }), null, 'missing plan');
            assert.equal(core.reusePlanarExtrusion(pRes.profileToken, { offset: 10, 'start fillet': 1 }), null, 'filleted cap requires a full build');
            // Multi-profile LRU reuse must preserve distinct cached plans without aliasing.
            const lruSq = core.splinePrimitive('square', { 'side 1': 100, 'side 2': 100 },true).data;
            const lruCirc = core.splinePrimitive('circle', { diameter: 100 },true).data;
            core.generateSplineCage('extrude', [lruSq], { offset: -20 }, null, true);
            core.generateSplineCage('extrude', [lruCirc], { offset: 20, 'end cap': false }, null, true);
            const multiReuse = core.generateSplineCage('extrude', [lruCirc, lruSq], { offset: 20 }, null, true);
            assert.equal(multiReuse.surface.indices.length, 152 * 3, 'multi-profile LRU reuse triangle count');
            assert.equal(multiReuse.surface.vertices.length, 80 * 3, 'multi-profile LRU reuse vertex count');
        }
        assert.ok(browserCore.diagnostics().stats.splineGenerators >= beforeGen + genCases.length, 'browserCore splineGenerators stat incremented');
        results.push({ name: 'Spline Generators (15 cases)', wasmMs });
    }

    // =========================================================================
    // 11b. Phase 1 Single-Codebase: Text Font, DIN/ISO Catalogue & SIMD128 Affine
    // =========================================================================
    {
        assert.ok(!HTML.includes('id="frame-spline-font"'), 'index.html must not embed frame-spline-font');
        assert.ok(!HTML.includes('function decodeTextFont'), 'index.html must not contain legacy decodeTextFont');
        assert.ok(!HTML.includes('function cachedText'), 'index.html must not contain legacy cachedText');
        assert.ok(!HTML.includes('function FrameAffineSIMD'), 'index.html must not contain standalone FrameAffineSIMD');
        assert.ok(!HTML.includes('id="frame-unite-wasm"'), 'index.html must not embed frame-unite-wasm');
        assert.equal((HTML.match(/AGFzbQE/g) || []).length, 0, 'index.html must contain zero embedded WASM blobs');
        const uniteWorkerSrc = extractScript(HTML, 'frame-unite-worker');
        assert.ok(!uniteWorkerSrc.includes('class SparseField') && !uniteWorkerSrc.includes('class HermiteStore') && !uniteWorkerSrc.includes('function clusterOctreeMDC'),
            'frame-unite-worker must delegate SparseField/HermiteStore/MDC to WASM');
        assert.ok(!extractScript(HTML, 'frame-spline-kernel').includes('const ge ='), 'frame-spline-kernel must not duplicate DIN/ISO catalogue tables');

        const fontBytes = core.splineFontControlBytes();
        const loaderFontBytes = loader.splineFontControlBytes();
        assertBitExact(fontBytes, loaderFontBytes, 'splineFontControlBytes loader vs core');
        const fontSha = createHash('sha256').update(fontBytes).digest('hex');
        assert.equal(fontSha, '5740a76b1e60d7fbe962251db1b619a4ce28072397cfb94379cd4d74e9e6ac99', 'WASM splineFontControlBytes SHA-256');
        const txtCore = core.splinePrimitive('text', { text: 'Frame\nТекст 42', height: 28 }, false).data;
        const txtLoad = loader.splinePrimitive('text', { text: 'Frame\nТекст 42', height: 28 }, false).data;
        assert.deepEqual(txtCore, txtLoad, 'splinePrimitive(text) loader vs core');
        assert.ok(Object.keys(txtCore.vertices).length > 100 && txtCore.sequences.length > 10, 'multiline text produces vertices & contours');

        const cat = core.hardwareCatalogue();
        assert.deepEqual(cat, loader.hardwareCatalogue(), 'hardwareCatalogue loader vs core');
        assert.equal(Object.keys(cat.carPaintPresets).length, 10, '10 carPaintPresets from C++');
        const {families} = JSON.parse(fs.readFileSync(new URL('./hardware-length-reference.json', import.meta.url), 'utf8'));
        assert.deepEqual(cat.boltLabels, Object.fromEntries(Object.entries(families).map(([id, family]) => [id, family.label])));
        const {WoodTX, Confirmat, ...standards} = cat.bolts;
        assert.equal(Object.keys(standards).length, 8, '8 DIN/ISO bolt types');
        assert.deepEqual(Object.keys(Confirmat.rows), Object.keys(families.Confirmat.rows), 'Confirmat diameters');
        for (const [size, row] of Object.entries(families.Confirmat.rows))
            assert.deepEqual(Confirmat.lengths[size], row.lengths, 'Confirmat lengths for ' + size);
        assert.deepEqual(cat.washers.DIN125.M7, {id:7.4, od:14, t:1.6});
        assert.equal(core.hardwareAutoName('bolt', { type: 'Confirmat', size: 'D7', length: 40 }), 'Confirmat D7*40');
        assert.deepEqual(Object.keys(WoodTX.rows), Object.keys(families.WoodTX.rows), 'Wood TX diameters');
        for (const [size, row] of Object.entries(families.WoodTX.rows))
            assert.deepEqual(WoodTX.lengths[size], row.lengths, 'Wood TX lengths for ' + size);
        assert.equal(cat.nutTypes.length, 7, '7 DIN/ISO nut types');
        assert.equal(cat.washerTypes.length, 4, '4 DIN/ISO washer types');
        let boltSizes = 0, boltLengths = 0;
        for (const t of Object.values(standards)) {
            boltSizes += Object.keys(t.rows).length;
            for (const lens of Object.values(t.lengths)) boltLengths += lens.length;
        }
        assert.equal(boltSizes, 71, '71 DIN/ISO bolt sizes');
        assert.equal(boltLengths, 1422, '1422 DIN/ISO bolt lengths');
        assert.equal(core.hardwareAutoName('bolt', { type: 'DIN 912', size: 'M6', length: 20 }), 'DIN 912 M6*20');
        assert.equal(loader.hardwareAutoName('bolt', { type: 'DIN 912', size: 'M6', length: 20 }), 'DIN 912 M6*20');
        assert.equal(core.hardwareAutoName('nut', { type: 'T-slot slide', size: '5/M3' }), 'T-slot slide 5/M3');
        assert.equal(core.hardwareAutoName('washer', { type: 'DIN 125', size: 'M6' }), 'DIN 125 M6');

        const N = 50000;
        const src = new Float32Array(N * 3);
        for (let i = 0; i < N * 3; i++) src[i] = Math.sin(i * 0.137) * 500 - 12.5;
        const mat = Float64Array.of(0.8660254, -0.5, 0.125, 0, 0.5, 0.8660254, -0.25, 0, -0.1, 0.2, 0.97, 0, 12.5, -45.25, 108.75, 1);
        const jsAffine = (out, s, m, count, dstOff = 0) => {
            const m0 = m[0], m1 = m[1], m2 = m[2], m4 = m[4], m5 = m[5], m6 = m[6], m8 = m[8], m9 = m[9], m10 = m[10], m12 = m[12], m13 = m[13], m14 = m[14];
            for (let i = 0; i < count; i++) {
                const k = i * 3, d = dstOff + k, x = s[k], y = s[k + 1], z = s[k + 2];
                out[d] = m0 * x + m4 * y + m8 * z + m12;
                out[d + 1] = m1 * x + m5 * y + m9 * z + m13;
                out[d + 2] = m2 * x + m6 * y + m10 * z + m14;
            }
            return out;
        };
        const dstJs64 = new Float64Array(N * 3), dstW64 = new Float64Array(N * 3), dstL64 = new Float64Array(N * 3);
        const bAffJs = bench(() => jsAffine(dstJs64, src, mat, N));
        const bAffWasm = bench(() => core.affineTransform(src, mat, true, dstW64, 0));
        loader.affineTransform(src, mat, true, dstL64, 0);
        assertBitExact(dstW64, dstJs64, 'Shared affineTransform Float64 vs scalar JS');
        assertBitExact(dstL64, dstJs64, 'Shared affineTransform loader vs scalar JS');
        const dstJs32 = new Float32Array(30 + 6), dstW32 = new Float32Array(30 + 6);
        dstJs32.fill(-7); dstW32.fill(-7);
        jsAffine(dstJs32, src.subarray(0, 30), mat, 10, 6);
        core.affineTransform(src.subarray(0, 30), mat, false, dstW32, 6);
        assertBitExact(dstW32, dstJs32, 'Shared affineTransform Float32 + destinationOffset');
        results.push({ name: 'SIMD128 Affine Transform (50k v)', jsMs: bAffJs.ms, wasmMs: bAffWasm.ms });
    }

    // =========================================================================
    // 11c. Phase 2 Single-Codebase: Unified Unite & CSG/Planar Boolean Kernels
    // =========================================================================
    {
        const boolWorkerSrc = extractScript(HTML, 'frame-boolean-worker');
        assert.ok(boolWorkerSrc.length < 25000, `frame-boolean-worker must be thin WASM bridge (<25KB), got ${boolWorkerSrc.length}`);
        assert.ok(!boolWorkerSrc.includes('function evaluatePrepared'), 'frame-boolean-worker must not embed JS CSG engine');
        assert.ok(!boolWorkerSrc.includes('function planarContourBoolean'), 'frame-boolean-worker must not embed JS planar engine');

        // Unite kernel parity (shared C++23 unite_kernel in frame-core.wasm)
        const uk = loader.uniteKernel();
        const uSurf = uk.begin_surface();
        assert.ok(uSurf !== 0, 'unite begin_surface');
        assert.equal(uk.resize_surface(uSurf, 4, 12), 1, 'unite surface allocation');
        assert.equal(uk.resize_surface(uSurf, 0x40000000, 3), 0, 'unite allocation byte overflow rejected');
        assert.equal(uk.resize_surface(uSurf, 4, 11), 0, 'unite incomplete triangle rejected');
        const uvp = uk.surface_vertices(uSurf), uip = uk.surface_indices(uSurf);
        new Float32Array(uk.memory.buffer, uvp, 12).set([0,0,0, 0.5,0,0, 0,0.5,0, 0,0,0.5]);
        new Uint32Array(uk.memory.buffer, uip, 12).set([0,2,1, 0,1,3, 0,3,2, 1,2,3]);
        const uStatsPtr = uk.malloc(6 * 4);
        const uCountsPtr = uk.malloc(4 * 4);
        try {
            uk.surface_counts(uSurf, uCountsPtr);
            assert.deepEqual([...new Uint32Array(uk.memory.buffer, uCountsPtr, 2)], [4, 12], 'unite rejected resize preserves storage');
            uk.finish_surface(uSurf, 2.0, uStatsPtr);
            uk.surface_counts(uSurf, uCountsPtr);
            const uFinishStats = new Uint32Array(uk.memory.buffer, uStatsPtr, 6);
            const uCounts = new Uint32Array(uk.memory.buffer, uCountsPtr, 4);
            assert.equal(uFinishStats[1], 1, 'sub-cell solid speck reported dropped');
            assert.equal(uCounts[1], 0, 'sub-cell solid speck dropped by dropSpecks');
        } finally {
            uk.free(uStatsPtr);
            uk.free(uCountsPtr);
            uk.end_surface(uSurf);
        }

        // CSG Boolean: coplanar & offset U/S/I, open-mesh inherited defects, 173 materials,
        // 2-worker prepareOperand bit-exactness, GPU grid mask bit-exactness, planar spline Boolean
        const boxA = makeClosedBoxMesh(10);
        const boxB = makeClosedBoxMesh(10);
        const shiftPos = (src, dx, dy, dz) => {
            const out = new Float32Array(src.length);
            for (let i = 0; i < src.length; i += 3) { out[i] = src[i] + dx; out[i + 1] = src[i + 1] + dy; out[i + 2] = src[i + 2] + dz; }
            return out;
        };
        const tBool0 = performance.now();
        for (const [label, dx, dy, dz] of [['coplanar', 5, 0, 0], ['offset', 4, 3, 2], ['contained', 0, 0, 0]]) {
            const posB = label === 'contained' ? Float32Array.from(boxB.positions, v => v * 0.5 + 2.5) : shiftPos(boxB.positions, dx, dy, dz);
            for (const op of [0, 1, 2]) {
                const res = await loader.booleanRun(op, { positions: boxA.positions, indices: boxA.indices }, { positions: posB, indices: boxB.indices });
                assert.equal(res.report.trusted, true, `CSG ${label} op=${op} trusted`);
                assert.equal(res.report.watertight, true, `CSG ${label} op=${op} watertight`);
                assert.equal(res.report.backend, 'frame-wasm-r6', `CSG ${label} op=${op} backend`);
                if (label === 'coplanar') assert.ok(res.report.coplanarPairs > 0, 'coplanar layout hits exact coplanar resolver');
                else assert.equal(res.report.coplanarPairs, 0, `${label} skips coplanar cache`);
            }
        }
        // Open box (10 tris, missing -Z face untouched by B) vs closed box -> inherited defects allowed, zero new defects
        const openA = { positions: boxA.positions, indices: boxA.indices.slice(6) };
        const openRes = await loader.booleanRun(1, openA, { positions: shiftPos(boxB.positions, 4, 3, 2), indices: boxB.indices });
        assert.equal(openRes.report.trusted, true, 'open mesh subtract trusted via inherited defects');
        assert.equal(openRes.report.newDefectCount, 0, 'open mesh subtract introduces 0 new defects');
        assert.ok(openRes.report.inheritedDefects > 0, 'open mesh subtract tracks inherited defects');

        // Unbounded >255 material IDs preserved across Boolean
        const matA = new Uint32Array(boxA.indices.length / 3).map((_, i) => 500 + i);
        const matB = new Uint32Array(boxB.indices.length / 3).map((_, i) => 900 + i);
        const matRes = await loader.booleanRun(1, { positions: boxA.positions, indices: boxA.indices, faceMaterials: matA },
            { positions: shiftPos(boxB.positions, 4, 3, 2), indices: boxB.indices, faceMaterials: matB });
        assert.equal(matRes.report.trusted, true, 'unbounded material IDs trusted');
        assert.ok(matRes.faceMaterials.some(m => m >= 500 && m < 600) && matRes.faceMaterials.some(m => m >= 900), 'materials from both operands preserved');

        // Pre-prepared operand round-trip bit-exactness
        const pBOff = shiftPos(boxB.positions, 4, 3, 2);
        const preB = loader.booleanPrepareOperand({ positions: pBOff, indices: boxB.indices, faceMaterials: matB });
        assert.ok(preB && preB.byteLength > 32, 'booleanPrepareOperand produces FBPM blob');
        const matRes2 = await loader.booleanRun(1, { positions: boxA.positions, indices: boxA.indices, faceMaterials: matA },
            { positions: pBOff, indices: boxB.indices, faceMaterials: matB }, { prepreparedB: preB, remotePreparedUsed: true });
        assert.equal(matRes2.report.preparationWorkers, 2, 'remote preprepared reports preparationWorkers=2');
        assertBitExact(matRes2.positions, matRes.positions, '2-worker vs 1-worker positions');
        assertBitExact(matRes2.indices, matRes.indices, '2-worker vs 1-worker indices');
        assertBitExact(matRes2.faceMaterials, matRes.faceMaterials, '2-worker vs 1-worker faceMaterials');

        // Planar Spline Boolean (2 overlapping squares + cubic curve provenance)
        const sqA = [[[0,0],[10,0],[10,10],[0,10]]];
        const sqB = [[[5,0],[15,0],[15,10],[5,10]]];
        for (const [op, wantArea] of [[0, 150], [1, 50], [2, 50]]) {
            const pr = loader.booleanPlanar(sqA, sqB, op, null);
            assert.equal(pr.report.trusted, true, `planar op=${op} trusted`);
            assert.equal(pr.contours.length, 1, `planar op=${op} single contour`);
            let area = 0;
            const c = pr.contours[0];
            for (let i = 0; i < c.length; i++) { const a = c[i], b = c[(i + 1) % c.length]; area += a[0] * b[1] - b[0] * a[1]; }
            assert.ok(Math.abs(Math.abs(area) * 0.5 - wantArea) < 1e-6, `planar op=${op} area ${Math.abs(area) * 0.5} vs ${wantArea}`);
        }
        {
            // The two paths share t=.47..48 on x=(t-.47)(t-.48)(t-.49).
            // Matching by coarse nearest samples missed this entire boundary.
            const addSlab = (source, a, b, width, reverse) => {
                const point = (t, h = 0) => {
                    const x = t-.47, y = t-.48, z = t-.49;
                    return [x*y*z + h*(x*y + x*z + y*z), (t+h)*1e-5];
                };
                const begin = point(a), end = point(b);
                const points = [begin, end, [end[0]+width, end[1]], [begin[0]+width, begin[1]]];
                const third = (p, q) => p.map((v, i) => v + (q[i]-v)/3);
                const path = source.edges.length;
                const spans = points.map((p, i) => {
                    const q = points[(i+1)%4], curve = source.curves.length;
                    const cp = i ? [p, third(p,q), third(q,p), q] : [p, point(a,(b-a)/3), point(b,(a-b)/3), q];
                    if (reverse) cp.reverse();
                    source.curves.push({cp, path, piece:reverse ? 3-i : i, angle:path ? 3 : 10});
                    return {curve, t0:reverse ? 1 : 0, t1:reverse ? 0 : 1};
                });
                source.edges.push([spans]);
                return [points];
            };
            for (const reverse of [false, true]) {
                const source = {curves:[], edges:[]};
                const outer = addSlab(source, 0, 1, .1, false);
                const inner = addSlab(source, .47, .48, .03, reverse);
                const pr = loader.booleanPlanar(outer, inner, 2, source);
                assert.equal(pr.report.curveAlignment.coincidentPairs, 1);
                assert.equal(pr.report.curveAlignment.addedSamples, 2);
                assert.equal(pr.curveContours.length, 1);
                assert.equal(pr.contours[0].length, 4);
                for (const [x, y] of inner[0]) {
                    assert.ok(pr.contours[0].some(([u, v]) => Math.hypot(u-x,v-y) < 1e-10));
                }
                assert.ok(pr.curveReport.maxJunctionResidual < 1e-10);
            }
        }
        // A dense input can compact to a small valid contour.
        const repeated = Array(200001).fill(sqA[0][0]).concat(sqA[0].slice(1));
        const compact = loader.booleanPlanar([repeated], sqB, 0, null);
        assert.equal(compact.report.trusted, true);
        assert.deepEqual(compact.contours, loader.booleanPlanar(sqA, sqB, 0, null).contours);
        const boolMs = performance.now() - tBool0;
        results.push({ name: 'Unified Unite + CSG/Planar Boolean', wasmMs: boolMs });
    }

    // =========================================================================
    // 12. Memory Stability (50x repeated calls -> 0 bytes WASM memory growth)
    // =========================================================================
    {
        const memAffIn = Float32Array.of(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
        const memAffOut = new Float64Array(12);
        const memAffMat = Float64Array.of(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, -3, 2, 1);
        const box = makeClosedBoxMesh(10);
        const packed = new Uint32Array(16);
        for (let i = 0; i < 8; i++) { packed[i * 2] = i; packed[i * 2 + 1] = i; }
        const rgbe = makeSyntheticRGBE(64, 32, true);
        const hdr = core.decodeRGBE(rgbe);
        const plyBuf = fs.readFileSync(path.join(ROOT, 'tests/scenes/ply/tet.ply'));
        const objBuf = fs.readFileSync(path.join(ROOT, 'tests/scenes/obj-import/box.obj'));
        const vtkBuf = fs.readFileSync(path.join(ROOT, 'tests/scenes/print-formats/vtk/polyEx.vtk'));
        const memCp = [[146.972,-9.03,.904],[149.797,36.63,-2.313],[163.929,107.56,-9.098],[157.84,188.783,-12.784]];
        const memOrg={mode:'organic',cageVertIds:[0,1],cageEdgeIds:[0],edgeEndpoints:Uint32Array.of(0,1),
            data:{vertices:[[0,0,0],[10,0,0]],segments:[{ha:[2,5,0],hb:[-2,4,0]}]},
            cageVerts:new Float32Array(8),cageEdges:new Float32Array(24)};
        const memFpData = {
            version: 2, approximation: { angle: 10 }, next: 10,
            vertices: { v0: [0,0,0], v1: [10,0,0], v2: [10,10,3], v3: [0,10,0] },
            segments: {
                s0: { id: 's0', a: 'v0', b: 'v1', ha: [3,0,2], hb: [-3,0,2], sequence: 'q0' },
                s1: { id: 's1', a: 'v1', b: 'v2', ha: [0,3,2], hb: [0,-3,1], sequence: 'q0' },
                s2: { id: 's2', a: 'v2', b: 'v3', ha: [-3,0,1], hb: [3,0,2], sequence: 'q0' },
                s3: { id: 's3', a: 'v3', b: 'v0', ha: [0,-3,0], hb: [0,3,0], sequence: 'q0' },
            },
            sequences: [{ id: 'q0', closed: true, first: 'v0', segments: ['s0','s1','s2','s3'] }],
            freeHandles: {},
        };
        const memFpResolved = { fills: [{ loops: [[
            { edge: 's0', reversed: false }, { edge: 's1', reversed: false },
            { edge: 's2', reversed: false }, { edge: 's3', reversed: false },
        ]] }] };
        const memFpCold = core.compileFastPatchTopology(memFpData, memFpResolved, { mode: 'cad' });
        const memRingData = (() => {
            const vertices = {}, segments = {}, sequences = [];
            for (let i = 0; i < 170; i++) {
                const ox = i * 20;
                const b = [`b${i}_0`,`b${i}_1`,`b${i}_2`,`b${i}_3`], t = [`t${i}_0`,`t${i}_1`,`t${i}_2`,`t${i}_3`];
                vertices[b[0]] = [ox,0,0]; vertices[b[1]] = [ox+10,0,0]; vertices[b[2]] = [ox+10,10,0]; vertices[b[3]] = [ox,10,0];
                vertices[t[0]] = [ox,0,10]; vertices[t[1]] = [ox+10,0,10]; vertices[t[2]] = [ox+10,10,10]; vertices[t[3]] = [ox,10,10];
                const qb = { id: `qb${i}`, closed: true, first: b[0], segments: [] };
                const qt = { id: `qt${i}`, closed: true, first: t[0], segments: [] };
                for (let k = 0; k < 4; k++) {
                    const sb = `sb${i}_${k}`, st = `st${i}_${k}`, sr = `sr${i}_${k}`, qr = `qr${i}_${k}`;
                    segments[sb] = { id: sb, a: b[k], b: b[(k+1)%4], ha: [0,0,0], hb: [0,0,0], sequence: qb.id };
                    segments[st] = { id: st, a: t[k], b: t[(k+1)%4], ha: [0,0,0], hb: [0,0,0], sequence: qt.id };
                    segments[sr] = { id: sr, a: b[k], b: t[k], ha: [0,0,0], hb: [0,0,0], sequence: qr };
                    qb.segments.push(sb); qt.segments.push(st);
                    sequences.push({ id: qr, closed: false, first: b[k], segments: [sr] });
                }
                sequences.push(qb, qt);
            }
            return { version: 2, approximation: { angle: 10 }, next: 10, vertices, segments, sequences, freeHandles: {} };
        })();
        const memPlanarSq = core.splinePrimitive('square', { 'side 1': 20, 'side 2': 20 }, false).data;
        // =========================================================================
        // 26. Phase 3a: Normal Map Kernel, Spline Line Cut, Bevel (Vertex+3D Edge),
        //     Spline Outline Cage (2D+3D+Eviction), Surface Distribute & Recognition
        // =========================================================================
        {
            const t0 = performance.now();
            assert.ok(!HTML.includes('frame-geometry-kernel'), 'workers do not load a separate geometry adapter');
            const settings = Array.from({length:32}, (_,i) =>
                core.normalMapSettings('textures/tex-'+String(i+1).padStart(2,'0')+'.webp'));
            assert.deepEqual(settings.map(s=>s.presetIndex), Array.from({length:32}, (_,i)=>i+1));
            assert.equal(settings[2].mode, 2, 'tex-03 morphology/distance mode');
            assert.equal(settings[21].mode, 3, 'tex-22 bevel mode');

            const sq = core.splinePrimitive('square', { 'side 1': 100, 'side 2': 100 }, false).data;
            const proj = { frame: [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1], cx: 0, cy: 0, pixels: 1, ortho: true, near: 0.01, far: 100 };
            const lcPlan = core.splineLineCut(sq, { projection: proj, line: [[0, -100], [0, 100]], planOnly: true });
            assert.equal(lcPlan.hits.length, 2, 'splineLineCut planOnly 2 hits');
            assert.equal(lcPlan.bridges.length, 1, 'splineLineCut planOnly 1 bridge');
            const lcRes = core.splineLineCut(sq, { plan: lcPlan });
            assert.equal(lcRes.changed, true, 'splineLineCut changed');
            assert.equal(lcRes.vertices.length, 2, 'splineLineCut 2 new vertices');
            assert.equal(lcRes.segments.length, 1, 'splineLineCut 1 new bridge segment');

            const v0 = Object.keys(sq.vertices)[0];
            const bevV = core.splineBevel({ data: sq, curve: true, size: 8, round: true, vertices: [v0] });
            assert.equal(bevV.report.curve, true, 'vertex bevel report.curve');
            assert.equal(Object.keys(bevV.data.vertices).length, 5, 'vertex bevel 4 -> 5 verts');
            const cubeCage = core.splinePrimitive('cube', { 'size x': 40, 'size y': 40, 'size z': 40 }, false).data;
            const bevE = core.splineBevel({ data: cubeCage, curve: false, size: 4, round: true });
            assert.equal(bevE.data.version, 4, '3D edge bevel outputs v4 cage');
            assert.ok(bevE.data.sourceCells?.length > 6, '3D edge bevel adds fillet/corner faces');

            const helix = core.splinePrimitive('helix', { 'start diameter': 20, 'end diameter': 20, turns: 1, pitch: 10 }, false).data;
            const hIds = Object.keys(helix.segments);
            const hPrep = core.splineOutlinePrepare(helix, hIds);
            const hOut = core.splineOutlineApply(hPrep, { distance: 2 });
            assert.match(hOut.report.backend, /3d-bishop/);
            assert.ok(hOut.generated.segments.length > 0, '3D ribbon outline generates segments');
            assert.equal(core.splineOutlineFree(hPrep), true);
            assert.throws(() => core.splineOutlineApply(hPrep, {distance: 2}), /Invalid outline handle/);

            const sqIds = Object.keys(sq.segments);
            const ocHandles = new Set();
            try {
                for (let i = 0; i < 65; i++) ocHandles.add(core.splineOutlinePrepare(sq, sqIds));
                assert.equal(ocHandles.size, 65);
                const ocRec = core.splineOutlineApply(ocHandles.values().next().value, { distance: -5 });
                assert.equal(ocRec.generated.segments.length, 4, 'first outline survives all later preparations');
            } finally {
                for (const h of ocHandles) assert.equal(core.splineOutlineFree(h), true);
            }

            {
                // Two coincident edge endpoints have different corner UVs on each side.
                const positions = new Float32Array([0,0,0, 2,0,0, 0,2,0, 0,-2,0]);
                const indices = new Uint32Array([0,1,2, 1,0,3]);
                const uv = new Float32Array([0,0, 1,0, 0,1, 11,0, 10,0, 10,-1]);
                const patch = y => ({
                    vertices: {A:[0,0,0],B:[2,0,0],C:[0,y,0]},
                    segments: {m:{a:'A',b:'B'},a:{a:'C',b:'B'},z:{a:'C',b:'A'}},
                    sourceCells:[{loops:[[{edge:'m'},{edge:'a',reversed:true},{edge:'z'}]]}]
                });
                const patches = [patch(2), patch(-2)];
                const tables = core.surfaceRecognize(positions, indices, { uv, patches });
                assert.equal(tables.length, 2);
                for (const [i,t] of tables.entries()) {
                    const loop = t.byIndex[0];
                    assert.equal(t.byKey['a|m|z'], loop);
                    const d = .005 / 3, sign = i ? -1 : 1;
                    const expected = [[d,d],[.995+d,d],[d,.995+d]];
                    for (let j = 0; j < 3; ++j) {
                        assert.ok(Math.abs(loop[j][0]-expected[j][0]-i*10)<1e-12);
                        assert.ok(Math.abs(loop[j][1]-expected[j][1]*sign)<1e-12);
                    }
                }
                assert.throws(() => core.surfaceRecognize(positions, indices, { uv:uv.subarray(2), patches }));
                assert.throws(() => core.surfaceRecognize(positions, indices, { uv, patches:[] }));
                indices[0] = 4;
                assert.throws(() => core.surfaceRecognize(positions, indices, { uv, patches }));
            }

            const recBox = core.surfaceRecognize(box.positions, box.indices);
            const [[data]] = recBox.batches;
            assert.ok(!recBox.faceted && !recBox.remainder &&
                Object.keys(data.vertices).length === 8 && Object.keys(data.segments).length === 12,
                'surfaceRecognize validates and batches a cube');
            const wasmMs3a = performance.now() - t0;
            {
                // A valid sheet and an independent non-manifold component.
                // Check real partial conversion, original row order and GPU source corners.
                for (const T of [Float32Array, Float64Array]) {
                    const xyz = new T([0,0,0, 5,0,0, 5,5,0, 0,5,0, 10,0,0, 12,0,0, 10,2,0, 10,-2,0, 10,0,1/7]);
                    const idx = Uint32Array.of(0,1,2, 0,2,3, 4,5,6, 5,4,7, 4,5,8);
                    const uv = T === Float32Array ? Float32Array.from(idx, (id,i) => i / 16) : null;
                    const corners = uv && new Float32Array(idx.length*2);
                    if (corners) for (const [i,value] of uv.entries()) corners.set([value,1-value],2*i);
                    const result = core.surfaceRecognize(xyz, idx, { sourceCorners: true, uv: corners });
                    assert.equal(result.batches.length, 1);
                    assert.equal(result.batches[0].length, 1);
                    if (corners) assert.equal(result.batchUVs[0].byIndex[0].length, 4);
                    const r = result.remainder;
                    assert.equal(r.vertices.constructor.name, T.name);
                    assert.deepEqual([...r.vertices], [...xyz.slice(12)]);
                    assert.deepEqual([...r.indices], [0,1,2, 1,0,3, 0,1,4]);
                    assert.deepEqual([...r.sourceCorners], [7,8,9,10,11,12,13,14,15]);
                    const soup = new T([...idx].flatMap(id => [...xyz.subarray(3*id,3*id+3)]));
                    const t = core.surfaceRecognize(soup, null).remainder;
                    assert.deepEqual([...t.vertices], [...soup.slice(18)]);
                    assert.deepEqual([...t.indices], [0,1,2,3,4,5,6,7,8]);
                    assert.equal(t.sourceCorners, null);
                    assert.throws(() => core.surfaceRecognize(xyz, Uint32Array.of(0,0,0)), /usable triangles/);
                    idx[8] = 9;
                    assert.throws(() => core.surfaceRecognize(xyz, idx), /index out of range/);
                }
                const n = 2049, xyz = new Float64Array(12*n), idx = new Uint32Array(6*n);
                for (let i = 0; i < n; ++i) {
                    const x = 3*(i % 64), y = 3*Math.floor(i/64), k = 4*i;
                    xyz.set([x,y,0, x+1,y,0, x+1,y+1,0, x,y+1,0], i*12);
                    idx.set([k,k+1,k+2, k,k+2,k+3], i*6);
                }
                const rec = core.surfaceRecognize(xyz, idx);
                assert.equal(rec.batches[0].length, n, 'independent sheets beyond the old component cutoff');
                assert.equal(rec.remainder, null);
                assert.deepEqual(Object.values(rec.batches[0].at(-1).vertices).flat().sort((a,b)=>a-b),
                    [...xyz.slice(-12)].sort((a,b)=>a-b));
            }
            results.push({ name: 'Phase 3a Geometry+Map Kernels', wasmMs: wasmMs3a });
        }

        // =========================================================================
        // 23. Spline surfaces, source accuracy and authoring
        // =========================================================================
        {
            const t0 = performance.now();
            const browserCore = await loadActualBrowserFrameWasmCore();
            const kSrc = HTML.match(/<script id="frame-spline-kernel" type="text\/plain">([\s\S]*?)<\/script>/)[1];
            const wSrc = HTML.match(/<script id="frame-spline-worker" type="text\/plain">([\s\S]*?)<\/script>/)[1];
            const workerBindings=browserCore.splineWorkerRuntimeSource();
            assert.ok(!/FrameSplineKernel|generatedCellPlans|frame_wasm_spline_insert_v1|frame_wasm_stock_audit/.test(workerBindings+wSrc),
                'workers use shared WASM bindings without editor handlers');
            assert.ok(!/buildSurface|frame_wasm_spline_build_surface/.test(wSrc + workerBindings), 'no second surface worker for recognition');
            assert.ok(!/prepareFresh|assembleDelta|buildBatch|assembleSurface/.test(wSrc), 'worker does not own geometry assembly');
            for (const sym of [
                'function optimizeInteriorFlips(', 'function pairRails(', 'function earClipFlat(',
                'function unsplitCubic(', 'function patchCellTangents(', 'function straightMonotone(',
                'surfacePatchCreate(', 'surfaceBuilderCell(', 'frame_wasm_spline_classify_cell(',
            ]) {
                assert.ok(!HTML.includes(sym), `Retired Phase 3a-2 symbol ${sym} must not remain in index.html`);
            }

            // Compare an actual annular cap across the two WASM adapters.
            const kernel = Function('return (' + kSrc + ')')()();
            kernel.attachWasm(core);
            const tube = splineProfile(kernel, [[0,0,10],[0,0,5]], 'mixed');
            const cap = core.resolveCage(tube).fills.find(f => f.loops.length === 2);
            assert.ok(cap, 'nested profiles resolve to a cap with one hole');
            const options = {angle:10, cells:{fills:[cap]}};
            const ring = core.buildSplineSurface(tube, options);
            assert.equal(ring.indices.length, 24, 'the square annulus has eight triangles');
            assert.deepEqual(Array.from(loader.buildSplineSurface(tube, options).indices), Array.from(ring.indices),
                'cap indices agree across adapters');

            // Test the shipped full-surface path, including closed-shell orientation.
            const sphCage = core.splinePrimitive('sphere', { diameter: 100 }, false).data;
            const builtSph = core.buildSplineSurface(sphCage, { angle: 10 });
            assert.equal(builtSph.report.meshValidation.boundaryEdges, 0, 'buildSplineSurface sphere watertight');
            assert.equal(builtSph.report.meshValidation.nonManifoldEdges, 0, 'buildSplineSurface sphere manifold');
            assert.ok(builtSph.report.meshValidation.volume > 4e5, `buildSplineSurface sphere volume=${builtSph.report.meshValidation.volume}`);
            const cubeCage3a2 = core.splinePrimitive('cube', { 'size x': 40, 'size y': 40, 'size z': 40 }, false).data;
            const cubeRes3a2 = core.resolveCage(cubeCage3a2);
            const kinds = core.classifySurfaceKinds(cubeCage3a2, cubeRes3a2.fills);
            assert.equal(kinds.knownSurfaceKinds.flat, 6, 'Cube has six planar quads');
            assert.equal(kinds.gpuCells, 6);
            const reversed = structuredClone(cubeRes3a2);
            for (const fill of reversed.fills) for (const loop of fill.loops) {
                loop.reverse();
                for (const ref of loop) ref.reversed = !ref.reversed;
            }
            const oriented = core.buildSplineSurface(cubeCage3a2, {cells:reversed}).report.meshValidation;
            assert.equal(oriented.windingErrors, 0);
            assert.ok(Math.abs(oriented.volume - 64000) <= 64000 * Number.EPSILON, 'full builder orients a reversed cube outward');

            // 4. SourceAccuracy (FastPatch mode) + cached planar proof
            const edgeMap3a2 = new Map(Object.keys(cubeCage3a2.segments).map((id, i) => [id, i]));
            const edgeSub3a2 = new Uint32Array(edgeMap3a2.size).fill(1);
            const acc3a2 = core.sourceAccuracyFastPatch(cubeCage3a2, cubeRes3a2, edgeMap3a2, edgeSub3a2, 'cad', null, new Map(), null);
            assert.equal(acc3a2.surfaceCertified, true, 'sourceAccuracyFastPatch certifies cube');
            assert.equal(acc3a2.solidEnvelopeCertified, true, 'sourceAccuracyFastPatch certifies closed cube envelope');
            assert.equal(acc3a2.tessellationError, 0, 'sourceAccuracyFastPatch flat cube tessellationError===0');
            assert.equal(acc3a2.solidBand, 'matched-parameterization', 'sourceAccuracyFastPatch cube solidBand');

            // 5. Canonical SplineAuthoring ops + validate malformed cage
            const sq3a2 = core.splinePrimitive('square', { 'side 1': 40, 'side 2': 40 }, false).data;
            assert.equal(core.splineValidate(sq3a2).ok, true, 'splineValidate accepts valid square');
            const badSq = structuredClone(sq3a2);
            badSq.vertices[Object.keys(badSq.vertices)[0]] = [NaN, 0, 0];
            const badVal = core.splineValidate(badSq);
            assert.equal(badVal.ok, false, 'splineValidate rejects NaN vertex');
            assert.ok(badVal.errors.some(e => e.includes('is not finite')), 'splineValidate reports exact non-finite vertex message');

            const topo3a2 = core.resolveCage(sq3a2);
            assert.equal(topo3a2.fills.length, 1, 'resolveCage finds 1 square fill');
            assert.equal(topo3a2.fills[0].planar, true, 'resolveCage finds 1 planar fill');

            const softSq = structuredClone(sq3a2);
            const editSoft = Function('globalThis',extractFunction(HTML,'editSplineTangents')+';return editSplineTangents;')({frameWasm:core});
            editSoft(softSq,Object.keys(softSq.vertices),'soft')();
            assert.ok(Math.hypot(...Object.values(softSq.segments)[0].ha) > 1, 'Soft sets smooth handles');

            const delOut = core.splineDeleteElements(softSq, { vertices: [Object.keys(softSq.vertices)[0]], segments: [] });
            assert.equal(Object.keys(delOut.data.vertices).length, 3, 'splineDeleteElements dissolves degree-2 vertex (4 -> 3)');
            assert.equal(core.splineValidate(delOut.data).ok, true, 'splineDeleteElements output is valid');

            const lobeCage = {
                version: 2, approximation: { angle: 10 }, next: 10,
                vertices: { v0: [0,0,0], v1: [20,0,0] },
                segments: { s0: { id: 's0', a: 'v0', b: 'v1', ha: [10,15,0], hb: [-10,15,0], sequence: 'q0' } },
                sequences: [{ id: 'q0', segments: ['s0'], closed: false, first: 'v0' }],
                freeHandles: {},
            };
            const weldOut = core.splineWeldVertices(lobeCage, 'v0', 'v1');
            assert.equal(weldOut.target, 'v0', 'splineWeldVertices returns target');
            assert.equal(Object.keys(weldOut.data.segments).length, 2, 'splineWeldVertices splits curved lobe into 2 spans');
            assert.equal(core.splineValidate(weldOut.data).ok, true, 'splineWeldVertices output is valid');

            const chainCage = {
                version: 2, approximation: { angle: 10 }, next: 20,
                vertices: { v0: [0,0,0], v1: [10,0,0], v2: [20,0,0] },
                segments: {
                    s0: { id: 's0', a: 'v0', b: 'v1', ha: [0,0,0], hb: [0,0,0], sequence: 'q0' },
                    s1: { id: 's1', a: 'v1', b: 'v2', ha: [0,0,0], hb: [0,0,0], sequence: 'q1' },
                },
                sequences: [
                    { id: 'q0', segments: ['s0'], closed: false, first: 'v0' },
                    { id: 'q1', segments: ['s1'], closed: false, first: 'v1' },
                ],
                freeHandles: {},
            };
            const seqOut = core.splineSetSegmentsAsSequence(chainCage, ['s0', 's1']);
            assert.equal(seqOut.ok, true, 'splineSetSegmentsAsSequence joins sequential segments');
            assert.equal(seqOut.data.sequences.length, 1, 'splineSetSegmentsAsSequence merges into 1 sequence');

            // Verify browserCore stats incremented
            browserCore.buildSplineSurface(cubeCage3a2, {cells:cubeRes3a2});
            browserCore.sourceAccuracyFastPatch(cubeCage3a2, cubeRes3a2, edgeMap3a2, edgeSub3a2, 'cad', null, null, null);
            browserCore.splineValidate(sq3a2);
            const bStats = browserCore.diagnostics().stats;
            assert.ok(bStats.surfaceBuilds > 0 && bStats.sourceAccuracies > 0 && bStats.splineAuthorOps > 0,
                'browserCore Phase 3a-2 stats incremented');
            const wasmMs3a2 = performance.now() - t0;
            results.push({ name: 'Phase 3a-2 Spline/Surface/Acc', wasmMs: wasmMs3a2 });
        }

        // =========================================================================
        // 28. Phase 3b: Unified Polygon Ops (extrudeFaces/Edges, duplicateFaces, autoWeld, connect, creaseNormals)
        // =========================================================================
        {
            const t0 = performance.now();
            const quadV = new Float32Array([0,0,0, 10,0,0, 10,10,0, 0,10,0]);
            const quadI = new Uint32Array([0,1,2, 0,2,3]);
            const quadUv = new Float32Array([0,0, 1,0, 1,1, 0,0, 1,1, 0,1]);

            // 1. extrudeFaces (perimeter-only walls: 2 cap tris + 4 perimeter edges * 2 = 10 tris, 0 interior walls!)
            const ef = core.polygonKernel({ op: 'extrudeFaces', vertices: quadV, indices: quadI, uv: quadUv, faces: [0, 1], offset: [0, 0, 5] });
            assert.equal(ef.vertices.length, 3 * ef.vertexCount);
            assert.equal(ef.indices.length / 3, 10, 'extrudeFaces builds 2 caps + 8 perimeter wall tris (no interior wall)');
            assert.equal(ef.uv.length, ef.indices.length * 2, 'extrudeFaces preserves per-corner UV count');

            // 2. extrudeEdges (1 edge -> +2 tris, 1 frontier edge)
            const ee = core.polygonKernel({ op: 'extrudeEdges', vertices: quadV, indices: quadI, uv: quadUv, edges: ['0:1'], offset: [0, -5, 0] });
            assert.equal(ee.vertices.length, 3 * ee.vertexCount);
            assert.equal(ee.indices.length / 3, 4, 'extrudeEdges adds 2 triangles');
            assert.equal(ee.frontierEdges.length, 1, 'extrudeEdges returns 1 frontier edge');

            // 3. duplicateFaces (copy face 0 -> 3 tris total, 1 copied cap face)
            const df = core.polygonKernel({ op: 'duplicateFaces', vertices: quadV, indices: quadI, uv: quadUv, faces: [0] });
            assert.equal(df.vertices.length, 3 * df.vertexCount);
            assert.equal(df.indices.length / 3, 3, 'duplicateFaces adds 1 copied triangle');
            assert.equal(df.newFaces.length, 1, 'duplicateFaces reports 1 new face');

            // 4. autoWeld (bowtie: move vertex 2 to coincide with vertex 3 -> welds 6 verts -> 5 verts)
            const weldV = new Float32Array([-50,-50,0, 0,-50,0, 50,0,0, 50,0,0, 100,0,0, 50,50,0]);
            const weldI = new Uint32Array([0,1,2, 3,4,5]);
            const aw = core.polygonKernel({ op: 'autoWeld', vertices: weldV, indices: weldI, vertex: 2, tolerance: 0.1 });
            assert.ok(aw && !aw.unchanged, 'autoWeld changed');
            assert.equal(aw.vertices.length / 3, 5, 'autoWeld reduces logical vertex count 6->5');
            assert.equal(aw.indices.length / 3, 2, 'autoWeld retains 2 non-degenerate triangles');

            // 5. connectMeshes (reflected det<0 matrix swaps winding & triEdgeFlags bit1<->bit2!)
            const partA = {
                vertices: new Float32Array([0,0,0, 10,0,0, 0,10,0]),
                indices: new Uint32Array([0,1,2]),
                uv: new Float32Array([0,0, 1,0, 0,1]),
                edgeFlags: new Uint8Array([0x2]), // bit1 set
                baseMaterialId: 1,
                matrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1],
            };
            const partB = {
                vertices: new Float32Array([0,0,0, 10,0,0, 0,10,0]),
                indices: new Uint32Array([0,1,2]),
                uv: new Float32Array([0,0, 1,0, 0,1]),
                edgeFlags: new Uint8Array([0x2]), // bit1 -> must swap to bit2 (0x4) under reflection!
                baseMaterialId: 2,
                matrix: [-1,0,0,0, 0,1,0,0, 0,0,1,0, 20,0,0,1], // det = -1 reflection!
            };
            const cm = core.polygonKernel({ op: 'connect', parts: [partA, partB] });
            assert.equal(cm.vertices.length, 3 * cm.vertexCount);
            assert.equal(cm.indices.length / 3, 2, 'connect merges 2 triangles');
            assert.equal(cm.triEdgeFlags[0], 0x2, 'connect keeps unreflected triEdgeFlags bit1');
            assert.equal(cm.triEdgeFlags[1], 0x4, 'connect swaps reflected triEdgeFlags bit1<->bit2');
            assert.equal(cm.materialPalette.length, 2, 'connect builds 2-entry material palette');
            assert.ok(cm.triMaterialIds instanceof Uint16Array, 'ordinary faces keep compact slots');
            const nWide = 65537, indicesWide = Uint32Array.from({length: nWide * 3}, (_, i) => i % 3);
            const wide = core.polygonKernel({ op: 'connect', parts: [{
                vertices: partA.vertices, indices: indicesWide, edgeFlags: new Uint8Array(nWide).fill(5),
                matIds: Uint32Array.from({length: nWide}, (_, i) => i + 9000)
            }] });
            assert.ok(wide.triMaterialIds instanceof Uint32Array, 'large palettes promote only their own mesh');
            assert.deepEqual(Array.from(wide.triMaterialIds.slice(-3)), [65535, 65536, 65537]);
            assert.equal(wide.materialPalette.at(-1), 9000 + nWide - 1);
            assert.equal(wide.triEdgeFlags.at(-1), 5, 'following channels remain aligned');
            // Reflected triangle winding check: normal should still point +Z
            const b0 = cm.indices[3] * 3, b1 = cm.indices[4] * 3, b2 = cm.indices[5] * 3;
            const e1x = cm.vertices[b1] - cm.vertices[b0], e1y = cm.vertices[b1 + 1] - cm.vertices[b0 + 1];
            const e2x = cm.vertices[b2] - cm.vertices[b0], e2y = cm.vertices[b2 + 1] - cm.vertices[b0 + 1];
            assert.ok(e1x * e2y - e1y * e2x > 0, 'connect flips reflected triangle winding to preserve outward +Z normal');

            // 6. Both loaders must report the FP32 threshold used by the alias kernel.
            for (const engine of [core, loader]) {
                for (const angle of [0, 44, 89.99999999999999, 90, 90.00000000000001, 180]) {
                    const cn = engine.polygonKernel({
                        op: 'creaseNormals', angle,
                        vertices: new Float32Array([0,0,0, 1,0,0, 0,1,0, 0,0,1]),
                        indices: new Uint32Array([0,1,2, 1,0,3])
                    });
                    assert.equal(cn.creaseCos, engine.polygonCreaseCos(angle));
                    assert.equal(cn.creaseCos, angle === 90 ? 0 : Math.fround(Math.cos(angle * Math.PI / 180)));
                    assert.equal(cn.vertexCount, angle < 90 ? 6 : 4);
                }
            }
            for (const deg of [43.9, 44.1]) {
                const rad = deg * Math.PI / 180;
                const cn = core.polygonKernel({
                    op: 'creaseNormals',
                    vertices: new Float32Array([0,-30,0, 0,30,0, -60,0,0, 60*Math.cos(rad),0,60*Math.sin(rad)]),
                    indices: new Uint32Array([0,1,2, 1,0,3]),
                    angle: 44,
                });
                assert.equal(cn.positions.length / 3, deg > 44 ? 6 : 4, `creaseNormals split at ${deg} deg`);
                assert.equal(cn.normals.length, cn.positions.length, `creaseNormals normal length at ${deg} deg`);
            }

            // Browser loader wrapper parity check
            const browserCore = await loadActualBrowserFrameWasmCore();
            const bCn = browserCore.polygonKernel({ op: 'extrudeFaces', vertices: quadV, indices: quadI, faces: [0, 1], offset: [0, 0, 5] });
            assert.equal(bCn.indices.length / 3, 10, 'browserCore.polygonKernel extrudeFaces parity');
            const wasmMs3b = performance.now() - t0;
            results.push({ name: 'Phase 3b Unified Polygon Ops', wasmMs: wasmMs3b });
        }

        // =========================================================================
        // 29. Phase 5a Unified FrameMorph (C++23 WASM vs r248 Golden & Source Hygiene)
        // =========================================================================
        {
            // Source hygiene: superseded JS morph math must stay removed from index.html.
            for (const sym of [
                'function robustInverse(', 'function inverseSubset(', 'function applyRegion(',
                'function frameMorphEvaluateNative(', 'function polarRotation3x3(',
                'function evaluateGLTFSkeleton(', 'function computeTargetSkinWeights(',
            ]) {
                assert.equal(HTML.includes(sym), false, `Superseded Morph JS helper ${sym} still present in index.html`);
            }

            const browserCore = await loadActualBrowserFrameWasmCore();
            const morphStatsBefore = browserCore.diagnostics().stats.morphOps;
            const golden = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/scenes/morph-r248-reference.json'), 'utf8'));

            const tEval0 = performance.now();
            let maxEvalErr = 0;
            for (const sample of golden.samples) {
                const gotL = loader.morphEvaluate(golden.model, sample.values);
                const gotB = browserCore.morphEvaluate(golden.model, sample.values);
                assert.deepEqual(gotL, gotB, 'morphEvaluate loader vs browserCore bit-exact');
                for (const [id, pt] of Object.entries(sample.points)) {
                    assert.ok(gotL[id], `morphEvaluate missing point ${id}`);
                    for (let a = 0; a < 3; a++) {
                        const err = Math.abs(gotL[id][a] - pt[a]);
                        if (err > maxEvalErr) maxEvalErr = err;
                        assert.ok(err < 1e-10, `r248 morphEvaluate ${id}[${a}] err=${err}`);
                    }
                }
            }
            const invL = loader.morphInverse(golden.model, golden.targets, { tolerance: 1e-6 });
            const invB = browserCore.morphInverse(golden.model, golden.targets, { tolerance: 1e-6 });
            assert.deepEqual(invL, invB, 'morphInverse loader vs browserCore bit-exact');
            assert.equal(invL.converged, true, 'r248 morphInverse converged');
            assert.equal(invL.iterations, golden.inverse.iterations, 'r248 morphInverse iterations exact');
            let maxInvErr = 0;
            for (let i = 0; i < golden.inverse.values.length; i++) {
                const err = Math.abs(invL.values[i] - golden.inverse.values[i]);
                if (err > maxInvErr) maxInvErr = err;
                assert.ok(err < 1e-9, `r248 morphInverse val[${i}] err=${err}`);
            }

            // Primitives: anchor, frame, region, fit, capture, adapt, adaptPolygon
            const refPts = { a: [0,0,0], b: [20,0,0], c: [20,10,0], d: [40,0,0], e: [40,10,0] };
            const planKey=(api,vertices,region,extra={})=>api.morphPlan({
                action:'key',snapshot:{exists:true,mode:'Solve',activeId:'pose',
                    poses:[{id:'pose',name:'Turn',keys:[{q:0,regions:[]}]}]},
                hasRegions:true,regions:[region],reference:{vertices},...extra
            });
            const turn={controls:['d','e'],center:[20,0,0],axis:[0,0,1],angle:65};
            const group={controls:['d','e'],axes:['a','b','c'],center:[20,0,0]};
            for(const api of [loader,browserCore]){
                const plan=planKey(api,refPts,turn,{hasGroups:true,groups:[group]});
                assert.equal(plan.status,0,plan.error);
                const an=plan.groups[0].frame.anchor,rg=plan.keys[1].regions[0];
                assert.ok(an.ids.includes('b')&&an.ids.length>=3,'A group binds its anchor to the current reference');
                assert.deepEqual(rg.ids,['d','e']);
                assert.equal(rg.frame.axes.length,3);
                assert.equal(planKey(api,refPts,{...turn,controls:['missing']}).status,2);
                assert.equal(planKey(api,refPts,{...turn,controls:['d','d']}).status,2);
                assert.equal(planKey(api,refPts,turn,{hasGroups:true,groups:[{...group,axes:['a','a','a']}]}).status,2);
                assert.equal(planKey(api,refPts,turn,{frame:25,hasMax:true,max:2e-15}).keys[1].q,5e-16);
                assert.equal(planKey(api,refPts,turn,{
                    frame:1,hasMin:true,min:1,hasMax:true,max:1+Number.EPSILON
                }).status,2);
            }
            const ref = {vertices:refPts,segments:{de:{a:'d',b:'e',ha:[0,0,0],hb:[0,0,0]}}};
            const target = {...refPts, d:[20,20,0], e:[10,20,0], 'h:de:ha':[20,20,0], 'h:de:hb':[10,20,0]};
            const captured = loader.morphCapture(ref, target, 1);
            const relativeKeys = loader.morphCaptureDeltas(ref,[['v:d',[-20,20,0]],['v:e',[-30,10,0]]]);
            assert.deepEqual(relativeKeys,[{q:0,regions:[]},captured],'relative handles travel with their endpoints');
            const controls = {
                vertices:refPts, segments:{'edge:0':{a:'d',b:'e',ha:[1,2,3],hb:[-1,-2,-3]}},
                freeHandles:{d:{in:[7,8,9],out:[1,1,1]}},
            };
            const relative = [['v:d',[2,1,4]],['ha:edge:0',[0,4,0]],['hb:edge:0',[1,0,0]],
                              ['fi:d',[1,0,-1]],['fo:d',[0,0,3]]];
            const posed = {...refPts,d:[42,1,4],'h:edge:0:ha':[43,7,7],'h:edge:0:hb':[40,8,-3],
                            'f:d:in':[50,9,12],'f:d:out':[43,2,8]};
            const exact = loader.morphCapture(controls,posed,1);
            assert.deepEqual(loader.morphCaptureDeltas(controls,relative),[{q:0,regions:[]},exact]);
            assert.deepEqual(loader.morphCaptureDeltas(controls,relative.slice().reverse()),[{q:0,regions:[]},exact]);
            assert.deepEqual(loader.morphCaptureDeltas(controls,[]),[{q:0,regions:[]},{q:1,regions:[]}]);
            assert.deepEqual(controls.vertices.d,[40,0,0]);assert.deepEqual(controls.segments['edge:0'].ha,[1,2,3]);
            const fitted = loader.morphEvaluate({reference:ref, morphs:[{min:0,max:1,keys:[{q:0,regions:[]},captured]}]},[1]);
            for (const id of ['d','e']) {
                const error = Math.hypot(...fitted[id].map((v, i) => v - target[id][i]));
                assert.ok(error < 1e-10, 'morphCapture reconstructs a rigid rotation, error=' + error);
            }
            const capKey = loader.morphCapture(golden.model.reference, {
                ...loader.morphEvaluate(golden.model, [0, 0]),
                d: [20, 20, 0], e: [10, 20, 0],
            }, 1);
            assert.equal(capKey.q, 1, 'morphCapture q=1');
            assert.ok(capKey.regions.length > 0, 'morphCapture created regions');

            // nativeCurves + curveMeta (r248 cubic midpoint = 80.0) + transformGroups + morphPoseTracks
            const trajRef = {
                vertices: { v0: [0, 0, 10], v1: [100, 0, 0], v2: [0, 100, 0] },
                segments: {
                    s0: { id: 's0', a: 'v0', b: 'v1', ha: [0,0,0], hb: [0,0,0] },
                    s1: { id: 's1', a: 'v1', b: 'v2', ha: [0,0,0], hb: [0,0,0] },
                    s2: { id: 's2', a: 'v2', b: 'v0', ha: [0,0,0], hb: [0,0,0] },
                },
                freeHandles: {},
            };
            const trajCap100 = loader.morphCapture(trajRef, {
                v0: [0, 100, 10], v1: [100, 0, 0], v2: [0, 100, 0],
                'h:s0:ha': [0, 100, 10], 'h:s0:hb': [100, 0, 0],
                'h:s1:ha': [100, 0, 0], 'h:s1:hb': [0, 100, 0],
                'h:s2:ha': [0, 100, 0], 'h:s2:hb': [0, 100, 10],
            }, 100);
            const trajChannel = {
                id: 'traj', name: 'Trajectory', min: 0, max: 100, value: 50,
                interpolation: 'Spline', nativeCurves: true,
                keys: [{ q: 0, regions: [] }, trajCap100],
                curveMeta: {
                    'point:v0': [
                        [0, { axes: [0,1,2], interp: 'hard', modes: ['hard','soft','hard'], auto: [false,false,false], tout: [100/3, 100/3, 100/3], hout: [0, 80, 0] }],
                        [100, { axes: [0,1,2], interp: 'hard', modes: ['hard','soft','hard'], auto: [false,false,false], tin: [100/3, 100/3, 100/3], hin: [0, 0, 0] }],
                    ],
                },
            };
            const ptTracks = loader.morphPoseTracks(trajRef, trajChannel);
            assert.ok(ptTracks.tracks.get('point:v0')?.keys.size === 2 && ptTracks.affected.has('v0'), 'morphPoseTracks v0');
            const trajOut = loader.morphEvaluate({ reference: trajRef, morphs: [trajChannel] }, [50]);
            assert.ok(Math.abs(trajOut.v0[1] - 80) < 1e-8 && Math.abs(trajOut.v0[0]) < 1e-8 && Math.abs(trajOut.v0[2] - 10) < 1e-8,
                `nativeCurves cubic midpoint expected [0,80,10], got ${JSON.stringify(trajOut.v0)}`);

            for(const [min,max] of [[0,1e-25],[-1e-25,2e-25],[-1e308,1e308]]){
                const range={...trajChannel,min,max,_fraction:.5,
                    keys:trajChannel.keys.map((key,i)=>({...key,q:i?max:min}))};
                const inferred=loader.morphPoseTracks(trajRef,{...range,curveMeta:{}});
                assert.deepEqual(Array.from(inferred.tracks.get('point:v0').keys.keys()),[0,100]);
                for(const core of [loader,browserCore]){
                    const model={reference:trajRef,morphs:[range]};
                    assert.ok(Math.abs(core.morphEvaluate(model).v0[1]-80)<1e-8);
                    const linear={...range,nativeCurves:false,interpolation:'Linear',keys:range.keys.slice().reverse()};
                    assert.ok(Math.abs(core.morphEvaluate({...model,morphs:[linear]}).v0[1]-50)<1e-8);
                }
            }

            // Curves and HASH must retain off-grid frame positions and the original
            // authored coordinates when an interval changes under existing keys.
            {
                const frames=[-.125,5.25,5.250000001,100,2**32+1.5,2**32+2.5];
                const keys=frames.map((q,i)=>({...trajCap100,q,regions:i?trajCap100.regions:[]}));
                const channel={...trajChannel,min:0,max:100,keys,curveMeta:{}};
                const reference=trajRef,model={reference,morphs:[channel]};
                for(const api of [loader,browserCore]){
                    const curves=api.morphPoseTracks(reference,channel);
                    const track=curves.tracks.get('point:v0');
                    assert.equal(track.keys.size,frames.length);
                    const before=[...track.keys.keys()];
                    const synced=api.morphSyncTracks(model,0,curves.tracks);
                    assert.deepEqual(synced.keys.map(k=>k.q),frames);
                    assert.deepEqual(synced.curveMeta['point:v0'].map(([f])=>f),before);
                    const reopened=api.morphPoseTracks(reference,{...channel,...synced});
                    assert.deepEqual([...reopened.tracks.get('point:v0').keys.keys()],before);
                    const conflict={...channel,min:1,max:1+Number.EPSILON,keys:[]};
                    const edits=new Map([['point:v0',{base:trajRef.vertices.v0,
                        keys:new Map([[0,{v:[0,0,10]}],[1,{v:[0,1,10]}]])}]]);
                    assert.throws(()=>api.morphSyncTracks({reference,morphs:[conflict]},0,edits),/distinct finite frame/i);
                    edits.get('point:v0').keys.delete(0);
                    assert.throws(()=>api.morphSyncTracks({reference,morphs:[conflict]},0,edits),/distinct finite frame/i);
                }
            }

            // Morph evaluation and live Curves must agree with independent sparse
            // axes, explicit and automatic tangents and a missing axis.
            const sparseChannel = {...trajChannel, curveMeta:{
                'point:v0': [0,11,26,39,58,70,86,100].map((f,i)=>[f,{
                    axes:i===0||i===7?[0,1]:[i%2], modes:['soft','soft','hard'],
                    auto:[false,true,false], interp:'soft',
                    tin:[4.5,null,null], tout:[5.25,null,null], hin:[-4,null,null], hout:[2,null,null]
                }])
            }};
            const sparseTrack = loader.morphPoseTracks(trajRef, sparseChannel).tracks.get('point:v0');
            const sparseTimes = (track,a)=>[...track.keys].filter(([,key])=>key.axes.includes(a)).map(([f])=>f);
            for(const f of [0,5e-10,10.25,11,25.75,41.25,58,93.5,100]){
                const want = loader.animSampleTrack(sparseTrack,f,3,sparseTimes,t=>t.base);
                const got = loader.morphEvaluate({reference:trajRef,morphs:[sparseChannel]},[f]).v0;
                assert.ok(got.every((x,a)=>Math.abs(x-want[a])<1e-9),'sparse Morph and Curves agree at '+f);
            }

            // adaptPolygon: split edge 0:1 and confirm surviving + new vertex IDs and preserved keys/deltas
            const polyPoints = { '0': [0,0,10], '1': [100,0,0], '2': [0,100,0] };
            const rise=planKey(loader,polyPoints,{
                controls:['0'],center:[0,0,10],axis:[0,0,1],angle:0,position:[0,50,0]
            });
            assert.equal(rise.status,0,rise.error);
            const polyBefore = {
                reference: {vertices:polyPoints,segments:{},freeHandles:{}},
                morphs: [
                    { id: 'r1', name: 'R1', min: 0, max: 1, value: 0, interpolation: 'Arc', keys: rise.keys },
                    { id: 'd1', name: 'D1', min: 0, max: 1, value: 0, interpolation: 'Linear', directDeltas: true, deltas: [['0', [0, 20, 0]]] },
                ],
            };
            const ap = loader.morphAdaptPolygon(
                polyBefore, ['0', '1', '2'],
                new Float32Array([0,0,10, 100,0,0, 0,100,0, 50,0,5]),
                new Uint32Array([0,3,2, 3,1,2]),
            );
            assert.equal(ap.vertexIds.length, 4, 'morphAdaptPolygon 4 vertexIds');
            assert.equal(ap.vertexIds[0], '0', 'morphAdaptPolygon preserved v0 id');
            assert.equal(ap.morphs[0].keys[1].regions.length, 1, 'morphAdaptPolygon kept region key');
            assert.equal(ap.morphs[1].directDeltas, true, 'morphAdaptPolygon kept directDeltas flag');
            assert.equal(ap.morphs[1].deltas.length, 1, 'morphAdaptPolygon kept surviving direct delta');

            // morphBakeSkeleton: 90 deg Z joint rotation on curved spline verifies 3x3 polar handle rotation
            const q90z = [0, 0, Math.SQRT1_2, Math.SQRT1_2];
            const skBaked = loader.morphBakeSkeleton({
                units: 1000,
                nodes: [
                    { parent: -1, t: [0,0,0], r: [0,0,0,1], s: [1,1,1] },
                    { parent: 0, t: [0,0,0], r: [0,0,0,1], s: [1,1,1] },
                ],
                skin: {
                    joints: [0, 1],
                    inverseBindMatrices: [
                        [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1],
                        [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1],
                    ],
                },
                animation: {
                    samplers: [{ interpolation: 'LINEAR', comps: 4, times: [0, 1], values: [0,0,0,1, ...q90z] }],
                    channels: [{ node: 1, sampler: 0, path: 'rotation' }],
                },
                meshNodeIndex: -1,
                sourceSkin: {
                    positions: new Float32Array([0,0,0, 100,0,0]),
                    joints: new Uint16Array([0,0,0,0, 1,0,0,0]),
                    weights: new Float32Array([1,0,0,0, 1,0,0,0]),
                },
                isSpline: true,
                targetVertexIds: ['v0', 'v1'],
                targetPositions: [[0,0,0], [100,0,0]],
                targetSegments: [{ id: 's5', aIdx: 0, bIdx: 1, ha: [0,0,0], hb: [0, -33, 8] }],
                sampleTimes: [1],
            });
            assert.equal(skBaked.length, 1, 'morphBakeSkeleton 1 pose');
            const skMap = new Map(skBaked[0]);
            const v1d = skMap.get('v:v1');
            const hbd = skMap.get('hb:s5');
            assert.ok(v1d && Math.abs(v1d[0] - (-100)) < 1e-8 && Math.abs(v1d[1] - 100) < 1e-8 && Math.abs(v1d[2]) < 1e-8,
                `morphBakeSkeleton v1 delta expected [-100,100,0], got ${JSON.stringify(v1d)}`);
            // Original hb = [0, -33, 8]; rotated +90 deg around Z -> [+33, 0, 8]; delta = [+33, +33, 0]
            assert.ok(hbd && Math.abs(hbd[0] - 33) < 1e-8 && Math.abs(hbd[1] - 33) < 1e-8 && Math.abs(hbd[2]) < 1e-8,
                `morphBakeSkeleton polar hb delta expected [33,33,0], got ${JSON.stringify(hbd)}`);

            assert.ok(browserCore.diagnostics().stats.morphOps > morphStatsBefore, 'browserCore morphOps stat incremented');
            const wasmMs5a = performance.now() - tEval0;
            results.push({ name: 'Phase 5a Unified FrameMorph', wasmMs: wasmMs5a, maxEvalErr, maxInvErr });
            if (process.argv.includes('--verbose')) {
                console.log(`Phase 5a Morph parity: maxEvalErr=${maxEvalErr.toExponential(2)} maxInvErr=${maxInvErr.toExponential(2)} polarHb=[${hbd.map(x => x.toFixed(4)).join(',')}]`);
            }
        }

        const memImg8 = new Uint8Array(8 * 8 * 4).fill(200);
        const memCubeCage = core.splinePrimitive('cube', { 'size x': 20, 'size y': 20, 'size z': 20 }, false).data;
        const memCubeRes = core.resolveCage(memCubeCage);
        const memCubeEdgeMap = new Map(Object.keys(memCubeCage.segments).map((id, i) => [id, i]));
        const memCubeSubdivs = new Uint32Array(memCubeEdgeMap.size).fill(1);
        const memSqIds = Object.keys(memPlanarSq.segments);
        const memProj = { frame: [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1], cx: 0, cy: 0, pixels: 1, ortho: true, near: 0.01, far: 100 };
        const memMorphGolden = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/scenes/morph-r248-reference.json'), 'utf8'));
        const memMorphZero = loader.morphEvaluate(memMorphGolden.model, [0, 0]);
        const memMorphPolyBefore = {
            reference: { vertices: { '0': [0,0,10], '1': [100,0,0], '2': [0,100,0] }, segments: {}, freeHandles: {} },
            morphs: [{ id: 'd1', name: 'D1', min: 0, max: 1, value: 0, interpolation: 'Linear', directDeltas: true, deltas: [['0', [0, 20, 0]]] }],
        };
        const memMorphSkelInput = {
            units: 1000,
            nodes: [{ parent: -1, t: [0,0,0], r: [0,0,0,1], s: [1,1,1] }],
            skin: { joints: [0], inverseBindMatrices: [[1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]] },
            animation: { samplers: [{ interpolation: 'LINEAR', comps: 3, times: [0, 1], values: [0,0,0, 0,0.01,0] }], channels: [{ node: 0, sampler: 0, path: 'translation' }] },
            meshNodeIndex: -1, sourceSkin: null, isSpline: false,
            targetVertexIds: ['0'], targetPositions: [[0,0,0]], targetSegments: [], sampleTimes: [0.5],
        };

        // =====================================================================
        // 30. Phase 5b-1 Unified SVG / 3MF / DXF Decoders (C++23 WASM)
        // =====================================================================
        let memSvgBuf, mem3mfBuf, memDxfBuf;
        {
            const t5b = performance.now();
            const svgDir = path.join(ROOT, 'tests/scenes/svg');
            const svgList = JSON.parse(fs.readFileSync(path.join(svgDir, 'sources.json'), 'utf8'));
            for (const f of svgList) {
                const buf = fs.readFileSync(path.join(svgDir, f.name));
                if (!memSvgBuf) memSvgBuf = buf;
                const wc = await decodeWorkerFile(core,'svg',buf, null, f.name);
                const wl = await decodeWorkerFile(loader,'svg',buf, null, f.name);
                assert(wc.objects.some(o => o.spline?.length), `SVG ${f.name} has splines`);
                assert.deepEqual(wl, wc, `SVG ${f.name} loader vs core`);
            }
            await assert.rejects(() => decodeWorkerFile(core,'svg',Buffer.from('<svg xmlns="http://www.w3.org/2000/svg" transform="rotate(30)"><path d="M0 0L1 1"/></svg>'), null, 'bad.svg'), /root transforms/);

            const mfDir = path.join(ROOT, 'tests/scenes/print-formats');
            const mfSources = JSON.parse(fs.readFileSync(path.join(mfDir, 'sources.json'), 'utf8')).filter(f => f.format === '3mf');
            for (const f of mfSources) {
                const buf = fs.readFileSync(path.join(mfDir, f.name));
                if (!mem3mfBuf) mem3mfBuf = buf;
                const wc = await decodeWorkerFile(core,'3mf',buf);
                const wl = await decodeWorkerFile(loader,'3mf',buf);
                assert(wc.meshes.length > 0 && wc.objects.some(o => o.meshIndex >= 0), `3MF ${f.name} has meshes`);
                assert.equal(wl.meshes.length, wc.meshes.length, `3MF ${f.name} meshCount`);
                assert.deepEqual(plain(wl.materials), plain(wc.materials), `3MF ${f.name} materials`);
                for (let mi = 0; mi < wc.meshes.length; mi++) {
                    assertBitExact(wl.meshes[mi].vertices, wc.meshes[mi].vertices, `3MF ${f.name} mesh[${mi}] verts`);
                    assertBitExact(wl.meshes[mi].indices, wc.meshes[mi].indices, `3MF ${f.name} mesh[${mi}] idx`);
                }
            }
            await assert.rejects(() => decodeWorkerFile(core,'3mf',Buffer.from('PK')), /ZIP/);

            const dxfDir = path.join(ROOT, 'tests/scenes/dxf');
            const dxfSources = JSON.parse(fs.readFileSync(path.join(dxfDir, 'sources.json'), 'utf8'));
            const dxfExtra = ['curves-generated.dxf', 'blocks-generated.dxf', 'meshes-generated.dxf', 'fit-generated.dxf', 'modern-binary-generated.dxf', 'unicode-R2000.dxf', 'unicode-R2013.dxf'];
            for (const f of [...dxfSources, ...dxfExtra.map(name => ({ name, expectedReject: false }))]) {
                const buf = fs.readFileSync(path.join(dxfDir, f.name));
                if (f.expectedReject) {
                    await assert.rejects(() => decodeWorkerFile(core,'dxf',buf), /DXF:/, `DXF ${f.name} must reject`);
                    continue;
                }
                if (!memDxfBuf) memDxfBuf = buf;
                const wc = await decodeWorkerFile(core,'dxf',buf,null,f.name);
                const wl = await decodeWorkerFile(loader,'dxf',buf,null,f.name);
                assert.equal(wc.importReport.name, f.name);
                assert.equal(wc.objects[0].name, f.name.replace(/\.dxf$/i, ''));
                assert(wc.objects.length > 1, `DXF ${f.name} non-empty`);
                assert.deepEqual(plain(wl.importReport), plain(wc.importReport), `DXF ${f.name} report loader vs core`);
                assert.deepEqual(wl.objects, wc.objects, `DXF ${f.name} objects`);
                if (f.name.startsWith('unicode-')) {
                    assert(wc.objects.some(it => it.name === 'Контур_Ω'), `DXF ${f.name} Cyrillic+Omega layer name`);
                }
                if (f.name === 'uncommon.dxf') {
                    assert(wc.importReport.partial && wc.importReport.skipped['3DSOLID'] === 1, 'DXF uncommon.dxf partial report');
                }
            }
            const dt5b = performance.now() - t5b;
            results.push({ name: 'Phase 5b-1 SVG/3MF/DXF (all fixtures)', wasmMs: dt5b });
        }

        // =========================================================================
        // 31. Phase 5b-2: Unified C++23 STEP & glTF/GLB (all fixtures + hygiene)
        // =========================================================================
        let memStepBuf = null, memGltfBuf = null;
        {
            const t5b2 = performance.now();
            // Source hygiene: retired JS STEP & glTF decoders and JS Blob worker fallback are gone from index.html
            for (const sym of [
                'function parseSTEP(',
                'const stepMode = parser === parseSTEP',
                "'KHR_materials_pbrSpecularGlossiness'",
            ]) {
                assert.ok(!HTML.includes(sym), `Retired Phase 5b-2 symbol ${sym} must not remain in index.html`);
            }

            // 1. All STEP fixtures (10+ valid OCCT/CAD + atomic rejects)
            const stepDir = path.join(ROOT, 'tests/scenes/step');
            const stepSources = JSON.parse(fs.readFileSync(path.join(stepDir, 'sources.json'), 'utf8'));
            const stepRef = JSON.parse(fs.readFileSync(path.join(stepDir, 'reference.json'), 'utf8'));
            for (const f of stepSources) {
                const buf = fs.readFileSync(path.join(stepDir, f.name));
                if (f.expected === 'reject') {
                    await assert.rejects(() => decodeWorkerFile(core,'step',buf), /STEP:.*(?:compact|mapped assemblies|transformed assemblies)/, `STEP ${f.name} must reject`);
                    continue;
                }
                if (!memStepBuf) memStepBuf = buf;
                const wc = await decodeWorkerFile(core,'step',buf);
                const wl = await decodeWorkerFile(loader,'step',buf);
                assert.equal(wc.objects.length, wc.meshes.length);
                assert.deepEqual(wl.objects, wc.objects);
                assert(wc.objects.every((o, i) => o.parentIndex === -1 && o.meshIndex === i && o.flags === 3));
                assert.ok(wc.meshes.length > 0, `STEP ${f.name} produces parts`);
                assert.equal(wl.meshes.length, wc.meshes.length, `STEP ${f.name} part count loader vs core`);
                for (let pi = 0; pi < wc.meshes.length; pi++) {
                    assertBitExact(wl.meshes[pi].vertices, wc.meshes[pi].vertices, `STEP ${f.name} part[${pi}] verts`);
                    assertBitExact(wl.meshes[pi].indices, wc.meshes[pi].indices, `STEP ${f.name} part[${pi}] idx`);
                }
                const ref = stepRef.find(r => r.name === f.name);
                if (ref) {
                    const mn = [Infinity, Infinity, Infinity], mx = [-Infinity, -Infinity, -Infinity];
                    for (const p of wc.meshes) {
                        const v = p.vertices;
                        for (let i = 0; i < v.length; i += 3) {
                            for (let k = 0; k < 3; k++) { mn[k] = Math.min(mn[k], v[i + k]); mx[k] = Math.max(mx[k], v[i + k]); }
                        }
                    }
                    for (let k = 0; k < 3; k++) {
                        assert.ok(Math.abs(mn[k] - ref.bounds.min[k]) < 0.04, `STEP ${f.name} min[${k}] ${mn[k]} vs ${ref.bounds.min[k]}`);
                        assert.ok(Math.abs(mx[k] - ref.bounds.max[k]) < 0.04, `STEP ${f.name} max[${k}] ${mx[k]} vs ${ref.bounds.max[k]}`);
                    }
                }
            }
            const washerStp = await decodeWorkerFile(core,'step',fs.readFileSync(path.join(stepDir, 'washer.step')));
            assert.equal(washerStp.meshes.length, 1, 'STEP washer.step 1 part');
            const mixedStp = await decodeWorkerFile(core,'step',fs.readFileSync(path.join(stepDir, 'mixed.step')));
            assert.equal(mixedStp.meshes.length, 2, 'STEP mixed.step 2 parts');
            const bulge = fs.readFileSync(path.join(stepDir, 'interior-bulge.step'));
            // Bicubic 30 mm sheet, four central controls raised by 10 mm.
            const {vertices: bv, indices: bi} = (await decodeWorkerFile(core,'step',bulge)).meshes[0];
            let peak = 0, maxError = 0;
            for (let i = 0; i < bv.length; i += 3) peak = Math.max(peak, bv[i + 1]);
            for (let i = 0; i < bi.length; i += 3) {
                const mean = k => (bv[3*bi[i]+k] + bv[3*bi[i+1]+k] + bv[3*bi[i+2]+k]) / 3;
                const u = mean(0) / 30, v = -mean(2) / 30;
                maxError = Math.max(maxError, Math.abs(mean(1) - 90*u*v*(1-u)*(1-v)));
            }
            assert.ok(peak === 5.625 && bi.length && maxError <= 0.003, 'STEP analytic interior height and chord error');

            // Attach a straight sheet to the same boundary. Each seam edge must
            // have one matching neighbor of opposite orientation.
            const joined = bulge.toString().replace("OPEN_SHELL('',(#17))", "OPEN_SHELL('',(#17,#218))")
                .replace(/ENDSEC;\s*END-ISO/, "#210=CARTESIAN_POINT('',(-15.,0.,0.));#211=CARTESIAN_POINT('',(-15.,30.,0.));" +
                    "#216=POLY_LOOP('',(#23,#25,#211,#210));#217=FACE_OUTER_BOUND('',#216,.T.);" +
                    "#218=FACE('',(#217));ENDSEC;END-ISO");
            const {vertices: sv, indices: si} = (await decodeWorkerFile(core,'step',Buffer.from(joined))).meshes[0];
            const seam = new Map();
            for (let i = 0; i < si.length; i += 3) for (let j = 0; j < 3; ++j) {
                const a = si[i+j], b = si[i+(j+1)%3];
                if (sv[3*a] || sv[3*b]) continue;
                const key = Math.min(a,b) + '/' + Math.max(a,b);
                const count = seam.get(key) || [0, 0];
                ++count[a < b ? 0 : 1];
                seam.set(key, count);
            }
            assert.ok(seam.size && [...seam.values()].every(([a,b]) => a === 1 && b === 1), 'STEP shared seam is closed');

            // 2. glTF / GLB fixtures (DamagedHelmet external resources + material-selects + extensions/instancing/skeleton)
            const helmetDir = path.join(ROOT, 'tests/scenes/DamagedHelmet');
            const helmetJson = fs.readFileSync(path.join(helmetDir, 'DamagedHelmet.gltf'));
            const helmetDoc = JSON.parse(helmetJson.toString('utf8'));
            const helmetUris = new Set([
                ...(helmetDoc.buffers || []).map(b => b.uri).filter(u => u && !u.startsWith('data:')),
                ...(helmetDoc.images || []).map(im => im.uri).filter(u => u && !u.startsWith('data:')),
            ]);
            const helmetExt = [...helmetUris].map(uri => ({ uri, missing: false, bytes: fs.readFileSync(path.join(helmetDir, uri)) }));
            const helmetC = await decodeWorkerGltf(core, helmetJson, helmetExt, { units: 1000 });
            const helmetL = await decodeWorkerGltf(loader, helmetJson, helmetExt, { units: 1000 });
            assert.equal(helmetC.meshes.length, 1, 'DamagedHelmet 1 mesh');
            assert.equal(helmetC.materials.length, 1, 'DamagedHelmet 1 material');
            assert.equal(helmetC.materials[0].emm, 0, 'DamagedHelmet separates emissive map from scalar emm');
            assert.ok(helmetC.materials[0].image !== undefined && helmetC.materials[0].emissionImage !== undefined && helmetC.materials[0].metalRoughImage !== undefined,
                'DamagedHelmet resolves color/emissive/metalRough images');
            assert.equal(helmetC.images.filter(Boolean).length, 5, 'DamagedHelmet loads all 5 external images');
            assertBitExact(helmetL.meshes[0].vertices, helmetC.meshes[0].vertices, 'DamagedHelmet verts loader vs core');
            assertBitExact(helmetL.meshes[0].indices, helmetC.meshes[0].indices, 'DamagedHelmet idx loader vs core');
            assertBitExact(helmetL.meshes[0].uv, helmetC.meshes[0].uv, 'DamagedHelmet uv loader vs core');

            memGltfBuf = fs.readFileSync(path.join(ROOT, 'tests/scenes/material-selects.gltf'));
            const matSel = await decodeWorkerGltf(core, memGltfBuf, null, { units: 1000 });
            assert.ok(matSel.meshes.length === 1 && matSel.materials.length >= 1, 'material-selects.gltf decoded');

            // Synthetic glTF: EXT_mesh_gpu_instancing + KHR_materials_pbrSpecularGlossiness + KHR_texture_transform + JOINTS_0/WEIGHTS_0 + skeleton
            const binParts = new ArrayBuffer(120);
            const dvS = new DataView(binParts);
            // 0..35: 3 VEC3 positions (0,0,0), (1,0,0), (0,1,0)
            [0,0,0, 1,0,0, 0,1,0].forEach((v, i) => dvS.setFloat32(i * 4, v, true));
            // 36..59: 3 VEC2 UVs
            [0,0, 1,0, 0,1].forEach((v, i) => dvS.setFloat32(36 + i * 4, v, true));
            // 60..83: 2 VEC3 instance translations
            [1,0,0, 2,0,0].forEach((v, i) => dvS.setFloat32(60 + i * 4, v, true));
            // 84..95: 3 VEC4 uint8 JOINTS_0
            for (let i = 0; i < 12; i++) dvS.setUint8(84 + i, i % 4 === 0 ? 0 : 0);
            // 96..119: not enough for 3x16=48, use separate skin buffer below
            const skinWeightsBuf = new Float32Array([1,0,0,0, 1,0,0,0, 1,0,0,0]);
            const png1x1 = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==', 'base64');
            const synDoc = {
                asset: { version: '2.0' },
                extensionsUsed: ['EXT_mesh_gpu_instancing', 'KHR_materials_pbrSpecularGlossiness', 'KHR_texture_transform'],
                scene: 0, scenes: [{ nodes: [0] }],
                nodes: [{ name: 'InstRoot', mesh: 0, skin: 0, extensions: { EXT_mesh_gpu_instancing: { attributes: { TRANSLATION: 2 } } } }],
                skins: [{ name: 'Arm', joints: [0] }],
                meshes: [{ primitives: [{ attributes: { POSITION: 0, TEXCOORD_0: 1, JOINTS_0: 3, WEIGHTS_0: 4 }, material: 0 }] }],
                materials: [{ name: 'SG', extensions: { KHR_materials_pbrSpecularGlossiness: { diffuseFactor: [1, 0, 0, 1], glossinessFactor: 0.25, diffuseTexture: { index: 0, extensions: { KHR_texture_transform: { offset: [0.5, 0.25], scale: [2, 2] } } } } } }],
                textures: [{ source: 0 }],
                images: [{ uri: 'data:image/png;base64,' + png1x1.toString('base64') }],
                buffers: [
                    { byteLength: 96, uri: 'data:application/octet-stream;base64,' + Buffer.from(binParts, 0, 96).toString('base64') },
                    { byteLength: 48, uri: 'data:application/octet-stream;base64,' + Buffer.from(skinWeightsBuf.buffer).toString('base64') },
                ],
                bufferViews: [
                    { buffer: 0, byteOffset: 0, byteLength: 36 },
                    { buffer: 0, byteOffset: 36, byteLength: 24 },
                    { buffer: 0, byteOffset: 60, byteLength: 24 },
                    { buffer: 0, byteOffset: 84, byteLength: 12 },
                    { buffer: 1, byteOffset: 0, byteLength: 48 },
                ],
                accessors: [
                    { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
                    { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
                    { bufferView: 2, componentType: 5126, count: 2, type: 'VEC3' },
                    { bufferView: 3, componentType: 5121, count: 3, type: 'VEC4' },
                    { bufferView: 4, componentType: 5126, count: 3, type: 'VEC4' },
                ],
            };
            const synRes = await decodeWorkerGltf(core, Buffer.from(JSON.stringify(synDoc)), null, { units: 1000 });
            assert.equal(synRes.objects.length, 3, 'EXT_mesh_gpu_instancing creates parent + 2 instances');
            assert.equal(synRes.objects[1].matrix[9], 1000, 'Instance 1 tx = 1000 mm');
            assert.equal(synRes.objects[2].matrix[9], 2000, 'Instance 2 tx = 2000 mm');
            assert.ok(Math.abs(synRes.materials[0].rough - 75) < 1e-6 && synRes.materials[0].metal === 0, 'KHR_materials_pbrSpecularGlossiness rough=75 metal=0');
            assert.ok(Math.abs(synRes.meshes[0].uv[0] - 0.5) < 1e-5 && Math.abs(synRes.meshes[0].uv[1] - 0.25) < 1e-5 && Math.abs(synRes.meshes[0].uv[2] - 2.5) < 1e-5, 'KHR_texture_transform applied to UV');
            assert.ok(synRes.meshes[0].skinning && synRes.skeletonData?.skins.length === 1, 'JOINTS_0/WEIGHTS_0 + skeletonData decoded');

            const dt5b2 = performance.now() - t5b2;
            results.push({ name: 'Phase 5b-2 STEP & glTF/GLB (all fixtures)', wasmMs: dt5b2 });
        }

        // =========================================================================
        // 32. Phase 5c: Slang->WGSL Sync + Single-Source Expression, Animation,
        //     Target Orientation & AuthorData Rules
        // =========================================================================
        {
            const t5c = performance.now();
            // Source hygiene: handwritten JS numeric parser removed, 18 Slang WGSL blocks present (13 math/UI + 5 Unite compute)
            assert.equal(HTML.includes('const NUMERIC_FUNCTIONS='), false, 'Superseded JS NUMERIC_FUNCTIONS still present in index.html');
            const slangBlocks = HTML.match(/\/\/ BEGIN GENERATED SLANG WGSL \(/g) || [];
            assert.equal(slangBlocks.length, 18, `Expected 18 generated Slang WGSL blocks in index.html, got ${slangBlocks.length}`);
            for (const [sid, bid] of [
                ['frame-unite-wgsl', 'unite-raster'],
                ['frame-unite-filter', 'unite-filter'],
                ['frame-unite-restore-wgsl', 'unite-restore'],
                ['frame-unite-qef-wgsl', 'unite-qef'],
                ['frame-unite-relax-wgsl', 'unite-relax'],
            ]) {
                assert.ok(extractScript(HTML, sid).includes(`BEGIN GENERATED SLANG WGSL (${bid}`),
                    `${sid} must be generated from native/shaders/shared/${bid.replace('-', '_')}.slang`);
            }

            const browserCore = await loadActualBrowserFrameWasmCore();
            const statsBefore5c = browserCore.diagnostics().stats.pureAnimOps;

            // 1. Finite numeric expression evaluator parity (loader vs browserCore)
            const exprCases = [
                ['2*(3+4)', 14], ['2^3^2', 512], ['-2^2', -4], ['2**-3', 0.125],
                ['=sqrt(81)+abs(-1)', 10], ['min(3,2,1)', 1], ['clamp(7,0,4)', 4],
                ['hypot(3,4)', 5], ['hypot()', 0], ['rad(180)', Math.PI], ['deg(pi)', 180],
                ['12.5 + 3 * (4 - 1,5)', 20], ['=1,5', 1.5], ['+0,125e2', 12.5],
                ['１２３', 123], ['−１２', -12], ['١٢٣', 123], ['۱۲۳', 123], ['−١٢+۳', -9],
                ['1\u00a0+\u00a02', 3], ['1e-310', 1e-310], ['5e-324', Number.MIN_VALUE],
                [' '.repeat(65535) + '＝−٣,٥ｅ＋２', -350], ['1' + '0'.repeat(80000) + 'e-80000', 1],
                ['('.repeat(32768) + '-2^2' + ')'.repeat(32768), -4], ['1^'.repeat(32768) + '1', 1],
                ['abs('.repeat(8192) + '-2' + ')'.repeat(8192), 2], ['-1e-400', -0], ['2^-3^2', 1/512],
            ];
            for (const [src, want] of exprCases) {
                const gl = loader.evalExpression(src);
                const gb = browserCore.evalExpression(src);
                assert.equal(gl, gb, `evalExpression loader vs browserCore (${src.slice(0,40)})`);
                assert.equal(gl, want, `evalExpression(${src.slice(0,40)})`);
            }
            assert.ok(Object.is(loader.evalExpression('−0'), -0), 'evalExpression preserves -0');
            assert.ok(Object.is(browserCore.evalExpression('−0'), -0), 'browserCore evalExpression preserves -0');
            for (const bad of ['', ' ', '1/0', 'sqrt(-1)', 'ln(0)', '1\0+2', '1'.repeat(4097), '1+'.repeat(32768), '('.repeat(32768) + '1']) {
                assert.equal(loader.evalExpression(bad), null, `evalExpression rejects ${bad.slice(0, 24)}`);
                assert.equal(browserCore.evalExpression(bad), null, `browserCore evalExpression rejects ${bad.slice(0, 24)}`);
            }

            // 2. Animation Fritsch-Butland unequal-interval auto-slope, clamping, Bezier time & batch
            const animKeys = [
                { frame: 0, value: 0, mode: 'soft', auto: true },
                { frame: 10, value: 20, mode: 'soft', auto: true },
                { frame: 50, value: 40, mode: 'soft', auto: true },
            ];
            const ctrl0 = controlOf(loader, animKeys, 0);
            const ctrl0b = controlOf(browserCore, animKeys, 0);
            assert.deepEqual(ctrl0, ctrl0b, 'animSegmentControl bit-exact');
            assert.ok(Math.abs(ctrl0[5] - (20 - (10 / 11) * (10 / 3))) < 1e-12, 'segmentControl applies exact Fritsch-Butland handle');
            const fbSlope = (ctrl0[7]-ctrl0[5])/(ctrl0[6]-ctrl0[4]);
            assert.ok(Math.abs(fbSlope - 10/11) < 1e-14, 'unequal interval auto slope');
            const clampedKeys = [
                { frame: 0, value: 0, mode: 'soft', auto: false, tout: 8, hout: 8 },
                { frame: 10, value: 10, mode: 'soft', auto: false, tin: 8, hin: -8 },
            ];
            // Adding subframe times to a large frame origin can lose the
            // handles before the cubic solve. A translated curve has the
            // same samples as the original, including interior extrema.
            const shifted = (core, origin) => Array.from(samplesOf(core, [
                {frame:origin, value:9, mode:'soft', auto:false, tout:0.25, hout:4.5},
                {frame:origin+4, value:-7, mode:'soft', auto:false, tin:0.75, hin:11}
            ], 'number', -Infinity, Infinity, 0, [origin+1,origin+2,origin+3]));
            const localSamples = shifted(loader, 0);
            for (const core of [loader, browserCore])
                assert.deepEqual(shifted(core, 2 ** 52), localSamples, 'relative handle times survive a translated interval');
            const cClamp = controlOf(loader, clampedKeys, 0);
            assert.ok(Math.abs((cClamp[2] - 0) - 5) < 1e-12 && Math.abs((10 - cClamp[4]) - 5) < 1e-12, 'segmentControl clamps overlapping handles proportionally');
            // Linear value handles expose the solved parameter for nonlinear time.
            const inverse = [
                {frame:0,value:0,mode:'soft',auto:false,tout:1,hout:1/3},
                {frame:10,value:1,mode:'soft',auto:false,tin:4,hin:-1/3}
            ];
            for (const host of [loader,browserCore]) {
                const [uMid] = samplesOf(host, inverse, 'number', -Infinity, Infinity, 0, [5]);
                // The unique root of 3u + 12u^2 - 5u^3 = 5 in [0, 1].
                assert.ok(Math.abs(uMid - 0.5966638687527506)<1e-12, 'sampled Bezier time inverse');
            }
            const batchFrames = [0, 3, 5, 10, 22, 35, 50];
            const batchL = samplesOf(loader, animKeys, 'number', -Infinity, Infinity, 0, batchFrames);
            const batchB = samplesOf(browserCore, animKeys, 'number', -Infinity, Infinity, 0, batchFrames);
            assertBitExact(batchL, batchB, 'animSampleBatch bit-exact');
            assert.equal(batchL[0], 0); assert.equal(batchL[3], 20); assert.equal(batchL[6], 40);
            // Overflow-safe 1e308 animation evaluation
            const hugeKeys = [
                { frame: -1e308, value: -1e308, mode: 'soft', auto: true },
                { frame: 0, value: 0, mode: 'soft', auto: true },
                { frame: 1e308, value: 1e308, mode: 'soft', auto: true },
            ];
            const hugeOut = samplesOf(loader, hugeKeys, 'number', -Infinity, Infinity, 0, [-5e307, 0, 5e307]);
            assert.ok(Number.isFinite(hugeOut[0]) && hugeOut[1] === 0 && Number.isFinite(hugeOut[2]), '1e308 animation stays finite');

            // 3. Target shortest-rotation + Camera horizon leveling
            const shearedWorld = new Float64Array([1.5, 0.2, 0, 0,  0, 1.2, 0, 0,  0, 0, 0.8, 0,  10, 20, 30, 1]);
            const localPivot = new Float64Array([1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  5, 0, 0, 1]);
            const goal = [110, 120, 80];
            const aimedL = loader.orientTargetWorldFrame(shearedWorld, localPivot, goal, false);
            const aimedB = browserCore.orientTargetWorldFrame(shearedWorld, localPivot, goal, false);
            assertBitExact(aimedL, aimedB, 'orientTargetWorldFrame bit-exact');
            const camL = loader.orientTargetWorldFrame(
                new Float64Array([1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1]),
                null, [30, 40, 50], true
            );
            assert.ok(Math.abs(camL[9]) < 1e-12, `Camera horizon leveling Z.y=${camL[9]}`);
            const far = new Float64Array([1,0,0,0, 0,1,0,0, 0,0,1,0, 2**54,42.25,35.125,1]);
            const above = [2**54,142.25,35.125];
            const off = new Float64Array(localPivot);
            off[12] = 1;
            for (const api of [loader, browserCore]) {
                const turned = api.orientTargetWorldFrame(far, null, above, false);
                assertBitExact(turned.slice(12,15), far.slice(12,15), 'preserve distant origin');
                const offset = api.orientTargetWorldFrame(far, off, above, false);
                const inv = 1 / Math.hypot(1, 100);
                assert.ok(Math.abs(offset[0] + inv) < 1e-12 && Math.abs(offset[1] - 100 * inv) < 1e-12);
                assert.ok(Math.abs(offset[13] - (42.25 - 100 * inv)) < 1e-12);
                const huge = api.orientTargetWorldFrame(new Float64Array([1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]), null, [1e200, 1e200, 0], false);
                assert.ok(Math.abs(huge[0] - Math.SQRT1_2) < 1e-12 && Math.abs(huge[1] - Math.SQRT1_2) < 1e-12);
                const hugeX = api.orientTargetWorldFrame(new Float64Array([1e200,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]), null, [0, 100, 0], false);
                assert.ok(Math.abs(hugeX[0]) < 1e188 && Math.abs(hugeX[1] - 1e200) < 1e188 && hugeX[2] === 0);
                const tiny = api.orientTargetWorldFrame(new Float64Array([1e-160,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]), null, [0, 0, 100], false);
                assert.ok(Math.abs(tiny[2] - 1e-160) < 1e-172 && Math.abs(tiny[5] - 1) < 1e-12);
                const zeroX = api.orientTargetWorldFrame(new Float64Array([0,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]), null, [0, 0, 100], false);
                assert.ok(Math.abs(zeroX[5] - 1) < 1e-15 && Math.abs(zeroX[10] - 1) < 1e-15);
                // U3h: projectPoint exact Float64 mm, behind-eye, ortho no-clip, and 2^50 mm
                const p36 = projectView(api,[36,12.3456,-3.91],{eye:[0,0,100],yaw:Math.PI});
                assert.deepEqual(p36.point, [36, 12.3456, -3.91]);
                assert.equal(p36.visible, true);
                const pFar = projectView(api,[2**54-2,.25,-.125],{kind:1,zoom:1/400,center:[2**54,0,0],rect:[10,20,1280,720]});
                assert.deepEqual(pFar.point, [2 ** 54 - 2, 0.25, -0.125]);
                assert.equal(pFar.visible, true);
                const pBeh = projectView(api,[0,0,110],{eye:[0,0,100],yaw:Math.PI});
                assert.equal(pBeh.visible, false);
                assert.equal(pBeh.screen, null);
                const X0 = 2 ** 50;
                const pHuge = projectView(api,[X0+100,50,-500],{eye:[X0,0,-1000]});
                assert.equal(pHuge.visible, true);
                const expX = (100 / (500 * Math.tan(Math.PI / 8) * (1280 / 720)) * 0.5 + 0.5) * 1280;
                const expY = (0.5 - 50 / (500 * Math.tan(Math.PI / 8)) * 0.5) * 720;
                assert.ok(Math.hypot(pHuge.screen[0] - expX, pHuge.screen[1] - expY) < 1e-10);
            }

            // 4. AuthorData / FrameFields text validation. The contract matrix exercises CAS via authorData.replace.
            assert.equal(loader.authorValidateText('forbidden', '__proto__'), true);
            assert.equal(loader.authorValidateText('forbidden', 'normalKey'), false);
            assert.equal(loader.authorValidateText('hex32', 'a'.repeat(32)), true);
            assert.equal(loader.authorValidateText('hex32', 'A'.repeat(32)), false);
            assert.equal(loader.authorValidateText('owner', 'scene'), true);
            assert.equal(loader.authorValidateText('owner', '0123456789abcdef0123456789abcdef'), true);
            assert.equal(loader.authorValidateText('field', 'param:size x'), true);
            assert.equal(loader.authorValidateText('field', '__proto__'), false);
            assert.ok(browserCore.diagnostics().stats.pureAnimOps > statsBefore5c, 'pureAnimOps stat incremented');
            const dt5c = performance.now() - t5c;
            results.push({ name: 'Phase 5c Core Anim/Expr/Target/Auth', wasmMs: dt5c });
        }

        // --- Subsystem 33: Clearance 3D/Swept, Belt Pitch-Line Routing & Stock Cut-Layout Audit ---
        const memClearA = [{
            id: 'stripA',
            positions: Float32Array.of(-100,0,-5, 100,0,-5, 100,0,5, -100,0,5),
            indices: Uint32Array.of(0,1,2, 0,2,3),
            worldMatrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]
        }];
        const memClearB = [{
            id: 'stripB',
            positions: Float32Array.of(-5,4.5,-100, 5,4.5,-100, 5,4.5,100, -5,4.5,100),
            indices: Uint32Array.of(0,1,2, 0,2,3),
            worldMatrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]
        }];
        const {measureClearance} = await loadActualBrowserFrameWasmBridge();
        const memGap = () => measureParts(measureClearance, {
            direction: [0, 1, 0], hasSweep: true, travelMin: 0, travelMax: 10, clearanceMargin: 1.0
        }, [{meshes: memClearA}, {meshes: memClearB}], true);
        const memBeltInput = {
            closed: false,
            startAttachment: [60, 0, 90],
            endAttachment: [100, 0, 90],
            rollers: [
                { id: 'GL', center: [0, 0, 100], axis: [0, 1, 0], pitchRadius: 10, side: 'tooth', wrapSign: 1 },
                { id: 'MA', center: [0, 0, 0],   axis: [0, 1, 0], pitchRadius: 10, side: 'tooth', wrapSign: 1 },
                { id: 'BR', center: [400, 0, 0], axis: [0, 1, 0], pitchRadius: 10, side: 'tooth', wrapSign: 1 },
                { id: 'FR', center: [400, 0, 400], axis: [0, 1, 0], pitchRadius: 10, side: 'tooth', wrapSign: 1 },
                { id: 'GR', center: [400, 0, 100], axis: [0, 1, 0], pitchRadius: 10, side: 'tooth', wrapSign: 1 }
            ]
        };
        const mkStockRect = (x0, z0, x1, z1) => ({
            version: 2, next: 5, approximation: { angle: 10 },
            vertices: { v0: [x0, 0, z0], v1: [x1, 0, z0], v2: [x1, 0, z1], v3: [x0, 0, z1] },
            segments: {
                e0: { id: 'e0', a: 'v0', b: 'v1', ha: [0,0,0], hb: [0,0,0], soft: false },
                e1: { id: 'e1', a: 'v1', b: 'v2', ha: [0,0,0], hb: [0,0,0], soft: false },
                e2: { id: 'e2', a: 'v2', b: 'v3', ha: [0,0,0], hb: [0,0,0], soft: false },
                e3: { id: 'e3', a: 'v3', b: 'v0', ha: [0,0,0], hb: [0,0,0], soft: false }
            },
            sequences: [{ id: 'q0', first: 'v0', segments: ['e0', 'e1', 'e2', 'e3'], closed: true }],
            freeHandles: {}
        });
        const stockGuid = tag => {
            let hex = '';
            for (let i = 0; i < tag.length; i++) hex += tag.charCodeAt(i).toString(16).padStart(2, '0');
            return hex.padEnd(32, '0').slice(0, 32);
        };
        const stockRows = suffix => [
            { nativeHash: stockGuid('sh' + suffix), type: 'spline', name: 'Sheet' + suffix, cage: mkStockRect(0, 0, 1000, 1000) },
            { nativeHash: stockGuid('c' + suffix), type: 'spline', parent: stockGuid('sh' + suffix), name: 'Installed', cage: mkStockRect(10, 10, 510, 510) },
            { nativeHash: stockGuid('c' + (suffix + 1)), type: 'spline', parent: stockGuid('sh' + suffix), name: 'Spare', cage: mkStockRect(512, 10, 712, 510) },
            { nativeHash: stockGuid('ext' + suffix), type: 'instance', source: stockGuid('c' + suffix), name: 'Ext' + suffix }
        ];
        const memStockInput = stockRows(1);
        const sessionKinds = core.creationCatalog().sessionKinds;
        const memBeltSession = (args, mode = 'spline') => {
            const h = core.editorSession();
            let step = core.editorSessionExec(h, 0, { name: 'belt.route', args: { ...args, create: { mode } } }, FrameHash.values);
            let cage = null;
            while (step.status === 1) {
                const req = step.requests[0];
                if (req.params?.phase === 'apply' && req.blob) cage = core.decodeSplineShape(req.blob).data;
                step = core.editorSessionExec(h, 1, {
                    execId: step.execId,
                    replies: step.requests.map(({ slot, kind }) => ({
                        slot, kind, ok: true,
                        data: { hash: 'b2'.repeat(16), name: 'Belt', type: mode === 'spline' ? 'spline' : 'spline_patch' }
                    }))
                }, FrameHash.values);
            }
            return { ok: step.ok, pitchLengthMm: step.data?.pitchLengthMm, cage };
        };
        const memStock = (rows = memStockInput, opts = {}) => {
            const h = core.editorSession();
            const byHash = new Map(rows.map(r => [r.nativeHash, r]));
            const entities = rows.map(r => ({
                guid: r.nativeHash,
                parentGuid: r.parent || '',
                kind: sessionKinds.get(r.type),
                sourceGuid: r.source || '',
                name: r.name || ''
            }));
            assert.equal(core.editorSessionHost(h, 10, { sectionMask: 4, flags: 1, entities }, FrameHash.values).ok, true);
            let step = core.editorSessionExec(h, 0, { name: 'stock.audit', args: { cutterAllowance: 3.175, ...opts } }, FrameHash.values);
            while (step.status === 1) {
                step = core.editorSessionExec(h, 1, {
                    execId: step.execId,
                    replies: step.requests.map(({ slot, kind, params }) => ({
                        slot, kind, ok: true,
                        data: {
                            cages: (params?.cageIds || []).map(id => {
                                const c = byHash.get(id)?.cage;
                                return c ? core.encodeSplineShape({ type: 'spline', params: {}, data: c }) : null;
                            }),
                            occurrences: (params?.occurrenceIds || []).map(() => 0)
                        }
                    }))
                }, FrameHash.values);
            }
            if (!step.ok) throw Error(step.message || 'Stock audit failed');
            return step.data;
        };
        {
            const t33 = performance.now();
            const {closest: c, sweep: sw, signedGapMm} = memGap();
            assert.ok(c && !c.intersecting && Math.abs(c.distance - 4.5) < 1e-5);
            assert.equal(signedGapMm, c.distance);
            assert.ok(sw.valid && !sw.clear && sw.firstContact?.hit && Math.abs(sw.firstContact.travel - 3.5) < 1e-2);
            const br1 = memBeltSession(memBeltInput, 'spline');
            const br2 = memBeltSession({ ...memBeltInput, startAttachment: [300, 0, 290], endAttachment: [340, 0, 290], rollers: memBeltInput.rollers.map((r, i) => (i === 0 || i === 4) ? { ...r, center: [r.center[0], 0, 300] } : r) }, 'surface');
            assert.ok(br1.ok && br2.ok && Math.abs(br1.pitchLengthMm - br2.pitchLengthMm) < 1e-6 && br1.cage && br2.cage, 'belt.route 4-corner invariance + cages');
            const batch = memStock();
            assert.ok(batch.ok && batch.summary.sheetCount === 1 && batch.summary.violationCount === 1);
            const [st] = batch.sheets;
            assert.ok(st.ok && Math.abs(st.installedYieldPct - 25) < 0.05 && Math.abs(st.spareYieldPct - 10) < 0.05 && st.clearanceViolations.length === 1, `stock.audit=${JSON.stringify(st)}`);
            assert.equal(st.contours[0].consumed, true);
            assert.deepEqual(st.contours[0].consumerIds, [stockGuid('ext1')]);
            assert.equal(st.contours[1].spare, true);
            assert.equal(batch.spares[0].id, stockGuid('c2'));
            assert.deepEqual(batch.clearanceViolations, [{ sheetId: st.id, sheetName: st.name, ...st.clearanceViolations[0] }]);
            assert.ok(Math.abs(batch.clearanceViolations[0].gapMm - 2) < 1e-5);
            const checked = memStock([...memStockInput, { nativeHash: stockGuid('ignored'), type: 'group', name: 'Ignored' }, ...stockRows(3)],
                { edgeAllowance: 11, checkSheetEdge: true });
            assert.deepEqual(checked.sheets.map(s => s.id), [stockGuid('sh1'), stockGuid('sh3')]);
            assert.equal(checked.summary.totalYieldPct, st.totalYieldPct);
            assert.deepEqual(checked.spares.map(s => s.sheetId), [stockGuid('sh1'), stockGuid('sh3')]);
            assert.deepEqual(checked.clearanceViolations.map(v => v.kind),
                ['contour-edge', 'contour-edge', 'contour-contour', 'contour-edge', 'contour-edge', 'contour-contour']);
            assert.throws(() => memStock(memStockInput, { edgeAllowance: -1 }), /nonnegative/);
            const dt33 = performance.now() - t33;
            results.push({ name: 'Clearance / Belt / Stock Kernels', wasmMs: dt33 });
        }
        const surface = surfaceHarness(core, box.positions, box.indices, [1,0,0, 0,1,0, 0,0,1]);
        const runAllOnce = async () => {
            core.buildChildPairBLAS(box.positions, [packed], [box.indices], [0], [box.indices.length]);
            core.buildTLAS(Float32Array.of(0, 1), Float32Array.of(0, 1), Float32Array.of(0, 1), Float32Array.of(1, 2), Float32Array.of(1, 2), Float32Array.of(1, 2), 2);
            core.decodeRGBE(rgbe);
            core.packEnvF16Cdf(hdr.data, 64, 32);
            core.polygonKernel({ op: 'soft', vertices: box.positions, indices: box.indices, seeds: [0], radius: 15 });
            core.polygonKernel({ op: 'delete', mode: 'polygon', vertices: box.positions, indices: box.indices, removeFaces: [0] });
            surface.sample(0, 64, 7);
            core.compileFastPatchTopology(memFpData, memFpResolved, {mode:'organic', subdiv:3});
            core.uvUnwrapMesh(box.positions, box.indices, 'atlas', 'y', 0.01, 1, null);
            await decodeWorkerFile(core,'ply', plyBuf);
            await decodeWorkerFile(core,'vtk', vtkBuf);
            await decodeWorkerFile(core,'obj', objBuf);
            core.polygonKernel({ op: 'availability', vertices: box.positions, indices: box.indices });
            core.polygonKernel({ op: 'closeHole', vertices: box.positions, indices: box.indices.slice(0, 30), edge: '1:2' });
            core.makePlant(refs.jsPlants.settings({ ...refs.jsPlants.fields, type: 'fern' }), true);
            core.plantBarkPixels();
            const cpPlan = core.createClonerPath(
                [{ closed: false, points: [[0,0,0],[50,0,0],[50,50,0]] }, { closed: true, points: [[0,0,0],[20,0,0],[20,20,0],[0,20,0]] }],
                Float64Array.of(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1), 10, -2, true
            );
            try {
                const next = core.clonerPlacements({ type: 'object', align: 'tangent', seed: 1 }, { length: cpPlan.length, pathHandle: cpPlan.handle }, 0, 1);
                for (let k = 0; k < cpPlan.length; k++) next();
            } finally { cpPlan.dispose(); }
            splineKnots(core, memCp, 1);
            splineKnots(core, [[0,0,0],[1,0,0],[0,0,0],[1,0,0]], 10);
            core.packPatchControls(memOrg);
            core.compileFastPatchTopology(memFpData, memFpResolved, { mode: 'cad', cacheParameters: true });
            core.fastPatchHardEdges(memFpData, memFpResolved.fills, memFpCold.edgeMap, memFpCold.edgeSubdivs, memFpCold.edgeVertOffset, memFpCold.edgeEndpoints, null);
            core.fastPatchSubdivKey(memFpData, memFpResolved.fills, false);
            core.splinePrimitive('gear', { teeth: 20, module: 2, 'bore diameter': 8 }, false);
            core.splinePrimitive('pulley', { profile: 'GT2', teeth: 20, 'bore diameter': 5 }, false);
            core.splinePrimitive('text', { text: 'Frame\n42', height: 24 }, false);
            core.hardwareAutoName('bolt', { type: 'DIN 912', size: 'M6', length: 20 });
            core.affineTransform(memAffIn, memAffMat, true, memAffOut, 0);
            core.resolveCage(memFpData);
            core.translatedRingCells(memRingData);
            {
                const memEx = core.generateSplineCage('extrude', [memPlanarSq], { offset: 10 }, null, true);
                assert.ok(memEx && memEx.profileToken > 0, 'memory stability Extrude plan');
                core.reusePlanarExtrusion(memEx.profileToken, { offset: -5 });
                core.generateSplineCage('extrude', [memPlanarSq], { offset: 20, 'start fillet': 1, 'start fillet type': 'round' }, null, false);
                core.generateSplineCage('lathe', [memPlanarSq], { angle: 180 }, null, false);
                core.generateSplineCage('sweep', [memPlanarSq, memFpData], { movement: 'tangent' }, null, false);
            }
            {
                const shiftedBox = Float32Array.from(box.positions, (v, i) => v + (i % 3 === 0 ? 4 : 0));
                await loader.booleanRun(1, { positions: box.positions, indices: box.indices }, { positions: shiftedBox, indices: box.indices });
                loader.booleanPlanar([[[0,0],[10,0],[10,10],[0,10]]], [[[5,0],[15,0],[15,10],[5,10]]], 1, null);
                const uk = loader.uniteKernel();
                const us = uk.begin_surface();
                uk.end_surface(us);
                const uv = uk.begin_volume(8, 8, 8);
                uk.volume_ingest_hermite(uv, 0, 0, 0);
                uk.end_volume(uv);
            }
            {
                core.normalMapSettings('custom.png', memImg8, 8, 8);
                core.splineLineCut(memPlanarSq, { projection: memProj, line: [[0, -20], [0, 20]] });
                core.splineBevel({ data: memPlanarSq, curve: true, size: 2, round: true, vertices: [Object.keys(memPlanarSq.vertices)[0]] });
                core.splineBevel({ data: memCubeCage, curve: false, size: 2, round: true });
                const ocP = core.splineOutlinePrepare(memPlanarSq, memSqIds);
                core.splineOutlineApply(ocP, { distance: -2 });
                core.splineOutlineFree(ocP);
                core.surfaceRecognize(box.positions, box.indices, {});
            }
            {
                core.classifySurfaceKinds(memCubeCage, memCubeRes.fills);
                core.buildSplineSurface(memCubeCage, { angle: 10 });
                core.sourceAccuracyFastPatch(memCubeCage, memCubeRes, memCubeEdgeMap, memCubeSubdivs, 'cad', null, null, null);
                core.splineDeleteElements(memPlanarSq, { vertices: [Object.keys(memPlanarSq.vertices)[0]], segments: [] });
                core.splineWeldVertices(memPlanarSq, Object.keys(memPlanarSq.vertices)[0], Object.keys(memPlanarSq.vertices)[1]);
                core.splineSoftRows(memPlanarSq, Object.keys(memPlanarSq.vertices));
                core.splineSetSegmentsAsSequence(memPlanarSq, Object.keys(memPlanarSq.segments));
                core.splineValidate(memPlanarSq);
                core.polygonKernel({ op: 'extrudeFaces', vertices: box.positions, indices: box.indices, faces: [0, 1], offset: [0, 0, 2] });
                core.polygonKernel({ op: 'extrudeEdges', vertices: box.positions, indices: box.indices, edges: ['0:1'], offset: [0, 2, 0] });
                core.polygonKernel({ op: 'duplicateFaces', vertices: box.positions, indices: box.indices, faces: [0], offset: [0, 0, 2] });
                core.polygonKernel({ op: 'autoWeld', vertices: new Float32Array([0,0,0, 10,0,0, 10,0,0, 10,10,0]), indices: new Uint32Array([0,1,3, 2,3,1]), vertex: 2, tolerance: 0.1, movedAliases: [2] });
                core.polygonKernel({ op: 'connect', parts: [{ vertices: box.positions, indices: box.indices, matrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1] }] });
                core.polygonKernel({ op: 'creaseNormals', vertices: box.positions, indices: box.indices, angle: 44 });
            }
            {
                loader.morphEvaluate(memMorphGolden.model, [0.4, 0.6]);
                loader.morphInverse(memMorphGolden.model, memMorphGolden.targets, { tolerance: 1e-6 });
                loader.morphCapture(memMorphGolden.model.reference, memMorphZero, 1);
                loader.morphAdapt(memMorphGolden.model, memMorphGolden.model.reference);
                loader.morphAdaptPolygon(memMorphPolyBefore, ['0', '1', '2'], new Float32Array([0,0,10, 100,0,0, 0,100,0, 50,0,5]), new Uint32Array([0,3,2, 3,1,2]));
                loader.morphPoseTracks(memMorphGolden.model.reference, memMorphGolden.model.morphs[0]);
                loader.morphBakeSkeleton(memMorphSkelInput);
                await decodeWorkerFile(core,'svg',memSvgBuf, null, 'mem.svg');
                await decodeWorkerFile(core,'3mf',mem3mfBuf);
                await decodeWorkerFile(core,'dxf',memDxfBuf);
                await decodeWorkerFile(core,'step',memStepBuf);
                await decodeWorkerGltf(core, memGltfBuf, null, { units: 1000 });
                core.evalExpression('=sqrt(81)+2^3^2-１２');
                samplesOf(core, [
                    { frame: 0, value: 0, mode: 'soft', auto: true },
                    { frame: 10, value: 20, mode: 'soft', auto: true },
                    { frame: 50, value: 40, mode: 'soft', auto: true },
                ], 'number', -Infinity, Infinity, 0, [0, 5, 10, 25, 50]);
                core.orientTargetWorldFrame(memAffMat, null, [100, 50, -25], true);
                core.authorValidateText('owner', 'scene');
                memGap();
                memBeltSession(memBeltInput, 'spline');
                memStock();
            }
        };
        for (let i = 0; i < 5; i++) await runAllOnce();
        const surfaceBefore = surface.bytes;
        const memBefore = core.diagnostics().memoryBytes;
        const loaderMemBefore = loader.memory.buffer.byteLength;
        for (let i = 0; i < 50; i++) await runAllOnce();
        assert.equal(surface.bytes, surfaceBefore, "Worker memory grew on repeated samples");
        assert.equal(surface.areaBuilds, 1);
        const memAfter = core.diagnostics().memoryBytes;
        const loaderMemAfter = loader.memory.buffer.byteLength;
        assert.equal(memAfter, memBefore, `WASM linear memory grew: ${memBefore} -> ${memAfter}`);
        assert.equal(loaderMemAfter, loaderMemBefore, `WASM loader linear memory grew: ${loaderMemBefore} -> ${loaderMemAfter}`);
        if (process.argv.includes('--verbose')) console.log(`Memory stability (50x all 9 kernels): ${(memAfter / (1024 * 1024)).toFixed(1)} MiB (0 bytes growth)`);
    }

    if (process.argv.includes('--verbose')) {
        console.log('\n=== Web CPU-JS -> C++23 WASM Parity & Speedup Summary ===');
        for (const r of results) {
            if (r.jsMs === undefined) {
                console.log(`${r.name.padEnd(36)} | WASM ${r.wasmMs.toFixed(2)} ms`);
                continue;
            }
            const sp = r.jsMs / r.wasmMs;
            console.log(`${r.name.padEnd(36)} | JS: ${r.jsMs.toFixed(2).padStart(7)} ms | WASM: ${r.wasmMs.toFixed(2).padStart(7)} ms | ${sp.toFixed(2)}x`);
        }
        console.log('\nDiagnostics stats:', JSON.stringify(core.diagnostics().stats));
    }
    return { pass: true, checks: results.length, subsystems: results.length, results };
}

const _t0 = performance.now();
main().then(
    report => printSuiteResult('wasm-web-accel', report, performance.now() - _t0),
    err => printSuiteResult('wasm-web-accel', { pass: false, error: err?.stack || String(err) }, performance.now() - _t0),
);
