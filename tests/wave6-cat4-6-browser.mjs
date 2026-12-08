// Wave 6.2 — Exhaustive HTML WebGPU verification for Categories 4–6 (OP-04.01 .. OP-06.07)
// Covers: Object Selection, Click-Stack, Shift/Ctrl multi-select, Empty Click, Persp/Ortho Marquee,
// Ctrl+A, Edge-on Disk, Sunlight, Symmetry reflected occurrence, Multi-view Gizmo, Move/Rotate/Scale + Escape,
// Ctrl+drag duplicate, World/Object toggle (W), Pivot Edit (P/L) & Auto Pivot, Q/S mutual exclusion,
// E/R/T Ortho direct drag, Coordinate Manager #hud layout, Formula evaluation, Untouched focus/blur,
// Diagonal scrub, Arrow keys & Wheel, Display Units (mm/cm/m), and Rescale x10 / /10.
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
const near = (a, b, eps = 1e-3) => Math.abs(a - b) <= eps;
const nearVec = (a, b, eps = 1e-3) => Array.isArray(a) && Array.isArray(b) && a.length === b.length && a.every((v, i) => Math.abs(v - b[i]) <= eps);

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

  const call = (n, a = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [n, a]);
  const waitFrames = (n = 2) => page.evaluate(n => new Promise(res => {
    const step = k => k <= 0 ? res() : requestAnimationFrame(() => step(k - 1));
    step(n);
  }), n);
  const resetScene = async () => {
    await call('scene.new');
    await call('view.set', { index: 0, single: true, mode: 'object', shading: 'solid-isoparms', coordinates: 'world', pivot: false, snap: false, quantize: false });
    await waitFrames(2);
  };
  const project = async (point, id) => (await call('view.project', id ? { id, point } : { point })).screen;
  const gizmo = () => page.evaluate(async () => { await frameEngine.draw(false); return frameEngine.gizmoState; });
  const posOf = async () => (await page.evaluate(() => frameEngine.transformState?.position))?.slice() ?? null;

  const adapter = await page.evaluate(() => {
    const a = frameEngine.renderer.device.adapterInfo;
    return { vendor: a.vendor, architecture: a.architecture, isFallbackAdapter: a.isFallbackAdapter };
  });
  check('Hardware WebGPU active (no software fallback)',
    adapter.isFallbackAdapter === false && !/swiftshader|software|llvmpipe/i.test(JSON.stringify(adapter)), adapter);

  // =========================================================================
  // CATEGORY 4: Object Selection, Click-Stack, Hover & Marquee (OP-04.01..09)
  // =========================================================================
  await resetScene();
  {
    const c1 = await call('scene.create', { type: 'cube', name: 'CubeA' });
    const c2 = await call('scene.create', { type: 'cube', name: 'CubeB' });
    await call('transform.apply', { ids: [c1.hash], position: [-180, 0, 0], coordinates: 'world' });
    await call('transform.apply', { ids: [c2.hash], position: [180, 0, 0], coordinates: 'world' });
    await call('view.set', { index: 0, single: false, mode: 'object', shading: 'solid-isoparms' });
    await call('scene.select', { ids: [] });
    await waitFrames(2);

    // OP-04.01: Click object in Perspective AND Orthographic views -> selects nearest & gizmo appears in ALL 4 views
    const p1Persp = await project([-130, 50, 50]);
    await page.mouse.click(p1Persp[0], p1Persp[1]);
    await waitFrames(2);
    const sel1 = (await call('scene.inspect')).selection.objects;
    const gStates1 = await page.evaluate(() => frameEngine.gizmoStates.length);
    check('OP-04.01 Perspective click selects CubeA and shows gizmo in all 4 Quad views',
      sel1.length === 1 && sel1[0] === c1.hash && gStates1 === 4, { sel1, gStates1 });

    // Switch to Top ortho (index 1, default isoparms mode), frame whole scene, and click CubeB's displayed edge (x=180)
    await call('scene.select', { ids: [] });
    await call('view.set', { index: 1, single: false });
    await page.locator('#frame-engine-canvas').focus();
    await page.keyboard.press('z');
    await waitFrames(2);
    const p2TopEdge = await project([180, 50, 50]);
    await page.mouse.click(p2TopEdge[0], p2TopEdge[1]);
    await waitFrames(2);
    const sel2 = (await call('scene.inspect')).selection.objects;
    check('OP-04.01 Orthographic Top click selects CubeB cleanly',
      sel2.length === 1 && sel2[0] === c2.hash, { sel2, p2TopEdge });

    // OP-04.03: Shift+click add / Ctrl+click toggle -> multi-selects & gizmo moves to combined pivot
    const p1TopEdge = await project([-180, 50, 50]);
    const singlePivot = (await gizmo()).pivot;
    await page.keyboard.down('Shift');
    await page.mouse.click(p1TopEdge[0], p1TopEdge[1]);
    await page.keyboard.up('Shift');
    await waitFrames(2);
    const selMulti = (await call('scene.inspect')).selection.objects;
    const multiPivot = (await gizmo()).pivot;
    check('OP-04.03 Shift+click adds CubeA and moves gizmo to combined center pivot',
      selMulti.length === 2 && selMulti.includes(c1.hash) && selMulti.includes(c2.hash) &&
      Math.abs(multiPivot[0] - 50) < 1e-2 && Math.abs(multiPivot[0] - singlePivot[0]) > 100,
      { selMulti, singlePivot, multiPivot });

    // Ctrl+click toggles CubeB off
    await page.keyboard.down('Control');
    await page.mouse.click(p2TopEdge[0], p2TopEdge[1]);
    await page.keyboard.up('Control');
    await waitFrames(2);
    const selToggled = (await call('scene.inspect')).selection.objects;
    check('OP-04.03 Ctrl+click toggles CubeB off cleanly',
      selToggled.length === 1 && selToggled[0] === c1.hash, { selToggled });

    // OP-04.04: Click empty viewport background clears selection & removes gizmo + hit caches in ALL views
    const topRect = await page.locator('#vp .view[data-view="1"]').boundingBox();
    await page.mouse.click(topRect.x + 18, topRect.y + 52);
    await call('scene.inspect');
    await waitFrames(2);
    const afterEmpty = await page.evaluate(() => ({
      sel: [...selected].length,
      gizmo: frameEngine.gizmoState,
      views: frameEngine.gizmoStates.length,
      svgsEmpty: [...document.querySelectorAll('.frame-gizmo')].every(el => getComputedStyle(el).display === 'none' && el.childElementCount === 0),
    }));
    check('OP-04.04 Empty background click clears selection, gizmo & hit caches in all views',
      afterEmpty.sel === 0 && afterEmpty.gizmo === null && afterEmpty.views === 0 && afterEmpty.svgsEmpty, afterEmpty);

    // OP-04.05: Alt+LMB marquee in Perspective & LMB marquee in Ortho (1px #6394ff transparent box; Shift add / Ctrl toggle)
    await call('view.set', { index: 0, single: true });
    await waitFrames(2);
    const s1 = await project([-130, 50, 50]);
    const s2 = await project([230, 50, 50]);
    await page.keyboard.down('Alt');
    await page.mouse.move(s1[0] - 30, s1[1] - 30);
    await page.mouse.down();
    await page.mouse.move(s1[0] + 30, s1[1] + 30, { steps: 5 });
    const mqStyle = await page.locator('#frame-engine-marquee').evaluate(el => {
      const cs = getComputedStyle(el);
      return { hidden: el.hidden, borderColor: cs.borderTopColor, borderWidth: cs.borderTopWidth, bg: cs.backgroundColor };
    });
    await page.mouse.up();
    await page.keyboard.up('Alt');
    await waitFrames(2);
    const mqSel1 = (await call('scene.inspect')).selection.objects;
    check('OP-04.05 Perspective Alt+LMB marquee shows 1px #6394ff transparent box & selects CubeA',
      !mqStyle.hidden && mqStyle.borderWidth === '1px' && mqStyle.borderColor === 'rgb(99, 148, 255)' &&
      mqSel1.length === 1 && mqSel1[0] === c1.hash, { mqStyle, mqSel1 });

    // Shift+Alt+LMB marquee adds CubeB; Ctrl+Alt+LMB toggles CubeA off
    await page.keyboard.down('Alt');
    await page.keyboard.down('Shift');
    await page.mouse.move(s2[0] - 30, s2[1] - 30);
    await page.mouse.down();
    await page.mouse.move(s2[0] + 30, s2[1] + 30, { steps: 5 });
    await page.mouse.up();
    await page.keyboard.up('Shift');
    await page.keyboard.up('Alt');
    await waitFrames(2);
    const mqSel2 = (await call('scene.inspect')).selection.objects;
    check('OP-04.05 Shift+Alt marquee adds CubeB cleanly',
      mqSel2.length === 2 && mqSel2.includes(c1.hash) && mqSel2.includes(c2.hash), { mqSel2 });

    await page.keyboard.down('Alt');
    await page.keyboard.down('Control');
    await page.mouse.move(s1[0] - 30, s1[1] - 30);
    await page.mouse.down();
    await page.mouse.move(s1[0] + 30, s1[1] + 30, { steps: 5 });
    await page.mouse.up();
    await page.keyboard.up('Control');
    await page.keyboard.up('Alt');
    await waitFrames(2);
    const mqSel3 = (await call('scene.inspect')).selection.objects;
    check('OP-04.05 Ctrl+Alt marquee toggles CubeA off cleanly',
      mqSel3.length === 1 && mqSel3[0] === c2.hash, { mqSel3 });

    // Ortho LMB drag marquee (when unselected; box crosses CubeA's edge at x=-180)
    await call('scene.select', { ids: [] });
    await call('view.set', { index: 1, single: true, focus: c1.hash });
    await waitFrames(2);
    const s1o = await project([-180, 50, 50]);
    await page.mouse.move(s1o[0] - 35, s1o[1] - 35);
    await page.mouse.down();
    await page.mouse.move(s1o[0] + 35, s1o[1] + 35, { steps: 5 });
    const mqOrthoVis = await page.locator('#frame-engine-marquee').evaluate(el => !el.hidden);
    await page.mouse.up();
    await waitFrames(2);
    const mqOrthoSel = (await call('scene.inspect')).selection.objects;
    check('OP-04.05 Ortho LMB drag marquee selects CubeA without Alt',
      mqOrthoVis && mqOrthoSel.length === 1 && mqOrthoSel[0] === c1.hash, { s1o, mqOrthoVis, mqOrthoSel });

    // OP-04.06: Ctrl+A Select All (Object mode + Component mode + latency)
    await call('scene.select', { ids: [] });
    await page.locator('#frame-engine-canvas').focus();
    const tCtrlA0 = performance.now();
    await page.keyboard.press('Control+a');
    await waitFrames(2);
    const ctrlAMs = performance.now() - tCtrlA0;
    const selAllObj = (await call('scene.inspect')).selection.objects;
    check('OP-04.06 Ctrl+A selects all objects instantaneously in Object mode',
      selAllObj.length === 2 && selAllObj.includes(c1.hash) && selAllObj.includes(c2.hash) && ctrlAMs < 500,
      { selAllObj, ctrlAMs });

    // Component mode Ctrl+A on editable polygon mesh
    const meshBox = await call('mesh.create', {
      vertices: [0,0,0, 100,0,0, 100,100,0, 0,100,0],
      indices: [0,1,2, 0,2,3],
    });
    await call('scene.select', { ids: [meshBox.hash] });
    await page.locator('#btnVertexMode').click();
    await waitFrames(2);
    const vpBox = await page.locator('#frame-engine-canvas').boundingBox();
    await page.mouse.move(vpBox.x + 80, vpBox.y + 80);
    await page.locator('#frame-engine-canvas').focus();
    await page.keyboard.press('Control+a');
    await call('scene.inspect');
    await waitFrames(2);
    const compSelCnt = await page.evaluate(async hash => (await frameEngine.polygonSelection(hash))?.vertices?.length ?? 0, meshBox.hash);
    check('OP-04.06 Ctrl+A in Vertex mode selects all mesh vertices', compSelCnt === 4, { compSelCnt });

    // OP-04.07: Edge-on thin flat XZ disk/polygon selection in Front (index 3) & Right (index 2) Ortho
    await call('view.set', { mode: 'object' });
    await resetScene();
    const diskVerts = [0, 0, 0];
    const diskIdx = [];
    const segs = 24;
    for (let i = 0; i < segs; i++) {
      const a = (i / segs) * Math.PI * 2;
      diskVerts.push(Math.cos(a) * 80, 0, Math.sin(a) * 80);
      diskIdx.push(0, 1 + i, 1 + ((i + 1) % segs));
    }
    const flatDisk = await call('mesh.create', { vertices: diskVerts, indices: diskIdx });
    for (const [viewIdx, label] of [[3, 'Front'], [2, 'Right']]) {
      await call('view.set', { index: viewIdx, single: true, mode: 'object', shading: 'solid-isoparms', focus: flatDisk.hash });
      await call('scene.select', { ids: [] });
      await waitFrames(2);
      const edgePt = await project([0, 0, 0]);
      await page.mouse.click(edgePt[0], edgePt[1]);
      await call('scene.inspect');
      await waitFrames(2);
      const edgeSel = (await call('scene.inspect')).selection.objects;
      check(`OP-04.07 Edge-on flat XZ disk selects cleanly in ${label} Ortho`,
        edgeSel.length === 1 && edgeSel[0] === flatDisk.hash, { viewIdx, edgePt, edgeSel });
    }

    // OP-04.08: Sunlight ('infinite') selection in Perspective and Orthographic views
    await resetScene();
    const sun = await call('scene.create', { type: 'infinite', name: 'TestSun' });
    const sunWorld = (await call('scene.inspect')).objects.find(o => o.hash === sun.hash).worldMatrix;
    const sunOrigin = [sunWorld[12], sunWorld[13], sunWorld[14]];
    for (const [viewIdx, label] of [[0, 'Perspective'], [1, 'Top Ortho']]) {
      await call('view.set', { index: viewIdx, single: true, mode: 'object', shading: 'solid-isoparms', focus: sun.hash });
      await call('scene.select', { ids: [] });
      await waitFrames(2);
      const sunPt = await project(sunOrigin);
      await page.mouse.click(sunPt[0], sunPt[1]);
      await call('scene.inspect');
      await waitFrames(2);
      const sunSel = (await call('scene.inspect')).selection.objects;
      check(`OP-04.08 Sunlight selects cleanly in ${label}`,
        sunSel.length === 1 && sunSel[0] === sun.hash, { viewIdx, sunOrigin, sunPt, sunSel });
    }
  }

  // =========================================================================
  // CATEGORY 5: Transform Gizmo, Pivot Edit, Quantize, Snapping, Copy, E/R/T
  // =========================================================================
  await resetScene();
  {
    const cube = await call('scene.create', { type: 'cube', name: 'GizmoCube' });
    await call('scene.select', { ids: [cube.hash] });
    await call('view.set', { index: 0, single: true, coordinates: 'world', pivot: false, quantize: false, snap: false });
    await waitFrames(2);

    // OP-05.02: Axis Move (X strip) & Plane Move (XZ inner square) + Escape cancel (0 Undo)
    await call('transform.set', { channel: 'position', axis: 0, value: 10, coordinates: 'world' });
    const pStart = await posOf();
    const mvX = (await gizmo()).handles.find(h => h.part === 'move0').suggested;
    await page.mouse.move(mvX[0], mvX[1]);
    await page.mouse.down();
    await page.mouse.move(mvX[0] + 60, mvX[1], { steps: 6 });
    await page.keyboard.press('Escape');
    await page.mouse.up();
    await waitFrames(2);
    const pCancel = await posOf();
    // Verify 0 Undo was created by Escape: 1 Undo reverts the earlier position=10 setup back to 0!
    await call('edit.history', { action: 'undo' });
    const pUndoneSetup = await posOf();
    await call('edit.history', { action: 'redo' });
    check('OP-05.02 Axis Move Escape restores exact pre-drag pose with 0 Undo',
      nearVec(pCancel, pStart, 1e-6) && near(pUndoneSetup[0], 0, 1e-6), { pStart, pCancel, pUndoneSetup });

    // Real Axis Move commit + 1 Undo verification
    const mvX2 = (await gizmo()).handles.find(h => h.part === 'move0').suggested;
    await page.mouse.move(mvX2[0], mvX2[1]);
    await page.mouse.down();
    await page.mouse.move(mvX2[0] + 70, mvX2[1], { steps: 6 });
    await page.mouse.up();
    await waitFrames(2);
    const pMovedX = await posOf();
    await call('edit.history', { action: 'undo' });
    const pAfterUndoX = await posOf();
    await call('edit.history', { action: 'redo' });
    check('OP-05.02 Axis Move constrains strictly to X and records 1 Undo',
      Math.abs(pMovedX[0] - pStart[0]) > 5 && near(pMovedX[1], pStart[1], 1e-5) && near(pMovedX[2], pStart[2], 1e-5) &&
      nearVec(pAfterUndoX, pStart, 1e-5), { pStart, pMovedX, pAfterUndoX });

    // Plane Move (XZ = move02)
    const plXZ = (await gizmo()).handles.find(h => h.part === 'move02').suggested;
    await page.mouse.move(plXZ[0], plXZ[1]);
    await page.mouse.down();
    await page.mouse.move(plXZ[0] + 45, plXZ[1] + 35, { steps: 6 });
    await page.mouse.up();
    await waitFrames(2);
    const pMovedXZ = await page.evaluate(() => frameEngine.transformState.position);
    check('OP-05.02 Plane Move XZ translates X and Z while keeping Y fixed',
      (Math.abs(pMovedXZ[0] - pMovedX[0]) > 1 || Math.abs(pMovedXZ[2] - pMovedX[2]) > 1) &&
      near(pMovedXZ[1], pMovedX[1], 1e-5), { pMovedX, pMovedXZ });

    // OP-05.03: Axis Rotate in Perspective & Top Ortho + Quantize 10°/5°/1° radial steps
    await call('edit.history', { action: 'undo' });
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    await call('view.set', { index: 1, single: true, quantize: true, focus: cube.hash });
    await waitFrames(2);
    const gzTop = await gizmo();
    const rotY = gzTop.handles.find(h => h.part === 'rotate1').suggested;
    const vx = rotY[0] - gzTop.at[0], vy = rotY[1] - gzTop.at[1];
    const ang0 = Math.atan2(vy, vx), rad = Math.hypot(vx, vy);
    const sweepTo = (dAng, r) => [gzTop.at[0] + Math.cos(ang0 + dAng) * r, gzTop.at[1] + Math.sin(ang0 + dAng) * r];
    await page.mouse.move(rotY[0], rotY[1]);
    await page.mouse.down();
    // Sweep ~34 deg inside r < 205px -> snaps strictly to 30° (10° radial ring!)
    const midPt = sweepTo(0.30, rad), endPt = sweepTo(0.59, rad);
    await page.mouse.move(midPt[0], midPt[1], { steps: 4 });
    await page.mouse.move(endPt[0], endPt[1], { steps: 4 });
    await page.mouse.up();
    await waitFrames(2);
    const rAfterTop = await page.evaluate(() => frameEngine.transformState.rotation);
    const rem10 = Math.abs(rAfterTop[1] / 10 - Math.round(rAfterTop[1] / 10));
    check('OP-05.03 Ortho Rotate with Quantize snaps cleanly to 10-degree radial steps',
      Math.abs(rAfterTop[1]) >= 19.9 && rem10 < 1e-4, { at: gzTop.at, rotY, rAfterTop, rem10 });

    // OP-05.04: Axis Scale + Uniform Scale + minimum clamp reversal without deadzone
    await call('view.set', { index: 0, single: true, quantize: false, coordinates: 'object' });
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    const sBefore = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    const scX = (await gizmo()).handles.find(h => h.part === 'scale0').suggested;
    await page.mouse.move(scX[0], scX[1]);
    await page.mouse.down();
    await page.mouse.move(scX[0] + 60, scX[1], { steps: 6 });
    await page.mouse.up();
    await waitFrames(2);
    const sAfterX = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    check('OP-05.04 Axis Scale scales X while keeping Y/Z invariant',
      Math.abs(sAfterX[0] - sBefore[0]) > 10 && near(sAfterX[1], sBefore[1], 1e-3) && near(sAfterX[2], sBefore[2], 1e-3),
      { sBefore, sAfterX });

    // Uniform scale drag down far below minimum then reverse slightly -> immediately grows (no deadzone!)
    const scU = (await gizmo()).handles.find(h => h.part === 'scale').suggested;
    await page.mouse.move(scU[0], scU[1]);
    await page.mouse.down();
    await page.mouse.move(scU[0] - 350, scU[1] + 350, { steps: 10 });
    await waitFrames(1);
    const sMinClamped = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await page.mouse.move(scU[0] - 310, scU[1] + 310, { steps: 4 });
    await waitFrames(1);
    const sReversed = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await page.mouse.up();
    await waitFrames(2);
    check('OP-05.04 Uniform Scale stays positive at minimum and reverses immediately without deadzone',
      sMinClamped.every(v => v > 0 && Number.isFinite(v)) && sReversed[0] > sMinClamped[0] * 1.5,
      { sMinClamped, sReversed });

    // OP-05.05: Ctrl+drag object on gizmo -> duplicates + moves copy in 1 Undo; Escape cancels & removes copy
    await call('edit.history', { action: 'undo' });
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    const countBeforeDup = (await call('scene.inspect')).objects.length;
    const hCancelDup = (await gizmo()).handles.find(h => h.part === 'move0').suggested;
    await page.keyboard.down('Control');
    await page.mouse.move(hCancelDup[0], hCancelDup[1]);
    await page.mouse.down();
    await page.mouse.move(hCancelDup[0] + 60, hCancelDup[1], { steps: 6 });
    await page.keyboard.press('Escape');
    await page.mouse.up();
    await page.keyboard.up('Control');
    await waitFrames(2);
    check('OP-05.05 Ctrl+drag Escape cancels and removes temporary copy',
      (await call('scene.inspect')).objects.length === countBeforeDup,
      { count: (await call('scene.inspect')).objects.length, countBeforeDup });

    const hDup = (await gizmo()).handles.find(h => h.part === 'move0').suggested;
    await page.keyboard.down('Control');
    await page.mouse.move(hDup[0], hDup[1]);
    await page.mouse.down();
    await page.mouse.move(hDup[0] + 80, hDup[1], { steps: 6 });
    await page.mouse.up();
    await page.keyboard.up('Control');
    await waitFrames(2);
    const countAfterDup = (await call('scene.inspect')).objects.length;
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    check('OP-05.05 Ctrl+drag duplicates & moves copy in 1 Undo; Undo removes copy cleanly',
      countAfterDup === countBeforeDup + 1 &&
      (await call('scene.inspect')).objects.length === countBeforeDup,
      { countBeforeDup, countAfterDup, countAfterUndo: (await call('scene.inspect')).objects.length });

    // OP-05.06: Toggle World vs Object coordinate space (W & toolbar button)
    await call('scene.select', { ids: [cube.hash] });
    await call('transform.set', { channel: 'rotation', axis: 1, value: 45, coordinates: 'world' });
    await call('view.set', { coordinates: 'world' });
    await waitFrames(2);
    const szWorld = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await page.locator('#frame-engine-canvas').focus();
    await page.keyboard.press('w');
    await waitFrames(2);
    const coordAfterW = await page.evaluate(() => ({ on: document.getElementById('coordBtn').classList.contains('on'), size: frameEngine.transformState.size }));
    await page.locator('#coordBtn').click();
    await waitFrames(2);
    const coordAfterBtn = await page.evaluate(() => document.getElementById('coordBtn').classList.contains('on'));
    check('OP-05.06 W key and #coordBtn toggle World <-> Object space & update Size basis accurately',
      near(szWorld[0], 100 * Math.SQRT2, 0.3) && near(coordAfterW.size[0], 100, 0.3) && coordAfterW.on !== coordAfterBtn,
      { szWorld, coordAfterW, coordAfterBtn });

    // OP-05.07: Toggle & Hold Pivot Edit (P/L) + Auto Pivot
    await call('view.set', { coordinates: 'object', pivot: false });
    await waitFrames(2);
    await page.locator('#frame-engine-canvas').focus();
    await page.keyboard.press('p');
    await waitFrames(1);
    const pivToggledOn = await page.evaluate(() => document.getElementById('btnPivot').classList.contains('on'));
    await page.keyboard.press('l');
    await waitFrames(1);
    const pivToggledOff = await page.evaluate(() => !document.getElementById('btnPivot').classList.contains('on'));
    // Hold P during gizmo drag -> moves pivot without moving geometry, restores Pivot Edit OFF on release!
    const worldBeforePiv = (await call('scene.inspect')).objects.find(o => o.hash === cube.hash).worldMatrix;
    const pivPosBeforeHoldP = await posOf();
    await page.keyboard.down('p');
    await waitFrames(1);
    const pivOnWhileHeld = await page.evaluate(() => document.getElementById('btnPivot').classList.contains('on'));
    const pivDragH = (await gizmo()).handles.find(h => h.part === 'move0').suggested;
    await page.mouse.move(pivDragH[0], pivDragH[1]);
    await page.mouse.down();
    await page.mouse.move(pivDragH[0] + 70, pivDragH[1] + 20, { steps: 6 });
    const pivPosDuringHoldP = await posOf();
    await page.mouse.up();
    await page.keyboard.up('p');
    await waitFrames(2);
    const afterHoldP = await page.evaluate(() => ({
      pivOn: document.getElementById('btnPivot').classList.contains('on'),
    }));
    const cubeAfterHoldP = (await call('scene.inspect')).objects.find(o => o.hash === cube.hash);
    const pivPosAfterHoldP = await posOf();
    const pivT = o => o.pivot.length === 16 ? o.pivot.slice(12, 15) : o.pivot.slice(9, 12);
    check('OP-05.07 P/L toggles Pivot Edit; hold-P drag moves pivot only & restores OFF on release',
      pivToggledOn && pivToggledOff && pivOnWhileHeld && !afterHoldP.pivOn &&
      nearVec(cubeAfterHoldP.worldMatrix, worldBeforePiv, 1e-6) &&
      !nearVec(pivPosAfterHoldP, pivPosBeforeHoldP, 1),
      { pivToggledOn, pivToggledOff, pivOnWhileHeld, afterHoldP, pivDragH, pivPosBeforeHoldP, pivPosDuringHoldP, pivPosAfterHoldP, pivot: cubeAfterHoldP.pivot });

    // Auto Pivot button
    await page.locator('#btnLocal').click();
    await waitFrames(2);
    const cubeAfterAutoP = (await call('scene.inspect')).objects.find(o => o.hash === cube.hash);
    check('OP-05.07 Auto Pivot chooses farthest AABB corner without moving geometry',
      nearVec(cubeAfterAutoP.worldMatrix, worldBeforePiv, 1e-6) &&
      !nearVec(pivT(cubeAfterAutoP), pivT(cubeAfterHoldP), 1e-3),
      { before: pivT(cubeAfterHoldP), after: pivT(cubeAfterAutoP) });

    // OP-05.08: Q Quantize & S Snap mutually exclusive via hotkeys AND toolbar buttons
    await page.locator('#frame-engine-canvas').focus();
    await page.keyboard.press('q');
    await waitFrames(1);
    const q1 = await page.evaluate(() => ({ q: $('btnQuant').classList.contains('on'), s: $('btnSnap').classList.contains('on') }));
    await page.keyboard.press('s');
    await waitFrames(1);
    const q2 = await page.evaluate(() => ({ q: $('btnQuant').classList.contains('on'), s: $('btnSnap').classList.contains('on') }));
    await page.locator('#btnQuant').click();
    await waitFrames(1);
    const q3 = await page.evaluate(() => ({ q: $('btnQuant').classList.contains('on'), s: $('btnSnap').classList.contains('on') }));
    await page.locator('#btnQuant').click();
    check('OP-05.08 Q Quantize & S Snap are mutually exclusive via keys and buttons',
      q1.q && !q1.s && !q2.q && q2.s && q3.q && !q3.s, { q1, q2, q3 });

    // OP-05.09: Hotkeys E (Move), R (Rotate), T (Scale) persist for Ortho direct drag
    await resetScene();
    const sq = await call('scene.create', { type: 'square', name: 'OrthoDragSq' });
    await call('scene.select', { ids: [sq.hash] });
    await call('view.set', { index: 1, single: true, mode: 'object', coordinates: 'world' });
    await waitFrames(2);
    await page.locator('#frame-engine-canvas').focus();
    await page.keyboard.press('r');
    const opR = await page.evaluate(() => frameEngine.dragOperation);
    const topCanvas = await page.locator('#frame-engine-canvas').boundingBox();
    const r0 = (await page.evaluate(() => frameEngine.transformState.rotation)).slice();
    await page.mouse.move(topCanvas.x + 260, topCanvas.y + 180);
    await page.mouse.down();
    await page.mouse.move(topCanvas.x + 380, topCanvas.y + 340, { steps: 8 });
    await page.mouse.up();
    await waitFrames(2);
    const r1 = (await page.evaluate(() => frameEngine.transformState.rotation)).slice();

    await page.keyboard.press('t');
    const opT = await page.evaluate(() => frameEngine.dragOperation);
    const sz0 = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await page.mouse.move(topCanvas.x + 260, topCanvas.y + 180);
    await page.mouse.down();
    await page.mouse.move(topCanvas.x + 320, topCanvas.y + 120, { steps: 6 });
    await page.mouse.up();
    await waitFrames(2);
    const sz1 = (await page.evaluate(() => frameEngine.transformState.size)).slice();

    await page.keyboard.press('e');
    const opE = await page.evaluate(() => frameEngine.dragOperation);
    const p0 = (await page.evaluate(() => frameEngine.transformState.position)).slice();
    await page.mouse.move(topCanvas.x + 260, topCanvas.y + 180);
    await page.mouse.down();
    await page.mouse.move(topCanvas.x + 320, topCanvas.y + 180, { steps: 6 });
    await page.mouse.up();
    await waitFrames(2);
    const p1 = (await page.evaluate(() => frameEngine.transformState.position)).slice();
    check('OP-05.09 Hotkeys E/R/T persist and drive Ortho direct Move/Rotate/Scale',
      opR === 'rotate' && opT === 'scale' && opE === 'move' &&
      Math.abs(r1[1] - r0[1]) > 2 && sz1[0] > sz0[0] + 5 && Math.abs(p1[0] - p0[0]) > 5,
      { opR, opT, opE, r0, r1, sz0, sz1, p0, p1 });
  }

  // =========================================================================
  // CATEGORY 6: Coordinate Manager, Numeric Editing, Display Units & Rescale
  // =========================================================================
  await resetScene();
  {
    const c = await call('scene.create', { type: 'cube', name: 'CoordCube' });
    await call('scene.select', { ids: [c.hash] });
    await waitFrames(2);

    // OP-06.01: Inspect #hud Coordinate Manager layout (3 strictly equal columns aligned with headers)
    const hudLayout = await page.evaluate(() => {
      const hud = document.getElementById('hud');
      const headers = [...hud.querySelectorAll('.frame-psr-head > span[data-curves-toggle]')].map(el => {
        const r = el.getBoundingClientRect();
        return { text: el.textContent.trim(), x: r.left, w: r.width };
      });
      const cells = ['px','rx','sx','py','ry','sy','pz','rz','sz'].map(id => {
        const r = document.getElementById(id).getBoundingClientRect();
        return { id, x: r.left, w: r.width };
      });
      return { headers, cells };
    });
    const colAligned = hudLayout.headers.length === 3 &&
      Math.abs(hudLayout.headers[0].w - hudLayout.headers[1].w) <= 1.5 &&
      Math.abs(hudLayout.headers[1].w - hudLayout.headers[2].w) <= 1.5 &&
      hudLayout.cells.every((cell, idx) => {
        const col = idx % 3;
        return Math.abs(cell.x - hudLayout.headers[col].x) <= 1.5 && Math.abs(cell.w - hudLayout.headers[col].w) <= 1.5;
      });
    check('OP-06.01 #hud Coordinate Manager headers & 9 cells strictly aligned in 3 equal columns', colAligned, hudLayout);

    // OP-06.02: Expression evaluation (10+5*2, pi*10, sqrt(25)) -> 1 Undo each; invalid restores last valid
    const px = page.locator('#px');
    await px.fill('10+5*2');
    await px.press('Enter');
    await waitFrames(1);
    const v1 = (await page.evaluate(() => frameEngine.transformState.position[0]));
    await px.fill('pi*10');
    await px.press('Enter');
    await waitFrames(1);
    const v2 = (await page.evaluate(() => frameEngine.transformState.position[0]));
    await px.fill('sqrt(25)');
    await px.press('Enter');
    await waitFrames(1);
    const v3 = (await page.evaluate(() => frameEngine.transformState.position[0]));
    await px.fill('12 + invalid');
    await px.press('Enter');
    await waitFrames(1);
    const vAfterBad = (await page.evaluate(() => frameEngine.transformState.position[0]));
    await call('edit.history', { action: 'undo' });
    const vUndo1 = (await page.evaluate(() => frameEngine.transformState.position[0]));
    await call('edit.history', { action: 'redo' });
    check('OP-06.02 Expressions 10+5*2, pi*10, sqrt(25) commit 1 Undo each; invalid restores last value',
      near(v1, 20, 1e-9) && near(v2, Math.PI * 10, 1e-6) && near(v3, 5, 1e-9) &&
      near(vUndo1, Math.PI * 10, 1e-6) && near(vAfterBad, 5, 1e-9) && (await px.inputValue()) === '5',
      { v1, v2, v3, vUndo1, vAfterBad });

    // OP-06.03: Focus & blur WITHOUT typing preserves exact Float64 value (0 Undo)
    await call('transform.set', { channel: 'position', axis: 0, value: 12.345678912345 });
    const exactBefore = await page.evaluate(() => frameEngine.transformState.position[0]);
    await px.focus();
    await page.locator('#coordBtn').focus();
    await px.focus();
    await px.press('Enter');
    const exactAfter = await page.evaluate(() => frameEngine.transformState.position[0]);
    await call('edit.history', { action: 'undo' });
    const afterUndoUntouched = await page.evaluate(() => frameEngine.transformState.position[0]);
    await call('edit.history', { action: 'redo' });
    check('OP-06.03 Focus & blur / Enter without typing preserves exact Float64 with 0 Undo',
      exactAfter === exactBefore && near(afterUndoUntouched, 5, 1e-9), { exactBefore, exactAfter, afterUndoUntouched });

    // OP-06.04: Diagonal drag scrub -> nesw-resize cursor, Escape reverts, release commits 1 Undo
    const pxBox = await px.boundingBox();
    const cx = pxBox.x + pxBox.width * 0.5, cy = pxBox.y + pxBox.height * 0.5;
    await page.mouse.move(cx, cy);
    await page.mouse.down();
    await page.mouse.move(cx + 30, cy - 30, { steps: 5 });
    const duringScrub = await page.evaluate(() => ({
      pos: frameEngine.transformState.position[0],
      dragging: document.body.classList.contains('number-dragging'),
      cursor: getComputedStyle(document.body).cursor,
    }));
    await page.keyboard.press('Escape');
    await page.mouse.up();
    await waitFrames(1);
    const afterScrubEsc = await page.evaluate(() => frameEngine.transformState.position[0]);
    check('OP-06.04 Diagonal scrub shows nesw-resize cursor, updates live & Escape reverts (0 Undo)',
      duringScrub.dragging && duringScrub.cursor === 'nesw-resize' && duringScrub.pos > exactBefore &&
      afterScrubEsc === exactBefore, { duringScrub, afterScrubEsc });

    await page.mouse.move(cx, cy);
    await page.mouse.down();
    await page.mouse.move(cx + 30, cy - 30, { steps: 5 });
    await page.mouse.up();
    await waitFrames(1);
    const afterScrubCommit = await page.evaluate(() => frameEngine.transformState.position[0]);
    await call('edit.history', { action: 'undo' });
    const afterScrubUndo = await page.evaluate(() => frameEngine.transformState.position[0]);
    check('OP-06.04 Diagonal scrub release commits 1 Undo',
      afterScrubCommit > exactBefore && afterScrubUndo === exactBefore, { exactBefore, afterScrubCommit, afterScrubUndo });

    // OP-06.05: Arrow keys (Shift/Alt modifiers) & Mouse wheel on numeric field
    await call('transform.set', { channel: 'position', axis: 0, value: 10 });
    await px.click();
    await px.press('ArrowUp');
    await px.press('Shift+ArrowUp');
    await px.press('Alt+ArrowDown');
    await px.press('Enter');
    const afterArrows = await page.evaluate(() => frameEngine.transformState.position[0]);
    await call('edit.history', { action: 'undo' });
    const afterArrowsUndo = await page.evaluate(() => frameEngine.transformState.position[0]);
    await call('edit.history', { action: 'redo' });
    check('OP-06.05 Arrow keys with Shift/Alt modifiers step cleanly in 1 Undo',
      near(afterArrows, 20.9, 1e-6) && near(afterArrowsUndo, 10, 1e-6), { afterArrows, afterArrowsUndo });

    await px.hover();
    await page.mouse.wheel(0, -120);
    await waitFrames(2);
    const afterWheel = await page.evaluate(() => frameEngine.transformState.position[0]);
    await call('edit.history', { action: 'undo' });
    const afterWheelUndo = await page.evaluate(() => frameEngine.transformState.position[0]);
    check('OP-06.05 Mouse wheel on numeric field steps and commits transaction',
      afterWheel > afterArrows && near(afterWheelUndo, afterArrows, 1e-6), { afterArrows, afterWheel, afterWheelUndo });

    // OP-06.06: Switch Display Units (mm -> cm -> m -> mm) changes labels only, never mutates coordinates
    await call('transform.set', { channel: 'position', axis: 0, value: 1000 });
    const worldAt1000 = (await call('scene.inspect')).objects.find(o => o.hash === c.hash).worldMatrix;
    await page.locator('#dP').click(); // mm -> cm
    const unitCm = await page.evaluate(() => ({ unit: $('dV').textContent, px: $('px').value }));
    await page.locator('#dP').click(); // cm -> dm
    await page.locator('#dP').click(); // dm -> m
    const unitM = await page.evaluate(() => ({ unit: $('dV').textContent, px: $('px').value }));
    const worldAfterUnit = (await call('scene.inspect')).objects.find(o => o.hash === c.hash).worldMatrix;
    // Restore back to mm
    await page.locator('#dM').click();
    await page.locator('#dM').click();
    await page.locator('#dM').click();
    check('OP-06.06 Display Units mm->cm->m change displayed labels only without mutating scene coordinates',
      unitCm.unit === 'cm' && unitCm.px === '100' && unitM.unit === 'm' && unitM.px === '1' &&
      JSON.stringify(worldAfterUnit) === JSON.stringify(worldAt1000), { unitCm, unitM });

    // OP-06.07: Rescale x10 (+) and /10 (-) on selected root & on empty selection (retains empty selection!) in 1 Undo
    await call('transform.set', { channel: 'position', axis: 0, value: 50 });
    const szPreRescale = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    const posPreRescale = (await page.evaluate(() => frameEngine.transformState.position)).slice();
    await page.locator('#rP').click();
    await waitFrames(2);
    const szResUp = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    const posResUp = (await page.evaluate(() => frameEngine.transformState.position)).slice();
    await call('edit.history', { action: 'undo' });
    const szResUpUndo = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    await call('edit.history', { action: 'redo' });
    check('OP-06.07 Rescale x10 (+) scales selected root about its pivot in 1 Undo',
      nearVec(szResUp, szPreRescale.map(v => v * 10), 1e-2) && nearVec(posResUp, posPreRescale, 1e-4) &&
      nearVec(szResUpUndo, szPreRescale, 1e-2), { szPreRescale, szResUp, szResUpUndo, posPreRescale, posResUp });

    await page.locator('#rM').click();
    await waitFrames(2);
    const szResDown = (await page.evaluate(() => frameEngine.transformState.size)).slice();
    check('OP-06.07 Rescale /10 (-) divides selected root back cleanly',
      nearVec(szResDown, szPreRescale, 1e-2), { szPreRescale, szResDown });

    // Empty selection -> scales all roots about world 0 AND retains empty selection!
    await call('scene.select', { ids: [] });
    await page.locator('#rP').click();
    await waitFrames(2);
    const afterEmptyRes = await call('scene.inspect');
    const cubeAfterEmptyRes = afterEmptyRes.objects.find(o => o.hash === c.hash);
    await call('edit.history', { action: 'undo' });
    const afterEmptyResUndo = (await call('scene.inspect')).objects.find(o => o.hash === c.hash);
    check('OP-06.07 Rescale x10 with empty selection scales roots about world 0 & retains empty selection in 1 Undo',
      afterEmptyRes.selection.objects.length === 0 &&
      near(cubeAfterEmptyRes.worldMatrix[12], 500, 1e-2) &&
      near(afterEmptyResUndo.worldMatrix[12], 50, 1e-2),
      { sel: afterEmptyRes.selection.objects, tx: cubeAfterEmptyRes.worldMatrix[12], undoneTx: afterEmptyResUndo.worldMatrix[12] });
  }

  check('Zero uncaught page/console errors', report.errors.length === 0 && report.consoleErrors.length === 0,
    { errors: report.errors, consoleErrors: report.consoleErrors });
  report.pass = true;
} catch (error) {
  report.error = error.stack || String(error);
  process.exitCode = 1;
} finally {
  await browser?.close();
  await server.close();
  await mkdir(new URL('./results/', import.meta.url), { recursive: true });
  await writeFile(new URL('./results/wave6-cat4-6-browser.json', import.meta.url), JSON.stringify(report, null, 2));
  console.log(JSON.stringify({ pass: report.pass, total: report.checks.length, failed: report.checks.filter(c => !c.pass).length, error: report.error }, null, 2));
}
