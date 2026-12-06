// Comprehensive WebGPU browser regression suite for gizmo, Coordinate Manager,
// Left+Right Look Around, detached in-scope popups, rotation horizon stability,
// multi-axis scale-to-0 roundtrip, Perspective ortho-synced quantization, and all object types.
import assert from 'node:assert/strict';
import {chromium} from 'playwright';
import {serve, ready} from '../tools/browser.mjs';
import {mkdir, writeFile} from 'node:fs/promises';

const headless = process.argv.includes('--headless') || !process.argv.includes('--headed');
const report = {pass: false, headless, checks: [], errors: [], consoleErrors: []};
const check = (name, ok, detail) => {
  report.checks.push({name, pass: !!ok, ...(detail === undefined ? {} : {detail})});
  assert.ok(ok, name + ': ' + JSON.stringify(detail));
};
const near = (a, b, eps = 1e-3) => Math.abs(a - b) <= eps;
const nearVec = (a, b, eps = 1e-3) => a.length === b.length && a.every((v, i) => Math.abs(v - b[i]) <= eps);

const server = await serve();
let browser, page;
try {
  browser = await chromium.launch({
    channel: 'chromium',
    headless,
    executablePath: process.env.FRAME_BROWSER,
    ignoreDefaultArgs: ['--enable-unsafe-swiftshader'],
    args: ['--enable-unsafe-webgpu', '--disable-background-timer-throttling', '--disable-renderer-backgrounding']
  });
  const context = await browser.newContext({
    viewport: {width: 1280, height: 860},
    deviceScaleFactor: Number(process.env.FRAME_DPR || 1),
    serviceWorkers: 'block'
  });
  context.on('page', p => {
    p.on('pageerror', e => report.errors.push({url: p.url(), error: e.message}));
    p.on('console', m => { if (m.type() === 'error') report.consoleErrors.push(m.text()); });
  });
  page = await context.newPage();
  await page.goto(server.url + '/index.html');
  await ready(page);

  const call = (n, a = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [n, a]);
  const waitFrames = (n = 2) => page.evaluate(n => new Promise(res => {
    const step = k => k <= 0 ? res() : requestAnimationFrame(() => step(k - 1));
    step(n);
  }), n);
  const clearScene = async () => {
    await call('scene.new');
    await call('view.set', {index: 0, single: true, mode: 'object', coordinates: 'object', pivot: false, snap: false, quantize: false});
    await waitFrames(2);
  };

  const adapter = await page.evaluate(() => {
    const a = frameEngine.renderer.device.adapterInfo;
    return {vendor: a.vendor, architecture: a.architecture, isFallbackAdapter: a.isFallbackAdapter};
  });
  check('Native GPU, no software fallback', adapter.isFallbackAdapter === false && !/swiftshader|software|llvmpipe/i.test(JSON.stringify(adapter)), adapter);

  // =========================================================================
  // 1. Left + Right mouse chord -> Look Around (keeps eye fixed, no click/menu)
  // =========================================================================
  await clearScene();
  await call('scene.create', {type: 'cube'});
  await call('scene.select', {ids: []});
  await waitFrames(2);
  {
    const before = await page.evaluate(() => ({
      cam: frameEngine.viewCamera(0).camera,
      pos: frameEngine.cameraPlacement().matrix.slice(9, 12),
      fwd: frameEngine.cameraPlacement().matrix.slice(6, 9)
    }));
    const box = await page.locator('#frame-engine-canvas').boundingBox();
    const cx = box.x + box.width * 0.5, cy = box.y + box.height * 0.5;
    await page.mouse.move(cx, cy);
    await page.mouse.down({button: 'left'});
    await page.mouse.down({button: 'right'});
    await page.mouse.move(cx + 80, cy - 50, {steps: 8});
    await waitFrames(2);
    const mid = await page.evaluate(() => ({
      cam: frameEngine.viewCamera(0).camera,
      pos: frameEngine.cameraPlacement().matrix.slice(9, 12),
      fwd: frameEngine.cameraPlacement().matrix.slice(6, 9),
      menuHidden: document.getElementById('menu').hidden,
      suppressed: frameEngine.navigationMenuSuppressed
    }));
    await page.mouse.up({button: 'right'});
    await page.mouse.up({button: 'left'});
    await waitFrames(2);
    const after = await page.evaluate(() => ({
      selected: [...selected].length,
      menuHidden: document.getElementById('menu').hidden
    }));
    check('L+R Look Around keeps camera eye position fixed', nearVec(mid.pos, before.pos, 1e-4), {before: before.pos, mid: mid.pos});
    check('L+R Look Around rotates yaw right (+dx) and pitch up (-dy)', mid.cam[0] > before.cam[0] + 0.3 && mid.cam[1] < before.cam[1] - 0.2, {before: before.cam.slice(0, 2), mid: mid.cam.slice(0, 2)});
    check('L+R Look Around suppresses selection click and context menu', after.selected === 0 && after.menuHidden && mid.suppressed, {mid, after});

    // Reverse order: Right down first, then Left down -> Look Around, release Left -> Right zoom continues cleanly
    const beforeR = await page.evaluate(() => ({
      cam: frameEngine.viewCamera(0).camera,
      pos: frameEngine.cameraPlacement().matrix.slice(9, 12)
    }));
    await page.mouse.move(cx, cy);
    await page.mouse.down({button: 'right'});
    await page.mouse.down({button: 'left'});
    await page.mouse.move(cx - 60, cy + 40, {steps: 6});
    await waitFrames(2);
    const midR = await page.evaluate(() => ({
      cam: frameEngine.viewCamera(0).camera,
      pos: frameEngine.cameraPlacement().matrix.slice(9, 12)
    }));
    await page.mouse.up({button: 'left'});
    await page.mouse.up({button: 'right'});
    check('R+L Look Around also keeps eye fixed and rotates view', nearVec(midR.pos, beforeR.pos, 1e-4) && midR.cam[0] < beforeR.cam[0] - 0.2, {beforeR, midR});
  }

  // =========================================================================
  // 2. Detached popup uses in-scope URL even with Service Worker blocked!
  // =========================================================================
  {
    const permSession = await browser.newBrowserCDPSession();
    const permPage = await context.newCDPSession(page);
    const {targetInfo} = await permPage.send('Target.getTargetInfo');
    await permSession.send('Browser.setPermission', {
      permission: {name: 'window-management'},
      setting: 'denied',
      origin: server.url,
      browserContextId: targetInfo.browserContextId
    });
    await permPage.detach();
    await call('view.set', {index: 2, single: true});
    await waitFrames(2);
    const popPromise = page.waitForEvent('popup');
    await page.locator('[data-open-view="2"]').click();
    const pop = await popPromise;
    await pop.waitForSelector('.view');
    const popInfo = await pop.evaluate(() => ({
      url: location.href,
      protocol: location.protocol,
      hasManifest: !!document.querySelector('link[rel="manifest"]'),
      hasTheme: !!document.querySelector('meta[name="theme-color"]'),
      noEditor: !window.frameAI && !window.frameEngine && !document.getElementById('app')
    }));
    const u = new URL(popInfo.url);
    check('Detached view without SW uses in-scope URL (never blob:)', u.origin === new URL(page.url()).origin && u.searchParams.get('frame-window') === 'viewport' && popInfo.protocol !== 'blob:', popInfo);
    check('Detached view preserves manifest/theme-color and creates no second editor', popInfo.hasManifest && popInfo.hasTheme && popInfo.noEditor, popInfo);
    await pop.close();
    await page.waitForFunction(() => FrameViewWindows.size === 0);

    // Docs popup without SW also uses in-scope URL and connects cleanly
    const docPopP = page.waitForEvent('popup');
    await page.locator('#btnDocs').click();
    const docPop = await docPopP;
    await docPop.waitForFunction(() => {
      const ta = document.querySelector('textarea');
      return ta && !ta.disabled;
    }, {timeout: 8000});
    const docUrl = new URL(docPop.url());
    check('Detached Docs without SW uses in-scope URL and connects', docUrl.searchParams.get('frame-window') === 'documentation' && docUrl.protocol !== 'blob:', docPop.url());
    await docPop.close();
  }

  // =========================================================================
  // 3. Perspective Rotation Gizmo: NO 180-deg jump across horizon / 2nd monitor!
  // =========================================================================
  await clearScene();
  {
    const cube = await call('scene.create', {type: 'cube'});
    await call('scene.select', {ids: [cube.hash]});
    // Low pitch camera (0.14 rad) so XZ rotation plane crosses viewport horizon!
    const yaw = -0.6, pitch = 0.14, dist = 450, piv = [50, 50, 50];
    const eye = [
      piv[0] - Math.cos(pitch) * Math.sin(yaw) * dist,
      piv[1] + Math.sin(pitch) * dist,
      piv[2] - Math.cos(pitch) * Math.cos(yaw) * dist
    ];
    await call('view.set', {index: 0, single: true, coordinates: 'object', camera: [yaw, pitch, 1.0, 0, 0, ...piv, ...eye, dist]});
    await waitFrames(3);
    const gizmo = await page.evaluate(() => frameEngine.gizmoState);
    const rotY = gizmo.handles.find(h => h.part === 'rotate1');
    check('RotateY handle available in low-pitch Perspective', !!rotY, gizmo.parts);
    await page.mouse.move(...rotY.suggested);
    await page.mouse.down();
    const at = gizmo.at;
    const startTheta = Math.atan2(rotY.suggested[1] - at[1], rotY.suggested[0] - at[0]);
    let prevDeg = 0, maxJump = 0;
    const steps = 60;
    for (let i = 1; i <= steps; i++) {
      const frac = i / steps;
      const r = 120 + 2000 * Math.sin(frac * Math.PI); // swings to (-1800, -1000) other monitor!
      const th = startTheta + frac * Math.PI * 2;
      await page.mouse.move(at[0] + Math.cos(th) * r, at[1] + Math.sin(th) * r);
      await waitFrames(1);
      const st = await page.evaluate(() => frameEngine.transformState);
      const deg = st.rotation[1];
      let d = deg - prevDeg;
      while (d > 180) d -= 360;
      while (d < -180) d += 360;
      maxJump = Math.max(maxJump, Math.abs(d));
      prevDeg = deg;
    }
    await page.mouse.up();
    await waitFrames(2);
    check('Perspective RotateY across horizon & off-screen/2nd monitor has ZERO 180-deg jump', maxJump < 25, {maxJump});
  }

  // =========================================================================
  // 4. Multi-axis scale-to-0 -> return -> single-axis Object scale
  // =========================================================================
  await clearScene();
  {
    const cube = await call('scene.create', {type: 'cube'});
    await call('scene.select', {ids: [cube.hash]});
    await call('view.set', {coordinates: 'object'});
    await call('transform.apply', {ids: [cube.hash], rotation: [30, 45, 20], coordinates: 'object'});
    // Scale to 0 on all 3 axes via Coordinate Manager (transform.set)
    for (const ax of [0, 1, 2]) await call('transform.set', {channel: 'size', axis: ax, value: 0, coordinates: 'object'});
    // Return to 100 on all 3 axes
    for (const ax of [0, 1, 2]) await call('transform.set', {channel: 'size', axis: ax, value: 100, coordinates: 'object'});
    const restored = await page.evaluate(() => frameEngine.transformState);
    check('After 3-axis scale-to-0 and return, Size is 100x100x100 and Rotation intact',
      nearVec(restored.size, [100, 100, 100], 1e-3) && nearVec(restored.rotation, [30, 45, 20], 1e-3), restored);

    // Interactive single-axis X scale drag in Object coords -> ONLY X may change mid-drag AND post-release!
    await waitFrames(2);
    const gz = await page.evaluate(() => frameEngine.gizmoState);
    const scX = gz.handles.find(h => h.part === 'scale0');
    check('ScaleX handle found after roundtrip', !!scX);
    await page.mouse.move(...scX.suggested);
    await page.mouse.down();
    await page.mouse.move(scX.suggested[0] + 60, scX.suggested[1] - 25, {steps: 6});
    await waitFrames(2);
    const midDrag = await page.evaluate(() => ({
      state: frameEngine.transformState,
      hud: ['sx', 'sy', 'sz'].map(id => document.getElementById(id).value)
    }));
    await page.mouse.up();
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const postDrag = await page.evaluate(() => ({
      state: frameEngine.transformState,
      hud: ['sx', 'sy', 'sz'].map(id => document.getElementById(id).value)
    }));
    check('Mid-drag single-axis Object scale changes ONLY X (Y & Z stay 100)',
      Math.abs(midDrag.state.size[0] - 100) > 5 && near(midDrag.state.size[1], 100, 1e-3) && near(midDrag.state.size[2], 100, 1e-3), midDrag);
    check('Post-release single-axis Object scale changes ONLY X (Y & Z stay 100)',
      Math.abs(postDrag.state.size[0] - 100) > 5 && near(postDrag.state.size[1], 100, 1e-3) && near(postDrag.state.size[2], 100, 1e-3), postDrag);
  }

  // =========================================================================
  // 5. Perspective quantization step tracks last active Orthographic view step
  // =========================================================================
  await clearScene();
  {
    const cube = await call('scene.create', {type: 'cube'});
    await call('scene.select', {ids: [cube.hash]});
    await call('view.set', {index: 1, single: true, quantize: true});
    await waitFrames(2);
    const orthoStep1 = await page.evaluate(() => JSON.parse(document.getElementById('frame-engine-canvas').dataset.grid).minor);
    await call('view.set', {index: 0, single: true, quantize: true});
    await waitFrames(2);
    const perspStep1 = await page.evaluate(() => frameEngine.quantStep);
    check('Perspective quantStep matches last Top ortho minor step', near(perspStep1, orthoStep1, 1e-9), {orthoStep1, perspStep1});

    // Zoom Top ortho much closer until minor grid step changes by 10x
    await call('view.set', {index: 1, single: true});
    const box = await page.locator('#frame-engine-canvas').boundingBox();
    await page.mouse.move(box.x + box.width * 0.5, box.y + box.height * 0.5);
    for (let i = 0; i < 12; i++) await page.mouse.wheel(0, -180);
    await waitFrames(4);
    const orthoStep2 = await page.evaluate(() => JSON.parse(document.getElementById('frame-engine-canvas').dataset.grid).minor);
    check('Zooming Top ortho changes its minor grid step', orthoStep2 < orthoStep1, {orthoStep1, orthoStep2});
    await call('view.set', {index: 0, single: true, quantize: true});
    await waitFrames(2);
    const perspStep2 = await page.evaluate(() => frameEngine.quantStep);
    check('Perspective quantStep updates to match zoomed Top ortho step', near(perspStep2, orthoStep2, 1e-9), {orthoStep2, perspStep2});

    // Also verify actual Perspective Move+Q drag quantizes to perspStep2!
    const gz = await page.evaluate(() => frameEngine.gizmoState);
    const mvX = gz.handles.find(h => h.part === 'move0');
    const pBefore = (await page.evaluate(() => frameEngine.transformState.position)).slice();
    await page.mouse.move(...mvX.suggested);
    await page.mouse.down();
    await page.mouse.move(mvX.suggested[0] + 75, mvX.suggested[1], {steps: 6});
    await page.mouse.up();
    await waitFrames(2);
    const pAfter = await page.evaluate(() => frameEngine.transformState.position);
    const dx = Math.abs(pAfter[0] - pBefore[0]);
    const rem = Math.abs(dx / perspStep2 - Math.round(dx / perspStep2));
    check('Perspective Move + Q quantizes displacement to last ortho step', dx > 0 && rem < 1e-6, {dx, perspStep2, rem});
  }

  // =========================================================================
  // 6. Rotating in Object coordinates NEVER changes Size across ALL object types!
  // =========================================================================
  {
    const simpleTypes = ['cube', 'sphere', 'cylinder', 'tube', 'square', 'circle', 'helix', 'text', 'bolt', 'target', 'render', 'infinite'];
    for (const type of simpleTypes) {
      await clearScene();
      const obj = await call('scene.create', {type});
      await call('scene.select', {ids: [obj.hash]});
      await call('view.set', {coordinates: 'object'});
      await page.evaluate(() => frameEngine.measurementsReady);
      await waitFrames(2);
      const s0 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
      await call('transform.set', {channel: 'rotation', axis: 1, value: 45, coordinates: 'object'});
      await page.evaluate(() => frameEngine.measurementsReady);
      await waitFrames(2);
      const s1 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
      await call('transform.set', {channel: 'rotation', axis: 0, value: 33, coordinates: 'object'});
      await page.evaluate(() => frameEngine.measurementsReady);
      await waitFrames(2);
      const s2 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
      check(`Object rotation keeps Size invariant on ${type}`, nearVec(s1, s0, 1e-2) && nearVec(s2, s0, 1e-2), {type, s0, s1, s2});
    }

    // Complex hierarchy / generators: Group with rotated child, Extrude, Instance, Cloner, Symmetry, Rotated-Pivot Mesh
    await clearScene();
    const g = await call('scene.create', {type: 'group'});
    const c1 = await call('scene.create', {type: 'cube', parent: g.hash});
    await call('transform.apply', {ids: [c1.hash], position: [60, 0, 0], rotation: [0, 35, 0], coordinates: 'world'});
    await call('scene.select', {ids: [g.hash]});
    await call('view.set', {coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const gs0 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await call('transform.set', {channel: 'rotation', axis: 2, value: 47, coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const gs1 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    check('Object rotation keeps Size invariant on Group with rotated child', nearVec(gs1, gs0, 1e-2), {gs0, gs1});

    // Extrude + Cloner + Symmetry + Instance + Boolean
    await clearScene();
    const ext = await call('scene.create', {type: 'extrude'});
    const sq = await call('scene.create', {type: 'square', parent: ext.hash});
    await waitFrames(4);
    await call('scene.select', {ids: [ext.hash]});
    await call('view.set', {coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const es0 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await call('transform.set', {channel: 'rotation', axis: 1, value: 52, coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    const es1 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    check('Object rotation keeps Size invariant on Extrude', nearVec(es1, es0, 1e-2), {es0, es1});

    await clearScene();
    const cln = await call('scene.create', {type: 'cloner'});
    await call('scene.create', {type: 'cube', parent: cln.hash});
    await waitFrames(4);
    await call('scene.select', {ids: [cln.hash]});
    await call('view.set', {coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const cs0 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await call('transform.set', {channel: 'rotation', axis: 1, value: 41, coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const cs1 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    check('Object rotation keeps Size invariant on Cloner', cs0[0] > 100 && nearVec(cs1, cs0, 0.2), {cs0, cs1});

    await clearScene();
    const sym = await call('scene.create', {type: 'symmetry'});
    const sc = await call('scene.create', {type: 'cube', parent: sym.hash});
    await call('transform.apply', {ids: [sc.hash], position: [120, 0, 0], coordinates: 'object'});
    await waitFrames(4);
    await call('scene.select', {ids: [sym.hash]});
    await call('view.set', {coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const ss0 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await call('transform.set', {channel: 'rotation', axis: 2, value: 37, coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const ss1 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    check('Object rotation keeps Size invariant on Symmetry', ss0[0] > 200 && nearVec(ss1, ss0, 0.2), {ss0, ss1});

    await clearScene();
    const srcC = await call('scene.create', {type: 'cube'});
    const inst = await call('scene.create', {type: 'instance', params: {object: srcC.hash}});
    await waitFrames(4);
    await call('scene.select', {ids: [inst.hash]});
    await call('view.set', {coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const is0 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await call('transform.set', {channel: 'rotation', axis: 0, value: 43, coordinates: 'object'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const is1 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    check('Object rotation keeps Size invariant on Instance', is0[0] > 99 && nearVec(is1, is0, 0.2), {is0, is1});

    // World mode rotation of Cube SHOULD update World AABB to sqrt(2) * 100
    await clearScene();
    const wc = await call('scene.create', {type: 'cube'});
    await call('scene.select', {ids: [wc.hash]});
    await call('view.set', {coordinates: 'world'});
    await call('transform.set', {channel: 'rotation', axis: 1, value: 45, coordinates: 'world'});
    await page.evaluate(() => frameEngine.measurementsReady);
    await waitFrames(2);
    const ws = await page.evaluate(() => frameEngine.transformState.size);
    check('World rotation of Cube updates World AABB to ~141.42mm', near(ws[0], 100 * Math.SQRT2, 0.2) && near(ws[1], 100, 0.1) && near(ws[2], 100 * Math.SQRT2, 0.2), ws);
  }

  // =========================================================================
  // 7. Flat spline zero-axis scale guard + Pivot Edit + Auto Pivot + Q/S mutex
  // =========================================================================
  await clearScene();
  {
    const sq = await call('scene.create', {type: 'square'});
    await call('scene.select', {ids: [sq.hash]});
    await call('view.set', {coordinates: 'object'});
    await waitFrames(2);
    const gz = await page.evaluate(() => frameEngine.gizmoState);
    const scY = gz.handles.find(h => h.part === 'scale1');
    if (scY) {
      await page.mouse.move(...scY.suggested);
      await page.mouse.down();
      await page.mouse.move(scY.suggested[0], scY.suggested[1] - 50, {steps: 5});
      await page.mouse.up();
      await waitFrames(2);
    }
    const stAfterFlat = await page.evaluate(() => frameEngine.transformState);
    check('Scaling flat Square on zero-thickness Y axis stays finite and unchanged',
      stAfterFlat.size.every(Number.isFinite) && near(stAfterFlat.size[1], 0, 1e-6), stAfterFlat.size);

    // Pivot Edit hides scale handles, keeps Coordinate Manager continuous, blocks arrow-nudge scale
    await clearScene();
    const cube = await call('scene.create', {type: 'cube'});
    await call('scene.select', {ids: [cube.hash]});
    await call('view.set', {coordinates: 'object', pivot: false});
    await waitFrames(2);
    const beforeP = await page.evaluate(() => frameEngine.transformState);
    await call('view.set', {pivot: true});
    await waitFrames(2);
    const inP = await page.evaluate(() => ({
      state: frameEngine.transformState,
      parts: frameEngine.gizmoState.parts,
      sxDisabled: document.getElementById('sx').disabled
    }));
    check('Pivot Edit keeps Position/Rotation continuous, hides scale handles & disables Size inputs',
      nearVec(inP.state.position, beforeP.position, 1e-6) &&
      nearVec(inP.state.rotation, beforeP.rotation, 1e-6) &&
      inP.sxDisabled &&
      !inP.parts.some(p => p.startsWith('scale')), inP);

    // Auto Pivot moves pivot without moving mesh vertices
    await call('view.set', {pivot: false});
    const meshBefore = await call('diagnostics.mesh', {id: cube.hash, geometry: true});
    await page.evaluate(() => frameEngine.autoPivot());
    await waitFrames(2);
    const afterAP = await page.evaluate(() => frameEngine.transformState.position);
    const meshAfter = await call('diagnostics.mesh', {id: cube.hash, geometry: true});
    check('Auto Pivot moves pivot to corner without altering mesh geometry',
      !nearVec(afterAP, beforeP.position, 1) && meshAfter.positionsSHA256 === meshBefore.positionsSHA256, {before: beforeP.position, afterAP});

    // Q and S mutual exclusion
    await call('view.set', {quantize: true});
    await call('view.set', {snap: true});
    const qs1 = await page.evaluate(() => ({q: document.getElementById('btnQuant').classList.contains('on'), s: document.getElementById('btnSnap').classList.contains('on')}));
    await call('view.set', {quantize: true});
    const qs2 = await page.evaluate(() => ({q: document.getElementById('btnQuant').classList.contains('on'), s: document.getElementById('btnSnap').classList.contains('on')}));
    check('Quantize (Q) and Snap (S) are mutually exclusive', !qs1.q && qs1.s && qs2.q && !qs2.s, {qs1, qs2});
  }

  check('No page errors', report.errors.length === 0, report.errors);
  check('No console errors', report.consoleErrors.length === 0, report.consoleErrors);
  report.pass = true;
} catch (error) {
  report.error = error.stack;
  process.exitCode = 1;
} finally {
  await browser?.close();
  await server.close();
  await mkdir('tests/results', {recursive: true});
  await writeFile('tests/results/gizmo-coord-regressions-browser.json', JSON.stringify(report, null, 2));
  console.log(JSON.stringify({
    pass: report.pass,
    checks: report.checks.length,
    failed: report.checks.filter(c => !c.pass),
    error: report.error,
    errors: report.errors,
    consoleErrors: report.consoleErrors
  }, null, 2));
}
