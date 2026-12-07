import assert from 'node:assert/strict';
import {launch, ready} from '../tools/browser.mjs';

const app = await launch({headless: true});
const page = app.page;
const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
const proj = async (id, point) => (await call('view.project', {id, point})).screen;
const posOf = o => o?.worldMatrix ? o.worldMatrix.slice(12, 15) : [NaN, NaN, NaN];
const dirXOf = o => o?.worldMatrix ? o.worldMatrix.slice(0, 3) : [NaN, NaN, NaN];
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
    window.__w3GpuErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => __w3GpuErrors.push(e.error.message));
    frameEngine.renderer.device.pushErrorScope('validation');
  });

  // ---------------------------------------------------------------------------
  // W3.7: Sunlight Origin (0,0,0), Multi-View Visibility & Reliable Picking
  // ---------------------------------------------------------------------------
  await call('scene.new');
  await page.locator('#btnInfinite').click();
  let insp = await call('scene.inspect');
  const sun1 = insp.objects.find(o => o.type === 'infinite');
  check('W3.7 #btnInfinite creates Sunlight at exact world origin (0,0,0)',
        !!sun1 && Math.hypot(...posOf(sun1)) < 1e-6,
        {pos: posOf(sun1), dirX: dirXOf(sun1)});

  // Also test creating via frameAI scene.create AND direct add('infinite')
  await call('scene.create', {type: 'infinite', name: 'ApiSun'});
  insp = await call('scene.inspect');
  const suns = insp.objects.filter(o => o.type === 'infinite');
  check('W3.7 scene.create(infinite) also creates Sunlight at (0,0,0) with non-identity diagonal direction',
        suns.length === 2 &&
        Math.hypot(...posOf(suns[1])) < 1e-6 &&
        Math.abs(dirXOf(suns[1])[1]) > 0.1,
        suns.map(s => ({pos: posOf(s), dirX: dirXOf(s)})));

  // Keep a single Sunlight + a Cube offset aside so scene has real bounds
  await call('scene.new');
  await page.locator('#btnInfinite').click();
  const sun = (await call('scene.inspect')).objects.find(o => o.type === 'infinite');
  await call('scene.create', {type: 'cube', name: 'RefCube'});
  const cube = (await call('scene.inspect')).objects.find(o => o.name === 'RefCube');
  await call('transform.apply', {ids: [cube.hash], position: [600, 0, 0]});

  // Switch to Quad View and verify Sunlight helper renders in ALL 4 views
  await call('view.set', {index: 0, single: false, shading: 'solid-isoparms'});
  const quadVisibleCounts = await page.evaluate(() => {
    const svgs = [...document.querySelectorAll('svg.frame-light-helpers')];
    return svgs.map(s => ({
      view: +s.dataset.view,
      display: s.style.display,
      arrows: s.querySelectorAll('.frame-infinite-direction').length,
      hits: s.querySelectorAll('.frame-helper-hit').length,
    })).sort((a, b) => a.view - b.view);
  });
  check('W3.7 Sunlight helper visible in ALL 4 Quad views',
        quadVisibleCounts.length === 4 && quadVisibleCounts.every(v => v.display === 'block' && v.arrows === 1 && v.hits === 1),
        quadVisibleCounts);

  // Switch active view to Top (1), Right (2), Front (3), back to Perspective (0) -> helper stays visible in ALL 4 views!
  for (const vi of [1, 2, 3, 0]) {
    await call('view.set', {index: vi, single: false});
    const afterSwitch = await page.evaluate(() => {
      return [...document.querySelectorAll('svg.frame-light-helpers')].map(s => ({
        view: +s.dataset.view,
        display: s.style.display,
        arrows: s.querySelectorAll('.frame-infinite-direction').length,
      })).sort((a, b) => a.view - b.view);
    });
    check('W3.7 Sunlight stays visible in all 4 panes after activating view ' + vi,
          afterSwitch.length === 4 && afterSwitch.every(v => v.display === 'block' && v.arrows === 1),
          afterSwitch);
  }

  // Click Sunlight helper directly in Perspective (view 0) and Front ortho (view 3) via BOTH mouse click & frameAI selection.pick!
  const helperMidpointInView = async (viewIdx) => page.evaluate(vi => {
    const svg = document.querySelector(`svg.frame-light-helpers[data-view="${vi}"]`);
    const path = svg?.querySelector('.frame-infinite-direction');
    if (!svg || !path) return null;
    const r = svg.getBoundingClientRect();
    const len = path.getTotalLength();
    const pt = path.getPointAtLength(len * 0.35);
    return [r.left + pt.x, r.top + pt.y];
  }, viewIdx);

  // 1) Perspective real mouse click on Sunlight helper
  await call('scene.select', {ids: []});
  const perspPt = await helperMidpointInView(0);
  check('W3.7 Sunlight helper has valid screen coordinates in Perspective', !!perspPt, perspPt);
  await page.mouse.click(perspPt[0], perspPt[1]);
  let sel = (await call('scene.inspect')).selection.objects;
  check('W3.7 Real mouse click on Sunlight helper in Perspective selects Sunlight',
        sel.length === 1 && sel[0] === sun.hash, sel);

  // 2) Inactive Quad Front view real mouse click on Sunlight helper
  await call('scene.select', {ids: []});
  const frontPt = await helperMidpointInView(3);
  check('W3.7 Sunlight helper has valid screen coordinates in Front ortho', !!frontPt, frontPt);
  await page.mouse.click(frontPt[0], frontPt[1]);
  sel = (await call('scene.inspect')).selection.objects;
  check('W3.7 Real mouse click on Sunlight helper in Front ortho selects Sunlight',
        sel.length === 1 && sel[0] === sun.hash, sel);

  // 3) frameAI selection.pick on Sunlight helper in Top ortho
  await call('scene.select', {ids: []});
  const topPt = await helperMidpointInView(1);
  await call('selection.pick', {x: topPt[0], y: topPt[1]});
  sel = (await call('scene.inspect')).selection.objects;
  check('W3.7 selection.pick on Sunlight helper in Top ortho selects Sunlight',
        sel.length === 1 && sel[0] === sun.hash, sel);

  // ---------------------------------------------------------------------------
  // W3.8: Edge-On Flat Disk (Circle+SplinePatch & baked Mesh) Selection in Side Ortho Views
  // ---------------------------------------------------------------------------
  await call('scene.new');
  // Create Circle in Top XZ view (index 1) so the Disk lies flat in the XZ plane (edge-on in Front & Right!)
  await call('view.set', {index: 1, single: true, mode: 'object', shading: 'solid-isoparms'});
  const circle = await call('scene.create', {type: 'circle', name: 'DiskCircle'});
  const disk = await call('scene.create', {type: 'spline_patch', name: 'FlatDisk', inputs: [circle.hash]});
  const flatMesh = await call('mesh.create', {
    name: 'FlatSheet',
    vertices: [250, 0, 250, 350, 0, 250, 350, 0, 350, 250, 0, 350],
    indices: [0, 1, 2, 0, 2, 3],
  });

  // Test Front ortho (view 3, looking along +X) and Right ortho (view 2, looking along -Z)
  for (const [viewIdx, viewName] of [[3, 'Front'], [2, 'Right']]) {
    for (const shade of ['solid-isoparms', 'solid']) {
      await call('view.set', {index: viewIdx, single: true, mode: 'object', shading: shade, focus: disk.hash});
      await call('scene.select', {ids: []});
      const diskCenterPx = await proj(disk.hash, [0, 0, 0]);
      await call('selection.pick', {x: diskCenterPx[0], y: diskCenterPx[1]});
      sel = (await call('scene.inspect')).selection.objects;
      check(`W3.8 Edge-on Circle+SplinePatch Disk selectable in ${viewName} ortho (${shade})`,
            sel.length === 1 && sel[0] === disk.hash, {viewName, shade, diskCenterPx, sel});

      await call('view.set', {index: viewIdx, single: true, mode: 'object', shading: shade, focus: flatMesh.hash});
      await call('scene.select', {ids: []});
      const sheetPx = await proj(flatMesh.hash, [300, 0, 300]);
      await call('selection.pick', {x: sheetPx[0], y: sheetPx[1]});
      sel = (await call('scene.inspect')).selection.objects;
      check(`W3.8 Edge-on FlatSheet Mesh selectable in ${viewName} ortho (${shade})`,
            sel.length === 1 && sel[0] === flatMesh.hash, {viewName, shade, sheetPx, sel});
    }
  }

  // Regression guard: clicking empty background outside a 3D Cube in Solid mode MUST still deselect!
  await call('scene.new');
  const box = await call('scene.create', {type: 'cube', name: 'SolidBox'});
  await call('view.set', {index: 3, single: true, mode: 'object', shading: 'solid-isoparms', focus: box.hash});
  await call('scene.select', {ids: [box.hash]});
  const cornerPx = await proj(box.hash, [100, 100, 100]);
  await call('selection.pick', {x: cornerPx[0] + 40, y: cornerPx[1] - 40});
  sel = (await call('scene.inspect')).selection.objects;
  check('W3.8 Regression guard: clicking empty space outside 3D Cube still deselects cleanly',
        sel.length === 0, {cornerPx, sel});

  const gpuErrors = await page.evaluate(async () => {
    const scopeErr = await frameEngine.renderer.device.popErrorScope();
    return [...window.__w3GpuErrors, ...(scopeErr ? [scopeErr.message] : [])];
  });
  check('No WebGPU validation errors', gpuErrors.length === 0, gpuErrors);
  check('No console/page errors', errors.length === 0, errors);
  console.log(`\nALL ${checks.length} WAVE 3 BROWSER CHECKS PASSED`);
} finally {
  await app.close();
}
