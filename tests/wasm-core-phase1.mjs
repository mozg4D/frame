// Phase 1 standalone WASM core verification & benchmark suite (zero edits to index.html / native/build).
// Runs in Node.js (V8 WebAssembly engine — identical JIT/SIMD128 tier to Chrome PWA).
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { loadFrameWasm, WasmBooleanOp } from '../native/wasm/frame_wasm_loader.mjs';
import { printSuiteResult } from './test-policy.mjs';
const _verbose = process.argv.includes('--verbose') || process.argv.includes('--json');
const log = (...args) => { if (_verbose) console.log(...args); };

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

function makeBoxMesh(sx, sy, sz, ox = 0, oy = 0, oz = 0) {
    const x0 = ox, x1 = ox + sx, y0 = oy, y1 = oy + sy, z0 = oz, z1 = oz + sz;
    const positions = new Float32Array([
        x0, y0, z0,  x1, y0, z0,  x1, y1, z0,  x0, y1, z0,
        x0, y0, z1,  x1, y0, z1,  x1, y1, z1,  x0, y1, z1,
    ]);
    // Outward CCW triangles
    const indices = new Uint32Array([
        0, 2, 1,  0, 3, 2, // -Z
        4, 5, 6,  4, 6, 7, // +Z
        0, 1, 5,  0, 5, 4, // -Y
        3, 6, 2,  3, 7, 6, // +Y
        0, 4, 7,  0, 7, 3, // -X
        1, 2, 6,  1, 6, 5, // +X
    ]);
    return { positions, indices };
}

function makeIdentityMat4() {
    return new Float64Array([
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    ]);
}

function makeTranslateMat4(tx, ty, tz) {
    const m = makeIdentityMat4();
    m[12] = tx; m[13] = ty; m[14] = tz;
    return m;
}

function makeSphereMesh(radius, rings = 20, segs = 32) {
    const pos = [];
    const idx = [];
    for (let r = 0; r <= rings; ++r) {
        const v = r / rings;
        const phi = v * Math.PI;
        const y = (r === 0) ? radius : (r === rings ? -radius : Math.cos(phi) * radius);
        const sr = (r === 0 || r === rings) ? 0 : Math.sin(phi) * radius;
        for (let s = 0; s <= segs; ++s) {
            const u = s / segs;
            const theta = (s === segs) ? 0 : u * Math.PI * 2;
            pos.push(Math.cos(theta) * sr, y, Math.sin(theta) * sr);
        }
    }
    const stride = segs + 1;
    for (let r = 0; r < rings; ++r) {
        for (let s = 0; s < segs; ++s) {
            const a = r * stride + s;
            const b = a + 1;
            const c = a + stride;
            const d = c + 1;
            if (r > 0) idx.push(a, b, d);
            if (r < rings - 1) idx.push(a, d, c);
        }
    }
    return { positions: new Float32Array(pos), indices: new Uint32Array(idx) };
}

function assertMeshValid(m, label) {
    assert(m.vertexCount > 0 && m.triCount > 0, `${label}: empty mesh`);
    assert.equal(m.positions.length, m.vertexCount * 3, `${label}: pos length`);
    assert.equal(m.normals.length, m.vertexCount * 3, `${label}: norm length`);
    assert.equal(m.indices.length, m.triCount * 3, `${label}: idx length`);
    for (let i = 0; i < m.positions.length; ++i) {
        assert(Number.isFinite(m.positions[i]), `${label}: non-finite pos[${i}]`);
    }
    for (let i = 0; i < m.indices.length; ++i) {
        assert(m.indices[i] < m.vertexCount, `${label}: out-of-range idx[${i}]=${m.indices[i]}`);
    }
}

function measureMs(fn) {
    const t0 = performance.now();
    const res = fn();
    return { res, ms: performance.now() - t0 };
}

