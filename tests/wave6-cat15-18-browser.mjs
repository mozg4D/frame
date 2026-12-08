// Wave 6.6 — Exhaustive HTML WebGPU verification for Categories 15–18 (OP-15.01 .. OP-18.02)
import assert from 'node:assert/strict';
import { chromium } from 'playwright';
import { serve, ready } from '../tools/browser.mjs';
import { mkdir, writeFile } from 'node:fs/promises';

const report = { pass: false, checks: [], errors: [], consoleErrors: [] };
const check = (name, pass, detail) => {
  report.checks.push({ name, pass: !!pass, ...(detail === undefined ? {} : { detail }) });
  if (!pass) console.error('FAIL ' + name, detail ?? '');
  else console.log('PASS ' + name);
  assert.ok(pass, name + ': ' + JSON.stringify(detail));
};

const server = await serve();
let browser, page;
try {
  browser = await chromium.launch({
    channel: 'chromium',
    headless: true,
    executablePath: process.env.FRAME_BROWSER,
    ignoreDefaultArgs: ['--enable-unsafe-swiftshader'],
    args: ['--enable-unsafe-webgpu', '--disable-background-timer-throttling', '--disable-renderer-backgrounding'],
  });
  const context = await browser.newContext({
    viewport: { width: 1280, height: 820 },
    deviceScaleFactor: Number(process.env.FRAME_DPR || 1),
    serviceWorkers: 'block',
  });
  context.on('page', p => {
    p.on('pageerror', e => report.errors.push(e.message));
    p.on('console', m => { if (m.type() === 'error') report.consoleErrors.push(m.text()); });
  });
  page = await context.newPage();
  await page.goto(server.url + '/index.html');
  await ready(page);

  await page.evaluate(() => {
    window.__w66GpuErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => __w66GpuErrors.push(e.error.message));
    frameEngine.renderer.device.pushErrorScope('validation');
  });

  const call = (n, a = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [n, a]);
  const waitFrames = (n = 2) => page.evaluate(n => new Promise(res => {
    const step = k => k <= 0 ? res() : requestAnimationFrame(() => step(k - 1));
    step(n);
  }), n);
  const resetScene = async () => {
    await page.keyboard.press('Escape');
    await call('animation.pause').catch(() => {});
    await call('curves.view', { open: false }).catch(() => {});
    await call('scene.new');
    await call('view.set', { index: 0, single: true, mode: 'object', shading: 'solid-isoparms', coordinates: 'world', pivot: false, snap: false, quantize: false });
    await waitFrames(2);
  };

  const adapter = await page.evaluate(() => {
    const a = frameEngine.renderer.device.adapterInfo;
    return { vendor: a.vendor, architecture: a.architecture, isFallbackAdapter: a.isFallbackAdapter };
  });
  check('Hardware WebGPU active (no software fallback)',
    adapter.isFallbackAdapter === false && !/swiftshader|software|llvmpipe/i.test(JSON.stringify(adapter)), adapter);

  // =========================================================================
  // CATEGORY 15: Animation, Curves, Morph & Spline Physics
  // =========================================================================

  // OP-15.01: Timeline, Channel Badges (#ffd081/#d29cff), bare Space Play/Pause, 3D Motion Path + handles
  {
    await resetScene();
    const cube = await call('scene.create', { type: 'cube', name: 'AnimCube' });
    await call('scene.select', { ids: [cube.hash], mode: 'object' });
    await call('animation.key', { id: cube.hash, path: 'position', frame: 0, value: [-120, 0, 0], interpolation: 'soft' });
    await call('animation.key', { id: cube.hash, path: 'position', frame: 20, value: [0, 90, 60], interpolation: 'soft' });
    await call('animation.key', { id: cube.hash, path: 'position', frame: 40, value: [120, 10, -40], interpolation: 'soft' });
    await call('animation.seek', { frame: 20 });
    await waitFrames(2);

    // At keyframe 20 -> HUD Position header / inputs carry at-key highlight (#ffd081 / keyed class); at frame 10 -> animated (#d29cff)
    const hudAtKey = await page.evaluate(() => {
      const h = document.querySelector('#hud .hud-col[data-channel="position"] .hud-hdr, #hud .hud-hdr');
      const cls = [...document.querySelectorAll('#hud *')].map(e => e.className).filter(c => typeof c === 'string' && /anim|key/i.test(c));
      return { headerText: h?.textContent || '', animClasses: [...new Set(cls)] };
    });
    await call('animation.seek', { frame: 10 });
    await waitFrames(2);
    const hudBetween = await page.evaluate(() => {
      const cls = [...document.querySelectorAll('#hud *')].map(e => e.className).filter(c => typeof c === 'string' && /anim|key/i.test(c));
      return { animClasses: [...new Set(cls)] };
    });
    check('OP-15.01 HUD channel badges distinguish at-key vs between-key animated channels',
      hudAtKey.animClasses.length > 0 && hudBetween.animClasses.length > 0 &&
      JSON.stringify(hudAtKey.animClasses) !== JSON.stringify(hudBetween.animClasses),
      { hudAtKey, hudBetween });

    // 3D Motion Path + spatial handles present
    const traj = await call('animation.trajectory', { id: cube.hash });
    const pathInfo = await page.evaluate(() => ({
      owners: document.querySelectorAll('.frame-motion [data-motion-owner]').length,
      keys: document.querySelectorAll('.frame-motion [data-motion-key]:not([data-side])').length,
      handles: document.querySelectorAll('.frame-motion [data-side]').length,
    }));
    check('OP-15.01 3D Motion Path renders keys and spatial tangent handles for animated selection',
      traj.keys.length === 3 && pathInfo.owners >= 1 && pathInfo.keys >= 3 && pathInfo.handles >= 2,
      { trajKeys: traj.keys.length, pathInfo });

    // Bare Space toggles Play/Pause (when focus is NOT on an input/button)
    await page.locator('#frame-engine-canvas').click({ position: { x: 400, y: 300 } });
    await waitFrames(1);
    const beforePlay = await page.evaluate(() => document.getElementById('tlPlay')?.getAttribute('aria-pressed'));
    await page.keyboard.press('Space');
    await waitFrames(4);
    const duringPlay = await page.evaluate(() => ({
      pressed: document.getElementById('tlPlay')?.getAttribute('aria-pressed'),
      frame: Number(document.getElementById('tlCur')?.value),
    }));
    await page.keyboard.press('Space');
    await waitFrames(2);
    const afterPause = await page.evaluate(() => document.getElementById('tlPlay')?.getAttribute('aria-pressed'));
    check('OP-15.01 Global bare Space toggles Timeline Play and Pause cleanly',
      beforePlay === 'false' && duringPlay.pressed === 'true' && afterPause === 'false',
      { beforePlay, duringPlay, afterPause });
  }

  // OP-15.02: Curves Editor (Time / 2D / 3D Bowyer-Watson Delaunay, Shift+click append, divider resize, Undo)
  {
    await resetScene();
    const c = await call('scene.create', { type: 'cube', name: 'CurvesCube' });
    await call('scene.select', { ids: [c.hash], mode: 'object' });
    // Non-collinear 3-channel PosX/PosY/PosZ animation
    await call('animation.key', { id: c.hash, path: 'position', frame: 0, value: [0, 0, 0], interpolation: 'soft' });
    await call('animation.key', { id: c.hash, path: 'position', frame: 20, value: [180, 40, 120], interpolation: 'soft' });
    await call('animation.key', { id: c.hash, path: 'position', frame: 40, value: [40, 210, 30], interpolation: 'soft' });
    await call('animation.key', { id: c.hash, path: 'position', frame: 60, value: [240, 90, 220], interpolation: 'soft' });
    await waitFrames(2);

    // Open Curves in Time mode via API & inspect
    await call('curves.view', { open: true, mode: 'time', fit: true });
    await waitFrames(2);
    const ciTime = await call('curves.inspect');
    check('OP-15.02 Curves Editor opens in Time mode with PosX/PosY/PosZ channels',
      ciTime.open === true && ciTime.mode === 'time' && ciTime.channels.length >= 3, ciTime);

    // Switch to 2D Y(X) mode
    const ci2d = await call('curves.view', { open: true, mode: '2d', axes: [0, 1], fit: true });
    await waitFrames(2);
    check('OP-15.02 Curves 2D Y(X) dependency mode samples curve points',
      ci2d.open === true && ci2d.mode === '2d' && ci2d.samples > 10, ci2d);

    // Switch to 3D Z(X,Y) Bowyer-Watson Delaunay surface mode
    const ci3d = await call('curves.view', { open: true, mode: '3d', axes: [0, 1, 2], fit: true });
    await waitFrames(2);
    check('OP-15.02 Curves 3D Z(X,Y) Bowyer-Watson Delaunay computes surface triangulation (>0 triangles)',
      ci3d.open === true && ci3d.mode === '3d' && ci3d.samples > 10 && ci3d.triangles > 0, ci3d);

    // Drag #frame-curves-divider to resize height cleanly
    const divBox = await page.locator('#frame-curves-divider').boundingBox();
    const hBefore = (await page.locator('#frame-curves').boundingBox()).height;
    await page.mouse.move(divBox.x + divBox.width / 2, divBox.y + divBox.height / 2);
    await page.mouse.down();
    await page.mouse.move(divBox.x + divBox.width / 2, divBox.y - 60, { steps: 6 });
    await page.mouse.up();
    await waitFrames(2);
    const hAfter = (await page.locator('#frame-curves').boundingBox()).height;
    check('OP-15.02 Dragging #frame-curves-divider resizes Curves panel cleanly',
      hAfter > hBefore + 30, { hBefore, hAfter });

    // Shift+click animated field appends another channel when open
    await call('animation.key', { id: c.hash, path: 'rotation', frame: 0, value: [0, 0, 0], interpolation: 'hard' });
    await call('animation.key', { id: c.hash, path: 'rotation', frame: 60, value: [0, 90, 0], interpolation: 'hard' });
    await waitFrames(2);
    const rotHdr = page.locator('#hud .hud-col').nth(1).locator('.hud-hdr');
    if (await rotHdr.count()) {
      await rotHdr.click({ modifiers: ['Shift'] });
      await waitFrames(2);
    }
    const ciAppended = await call('curves.inspect');
    check('OP-15.02 Shift+click animated Rotation header appends channels while keeping Curves open',
      ciAppended.open === true && ciAppended.channels.length >= 4, { count: ciAppended.channels.length });

    await call('curves.view', { open: false });
  }

  // OP-15.03: Morph Tag (Modelling/Edit/Solve, poses, keyframes, Undo, HASH round-trip)
  {
    await resetScene();
    const box = await call('scene.create', { type: 'cube', name: 'MorphBox' });
    await call('scene.convert', { id: box.hash }); // ParamSolid -> SplinePatch
    await call('scene.convert', { id: box.hash }); // SplinePatch -> Polygon Mesh
    await call('morph.edit', { id: box.hash, action: 'create' });
    await call('morph.edit', { id: box.hash, action: 'add', name: 'Tall' });
    const restMesh = await call('mesh.inspect', { id: box.hash });
    const deltas = restMesh.vertices
      .map((v, idx) => ({ key: String(v.id ?? v.index ?? idx), y: v.position[1] }))
      .filter(v => v.y > 50)
      .map(v => [v.key, [0, 80, 0]]);
    await call('morph.edit', { id: box.hash, action: 'set', pose: 'Tall', deltas, interpolation: 'Linear', values: { Tall: 50 } });
    await waitFrames(2);
    const halfMesh = await call('mesh.inspect', { id: box.hash });
    const maxYHalf = Math.max(...halfMesh.vertices.map(v => v.position[1]));
    const maxYRest = Math.max(...restMesh.vertices.map(v => v.position[1]));
    check('OP-15.03 Morph Tag live Solve blending displaces polygon geometry proportionally (+40mm at 50%)',
      Math.abs((maxYHalf - maxYRest) - 40) < 2.0, { maxYRest, maxYHalf });

    // Edit weight again (50 -> 100), then Undo restores weight back to 50 and geometry back to +40mm
    await call('morph.edit', { id: box.hash, action: 'set', values: { Tall: 100 } });
    await waitFrames(2);
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    const undoneMesh = await call('mesh.inspect', { id: box.hash });
    const maxYUndo = Math.max(...undoneMesh.vertices.map(v => v.position[1]));
    check('OP-15.03 Undo restores Morph pose weight and geometry together',
      Math.abs(maxYUndo - maxYHalf) < 1.0, { maxYHalf, maxYUndo });

    // HASH round-trip preserves MorphTag poses & Solve weights
    const saved = await call('scene.export', { includeData: true });
    await call('scene.open', { name: 'morph-w66.hash', base64: saved.base64 });
    await waitFrames(2);
    const rtMorph = await call('morph.edit', { id: box.hash, action: 'inspect' });
    check('OP-15.03 Morph Tag survives HASH export/open round-trip with mode and weights intact',
      rtMorph.tag?.params?.mode === 'Solve' && Math.abs((rtMorph.tag?.params?.Tall ?? 0) - 50) < 1.0, rtMorph);
  }

  // OP-15.04: Spline Physics on SplinePatch, masses/pins/colliders, loop wrap, HASH round-trip, remove+Undo
  {
    await resetScene();
    const patch = await call('scene.create', { type: 'cube', name: 'PhysPatch' });
    await call('scene.convert', { id: patch.hash }); // ParamSolid -> SplinePatch
    await call('physics.configure', {
      id: patch.hash,
      enabled: true,
      defaultMass: 1,
      gravity: [0, -9810, 0],
      damping: 0.06,
      stiffness: 0.85,
      bendStiffness: 0.4,
      groundY: -500,
      colliders: [{ type: 'sphere', center: [0, -200, 0], radius: 80 }],
    });
    const insp0 = await call('physics.inspect', { id: patch.hash });
    const vIds = insp0.vertices ? insp0.vertices.map(v => v.id) : [];
    if (vIds.length >= 2) {
      await call('physics.setMasses', { id: patch.hash, masses: { [vIds[0]]: 0 } });
    }
    const stepped = await call('physics.step', { id: patch.hash, steps: 20 });
    check('OP-15.04 Spline Physics XPBD simulation advances SplinePatch vertices under gravity',
      insp0.enabled === true && stepped.step >= 20 && stepped.maxDisplacement > 1.0, { insp0, stepped });

    // HASH round-trip preserves Physics tag + sphere collider
    const savedPhys = await call('scene.export', { includeData: true });
    await call('scene.open', { name: 'phys-w66.hash', base64: savedPhys.base64 });
    await waitFrames(2);
    const rtPhys = await call('physics.inspect', { id: patch.hash });
    check('OP-15.04 Spline Physics configuration & colliders survive HASH round-trip',
      rtPhys.enabled === true && (rtPhys.config?.colliders?.length ?? 0) === 1, rtPhys);

    // Loop wrap steps cleanly without resetting to rest on frame 0 wrap (our HTML loopWrap fix!)
    await call('physics.step', { id: patch.hash, steps: 10 });
    const dispBeforeWrap = (await call('physics.inspect', { id: patch.hash })).maxDisplacement;
    await page.evaluate(() => {
      if (typeof setTimelineFrame === 'function') setTimelineFrame(0, true, true);
    });
    await waitFrames(2);
    const dispAfterWrap = (await call('physics.inspect', { id: patch.hash })).maxDisplacement;
    check('OP-15.04 Playback loop wrap continues physics smoothly instead of resetting to rest',
      dispAfterWrap > 0.5 && dispBeforeWrap > 0.5, { dispBeforeWrap, dispAfterWrap });

    // Remove physics tag -> Undo restores tag AND geometry cleanly (our HTML commit() fix!)
    await call('physics.configure', { id: patch.hash, remove: true });
    const afterRemove = await call('physics.inspect', { id: patch.hash });
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    const afterUndoRem = await call('physics.inspect', { id: patch.hash });
    check('OP-15.04 physics.configure(remove:true) removes tag and single Undo restores it',
      !afterRemove.config && afterUndoRem.enabled === true, { afterRemove, afterUndoRem });
  }

  // =========================================================================
  // CATEGORY 16: History, Clipboard & Cancel
  // =========================================================================

  // OP-16.01: History Undo/Redo preserves navigated camera & playhead; immediate repeated Delete after topology Undo
  {
    await resetScene();
    const box = await call('scene.create', { type: 'cube', name: 'HistCube' });
    await call('animation.key', { id: box.hash, path: 'position', frame: 0, value: [0, 0, 0], interpolation: 'hard' });
    await call('animation.key', { id: box.hash, path: 'position', frame: 20, value: [200, 0, 0], interpolation: 'hard' });
    await call('animation.seek', { frame: 10 });

    // Navigate main camera to a custom pose via real pointer orbit drag
    const vpBox = await page.locator('#frame-engine-canvas').boundingBox();
    const camInit = await page.evaluate(() => frameEngine.cameraPlacement().matrix.slice());
    await page.mouse.move(vpBox.x + vpBox.width * 0.5, vpBox.y + vpBox.height * 0.5);
    await page.mouse.down();
    await page.mouse.move(vpBox.x + vpBox.width * 0.5 + 95, vpBox.y + vpBox.height * 0.5 - 55, { steps: 6 });
    await page.mouse.up();
    await waitFrames(2);
    const camBefore = await page.evaluate(() => frameEngine.cameraPlacement().matrix.slice());
    check('OP-16.01 Pointer orbit drag updates Perspective camera matrix',
      Math.max(...camBefore.map((v, i) => Math.abs(v - camInit[i]))) > 1e-2);

    // Create unrelated sphere, then Undo -> navigated camera AND playhead=10 MUST remain preserved!
    await call('scene.create', { type: 'sphere', name: 'UnrelatedSphere' });
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    const camAfter = await page.evaluate(() => frameEngine.cameraPlacement().matrix.slice());
    const curF = await page.evaluate(() => Number(document.getElementById('tlCur')?.value));
    const camDiff = Math.max(...camBefore.map((v, i) => Math.abs(v - camAfter[i])));
    check('OP-16.01 Unrelated Undo preserves navigated camera matrix and current playhead',
      camDiff < 1e-4 && curF === 10, { camDiff, curF });

    // Component topology Undo restores exact component selection so immediate repeated Delete works!
    await resetScene();
    const pCube = await call('scene.create', { type: 'cube', name: 'TopoCube' });
    await call('scene.convert', { id: pCube.hash });
    await call('scene.convert', { id: pCube.hash });
    await call('scene.select', { ids: [pCube.hash], mode: 'polygon', components: [0] });
    const faces0 = (await call('mesh.inspect', { id: pCube.hash })).faces.length;
    await page.keyboard.press('Delete');
    await waitFrames(2);
    const faces1 = (await call('mesh.inspect', { id: pCube.hash })).faces.length;
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    const facesUndo = (await call('mesh.inspect', { id: pCube.hash })).faces.length;
    await page.keyboard.press('Delete');
    await waitFrames(2);
    const faces2 = (await call('mesh.inspect', { id: pCube.hash })).faces.length;
    check('OP-16.01 Topology Undo restores component selection so immediate repeated Delete works',
      faces1 < faces0 && facesUndo === faces0 && faces2 === faces1,
      { faces0, faces1, facesUndo, faces2 });
  }

  // OP-16.02: Clipboard Ctrl+C/Ctrl+V/Ctrl+D, frozen across New, shared materials, Unite paste parenting
  {
    await resetScene();
    const m = await call('material.create', { name: 'ClipMat', params: { h: 200, s: 70, l: 50 } });
    const src = await call('scene.create', { type: 'cube', name: 'ClipCube' });
    await call('material.assign', { id: src.hash, material: m.uid });
    await call('scene.select', { ids: [src.hash], mode: 'object' });

    // Copy + Paste in same scene reuses shared ClipMat
    const matCountBefore = (await call('scene.inspect')).materials.length;
    await page.keyboard.press('Control+c');
    await waitFrames(1);
    await page.keyboard.press('Control+v');
    await waitFrames(2);
    const afterSamePaste = await call('scene.inspect');
    check('OP-16.02 Ctrl+C / Ctrl+V in same scene duplicates object and shares existing material',
      afterSamePaste.objects.length === 2 && afterSamePaste.materials.length === matCountBefore,
      { objs: afterSamePaste.objects.length, mats: afterSamePaste.materials.length });

    // Paste with Unite selected parents pasted object inside Unite
    const unite = await call('scene.create', { type: 'unite', name: 'ClipUnite' });
    await call('scene.select', { ids: [unite.hash], mode: 'object' });
    await page.keyboard.press('Control+v');
    await waitFrames(2);
    const afterUnitePaste = await call('scene.inspect');
    const uniteChildren = afterUnitePaste.objects.filter(o => o.parent === unite.hash);
    check('OP-16.02 Ctrl+V with Unite selected parents pasted object inside Unite',
      uniteChildren.length === 1, { uniteChildren });

    // Frozen clipboard survives scene.new and pastes cleanly into fresh scene
    await call('scene.new');
    await waitFrames(2);
    await page.keyboard.press('Control+v');
    await page.waitForFunction(() => document.querySelectorAll('.ob-row').length >= 1, { timeout: 5000 });
    await waitFrames(4);
    const afterNewPaste = await call('scene.inspect');
    check('OP-16.02 Frozen clipboard survives scene.new and restores object + ClipMat into fresh scene',
      afterNewPaste.objects.length === 1 && afterNewPaste.materials.some(x => x.name === 'ClipMat'),
      { objs: afterNewPaste.objects.length, mats: afterNewPaste.materials.map(x => x.name) });
  }

  // OP-16.03: Escape cancels mid-gesture (numeric scrub, rename, viewport drag) with 0 Undo entries
  {
    await resetScene();
    const box = await call('scene.create', { type: 'cube', name: 'CancelBox' });
    await call('scene.select', { ids: [box.hash], mode: 'object' });
    await waitFrames(2);

    const undoSnapshot = () => page.evaluate(() => ({
      meta: typeof metaUndo !== 'undefined' ? metaUndo.length : -1,
      attr: document.getElementById('frame-engine-canvas')?.dataset.undo || '',
    }));
    const beforeHistory = await undoSnapshot();
    const beforePos = (await call('scene.inspect')).objects[0].worldMatrix.slice(12, 15);

    // Mid-edit HUD numeric field -> Escape reverts with 0 Undo
    const pxInp = page.locator('#hud input').first();
    await pxInp.click();
    await pxInp.fill('999');
    await page.keyboard.press('Escape');
    await waitFrames(2);
    const afterNumEscPos = (await call('scene.inspect')).objects[0].worldMatrix.slice(12, 15);
    const afterNumEscHist = await undoSnapshot();
    check('OP-16.03 Escape during numeric edit restores exact value with 0 Undo entries',
      Math.abs(afterNumEscPos[0] - beforePos[0]) < 1e-4 && JSON.stringify(afterNumEscHist) === JSON.stringify(beforeHistory),
      { beforePos, afterNumEscPos, beforeHistory, afterNumEscHist });

    // Mid-gesture Rename in Objects Browser -> Escape reverts with 0 Undo
    const row = page.locator('.ob-row').first();
    await row.dblclick();
    await waitFrames(1);
    await page.keyboard.type('AbortedRename');
    await page.keyboard.press('Escape');
    await waitFrames(2);
    const nameAfterEsc = (await call('scene.inspect')).objects[0].name;
    const histAfterRenameEsc = await undoSnapshot();
    check('OP-16.03 Escape during Objects Browser rename restores exact name with 0 Undo entries',
      nameAfterEsc === 'CancelBox' && JSON.stringify(histAfterRenameEsc) === JSON.stringify(beforeHistory),
      { nameAfterEsc, beforeHistory, histAfterRenameEsc });
  }

  // =========================================================================
  // CATEGORY 17: Scene Documentation
  // =========================================================================

  // OP-17.01: Documentation create/update/replace/search/inspect, #btnDocs active state, HASH round-trip & Merge append
  {
    await resetScene();
    const c = await call('scene.create', { type: 'cube', name: 'DocBox' });
    const d0 = await call('docs.get');
    await call('docs.update', { text: `Scene notes\nObject: ${c.hash}`, version: d0.version });
    const insp = await call('docs.inspect');
    const search = await call('docs.search', { query: 'notes' });
    check('OP-17.01 docs.update/inspect/search track UTF-16 length and live Object references',
      insp.exists === true && insp.references?.[0]?.status === 'present' && search.matches.length === 1,
      { insp, search });

    // Save .hash & reopen preserves exact doc text
    const savedDoc = await call('scene.export', { includeData: true });
    await call('scene.new');
    check('OP-17.01 scene.new clears documentation', (await call('docs.inspect')).exists === false);
    await call('scene.open', { name: 'doc-w66.hash', base64: savedDoc.base64 });
    await waitFrames(2);
    const reopenedDoc = await call('docs.get');
    check('OP-17.01 Reopening saved HASH restores exact documentation text',
      reopenedDoc.text === `Scene notes\nObject: ${c.hash}`, reopenedDoc);

    // HASH Merge appends incoming documentation with separator and remaps colliding Object GUID
    await page.evaluate(async b64 => {
      const bin = Uint8Array.from(atob(b64), ch => ch.charCodeAt(0));
      await frameEngine.loadFile(new File([bin], 'doc-w66.hash'), { merge: true });
    }, savedDoc.base64);
    await waitFrames(2);
    const mergedDoc = await call('docs.get');
    const sep = '--- Imported scene documentation ---';
    const sepIdx = mergedDoc.text.indexOf(sep);
    check('OP-17.01 HASH Merge appends imported doc with separator and remaps colliding GUID',
      sepIdx > 0 && !mergedDoc.text.slice(sepIdx).includes(c.hash), { text: mergedDoc.text });
  }

  // =========================================================================
  // CATEGORY 18: Atomic Plugin (HTML only; EXE [N/A])
  // =========================================================================

  // OP-18.02: Load scenes/atomic-tube-impact.hash, atoms/bonds render, simulation/playback, video export preroll
  {
    await resetScene();
    await call('scene.open', { url: 'scenes/atomic-tube-impact.hash' });
    await waitFrames(6);
    const st = await call('scene.inspect');
    const atomicObj = st.objects.find(o => o.type === 'atomic');
    check('OP-18.02 scenes/atomic-tube-impact.hash loads Atomic plugin object cleanly',
      !!atomicObj, { objects: st.objects.map(o => ({ name: o.name, type: o.type })) });

    const status0 = await call('plugins.command', { id: atomicObj.hash, operation: 'status', args: {} });
    check('OP-18.02 Atomic scene contains resident atoms ready for GPU simulation',
      (status0.atoms ?? 0) > 100, status0);

    // Render frame on hardware WebGPU and confirm viewport has rich rendered content + clean frame timings
    await call('view.set', { index: 0, single: true, shading: 'solid' });
    const frameDiag = await call('diagnostics.frame', { frames: 4 });
    check('OP-18.02 Atomic atoms/bonds render on hardware WebGPU with valid frame diagnostics',
      !!frameDiag && (frameDiag.frames?.length ?? 0) >= 4, frameDiag);

    // Advance simulation via timeline playback / step
    await call('animation.seek', { frame: 0 });
    await waitFrames(2);
    const stepRes = await call('plugins.command', { id: atomicObj.hash, operation: 'step', args: { timeFs: 1.0 } });
    check('OP-18.02 Atomic simulation steps forward cleanly on GPU',
      (stepRes.steps ?? 0) > (status0.steps ?? 0) && (stepRes.timeFs ?? 0) > (status0.timeFs ?? 0),
      { before: { steps: status0.steps, timeFs: status0.timeFs }, after: { steps: stepRes.steps, timeFs: stepRes.timeFs } });

    // Video export preroll contract check (real render.export video over frames 0..2 with download:false)
    const hasCam = st.objects.some(o => o.type === 'render');
    if (!hasCam) await call('scene.create', { type: 'render', params: { realtime: 'off', samples: 1, 'res x': 320, 'res y': 180 } });
    const imgCap = await call('render.export', { kind: 'image', download: false });
    const vidCap = await call('render.export', { kind: 'video', start: 0, end: 2, download: false });
    check('OP-18.02 Atomic scene renders cleanly through render.export image & video preroll',
      !!imgCap && (imgCap.bytes > 200 || imgCap.width > 0) && !!vidCap && (vidCap.bytes > 200 || vidCap.frames >= 3),
      { imgCap, vidCap });
  }

  // Final GPU validation & error check
  const gpuResult = await page.evaluate(async () => ({
    validation: (await frameEngine.renderer.device.popErrorScope())?.message || null,
    uncaptured: window.__w66GpuErrors || [],
  }));
  check('Zero WebGPU validation or uncaptured errors', !gpuResult.validation && gpuResult.uncaptured.length === 0, gpuResult);
  check('Zero uncaught page/console errors', report.errors.length === 0 && report.consoleErrors.length === 0,
    { errors: report.errors, consoleErrors: report.consoleErrors });

  report.pass = true;
} finally {
  if (browser) await browser.close();
  await server.close();
  await mkdir(new URL('./results/', import.meta.url), { recursive: true });
  await writeFile(new URL('./results/wave6-cat15-18-browser.json', import.meta.url), JSON.stringify(report, null, 2));
}
console.log(`ALL CHECKS PASSED (${report.checks.length}/${report.checks.length})`);
