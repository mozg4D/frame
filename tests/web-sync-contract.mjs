// Cross-engine Web <-> Native sync contract tests (SYNC-001 .. SYNC-005).
// Verifies Web Floating Origin Sector math (Modeling Viewport + FramePathTracer),
// Slang shared PBR/Curvature parity, and bidirectional binary HASH + SplinePatch interop.
import assert from 'node:assert/strict';
import {existsSync, statSync} from 'node:fs';
import {mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {execFileSync} from 'node:child_process';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {fileURLToPath} from 'node:url';
import vm from 'node:vm';
import {createHash} from 'node:crypto';
import {H} from './hash-codec-fixture.mjs';
import {extractBetween,hasCode} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {syncUiIcons} from '../tools/sync-ui-icons.mjs';
import {syncSlangWgsl} from '../tools/sync-slang-wgsl.mjs';

const root = fileURLToPath(new URL('../', import.meta.url));
const f32 = Math.fround;

export async function webSyncContractChecks(options = {}) {
  const FrameWasmCore = await loadActualBrowserFrameWasmCore();
  const html = await readFile(join(root, 'index.html'), 'utf8');
  const checks = [];
  const check = async (name, fn) => {
    try {
      const detail = await fn();
      // Missing prerequisites are not successful interop evidence.
      const blocked = detail?.skipped || detail?.blocked;
      checks.push({name, pass: !blocked, status: blocked ? 'blocked' : 'passed', ...(detail ? {detail} : {})});
    } catch (error) {
      checks.push({name, pass: false, status: 'failed', error: error.stack || error.message});
    }
  };

  // ---------------------------------------------------------------------------
  // 1. SYNC-002 & SYNC-005: Modeling Viewport Floating Origin Sector (128 m)
  // ---------------------------------------------------------------------------
  await check('Modeling Viewport Floating Origin Sector rebases at 128m with sub-0.015mm precision at 10km', () => {
    assert.ok(hasCode(html, 'const FLOATING_ORIGIN_REBASE_RADIUS=128000.0;'));
    assert.ok(hasCode(html, 'fn objectCenterOffset(p:vec3f,f:ObjectFrame,center:vec3f)->vec3f'));
    assert.ok(hasCode(html, "if (globalThis.frameDatasetDiagnostics) frameReportDataset(canvas, 'floatingOrigin',"));
    assert.ok(hasCode(html, 'element.dataset[name]=JSON.stringify(value)'));
    assert.ok(hasCode(html, 'floatingOrigin:{origin:scene?.center'));

    // Build an isolated VM harness executing the actual index.html functions
    const fmSrc = extractBetween(html, 'const FM=(()=>{', 'const CAMERA_RELATIVE_WGSL=');
    const poseSrc = extractBetween(html, 'const POSE_WGSL=', 'let preserveSelectionTags=');
    const writePoseSrc = extractBetween(html, 'function writePoseUniform(', 'function localMeshBox(') +
      extractBetween(html, 'const authoredPerspectives=new Map();', 'function validNativeCamera(') +
      extractBetween(html, 'function restoreCamera(v){', 'function defaultCamera(i){');
    const rotSrc = extractBetween(html, 'function rotatePoint(', 'function projectOrbitPoint(');
    const invSrc = extractBetween(html, 'function inverseView(', 'function matrixForDrag(');
    const camFrameSrc = extractBetween(html, 'function cameraFrame(', 'function cameraRay(');
    const camUniSrc = extractBetween(html, 'function cameraUniform(', 'function orthoGridData(');

    let writes = 0;
    const uniform = new Uint32Array(32), spans = [];
    const ctx = {
      FrameWasmCore,
      packedSurfaceIsoColor: mesh => mesh.splineGenerated ? 0xff344999 : 0xff221166,
      scene: {
        center: [0, 0, 0],
        scale: 2 / Math.hypot(100, 100, 100),
        meshes: []
      },
      renderer: null,
      navigationScene: null,
      renderClipCache: new Map(),
      sceneFrameDirty: false,
      drag: null, touchNavigation: null, editDrag: null, gizmoSession: null, boxDrag: null, coreNumeric: null,
      viewIndex: 0,
      viewStates: [null, null, null, null],
      frameViewKind: i => (i >= 4 ? 0 : i),
      yaw: -0.6, pitch: 0.35, zoom: 1, panX: 0.05, panY: -0.02, cameraRoll: 0.12,
      orbitPivot: [0, 0, 0],
      orbitOffset: [0, 0, 0],
      orbitDepth: 3.2,
      canvas: {clientWidth: 1280},
      elementMode: 'object',
      shadingMode: 'solid-isoparms',
      elementIds: {object: 0},
      shadingInfo: () => FrameWasmCore.viewShading(4),
      clippingPlanes: () => [0.001, 100],
      perspectiveFov: 45,
      captureCamera: () => [ctx.yaw, ctx.pitch, ctx.zoom, ctx.panX, ctx.panY, ...ctx.orbitPivot, ...ctx.orbitOffset, ctx.orbitDepth],
      retireOrderedReplicas: () => {},
      retireNavigationAtlas: () => {},
      clearTransformBackgrounds: () => {},
    };
    vm.createContext(ctx);
    vm.runInContext(
      fmSrc + '\n' + poseSrc + '\n' + writePoseSrc + '\n' + rotSrc + '\n' + invSrc + '\n' + camFrameSrc + '\n' + camUniSrc + '\n' +
      'this.__readRebases = () => floatingOriginRebases; this.__FM = FM;',
      ctx
    );

    const mesh = {
      objectFrame: {},
      gpu: {device: {queue: {writeBuffer: (_, offset, data, first = 0, length = data.length - first) => {
        writes++;
        spans.push([offset, length]);
        uniform.set(new Uint32Array(data.buffer, data.byteOffset + first * 4, length), offset / 4);
      }}}},
      splineGenerated: false,
      splineHighlightActive: false
    };
    const farWorld = ctx.__FM.translation([10000000.1234, 250000.5678, -9999999.8766]);
    ctx.writePoseUniform(mesh, farWorld);
    const world = mesh.frameWorld, inverse = mesh.frameInverse;
    const before = uniform.slice();
    ctx.scene.meshes.push(mesh);

    // 1. Within 128m radius -> 0 rebases!
    assert.equal(ctx.syncFloatingOriginSector(), false);
    assert.equal(ctx.__readRebases(), 0);

    // 2. Move camera to 10 km (1 meter away from farWorld object)
    const targetCam = [10000000.0, 250000.0, -9999000.0]; // ~1 m (1000 mm) away from object at 10 km
    const s = ctx.scene.scale;
    const eyeNorm = ctx.rotatePoint(targetCam.map((v, k) => (v - ctx.scene.center[k]) * s));
    ctx.orbitOffset = [-ctx.panX - eyeNorm[0], -ctx.panY - eyeNorm[1], 3.2 - eyeNorm[2]];
    // Also populate viewStates[1] (Top ortho) to verify multi-view rebase invariance
    ctx.viewStates[1] = [0, Math.PI / 2, 0.75, 0.1, -0.2, 0, 0, 0, 0, 0, 0, 3.2];

    const camBefore = ctx.cameraFrame();
    const topCenterBefore = ctx.rotatePoint(ctx.scene.center, ctx.viewStates[1][0], ctx.viewStates[1][1], 1);
    const topUBefore = topCenterBefore[0] - (ctx.viewStates[1][3] + ctx.viewStates[1][8]) / s;
    const topVBefore = topCenterBefore[1] - (ctx.viewStates[1][4] + ctx.viewStates[1][9]) / s;

    // Trigger Floating Origin Sector rebase!
    const didRebase = ctx.syncFloatingOriginSector();
    assert.equal(didRebase, true, 'Camera at 10km must trigger sector rebase');
    assert.equal(ctx.__readRebases(), 1);

    // Second call at same position (or orbiting 50 m within sector) -> 0 additional rebases!
    assert.equal(ctx.syncFloatingOriginSector(), false);
    assert.equal(ctx.__readRebases(), 1);

    assert.equal(mesh.frameWorld, world, 'Camera origin must not replace the authored frame');
    assert.equal(mesh.frameInverse, inverse, 'Rebase does not change the inverse or mapping');
    assert.deepEqual(spans, [[0, 32], [48, 3]]);
    assert.deepEqual([...uniform], [...mesh.frameWords]);
    assert.deepEqual(uniform.slice(0, 12), before.slice(0, 12));
    assert.deepEqual(uniform.slice(15), before.slice(15));

    // Verify exact camera world pose invariance across rebase!
    const camAfter = ctx.cameraFrame();
    for (let k = 0; k < 3; k++) {
      assert.ok(Math.abs(camAfter.position[k] - camBefore.position[k]) < 1e-6,
        `Camera world position drifted on axis ${k}: ${camAfter.position[k]} vs ${camBefore.position[k]}`);
    }
    // Verify Top orthographic view anchor invariance across rebase!
    const topCenterAfter = ctx.rotatePoint(ctx.scene.center, ctx.viewStates[1][0], ctx.viewStates[1][1], 1);
    const topUAfter = topCenterAfter[0] - (ctx.viewStates[1][3] + ctx.viewStates[1][8]) / s;
    const topVAfter = topCenterAfter[1] - (ctx.viewStates[1][4] + ctx.viewStates[1][9]) / s;
    assert.ok(Math.abs(topUAfter - topUBefore) < 1e-6 && Math.abs(topVAfter - topVBefore) < 1e-6,
      'Orthographic view center must be invariant across Floating Origin rebase');

    // Verify ObjectFrame Float32 precision at 10 km is < 0.015 mm!
    assert.equal(mesh.frameWords[28] & 3, 3, 'Posed + origin-relative bit (2u) must be set');
    const expectedRel = [
      farWorld[12] - ctx.scene.center[0],
      farWorld[13] - ctx.scene.center[1],
      farWorld[14] - ctx.scene.center[2],
    ];
    const maxErrMm = Math.max(
      Math.abs(mesh.frameFloats[12] - expectedRel[0]),
      Math.abs(mesh.frameFloats[13] - expectedRel[1]),
      Math.abs(mesh.frameFloats[14] - expectedRel[2]),
    );
    assert.ok(maxErrMm < 0.015, `Float32 precision at 10km exceeded 0.015mm: ${maxErrMm}`);

    // Contrast against naive Float32 world subtraction (which loses ~0.12-0.5 mm at 10km)
    const naiveErrX = Math.abs(f32(f32(farWorld[12]) - f32(ctx.scene.center[0])) - expectedRel[0]);
    assert.ok(naiveErrX > 0.1, `Expected naive Float32 world error > 0.1mm, got ${naiveErrX}`);
    const reflected = ctx.__FM.translation([10000000.9, 1.5, -9000001.123]);
    reflected[0] = -1.25;
    reflected[4] = 0.375;
    const replica = {splineGenerated: true};
    const translated = {}, rotated = {};
    ctx.writePoseUniform(replica, reflected);
    ctx.writePoseBatch([[translated, farWorld, 0xff221166], [rotated, reflected, 0xff344999]]);
    assert.deepEqual([...translated.frameWords], [...mesh.frameWords]);
    assert.deepEqual([...rotated.frameInverse], [...replica.frameInverse]);
    assert.deepEqual(rotated.frameFloats.slice(0, 19), replica.frameFloats.slice(0, 19));
    assert.equal(rotated.frameWords[19], 0xff344999);
    assert.equal(replica.frameWords[29], 1);
    ctx.scene.meshes.push(replica);
    for (const x of [123456.75, -7654321.625, 10000000.875]) {
      ctx.scene.center = [x, 123, -2 * x];
      ctx.repackFloatingOriginMeshes(true);
      for (const m of [mesh, replica]) {
        const reference = {splineGenerated: m.splineGenerated};
        ctx.writePoseUniform(reference, m === mesh ? farWorld : reflected);
        assert.deepEqual([...m.frameWords], [...reference.frameWords]);
      }
      assert.deepEqual([...uniform], [...mesh.frameWords]);
      assert.deepEqual(spans.at(-1), [48, 3]);
    }
    mesh.splineHighlightActive = true;
    ctx.scene.center = [0, 0, 0];
    ctx.repackFloatingOriginMeshes(true);
    assert.deepEqual(spans.at(-1), [0, 32], 'A changed display flag still requires a complete frame');
    assert.equal(uniform[31], 1);
    return {maxErrMm, naiveErrX, rebases: ctx.__readRebases(), uniformWrites: writes};
  });

  // ---------------------------------------------------------------------------
  // 2. SYNC-002 & SYNC-005: FramePathTracer Floating Origin Sector
  // ---------------------------------------------------------------------------
  await check('FramePathTracer Floating Origin Sector preserves exact Float64 relative inverse at 10km', () => {
    assert.ok(hasCode(html, 'globalThis.frameWasm.needsRebase(this.gpuOrigin, camPosWorld)'));
    assert.ok(hasCode(html, 'syncFloatingOrigin(camPosWorld)'));
    assert.ok(hasCode(html, 'const itx = -(inv[0] * tx + inv[4] * ty + inv[8] * tz);'));

    // Verify Float64 relative inverse math directly at 10 km with rotation + nonuniform scale
    const fmSrc = extractBetween(html, 'const FM=(()=>{', 'const CAMERA_RELATIVE_WGSL=');
    const ctx = {FrameWasmCore};
    vm.createContext(ctx);
    vm.runInContext(fmSrc + '\nthis.FM = FM;', ctx);
    const FM = ctx.FM;

    const origin = [10000000.0, 250000.0, -9999000.0];
    const rot = FM.mul(FM.rotation([0, 1, 0], 0.73), FM.rotation([1, 0, 0], -0.41));
    const scl = FM.I(); scl[0] = 1.3; scl[5] = 0.85; scl[10] = 1.15;
    const w = FM.mul(FM.translation([10000000.1234, 250000.5678, -9999999.8766]), FM.mul(rot, scl));
    const inv = FM.inv(w);

    const tx = w[12] - origin[0], ty = w[13] - origin[1], tz = w[14] - origin[2];
    const itx = -(inv[0] * tx + inv[4] * ty + inv[8] * tz);
    const ity = -(inv[1] * tx + inv[5] * ty + inv[9] * tz);
    const itz = -(inv[2] * tx + inv[6] * ty + inv[10] * tz);

    // Transform local point p -> Float32 GPU relative world -> Float32 GPU invRel -> recovered local point
    const pLocal = [12.345, -6.789, 4.321];
    const wx = f32(f32(w[0]) * f32(pLocal[0]) + f32(w[4]) * f32(pLocal[1]) + f32(w[8]) * f32(pLocal[2]) + f32(tx));
    const wy = f32(f32(w[1]) * f32(pLocal[0]) + f32(w[5]) * f32(pLocal[1]) + f32(w[9]) * f32(pLocal[2]) + f32(ty));
    const wz = f32(f32(w[2]) * f32(pLocal[0]) + f32(w[6]) * f32(pLocal[1]) + f32(w[10]) * f32(pLocal[2]) + f32(tz));

    const rx = f32(f32(inv[0]) * wx + f32(inv[4]) * wy + f32(inv[8]) * wz + f32(itx));
    const ry = f32(f32(inv[1]) * wx + f32(inv[5]) * wy + f32(inv[9]) * wz + f32(ity));
    const rz = f32(f32(inv[2]) * wx + f32(inv[6]) * wy + f32(inv[10]) * wz + f32(itz));

    const roundTripErrMm = Math.hypot(rx - pLocal[0], ry - pLocal[1], rz - pLocal[2]);
    assert.ok(roundTripErrMm < 0.005, `PathTracer relative inverse error too large: ${roundTripErrMm}`);
    return {roundTripErrMm};
  });

  // ---------------------------------------------------------------------------
  // 3. SYNC-003 / Phase 4: Shared Slang PBR / Curvature / Viewport / FastPatch Parity
  // ---------------------------------------------------------------------------
  await check('Shared Slang PBR/AgX/Curvature/Viewport/FastPatch dual DXIL & WGSL modules', async () => {
    const pbrPath = join(root, 'native/shaders/shared/frame_pbr.slang');
    const curvPath = join(root, 'native/shaders/shared/frame_curvature.slang');
    const vpPath = join(root, 'native/shaders/shared/frame_viewport_math.slang');
    const patchPath = join(root, 'native/shaders/shared/frame_patch_math.slang');
    const uiPath = join(root, 'native/shaders/shared/frame_ui_math.slang');
    if (!existsSync(pbrPath) || !existsSync(curvPath) || !existsSync(vpPath) || !existsSync(patchPath) || !existsSync(uiPath)) {
      return {skipped: 'native/shaders/shared not present'};
    }
    const [pbrSlang, curvSlang, vpSlang, patchSlang, uiSlang] = await Promise.all([
      readFile(pbrPath, 'utf8'),
      readFile(curvPath, 'utf8'),
      readFile(vpPath, 'utf8'),
      readFile(patchPath, 'utf8'),
      readFile(uiPath, 'utf8'),
    ]);

    // Verify exact AgX inset/outset matrix parity with Slang-synced WGSL in index.html
    for (const coeff of ['0.842479062253094', '0.0784335999999992', '0.0792237451477643', '1.19687900512017', '-0.0528968517574562']) {
      assert.ok(pbrSlang.includes(coeff), 'frame_pbr.slang AgX missing ' + coeff);
      const f32Prefix = String(Math.fround(Number(coeff))).slice(0, 8);
      assert.ok(html.includes(f32Prefix), 'index.html AgX WGSL missing f32 coeff ' + f32Prefix);
    }
    // Verify zero drift between native/shaders/shared/*.slang and all 18 synced WGSL blocks in index.html
    const slangSync = syncSlangWgsl({write: false});
    assert.equal(slangSync.ok, true, 'Slang -> WGSL sync drifted: ' + JSON.stringify(slangSync));
    assert.equal(slangSync.blockCount, 18, 'Expected all 18 Slang -> WGSL synced blocks in index.html');
    assert.ok(!existsSync(join(root, 'native/cmake/pack_patch.py')), 'Legacy pack_patch.py regex generator must stay removed');
    for (const uniteFile of ['frame_unite_raster.slang', 'frame_unite_filter.slang', 'frame_unite_restore.slang', 'frame_unite_qef.slang', 'frame_unite_relax.slang']) {
      assert.ok(existsSync(join(root, 'native/shaders/shared', uniteFile)), 'Missing shared Unite Slang shader ' + uniteFile);
    }
    // Verify Smart Glass / Smart SSS / Multi-scatter GGX / VNDF / Studio Dome / sampling functions exist in shared Slang
    for (const fn of ['evalSmartGlassFresnel', 'evalSmartGlassAbsorption', 'frameEvalSmartGlassTransmit', 'evalSmartSssSlab', 'frameSssStepAlbedo', 'frameSssSampleFreeFlight', 'evalBrdfDirect', 'agxToneMap', 'frameSrgbToLinear', 'frameMakeOnb', 'frameSampleGgxVndf', 'frameSampleGgxVndfLocal', 'frameSampleCosineHemisphereLocal', 'frameSampleUniformSphere', 'frameSampleUniformCone', 'frameOffsetRay', 'frameEvalStudioDome']) {
      assert.ok(pbrSlang.includes(fn), 'frame_pbr.slang missing ' + fn);
    }
    // Verify Curvature II-tensor & eigenvalue functions match Web CURV_TRIII_WGSL
    for (const fn of ['curvTriII', 'curvEigen2', 'curvTransformMetrics', 'curvHeatmap']) {
      assert.ok(curvSlang.includes(fn), 'frame_curvature.slang missing ' + fn);
    }
    // Verify Viewport triplanar / plain wire / line tint / grid / dither functions exist in shared Slang
    for (const fn of ['frameCubeWeights', 'frameCubeAxisUV', 'framePerturbWorldNormal', 'frameApplyPlainWireStroke', 'frameUnshadedLineTint', 'frameOrthoGridBlend', 'frameApplyDisplayDither8']) {
      assert.ok(vpSlang.includes(fn), 'frame_viewport_math.slang missing ' + fn);
    }
    // Verify UI SDF & LCD subpixel coverage functions exist in shared Slang
    for (const fn of ['frameUiOrderedMask', 'frameUiEdgeMask', 'frameUiPixel', 'frameUiRoundedBoxSdf', 'frameUiRoundedBoxComposite']) {
      assert.ok(uiSlang.includes(fn), 'frame_ui_math.slang missing ' + fn);
    }
    // Verify FastPatch CAD & Organic pure math functions exist in shared Slang
    for (const fn of ['fpBezEval', 'fpBezTangent', 'fpHermiteEval', 'fpDetectRevolution', 'fpEvalRevolutionSpan', 'fpEvalCoonsQuad', 'fpGridTriCorner', 'fpGridTriSymQ', 'fpGridTriSymBlend', 'fpGridTriRailRow', 'fpSparseQuadRails', 'fpGradeSparseQuad', 'fpEdgeKnotBlend', 'fpRmfArcFromTable', 'fpSampleOrgDensity', 'fpOrgEdgeCDQuad', 'fpOrgSurfaceShift', 'fpEvalOrgTriPosRaw', 'fpEvalOrgQuadCore']) {
      assert.ok(patchSlang.includes(fn), 'frame_patch_math.slang missing ' + fn);
    }

    // Check compiled WGSL outputs in ReleaseStandalone or RelWithDebInfo
    const wgslDirCandidates = [
      join(root, 'native/build/ReleaseStandalone/shaders/wgsl'),
      join(root, 'native/build/RelWithDebInfo/shaders/wgsl'),
    ];
    const wgslDir = wgslDirCandidates.find(d => existsSync(join(d, 'frame_pbr_shared.wgsl')));
    let wgslBytes = null;
    if (wgslDir) {
      const specs = [
        ['pbr', 'frame_pbr_shared.wgsl', 'csSharedPbrEval'],
        ['curvature', 'frame_curvature_shared.wgsl', 'csSharedCurvatureEval'],
        ['viewport', 'frame_viewport_shared.wgsl', 'csSharedViewportEval'],
        ['patch', 'frame_patch_shared.wgsl', 'csSharedPatchEval'],
      ];
      wgslBytes = {};
      for (const [label, file, entry] of specs) {
        const p = join(wgslDir, file);
        assert.ok(existsSync(p), 'missing compiled WGSL ' + p);
        const src = await readFile(p, 'utf8');
        assert.ok(src.includes('@compute'), label + ' WGSL missing @compute');
        assert.ok(src.includes(entry), label + ' WGSL missing ' + entry);
        let depth = 0;
        for (const ch of src) {
          if (ch === '{') depth++;
          else if (ch === '}') depth--;
          assert.ok(depth >= 0, label + ' WGSL negative brace depth');
        }
        assert.equal(depth, 0, label + ' WGSL unbalanced braces');
        wgslBytes[label] = src.length;
      }
    }
    return {wgslBytes, slangSync: {compiler: slangSync.compiler, blockCount: slangSync.blockCount, totalWgslBytes: slangSync.totalWgslBytes}, compiledWgslSource: wgslBytes ? 'inspected-all-4' : 'unavailable', shaderExecution: 'covered-by-runtime-pair-and-SharedSlangParity'};
  });

  // ---------------------------------------------------------------------------
  // 4. SYNC-004 & SYNC-001: Bidirectional Web <-> Native Binary HASH Interop
  // ---------------------------------------------------------------------------
  await check('Bidirectional binary HASH v1 + SplinePatch interop (Web FrameHash <-> Native C++ hash_codec)', async () => {
    const candidates = [
      join(root, 'native/build/cpu/frame_core_tests' + (process.platform === 'win32' ? '.exe' : '')),
      join(root, 'native/build/ReleaseStandalone/frame_tests.exe'),
      join(root, 'native/build/RelWithDebInfo/frame_tests.exe'),
    ].filter(existsSync).sort((a,b)=>statSync(b).mtimeMs-statSync(a).mtimeMs);
    // A standalone rebuild must not be tested against an older CPU executable.
    // An explicitly selected missing executable must not fall back to another build.
    const nativeExe = options.nativeExe || process.env.FRAME_NATIVE_TESTS || candidates[0];
    if (!nativeExe || !existsSync(nativeExe)) {
      return {blocked: 'Native test executable is unavailable; set FRAME_NATIVE_TESTS or build native CPU tests', candidates};
    }
    const dir = await mkdtemp(join(tmpdir(), 'frame-web-sync-'));
    try {
      // Direction A: Native C++ exports SceneStore (SplinePatch curved cube + BeveledBox + hierarchy + PBR/SmartGlass materials) -> Web FrameHash reads it!
      const nativeHashPath = join(dir, 'from_native.hash');
      const expOut = JSON.parse(execFileSync(nativeExe, ['--export-sample=' + nativeHashPath], {encoding: 'utf8'}).trim());
      assert.equal(expOut.ok, true);
      assert.equal(expOut.entities, 2);

      const nativeBuf = await readFile(nativeHashPath);
      const reader = H.reader(new Blob([nativeBuf]));
      const idx = await reader.index();
      assert.equal((await reader.read(idx.get(H.K.version)))[0], 1, 'Native HASH version must be 1');
      const allIds = await reader.read(idx.get(H.K.all));
      assert.equal(allIds.length, 2, 'Web decoded 2 entities from native HASH');
      const matIds = await reader.read(idx.get(H.K.materials));
      let material;
      assert.equal(matIds.length, 2, 'Web decoded 2 materials from native HASH');
      for (const mid of matIds) {
        const mp = await reader.read(idx.get(H.address(mid, 'parameters')));
        assert.equal(mp.length, 20, 'Material parameters must follow canonical 20-element layout');
        material ??= Float64Array.from(mp);
      }
      // Verify geometry decoded via Web ZIP+PREDICT restore matches native triangle counts!
      const pos0 = await reader.read(idx.get(H.address(allIds[0], 'positions')));
      const idx0 = await reader.read(idx.get(H.address(allIds[0], 'indices')));
      const pos1 = await reader.read(idx.get(H.address(allIds[1], 'positions')));
      const idx1 = await reader.read(idx.get(H.address(allIds[1], 'indices')));
      assert.equal(idx0.length / 3, expOut.tris0, 'Web decoded exact SplinePatch triangle count from native export');
      assert.equal(idx1.length / 3, expOut.tris1, 'Web decoded exact BeveledBox triangle count from native export');
      assert.ok(pos0.every(Number.isFinite) && pos1.every(Number.isFinite));
      const mat0 = await reader.read(idx.get(H.address(allIds[0], 'matrix')));
      assert.ok(Math.abs(mat0[9] - 250) < 1e-6 && Math.abs(mat0[10] - 500) < 1e-6 && Math.abs(mat0[11] + 750) < 1e-6,
        'Web decoded exact Float64 translation (mm) from native export');
      const par1 = await reader.read(idx.get(H.address(allIds[1], 'parent')));
      assert.equal(par1[0], allIds[0], 'Web decoded exact parent hierarchy from native export');

      // Direction B: Web FrameHash encodes a compressed ZIP|PREDICT scene -> Native C++ loads & imports it!
      const webHashPath = join(dir, 'from_web.hash');
      const objA = H.newId(), objB = H.newId(), matUid = H.newId(), tagUid = H.newId();
      // Build a 10x10 subdivided plane (121 verts, 200 tris) so ZIP+PREDICT engages (> 128 bytes)
      const verts = [];
      for (let z = 0; z <= 10; z++) for (let x = 0; x <= 10; x++) verts.push(x * 100, Math.sin(x * 0.4) * 50, z * 100);
      const tris = [];
      for (let z = 0; z < 10; z++) for (let x = 0; x < 10; x++) {
        const a = z * 11 + x, b = a + 1, c = a + 11, d = c + 1;
        tris.push(a, b, d, a, d, c);
      }
      // Preserve the channels, normal sign and optics from the native writer.
      // The former fixture used percentages as channel indices and normalY = 0.
      material.set([24,72,55,0,22,92,0,0]);
      const records = [
        [H.K.version, H.T.uint32, new Uint32Array([1])],
        [H.K.all, H.T.ids, [objA, objB]],
        [H.K.units, H.T.bytes, new Uint8Array([2, 2])],
        [H.K.materials, H.T.ids, [matUid]],
        [H.address(matUid, 'name'), H.T.text, 'WebCopper'],
        [H.address(matUid, 'parameters'), H.T.float64, material],
        [H.address(objA, 'name'), H.T.text, 'WebGrid'],
        [H.address(objA, 'matrix'), H.T.float64, new Float64Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 500, 1000, -250])],
        [H.address(objA, 'tags'), H.T.ids, [tagUid]],
        [H.address(tagUid, 'material'), H.T.ids, [matUid]],
        [H.address(objA, 'positions'), H.T.float32, new Float32Array(verts)],
        [H.address(objA, 'indices'), H.T.uint32, new Uint32Array(tris)],
        [H.address(objA, 'parameters'), H.T.value, {creaseAngle: 44, customNote: 'web-sync-v1'}],
        [H.address(objB, 'type'), H.T.bytes, new Uint8Array([0])],
        [H.address(objB, 'name'), H.T.text, 'WebGroup'],
        [H.address(objB, 'parent'), H.T.ids, [objA]],
      ];
      const packedBlobs = [];
      for (const [id, type, value] of records) packedBlobs.push((await H.pack({id, type, value})).blob);
      await writeFile(webHashPath, Buffer.from(await new Blob(packedBlobs).arrayBuffer()));

      const verOut = JSON.parse(execFileSync(nativeExe, ['--verify-hash=' + webHashPath], {encoding: 'utf8'}).trim());
      assert.equal(verOut.ok, true);
      assert.equal(verOut.objects, 2);
      assert.equal(verOut.materials, 1);
      assert.equal(verOut.importedEntities, 2);
      assert.equal(verOut.importedMeshes, 1);
      const malformed = new Float64Array([24,72,55,0,22,92,0,0,0,50,100,0,1,1,0,0,0,1.5,0,0]);
      const badPath = join(dir, 'bad-material.hash'), id = H.address(matUid,'parameters');
      packedBlobs[records.findIndex(r=>r[0]===id)] = (await H.pack({id,type:H.T.float64,value:malformed})).blob;
      await writeFile(badPath, new Uint8Array(await new Blob(packedBlobs).arrayBuffer()));
      assert.throws(()=>execFileSync(nativeExe,['--verify-hash='+badPath],{encoding:'utf8',stdio:'pipe'}),
        e=>e.status===1 && JSON.parse(e.stderr).error==='Invalid HASH material parameters record');
      assert.equal(verOut.totalVertices, 121);
      assert.equal(verOut.totalTriangles, 200);

      return {nativeToWebBytes: nativeBuf.length, webToNative: verOut, executable: nativeExe,
        executableSHA256: createHash('sha256').update(await readFile(nativeExe)).digest('hex')};
    } finally {
      await rm(dir, {recursive: true, force: true});
    }
  });

  // ---------------------------------------------------------------------------
  // 5. Single-source UI SVG icons & Phase 1 WASM core hygiene
  // ---------------------------------------------------------------------------
  await check('Single-source UI SVG icons (tools/ui-icons.json <-> index.html <-> svg_icons.hpp <-> plugins/)', () => {
    const res = syncUiIcons({write: false});
    assert.equal(res.ok, true, 'UI icon sync drifted: ' + JSON.stringify(res));
    assert.ok(!html.includes('id="frame-spline-font"'), 'Redundant embedded font blob must stay removed');
    assert.ok(!html.includes('function FrameAffineSIMD('), 'Redundant stl-simd FrameAffineSIMD must stay removed');
    assert.ok(!html.includes('id="frame-unite-wasm"'), 'Legacy embedded frame-unite-wasm blob must stay removed');
    assert.equal((html.match(/AGFzbQE/g) || []).length, 0, 'index.html must contain zero embedded base64 WASM blobs');
    return res;
  });

  return {pass: checks.every(c => c.pass), status: checks.some(c => c.status === 'failed') ? 'failed' : checks.some(c => c.status === 'blocked') ? 'blocked' : 'passed',
    scope: 'CPU/source and real native HASH interop; no GPU or Windows UI qualification',
    sourceSHA256: createHash('sha256').update(html).digest('hex'), checks};
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const result = await webSyncContractChecks();
  console.log(JSON.stringify(result, null, 2));
  process.exitCode = result.pass ? 0 : result.status === 'blocked' ? 77 : 1;
}