export async function runSuiteForProfile(profileName) {
    console.log(`\n==================== Profile: ${profileName} ====================`);
    const shipped = profileName === 'shipped';
    const geomPath = shipped ? path.join(ROOT, 'wasm/frame-core.wasm') : path.join(ROOT, 'native/out', profileName, 'frame_geometry_wasm.wasm');
    const ioPath   = shipped ? geomPath : path.join(ROOT, 'native/out', profileName, 'frame_core_io_wasm.wasm');
    const geomBytes = fs.readFileSync(geomPath);
    const ioBytes   = fs.readFileSync(ioPath);

    const tCompile0 = performance.now();
    const geom = await loadFrameWasm(geomBytes);
    const geomLoadMs = performance.now() - tCompile0;

    const tCompile1 = performance.now();
    const coreIo = await loadFrameWasm(ioBytes);
    const ioLoadMs = performance.now() - tCompile1;

    assert.equal(geom.abiVersion(), 1);
    assert.equal(coreIo.abiVersion(), 1);
    console.log(`Load+instantiate: geometry=${geomLoadMs.toFixed(1)}ms, core_io=${ioLoadMs.toFixed(1)}ms`);

    // 1. Boolean CSG (Union / Subtract / Intersect)
    const boxA = makeBoxMesh(1, 1, 1, 0, 0, 0);
    const boxB = makeBoxMesh(1, 1, 1, 0.5, 0, 0);
    const bSub = measureMs(() => geom.boolean(boxA, boxB, WasmBooleanOp.SUBTRACT));
    const bUni = measureMs(() => geom.boolean(boxA, boxB, WasmBooleanOp.UNION));
    const bInt = measureMs(() => geom.boolean(boxA, boxB, WasmBooleanOp.INTERSECT));
    assertMeshValid(bSub.res, 'Boolean Subtract');
    assertMeshValid(bUni.res, 'Boolean Union');
    assertMeshValid(bInt.res, 'Boolean Intersect');
    assert(Math.abs(bSub.res.signedVolume - 0.5) < 1e-3, `Subtract vol=${bSub.res.signedVolume}`);
    assert(Math.abs(bUni.res.signedVolume - 1.5) < 1e-3, `Union vol=${bUni.res.signedVolume}`);
    assert(Math.abs(bInt.res.signedVolume - 0.5) < 1e-3, `Intersect vol=${bInt.res.signedVolume}`);

    // Dense sphere-sphere CSG benchmark (2 x ~1280 tris)
    const sphA = makeSphereMesh(1.0, 20, 32);
    const sphB = makeSphereMesh(0.85, 20, 32);
    const sphBool = measureMs(() => geom.boolean(
        { ...sphA, matrix: makeIdentityMat4() },
        { ...sphB, matrix: makeTranslateMat4(0.6, 0.1, 0.0) },
        WasmBooleanOp.SUBTRACT
    ));
    assertMeshValid(sphBool.res, 'Sphere CSG Subtract');
    console.log(`Boolean: box Sub/Uni/Int vols=[${bSub.res.signedVolume.toFixed(3)}, ${bUni.res.signedVolume.toFixed(3)}, ${bInt.res.signedVolume.toFixed(3)}] | sphere(${sphA.indices.length/3}+${sphB.indices.length/3} tris)->${sphBool.res.triCount} tris in ${sphBool.ms.toFixed(2)}ms`);

    // 2. Memory Leak Stability Check (50 iterations)
    const memBefore = geom.memory.buffer.byteLength;
    for (let k = 0; k < 50; ++k) {
        const r = geom.boolean(boxA, boxB, WasmBooleanOp.SUBTRACT);
        assert(r.triCount > 0);
    }
    const memAfter = geom.memory.buffer.byteLength;
    assert.equal(memAfter, memBefore, `WASM linear memory grew during 50 repeated ops: ${memBefore} -> ${memAfter}`);
    console.log(`Memory stability (50x Boolean): ${(memAfter / (1024 * 1024)).toFixed(1)} MiB (0 bytes growth)`);

    const geomBrKB = +(zlib.brotliCompressSync(geomBytes, { params: { [zlib.constants.BROTLI_PARAM_QUALITY]: 11 } }).length / 1024).toFixed(1);
    const ioBrKB   = +(zlib.brotliCompressSync(ioBytes, { params: { [zlib.constants.BROTLI_PARAM_QUALITY]: 11 } }).length / 1024).toFixed(1);

    return {
        profile: profileName,
        artifactKind: shipped ? 'committed-WASM-artifact' : 'local-build',
        // A prebuilt artifact is not evidence that current C++ sources were rebuilt.
        nativeSourceRebuilt: false,
        geometrySHA256: createHash('sha256').update(geomBytes).digest('hex'),
        ioSHA256: createHash('sha256').update(ioBytes).digest('hex'),
        geomRawKB: +(geomBytes.length / 1024).toFixed(1),
        geomBrKB,
        ioRawKB: +(ioBytes.length / 1024).toFixed(1),
        ioBrKB,
        sphBoolMs: +sphBool.ms.toFixed(1),
    };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
    const started = performance.now();
    const arg = process.argv.find(value => value.startsWith('--profiles='));
    const profiles = arg ? arg.slice('--profiles='.length).split(',') : ['shipped'];
    const allowed = ['shipped', 'wasm-speed', 'wasm-balanced', 'wasm-size'];
    assert(profiles.length && profiles.every(profile => allowed.includes(profile)), 'Use --profiles=shipped,wasm-speed,wasm-balanced,wasm-size');
    const results = [];
    const origLog = console.log;
    if (!_verbose) console.log = () => {};
    for (const profile of profiles) {
        try { results.push({pass: true, ...await runSuiteForProfile(profile)}); }
        catch (error) { results.push({profile, pass: false, error: error.stack || error.message}); }
    }
    console.log = origLog;
    const report = {pass: results.every(result => result.pass), scope: 'C++ WASM and JS CPU only', checks: results.length * 6, results};
    fs.mkdirSync(path.join(ROOT, 'tests/results'), {recursive: true});
    fs.writeFileSync(path.join(ROOT, 'tests/results/wasm-core-phase1.json'), JSON.stringify(report, null, 2));
    printSuiteResult('wasm-core-phase1', report, performance.now() - started);
}
