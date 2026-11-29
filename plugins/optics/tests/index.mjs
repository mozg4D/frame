import {launch, ready} from '../../../tools/browser.mjs';
import {readFile, writeFile, mkdir} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {resolve} from 'node:path';
import {fileURLToPath} from 'node:url';

const equal = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const authored = n => ({hash: n.hash, type: n.type, parent: n.parent, params: n.params, matrix: n.matrix, tags: n.tags});

export async function pluginChecks(parent) {
  const checks = [], timings = [], errors = [], consoleErrors = [];
  const metricsLog = {};
  let context;
  const check = (name, pass, detail) => {
    if (process.env.OPTICS_TRACE) console.error('[optics]', pass ? 'PASS' : 'FAIL', name);
    checks.push({name: 'Optics: ' + name, pass: !!pass, detail});
    if (!pass) throw Error(name + ': ' + JSON.stringify(detail));
  };
  const timed = async (name, limit, fn) => {
    const start = performance.now(), value = await fn(), ms = performance.now() - start;
    timings.push({name, ms, limit});
    check(name + ' latency', ms < limit, {ms, limit});
    return value;
  };

  try {
    context = await parent.context().browser().newContext({viewport: {width: 1280, height: 900}, serviceWorkers: 'block'});
    const page = await context.newPage();
    page.on('pageerror', e => errors.push(e.stack));
    page.on('console', m => { if (m.type() === 'error') consoleErrors.push(m.text()); });
    await page.goto(parent.url());
    await ready(page);

    const hardware = await page.evaluate(() => {
      const d = frameEngine.renderer.device;
      window.__opticsDevice = d;
      window.__opticsGPU = [];
      d.addEventListener('uncapturederror', e => window.__opticsGPU.push(e.error.message));
      d.pushErrorScope('validation');
      return d.adapterInfo ? Object.fromEntries(['vendor', 'architecture', 'device', 'description', 'isFallbackAdapter'].map(k => [k, d.adapterInfo[k]])) : null;
    });
    check('real hardware WebGPU without fallback',
      hardware && hardware.isFallbackAdapter === false && !!hardware.vendor &&
      !/swiftshader|llvmpipe|lavapipe|software|fallback/i.test([hardware.vendor, hardware.architecture, hardware.device, hardware.description].join(' ')),
      hardware);

    const call = (name, args = {}) => page.evaluate(([name, args]) => frameAI.call(name, args), [name, args]);
    const rows = async () => (await call('scene.inspect')).objects;
    const rejects = async (name, args) => page.evaluate(async ([name, args]) => {
      try { await frameAI.call(name, args); return null; } catch (e) { return e.code || e.message; }
    }, [name, args]);
    const clearScene = async () => {
      const cur = await rows();
      if (cur.length) await call('scene.delete', {ids: cur.filter(n => !n.parent).map(n => n.hash)});
    };

    await clearScene();

    // 1. Lazy catalogue, icon & native authoring
    check('lazy catalogue', (await call('plugins.list')).some(p => p.id === 'optics' && !p.loaded));
    await page.locator('#tabPlugins').click();
    const button = page.locator('[data-plugin="optics"]');
    check('catalogue title', (await button.getAttribute('title')) === 'Optics');
    const icon = await button.locator('img').evaluate(async img => {
      await img.decode();
      const r = img.getBoundingClientRect();
      return [img.naturalWidth, img.naturalHeight, r.width, r.height];
    });
    check('native 32px artwork', equal(icon, [32, 32, 32, 32]), icon);

    await timed('first native owner', 10000, async () => { await button.click(); await call('scene.inspect'); });
    const owner = (await rows()).find(n => n.type === 'optics');
    check('native owner selected', owner?.selected, owner);
    const cmd = (operation, args = {}, id = owner.hash) => call('plugins.command', {id, operation, args});

    await page.locator('#tabAttributes').click();
    const src = await timed('Source creation', 3000, () => cmd('add-source'));
    const tgt = await timed('Target creation', 3000, () => cmd('add-target'));
    const scr = await timed('Screen creation', 3000, () => cmd('add-screen'));
    check('helpers linked to owner', src.parameters.Optics === owner.hash && tgt.parameters.Optics === owner.hash && scr.parameters.Optics === owner.hash);

    // Custom Target mask set & HASH persistence + duplicate/clipboard/merge link remapping
    await cmd('set-mask', {preset: 'cross', size: 32}, tgt.hash);
    check('custom mask stored', (await cmd('inspect', {}, tgt.hash)).hasCustomMask === true);
    const saved = await timed('HASH export with custom mask', 5000, () => call('scene.export', {includeData: true}));
    await timed('HASH reopen', 10000, () => call('scene.open', {name: 'optics-mask.hash', base64: saved.base64}));
    check('HASH preserves custom mask binary record', (await cmd('inspect', {}, tgt.hash)).hasCustomMask === true);

    const copy = (await call('scene.duplicate', {ids: [owner.hash]})).objects.find(n => n.type === 'optics');
    const copyChildren = (await rows()).filter(n => n.parent === copy.hash);
    check('duplicate remaps internal owner links',
      copy.hash !== owner.hash && copyChildren.some(c => c.type === 'optics_source' && c.params.Optics === copy.hash),
      {copy: copy.hash, copyChildren});
    await call('scene.delete', {ids: [copy.hash]});

    // Clear mask back to Uniform for direct physics oracles
    await cmd('clear-mask', {}, tgt.hash);
    await call('scene.update', {id: tgt.hash, params: {Goal: 'Uniform'}});
    await call('scene.update', {id: src.hash, params: {Power: 2, Distribution: 'Collimated', Spectrum: 'Monochromatic', Wavelength: 550}});

    // 2. Direct GPU Ray Tracing Physics Oracles
    // Oracle 1: Straight collimated 2W beam onto 100x100mm (0.01 m^2) Target -> ~2W useful, ~200 W/m^2 avg irradiance
    const rStraight = await timed('Solve straight collimated', 8000, () => cmd('solve', {wait: true}));
    metricsLog.straight = rStraight.ledger.totals;
    check('straight collimated conservation & analytical irradiance',
      rStraight.ledger.balanced &&
      Math.abs(rStraight.ledger.totals.usefulWatts - 2.0) < 0.02 &&
      Math.abs(rStraight.primaryTarget.avgIrradiance - 200) < 5,
      {totals: rStraight.ledger.totals, target: rStraight.primaryTarget});

    const setObj = async (hash, {size, pos, rotY} = {}) => {
      await call('scene.select', {ids: [hash]});
      if (size) {
        if (size[0] != null) await call('transform.set', {channel: 'size', axis: 0, value: size[0], coordinates: 'object'});
        if (size[1] != null) await call('transform.set', {channel: 'size', axis: 1, value: size[1], coordinates: 'object'});
        if (size[2] != null) await call('transform.set', {channel: 'size', axis: 2, value: size[2], coordinates: 'object'});
      }
      if (rotY != null) await call('transform.set', {channel: 'rotation', axis: 1, value: rotY, coordinates: 'world'});
      if (pos) {
        if (pos[0] != null) await call('transform.set', {channel: 'position', axis: 0, value: pos[0], coordinates: 'world'});
        if (pos[1] != null) await call('transform.set', {channel: 'position', axis: 1, value: pos[1], coordinates: 'world'});
        if (pos[2] != null) await call('transform.set', {channel: 'position', axis: 2, value: pos[2], coordinates: 'world'});
      }
    };
    const centerCube = async (hash, [sx, sy, sz], [cx, cy, cz] = [0, 0, 0], rotY = 0) => {
      await setObj(hash, {size: [sx, sy, sz], rotY});
      const cur = (await rows()).find(n => n.hash === hash);
      if (cur?.bounds?.center) {
        const dx = cx - cur.bounds.center[0], dy = cy - cur.bounds.center[1], dz = cz - cur.bounds.center[2];
        await setObj(hash, {pos: [cur.worldMatrix[12] + dx, cur.worldMatrix[13] + dy, cur.worldMatrix[14] + dz]});
      }
    };

    // Oracle 2: Ideal Blocker absorbs 100% AND hidden blocker still participates (includeHidden: true)
    const slab = await call('scene.create', {type: 'cube'});
    await centerCube(slab.hash, [150, 150, 12], [0, 0, 0]);
    await call('tag.set', {ids: [slab.hash], kind: 'optics_material', enabled: true, params: {Material: 'Blocker (Ideal)'}});
    const rBlock = await timed('Solve ideal blocker', 8000, () => cmd('solve', {wait: true}));
    check('ideal blocker absorbs beam with balanced ledger',
      rBlock.ledger.balanced && rBlock.ledger.totals.absorbedWatts > 1.98 && rBlock.ledger.totals.usefulWatts < 0.02,
      rBlock.ledger.totals);

    // Hide blocker visually: physics MUST still see it!
    await call('scene.update', {id: slab.hash, visible: false});
    const rHiddenBlock = await cmd('solve', {wait: true});
    check('display-hidden blocker still participates in physics',
      rHiddenBlock.ledger.balanced && rHiddenBlock.ledger.totals.absorbedWatts > 1.98 && rHiddenBlock.ledger.totals.usefulWatts < 0.02,
      rHiddenBlock.ledger.totals);
    await call('scene.update', {id: slab.hash, visible: true});

    // Oracle 3: Uncoated Glass N-BK7 Fresnel (~8% loss over 2 faces -> ~1.84W) vs AR Broadband (~99% -> ~1.98W)
    await call('tag.set', {ids: [slab.hash], kind: 'optics_material', enabled: true, params: {Material: 'Glass N-BK7', Coating: 'None'}});
    const rGlassUncoat = await cmd('solve', {wait: true});
    await call('tag.set', {ids: [slab.hash], kind: 'optics_material', enabled: true, params: {Material: 'Glass N-BK7', Coating: 'AR Broadband'}});
    const rGlassAR = await cmd('solve', {wait: true});
    metricsLog.fresnelVsAR = {uncoatedW: rGlassUncoat.ledger.totals.usefulWatts, arW: rGlassAR.ledger.totals.usefulWatts};
    check('Fresnel uncoated vs AR Broadband coating physics',
      rGlassUncoat.ledger.balanced && rGlassAR.ledger.balanced &&
      rGlassUncoat.ledger.totals.usefulWatts > 1.78 && rGlassUncoat.ledger.totals.usefulWatts < 1.90 &&
      rGlassAR.ledger.totals.usefulWatts > 1.95 && rGlassAR.ledger.totals.usefulWatts > rGlassUncoat.ledger.totals.usefulWatts,
      metricsLog.fresnelVsAR);

    // Oracle 4: Avoid tag moves power into unwantedWatts
    await call('tag.set', {ids: [slab.hash], kind: 'optics_avoid', enabled: true});
    const rAvoid = await cmd('solve', {wait: true});
    check('Avoid tag routes power to unwantedWatts',
      rAvoid.ledger.balanced && rAvoid.ledger.totals.unwantedWatts > 1.95 && rAvoid.ledger.totals.usefulWatts < 0.05,
      rAvoid.ledger.totals);
    await call('scene.delete', {ids: [slab.hash]});

    // Oracle 5: White LED spectrum produces 7 spectral channels
    await call('scene.update', {id: src.hash, params: {Spectrum: 'White LED'}});
    const rWhite = await cmd('solve', {wait: true});
    check('White LED spectral histogram',
      rWhite.ledger.balanced && rWhite.spectrum.length === 7 && rWhite.spectrum.every(b => b.efficiencyPct > 95),
      rWhite.spectrum);
    await call('scene.update', {id: src.hash, params: {Spectrum: 'Monochromatic', Wavelength: 550}});

    // Oracle 6: 45 deg Ideal Mirror redirects +Z beam 90 deg to Target at +X
    const mirror = await call('scene.create', {type: 'cube'});
    await centerCube(mirror.hash, [240, 240, 2], [0, 0, 0], -45);
    await call('tag.set', {ids: [mirror.hash], kind: 'optics_material', enabled: true, params: {Material: 'Mirror (Ideal)'}});
    await setObj(tgt.hash, {pos: [110, 0, 0], rotY: 90});
    const rMirror = await cmd('solve', {wait: true});
    metricsLog.mirror90 = rMirror.ledger.totals;
    check('45 deg mirror redirects beam 90 deg onto side Target',
      rMirror.ledger.balanced && rMirror.ledger.totals.usefulWatts > 1.85,
      rMirror.ledger.totals);
    await call('scene.delete', {ids: [mirror.hash]});

    // 3. 3D Smooth-SDF Optimization from Empty Space (Real Utilitarian Benchmarks!)

    // Benchmark A: 90-degree Mirror synthesized from EMPTY Optimize Space!
    const baselineNoMirror = await cmd('solve', {wait: true});
    check('90-deg off-axis baseline without optics gets 0W', baselineNoMirror.ledger.totals.usefulWatts < 0.01, baselineNoMirror.ledger.totals);

    const optBoxMirror = await call('scene.create', {type: 'cube'});
    await centerCube(optBoxMirror.hash, [140, 140, 140], [0, 0, 0]);
    await call('tag.set', {ids: [optBoxMirror.hash], kind: 'optics_optimize_space', enabled: true, params: {Material: 'Mirror (Ideal)', Shape: 'Free 3D', 'Min thickness': 3, Smoothness: 60}});
    await call('scene.update', {id: owner.hash, params: {'Grid size': 32, Iterations: 45, Rays: 8192}});
    const optMirror = await timed('Optimize 90-deg Mirror from empty space', 25000, () => cmd('optimize', {wait: true}));
    metricsLog.optMirror90 = {
      baselineW: baselineNoMirror.ledger.totals.usefulWatts,
      verifiedW: optMirror.ledger.totals.usefulWatts,
      triangles: optMirror.optimized?.triangles,
      initialLoss: optMirror.optimized?.initialLoss,
      finalLoss: optMirror.optimized?.finalLoss
    };
    check('synthesized 90-deg mirror verified on extracted mesh dramatically beats 0W baseline',
      optMirror.verifiedFromActualMesh && optMirror.ledger.balanced &&
      optMirror.ledger.totals.usefulWatts > 1.2 && optMirror.optimized.triangles > 200,
      metricsLog.optMirror90);
    await call('scene.delete', {ids: [optBoxMirror.hash]});

    // Benchmark B: Molded Headlamp Low-Beam Cutoff Lens from EMPTY Optimize Space (PMMA, Moldable +Z)
    await setObj(src.hash, {size: [25, 25, null], pos: [0, 0, -65]});
    await call('scene.update', {id: src.hash, params: {Power: 2, Distribution: 'Cone', 'Cone angle': 28}});

    await setObj(tgt.hash, {size: [180, 180, null], pos: [0, 0, 130], rotY: 0});
    await call('scene.update', {id: tgt.hash, params: {Goal: 'Cutoff', 'Cutoff level': 50}});

    const baseHeadlamp = await cmd('solve', {wait: true});
    const optBoxHead = await call('scene.create', {type: 'cube'});
    await centerCube(optBoxHead.hash, [90, 90, 42], [0, 0, 0]);
    await call('tag.set', {ids: [optBoxHead.hash], kind: 'optics_optimize_space', enabled: true, params: {Material: 'PMMA', Shape: 'Moldable +Z', 'Min thickness': 2.0, Smoothness: 55}});
    await call('scene.update', {id: owner.hash, params: {'Grid size': 34, Iterations: 65, Rays: 8192}});

    const optHeadlamp = await timed('Optimize Molded Headlamp Cutoff lens', 30000, () => cmd('optimize', {wait: true}));
    metricsLog.headlampCutoff = {
      baselineUsefulW: baseHeadlamp.ledger.totals.usefulWatts,
      baselineUnwantedW: baseHeadlamp.ledger.totals.unwantedWatts,
      baselineContrast: baseHeadlamp.primaryTarget.cutoffRatio,
      verifiedUsefulW: optHeadlamp.ledger.totals.usefulWatts,
      verifiedUnwantedW: optHeadlamp.ledger.totals.unwantedWatts,
      verifiedContrast: optHeadlamp.primaryTarget.cutoffRatio,
      verifiedMatchPct: optHeadlamp.primaryTarget.matchPct,
      initialLoss: optHeadlamp.optimized.initialLoss,
      finalLoss: optHeadlamp.optimized.finalLoss,
      triangles: optHeadlamp.optimized.triangles
    };
    check('molded headlamp cutoff lens improves useful road light & cutoff contrast on real mesh',
      optHeadlamp.verifiedFromActualMesh && optHeadlamp.ledger.balanced &&
      optHeadlamp.optimized.finalLoss < optHeadlamp.optimized.initialLoss &&
      optHeadlamp.primaryTarget.cutoffRatio > baseHeadlamp.primaryTarget.cutoffRatio * 1.4 &&
      optHeadlamp.ledger.totals.usefulWatts > baseHeadlamp.ledger.totals.usefulWatts,
      metricsLog.headlampCutoff);

    // Publish Result to Object & verify native mesh creation + Material tag + Undo
    const published = await timed('Result to Object mesh publication', 5000, () => cmd('result-to-object'));
    const pubNode = (await rows()).find(n => n.hash === published.hash);
    check('Result to Object publishes native mesh with PMMA Material tag',
      !!pubNode && pubNode.type === 'mesh' && published.triangles === optHeadlamp.optimized.triangles &&
      pubNode.tags.some(t => t.kind === 'optics_material' && t.params.Material === 'PMMA'),
      {published, tags: pubNode?.tags});

    // Benchmark C: Arbitrary Custom Mask projection ('ece-lowbeam' / 'cross')
    await call('scene.delete', {ids: [published.hash]});
    await cmd('set-mask', {preset: 'cross', size: 48}, tgt.hash);
    await call('scene.update', {id: owner.hash, params: {'Grid size': 32, Iterations: 50, Rays: 8192}});
    const baseMask = await cmd('solve', {wait: true});
    const optMask = await timed('Optimize Custom Mask projection lens', 25000, () => cmd('optimize', {wait: true}));
    metricsLog.customMask = {
      baselineUsefulW: baseMask.ledger.totals.usefulWatts,
      baselineMatchPct: baseMask.primaryTarget.matchPct,
      verifiedUsefulW: optMask.ledger.totals.usefulWatts,
      verifiedMatchPct: optMask.primaryTarget.matchPct,
      initialLoss: optMask.optimized.initialLoss,
      finalLoss: optMask.optimized.finalLoss
    };
    check('custom mask lens reduces loss and improves verified useful mask power',
      optMask.verifiedFromActualMesh && optMask.ledger.balanced &&
      optMask.optimized.finalLoss < optMask.optimized.initialLoss &&
      optMask.ledger.totals.usefulWatts > baseMask.ledger.totals.usefulWatts,
      metricsLog.customMask);

    // Benchmark D: Convex Spot Concentrator Lens from EMPTY Optimize Space (Goal: Spot, PMMA, Free 3D)
    await call('scene.update', {id: tgt.hash, params: {Goal: 'Spot', 'Spot radius': 15}});
    await call('tag.set', {ids: [optBoxHead.hash], kind: 'optics_optimize_space', enabled: true, params: {Material: 'PMMA', Shape: 'Free 3D', 'Min thickness': 2.0, Smoothness: 50}});
    const baseSpot = await cmd('solve', {wait: true});
    const optSpot = await timed('Optimize Spot focusing lens from empty space', 25000, () => cmd('optimize', {wait: true}));
    metricsLog.spotFocus = {
      baselinePeakIrr: baseSpot.primaryTarget.peakIrradiance,
      baselineRms: baseSpot.targets[0].rmsNorm,
      verifiedPeakIrr: optSpot.primaryTarget.peakIrradiance,
      verifiedRms: optSpot.targets[0].rmsNorm,
      verifiedMatchPct: optSpot.primaryTarget.matchPct
    };
    check('synthesized focusing lens concentrates light (higher peak irradiance & smaller spot RMS)',
      optSpot.verifiedFromActualMesh && optSpot.ledger.balanced &&
      optSpot.primaryTarget.peakIrradiance > baseSpot.primaryTarget.peakIrradiance * 2.5 &&
      optSpot.targets[0].rmsNorm < baseSpot.targets[0].rmsNorm * 0.75,
      metricsLog.spotFocus);

    // 4. Animation sweep (returns handle immediately, polls status), Display toggles, Screen live cross-section
    const animHandle = await cmd('solve-animation', {firstFrame: 0, lastFrame: 2});
    check('solve-animation returns handle promptly', animHandle.kind === 'solve-animation' && !!animHandle.jobId, animHandle);
    const animStatus = await timed('Solve Animation sweep (3 frames)', 12000, async () => {
      for (let i = 0; i < 120; i++) {
        const s = await cmd('status');
        if (s.state !== 'solving' && s.state !== 'queued') return s;
        await new Promise(r => setTimeout(r, 50));
      }
      throw Error('solve-animation timed out');
    });
    check('solve-animation archives 3 frames', animStatus.state === 'completed' && animStatus.animationFrames === 3, animStatus);

    for (const op of ['toggle-rays', 'toggle-rays', 'toggle-preview', 'toggle-preview', 'map-log', 'map-color', 'map-goal', 'map-irradiance', 'toggle-ray-color']) {
      await cmd(op);
    }
    await call('scene.select', {ids: [scr.hash]});
    await call('transform.set', {channel: 'position', axis: 2, value: 40, coordinates: 'world'});
    await call('scene.select', {ids: [owner.hash]});
    await page.locator('#tabAttributes').click();
    // Verify clickable Curves readout is present in Attributes
    check('Attributes exposes Optics readouts & actions',
      (await page.locator('[data-plugin-action-button="optimize"]').count()) === 1 &&
      (await page.locator('[data-plugin-action-button="result-to-object"]').count()) === 1);
    await call('view.set', {index: 0, single: true, focus: owner.hash});
    const frames = await timed('12 rendered frames with rays + preview + maps', 10000, () => call('diagnostics.frame', {frames: 12}));
    check('viewport frame budget',
      frames.frames.length === 12 && frames.frames.every(f => Number.isFinite(f.cpuMs) && Number.isFinite(f.gpuMs) && f.cpuMs < 16.7 && f.gpuMs < 16.7),
      frames);

    const gpu = await page.evaluate(async () => {
      const d = frameEngine.renderer.device;
      await d.queue.onSubmittedWorkDone();
      return {sameDevice: d === window.__opticsDevice, validation: (await d.popErrorScope())?.message || null, errors: window.__opticsGPU};
    });
    check('shared device and zero WebGPU/console/page errors',
      gpu.sameDevice && !gpu.validation && !gpu.errors.length && !errors.length && !consoleErrors.length,
      {gpu, errors, consoleErrors});

    return {pass: true, checks, timings, metrics: metricsLog, hardwareVerified: true, evidence: {hardware, gpu}};
  } catch (error) {
    return {pass: false, checks, timings, metrics: metricsLog, error: error.stack, hardwareVerified: false};
  } finally {
    await context?.close();
  }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  let session, result;
  try {
    session = await launch({headless: process.argv.includes('--headless')});
    await ready(session.page);
    result = await pluginChecks(session.page);
  } catch (e) {
    result = {pass: false, checks: [], timings: [], error: e.stack, hardwareVerified: false};
  } finally {
    await session?.close();
  }
  result.sources = {};
  for (const p of ['index.html', 'plugins/index.json', 'plugins/optics/plugin.js', 'plugins/optics/plugin.json', 'plugins/optics/tests/index.mjs']) {
    result.sources[p] = createHash('sha256').update(await readFile(new URL('../../../' + p, import.meta.url))).digest('hex');
  }
  await mkdir(new URL('../../../tests/results/', import.meta.url), {recursive: true});
  await writeFile(new URL('../../../tests/results/optics-hardware.json', import.meta.url), JSON.stringify(result, null, 2));
  console.log(JSON.stringify(result, null, 2));
  process.exitCode = result.pass ? 0 : 1;
}
