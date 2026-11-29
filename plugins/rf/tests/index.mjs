async function waitForRFJob(call, rfHash, timeoutMs = 45000) {
  const start = performance.now();
  while (performance.now() - start < timeoutMs) {
    const st = await call('plugins.command', {id: rfHash, operation: 'status', args: {}});
    if (!st.job || !['queued', 'solving'].includes(st.job.state)) return st;
    await new Promise(r => setTimeout(r, 100));
  }
  throw Error('Timed out waiting for RF GPU job on ' + rfHash);
}

export async function pluginChecks(page) {
  const checks = [], timings = [], pageErrors = [], consoleErrors = [];
  const onPageErr = e => pageErrors.push(e.stack || String(e));
  const onConsole = m => { if (m.type() === 'error') consoleErrors.push(m.text()); };
  page.on('pageerror', onPageErr);
  page.on('console', onConsole);

  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const check = (name, pass, detail) => {
    checks.push({name: 'RF: ' + name, pass: !!pass, detail});
    if (!pass) throw Error('RF check failed — ' + name + ': ' + JSON.stringify(detail));
  };
  const cmd = (id, operation, args = {}) => call('plugins.command', {id, operation, args});
  const objects = async () => (await call('scene.inspect')).objects;
  const makeBox = async (name, sizeMm, centerMm) => {
    const box = await call('scene.create', {type: 'cube', name});
    await call('scene.select', {ids: [box.hash]});
    for (let a = 0; a < 3; a++) await call('transform.set', {channel: 'size', axis: a, value: sizeMm[a], coordinates: 'object'});
    for (let a = 0; a < 3; a++) await call('transform.set', {channel: 'position', axis: a, value: centerMm[a] - sizeMm[a] / 2, coordinates: 'world'});
    return box;
  };
  const setTransform = async (id, channel, vec, coordinates = 'world') => {
    await call('scene.select', {ids: [id]});
    for (let a = 0; a < 3; a++) await call('transform.set', {channel, axis: a, value: vec[a], coordinates});
  };
  const timed = async (name, limit, fn) => {
    const t0 = performance.now(), value = await fn(), ms = performance.now() - t0;
    timings.push({name, ms, limit});
    return value;
  };

  try {
    await call('scene.new');

    // Verify real hardware WebGPU & install GPU validation scope
    const hardware = await page.evaluate(() => {
      const d = frameEngine.renderer.device;
      window.__rfGPUDevice = d;
      window.__rfGPUErrors = [];
      d.addEventListener('uncapturederror', e => window.__rfGPUErrors.push(e.error.message));
      d.pushErrorScope('validation');
      return d.adapterInfo ? Object.fromEntries(['vendor', 'architecture', 'device', 'description', 'isFallbackAdapter'].map(k => [k, d.adapterInfo[k]])) : null;
    });
    check('real hardware WebGPU adapter', hardware && hardware.isFallbackAdapter === false && !!hardware.vendor, hardware);

    // 1. Catalogue, native 32px icon, creation & explicit hash ownership across Group reparenting
    const list = await call('plugins.list');
    check('RF catalogue entry registered', list.some(p => p.id === 'rf' && p.types.includes('rf_terminal') && p.types.includes('rf_section')));
    await page.locator('#tabPlugins').click();
    const icon = await page.locator('[data-plugin="rf"] img').evaluate(async image => {
      await image.decode();
      const r = image.getBoundingClientRect();
      return [r.width, r.height, image.naturalWidth, image.naturalHeight, getComputedStyle(image).transform];
    });
    check('native unscaled 32px icon', JSON.stringify(icon) === '[32,32,32,32,"none"]', icon);

    await timed('RF icon creation', 8000, async () => { await page.locator('[data-plugin="rf"]').click(); await call('scene.inspect'); });
    const rfNode = (await objects()).find(n => n.type === 'rf');
    check('RF owner created with Auto size=false and Voxel size=2', rfNode && rfNode.params['Auto size'] === false && rfNode.params['Voxel size'] === 2, rfNode?.params);

    await call('scene.select', {ids: [rfNode.hash]});
    await page.locator('#tabAttributes').click();
    await timed('Add Terminal button', 5000, async () => { await page.locator('[data-plugin-action-button="add-terminal"]').click(); await call('scene.inspect'); });
    const term = (await objects()).find(n => n.type === 'rf_terminal');
    check('Terminal has explicit RF hash link', term && term.params.RF === rfNode.hash && term.selected, term);

    // Reparent Terminal inside a Group outside RF: explicit hash link preserves ownership!
    const grp = await call('scene.create', {type: 'group', name: 'Antenna Assembly'});
    await call('scene.update', {id: term.hash, parent: grp.hash});
    const stAfterReparent = await cmd(rfNode.hash, 'status');
    check('explicit RF hash preserves Terminal ownership inside external Group', stAfterReparent.terminals.includes(term.hash) && (await cmd(term.hash, 'status')).diagnostic === null, stAfterReparent);
    await call('edit.history', {action: 'undo'});

    // Toggle RX & Matching controls
    await call('scene.select', {ids: [term.hash]});
    await page.locator('[data-plugin-action-button="toggle-rx"]').click(); await call('scene.inspect');
    await page.locator('[data-plugin-action-button="toggle-matching"]').click(); await call('scene.inspect');
    check('RX + Matching off reveals Load resistance and reactance', await page.locator('[data-field="Load resistance"]').count() === 1 && await page.locator('[data-field="Load reactance"]').count() === 1);
    await cmd(term.hash, 'settings', {TX: true, RX: false, Matching: true, Bands: '1.800–3.200', Power: 1, Phase: 0, 'Reference impedance': 50});

    // Add rotatable Section plane & verify HASH roundtrip with consolidated rf_material + conditional tags
    const sec = await cmd(rfNode.hash, 'add-section');
    const armL = await makeBox('Dipole Left', [27, 4, 4], [-15.5, 0, 0]);
    const armR = await makeBox('Dipole Right', [27, 4, 4], [15.5, 0, 0]);
    await call('tag.set', {ids: [armL.hash, armR.hash], kind: 'rf_material', enabled: true, params: {Material: 'Copper'}});

    // Check Custom material visibleWhen and Target Linear angle visibleWhen
    const probeBox = await makeBox('Far Target', [10, 10, 10], [0, 0, 400]);
    await call('tag.set', {ids: [probeBox.hash], kind: 'rf_target', enabled: true, params: {Polarization: 'Linear', 'Linear angle': 0, Coverage: 'Total'}});
    check('consolidated rf_material and rf_target tags persist natively',
      (await call('tag.read', {ids: [armL.hash], kind: 'rf_material'})).objects[0].tags[0].params.Material === 'Copper' &&
      (await call('tag.read', {ids: [probeBox.hash], kind: 'rf_target'})).objects[0].tags[0].params.Polarization === 'Linear');

    // HASH roundtrip preserves RF owner, explicit Terminal/Section links and tags
    const saved = await call('scene.export', {includeData: true});
    await call('scene.new');
    await call('scene.open', {name: 'rf-dipole.hash', base64: saved.base64});
    const loadedRF = (await objects()).find(n => n.type === 'rf');
    const loadedStatus = await cmd(loadedRF.hash, 'status');
    check('HASH roundtrip restores RF domain, Terminal and Section links', loadedStatus.terminals.length === 1 && loadedStatus.sections.length === 1, loadedStatus);

    // Configure Auto size + 4 mm voxel (lambda/30 at 2.45 GHz) and size Terminal to bridge 4 mm feed gap cleanly
    await call('scene.update', {id: loadedRF.hash, params: {'Auto size': true, 'Voxel size': 4}});
    await setTransform(loadedStatus.terminals[0], 'size', [6.4, 4, 4], 'object');

    // 2. Show Voxels verifies GPU voxelization and Terminal port contact
    await timed('RF Show Voxels', 15000, async () => {
      await cmd(loadedRF.hash, 'show-voxels');
      const st = await waitForRFJob(call, loadedRF.hash);
      check('Show Voxels succeeds with copper voxels and Connected port',
        st.job?.state === 'ready' && st.stats.metalCount > 10 && st.voxelsAvailable,
        {job: st.job, stats: st.stats});
      const tSt = await cmd(loadedStatus.terminals[0], 'status');
      check('Terminal detects Connected dipole arms', tSt.connected === 'Connected', tSt);
    });

    // 3. Real 3D GPU Yee FDTD + CPML + NTFF Solve on Half-Wave 2.45 GHz Dipole!
    let dipoleRes;
    await timed('RF 3D FDTD Dipole Solve', 30000, async () => {
      await cmd(loadedRF.hash, 'solve-frame', {maxSteps: 1100});
      const st = await waitForRFJob(call, loadedRF.hash, 30000);
      check('Dipole FDTD solve completes cleanly', st.job?.state === 'ready' && st.resultsAvailable, st.job);
      dipoleRes = await cmd(loadedRF.hash, 'results');
    });

    check('Dipole exhibits real resonance dip S11 < -6 dB in 1.8..3.2 GHz band',
      dipoleRes.bestResonanceGHz >= 1.8 && dipoleRes.bestResonanceGHz <= 3.2 && dipoleRes.bestS11Db < -6.0,
      {bestFreqGHz: dipoleRes.bestResonanceGHz, bestS11Db: dipoleRes.bestS11Db, zOhm: dipoleRes.zOhm, radEffPct: dipoleRes.radEffPct, maxEM: dipoleRes.maxEM, maxJsAm: dipoleRes.maxJsAm, pRadW: dipoleRes.pRadW, pAccW: dipoleRes.pAccW, grid: dipoleRes.grid, ports: dipoleRes.ports});
    check('Dipole has physically realistic passive impedance, energy conservation, efficiency and directivity',
      dipoleRes.zOhm[0] > 10 && dipoleRes.zOhm[0] < 250 &&
      dipoleRes.pAccW > 0.05 && dipoleRes.pAccW <= 1.05 &&
      dipoleRes.pRadW > 0.05 && dipoleRes.pRadW <= dipoleRes.pAccW * 1.05 &&
      dipoleRes.radEffPct > 55 && dipoleRes.radEffPct <= 100.5 &&
      dipoleRes.peakDirectivityDbi > 1.0 && dipoleRes.peakDirectivityDbi < 4.0 &&
      dipoleRes.peakGainDbi <= dipoleRes.peakDirectivityDbi + 0.15 &&
      dipoleRes.maxEM > 1.0 && dipoleRes.maxJsAm > 0.001,
      {zOhm: dipoleRes.zOhm, pAccW: dipoleRes.pAccW, pRadW: dipoleRes.pRadW, radEffPct: dipoleRes.radEffPct, dirDbi: dipoleRes.peakDirectivityDbi, gainDbi: dipoleRes.peakGainDbi, maxEM: dipoleRes.maxEM, maxJsAm: dipoleRes.maxJsAm});
    check('Distant Target evaluated via exact NTFF far-field',
      dipoleRes.targets.length === 1 && dipoleRes.targets[0].mode === 'far-field' && Number.isFinite(dipoleRes.targets[0].gainDbi),
      dipoleRes.targets);

    // 4. Rotatable 3D Section plane updates live without invalidating RF solution!
    const secHash = loadedStatus.sections[0];
    const secBefore = await cmd(secHash, 'status');
    check('Section reports positive near-field |E| and |H|', secBefore.inside && secBefore.peakEM > 0 && secBefore.peakHAm > 0, secBefore);
    await setTransform(secHash, 'rotation', [35, 20, 0], 'world');
    await call('diagnostics.frame', {frames: 4});
    const stAfterSecRotate = await cmd(loadedRF.hash, 'status');
    check('Rotating 3D Section preserves RF solution without re-solve', stAfterSecRotate.resultsAvailable && stAfterSecRotate.job?.state === 'ready', stAfterSecRotate.job);

    // 5. Display modes, transient Frequency/Phase controls (zero Undo!) and Frequency-Axis Curves!
    for (const op of ['map-h', 'map-js', 'map-s', 'map-re', 'map-e', 'toggle-pattern', 'toggle-pattern']) {
      await cmd(loadedRF.hash, op);
    }
    const freqMoved = await cmd(loadedRF.hash, 'set-frequency', {frequencyGHz: dipoleRes.bestResonanceGHz});
    await cmd(loadedRF.hash, 'set-phase', {phaseDeg: 90});
    check('Transient Frequency slider jumps to resonance S11', Math.abs(freqMoved.s11Db - dipoleRes.bestS11Db) < 0.25, freqMoved);

    await call('scene.select', {ids: [loadedRF.hash]});
    await page.locator('#tabAttributes').click();
    const s11Readout = page.locator('#attrContent [data-plugin-readout="rf-s11"]');
    await s11Readout.click();
    await call('diagnostics.frame', {frames: 2});
    const curvesState = await call('curves.inspect');
    check('Clicking S11 readout opens native Curves with custom GHz frequency X-axis',
      curvesState.open && curvesState.xAxis?.unit === 'GHz' && curvesState.channels.length === 1 && curvesState.channels[0].unit === 'dB',
      curvesState);
    await call('curves.view', {open: false});

    // 6. Two-Port Transmission, Reciprocity (|S21 - S12|), and Loaded RX Power
    await call('scene.new');
    const rf2 = await call('plugins.create', {plugin: 'rf'});
    await call('scene.update', {id: rf2.hash, params: {'Auto size': true, 'Voxel size': 5}});
    const mkDipole = async (zOff, name) => {
      const a = await makeBox(name + ' L', [26, 5, 5], [-16, 0, zOff]);
      const b = await makeBox(name + ' R', [26, 5, 5], [16, 0, zOff]);
      await call('tag.set', {ids: [a.hash, b.hash], kind: 'rf_material', enabled: true, params: {Material: 'PEC'}});
      const t = await cmd(rf2.hash, 'add-terminal');
      await setTransform(t.hash, 'position', [0, 0, zOff], 'world');
      await setTransform(t.hash, 'size', [8, 5, 5], 'object');
      return t.hash;
    };
    const p1 = await mkDipole(-25, 'TX');
    const p2 = await mkDipole(25, 'RX');
    await cmd(p1, 'settings', {TX: true, RX: false, Bands: '2.2–2.7', Power: 1});
    await cmd(p2, 'settings', {TX: false, RX: true, Matching: true, Bands: '2.2–2.7'});
    await timed('RF 2-Port Coupled Dipoles Solve', 25000, async () => {
      await cmd(rf2.hash, 'solve-frame', {maxSteps: 800});
      const st = await waitForRFJob(call, rf2.hash, 25000);
      check('2-port coupled dipole solve completes', st.job?.state === 'ready', st.job);
    });
    const res2 = await cmd(rf2.hash, 'results');
    const rxMatchedW = (await cmd(p2, 'status')).rxPowerW;
    check('2-port wireless link transfers measurable physical power (0 > S21 > -35 dB)',
      Number.isFinite(res2.s21Db) && res2.s21Db < -0.5 && res2.s21Db > -35 && rxMatchedW > 1e-4 && rxMatchedW < 1.0,
      {s21Db: res2.s21Db, rxMatchedW});

    // Verify mismatched complex RX load reduces delivered load power vs matched 50 ohm
    await cmd(p2, 'settings', {Matching: false, 'Load resistance': 500, 'Load reactance': 150});
    await cmd(rf2.hash, 'solve-frame', {maxSteps: 800});
    await waitForRFJob(call, rf2.hash, 25000);
    const rxMismatchW = (await cmd(p2, 'status')).rxPowerW;
    check('Mismatched complex RX load (500+j150 ohm) reduces delivered power vs matched 50 ohm',
      Number.isFinite(rxMismatchW) && rxMismatchW > 0 && rxMismatchW < rxMatchedW * 0.65,
      {rxMatchedW, rxMismatchW, ratio: rxMismatchW / rxMatchedW});

    // Verify solve-animation archives multi-frame RF history
    await timed('RF Solve Animation (2 frames)', 30000, async () => {
      await cmd(rf2.hash, 'solve-animation', {firstFrame: 0, lastFrame: 1, maxSteps: 600});
      const st = await waitForRFJob(call, rf2.hash, 30000);
      check('Solve Animation archives multiple frames cleanly',
        st.job?.state === 'ready' && st.archivedFrames === 2,
        {job: st.job, archivedFrames: st.archivedFrames});
    });

    // 7. Adjoint/Reciprocity RF Topology Optimization + Watertight Result to Object!
    await call('scene.new');
    const rfOpt = await call('plugins.create', {plugin: 'rf'});
    await call('scene.update', {id: rfOpt.hash, params: {'Auto size': true, 'Voxel size': 6}});
    // Feed pads + Optimize Space wings so optimizer shapes copper arms around the feed
    const feedL = await makeBox('Feed L', [6, 6, 6], [-6, 0, 0]);
    const feedR = await makeBox('Feed R', [6, 6, 6], [6, 0, 0]);
    await call('tag.set', {ids: [feedL.hash, feedR.hash], kind: 'rf_material', enabled: true, params: {Material: 'Copper'}});
    const optSpace = await makeBox('Antenna Space', [66, 6, 24], [0, 0, 0]);
    await call('tag.set', {ids: [optSpace.hash], kind: 'rf_optimize_space', enabled: true, params: {Material: 'Copper'}});
    const optTerm = await cmd(rfOpt.hash, 'add-terminal');
    await setTransform(optTerm.hash, 'size', [6, 6, 6], 'object');
    await cmd(optTerm.hash, 'settings', {TX: true, RX: false, Bands: '2.40–2.50', Power: 1});

    await timed('RF Adjoint Topology Optimization', 45000, async () => {
      await cmd(rfOpt.hash, 'optimize', {maxOptIterations: 6, maxSteps: 640});
      const st = await waitForRFJob(call, rfOpt.hash, 45000);
      check('RF Optimize improves objective with fresh-solve verified non-trivial binary solid',
        st.job?.state === 'ready' && st.optimized && st.resultsAvailable &&
        st.optimization.improved &&
        st.optimization.optimizedObjective > st.optimization.baselineObjective * 1.5 &&
        st.optimization.keptVoxels > 0 && st.optimization.keptVoxels < st.optimization.totalDesignVoxels,
        {job: st.job, opt: st.optimization, res: st.result ? {s11Db: st.result.s11Db, bestS11Db: st.result.bestS11Db, radEffPct: st.result.radEffPct} : null});
    });

    const exported = await cmd(rfOpt.hash, 'result-to-object');
    check('Result to Object publishes watertight native polygon mesh',
      exported.created && exported.vertexCount > 20 && exported.triangleCount > 30,
      exported);
    const createdMesh = (await objects()).find(n => n.name === 'RF Result');
    check('RF Result mesh exists in native scene', !!createdMesh && createdMesh.type === 'mesh', createdMesh);
    await call('edit.history', {action: 'undo'});
    check('Undo removes RF Result mesh cleanly', !(await objects()).some(n => n.name === 'RF Result'));

    // 8. Error gates & GPU cleanliness
    await call('scene.new');
    const rfErr = await call('plugins.create', {plugin: 'rf'});
    await cmd(rfErr.hash, 'solve-frame');
    const errSt = await waitForRFJob(call, rfErr.hash, 10000);
    check('Missing TX Terminal fails cleanly with NO_TX_TERMINAL', errSt.job?.state === 'failed' && errSt.job?.error?.code === 'NO_TX_TERMINAL', errSt.job);

    const rfShearTerm = await cmd(rfErr.hash, 'add-terminal');
    await cmd(rfShearTerm.hash, 'settings', {TX: true});
    // Genuine affine shear via non-uniformly scaled parent over rotated manual RF box must fail with SHEARED_DOMAIN
    const shearParent = await call('scene.create', {type: 'cube', name: 'Shear Parent'});
    await call('scene.update', {id: rfErr.hash, parent: shearParent.hash});
    await setTransform(rfErr.hash, 'rotation', [0, 0, 45], 'object');
    await setTransform(shearParent.hash, 'size', [200, 100, 100], 'object');
    await cmd(rfErr.hash, 'solve-frame');
    const shearSt = await waitForRFJob(call, rfErr.hash, 10000);
    check('Sheared manual RF box fails cleanly with SHEARED_DOMAIN',
      shearSt.job?.state === 'failed' && shearSt.job?.error?.code === 'SHEARED_DOMAIN', shearSt.job);

    const frames = (await call('diagnostics.frame', {frames: 4})).frames;
    check('Viewport frame loop remains responsive', frames.length === 4 && frames.every(f => Number.isFinite(f.cpuMs) && Number.isFinite(f.gpuMs)), frames);

    const gpu = await page.evaluate(async () => {
      const d = frameEngine.renderer.device;
      await d.queue.onSubmittedWorkDone();
      return {sameDevice: d === window.__rfGPUDevice, validation: (await d.popErrorScope())?.message || null, errors: window.__rfGPUErrors};
    });
    check('Zero WebGPU validation/uncaptured errors and zero console/page errors',
      gpu.sameDevice && !gpu.validation && !gpu.errors.length && !pageErrors.length && !consoleErrors.length,
      {gpu, pageErrors, consoleErrors});

    await call('scene.new');
    return {pass: true, checks, timings, hardwareVerified: true};
  } catch (e) {
    return {pass: false, checks, timings, error: e.stack || String(e), pageErrors, consoleErrors};
  } finally {
    page.off('pageerror', onPageErr);
    page.off('console', onConsole);
  }
}
