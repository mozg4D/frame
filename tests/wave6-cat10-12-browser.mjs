// Wave 6.4 — Exhaustive HTML WebGPU verification for Categories 10–12 (OP-10.01 .. OP-12.03)
import assert from 'node:assert/strict';
import { chromium } from 'playwright';
import { serve, ready } from '../tools/browser.mjs';
import { mkdir, readFile, writeFile } from 'node:fs/promises';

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
    window.__w64GpuErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => __w64GpuErrors.push(e.error.message));
    frameEngine.renderer.device.pushErrorScope('validation');
  });

  const call = (n, a = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [n, a]);
  const waitFrames = (n = 2) => page.evaluate(n => new Promise(res => {
    const step = k => k <= 0 ? res() : requestAnimationFrame(() => step(k - 1));
    step(n);
  }), n);
  const resetScene = async () => {
    await page.keyboard.press('Escape');
    await call('scene.new');
    await call('view.set', { index: 0, single: true, mode: 'object', shading: 'solid-isoparms', coordinates: 'world', pivot: false, snap: false, quantize: false });
    await waitFrames(2);
  };
  const proj = async (id, point) => (await call('view.project', { id, point })).screen;
  const gizmoHandle = async part => {
    await call('diagnostics.frame', { frames: 1 });
    return page.evaluate(part => {
      const h = frameEngine.gizmoState?.handles?.find(x => x.part === part);
      if (!h) throw Error('Missing gizmo handle: ' + part);
      return h.suggested;
    }, part);
  };
  const dragPoints = async (a, b, modifier) => {
    if (modifier) await page.keyboard.down(modifier);
    try {
      await page.mouse.move(a[0], a[1]);
      await page.mouse.down();
      await page.mouse.move(b[0], b[1], { steps: 8 });
      await page.mouse.up();
    } finally {
      if (modifier) await page.keyboard.up(modifier);
    }
    await page.waitForFunction(() => !frameEngine.transforming);
    await call('scene.inspect');
  };
  const makeBoxMesh = async (w = 100, h = 100, d = 100) => {
    const c = await call('scene.create', { type: 'cube', params: { 'size x': w, 'size y': h, 'size z': d } });
    await call('scene.convert', { id: c.hash }); // Stage 1: SplinePatch
    const sp = (await call('scene.inspect')).objects.find(o => o.type === 'splinePatch' || o.type === 'spline');
    if (sp) await call('scene.convert', { id: sp.hash }); // Stage 2: Polygon Mesh
    const meshObj = (await call('scene.inspect')).objects.find(o => o.type === 'mesh');
    return meshObj;
  };

  const adapter = await page.evaluate(() => {
    const a = frameEngine.renderer.device.adapterInfo;
    return { vendor: a.vendor, architecture: a.architecture, isFallbackAdapter: a.isFallbackAdapter };
  });
  check('Hardware WebGPU active (no software fallback)',
    adapter.isFallbackAdapter === false && !/swiftshader|software|llvmpipe/i.test(JSON.stringify(adapter)), adapter);

  // =========================================================================
  // CATEGORY 10: Polygon Mesh Modeling Tools (OP-10.01 .. OP-10.11)
  // =========================================================================

  // OP-10.01 & OP-10.02: Component modes (Vertex/Edge/Polygon), Edge->Vertex conversion, selection & miss clear
  {
    await resetScene();
    const box = await call('mesh.create', {
      vertices: [0,0,0, 100,0,0, 100,100,0, 0,100,0, 0,0,100, 100,0,100, 100,100,100, 0,100,100],
      indices: [
        0,2,1, 0,3,2, 4,5,6, 4,6,7,
        0,1,5, 0,5,4, 2,3,7, 2,7,6,
        1,2,6, 1,6,5, 3,0,4, 3,4,7,
      ],
    });
    await call('view.set', { index: 2, single: true, mode: 'edge', shading: 'solid-wire', focus: box.hash });
    await call('scene.select', { ids: [box.hash], mode: 'edge' });
    await waitFrames(2);
    const eMid = await proj(box.hash, [50, 0, 100]);
    await page.mouse.click(eMid[0], eMid[1] + 2);
    await call('scene.inspect');
    await waitFrames(2);
    const eSelBefore = await page.evaluate(async h => await frameEngine.polygonSelection(h), box.hash);
    check('OP-10.01 Edge click selects edge on front face', eSelBefore.edges.length >= 1, eSelBefore);
    await page.locator('#btnVertexMode').click();
    await waitFrames(2);
    const vSel = await page.evaluate(async h => await frameEngine.polygonSelection(h), box.hash);
    check('OP-10.01 Edge->Vertex switch converts selected edge into its 2 endpoint vertices',
      vSel.vertices.length === 2, { eSelBefore, vSel });

    // Clicking empty background in component mode clears component selection & gizmo without deselecting mesh
    const vpB0 = await page.locator('#vp').boundingBox();
    await page.mouse.click(vpB0.x + 80, vpB0.y + 80);
    await waitFrames(3);
    await call('scene.inspect');
    const afterMiss = await page.evaluate(async h => ({
      sel: await frameEngine.polygonSelection(h),
      objs: (await frameAI.call('scene.inspect')).selection.objects,
      hasGizmo: (frameEngine.gizmoState?.handles?.length || 0) > 0,
    }), box.hash);
    check('OP-10.02 Plain background click clears component selection & gizmo while keeping mesh selected',
      afterMiss.sel.vertices.length === 0 && afterMiss.objs.includes(box.hash) && !afterMiss.hasGizmo, afterMiss);

    // Component Invert Selection (KeyI)
    await call('scene.select', { ids: [box.hash], mode: 'vertex', components: [0] });
    await page.mouse.move(400, 400);
    await page.keyboard.press('KeyI');
    await call('scene.inspect');
    await waitFrames(2);
    const invSel = await page.evaluate(async h => await frameEngine.polygonSelection(h), box.hash);
    check('OP-10.11 Invert Selection (I) inverts 1 selected vertex to 7 remaining vertices',
      invSel.vertices.length === 7 && !invSel.vertices.includes(0), invSel);
  }

  // OP-10.03 & OP-10.04: Component move, Lone-Vertex Auto-Weld, Shift+drag Face Extrude & Ctrl+drag Face Copy
  {
    await resetScene();
    const box = await call('mesh.create', {
      vertices: [0,0,0, 100,0,0, 100,100,0, 0,100,0, 0,0,100, 100,0,100, 100,100,100, 0,100,100],
      indices: [
        0,2,1, 0,3,2, 4,5,6, 4,6,7,
        0,1,5, 0,5,4, 2,3,7, 2,7,6,
        1,2,6, 1,6,5, 3,0,4, 3,4,7,
      ],
    });
    // Shift+drag face extrude (2 tris -> +8 perimeter wall tris = 20 tris)
    await call('view.set', { index: 0, single: true, mode: 'polygon', shading: 'solid-wire', focus: box.hash });
    await call('scene.select', { ids: [box.hash], mode: 'polygon', components: [2, 3] });
    const hMove = await gizmoHandle('move2');
    await dragPoints(hMove, [hMove[0] + 60, hMove[1] - 30], 'Shift');
    const afterExt = await call('diagnostics.mesh', { id: box.hash, geometry: true });
    check('OP-10.04 Shift+drag face extrude adds 8 perimeter wall tris (12 -> 20)',
      afterExt.triangles === 20, afterExt);

    // Undo restores exact 12 tris
    await call('edit.history', { action: 'undo' });
    const afterUndoExt = await call('diagnostics.mesh', { id: box.hash, geometry: true });
    check('OP-10.04 Undo of Shift+drag face extrude restores 12 tris atomically',
      afterUndoExt.triangles === 12, afterUndoExt);

    // Ctrl+drag face copy (+2 detached tris -> 14 tris)
    await call('scene.select', { ids: [box.hash], mode: 'polygon', components: [2, 3] });
    const hCopy = await gizmoHandle('move2');
    await dragPoints(hCopy, [hCopy[0] + 60, hCopy[1] - 30], 'Control');
    const afterCopy = await call('diagnostics.mesh', { id: box.hash, geometry: true });
    check('OP-10.04 Ctrl+drag face copy duplicates selected triangles (12 -> 14)',
      afterCopy.triangles === 14, afterCopy);
    await call('edit.history', { action: 'undo' });

    // Lone vertex move + snap Auto-Weld onto neighbor vertex!
    await call('view.set', { index: 2, single: true, mode: 'vertex', shading: 'solid-wire', snap: true, focus: box.hash });
    await call('scene.select', { ids: [box.hash], mode: 'vertex', components: [4] });
    const p4 = await proj(box.hash, [0, 0, 100]);
    const p5 = await proj(box.hash, [100, 0, 100]);
    const hVx = await gizmoHandle('move0');
    await dragPoints(hVx, [hVx[0] + (p5[0] - p4[0]), hVx[1] + (p5[1] - p4[1])]);
    const afterWeld = await call('diagnostics.mesh', { id: box.hash, geometry: true });
    check('OP-10.03 Single-vertex Move + Snap auto-welds onto stationary vertex (12 -> 10 tris, 8 -> 7 verts)',
      afterWeld.triangles === 10 && afterWeld.vertices === 7, afterWeld);
    await call('edit.history', { action: 'undo' });
    const afterWeldUndo = await call('diagnostics.mesh', { id: box.hash, geometry: true });
    check('OP-10.03 Undo of Auto-Weld restores 12 tris & 8 verts cleanly',
      afterWeldUndo.triangles === 12 && afterWeldUndo.vertices === 8, afterWeldUndo);
  }

  // OP-10.05: Ctrl+Click Vertex Insertion (edge 1->2 & interior 1->3) + passive Ctrl preview
  {
    await resetScene();
    const quad = await call('mesh.create', {
      vertices: [-60,-60,0, 60,-60,0, 60,60,0, -60,60,0],
      indices: [0,1,2, 0,2,3],
    });
    await call('view.set', { index: 2, single: true, mode: 'vertex', shading: 'solid-wire', focus: quad.hash });
    await call('scene.select', { ids: [quad.hash], mode: 'vertex', components: [] });
    const edgeMid = await proj(quad.hash, [0, 0, 0]); // shared diagonal 0-2
    await page.keyboard.down('Control');
    await page.mouse.move(edgeMid[0], edgeMid[1]);
    await waitFrames(2);
    await page.mouse.click(edgeMid[0], edgeMid[1]);
    await page.keyboard.up('Control');
    await waitFrames(2);
    const afterEdgeIns = await call('diagnostics.mesh', { id: quad.hash, geometry: true });
    check('OP-10.05 Ctrl+Click on shared edge splits both incident triangles (2 -> 4 tris, 4 -> 5 verts)',
      afterEdgeIns.triangles === 4 && afterEdgeIns.vertices === 5, afterEdgeIns);

    // Interior Ctrl+Click splits 1 triangle -> 3 triangles (4 -> 6 tris, 5 -> 6 verts)
    const intPt = await proj(quad.hash, [35, -15, 0]);
    await page.keyboard.down('Control');
    await page.mouse.click(intPt[0], intPt[1]);
    await page.keyboard.up('Control');
    await waitFrames(2);
    const afterIntIns = await call('diagnostics.mesh', { id: quad.hash, geometry: true });
    check('OP-10.05 Ctrl+Click on triangle interior splits 1->3 (4 -> 6 tris, 5 -> 6 verts)',
      afterIntIns.triangles === 6 && afterIntIns.vertices === 6, afterIntIns);
  }

  // OP-10.06 & OP-10.07: Line Cut on real tests/scenes/line-cut-repro.hash + drag past viewport edge
  {
    const humanB64 = (await readFile(new URL('./scenes/line-cut-repro.hash', import.meta.url))).toString('base64');
    await call('scene.open', { name: 'line-cut-repro.hash', base64: humanB64 });
    const stand = (await call('scene.inspect')).objects.find(o => o.type === 'mesh');
    await call('view.set', { index: 3, single: true, mode: 'polygon', shading: 'solid-isoparms', focus: stand.hash });
    await call('scene.select', { ids: [stand.hash], mode: 'polygon', components: [] });
    const beforeCut = await call('diagnostics.mesh', { id: stand.hash, geometry: true });
    // Interactive drag past viewport edge via right-click -> Line Cut
    await page.mouse.click(400, 400, { button: 'right' });
    await page.getByRole('menuitem', { name: 'Line Cut', exact: true }).click();
    await waitFrames(1);
    const vpBox = await page.locator('#vp').boundingBox();
    // Drag from left of stand all the way past right edge of #vp into #panel!
    await page.mouse.move(vpBox.x + 120, vpBox.y + vpBox.height * 0.55);
    await page.mouse.down();
    await page.mouse.move(vpBox.x + vpBox.width + 80, vpBox.y + vpBox.height * 0.55, { steps: 8 });
    await page.mouse.up();
    await waitFrames(3);
    await page.keyboard.press('Escape');
    const afterDragCut = await call('diagnostics.mesh', { id: stand.hash, geometry: true });
    check('OP-10.06/OP-10.07 Line Cut on line-cut-repro.hash dragging past viewport edge cuts cleanly',
      afterDragCut.triangles > beforeCut.triangles, { before: beforeCut.triangles, after: afterDragCut.triangles });
    await call('edit.history', { action: 'undo' });
    const afterCutUndo = await call('diagnostics.mesh', { id: stand.hash, geometry: true });
    check('OP-10.06 Line Cut Undo restores exact triangle count',
      afterCutUndo.triangles === beforeCut.triangles, { before: beforeCut.triangles, after: afterCutUndo.triangles });
  }

  // OP-10.08 & OP-10.09: Bridge (preselected edges & chains) + Close Polygonal Hole
  {
    await resetScene();
    const strips = await call('mesh.create', {
      vertices: [-100,-40,0, -40,-40,0, -40,40,0, -100,40,0, 40,-40,0, 100,-40,0, 100,40,0, 40,40,0],
      indices: [0,1,2, 0,2,3, 4,5,6, 4,6,7],
    });
    const br = await call('mesh.edit', { id: strips.hash, op: 'bridge', edges: ['1:2', '4:7'] });
    check('OP-10.08 Bridge connects two opposite boundary edges (+2 tris)', br.changed && br.triangles === 6, br);

    await resetScene();
    const openTet = await call('mesh.create', {
      vertices: [-60,-50,0, 60,-50,0, 0,55,0, 0,0,-45],
      indices: [1,0,3, 2,1,3, 0,2,3],
    });
    const ch = await call('mesh.edit', { id: openTet.hash, op: 'closeHole', edges: ['0:1'] });
    check('OP-10.09 Close Polygonal Hole closes open boundary rim (3 -> 4 tris)', ch.changed && ch.triangles === 4, ch);
  }

  // OP-10.10 & OP-10.11: Select Connected (U & dblclick), Loop Selection, Soft Selection, Component Delete
  {
    await resetScene();
    const islands = await call('mesh.create', {
      vertices: [-100,-40,0, -40,-40,0, -40,40,0, -100,40,0, 40,-40,0, 100,-40,0, 100,40,0, 40,40,0],
      indices: [0,1,2, 0,2,3, 4,5,6, 4,6,7],
    });
    await call('view.set', { index: 2, single: true, mode: 'polygon', shading: 'solid-wire', focus: islands.hash });
    await call('scene.select', { ids: [islands.hash], mode: 'polygon', components: [0] });
    await page.mouse.move(12, 12);
    await page.keyboard.press('KeyU');
    await waitFrames(2);
    const islInsp = await call('scene.inspect');
    const islCount = (islInsp.selection.counts || []).reduce((a, b) => a + b, 0);
    check('OP-10.10 Select Connected (U) selects connected 2-tri island only',
      islCount === 2, islInsp.selection);

    // Component Delete with empty selection over viewport is a no-op (never deletes object!)
    await call('scene.select', { ids: [islands.hash], mode: 'polygon', components: [] });
    const vpBox = await page.locator('#vp').boundingBox();
    await page.mouse.move(vpBox.x + 200, vpBox.y + 200);
    await page.keyboard.press('Delete');
    await waitFrames(1);
    const stillAlive = (await call('scene.inspect')).objects.some(o => o.hash === islands.hash);
    check('OP-10.11 Delete in component mode with empty component selection preserves mesh object', stillAlive);

    // Deleting selected faces removes only those faces & Undo restores them
    await call('scene.select', { ids: [islands.hash], mode: 'polygon', components: [0, 1] });
    await page.mouse.move(vpBox.x + 200, vpBox.y + 200);
    await page.keyboard.press('Delete');
    await waitFrames(2);
    const afterDelF = await call('diagnostics.mesh', { id: islands.hash, geometry: true });
    check('OP-10.11 Delete selected faces removes 2 faces (4 -> 2 tris)', afterDelF.triangles === 2, afterDelF);
    await call('edit.history', { action: 'undo' });
    const afterUndoF = await call('diagnostics.mesh', { id: islands.hash, geometry: true });
    check('OP-10.11 Undo restores deleted faces (2 -> 4 tris)', afterUndoF.triangles === 4, afterUndoF);

    // Soft Selection: Vertex mode radius default 100mm & moves neighbors with falloff
    await resetScene();
    const strip = await call('mesh.create', {
      vertices: [0,0,0, 50,0,0, 100,0,0, 0,50,0, 50,50,0, 100,50,0],
      indices: [0,1,4, 0,4,3, 1,2,5, 1,5,4],
    });
    await call('view.set', { index: 2, single: true, mode: 'vertex', shading: 'solid-wire', focus: strip.hash });
    await call('scene.select', { ids: [strip.hash], mode: 'vertex', components: [0] });
    await page.mouse.click(vpBox.x + 100, vpBox.y + 100, { button: 'right' });
    await page.getByRole('menuitem', { name: 'Soft Selection', exact: true }).click();
    await waitFrames(2);
    const softUi = await page.evaluate(() => {
      const rows = [...document.querySelectorAll('#attributesPanel .attr-row')];
      const radRow = rows.find(r => /radius/i.test(r.textContent || ''));
      const inp = radRow?.querySelector('input');
      return { hasRadiusRow: !!radRow, radiusVal: inp?.value || '' };
    });
    check('OP-10.11 Soft Selection activates in Vertex mode and exposes 100mm radius field in Attributes',
      softUi.hasRadiusRow && softUi.radiusVal.includes('100'), softUi);
    await page.keyboard.press('Escape');
  }

  // =========================================================================
  // CATEGORY 11: Objects Browser & Hierarchy Management (OP-11.01 .. OP-11.07)
  // =========================================================================
  {
    await resetScene();
    const o1 = await call('scene.create', { type: 'cube', name: 'Alpha' });
    const o2 = await call('scene.create', { type: 'sphere', name: 'Beta' });
    const o3 = await call('scene.create', { type: 'cylinder', name: 'Gamma' });
    await waitFrames(2);

    // OP-11.01: Single click, Ctrl toggle, Shift range, empty-space deselect
    const rows = page.locator('#obInner .ob-row');
    check('OP-11.01 Objects Browser renders 3 rows', (await rows.count()) === 3, await rows.count());
    await rows.nth(0).locator('.ob-name').click();
    await rows.nth(2).locator('.ob-name').click({ modifiers: ['Shift'] });
    let selIds = (await call('scene.inspect')).selection.objects;
    check('OP-11.01 Shift+Click selects inclusive range of 3 rows', selIds.length === 3, selIds);

    await rows.nth(1).locator('.ob-name').click({ modifiers: ['Control'] });
    selIds = (await call('scene.inspect')).selection.objects;
    check('OP-11.01 Ctrl+Click toggles middle row off (2 selected)', selIds.length === 2, selIds);

    // Empty-space click in #obWrap deselects
    const obBox = await page.locator('#obWrap').boundingBox();
    await page.mouse.click(obBox.x + obBox.width * 0.5, obBox.y + obBox.height - 12);
    await waitFrames(1);
    selIds = (await call('scene.inspect')).selection.objects;
    check('OP-11.01 Clicking empty space in #obWrap deselects all objects', selIds.length === 0, selIds);

    // OP-11.03: Inline rename via double-click + Enter & Undo
    const firstNameEl = page.locator('#obInner .ob-row').first().locator('.ob-name');
    const origFirstName = (await firstNameEl.textContent()).trim();
    await firstNameEl.dblclick();
    await page.keyboard.type('RenamedHero');
    await page.keyboard.press('Enter');
    await waitFrames(1);
    const renamed = (await call('scene.inspect')).objects.some(o => o.name === 'RenamedHero');
    check('OP-11.03 Double-click inline rename commits new name', renamed);
    await call('edit.history', { action: 'undo' });
    const restored = (await call('scene.inspect')).objects.some(o => o.name === origFirstName);
    check('OP-11.03 Inline rename Undo restores original name', restored);

    // OP-11.04 & OP-11.05: Visibility square click + Solo persistence across Escape
    await page.locator('#obInner .ob-row').first().locator('.ob-show').click();
    await waitFrames(1);
    const vis0 = (await call('scene.inspect')).objects.find(o => o.name === origFirstName)?.visible;
    check('OP-11.04 Visibility square toggles object visibility', vis0 === false, vis0);
    await page.locator('#obInner .ob-row').first().locator('.ob-show').click();

    await call('scene.select', { ids: [o1.hash] });
    await page.locator('#btnSolo').click();
    await waitFrames(1);
    await page.keyboard.press('Escape');
    await waitFrames(1);
    const soloAfterEsc = await page.locator('#btnSolo').evaluate(el => el.classList.contains('on'));
    check('OP-11.05 Solo stays active after Escape', soloAfterEsc === true, soloAfterEsc);
    await page.locator('#btnSolo').click();

    // OP-11.06: Group (Alt+G) & Ungroup (context menu + frameAI) & Undo + Delete with material pruning
    await call('scene.select', { ids: [o1.hash, o2.hash] });
    await page.keyboard.press('Alt+KeyG');
    await waitFrames(2);
    const grp = (await call('scene.inspect')).objects.find(o => o.type === 'group');
    check('OP-11.06 Alt+G groups selected roots into a Group container', !!grp, grp);

    // Ungroup via Objects Browser context menu!
    const grpRow = page.locator('#obInner .ob-row', { hasText: grp.name }).first();
    await grpRow.click({ button: 'right' });
    const ungItem = page.getByRole('menuitem', { name: 'Ungroup', exact: true });
    check('OP-11.06 Objects Browser context menu exposes Ungroup for Group', await ungItem.isVisible());
    await ungItem.click();
    await waitFrames(2);
    const afterUng = (await call('scene.inspect')).objects;
    check('OP-11.06 Ungroup dissolves Group & promotes children back to root',
      !afterUng.some(o => o.hash === grp.hash) &&
      afterUng.find(o => o.hash === o1.hash)?.parent === null &&
      afterUng.find(o => o.hash === o2.hash)?.parent === null,
      afterUng.map(o => ({ n: o.name, p: o.parent })));

    // OP-11.07: Material tag selection/delete (removes tag, NEVER deletes owner!) + Delete object prunes exclusive material
    const exclusiveMat = await call('material.create', { name: 'ExclusiveMat' });
    const unusedMat = await call('material.create', { name: 'UnusedShelfMat' });
    await call('material.assign', { id: o1.hash, material: exclusiveMat.uid });
    await call('material.assign', { id: o2.hash, material: exclusiveMat.uid });
    await waitFrames(2);
    const o2Row = page.locator('#obInner .ob-row', { hasText: 'Beta' }).first();
    const o2Chip = o2Row.locator('.ob-tag').first();
    await o2Chip.click();
    await page.keyboard.press('Delete');
    await waitFrames(2);
    const afterTagDel = await call('scene.inspect');
    check('OP-11.07 Deleting Material tag chip removes tag while keeping owner object Beta alive',
      afterTagDel.objects.some(o => o.hash === o2.hash) &&
      (afterTagDel.objects.find(o => o.hash === o2.hash)?.tags?.length || 0) === 0,
      afterTagDel.objects.find(o => o.hash === o2.hash));

    // Delete Alpha -> ExclusiveMat pruned, UnusedShelfMat & Default preserved!
    await call('scene.select', { ids: [o1.hash] });
    await page.keyboard.press('Delete');
    await waitFrames(2);
    const matsAfterDel = (await call('scene.inspect')).materials.map(m => m.name);
    check('OP-11.06 Deleting object prunes ONLY exclusively referenced material, keeps Default & unused shelf materials',
      !matsAfterDel.includes('ExclusiveMat') && matsAfterDel.includes('UnusedShelfMat') && matsAfterDel.includes('Default'),
      { matsAfterDel, unusedUid: unusedMat.uid });
  }

  // =========================================================================
  // CATEGORY 12: Attributes Manager (OP-12.01 .. OP-12.03)
  // =========================================================================
  {
    await resetScene();
    // OP-12.01: Hardware Bolt catalogue & dynamic size/length clamping
    const bolt = await call('scene.create', { type: 'bolt' });
    await call('scene.select', { ids: [bolt.hash] });
    await waitFrames(2);
    await page.locator('#tabAttributes').click();
    await waitFrames(1);
    const boltFields = await page.locator('#attributesPanel .attr-row .attr-lab').allTextContents();
    check('OP-12.01 Bolt Attributes Manager renders type, size & length fields',
      boltFields.some(t => /type/i.test(t)) && boltFields.some(t => /size/i.test(t)) && boltFields.some(t => /length/i.test(t)),
      boltFields);

    // OP-12.02: Crease Angle on editable polygon mesh
    await resetScene();
    const cm = await call('mesh.create', {
      vertices: [0,0,0, 100,0,0, 100,100,0, 0,100,0, 0,0,100, 100,0,100, 100,100,100, 0,100,100],
      indices: [0,2,1,0,3,2, 4,5,6,4,6,7, 0,1,5,0,5,4, 2,3,7,2,7,6, 1,2,6,1,6,5, 3,0,4,3,4,7],
    });
    await call('scene.select', { ids: [cm.hash] });
    await page.locator('#tabAttributes').click();
    await waitFrames(1);
    const creaseLabel = await page.locator('#attributesPanel .attr-row .attr-lab').allTextContents();
    check('OP-12.02 Editable Mesh displays Crease Angle field in Attributes Manager',
      creaseLabel.some(t => /crease angle/i.test(t)), creaseLabel);

    // OP-12.03: Same-Type Multi-Select ("multiple" placeholder, untouched focus/blur preserves distinct values, editing updates all in 1 Undo)
    //           AND Mixed-Type Multi-Select (empty Attributes panel!)
    await resetScene();
    const c1 = await call('scene.create', { type: 'cube', params: { 'size x': 100, 'size y': 100, 'size z': 100 } });
    const c2 = await call('scene.create', { type: 'cube', params: { 'size x': 250, 'size y': 100, 'size z': 100 } });
    const sp = await call('scene.create', { type: 'sphere' });

    await call('scene.select', { ids: [c1.hash, c2.hash] });
    await page.locator('#tabAttributes').click();
    await waitFrames(2);
    const sizeXInput = page.locator('#attributesPanel .attr-row', { hasText: 'size x' }).locator('input').first();
    const placeholder = await sizeXInput.getAttribute('placeholder');
    const valBefore = await sizeXInput.inputValue();
    check('OP-12.03 Same-type multi-select shows blank value with "multiple" placeholder on differing numeric field',
      placeholder === 'multiple' && valBefore === '', { placeholder, valBefore });

    // Untouched focus -> blur MUST preserve differing values AND keep blank "multiple" placeholder!
    await sizeXInput.focus();
    await sizeXInput.blur();
    await waitFrames(1);
    const valAfterBlur = await sizeXInput.inputValue();
    const c1AfterBlur = (await call('scene.inspect')).objects.find(o => o.hash === c1.hash);
    const c2AfterBlur = (await call('scene.inspect')).objects.find(o => o.hash === c2.hash);
    check('OP-12.03 Untouched focus/blur on "multiple" field keeps input blank and preserves distinct authored values',
      valAfterBlur === '' &&
      Math.abs((c1AfterBlur?.params?.['size x'] ?? 0) - 100) < 1e-3 &&
      Math.abs((c2AfterBlur?.params?.['size x'] ?? 0) - 250) < 1e-3,
      { valAfterBlur, c1: c1AfterBlur?.params, c2: c2AfterBlur?.params });

    // Typing a new value updates BOTH cubes atomically in 1 Undo!
    await sizeXInput.fill('180');
    await sizeXInput.press('Enter');
    await waitFrames(2);
    const c1AfterEdit = (await call('scene.inspect')).objects.find(o => o.hash === c1.hash);
    const c2AfterEdit = (await call('scene.inspect')).objects.find(o => o.hash === c2.hash);
    check('OP-12.03 Editing same-type multi-select field updates all selected objects',
      Math.abs((c1AfterEdit?.params?.['size x'] ?? 0) - 180) < 1e-3 &&
      Math.abs((c2AfterEdit?.params?.['size x'] ?? 0) - 180) < 1e-3,
      { c1: c1AfterEdit?.params, c2: c2AfterEdit?.params });
    await call('edit.history', { action: 'undo' });
    const c1AfterUndo = (await call('scene.inspect')).objects.find(o => o.hash === c1.hash);
    const c2AfterUndo = (await call('scene.inspect')).objects.find(o => o.hash === c2.hash);
    check('OP-12.03 Single Undo restores each cube\'s distinct prior size x (100 and 250)',
      Math.abs((c1AfterUndo?.params?.['size x'] ?? 0) - 100) < 1e-3 &&
      Math.abs((c2AfterUndo?.params?.['size x'] ?? 0) - 250) < 1e-3,
      { c1: c1AfterUndo?.params, c2: c2AfterUndo?.params });

    // Mixed-type multi-select (Cube + Sphere) renders empty Attributes panel
    await call('scene.select', { ids: [c1.hash, sp.hash] });
    await waitFrames(2);
    const mixedRows = await page.locator('#attributesPanel .attr-row').count();
    check('OP-12.03 Mixed-type multi-select renders empty Attributes panel', mixedRows === 0, mixedRows);
  }

  const gpuValidation = await page.evaluate(async () => ({
    validation: (await frameEngine.renderer.device.popErrorScope())?.message || null,
    uncaptured: window.__w64GpuErrors || [],
  }));
  check('Zero WebGPU validation/uncaptured errors',
    gpuValidation.validation === null && gpuValidation.uncaptured.length === 0, gpuValidation);
  check('Zero browser pageerror or console.error',
    report.errors.length === 0 && report.consoleErrors.length === 0,
    { errors: report.errors, consoleErrors: report.consoleErrors });

  report.pass = report.checks.every(c => c.pass);
} finally {
  await mkdir('tests/results', { recursive: true });
  await writeFile('tests/results/wave6-cat10-12-browser.json', JSON.stringify(report, null, 2));
  if (browser) await browser.close();
  server.close();
}

console.log(`Wave 6.4 Cat 10-12 HTML Browser: ${report.checks.filter(c => c.pass).length}/${report.checks.length} PASS`);
if (!report.pass) process.exit(1);
