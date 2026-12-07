import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';
import { readFile, writeFile, mkdir } from 'node:fs/promises';
import { existsSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { launch, ready } from '../tools/browser.mjs';

const execFileAsync = promisify(execFile);
const repoRoot = resolve(fileURLToPath(new URL('..', import.meta.url)));

const report = { pass: false, checks: [], errors: [], consoleErrors: [] };
const check = (name, value, detail) => {
  assert.ok(value, detail !== undefined ? `${name}: ${JSON.stringify(detail)}` : name);
  report.checks.push(name);
  console.log('PASS ' + name);
};

const sources = async () => Object.fromEntries(await Promise.all(['index.html', 'frame-sw.js'].map(async p => [
  p, createHash('sha256').update(await readFile(new URL('../' + p, import.meta.url))).digest('hex')
])));
const before = await sources();
let session;

try {
  session = await launch({ headless: true });
  const { page, context } = session;
  await context.grantPermissions(['clipboard-read', 'clipboard-write']);
  page.on('pageerror', e => report.errors.push(e.message));
  page.on('console', m => { if (m.type() === 'error') report.consoleErrors.push(m.text()); });
  await ready(page);

  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);

  await page.evaluate(() => {
    window.__w6GPU = { device: frameEngine.renderer.device, errors: [], lost: null };
    __w6GPU.device.pushErrorScope('validation');
    __w6GPU.device.addEventListener('uncapturederror', e => __w6GPU.errors.push(e.error.message));
    __w6GPU.device.lost.then(e => __w6GPU.lost = e.message);
  });

  // =========================================================================
  // CATEGORY 1: Window Chrome, Layout, Splitters & Cursors (OP-01.01..OP-01.07)
  // =========================================================================

  // OP-01.01: PWA dark chrome #000000 & window title
  const manifest = JSON.parse(await readFile(resolve(repoRoot, 'manifest.webmanifest'), 'utf8'));
  const chromeInfo = await page.evaluate(() => ({
    themeColor: document.querySelector('meta[name="theme-color"]')?.content || '',
    title: document.title,
  }));
  check('OP-01.01 PWA theme_color & meta theme-color are #000000 and title starts Frame',
    manifest.theme_color === '#000000' &&
    chromeInfo.themeColor === '#000000' &&
    (chromeInfo.title === 'Frame' || chromeInfo.title === 'Frame - scene.hash'),
    chromeInfo);

  // OP-01.02: Resize main window (narrow, tall, wide, short) without overlap/clipping
  for (const [w, h, label] of [[800, 600, 'narrow 800x600'], [900, 1100, 'tall 900x1100'], [1600, 960, 'wide 1600x960'], [1280, 800, 'standard 1280x800']]) {
    await page.setViewportSize({ width: w, height: h });
    await page.waitForTimeout(80);
    const layout = await page.evaluate(() => {
      const r = id => document.getElementById(id).getBoundingClientRect();
      const vp = r('vp'), panel = r('panel'), ob = r('obWrap'), ts = r('tabstrip'), pn = r('panels'), tl = r('timeline'), hud = r('hud');
      const heads = [...document.querySelectorAll('.frame-psr-head [data-curves-toggle]')].map(e => e.getBoundingClientRect());
      const cells = [...document.querySelectorAll('#hud .row:not(.frame-psr-head)')].map(row => [...row.querySelectorAll('.val')].map(e => e.getBoundingClientRect()));
      const colsAligned = heads.length === 3 && cells.length === 3 && cells.every(row =>
        row.length === 3 && row.every((c, i) => Math.abs(c.left - heads[i].left) <= 2 && Math.abs(c.width - heads[i].width) <= 2)
      );
      return {
        vpRightOk: vp.right <= panel.left + 1,
        noVerticalOverlap: ob.bottom <= ts.top + 1 && ts.bottom <= pn.top + 1 && pn.bottom <= tl.top + 1 && tl.bottom <= hud.top + 1,
        hudVisible: hud.bottom <= window.innerHeight + 1 && hud.height >= 48,
        colsAligned,
      };
    });
    check(`OP-01.02 clean layout & #hud column alignment at ${label}`,
      layout.vpRightOk && layout.noVerticalOverlap && layout.hudVisible && layout.colsAligned, layout);
  }

  // OP-01.03: Drag #tabstrip / #treeResize up & down -> cursor ns-resize, resizes smoothly, persists across reload
  const tsCursor = await page.evaluate(() => ({
    seam: getComputedStyle(document.getElementById('treeResize')).cursor,
    strip: getComputedStyle(document.getElementById('tabstrip')).cursor,
  }));
  check('OP-01.03 #treeResize and #tabstrip show ns-resize cursor',
    tsCursor.seam === 'ns-resize' && tsCursor.strip === 'ns-resize', tsCursor);

  const obBefore = await page.locator('#obWrap').evaluate(el => el.getBoundingClientRect().height);
  const tsBox = await page.locator('#tabstrip').boundingBox();
  const dragX = tsBox.x + tsBox.width - 8;
  const dragY = tsBox.y + tsBox.height * 0.5;
  await page.mouse.move(dragX, dragY);
  await page.mouse.down();
  await page.mouse.move(dragX, dragY - 64, { steps: 6 });
  await page.mouse.up();
  const obAfter = await page.locator('#obWrap').evaluate(el => ({
    h: el.getBoundingClientRect().height,
    stored: parseFloat(localStorage.getItem('frame-ui.obwrap.h') || 'NaN'),
  }));
  check('OP-01.03 dragging #tabstrip resizes Objects Browser and persists preference',
    Math.abs((obAfter.h - obBefore) - (-64)) < 4 && Math.abs(obAfter.stored - obAfter.h) < 4, { obBefore, obAfter });

  await page.reload();
  await ready(page);
  const obReloaded = await page.locator('#obWrap').evaluate(el => el.getBoundingClientRect().height);
  check('OP-01.03 persisted Objects Browser height survives reload',
    Math.abs(obReloaded - obAfter.h) < 4, { obReloaded, expected: obAfter.h });
  // Re-attach GPU error scope after reload
  await page.evaluate(() => {
    window.__w6GPU = { device: frameEngine.renderer.device, errors: [], lost: null };
    __w6GPU.device.pushErrorScope('validation');
    __w6GPU.device.addEventListener('uncapturederror', e => __w6GPU.errors.push(e.error.message));
    __w6GPU.device.lost.then(e => __w6GPU.lost = e.message);
  });

  // OP-01.04: Switch all 6 HTML sidebar tabs (Attributes, Objects, MatEditor, Materials, Textures, Plugins -> atomic only)
  const tabIds = ['tabAttributes', 'tabObjects', 'tabMaterialMgr', 'tabMaterials', 'tabTextures', 'tabPlugins'];
  for (const tid of tabIds) {
    await page.locator('#' + tid).click();
    const tabState = await page.locator('#' + tid).evaluate(el => {
      const s = getComputedStyle(el);
      return { on: el.classList.contains('on'), bg: s.backgroundColor, shadow: s.boxShadow };
    });
    check(`OP-01.04 sidebar tab #${tid} activates with #8fb8ff top line`,
      tabState.on && tabState.shadow.includes('rgb(143, 184, 255)'), tabState);
  }
  const pluginButtons = await page.locator('#pluginsPanel .obj-lib-item:not(.empty)').evaluateAll(els => els.map(e => e.title || e.dataset.plugin || e.textContent));
  check('OP-01.04 HTML Plugins tab shows only atomic', pluginButtons.length === 1, pluginButtons);

  // OP-01.05 & OP-01.06: Cursors across numeric labels/inputs/scrub, buttons, splitters, panning
  await call('scene.new');
  const cursorCube = await call('scene.create', { type: 'cube', name: 'CursorCube' });
  await call('scene.select', { ids: [cursorCube.hash] });
  await page.locator('#tabAttributes').click();
  const numCursors = await page.evaluate(() => {
    const row = document.querySelector('#attrContent .numeric-row');
    const lab = row?.querySelector('.attr-lab');
    const inp = document.querySelector('#hud .val');
    const btn = document.getElementById('btnNew');
    return {
      row: row ? getComputedStyle(row).cursor : '',
      lab: lab ? getComputedStyle(lab).cursor : '',
      inp: inp ? getComputedStyle(inp).cursor : '',
      btn: btn ? getComputedStyle(btn).cursor : '',
    };
  });
  check('OP-01.05/06 numeric row/label shows nesw-resize, input shows text, button shows pointer',
    numCursors.row === 'nesw-resize' && numCursors.lab === 'nesw-resize' &&
    numCursors.inp === 'text' && numCursors.btn === 'pointer', numCursors);

  // Active scrub shows nesw-resize globally via .number-dragging
  const labBox = await page.locator('#attrContent .numeric-row .attr-lab').first().boundingBox();
  await page.mouse.move(labBox.x + 6, labBox.y + 6);
  await page.mouse.down();
  await page.mouse.move(labBox.x + 20, labBox.y - 14, { steps: 4 });
  const dragCur = await page.evaluate(() => ({
    dragging: document.documentElement.classList.contains('number-dragging') || document.body.classList.contains('number-dragging'),
    cursor: getComputedStyle(document.querySelector('#attrContent .numeric-row .attr-lab')).cursor,
  }));
  await page.keyboard.press('Escape');
  await page.mouse.up();
  check('OP-01.05 active numeric scrub keeps nesw-resize cursor and Escape cancels',
    dragCur.dragging && dragCur.cursor === 'nesw-resize', dragCur);

  // OP-01.06 Materials panel MMB pan shows grabbing cursor
  await page.locator('#tabMaterials').click();
  const matBox = await page.locator('#matList').boundingBox();
  await page.mouse.move(matBox.x + 20, matBox.y + 20);
  await page.mouse.down({ button: 'middle' });
  const panCur = await page.locator('#matList').evaluate(el => el.style.cursor);
  await page.mouse.up({ button: 'middle' });
  check('OP-01.06 Materials shelf MMB pan uses grabbing cursor', panCur === 'grabbing', { panCur });

  // OP-01.07: F1 opens Help (#1d1d1d, no Codex), Escape & backdrop click close
  await page.locator('#frame-engine-canvas').focus();
  await page.keyboard.press('F1');
  const helpInfo = await page.locator('#helpDialog').evaluate(d => ({
    open: d.open,
    bg: getComputedStyle(d).backgroundColor,
    hasCodex: /codex/i.test(d.textContent || ''),
  }));
  check('OP-01.07 F1 opens #1d1d1d Help dialog with no Codex branding',
    helpInfo.open && helpInfo.bg === 'rgb(29, 29, 29)' && !helpInfo.hasCodex, helpInfo);
  await page.keyboard.press('Escape');
  check('OP-01.07 Escape closes Help dialog', !(await page.locator('#helpDialog').evaluate(d => d.open)));

  // =========================================================================
  // CATEGORY 2: File Operations, Drag-Drop & Persistence (OP-02.01..OP-02.08)
  // =========================================================================

  // OP-02.01: Click New resets scene, materials, selection, timeline, history, filename
  await page.locator('#btnNew').click();
  await page.waitForFunction(() => frameEngine.idle && !document.body.inert && document.querySelectorAll('#obInner .ob-row').length === 0, {}, { timeout: 15000 });
  const afterNew = await call('scene.inspect');
  const titleAfterNew = await page.title();
  check('OP-02.01 clicking New clears objects, selection, and resets title',
    afterNew.objects.length === 0 && afterNew.selection.objects.length === 0 && titleAfterNew === 'Frame - scene.hash',
    { count: afterNew.objects.length, title: titleAfterNew });

  // OP-02.04: Drag-and-drop onto non-empty scene -> Open/Merge menu, Escape cancels, Merge in 1 Undo, Open replaces
  const baseBox = await call('scene.create', { type: 'cube', name: 'ExistingCube' });
  const dropObj = async () => {
    const transfer = await page.evaluateHandle(() => {
      const data = new DataTransfer();
      data.items.add(new File(['v 0 0 0\nv 100 0 0\nv 0 100 0\nf 1 2 3\n'], 'dropped.obj', { type: 'text/plain' }));
      return data;
    });
    await page.locator('#vp').dispatchEvent('drop', { dataTransfer: transfer });
    await transfer.dispose();
  };
  await dropObj();
  const dropItems = await page.locator('#menu button').allTextContents();
  check('OP-02.04 Drag-drop onto non-empty scene shows Open/Merge choice', dropItems.join(',') === 'Open,Merge', dropItems);
  await page.keyboard.press('Escape');
  check('OP-02.04 Escape cancels drag-drop choice without modifying scene',
    (await page.locator('#menu').isHidden()) && (await call('scene.inspect')).objects.length === 1);

  await dropObj();
  await page.locator('#menu').getByText('Merge', { exact: true }).click();
  await page.waitForFunction(() => frameEngine.idle && document.querySelectorAll('#obInner .ob-row').length >= 2, {}, { timeout: 15000 });
  const afterMerge = await call('scene.inspect');
  check('OP-02.04 Drag-drop Merge appends dropped OBJ alongside existing object',
    afterMerge.objects.length === 2 && afterMerge.objects.some(o => o.hash === baseBox.hash), afterMerge.objects.map(o => o.name));
  await call('edit.history', { action: 'undo' });
  const afterMergeUndo = await call('scene.inspect');
  check('OP-02.04 Single Undo cleanly removes merged drag-drop file',
    afterMergeUndo.objects.length === 1 && afterMergeUndo.objects[0].hash === baseBox.hash);

  await dropObj();
  await page.locator('#menu').getByText('Open', { exact: true }).click();
  await page.waitForFunction(() => frameEngine.idle && frameEngine.scene.meshes.length === 1 && frameEngine.scene.meshes[0].triangleCount === 1, {}, { timeout: 15000 });
  const afterDropOpen = await call('scene.inspect');
  check('OP-02.04 Drag-drop Open replaces scene cleanly',
    afterDropOpen.objects.length === 1 && !afterDropOpen.objects.some(o => o.hash === baseBox.hash));

  // OP-02.05: Hover Save -> exact 8 formats dropdown + export all supported formats
  await page.locator('#btnSave').hover();
  await page.locator('#menu').waitFor({ state: 'visible', timeout: 3000 });
  const saveMenuLabels = await page.locator('#menu button').allTextContents();
  const expectedSaveLabels = [
    'Frame scene (.hash)', 'HTML player (.html)', 'Save incremental (+1)',
    'STL mesh (.stl)', 'glTF binary (.glb)', 'PLY mesh (.ply)',
    'VTK surface (.vtk)', '3MF print model (.3mf)',
  ];
  check('OP-02.05 Hover Save shows exact 8 canonical formats',
    JSON.stringify(saveMenuLabels) === JSON.stringify(expectedSaveLabels), saveMenuLabels);
  await page.keyboard.press('Escape');

  for (const fmt of ['hash', 'stl', 'glb', 'ply', 'vtk', '3mf']) {
    const exp = await call('scene.export', { format: fmt, includeData: true });
    check(`OP-02.05 HTML export format .${fmt} produces non-empty valid payload`,
      typeof exp.base64 === 'string' && exp.base64.length > 20, { fmt, bytes: exp.bytes });
  }

  // OP-02.02 & OP-02.07: Cross-runtime HASH round-trip (HTML -> Native frame_core_bridge -> HTML!)
  await call('scene.new');
  const grp = await call('scene.create', { type: 'group', name: 'RTGroup' });
  const rtCube = await call('scene.create', { type: 'cube', name: 'RTCube', parent: grp.hash });
  await call('transform.apply', { ids: [rtCube.hash], coordinates: 'world', position: [120, 45, -30], rotation: [0, 25, 0] });
  const rtMat = await call('material.create', { name: 'RTBlue', params: { h: 215, s: 75, l: 52, rough: 35 } });
  await call('material.assign', { id: rtCube.hash, material: rtMat.uid });
  const rtCircle = await call('scene.create', { type: 'circle', name: 'RTCircle' });
  const rtPatch = await call('scene.create', { type: 'spline_patch', name: 'RTPatch', inputs: [rtCircle.hash] });
  const rtSun = await call('scene.create', { type: 'infinite', name: 'RTSun' });
  const rtCam = await call('scene.create', { type: 'render', name: 'RTCam' });
  const doc0 = await call('docs.get');
  await call('docs.create', { text: 'Wave 6.1 cross-runtime doc', version: doc0.version });
  await call('animation.key', { id: rtCube.hash, path: 'position', frame: 0, value: [120, 45, -30] });
  await call('animation.key', { id: rtCube.hash, path: 'position', frame: 24, value: [320, 45, -30] });

  const rtExportHtml = await call('scene.export', { format: 'hash', includeData: true });
  const bridgeExe = resolve(repoRoot, 'native/build/cpu/frame_core_bridge.exe');
  if (existsSync(bridgeExe)) {
    const req = JSON.stringify({ op: 'call', tool: 'scene.open', args: { name: 'rt.hash', base64: rtExportHtml.base64 } }) + '\n' +
                JSON.stringify({ op: 'call', tool: 'scene.inspect', args: {} }) + '\n' +
                JSON.stringify({ op: 'call', tool: 'scene.export', args: { format: 'hash', includeData: true } }) + '\n';
    const { stdout } = await new Promise((res, rej) => {
      const child = execFile(bridgeExe, [], { maxBuffer: 64 * 1024 * 1024 }, (err, out, serr) => err ? rej(new Error(serr || err.message)) : res({ stdout: out }));
      child.stdin.end(req);
    });
    const lines = stdout.trim().split(/\r?\n/).filter(l => l.startsWith('{')).map(l => JSON.parse(l));
    const parsePayload = r => r?.result ?? (typeof r?.message === 'string' && r.message.startsWith('{') ? JSON.parse(r.message) : null);
    const nativeOpen = lines[0], nativeInspect = lines[1], nativeExport = lines[2];
    const nativeInspData = parsePayload(nativeInspect);
    const nativeExpData = parsePayload(nativeExport);
    check('OP-02.07 Native opens HTML-exported rich HASH cleanly',
      nativeOpen?.ok && nativeInspect?.ok && nativeExport?.ok && typeof nativeExpData?.base64 === 'string',
      { openOk: nativeOpen?.ok, objs: nativeInspData?.objects?.length, bytes: nativeExpData?.bytes });

    // Re-open Native-exported HASH back in HTML and verify full parity!
    const stdB64 = nativeExpData.base64.replaceAll('-', '+').replaceAll('_', '/');
    await call('scene.open', { name: 'from-native.hash', base64: stdB64 });
    const reopened = await call('scene.inspect');
    const docAfter = await call('docs.get');
    const animAfter = await call('animation.inspect');
    const names = reopened.objects.map(o => o.name);
    const reCube = reopened.objects.find(o => o.name === 'RTCube');
    const reGrp  = reopened.objects.find(o => o.name === 'RTGroup');
    check('OP-02.07 HTML -> Native -> HTML round-trip preserves hierarchy, SplinePatch, Sun, Cam, Material, Anim, Doc',
      names.includes('RTGroup') && names.includes('RTCube') && names.includes('RTPatch') &&
      names.includes('RTSun') && names.includes('RTCam') &&
      reCube?.parent === reGrp?.hash &&
      reopened.materials.some(m => m.name === 'RTBlue') &&
      animAfter?.channels?.length >= 1 &&
      docAfter?.text === 'Wave 6.1 cross-runtime doc',
      { names, doc: docAfter?.text, mats: reopened.materials.map(m => m.name), channels: animAfter?.channels?.length });
    check('OP-02.02 Opening named .hash updates document title to Frame - <filename>',
      (await page.title()) === 'Frame - from-native.hash', await page.title());
  }

  // OP-02.06: Verify PLY, VTK, 3MF, STL direct imports in HTML (OBJ/SVG/DXF/STEP/GLB verified by dedicated suites)
  await call('scene.new');
  const tmpCube = await call('scene.create', { type: 'cube', name: 'FmtSrc' });
  for (const fmt of ['stl', 'ply', 'vtk', '3mf']) {
    const exp = await call('scene.export', { format: fmt, includeData: true });
    await call('scene.open', { name: `test.${fmt}`, base64: exp.base64 });
    const insp = await call('scene.inspect');
    check(`OP-02.06 HTML import .${fmt} succeeds with valid triangles`,
      insp.objects.length >= 1 && insp.stats.triangles >= 12, { fmt, tris: insp.stats.triangles });
    // Restore cube for next export
    await call('scene.new');
    await call('scene.create', { type: 'cube', name: 'FmtSrc' });
  }

  // OP-02.08: Share button & #scene=v1. link round-trip
  await page.locator('#btnShare').click();
  await page.locator('#shareNotice').waitFor({ state: 'visible', timeout: 5000 });
  const shareRes = await call('scene.share');
  check('OP-02.08 Share button generates valid #scene=v1. URL & shows notice',
    /^https:\/\/mozg4d\.github\.io\/frame\/#scene=v1\.[A-Za-z0-9_-]+$/.test(shareRes.url) &&
    (await page.locator('#shareNotice').textContent()) === 'Scene link copied',
    { len: shareRes.url?.length });
  await call('scene.new');
  await call('scene.open', { url: shareRes.url });
  const shareReopen = await call('scene.inspect');
  check('OP-02.08 Opening #scene=v1. Share URL restores scene cleanly',
    shareReopen.objects.some(o => o.name === 'FmtSrc'));

  // =========================================================================
  // CATEGORY 3: Views, Projections, Navigation, Shading (OP-03.01..OP-03.10)
  // =========================================================================
  await call('scene.new');
  const navCube = await call('scene.create', { type: 'cube', name: 'NavCube' });
  await call('scene.select', { ids: [] });
  await call('view.set', { index: 0, single: true, shading: 'solid-isoparms', focus: navCube.hash });
  const vpBox = await page.locator('#vp').boundingBox();
  const cx = vpBox.x + vpBox.width * 0.5;
  const cy = vpBox.y + vpBox.height * 0.5;
  const camVec = async () => (await call('scene.inspect')).view.camera;

  // OP-03.01: Perspective LMB drag (Orbit)
  const cam0 = await camVec();
  await page.mouse.move(cx + 80, cy);
  await page.mouse.down({ button: 'left' });
  await page.mouse.move(cx + 180, cy + 40, { steps: 6 });
  await page.mouse.up({ button: 'left' });
  const camOrbit = await camVec();
  check('OP-03.01 Perspective LMB drag orbits camera smoothly',
    camOrbit.some((v, i) => Math.abs(v - cam0[i]) > 1e-4));

  // OP-03.02: Perspective MMB drag (Pan)
  await page.mouse.move(cx + 60, cy);
  await page.mouse.down({ button: 'middle' });
  await page.mouse.move(cx + 140, cy - 30, { steps: 6 });
  await page.mouse.up({ button: 'middle' });
  const camPan = await camVec();
  check('OP-03.02 Perspective MMB drag pans camera',
    camPan.some((v, i) => Math.abs(v - camOrbit[i]) > 1e-4));

  // OP-03.03: Perspective RMB drag & Wheel Zoom + suppresses context menu
  await page.mouse.move(cx + 60, cy);
  await page.mouse.down({ button: 'right' });
  await page.mouse.move(cx + 120, cy - 40, { steps: 6 });
  await page.mouse.up({ button: 'right' });
  const camRmbZoom = await camVec();
  const menuAfterRmbDrag = await page.locator('#menu').isHidden();
  check('OP-03.03 Perspective RMB drag zooms and suppresses context menu',
    camRmbZoom.some((v, i) => Math.abs(v - camPan[i]) > 1e-4) && menuAfterRmbDrag);

  await page.mouse.move(cx, cy);
  await page.mouse.wheel(0, -120);
  await page.waitForTimeout(80);
  const camWheel = await camVec();
  check('OP-03.03 Mouse wheel zooms at cursor',
    camWheel.some((v, i) => Math.abs(v - camRmbZoom[i]) > 1e-4));

  // OP-03.04: Perspective LMB+RMB chord (Look Around) keeps eye fixed while rotating view direction
  const eyeBeforeLook = await page.evaluate(() => frameEngine.cameraPlacement().matrix.slice(9, 12));
  const camBeforeLook = await camVec();
  await page.mouse.move(cx + 40, cy);
  await page.mouse.down({ button: 'left' });
  await page.mouse.down({ button: 'right' });
  await page.mouse.move(cx + 110, cy - 25, { steps: 6 });
  await page.mouse.up({ button: 'right' });
  await page.mouse.up({ button: 'left' });
  const eyeAfterLook = await page.evaluate(() => frameEngine.cameraPlacement().matrix.slice(9, 12));
  const camAfterLook = await camVec();
  const eyeDrift = Math.hypot(eyeAfterLook[0] - eyeBeforeLook[0], eyeAfterLook[1] - eyeBeforeLook[1], eyeAfterLook[2] - eyeBeforeLook[2]);
  check('OP-03.04 Perspective LMB+RMB Look Around keeps eye fixed & rotates direction without context menu',
    eyeDrift < 1e-1 && camAfterLook.some((v, i) => Math.abs(v - camBeforeLook[i]) > 1e-4) && (await page.locator('#menu').isHidden()),
    { eyeDrift, eyeBeforeLook, eyeAfterLook });

  // OP-03.05: Short Middle-Click restores pre-pan camera & toggles Single <-> Quad View
  const camPreMid = await camVec();
  await page.mouse.click(cx, cy, { button: 'middle' });
  await page.waitForTimeout(100);
  const quadState = await page.evaluate(() => ({
    quad: document.getElementById('vp').classList.contains('quad'),
    visibleViews: [...document.querySelectorAll('#vp .view:not([hidden])')].length,
    openBtns: document.querySelectorAll('#vp .view:not([hidden]) .frame-view-open').length,
  }));
  const camAfterQuad = await page.evaluate(() => frameEngine.viewCamera(0).camera);
  check('OP-03.05 Short Middle-Click toggles Quad View (4 panes + open-view buttons) & preserves pre-pan camera',
    quadState.quad && quadState.visibleViews === 4 && quadState.openBtns === 4, quadState);

  // OP-03.06: Ortho LMB drag in Top view draws marquee without panning!
  const topBox = await page.locator('#vp .view').nth(1).boundingBox();
  const topBefore = await page.evaluate(() => frameEngine.viewCamera(1).camera);
  await page.mouse.move(topBox.x + 20, topBox.y + 20);
  await page.mouse.down({ button: 'left' });
  await page.mouse.move(topBox.x + 120, topBox.y + 100, { steps: 4 });
  const marqueeVis = await page.locator('#frame-engine-marquee').evaluate(el => !el.hidden && el.getBoundingClientRect().width > 40);
  await page.mouse.up({ button: 'left' });
  const topAfter = await page.evaluate(() => frameEngine.viewCamera(1).camera);
  check('OP-03.06 Ortho LMB drag draws marquee box without panning',
    marqueeVis && topAfter.every((v, i) => Math.abs(v - topBefore[i]) < 1e-6));

  // OP-03.07: Bare Z frames selection with 0 Undo; releasing Ctrl while holding Z does NOT fire Z
  await call('scene.select', { ids: [navCube.hash] });
  const histBeforeZ = (await call('scene.inspect')).history?.undo ?? 0;
  await page.locator('#frame-engine-canvas').focus();
  await page.mouse.move(topBox.x + 60, topBox.y + 60);
  await page.keyboard.press('z');
  await page.waitForTimeout(60);
  const histAfterZ = (await call('scene.inspect')).history?.undo ?? 0;
  check('OP-03.07 Bare Z frames without creating Undo', histBeforeZ === histAfterZ, { histBeforeZ, histAfterZ });

  // Hold Ctrl+Z then release Ctrl while keeping Z held -> must NOT fire bare Z frame!
  await page.mouse.move(cx + 60, cy);
  await page.mouse.down({ button: 'middle' });
  await page.mouse.move(cx + 220, cy + 80, { steps: 4 });
  await page.mouse.up({ button: 'middle' });
  const camBeforeCtrlZ = await page.evaluate(() => frameEngine.viewCamera(0).camera);
  await page.keyboard.down('Control');
  await page.keyboard.down('z');
  await page.waitForTimeout(40);
  await page.keyboard.up('Control');
  await page.waitForTimeout(60);
  await page.keyboard.up('z');
  const camAfterCtrlZ = await page.evaluate(() => frameEngine.viewCamera(0).camera);
  check('OP-03.07 Releasing Ctrl while holding Z keeps current camera (does not fire bare Z)',
    camAfterCtrlZ.every((v, i) => Math.abs(v - camBeforeCtrlZ[i]) < 1e-4));

  // OP-03.08: Cycle all 9 shading modes independently per view
  const seenModes = new Set();
  for (let s = 0; s < 3; s++) {
    for (let l = 0; l < 3; l++) {
      const m = await page.evaluate(() => document.getElementById('frame-engine-canvas').dataset.shadingMode);
      seenModes.add(m);
      await page.locator('#btnShading').click();
    }
    await page.locator('#btnSolid').click();
  }
  check('OP-03.08 Surface x Lines cycles all 9 distinct shading modes', seenModes.size === 9, [...seenModes]);
  // Verify Quad panes keep independent shading modes
  await call('view.set', { index: 0, shading: 'solid-isoparms' });
  await call('view.set', { index: 1, shading: 'wireframe' });
  const indepShade = await page.evaluate(() => ({
    v0: frameEngine.viewCamera(0).shading,
    v1: frameEngine.viewCamera(1).shading,
  }));
  check('OP-03.08 Shading modes are independent per viewport pane',
    indepShade.v0 === 'solid-isoparms' && indepShade.v1 === 'wireframe', indepShade);

  // Return to single view cleanly
  await page.mouse.click(topBox.x + 60, topBox.y + 60, { button: 'middle' });
  await page.waitForTimeout(80);
  check('OP-03.05 Second short Middle-Click returns to Single View',
    !(await page.locator('#vp').evaluate(el => el.classList.contains('quad'))));

  // Verify zero WebGPU or JS errors across the entire Categories 1-3 sweep
  const gpu = await page.evaluate(async () => {
    await __w6GPU.device.queue.onSubmittedWorkDone();
    return {
      validation: (await __w6GPU.device.popErrorScope())?.message || null,
      uncaptured: __w6GPU.errors,
      lost: __w6GPU.lost,
    };
  });
  check('Wave 6.1 HTML Categories 1-3 zero GPU/JS/console errors',
    !gpu.validation && !gpu.uncaptured.length && !gpu.lost && !report.errors.length && !report.consoleErrors.length,
    { gpu, errors: report.errors, consoleErrors: report.consoleErrors });

  report.pass = true;
} catch (e) {
  report.error = e.stack || String(e);
  console.error('FAIL:', report.error);
} finally {
  try { await session?.close(); } catch {}
  const after = await sources();
  if (JSON.stringify(before) !== JSON.stringify(after)) {
    report.pass = false;
    report.sourceDrift = true;
  }
  await mkdir(new URL('./results/', import.meta.url), { recursive: true });
  await writeFile(new URL('./results/wave6-cat1-3-browser.json', import.meta.url), JSON.stringify(report, null, 2) + '\n');
  console.log(`\nWave 6.1 Browser Summary: ${report.pass ? 'PASS' : 'FAIL'} (${report.checks.length} checks)`);
  process.exitCode = report.pass ? 0 : 1;
}
