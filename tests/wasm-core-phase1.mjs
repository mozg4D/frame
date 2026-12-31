// CPU verification of the embedded WASM and the production Boolean worker.
import {embeddedCore} from '../tools/embedded-core.mjs';
import {validatedBooleanVolume} from './wasm-browser-core.mjs';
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

async function measureBoolean(core, op, a, b) {
    const started = performance.now();
    const mesh = await core.booleanRun(op, a, b);
    const ms = performance.now() - started;
    assert(mesh.report.trusted && mesh.report.watertight);
    return {volume:validatedBooleanVolume(mesh), triangles:mesh.indices.length/3, heap:mesh.wasmHeapBytes, ms};
}

export async function runSuiteForProfile(profileName) {
    console.log(`\n==================== Profile: ${profileName} ====================`);
    const shipped = profileName === 'shipped';
    const ioBytes = shipped ? embeddedCore(fs.readFileSync(path.join(ROOT, 'index.html'), 'utf8')) :
        fs.readFileSync(path.join(ROOT, 'native/out', profileName, 'frame_core_io_wasm.wasm'));
    const tCompile = performance.now();
    const core = await loadFrameWasm(ioBytes);
    const loadMs = performance.now() - tCompile;
    assert.equal(core.abiVersion(), 1);
    console.log(`Core load and instantiation took ${loadMs.toFixed(1)}ms`);

    // 1. Boolean CSG (Union / Subtract / Intersect)
    const boxA = makeBoxMesh(1, 1, 1, 0, 0, 0);
    const boxB = makeBoxMesh(1, 1, 1, 0.5, 0, 0);
    const bSub = await measureBoolean(core, WasmBooleanOp.SUBTRACT, boxA, boxB);
    const bUni = await measureBoolean(core, WasmBooleanOp.UNION, boxA, boxB);
    const bInt = await measureBoolean(core, WasmBooleanOp.INTERSECT, boxA, boxB);
    assert(Math.abs(bSub.volume - 0.5) < 1e-3, `Subtract vol=${bSub.volume}`);
    assert(Math.abs(bUni.volume - 1.5) < 1e-3, `Union vol=${bUni.volume}`);
    assert(Math.abs(bInt.volume - 0.5) < 1e-3, `Intersect vol=${bInt.volume}`);

    // Dense sphere-sphere CSG benchmark (2 x ~1280 tris)
    const sphA = makeSphereMesh(1.0, 20, 32);
    const sphB = makeSphereMesh(0.85, 20, 32);
    const sphBool = await measureBoolean(core, WasmBooleanOp.SUBTRACT,
        { ...sphA, matrix: makeIdentityMat4() },
        { ...sphB, matrix: makeTranslateMat4(0.6, 0.1, 0.0) }
    );
    console.log(`Boolean: box Sub/Uni/Int vols=[${bSub.volume.toFixed(3)}, ${bUni.volume.toFixed(3)}, ${bInt.volume.toFixed(3)}] | sphere(${sphA.indices.length/3}+${sphB.indices.length/3} tris)->${sphBool.triangles} tris in ${sphBool.ms.toFixed(2)}ms`);

    // 2. Memory Leak Stability Check (50 iterations)
    const memBefore = sphBool.heap;
    let memAfter;
    for (let k = 0; k < 50; ++k) {
        const r = await measureBoolean(core, WasmBooleanOp.SUBTRACT, boxA, boxB);
        memAfter = r.heap;
        assert.equal(memAfter, memBefore, 'The Boolean worker heap grew on a repeated operation');
    }
    console.log(`Memory stability (50x Boolean): ${(memAfter / (1024 * 1024)).toFixed(1)} MiB (0 bytes growth)`);

    const ioBrKB   = +(zlib.brotliCompressSync(ioBytes, { params: { [zlib.constants.BROTLI_PARAM_QUALITY]: 11 } }).length / 1024).toFixed(1);

    return {
        profile: profileName,
        artifactKind: shipped ? 'embedded-WASM' : 'local-build',
        // A prebuilt artifact is not evidence that current C++ sources were rebuilt.
        nativeSourceRebuilt: false,
        ioSHA256: createHash('sha256').update(ioBytes).digest('hex'),
        ioRawKB: +(ioBytes.length / 1024).toFixed(1),
        ioBrKB,
        loadMs,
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
