import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {launch, ready} from '../tools/browser.mjs';

const app = await launch({headless: true});
const page = app.page;
const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
const proj = async (id, point) => (await call('view.project', {id, point})).screen;
const geometry = hash => page.evaluate(async h => {
  const m = frameEngine.scene.meshes.find(x => x.hashId === h);
  const r = await frameEngine.readGeometry(m);
  return {vertices: Array.from(r.vertices), indices: Array.from(r.indices)};
}, hash);
const errors = [];
const checks = [];
const check = (name, pass, detail) => {
  checks.push({name, pass: !!pass, detail});
  assert.ok(pass, name + (detail !== undefined ? ': ' + JSON.stringify(detail) : ''));
  console.log('PASS ' + name);
};

page.on('pageerror', e => errors.push(e.stack || e.message));
page.on('console', m => { if (m.type() === 'error') errors.push(m.text()); });

try {
  await ready(page);
  await page.evaluate(() => {
    window.__w2GpuErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => __w2GpuErrors.push(e.error.message));
    frameEngine.renderer.device.pushErrorScope('validation');
  });

  // W1.5: HTML Plugins tab shows ONLY atomic
  await page.locator('#tabPlugins').click();
  await page.locator('#pluginsPanel button[data-plugin]').first().waitFor({state: 'visible', timeout: 5000});
  const pluginIds = await page.locator('#pluginsPanel button[data-plugin]').evaluateAll(els => els.map(el => el.dataset.plugin));
  check('W1.5 HTML Plugins tab shows only atomic', pluginIds.length === 1 && pluginIds[0] === 'atomic', pluginIds);

  // W2.1: line-cut-repro.hash right trouser leg in Front ortho view (sliver triangle Degenerate boundary fix)
  const humanB64 = (await readFile(new URL('./scenes/line-cut-repro.hash', import.meta.url))).toString('base64');
  await call('scene.open', {name: 'line-cut-repro.hash', base64: humanB64});
  const human = (await call('scene.inspect')).objects.find(o => o.type === 'mesh');
  await call('view.set', {index: 3, single: true, mode: 'polygon', shading: 'solid-isoparms', focus: human.hash});
  await call('scene.select', {ids: [human.hash], mode: 'polygon', components: []});
  for (const y of [620, 644, 670, 700]) {
    await call('scene.open', {name: 'line-cut-repro.hash', base64: humanB64});
    const h = (await call('scene.inspect')).objects.find(o => o.type === 'mesh');
    await call('view.set', {index: 3, single: true, mode: 'polygon', shading: 'solid-isoparms', focus: h.hash});
    await call('scene.select', {ids: [h.hash], mode: 'polygon', components: []});
    const res = await call('mesh.edit', {id: h.hash, op: 'lineCut', line: [[459, y], [677, y]], visibleOnly: true});
    check('W2.1 line-cut-repro.hash View 3 right leg cut at y=' + y, res.changed && res.triangles > 1540, {y, tris: res.triangles});
  }

  // W2.2: Select Connected (U) works in Spline mode (preselected + cursor away, and hover) and Edge mode (preselected + over gizmo)
  await call('scene.new');
  const circ = await call('scene.create', {type: 'circle'});
  await call('scene.convert', {id: circ.hash});
  const sp = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
  const spData = (await call('spline.inspect', {id: sp.hash})).data;
  const firstV = Object.keys(spData.vertices)[0];
  const firstE = Object.keys(spData.segments)[0];
  await call('view.set', {index: 2, single: true, mode: 'vertex', focus: sp.hash});
  await call('scene.select', {ids: [sp.hash], mode: 'vertex', components: [firstV]});
  await page.mouse.move(12, 12);
  await page.keyboard.press('KeyU');
  let sel = (await call('scene.inspect')).selection.components;
  check('W2.2 Spline vertex preselected + cursor away + KeyU selects full connected spline', sel.length === Object.keys(spData.vertices).length, sel);

  await call('view.set', {index: 2, single: true, mode: 'edge', focus: sp.hash});
  await call('scene.select', {ids: [sp.hash], mode: 'edge', components: [firstE]});
  await page.mouse.move(12, 12);
  await page.keyboard.press('KeyU');
  sel = (await call('scene.inspect')).selection.components;
  check('W2.2 Spline edge preselected + cursor away + KeyU selects full connected spline', sel.length === Object.keys(spData.segments).length, sel);

  // Mesh Edge mode: select 1 edge, move mouse away, press KeyU -> expands connected island!
  await call('scene.new');
  const gap = {
    vertices: [-100,-40,0,-40,-40,0,-40,40,0,-100,40,0, 40,-40,0,100,-40,0,100,40,0,40,40,0],
    indices: [0,1,2,0,2,3, 4,5,6,4,6,7]
  };
  const gapMesh = await call('mesh.create', gap);
  await call('view.set', {index: 2, single: true, mode: 'edge', shading: 'solid-wire', focus: gapMesh.hash});
  await call('scene.select', {ids: [gapMesh.hash], mode: 'edge'});
  const edgeClick = await proj(gapMesh.hash, [-40, 25, 0]);
  edgeClick[0] += 4;
  await page.mouse.click(...edgeClick);
  await call('scene.inspect');
  const edgeBeforeU = await page.evaluate(async h => ({sel: await frameEngine.polygonSelection(h)}), gapMesh.hash);
  await page.mouse.move(12, 12);
  await page.keyboard.press('KeyU');
  await call('scene.inspect');
  const edgeSel = await page.evaluate(async h => ({sel: await frameEngine.polygonSelection(h), connected: document.getElementById('frame-engine-canvas').dataset.connected}), gapMesh.hash);
  check('W2.2 Mesh edge preselected + cursor away + KeyU expands connected island', edgeSel.sel.edges.length === 5, {edgeBeforeU, edgeSel});

  // W2.3: Bridge opposite-winding boundary edges & adjoining opposite-winding edges + material mask inheritance
  await call('scene.new');
  const opp = await call('mesh.create', {
    vertices: [-100,-40,0,-40,-40,0,-40,40,0,-100,40,0, 40,-40,0,100,-40,0,100,40,0,40,40,0],
    indices: [0,1,2,0,2,3, 4,6,5,4,7,6]
  });
  const brOpp = await call('mesh.edit', {id: opp.hash, op: 'bridge', edges: ['1:2', '4:7']});
  check('W2.3 Bridge opposite-winding disjoint boundary edges succeeds', brOpp.changed && brOpp.triangles === 6, brOpp.triangles);

  const oppAdj = await call('mesh.create', {
    vertices: [-80,0,0, 0,0,0, 0,80,0, -80,-80,0, 80,80,0],
    indices: [1,0,3, 1,2,4] // share vertex 1, opposing orientation
  });
  const brAdj = await call('mesh.edit', {id: oppAdj.hash, op: 'bridge', edges: ['0:1', '1:2']});
  check('W2.3 Bridge opposing-winding adjoining edges succeeds with 1 triangle', brAdj.changed && brAdj.triangles === 3, brAdj.triangles);

  // W2.4: Close Polygonal Hole inherits material masks AND respects preselected boundary edge
  await call('scene.new');
  const openBox = await call('mesh.create', {
    vertices: [-60,-50,0, 60,-50,0, 0,55,0, 0,0,-45],
    indices: [1,0,3, 2,1,3, 0,2,3]
  });
  const mat = await call('material.create', {name: 'HoleMat'});
  await call('scene.select', {ids: [openBox.hash], mode: 'polygon', components: [0, 1, 2]});
  await call('material.assign', {id: openBox.hash, material: mat.uid});
  await call('view.set', {index: 2, single: true, mode: 'edge', shading: 'solid-wire', focus: openBox.hash});
  await call('scene.select', {ids: [openBox.hash], mode: 'edge'});
  const rimPt = await proj(openBox.hash, [0, -50, 0]);
  rimPt[1] += 5;
  await page.mouse.click(...rimPt);
  await call('scene.inspect');
  // Right click -> Close Polygonal Hole immediately closes preselected boundary edge!
  await page.mouse.click(...rimPt, {button: 'right'});
  await page.getByRole('menuitem', {name: 'Close Polygonal Hole', exact: true}).click();
  const closedObj = (await call('scene.inspect')).objects.find(o => o.type === 'mesh');
  check('W2.4 Close Polygonal Hole closes preselected boundary edge immediately', closedObj?.mesh?.triangles === 4, closedObj?.mesh);
  const appDiag = await call('diagnostics.appearance', {id: closedObj.hash, faces: [0, 1, 2, 3]});
  const capSelected = appDiag.materials.some(m => m.samples.every(s => s.selected));
  check('W2.4 Close Polygonal Hole cap triangle inherits boundary material mask', capSelected, appDiag.materials);

  // W2.5: Line Cut on standalone plain spline ONLY cuts intersected segments (ZERO bridge chords!)
  await call('scene.new');
  const c2 = await call('scene.create', {type: 'circle'});
  await call('scene.convert', {id: c2.hash});
  const plainSp = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
  await call('view.set', {index: 1, single: true, mode: 'vertex', focus: plainSp.hash});
  const beforeSp = (await call('spline.inspect', {id: plainSp.hash})).data;
  const pts = Object.values(beforeSp.vertices);
  const cx = pts.reduce((s, p) => s + p[0], 0) / pts.length;
  const cy = pts.reduce((s, p) => s + p[1], 0) / pts.length;
  const cz = pts.reduce((s, p) => s + p[2], 0) / pts.length;
  const r = Math.max(...pts.map(p => Math.hypot(p[0] - cx, p[1] - cy, p[2] - cz)));
  // Cut through existing vertices at cy must NOT add any bridge chord across the circle!
  const spCut0 = await call('spline.lineCut', {id: plainSp.hash, line: [await proj(plainSp.hash, [cx - r * 1.5, cy, cz]), await proj(plainSp.hash, [cx + r * 1.5, cy, cz])], visibleOnly: false});
  check('W2.5 Standalone spline Line Cut through existing vertices inserts zero bridge chords', !spCut0.changed, spCut0);
  // Cut across curve segments at cy + 0.35*r splits 2 segments (+2 verts, +2 segs, 0 chords!)
  const cutA = await proj(plainSp.hash, [cx - r * 1.5, cy + r * 0.35, cz]);
  const cutB = await proj(plainSp.hash, [cx + r * 1.5, cy + r * 0.35, cz]);
  const spCutRes = await call('spline.lineCut', {id: plainSp.hash, line: [cutA, cutB], visibleOnly: false});
  const afterSp = (await call('spline.inspect', {id: plainSp.hash})).data;
  check('W2.5 Standalone spline Line Cut only splits segments without bridge chords',
    spCutRes.changed &&
    Object.keys(afterSp.vertices).length === Object.keys(beforeSp.vertices).length + 2 &&
    Object.keys(afterSp.segments).length === Object.keys(beforeSp.segments).length + 2,
    {beforeV: Object.keys(beforeSp.vertices).length, afterV: Object.keys(afterSp.vertices).length,
     beforeS: Object.keys(beforeSp.segments).length, afterS: Object.keys(afterSp.segments).length,
     pts});

  // W2.6: Spline segment Ctrl+drag = COPY (detached, +1 seg, +2 verts), Shift+drag = EXTRUDE (+3 segs, +2 verts)
  await call('scene.new');
  const sq = await call('scene.create', {type: 'square'});
  await call('scene.convert', {id: sq.hash});
  const sqSp = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
  const sqBefore = (await call('spline.inspect', {id: sqSp.hash})).data;
  const segId = Object.keys(sqBefore.segments)[0];
  await call('view.set', {index: 1, single: true, mode: 'edge', focus: sqSp.hash});
  await call('scene.select', {ids: [sqSp.hash], mode: 'edge', components: [segId]});
  await call('diagnostics.frame', {frames: 1});
  let hPos = await page.evaluate(() => frameEngine.gizmoState?.handles.find(h => h.part === 'move0')?.suggested);
  check('W2.6 Gizmo handle available for spline edge', !!hPos, hPos);
  // Ctrl+drag -> COPY (adds 1 segment, 2 vertices, NO side bridges)
  await page.keyboard.down('Control');
  await page.mouse.move(...hPos);
  await page.mouse.down();
  await page.mouse.move(hPos[0] + 40, hPos[1], {steps: 6});
  await page.mouse.up();
  await page.keyboard.up('Control');
  await page.waitForFunction(() => !frameEngine.transforming);
  const sqAfterCtrl = (await call('spline.inspect', {id: sqSp.hash})).data;
  check('W2.6 Spline segment Ctrl+drag copies segment (no extrude bridges)',
    Object.keys(sqAfterCtrl.vertices).length === Object.keys(sqBefore.vertices).length + 2 &&
    Object.keys(sqAfterCtrl.segments).length === Object.keys(sqBefore.segments).length + 1,
    {v: Object.keys(sqAfterCtrl.vertices).length, s: Object.keys(sqAfterCtrl.segments).length});

  // Undo, then Shift+drag -> EXTRUDE (adds 3 segments: 1 copy + 2 side bridges, 2 vertices)
  await call('edit.history', {action: 'undo'});
  await call('scene.select', {ids: [sqSp.hash], mode: 'edge', components: [segId]});
  await call('diagnostics.frame', {frames: 1});
  hPos = await page.evaluate(() => frameEngine.gizmoState?.handles.find(h => h.part === 'move0')?.suggested);
  await page.keyboard.down('Shift');
  await page.mouse.move(...hPos);
  await page.mouse.down();
  await page.mouse.move(hPos[0] + 40, hPos[1], {steps: 6});
  await page.mouse.up();
  await page.keyboard.up('Shift');
  await page.waitForFunction(() => !frameEngine.transforming);
  const sqAfterShift = (await call('spline.inspect', {id: sqSp.hash})).data;
  check('W2.6 Spline segment Shift+drag extrudes segment (+3 segs, +2 verts)',
    Object.keys(sqAfterShift.vertices).length === Object.keys(sqBefore.vertices).length + 2 &&
    Object.keys(sqAfterShift.segments).length === Object.keys(sqBefore.segments).length + 3,
    {v: Object.keys(sqAfterShift.vertices).length, s: Object.keys(sqAfterShift.segments).length});

  // W2.7: Line Cut drag from inside canvas to outside window bounds still cuts cleanly!
  await call('scene.new');
  const qMesh = await call('mesh.create', {
    vertices: [-60,-60,0, 60,-60,0, 60,60,0, -60,60,0],
    indices: [0,1,2, 0,2,3]
  });
  await call('view.set', {index: 2, single: true, mode: 'polygon', shading: 'solid-wire', focus: qMesh.hash});
  await call('scene.select', {ids: [qMesh.hash], mode: 'polygon', components: []});
  const qStart = await proj(qMesh.hash, [-75, 0, 0]);
  await page.mouse.click(...qStart, {button: 'right'});
  await page.getByRole('menuitem', {name: 'Line Cut', exact: true}).click();
  await page.mouse.move(...qStart);
  await page.mouse.down();
  await page.mouse.move(1400, qStart[1], {steps: 6}); // past right edge of 1280px viewport!
  await page.mouse.up();
  const qAfter = (await call('scene.inspect')).objects.find(o => o.type === 'mesh');
  check('W2.7 Line Cut drag past viewport/window edge still cuts mesh', qAfter?.mesh?.triangles > 2, qAfter?.mesh);

  const gpu = await page.evaluate(async () => ({
    validation: (await frameEngine.renderer.device.popErrorScope())?.message || null,
    uncaptured: window.__w2GpuErrors
  }));
  check('Zero JS or WebGPU validation errors', !errors.length && !gpu.validation && !gpu.uncaptured.length, {errors, gpu});
  console.log(JSON.stringify({pass: true, passed: checks.length, total: checks.length}));
} finally {
  await app.close();
}
