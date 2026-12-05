import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {launch,ready} from '../tools/browser.mjs';
import {icosphere} from './curvature-prediction-fixtures.mjs';

export async function quadPatchShaderChecks(page, {shotsDir = ''} = {}) {
  const errors = [], checks = [];
  page.on('pageerror', e => errors.push(e.message));
  await ready(page);
  await page.evaluate(() => {
    const d = frameEngine.renderer.device;
    window.__qpGpuErrors = [];
    d.addEventListener('uncapturederror', e => window.__qpGpuErrors.push(e.error.message));
    d.pushErrorScope('validation');
  });
  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const check = (name, cond, detail) => {
    assert.ok(cond, name + ': ' + JSON.stringify(detail));
    checks.push({name, detail});
  };

  // 1. Verify Shaders tab has ONLY Curvature + Quad Patch 32x32 native icons (zero custom clutter)
  await page.click('#tabShaders');
  const shadersUi = await page.evaluate(() => {
    const panel = document.querySelector('#shadersPanel');
    const btns = [...panel.querySelectorAll('button')].map(b => ({
      id: b.id, w: b.getBoundingClientRect().width, h: b.getBoundingClientRect().height,
      svgW: b.querySelector('svg')?.getAttribute('width'), svgH: b.querySelector('svg')?.getAttribute('height')
    }));
    return {btns, text: panel.textContent.trim()};
  });
  check('Shaders tab contains only Curvature and Quad Patch 32x32 icons',
    shadersUi.btns.length === 2 &&
    shadersUi.btns[0].id === 'shaderCurvature' &&
    shadersUi.btns[1].id === 'shaderQuadPatch' &&
    shadersUi.btns[1].svgW === '32' && shadersUi.btns[1].svgH === '32' &&
    shadersUi.text === '', shadersUi);

  if (shotsDir) {
    fs.mkdirSync(shotsDir, {recursive: true});
    await page.screenshot({path: path.join(shotsDir, 'web_quad_patch_shaders_tab.png')});
  }
  // 2. Create icosphere, drag Quad Patch shader icon onto its Objects Browser row
  await call('scene.new');
  const [sv, si] = icosphere(3, 50);
  const sphere = await call('mesh.create', {name: 'Sphere', vertices: sv, indices: si});
  await page.evaluate(() => frameEngine.focusSelection());

  const dragBoxes = await page.evaluate(() => {
    const src = document.querySelector('#shaderQuadPatch').getBoundingClientRect();
    const row = document.querySelector('#obInner .ob-row').getBoundingClientRect();
    return {sx: src.x + src.width / 2, sy: src.y + src.height / 2, rx: row.x + 40, ry: row.y + row.height / 2};
  });
  await page.mouse.move(dragBoxes.sx, dragBoxes.sy);
  await page.mouse.down();
  await page.mouse.move(dragBoxes.rx, dragBoxes.ry, {steps: 8});
  await page.mouse.up();

  await page.evaluate(() => frameEngine.waitQuadPatchSettle());
  const attrUi = await page.evaluate(() => {
    const tagChip = document.querySelector('#obInner .ob-tag.quad_patch');
    const content = document.querySelector('#attrContent');
    const rows = [...content.querySelectorAll('.attr-row')];
    const inputs = [...content.querySelectorAll('input')].map(i => ({field: i.dataset.field, value: i.value}));
    const buttons = [...content.querySelectorAll('button')];
    const labels = [...content.querySelectorAll('.attr-lab')].map(l => l.textContent.trim());
    const tabOn = document.querySelector('#tabAttributes').classList.contains('on');
    const surfaceLines = JSON.parse(document.querySelector('#frame-engine-canvas').dataset.surfaceLines || '{"draws":0}');
    return {
      hasQChip: !!tagChip && tagChip.textContent.trim() === 'Q',
      tabOn, rowCount: rows.length, labels, inputs, buttonCount: buttons.length,
      surfaceLineDraws: surfaceLines.draws || 0
    };
  });
  check('Drop created Q tag and opened strict minimal Attributes (ONLY cells field)',
    attrUi.hasQChip && attrUi.tabOn && attrUi.rowCount === 1 &&
    attrUi.labels.length === 1 && attrUi.labels[0] === 'cells' &&
    attrUi.inputs.length === 1 && attrUi.inputs[0].field === 'cells' && attrUi.inputs[0].value === '64' &&
    attrUi.buttonCount === 0 && attrUi.surfaceLineDraws > 0, attrUi);

  // 3. Change cells via frameAI shader.quadPatch (reuses cached GPU BVH!)
  const st24 = await call('shader.quadPatch', {id: sphere.hash, enabled: true, cells: 24});
  check('shader.quadPatch cells=24 produces smooth pure-quad SplinePatch preview on GPU',
    st24.enabled && st24.cells === 24 && !st24.pending && st24.outCells >= 20 && st24.outCells <= 48, st24);

  if (shotsDir) {
    fs.mkdirSync(shotsDir, {recursive: true});
    await page.screenshot({path: path.join(shotsDir, 'web_quad_patch_sphere_24.png')});
  }

  // 4. HASH persistence round-trip preserves quad_patch tag + cells
  const exp = await call('scene.export', {format: 'hash', includeData: true});
  check('HASH export succeeded', typeof exp.base64 === 'string' && exp.base64.length > 64, {len: exp.base64?.length});
  await call('scene.new');
  await call('scene.open', {name: 'qp_roundtrip.hash', base64: exp.base64});
  const stReload = await call('shader.quadPatch', {});
  check('HASH reload restored quad_patch tag with cells=24',
    stReload.enabled && stReload.cells === 24 && stReload.outCells >= 20, stReload);

  // 5. Standard C (Make Editable / scene.convert) bakes Q tag into editable spline_patch (1 Undo!)
  const baked = await call('scene.convert', {id: stReload.id});
  check('scene.convert baked Q tag into native editable spline_patch',
    baked.type === 'spline_patch' && baked.params?.mode === 'organic', baked);
  const stAfterBake = await call('shader.quadPatch', {});
  check('Q tag removed after C bake', !stAfterBake.enabled, stAfterBake);

  // Undo restores the mesh + Q tag
  await call('edit.history', {action: 'undo'});
  const stAfterUndo = await call('shader.quadPatch', {});
  check('Undo restored mesh with active Q tag', stAfterUndo.enabled && stAfterUndo.cells === 24, stAfterUndo);

  // 6. Removing Q tag restores original polygon mesh cleanly
  const stRemoved = await call('shader.quadPatch', {id: stAfterUndo.id, enabled: false});
  check('Removing Q tag restores original mesh cleanly', !stRemoved.enabled, stRemoved);

  // Optional visual shots for CAD + 8, 9.stl when --shots is passed
  if (shotsDir) {
    const cadPath = path.resolve('work/frameai-dataset/scenes/splinepatch/task_00010.hash');
    if (fs.existsSync(cadPath)) {
      await call('scene.new');
      await call('scene.open', {name: 'task_00010.hash', base64: fs.readFileSync(cadPath).toString('base64')});
      const ins = await call('scene.inspect');
      const target = ins.objects.find(o => o.type === 'mesh' || o.type === 'spline_patch') || ins.objects[0];
      if (target) {
        await call('shader.quadPatch', {id: target.hash, enabled: true, cells: 64});
        await page.evaluate(h => { frameEngine.selectObjects([h]); frameEngine.focusSelection(); return frameEngine.draw(true); }, target.hash);
        await page.screenshot({path: path.join(shotsDir, 'web_quad_patch_cad10_64.png')});
      }
    }
    const stlPath = 'C:\\Users\\user\\Downloads\\Telegram Desktop\\8, 9.stl';
    if (fs.existsSync(stlPath)) {
      await call('scene.new');
      await call('scene.open', {name: '8, 9.stl', base64: fs.readFileSync(stlPath).toString('base64')});
      const ins = await call('scene.inspect');
      const target = ins.objects.find(o => o.type === 'mesh') || ins.objects[0];
      if (target) {
        const st2k = await call('shader.quadPatch', {id: target.hash, enabled: true, cells: 2000});
        check('8, 9.stl GPU Quad Patch cells=2000 succeeded',
          st2k.enabled && st2k.outCells >= 1200 && st2k.outCells <= 4500, st2k);
        await page.evaluate(h => { frameEngine.selectObjects([h]); frameEngine.focusSelection(); return frameEngine.draw(true); }, target.hash);
        await page.screenshot({path: path.join(shotsDir, 'web_quad_patch_8_9_2000.png')});
      }
    }
  }

  const gpuErrs = await page.evaluate(async () => {
    const err = await frameEngine.renderer.device.popErrorScope();
    return [...window.__qpGpuErrors, ...(err ? [err.message] : [])];
  });
  check('Zero WebGPU validation errors and page errors', gpuErrs.length === 0 && errors.length === 0, {gpuErrs, errors});
  return {checks};
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const headless = process.argv.includes('--headless');
  const shotArg = process.argv.find(a => a.startsWith('--shots='));
  const shotsDir = shotArg ? shotArg.slice('--shots='.length) : '';
  const {browser, page, close} = await launch({headless, width: 1440, height: 860});
  try {
    const res = await quadPatchShaderChecks(page, {shotsDir});
    console.log(JSON.stringify(res, null, 2));
  } finally {
    await close();
  }
}
