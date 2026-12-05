// Phase 1 standalone WASM core verification & benchmark suite (zero edits to index.html / native/build).
// Runs in Node.js (V8 WebAssembly engine — identical JIT/SIMD128 tier to Chrome PWA).
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { loadFrameWasm, WasmFormat, WasmBooleanOp, WasmUvKind } from '../native/wasm/frame_wasm_loader.mjs';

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
        const y = Math.cos(phi) * radius;
        const sr = Math.sin(phi) * radius;
        for (let s = 0; s <= segs; ++s) {
            const u = s / segs;
            const theta = u * Math.PI * 2;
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

// Build a minimal valid SPL1 v4 blob for a 100mm Cube solid (type 13) or curved 6-cell SplinePatch!
function encodeSpl1HeaderOnly(shapeType, params = []) {
    const parts = [];
    const pushU8 = (v) => parts.push(Uint8Array.of(v & 0xff));
    const pushU16 = (v) => { const b = new Uint8Array(2); new DataView(b.buffer).setUint16(0, v, true); parts.push(b); };
    const pushU32 = (v) => { const b = new Uint8Array(4); new DataView(b.buffer).setUint32(0, v, true); parts.push(b); };
    const pushF64 = (v) => { const b = new Uint8Array(8); new DataView(b.buffer).setFloat64(0, v, true); parts.push(b); };
    const te = new TextEncoder();
    const pushStr = (s) => { const b = te.encode(s); pushU16(b.length); parts.push(b); };

    pushU32(0x31504C53); // "SLP1"
    pushU8(shapeType);
    pushU16(params.length);
    for (const [k, v] of params) {
        pushStr(k);
        if (typeof v === 'number') { pushU8(0); pushF64(v); }
        else if (typeof v === 'boolean') { pushU8(2); pushU8(v ? 1 : 0); }
        else { pushU8(1); pushStr(String(v)); }
    }
    pushU8(0); // hasData = false

    const total = parts.reduce((a, p) => a + p.length, 0);
    const out = new Uint8Array(total);
    let off = 0;
    for (const p of parts) { out.set(p, off); off += p.length; }
    return out;
}

// Extract the first SPL1 blob embedded in a HASH file (scans for magic "SLP1" inside decoded records via WASM or raw hash)
function extractWebFrameHashCodec() {
    const html = fs.readFileSync(path.join(ROOT, 'index.html'), 'utf8');
    const a = html.indexOf('function createFrameHashCodec(){');
    const b = html.indexOf('const FrameHash=createFrameHashCodec();', a);
    assert(a > 0 && b > a, 'Could not locate createFrameHashCodec in index.html');
    const fn = new Function(html.slice(a, b) + '\nreturn createFrameHashCodec();');
    return fn();
}

function extractWebRetopoKernel() {
    const html = fs.readFileSync(path.join(ROOT, 'index.html'), 'utf8');
    const m = html.match(/<script id="frame-retopo-kernel" type="text\/plain">([\s\S]*?)<\/script>/);
    assert(m, 'Could not locate frame-retopo-kernel in index.html');
    const fn = new Function(m[1] + '\nreturn FrameRetopoKernel;');
    return fn();
}

function triangleKeySet(positions, indices) {
    const set = new Set();
    const q = (v) => Math.round(v * 1e4);
    for (let t = 0; t < indices.length; t += 3) {
        const pts = [0, 1, 2].map((k) => {
            const vi = indices[t + k] * 3;
            return `${q(positions[vi])},${q(positions[vi + 1])},${q(positions[vi + 2])}`;
        }).sort();
        set.add(pts.join('|'));
    }
    return set;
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
    assert.equal(geom.hasIo, shipped);
    assert.equal(coreIo.hasIo, true);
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

    // 2. Unite (Rectilinear exact cavity + smooth SDF Dual Contouring)
    const outer = makeBoxMesh(0.03, 0.03, 0.03, 0, 0, 0); // 30mm cube -> 27,000 mm^3
    const inner = makeBoxMesh(0.01, 0.01, 0.01, 0.01, 0.01, 0.01); // 10mm cavity -> 1,000 mm^3
    const uniteCavity = measureMs(() => geom.unite([outer, inner], { resolution: 32, smoothing: 0, fast: true }));
    assertMeshValid(uniteCavity.res, 'Unite Cavity');
    const cavityMm3 = uniteCavity.res.signedVolume * 1e9;
    assert(Math.abs(cavityMm3 - 26000) < 1.0, `Expected 26000 mm^3 cavity, got ${cavityMm3}`);

    const uniteSmooth = measureMs(() => geom.unite([
        { ...sphA, matrix: makeIdentityMat4() },
        { ...sphB, matrix: makeTranslateMat4(0.9, 0, 0) },
    ], { resolution: 48, smoothing: 0.15, fast: false }));
    assertMeshValid(uniteSmooth.res, 'Unite Smooth QEF');
    console.log(`Unite: exact cavity=${cavityMm3.toFixed(1)}mm^3 (${uniteCavity.res.triCount} tris, ${uniteCavity.ms.toFixed(2)}ms) | smooth48 QEF=${uniteSmooth.res.triCount} tris in ${uniteSmooth.ms.toFixed(2)}ms`);

    // 3. Retopology, Remesh, Subdivide, Taubin, PlaneSlice
    const sub2 = measureMs(() => geom.subdivide(sphA, { levels: 1, smoothLoop: true }));
    assertMeshValid(sub2.res, 'Subdivide Loop');
    assert.equal(sub2.res.triCount, (sphA.indices.length / 3) * 4);

    const qem = measureMs(() => geom.retopoQem(sub2.res, { targetRatio: 0.25, curvatureWeight: 2.0 }));
    assertMeshValid(qem.res, 'Retopo QEM 25%');
    assert(qem.res.triCount < sub2.res.triCount * 0.4, `QEM did not simplify: ${qem.res.triCount}`);

    // Selected-faces Retopo check (verifies unselected triangles are strictly preserved — BUG-C012 guard!)
    const selRetopo = geom.retopoQem(sphA, { selectedFaces: [0, 1, 2, 3], targetRatio: 0.5 });
    assertMeshValid(selRetopo, 'SelectedFaces Retopo');
    const origKeys = triangleKeySet(sphA.positions, sphA.indices);
    const outKeys  = triangleKeySet(selRetopo.positions, selRetopo.indices);
    let preservedUnselected = 0;
    const expectedUnselected = sphA.indices.length / 3 - 4;
    const q = (v) => Math.round(v * 1e4);
    for (let t = 4; t < sphA.indices.length / 3; ++t) {
        const pts = [0, 1, 2].map((k) => {
            const vi = sphA.indices[t * 3 + k] * 3;
            return `${q(sphA.positions[vi])},${q(sphA.positions[vi + 1])},${q(sphA.positions[vi + 2])}`;
        }).sort();
        if (outKeys.has(pts.join('|'))) ++preservedUnselected;
    }
    assert.equal(preservedUnselected, expectedUnselected, `SelectedFaces Retopo mutated unselected faces: ${preservedUnselected}/${expectedUnselected}`);
    assert(origKeys.size > 0);

    const iso = measureMs(() => geom.isotropicRemesh(sphA, { targetEdgeLength: 0.25, iterations: 2 }));
    assertMeshValid(iso.res, 'Isotropic Remesh');

    const taubin = measureMs(() => geom.taubinSmooth(sphA, { iterations: 3 }));
    assertMeshValid(taubin.res, 'Taubin Smooth');

    const sliced = measureMs(() => geom.planeSlice(boxA, [0.5, 0.5, 0.5], [1, 0, 0], { discardNegativeHalf: true, capCut: true }));
    assertMeshValid(sliced.res, 'Plane Slice');
    assert(Math.abs(sliced.res.signedVolume - 0.5) < 1e-3, `Sliced box vol=${sliced.res.signedVolume}`);
    console.log(`Retopo/Tools: Subdiv(${sub2.res.triCount} tris, ${sub2.ms.toFixed(2)}ms) -> QEM(${qem.res.triCount} tris, ${qem.ms.toFixed(2)}ms) | Iso(${iso.res.triCount} tris, ${iso.ms.toFixed(2)}ms) | Slice vol=${sliced.res.signedVolume.toFixed(3)}`);

    // 4. Parametric Solids (SPL1) + UV Unwrap + Procedural Plants
    const boltSpl1 = encodeSpl1HeaderOnly(20, [['type', 'DIN 933'], ['size', 'M8'], ['length', 25]]);
    const bolt = measureMs(() => geom.generateParamSolid(boltSpl1, 0.001));
    assertMeshValid(bolt.res, 'Parametric Bolt M8x25');

    const uvSmart = measureMs(() => geom.projectUv(bolt.res, { kind: WasmUvKind.SMART_UNWRAP }));
    assertMeshValid(uvSmart.res, 'UV Smart Unwrap');
    assert(uvSmart.res.uvs && uvSmart.res.hasAuthoredUv, 'UV Smart Unwrap missing UVs');

    const oak = measureMs(() => geom.generatePlant({ preset: 2, seed: 29, dayOfYear: 172, growth: 100, density: 88 }));
    assertMeshValid(oak.res, 'Procedural Oak');
    const barkPng = geom.generatePlantTexturePng(2, false, 172);
    const leafPng = geom.generatePlantTexturePng(2, true, 172);
    assert.equal(barkPng[0], 0x89); assert.equal(barkPng[1], 0x50); assert.equal(barkPng[2], 0x4E); assert.equal(barkPng[3], 0x47);
    assert.equal(leafPng[0], 0x89); assert.equal(leafPng[1], 0x50);
    console.log(`Param/UV/Plant: Bolt M8(${bolt.res.triCount} tris, ${bolt.ms.toFixed(2)}ms) | SmartUV(${uvSmart.ms.toFixed(2)}ms) | Oak(${oak.res.triCount} tris, ${oak.ms.toFixed(2)}ms) | PNGs=${barkPng.length}B/${leafPng.length}B`);

    // 5. SplinePatch CPU Eval + GPU RMF-Ribbon Plan on real 2,304-cell fixture (unique-patches.hash)
    const webHash = extractWebFrameHashCodec();
    const uniqueHashBytes = fs.readFileSync(path.join(ROOT, 'tests/scenes/unique-patches.hash'));
    const uReader = webHash.reader(new Blob([uniqueHashBytes]));
    const uIdx = await uReader.index();
    let spl1Blob = null;
    for (const [, rec] of uIdx) {
        if (rec.type === 0) {
            const val = await uReader.read(rec);
            if (val instanceof Uint8Array && val.length > 8) {
                const magic = new DataView(val.buffer, val.byteOffset, val.byteLength).getUint32(0, true);
                if (magic === 0x31504C53 && (val[4] === 0 || val[4] === 8)) { // Spline / SplinePatch cage with data
                    spl1Blob = val;
                    break;
                }
            }
        }
    }
    assert(spl1Blob, 'Could not find SPL1 cage in unique-patches.hash');
    const rmfCad = measureMs(() => geom.buildRmfRibbonPlan(spl1Blob, { mode: 'cad', subdiv: 6 }));
    assert(rmfCad.res.cellCount === 2304, `Expected 2304 cells, got ${rmfCad.res.cellCount}`);
    assert(rmfCad.res.triCount > 100000, `Expected >100k tris in RMF plan, got ${rmfCad.res.triCount}`);
    const rmfOrg = measureMs(() => geom.buildRmfRibbonPlan(spl1Blob, { mode: 'organic', subdiv: 4 }));
    assert(rmfOrg.res.cellCount === 2304 && rmfOrg.res.mode === 'organic');

    const spEval = measureMs(() => geom.evalSplinePatch(spl1Blob, { mode: 'cad', subdiv: 4 }));
    assertMeshValid(spEval.res, 'SplinePatch 2304-cell CPU eval');
    console.log(`SplinePatch 2,304 cells: RMF-Plan CAD=${rmfCad.res.triCount} tris in ${rmfCad.ms.toFixed(2)}ms | Organic=${rmfOrg.res.triCount} tris in ${rmfOrg.ms.toFixed(2)}ms | CPU Eval=${spEval.res.triCount} tris in ${spEval.ms.toFixed(2)}ms`);

    // 6. Full Scene & 11-Format I/O Verification on real fixtures
    const carBytes = fs.readFileSync(path.join(ROOT, 'models/car.hash'));
    const carFlat = measureMs(() => coreIo.importFlatScene(WasmFormat.HASH, carBytes, 0.001));
    assert(carFlat.res.meshCount >= 1 && carFlat.res.materialCount >= 9, `Car import unexpected: ${JSON.stringify(carFlat.res, (k,v)=>ArrayBuffer.isView(v)?`[${v.length}]`:v)}`);
    const carTotalTris = carFlat.res.meshes.reduce((s, m) => s + m.triCount, 0);
    console.log(`HASH Flat Import (models/car.hash, ${(carBytes.length/1024).toFixed(1)}KB): ${carFlat.res.entityCount} entities, ${carFlat.res.meshCount} meshes (${carTotalTris} tris), ${carFlat.res.materialCount} mats, ${carFlat.res.importedFaceMasks} masks in ${carFlat.ms.toFixed(2)}ms`);

    const humanBytes = fs.readFileSync(path.join(ROOT, 'models/human-female-1-standing.hash'));
    const humanFlat = measureMs(() => coreIo.importFlatScene(WasmFormat.HASH, humanBytes, 0.001));
    assert(humanFlat.res.meshCount >= 1);

    const zooBytes = fs.readFileSync(path.join(ROOT, 'tests/scenes/spline-surface-zoo.hash'));
    const zooFlat = measureMs(() => coreIo.importFlatScene(WasmFormat.HASH, zooBytes, 0.001));
    assert(zooFlat.res.meshCount >= 1 && zooFlat.res.assetCount >= 1);
    console.log(`HASH Fixtures: human=${humanFlat.res.meshes.reduce((s,m)=>s+m.triCount,0)} tris (${humanFlat.ms.toFixed(2)}ms) | spline-surface-zoo=${zooFlat.res.meshCount} meshes, ${zooFlat.res.assetCount} assets (${zooFlat.ms.toFixed(2)}ms)`);

    // 11-format round-trips using car.hash (and cube HASH for STEP/DXF/SVG speed)
    const cubeHashBytes = fs.readFileSync(path.join(ROOT, 'tests/scenes/october26-cube.hash'));
    const formatsToRoundTrip = [
        ['STL',  WasmFormat.STL],
        ['OBJ',  WasmFormat.OBJ],
        ['GLB',  WasmFormat.GLB],
        ['STEP', WasmFormat.STEP],
        ['3MF',  WasmFormat.THREEMF],
        ['PLY',  WasmFormat.PLY],
        ['VTK',  WasmFormat.VTK],
        ['DXF',  WasmFormat.DXF],
    ];
    const rtSummary = [];
    for (const [label, fmt] of formatsToRoundTrip) {
        const exp = measureMs(() => coreIo.convertFormat(WasmFormat.HASH, cubeHashBytes, fmt, 0.001));
        assert(exp.res.length > 32, `${label} export too small: ${exp.res.length}`);
        if (fmt === WasmFormat.GLB) assert.equal(Buffer.from(exp.res.slice(0, 4)).toString('ascii'), 'glTF');
        if (fmt === WasmFormat.STEP) assert(Buffer.from(exp.res.slice(0, 64)).toString('ascii').includes('ISO-10303-21'));
        if (fmt === WasmFormat.THREEMF) assert(exp.res[0] === 0x50 && exp.res[1] === 0x4B);
        const imp = measureMs(() => coreIo.importFlatScene(fmt, exp.res, 0.001));
        assert(imp.res.entityCount >= 1, `${label} re-import failed`);
        rtSummary.push(`${label}(${exp.res.length}B, ${(exp.ms + imp.ms).toFixed(1)}ms)`);
    }
    // SVG case-insensitive physical units (BUG-P032 check!)
    const svgText = '<svg xmlns="http://www.w3.org/2000/svg" width="25.4MM" height="12.7MM" viewBox="0 0 25.4 12.7"><path d="M 0 0 L 25.4 0 L 25.4 12.7 Z"/></svg>';
    const svgHash = coreIo.convertFormat(WasmFormat.SVG, Buffer.from(svgText, 'utf8'), WasmFormat.HASH, 0.001);
    assert(svgHash.length > 64, 'SVG uppercase MM unit import failed');
    // Share URL round-trip
    const shareUrl = coreIo.hashToShareUrl(cubeHashBytes);
    assert(shareUrl.includes('#scene=v1.'), `Unexpected share URL: ${shareUrl.slice(0, 60)}`);
    const shareBack = coreIo.shareUrlToHash(shareUrl);
    assert(shareBack.length > 64);
    // Validate that Web's own FrameHash accepts WASM-exported HASH!
    const sReader = webHash.reader(new Blob([shareBack]));
    const sIdx = await sReader.index();
    assert(sIdx.size > 0, 'Web FrameHash failed to index WASM-produced HASH');
    assert.equal((await sReader.read(sIdx.get(webHash.K.version)))[0], 1);
    console.log(`11-Format Roundtrips: ${rtSummary.join(', ')} + SVG(uppercase MM) + ShareURL -> Web FrameHash OK`);

    // 7. Memory Leak Stability Check (50 iterations)
    const memBefore = geom.memory.buffer.byteLength;
    for (let k = 0; k < 50; ++k) {
        const r = geom.boolean(boxA, boxB, WasmBooleanOp.SUBTRACT);
        assert(r.triCount > 0);
    }
    const memAfter = geom.memory.buffer.byteLength;
    assert.equal(memAfter, memBefore, `WASM linear memory grew during 50 repeated ops: ${memBefore} -> ${memAfter}`);
    console.log(`Memory stability (50x Boolean): ${(memAfter / (1024 * 1024)).toFixed(1)} MiB (0 bytes growth)`);

    // 8. Head-to-Head Benchmarks: WASM vs Web JS (HASH decode + Retopology on identical 4,864-tri sphere)
    const wasmCarMs = [];
    for (let k = 0; k < 5; ++k) {
        const { ms } = measureMs(() => coreIo.importFlatScene(WasmFormat.HASH, carBytes, 0.001));
        wasmCarMs.push(ms);
    }
    const jsCarMs = [];
    for (let k = 0; k < 5; ++k) {
        const t0 = performance.now();
        const r = webHash.reader(new Blob([carBytes]));
        const idx = await r.index();
        for (const [, rec] of idx) await r.read(rec);
        jsCarMs.push(performance.now() - t0);
    }
    const webRetopo = extractWebRetopoKernel();
    const jsRetopo = measureMs(() => webRetopo({
        vertices: sub2.res.positions.slice(),
        indices: sub2.res.indices.slice(),
        selectedFaces: null,
        prediction: null,
        uv: null,
        options: { angle: 15, deviation: 0.02, smooth: 0, creaseAngle: 44, world: null, worldInv: null, iterations: 4 },
    }));
    const med = (a) => [...a].sort((x, y) => x - y)[Math.floor(a.length / 2)];
    console.log(`Benchmark HASH (car.hash): WASM full import+normals=${med(wasmCarMs).toFixed(2)}ms vs Web JS decode-only=${med(jsCarMs).toFixed(2)}ms (${(med(jsCarMs)/med(wasmCarMs)).toFixed(1)}x faster)`);
    console.log(`Benchmark Retopo (4864 tris): WASM QEM=${qem.ms.toFixed(2)}ms (${qem.res.triCount} tris) vs Web JS Retopo=${jsRetopo.ms.toFixed(2)}ms (${jsRetopo.res.indices.length/3} tris)`);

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
        unite48Ms: +uniteSmooth.ms.toFixed(1),
        qemMs: +qem.ms.toFixed(1),
        jsRetopoMs: +jsRetopo.ms.toFixed(1),
        rmfCad2304Ms: +rmfCad.ms.toFixed(1),
        carWasmMs: +med(wasmCarMs).toFixed(2),
        carJsMs: +med(jsCarMs).toFixed(2),
    };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
    const arg = process.argv.find(value => value.startsWith('--profiles='));
    const profiles = arg ? arg.slice('--profiles='.length).split(',') : ['shipped'];
    const allowed = ['shipped', 'wasm-speed', 'wasm-balanced', 'wasm-size'];
    assert(profiles.length && profiles.every(profile => allowed.includes(profile)), 'Use --profiles=shipped,wasm-speed,wasm-balanced,wasm-size');
    const results = [];
    for (const profile of profiles) {
        try { results.push({pass: true, ...await runSuiteForProfile(profile)}); }
        catch (error) { results.push({profile, pass: false, error: error.stack || error.message}); }
    }
    const report = {pass: results.every(result => result.pass), scope: 'C++ WASM and JS CPU only', results};
    fs.mkdirSync(path.join(ROOT, 'tests/results'), {recursive: true});
    fs.writeFileSync(path.join(ROOT, 'tests/results/wasm-core-phase1.json'), JSON.stringify(report, null, 2));
    console.log(JSON.stringify(report, null, 2));
    process.exitCode = report.pass ? 0 : 1;
}
