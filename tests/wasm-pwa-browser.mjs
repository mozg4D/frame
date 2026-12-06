// Browser WebGPU E2E regression & telemetry gate for Phase 2 unified C++23 WASM core in PWA.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { launch, ready } from '../tools/browser.mjs';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const headless = process.env.FRAME_HEADLESS !== '0';

const session = await launch({ headless });
const { page } = session;
const errors = [];
page.on('pageerror', (e) => errors.push(e.stack || e.message));

try {
    await ready(page);

    // 1. Verify WASM core compiled, instantiated, attached to FrameHash, and reported in diagnostics.frame
    const frameDiag = await page.evaluate(() => window.frameAI.call('diagnostics.frame', { frames: 1 }));
    const wasm = frameDiag.wasm;
    assert.ok(wasm, 'diagnostics.frame missing wasm telemetry');
    assert.equal(wasm.ready, true, 'FrameWasmCore not ready at startup: ' + JSON.stringify(wasm));
    assert.equal(wasm.abiVersion, 1);
    assert.equal(wasm.profile, 'speed-O3-simd128');
    assert.equal(wasm.error, null);
    assert.ok(wasm.memoryBytes >= 16 * 1024 * 1024, 'Unexpected WASM memory size');
    console.log('PASS Startup WASM ready:', { compileMs: wasm.compileMs, memoryMiB: +(wasm.memoryBytes / 1048576).toFixed(1) });

    // 2. Verify canonical tool registration stayed intact (telemetry exposed via diagnostics.frame.wasm)
    const toolNames = await page.evaluate(() => window.frameAI.listTools().map((t) => t.name));
    assert.ok(toolNames.length >= 120 && toolNames.includes('diagnostics.frame'), `Unexpected tool registration: ${toolNames.length}`);
    console.log('PASS Canonical frameAI tool count preserved:', toolNames.length);

    // 3. Open real HASH fixtures (car.hash + unique-patches.hash) and verify WASM HASH decoder ran
    const carB64 = (await fs.readFile(path.join(ROOT, 'models/car.hash'))).toString('base64');
    await page.evaluate(async (b64) => {
        await window.frameAI.call('scene.open', { name: 'car.hash', base64: b64 });
    }, carB64);
    const afterCar = await page.evaluate(() => window.frameWasm.diagnostics());
    assert.ok(afterCar.stats.hashBlocksDecoded > 0, 'Expected WASM HASH block decode on models/car.hash: ' + JSON.stringify(afterCar.stats));

    // Export HASH back via scene.export and verify WASM HASH encoder ran + round-trip opens cleanly
    const exported = await page.evaluate(() => window.frameAI.call('scene.export', { includeData: true }));
    assert.ok(exported.base64 && exported.base64.length > 1000, 'scene.export returned empty HASH');
    const afterExport = await page.evaluate(() => window.frameWasm.diagnostics());
    assert.ok(afterExport.stats.hashBlocksEncoded > 0, 'Expected WASM HASH block encode on scene.export: ' + JSON.stringify(afterExport.stats));
    await page.evaluate(async (b64) => {
        await window.frameAI.call('scene.open', { name: 'car-roundtrip.hash', base64: b64 });
    }, exported.base64);
    const carInspect = await page.evaluate(() => window.frameAI.call('scene.inspect'));
    assert.ok(carInspect.objects.length >= 1 && carInspect.materials.length >= 9, 'Car roundtrip lost scene structure');
    console.log('PASS HASH Open/Export/Reopen via WASM:', afterExport.stats);

    // 4. Open 2,304-cell SplinePatch fixture (exercises parallel HASH workers + WASM FastPatch wire pack!)
    const uniqueB64 = (await fs.readFile(path.join(ROOT, 'tests/scenes/unique-patches.hash'))).toString('base64');
    await page.evaluate(async (b64) => {
        await window.frameAI.call('scene.open', { name: 'unique-patches.hash', base64: b64 });
    }, uniqueB64);
    const uniqueInspect = await page.evaluate(() => window.frameAI.call('scene.inspect'));
    assert.ok(uniqueInspect.objects.length >= 1, 'unique-patches.hash failed to open');
    const afterUnique = await page.evaluate(() => window.frameWasm.diagnostics());
    assert.ok(afterUnique.stats.fastPatchPacks > 0, 'Expected WASM FastPatch wire pack on unique-patches.hash: ' + JSON.stringify(afterUnique.stats));
    console.log('PASS unique-patches.hash opened cleanly (fastPatchPacks=' + afterUnique.stats.fastPatchPacks + ')');

    // 5. Exercise in-browser C++23 WASM geometry & format conversion directly on window.frameWasm
    const wasmOps = await page.evaluate(() => {
        const box = (ox) => ({
            positions: new Float32Array([
                ox,0,0, ox+1,0,0, ox+1,1,0, ox,1,0,
                ox,0,1, ox+1,0,1, ox+1,1,1, ox,1,1,
            ]),
            indices: new Uint32Array([
                0,2,1, 0,3,2, 4,5,6, 4,6,7, 0,1,5, 0,5,4,
                3,6,2, 3,7,6, 0,4,7, 0,7,3, 1,2,6, 1,6,5,
            ]),
        });
        const diff = window.frameWasm.boolean(box(0), box(0.5), 1, 44);
        const sub = window.frameWasm.subdivide(box(0), 2, false, 44);
        const qem = window.frameWasm.retopoQem(sub, { targetRatio: 0.25 });
        const uv = window.frameWasm.projectUv(box(0), 0);
        const slice = window.frameWasm.planeSlice(box(0), [0.5, 0.5, 0.5], [1, 0, 0], true, true, 44);
        return {
            diffVol: diff.signedVolume,
            diffTris: diff.triCount,
            subTris: sub.triCount,
            qemTris: qem.triCount,
            uvHasAuthored: uv.hasAuthoredUv && !!uv.uvs,
            sliceVol: slice.signedVolume,
            diag: window.frameWasm.diagnostics(),
        };
    });
    assert.ok(Math.abs(wasmOps.diffVol - 0.5) < 1e-3, 'Browser WASM Boolean volume wrong: ' + wasmOps.diffVol);
    assert.equal(wasmOps.subTris, 12 * 16);
    assert.ok(wasmOps.qemTris < wasmOps.subTris, 'Browser WASM QEM did not simplify');
    assert.equal(wasmOps.uvHasAuthored, true);
    assert.ok(Math.abs(wasmOps.sliceVol - 0.5) < 1e-3);
    assert.ok(wasmOps.diag.stats.geometryOps >= 5);
    console.log('PASS Browser WASM geometry ops:', { diffVol: +wasmOps.diffVol.toFixed(3), qemTris: wasmOps.qemTris, sliceVol: +wasmOps.sliceVol.toFixed(3) });

    // 6. Verify BUG-P032 fix: case-insensitive SVG physical length units (25.4MM, 101.6Q, 96pX)
    const svgCases = ['25.4MM', '101.6Q', '101.6q', '96pX'];
    for (const wUnit of svgCases) {
        const svg = `<svg xmlns="http://www.w3.org/2000/svg" width="${wUnit}" height="12.7MM" viewBox="0 0 25.4 12.7"><path d="M 0 0 L 25.4 0 L 25.4 12.7 Z"/></svg>`;
        const b64 = Buffer.from(svg, 'utf8').toString('base64');
        const opened = await page.evaluate(async (data) => {
            await window.frameAI.call('scene.open', { name: 'gauge.svg', base64: data });
            return window.frameAI.call('scene.inspect');
        }, b64);
        assert.ok(opened.objects.some((o) => o.type === 'spline'), `SVG unit ${wUnit} failed to import`);
    }
    console.log('PASS SVG case-insensitive physical units (BUG-P032):', svgCases.join(', '));

    // 7. Exercise live WASM worker mesh parsers (OBJ + PLY) and mesh UV unwrap/inspect in Chrome
    const objB64 = (await fs.readFile(path.join(ROOT, 'tests/scenes/obj-import/box.obj'))).toString('base64');
    const plyB64 = (await fs.readFile(path.join(ROOT, 'tests/scenes/ply/tet.ply'))).toString('base64');
    const liveAccel = await page.evaluate(async ({ objData, plyData }) => {
        await window.frameAI.call('scene.open', { name: 'box.obj', base64: objData });
        const scObj = await window.frameAI.call('scene.inspect');
        const meshId = scObj.objects.find((o) => o.type === 'mesh')?.id;
        await window.frameAI.call('uv.unwrap', { id: meshId, method: 'atlas' });
        const uvInfo = await window.frameAI.call('uv.inspect', { id: meshId });
        await window.frameAI.call('scene.open', { name: 'tet.ply', base64: plyData });
        const scPly = await window.frameAI.call('scene.inspect');
        return { meshId, uvInfo, plyObjects: scPly.objects.length, stats: window.frameWasm.diagnostics().stats };
    }, { objData: objB64, plyData: plyB64 });
    assert.ok(liveAccel.uvInfo.uvArea > 0 && liveAccel.uvInfo.islandCount > 0, 'WASM UV unwrap/inspect failed');
    assert.ok(liveAccel.plyObjects >= 1, 'WASM PLY worker import failed');
    assert.ok(liveAccel.stats.meshParses >= 2, 'Expected meshParses >= 2: ' + JSON.stringify(liveAccel.stats));
    assert.ok(liveAccel.stats.uvOps >= 2, 'Expected uvOps >= 2: ' + JSON.stringify(liveAccel.stats));
    console.log('PASS Live browser WASM workers (OBJ/PLY parse + UV + FastPatch):', {
        fastPatchPacks: liveAccel.stats.fastPatchPacks,
        meshParses: liveAccel.stats.meshParses,
        uvOps: liveAccel.stats.uvOps,
    });

    assert.equal(errors.length, 0, 'Page errors: ' + errors.join('; '));
    console.log('ALL PHASE 2+3 BROWSER WASM TESTS PASSED.');
} finally {
    await session.close();
}
