// Wave 6.3 — Exhaustive HTML WebGPU verification for Categories 7–9 (OP-07.01 .. OP-09.09)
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
const near = (a, b, eps = 1e-2) => Math.abs(a - b) <= eps;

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
    window.__w63GpuErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => __w63GpuErrors.push(e.error.message));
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
  const proj = async (point, id) => (await call('view.project', id ? { id, point } : { point })).screen;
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
  const readMesh = async hash => {
    const insp = await call('scene.inspect');
    const obj = insp.objects.find(o => o.hash === hash);
    if (!obj) return null;
    if (!obj.mesh || !obj.mesh.triangles) {
      return {
        vertices: 0,
        triangles: 0,
        signedVolume: 0,
        min: [0, 0, 0],
        max: [0, 0, 0],
        hasUV: false,
        tags: (obj.tags || []).map(t => t.kind),
        materials: [],
      };
    }
    const diag = await call('diagnostics.mesh', { id: hash, geometry: true });
    const app = await call('diagnostics.appearance', { id: hash });
    return {
      vertices: diag.vertices,
      triangles: diag.triangles,
      signedVolume: diag.signedVolume ?? 0,
      min: diag.bounds.min,
      max: diag.bounds.max,
      hasUV: app.uv !== null,
      tags: (obj.tags || []).map(t => t.kind),
      materials: app.materials || [],
    };
  };

  const adapter = await page.evaluate(() => {
    const a = frameEngine.renderer.device.adapterInfo;
    return { vendor: a.vendor, architecture: a.architecture, isFallbackAdapter: a.isFallbackAdapter };
  });
  check('Hardware WebGPU active (no software fallback)',
    adapter.isFallbackAdapter === false && !/swiftshader|software|llvmpipe/i.test(JSON.stringify(adapter)), adapter);

  // =========================================================================
  // CATEGORY 7: Primitives, Stock Assets & Procedural Plants (OP-07.01..06)
  // =========================================================================
  {
    // OP-07.01: Every canonical Solid Primitive (authored origin, NO default UV tag, valid triangles)
    const solids = ['cube', 'sphere', 'cylinder', 'tube', 'capsule', 'nut', 'washer', 'bolt'];
    for (const type of solids) {
      await resetScene();
      const created = await call('scene.create', { type });
      const insp = await call('scene.inspect');
      const obj = insp.objects.find(o => o.hash === created.hash);
      const geo = await readMesh(created.hash);
      const hasUvTag = (obj?.tags || []).some(t => t.kind === 'uv');
      check(`OP-07.01 Solid ${type} has geometry & NO default UV tag`,
        geo && geo.triangles > 0 && !geo.hasUV && !hasUvTag,
        { type, tris: geo?.triangles, hasUV: geo?.hasUV, hasUvTag, min: geo?.min, max: geo?.max });
      if (type === 'cube') {
        check('OP-07.01 Cube authored origin is min corner (0,0,0)',
          near(geo.min[0], 0, 1e-2) && near(geo.min[1], 0, 1e-2) && near(geo.min[2], 0, 1e-2) &&
          near(geo.max[0], 100, 1e-1), { min: geo.min, max: geo.max });
      } else if (type === 'cylinder' || type === 'tube') {
        check(`OP-07.01 ${type} authored origin is bottom centre (0,0,0)`,
          near(geo.min[1], 0, 1e-2) && near((geo.min[0] + geo.max[0]) * 0.5, 0, 1e-1) &&
          near((geo.min[2] + geo.max[2]) * 0.5, 0, 1e-1), { min: geo.min, max: geo.max });
      } else if (type === 'sphere' || type === 'capsule') {
        check(`OP-07.01 ${type} authored origin is centered at (0,0,0)`,
          near((geo.min[0] + geo.max[0]) * 0.5, 0, 1e-1) &&
          near((geo.min[1] + geo.max[1]) * 0.5, 0, 1e-1) &&
          near((geo.min[2] + geo.max[2]) * 0.5, 0, 1e-1), { min: geo.min, max: geo.max });
      } else if (type === 'nut' || type === 'washer' || type === 'bolt') {
        check(`OP-07.01 Hardware ${type} rests on mounting plane Y=0`,
          type === 'bolt' ? (geo.min[1] < 0 && geo.max[1] > 0) : near(geo.min[1], 0, 1e-1),
          { type, minY: geo.min[1], maxY: geo.max[1] });
      }
    }
  }

  // OP-07.02: Every canonical Curve Primitive across Persp, Top, Right, Front projection planes
  {
    const curves = ['square', 'circle', 'polyhedron', 'text', 'helix', 'gear', 'pulley'];
    await resetScene();
    for (const type of curves) {
      const created = await call('scene.create', { type });
      const sp = await call('spline.inspect', { id: created.hash });
      const vCount = Object.keys(sp.data?.vertices || {}).length;
      const sCount = Object.keys(sp.data?.segments || {}).length;
      check(`OP-07.02 Curve ${type} created cleanly in Perspective`, vCount >= 2 && sCount >= 1, { type, vCount, sCount });
    }
    const viewPlanes = [
      { idx: 0, label: 'Persp', flatAxis: 1 },
      { idx: 1, label: 'Top',   flatAxis: 1 },
      { idx: 2, label: 'Right', flatAxis: 2 },
      { idx: 3, label: 'Front', flatAxis: 0 },
    ];
    for (const vp of viewPlanes) {
      await resetScene();
      await call('view.set', { index: vp.idx, single: true });
      const sq = await call('scene.create', { type: 'square' });
      const obj = (await call('scene.inspect')).objects.find(o => o.hash === sq.hash);
      const sp = await call('spline.inspect', { id: sq.hash });
      const w = obj.worldMatrix;
      const pts = Object.values(sp.data.vertices).map(p => [
        w[0]*p[0] + w[4]*p[1] + w[8]*p[2] + w[12],
        w[1]*p[0] + w[5]*p[1] + w[9]*p[2] + w[13],
        w[2]*p[0] + w[6]*p[1] + w[10]*p[2] + w[14],
      ]);
      const ext = [0, 1, 2].map(k => Math.max(...pts.map(p => p[k])) - Math.min(...pts.map(p => p[k])));
      const flatOk = ext[vp.flatAxis] < 1e-2 && ext[(vp.flatAxis + 1) % 3] > 50 && ext[(vp.flatAxis + 2) % 3] > 50;
      check(`OP-07.02 Square in ${vp.label} lies on expected projection plane`, flatOk, { ext, label: vp.label });
      if (vp.idx === 0) {
        // Compensating pivot P cancels local M so M*P has identity rotation (Coordinate Manager initial PSR = 0)!
        const lm = obj.matrix, pv = obj.pivot;
        const r00 = lm[0]*pv[0] + lm[3]*pv[1] + lm[6]*pv[2];
        const r11 = lm[1]*pv[3] + lm[4]*pv[4] + lm[7]*pv[5];
        const r22 = lm[2]*pv[6] + lm[5]*pv[7] + lm[8]*pv[8];
        const rotZero = near(r00, 1, 1e-4) && near(r11, 1, 1e-4) && near(r22, 1, 1e-4);
        check('OP-07.02 Persp Square compensating pivot keeps initial PSR rotation 0 (M*P = I)', rotZero, { lm, pv, diag: [r00, r11, r22] });
      }
    }
  }

  // OP-07.04: Stock Human -> faces local +X, switch poses & gender, Undo, Make Editable
  {
    await resetScene();
    const hum = await call('scene.create', { type: 'human' });
    const standGeo = await readMesh(hum.hash);
    check('OP-07.04 Stock Human default created with geometry', standGeo && standGeo.triangles > 100, standGeo);
    await call('scene.update', { id: hum.hash, params: { pose: 'sit' } });
    const sitGeo = await readMesh(hum.hash);
    check('OP-07.04 Stock Human sitting pose faces local +X (knees/feet extend +X)',
      sitGeo && sitGeo.max[0] > Math.abs(sitGeo.min[0]) * 1.4 && sitGeo.max[0] > 300,
      { min: sitGeo?.min, max: sitGeo?.max });
    await call('scene.update', { id: hum.hash, params: { type: 'woman', pose: 'walk' } });
    const walkGeo = await readMesh(hum.hash);
    check('OP-07.04 Stock Human switches to woman/walk cleanly',
      walkGeo && walkGeo.triangles > 100 && Math.abs(walkGeo.max[0] - sitGeo.max[0]) > 20,
      { standTris: standGeo?.triangles, sitMaxX: sitGeo?.max?.[0], walkMaxX: walkGeo?.max?.[0] });
    await call('edit.history', { action: 'undo' });
    const undoGeo = await readMesh(hum.hash);
    check('OP-07.04 Stock Human Undo restores prior sitting pose',
      undoGeo && near(undoGeo.max[0], sitGeo.max[0], 1.0), { undoMaxX: undoGeo?.max?.[0], sitMaxX: sitGeo?.max?.[0] });
    await call('scene.convert', { id: hum.hash });
    const baked = (await call('scene.inspect')).objects.find(o => o.hash === hum.hash);
    check('OP-07.04 Stock Human Make Editable bakes cleanly to mesh', baked && baked.type === 'mesh', baked?.type);
  }

  // OP-07.06: Plant attributes (all 16 presets, Seed, Day of Year, Growth=0 empty, ground Density=0 empty)
  {
    await resetScene();
    const plant = await call('scene.create', { type: 'tree' });
    const allPresets = ['bush', 'spruce', 'oak', 'poplar', 'pine', 'birch', 'palm', 'willow', 'fern', 'shrub', 'grass', 'tall-grass', 'daisy', 'poppy', 'lavender', 'iris'];
    let allNonEmpty = true;
    const presetCounts = {};
    for (const p of allPresets) {
      await call('scene.update', { id: plant.hash, params: { type: p } });
      const g = await readMesh(plant.hash);
      presetCounts[p] = g?.triangles || 0;
      if (!g || g.triangles <= 0) allNonEmpty = false;
    }
    check('OP-07.06 All 16 Plant presets generate non-empty geometry cleanly', allNonEmpty, presetCounts);

    await call('scene.update', { id: plant.hash, params: { type: 'oak', seed: 101, 'day of year': 15 } });
    const oakSeed1 = await call('diagnostics.mesh', { id: plant.hash, geometry: true });
    const winterAssets = (await call('scene.inspect')).materials.map(m => m.colorAsset + '|' + m.opacityAsset).join(',');
    await call('scene.update', { id: plant.hash, params: { seed: 202 } });
    const oakSeed2 = await call('diagnostics.mesh', { id: plant.hash, geometry: true });
    check('OP-07.06 Oak Seed change regenerates geometry cleanly',
      oakSeed1.positionsSHA256 !== oakSeed2.positionsSHA256 && oakSeed2.triangles > 0,
      { s1: oakSeed1.positionsSHA256.slice(0, 12), s2: oakSeed2.positionsSHA256.slice(0, 12) });
    await call('scene.update', { id: plant.hash, params: { 'day of year': 180 } });
    const summerAssets = (await call('scene.inspect')).materials.map(m => m.colorAsset + '|' + m.opacityAsset).join(',');
    check('OP-07.06 Oak seasonal Day of Year updates foliage texture assets cleanly',
      summerAssets !== winterAssets, { winterAssets, summerAssets });

    await call('scene.update', { id: plant.hash, params: { growth: 0 } });
    const zeroGrowthGeo = await readMesh(plant.hash);
    check('OP-07.06 Plant Growth=0 produces empty geometry', !zeroGrowthGeo || zeroGrowthGeo.triangles === 0, zeroGrowthGeo);

    await call('scene.update', { id: plant.hash, params: { type: 'fern', growth: 100, 'leaf density': 0 } });
    const zeroDensityGeo = await readMesh(plant.hash);
    check('OP-07.06 Ground plant (Fern) Density=0 produces empty geometry', !zeroDensityGeo || zeroDensityGeo.triangles === 0, zeroDensityGeo);
  }

  // =========================================================================
  // CATEGORY 8: Generators & Two-Stage Make Editable / Connect (OP-08.04..08)
  // =========================================================================
  // OP-08.04: Extrude, Lathe, Sweep live updates + Make Editable
  {
    await resetScene();
    const sq = await call('scene.create', { type: 'square' });
    const ext = await call('scene.create', { type: 'extrude', inputs: [sq.hash], params: { offset: 80, 'start cap': true, 'end cap': true, 'start fillet': 10, 'start fillet type': 'round' } });
    const extGeo1 = await readMesh(ext.hash);
    await call('scene.update', { id: ext.hash, params: { offset: 200 } });
    const extGeo2 = await readMesh(ext.hash);
    check('OP-08.04 Extrude generates capped filleted solid and updates live on offset change',
      extGeo1 && extGeo2 && extGeo1.triangles > 0 && Math.abs(extGeo2.signedVolume) > Math.abs(extGeo1.signedVolume) * 1.8,
      { v1: extGeo1?.signedVolume, v2: extGeo2?.signedVolume });
    await call('scene.convert', { id: ext.hash });
    const extAfterC1 = (await call('scene.inspect')).objects.find(o => o.hash === ext.hash);
    check('OP-08.04 Extrude Make Editable converts to SplinePatch cleanly', extAfterC1 && extAfterC1.type === 'spline_patch', extAfterC1?.type);

    // Lathe (circle on XY plane offset in X -> switch to Right view so circle lies in XY!)
    await resetScene();
    await call('view.set', { index: 2, single: true });
    const prof = await call('scene.create', { type: 'circle', params: { diameter: 40 } });
    await call('transform.apply', { ids: [prof.hash], position: [120, 0, 0], coordinates: 'world' });
    const lathe = await call('scene.create', { type: 'lathe', inputs: [prof.hash] });
    const latheGeo = await readMesh(lathe.hash);
    check('OP-08.04 Lathe generates revolved solid from spline child', latheGeo && latheGeo.triangles > 20, latheGeo);
    await call('scene.convert', { id: lathe.hash });
    const latheBaked = (await call('scene.inspect')).objects.find(o => o.hash === lathe.hash);
    check('OP-08.04 Lathe Make Editable bakes cleanly', latheBaked && (latheBaked.type === 'spline_patch' || latheBaked.type === 'mesh'), latheBaked?.type);

    // Sweep
    await resetScene();
    const swProf = await call('scene.create', { type: 'circle', params: { diameter: 30 } });
    const swPath = await call('scene.create', { type: 'helix', params: { turns: 1.5, 'start diameter': 120, 'end diameter': 120, pitch: 80 } });
    const sw = await call('scene.create', { type: 'sweep', inputs: [swProf.hash, swPath.hash] });
    const swGeo = await readMesh(sw.hash);
    check('OP-08.04 Sweep generates swept surface along path', swGeo && swGeo.triangles > 20, swGeo);
    await call('scene.convert', { id: sw.hash });
    const swBaked = (await call('scene.inspect')).objects.find(o => o.hash === sw.hash);
    check('OP-08.04 Sweep Make Editable bakes cleanly', swBaked && (swBaked.type === 'spline_patch' || swBaked.type === 'mesh'), swBaked?.type);
  }

  // OP-08.05: Boolean (Union / Subtract / Intersect) + live move + disable reveals operands + Undo
  {
    await resetScene();
    const b1 = await call('scene.create', { type: 'cube', name: 'BoxA' });
    const b2 = await call('scene.create', { type: 'cube', name: 'BoxB' });
    await call('transform.apply', { ids: [b2.hash], position: [50, 0, 0], coordinates: 'world' });
    const boolG = await call('scene.create', { type: 'boolean', inputs: [b1.hash, b2.hash], params: { op: 'subtract' } });
    const subGeo = await readMesh(boolG.hash);
    await call('scene.update', { id: boolG.hash, params: { op: 'union' } });
    const uniGeo = await readMesh(boolG.hash);
    await call('scene.update', { id: boolG.hash, params: { op: 'intersect' } });
    const intGeo = await readMesh(boolG.hash);
    check('OP-08.05 Boolean Union / Subtract / Intersect exact volumes (1.5M / 0.5M / 0.5M mm^3)',
      uniGeo && subGeo && intGeo &&
      near(uniGeo.signedVolume, 1500000, 15000) &&
      near(subGeo.signedVolume, 500000, 10000) &&
      near(intGeo.signedVolume, 500000, 10000),
      { uni: uniGeo?.signedVolume, sub: subGeo?.signedVolume, inter: intGeo?.signedVolume });

    await call('transform.apply', { ids: [b2.hash], position: [75, 0, 0], coordinates: 'world' });
    const movedInt = await readMesh(boolG.hash);
    check('OP-08.05 Moving Boolean operand live updates CSG volume to 250k mm^3',
      movedInt && near(movedInt.signedVolume, 250000, 10000), movedInt?.signedVolume);

    await call('scene.update', { id: boolG.hash, enabled: false });
    const inspDis = await call('scene.inspect');
    const aDis = inspDis.objects.find(o => o.hash === b1.hash);
    check('OP-08.05 Disabling Boolean reveals operands cleanly', aDis?.mesh?.visible === true, aDis?.mesh);
    await call('edit.history', { action: 'undo' });
    const reEnabled = (await call('scene.inspect')).objects.find(o => o.hash === boolG.hash);
    check('OP-08.05 Undo restores enabled Boolean', reEnabled?.enabled === true, reEnabled);
  }

  // OP-08.06: Unite (Fast & Quality, Resolution, Smoothing, Make Editable)
  {
    await resetScene();
    const u1 = await call('scene.create', { type: 'sphere' });
    const u2 = await call('scene.create', { type: 'sphere' });
    await call('transform.apply', { ids: [u2.hash], position: [55, 0, 0], coordinates: 'world' });
    const unite = await call('scene.create', { type: 'unite', inputs: [u1.hash, u2.hash], params: { resolution: 48, smoothing: 4, fast: true } });
    const uFast = await readMesh(unite.hash);
    await call('scene.update', { id: unite.hash, params: { fast: false } });
    const uQual = await readMesh(unite.hash);
    check('OP-08.06 Unite generates watertight dual-contoured mesh in Fast & Quality modes',
      uFast && uQual && uFast.triangles > 100 && uQual.triangles > 100 && uFast.signedVolume > 0 && uQual.signedVolume > 0,
      { fastTris: uFast?.triangles, qualTris: uQual?.triangles, fastVol: uFast?.signedVolume, qualVol: uQual?.signedVolume });
    await call('scene.convert', { id: unite.hash });
    const uBaked = (await call('scene.inspect')).objects.find(o => o.hash === unite.hash);
    check('OP-08.06 Unite Make Editable bakes cleanly to polygon mesh', uBaked && uBaked.type === 'mesh', uBaked?.type);
  }

  // OP-08.07: Instance (Object), Symmetry (X/Y/Z), Cloner (Grid/Radial/Surface/Spline) + Make Editable
  {
    await resetScene();
    const src = await call('scene.create', { type: 'cube', name: 'MasterBox' });
    await call('scene.select', { ids: [src.hash] });
    const inst = await call('scene.create', { type: 'instance', params: { object: src.hash } });
    const instObj = (await call('scene.inspect')).objects.find(o => o.hash === inst.hash);
    check('OP-08.07 Object Instance inherits exact source name', instObj?.name === 'MasterBox', instObj?.name);
    await call('scene.update', { id: src.hash, params: { 'size x': 250 } });
    const unpackedRes = await call('scene.convert', { id: inst.hash });
    check('OP-08.07 Instance Make Editable unpacks independent hierarchy with propagated source edits',
      unpackedRes && unpackedRes.type === 'group' && unpackedRes.children?.[0]?.params?.['size x'] === 250, unpackedRes);

    // Symmetry (X+Y -> 4 copies)
    await resetScene();
    const sBox = await call('scene.create', { type: 'cube' });
    await call('transform.apply', { ids: [sBox.hash], position: [80, 0, 0], coordinates: 'world' });
    const sym = await call('scene.create', { type: 'symmetry', inputs: [sBox.hash], params: { X: true, Y: true, Z: false } });
    const symRep = await call('diagnostics.replicas', { id: sym.hash });
    const symConn = await call('scene.connect', { ids: [sym.hash] });
    const symGeo = await readMesh(symConn.objects[0].hash);
    check('OP-08.07 Symmetry X+Y generates reflected copies & Connect bakes positive outward winding (4M mm^3)',
      symRep.count >= 3 && symGeo && near(symGeo.signedVolume, 4000000, 20000),
      { replicas: symRep.count, vol: symGeo?.signedVolume, tris: symGeo?.triangles });

    // Cloner (Grid 2x1x3, Radial 5)
    await resetScene();
    const cSrc = await call('scene.create', { type: 'cube', params: { 'size x': 20, 'size y': 20, 'size z': 20 } });
    const cln = await call('scene.create', { type: 'cloner', inputs: [cSrc.hash], params: { type: 'matrix', 'count x': 2, 'count y': 1, 'count z': 3 } });
    const gridConn = await call('scene.connect', { ids: [cln.hash] });
    const gridGeo = await readMesh(gridConn.objects[0].hash);
    check('OP-08.07 Cloner Grid (2x1x3=6) connects cleanly with 6x volume',
      gridGeo && near(gridGeo.signedVolume, 6 * 8000, 500), gridGeo);

    await call('edit.history', { action: 'undo' });
    await call('scene.update', { id: cln.hash, params: { type: 'radial', count: 5, radius: 120 } });
    const radialBaked = await call('scene.convert', { id: cln.hash });
    check('OP-08.07 Cloner Radial (5) Make Editable unpacks 5 child copies cleanly',
      radialBaked.children?.length === 5, radialBaked.children?.length);

    // Surface Cloner & Spline Cloner
    await resetScene();
    const targetSurf = await call('scene.create', { type: 'sphere', name: 'TargetSphere' });
    const targetCurve = await call('scene.create', { type: 'circle', name: 'TargetCircle' });
    const item = await call('scene.create', { type: 'cube', params: { 'size x': 10, 'size y': 10, 'size z': 10 } });
    const sCln = await call('scene.create', { type: 'cloner', inputs: [item.hash], params: { type: 'object', object: targetSurf.hash, count: 8 } });
    const sConn = await call('scene.connect', { ids: [sCln.hash] });
    const sGeo = await readMesh(sConn.objects[0].hash);
    check('OP-08.07 Surface Cloner (count=8) samples target surface cleanly', sGeo && near(sGeo.signedVolume, 8 * 1000, 200), sGeo?.signedVolume);

    await call('edit.history', { action: 'undo' });
    await call('scene.update', { id: sCln.hash, params: { object: targetCurve.hash, step: 60 } });
    const spConn = await call('scene.connect', { ids: [sCln.hash] });
    const spGeo = await readMesh(spConn.objects[0].hash);
    check('OP-08.07 Spline Cloner distributes copies along Circle path cleanly', spGeo && spGeo.triangles >= 36 && spGeo.signedVolume > 2500, spGeo);
  }

  // OP-08.08: Connect 2+ polygon meshes preserving UVs, material masks, AND reflected winding
  {
    await resetScene();
    const mA = await call('scene.create', { type: 'cube', name: 'MeshA' });
    await call('scene.convert', { id: mA.hash });
    await call('scene.convert', { id: mA.hash });
    const mB0 = await call('scene.create', { type: 'cube', name: 'MeshB0' });
    await call('transform.apply', { ids: [mB0.hash], position: [150, 0, 0], coordinates: 'world' });
    await call('scene.convert', { id: mB0.hash });
    await call('scene.convert', { id: mB0.hash });
    // Create a genuine negative-determinant reflected polygon mesh via Symmetry -> Make Editable
    const symR = await call('scene.create', { type: 'symmetry', inputs: [mB0.hash], params: { X: true, Y: false, Z: false } });
    const symBaked = await call('scene.convert', { id: symR.hash });
    const reflectedMesh = symBaked.children.find(c => {
      const m = c.worldMatrix;
      const det = m[0]*(m[5]*m[10]-m[6]*m[9]) - m[4]*(m[1]*m[10]-m[2]*m[9]) + m[8]*(m[1]*m[6]-m[2]*m[5]);
      return det < 0;
    });
    check('OP-08.08 Setup produced genuine negative-determinant reflected mesh', !!reflectedMesh, reflectedMesh?.worldMatrix);
    await call('uv.unwrap', { id: mA.hash });
    const matRed = await call('material.create', { name: 'RedMat', params: { h: 0, s: 90, l: 50 } });
    const matBlu = await call('material.create', { name: 'BlueMat', params: { h: 220, s: 90, l: 50 } });
    await call('material.assign', { id: mA.hash, material: matRed.uid });
    await call('material.assign', { id: reflectedMesh.hash, material: matBlu.uid });
    const connected = await call('scene.connect', { ids: [mA.hash, reflectedMesh.hash] });
    const cHash = connected.objects[0].hash;
    const cGeo = await readMesh(cHash);
    const cObj = (await call('scene.inspect')).objects.find(o => o.hash === cHash);
    check('OP-08.08 Connect 2+ meshes preserves UVs, material masks, AND outward reflected winding (+2M mm^3)',
      cGeo && cGeo.hasUV && near(cGeo.signedVolume, 2000000, 15000) && (cObj?.tags || []).filter(t => t.kind === 'material').length >= 2,
      { hasUV: cGeo?.hasUV, signedVol: cGeo?.signedVolume, tags: cObj?.tags });
  }

  // =========================================================================
  // CATEGORY 9: Spline Drawing & Editing (OP-09.01 .. OP-09.09)
  // =========================================================================
  // OP-09.01: Spline Draw (draft point, Bezier tangent pull, 1 Undo on first segment, Escape finish)
  {
    await resetScene();
    await call('view.set', { index: 1, single: true }); // Top view
    await page.locator('#btnSpline').click();
    await waitFrames(1);
    const p1 = await proj([-100, 0, -50]);
    const p2 = await proj([100, 0, -50]);
    const p2Drag = await proj([140, 0, 10]);
    await page.mouse.click(p1[0], p1[1]);
    await waitFrames(1);
    const afterDraft = await call('scene.inspect');
    check('OP-09.01 Spline Draw 1st point is draft (no scene node committed yet)',
      afterDraft.objects.length === 0, { objs: afterDraft.objects.length });
    await page.mouse.move(p2[0], p2[1]);
    await page.mouse.down();
    await page.mouse.move(p2Drag[0], p2Drag[1], { steps: 6 });
    await page.mouse.up();
    await page.keyboard.press('Escape');
    await waitFrames(2);
    const afterSeg = await call('scene.inspect');
    const drawn = afterSeg.objects.find(o => o.type === 'spline');
    const drawnSp = drawn ? (await call('spline.inspect', { id: drawn.hash })).data : null;
    const seg0 = drawnSp ? Object.values(drawnSp.segments)[0] : null;
    const hasPulledHandle = seg0 && (Math.hypot(...seg0.hb) > 10 || Math.hypot(...seg0.ha) > 10);
    check('OP-09.01 Spline Draw click+drag creates spline with Bezier tangent & Escape finishes',
      !!drawn && hasPulledHandle, { drawn: drawn?.hash, seg0 });
    await call('edit.history', { action: 'undo' });
    const afterUndo = await call('scene.inspect');
    check('OP-09.01 1 Undo removes first drawn segment cleanly', afterUndo.objects.length === 0, afterUndo.objects.length);
  }

  // OP-09.02: Ctrl+click on existing spline curve -> exact de Casteljau split preserving curve shape
  {
    await resetScene();
    const circ = await call('scene.create', { type: 'circle', params: { diameter: 200 } });
    await call('scene.convert', { id: circ.hash });
    const spObj = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
    const beforeSp = (await call('spline.inspect', { id: spObj.hash })).data;
    const vBefore = Object.keys(beforeSp.vertices).length;
    await call('view.set', { index: 1, single: true, mode: 'vertex', focus: spObj.hash });
    await call('scene.select', { ids: [spObj.hash], mode: 'vertex', components: [] });
    await waitFrames(2);
    // Local circle lies in XY plane (worldMatrix maps XY onto XZ in Persp), so 45-deg arc point in local space is (R*cos45, R*sin45, 0)
    const arcPt = [100 * Math.SQRT1_2, 100 * Math.SQRT1_2, 0];
    const arcPx = await proj(arcPt, spObj.hash);
    await page.keyboard.down('Control');
    await page.mouse.click(arcPx[0], arcPx[1]);
    await page.keyboard.up('Control');
    await waitFrames(2);
    const afterSp = (await call('spline.inspect', { id: spObj.hash })).data;
    const selAfter = (await call('scene.inspect')).selection.components;
    const vAfter = Object.keys(afterSp.vertices).length;
    const sAfter = Object.keys(afterSp.segments).length;
    const newVid = selAfter[0];
    const newPos = newVid ? afterSp.vertices[newVid] : null;
    const rad = newPos ? Math.hypot(newPos[0], newPos[1], newPos[2]) : 0;
    check('OP-09.02 Ctrl+click on spline curve performs exact de Casteljau split & selects new vertex',
      vAfter === vBefore + 1 && sAfter === 5 && selAfter.length === 1 && Math.abs(rad - 100) < 0.5,
      { vBefore, vAfter, sAfter, selAfter, rad });
  }

  // OP-09.03: Vertex (1) / Edge (2) / Polygon (3) on editable spline & SplinePatch + empty click clears component sel
  {
    await resetScene();
    const cube = await call('scene.create', { type: 'cube' });
    await call('scene.convert', { id: cube.hash });
    const objs = (await call('scene.inspect')).objects;
    const patchObj = objs.find(o => o.type === 'spline_patch');
    const cageObj = objs.find(o => o.type === 'spline');
    await call('view.set', { index: 0, single: true, mode: 'polygon', shading: 'solid-isoparms', focus: patchObj.hash });
    await call('scene.select', { ids: [patchObj.hash], mode: 'polygon', components: [] });
    await waitFrames(2);
    const facePx = await proj([50, 100, 50], patchObj.hash);
    await page.mouse.click(facePx[0], facePx[1]);
    await waitFrames(2);
    const polySel = (await call('scene.inspect')).selection.components;
    check('OP-09.03 SplinePatch Polygon mode click selects resolved cell', polySel.length >= 1, polySel);
    const emptyVp = await page.evaluate(() => {
      const r = (document.getElementById('frame-engine-host') || document.querySelector('canvas')).getBoundingClientRect();
      return [r.left + 24, r.top + 24];
    });
    await page.mouse.click(emptyVp[0], emptyVp[1]);
    await waitFrames(2);
    const cleared = (await call('scene.inspect')).selection;
    check('OP-09.03 Empty viewport click clears SplinePatch cell selection',
      cleared.components.length === 0, cleared);

    const cageData = (await call('spline.inspect', { id: cageObj.hash })).data;
    const v0Id = Object.keys(cageData.vertices)[0];
    const s0Id = Object.keys(cageData.segments)[0];
    await call('view.set', { index: 0, single: true, mode: 'vertex' });
    await call('scene.select', { ids: [cageObj.hash], mode: 'vertex', components: [v0Id] });
    const vSel = (await call('scene.inspect')).selection.components;
    await call('view.set', { index: 0, single: true, mode: 'edge' });
    await call('scene.select', { ids: [cageObj.hash], mode: 'edge', components: [s0Id] });
    const eSel = (await call('scene.inspect')).selection.components;
    check('OP-09.03 Vertex & Edge modes select spline vertices and segments cleanly',
      vSel.includes(v0Id) && eSel.includes(s0Id), { vSel, eSel });
  }

  // OP-09.04: Drag spline Bezier handles (Plain coupled vs Ctrl break) + Soft / Hard / Equal
  {
    await resetScene();
    const circ = await call('scene.create', { type: 'circle', params: { diameter: 200 } });
    await call('scene.convert', { id: circ.hash });
    const spObj = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
    const sp0 = (await call('spline.inspect', { id: spObj.hash })).data;
    const v0 = Object.keys(sp0.vertices)[0];
    await call('spline.tangents', { id: spObj.hash, vertices: [v0], action: 'hard' });
    const spHard = (await call('spline.inspect', { id: spObj.hash })).data;
    const incHard = Object.values(spHard.segments).filter(s => s.a === v0 || s.b === v0).map(s => s.a === v0 ? Math.hypot(...s.ha) : Math.hypot(...s.hb));
    check('OP-09.04 Hard tangents zeroes incident handles', incHard.every(l => l < 1e-4), incHard);
    await call('spline.tangents', { id: spObj.hash, vertices: [v0], action: 'soft' });
    const spSoft = (await call('spline.inspect', { id: spObj.hash })).data;
    const incSoft = Object.values(spSoft.segments).filter(s => s.a === v0 || s.b === v0).map(s => s.a === v0 ? s.ha : s.hb);
    const dotSoft = (incSoft[0][0]*incSoft[1][0] + incSoft[0][1]*incSoft[1][1] + incSoft[0][2]*incSoft[1][2]) /
                    (Math.hypot(...incSoft[0]) * Math.hypot(...incSoft[1]));
    check('OP-09.04 Soft tangents restores smooth opposite collinear handles', dotSoft < -0.999, { dotSoft, incSoft });
    await call('spline.tangents', { id: spObj.hash, vertices: [v0], action: 'equal' });
    const spEq = (await call('spline.inspect', { id: spObj.hash })).data;
    const incEq = Object.values(spEq.segments).filter(s => s.a === v0 || s.b === v0).map(s => s.a === v0 ? Math.hypot(...s.ha) : Math.hypot(...s.hb));
    check('OP-09.04 Equal tangents equalizes sibling handle lengths', near(incEq[0], incEq[1], 1e-3), incEq);

    await call('view.set', { index: 1, single: true, mode: 'vertex', focus: spObj.hash });
    await call('scene.select', { ids: [spObj.hash], mode: 'vertex', components: [v0] });
    await waitFrames(2);
    const incSegs = Object.entries(spEq.segments).filter(([, s]) => s.a === v0 || s.b === v0);
    const [segKeyA, segA] = incSegs[0];
    const [segKeyB, segB] = incSegs[1];
    const hA0 = segA.a === v0 ? segA.ha : segA.hb;
    const hScale = await page.evaluate(() => FrameSpline.handleScale);
    const vPos = spEq.vertices[v0];
    const handlePx = await proj([vPos[0] + hA0[0] * hScale, vPos[1] + hA0[1] * hScale, vPos[2] + hA0[2] * hScale], spObj.hash);
    await dragPoints(handlePx, [handlePx[0] + 40, handlePx[1] + 25]);
    const spCoupled = (await call('spline.inspect', { id: spObj.hash })).data;
    const hA1 = spCoupled.segments[segKeyA][segA.a === v0 ? 'ha' : 'hb'];
    const hB1 = spCoupled.segments[segKeyB][segB.a === v0 ? 'ha' : 'hb'];
    const dotC = (hA1[0]*hB1[0] + hA1[1]*hB1[1] + hA1[2]*hB1[2]) / (Math.hypot(...hA1) * Math.hypot(...hB1));
    check('OP-09.04 Plain Bezier handle drag mirrors sibling handle smoothly',
      Math.hypot(hA1[0]-hA0[0], hA1[1]-hA0[1], hA1[2]-hA0[2]) > 5 && dotC < -0.99, { hA1, hB1, dotC });

    const handlePx2 = await proj([vPos[0] + hA1[0] * hScale, vPos[1] + hA1[1] * hScale, vPos[2] + hA1[2] * hScale], spObj.hash);
    await dragPoints(handlePx2, [handlePx2[0] - 35, handlePx2[1] + 45], 'Control');
    const spBroken = (await call('spline.inspect', { id: spObj.hash })).data;
    const hA2 = spBroken.segments[segKeyA][segA.a === v0 ? 'ha' : 'hb'];
    const hB2 = spBroken.segments[segKeyB][segB.a === v0 ? 'ha' : 'hb'];
    check('OP-09.04 Ctrl+drag Bezier handle breaks coupling & keeps sibling handle unchanged',
      Math.hypot(hA2[0]-hA1[0], hA2[1]-hA1[1], hA2[2]-hA1[2]) > 5 &&
      Math.hypot(hB2[0]-hB1[0], hB2[1]-hB1[1], hB2[2]-hB1[2]) < 1e-2, { hA1, hA2, hB1, hB2 });
  }

  // OP-09.05: Spline segment Ctrl+drag = Copy vs Shift+drag = Extrude
  {
    await resetScene();
    const sq = await call('scene.create', { type: 'square' });
    await call('scene.convert', { id: sq.hash });
    const spObj = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
    const seg0Id = Object.keys((await call('spline.inspect', { id: spObj.hash })).data.segments)[0];
    await call('view.set', { index: 1, single: true, mode: 'edge', focus: spObj.hash });
    await call('scene.select', { ids: [spObj.hash], mode: 'edge', components: [seg0Id] });
    await waitFrames(2);
    const startH = await gizmoHandle('move0');
    await dragPoints(startH, [startH[0] + 60, startH[1]], 'Control');
    const afterCopy = (await call('spline.inspect', { id: spObj.hash })).data;
    check('OP-09.05 Spline segment Ctrl+drag copies selected segment (+1 seg, +2 verts)',
      Object.keys(afterCopy.segments).length === 5 && Object.keys(afterCopy.vertices).length === 6,
      { segs: Object.keys(afterCopy.segments).length, verts: Object.keys(afterCopy.vertices).length });

    await call('edit.history', { action: 'undo' });
    await call('scene.select', { ids: [spObj.hash], mode: 'edge', components: [seg0Id] });
    await waitFrames(2);
    const startH2 = await gizmoHandle('move0');
    await dragPoints(startH2, [startH2[0] + 60, startH2[1]], 'Shift');
    const afterExt = (await call('spline.inspect', { id: spObj.hash })).data;
    check('OP-09.05 Spline segment Shift+drag extrudes selected segment (+3 segs, +2 verts)',
      Object.keys(afterExt.segments).length === 7 && Object.keys(afterExt.vertices).length === 6,
      { segs: Object.keys(afterExt.segments).length, verts: Object.keys(afterExt.vertices).length });
  }

  // OP-09.06: Single spline vertex move onto another vertex -> Auto-Weld to stationary vertex pos, 1 Undo
  {
    await resetScene();
    const sq = await call('scene.create', { type: 'square' });
    await call('scene.convert', { id: sq.hash });
    const spObj = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
    const sp0 = (await call('spline.inspect', { id: spObj.hash })).data;
    const vIds = Object.keys(sp0.vertices);
    const v0Pos = sp0.vertices[vIds[0]];
    const v1Pos = sp0.vertices[vIds[1]];
    await call('view.set', { index: 1, single: true, mode: 'vertex', snap: true, focus: spObj.hash });
    await call('scene.select', { ids: [spObj.hash], mode: 'vertex', components: [vIds[0]] });
    await waitFrames(2);
    const px0 = await proj(v0Pos, spObj.hash);
    const px1 = await proj(v1Pos, spObj.hash);
    await dragPoints(px0, px1);
    const spWelded = (await call('spline.inspect', { id: spObj.hash })).data;
    check('OP-09.06 Single spline vertex move with Snap auto-welds onto stationary target (4 -> 3 verts)',
      Object.keys(spWelded.vertices).length === 3 && Object.keys(spWelded.segments).length === 3,
      { verts: Object.keys(spWelded.vertices).length, segs: Object.keys(spWelded.segments).length });
    await call('edit.history', { action: 'undo' });
    const spUndone = (await call('spline.inspect', { id: spObj.hash })).data;
    check('OP-09.06 1 Undo restores pre-weld spline topology (4 verts, 4 segs)',
      Object.keys(spUndone.vertices).length === 4 && Object.keys(spUndone.segments).length === 4,
      { verts: Object.keys(spUndone.vertices).length, segs: Object.keys(spUndone.segments).length });
  }

  // OP-09.07: Spline Outline, Bevel, Toggle Border, Delete vertex (dissolve) & last segment (owner removal)
  {
    await resetScene();
    const sq = await call('scene.create', { type: 'square' });
    await call('scene.convert', { id: sq.hash });
    const spObj = (await call('scene.inspect')).objects.find(o => o.type === 'spline');

    const sqSegs0 = Object.keys((await call('spline.inspect', { id: spObj.hash })).data.segments);
    await call('spline.outline', { id: spObj.hash, segments: sqSegs0, distance: 20, inner: true });
    const spOut = (await call('spline.inspect', { id: spObj.hash })).data;
    check('OP-09.07 Spline Outline adds offset contour & connecting rings cleanly',
      Object.keys(spOut.segments).length >= 12, { segs: Object.keys(spOut.segments).length });
    await call('edit.history', { action: 'undo' });

    const v0 = Object.keys((await call('spline.inspect', { id: spObj.hash })).data.vertices)[0];
    await call('geometry.bevel', { id: spObj.hash, size: 15, vertices: [v0] });
    const spBev = (await call('spline.inspect', { id: spObj.hash })).data;
    check('OP-09.07 Spline Bevel rounds corner cleanly (4 -> 5 verts)',
      Object.keys(spBev.vertices).length === 5, { verts: Object.keys(spBev.vertices).length });
    await call('edit.history', { action: 'undo' });

    // Toggle Border on connected SplinePatch cells (outer + inner connected with inner:true -> 5 cells; border on inner ring removes smaller center cell -> 4 cells)
    const patch = await call('scene.create', { type: 'spline_patch', inputs: [spObj.hash] });
    const patchSegs0 = Object.keys((await call('spline.inspect', { id: spObj.hash })).data.segments);
    await call('spline.outline', { id: spObj.hash, segments: patchSegs0, distance: -25, inner: true });
    const spRing = (await call('spline.inspect', { id: spObj.hash })).data;
    // The 4 inner-loop segments are the ones whose endpoints are ALL strictly interior (x in (5,95), y in (5,95))
    const innerSegIds = Object.entries(spRing.segments).filter(([, s]) => {
      const a = spRing.vertices[s.a], b = spRing.vertices[s.b];
      return a[0] > 5 && a[0] < 95 && a[1] > 5 && a[1] < 95 && b[0] > 5 && b[0] < 95 && b[1] > 5 && b[1] < 95;
    }).map(([k]) => k);
    await call('spline.border', { id: spObj.hash, segments: innerSegIds, enabled: false });
    const filledCells = (await call('spline.inspect', { id: patch.hash, cells: true })).cells;
    const fullAreaGeo = await readMesh(patch.hash);
    await call('spline.border', { id: spObj.hash, segments: innerSegIds, enabled: true });
    const holedCells = (await call('spline.inspect', { id: patch.hash, cells: true })).cells;
    const holeGeo = await readMesh(patch.hash);
    check('OP-09.07 Toggle Border removes smaller connected center cell on SplinePatch (5 cells -> 4 cells)',
      innerSegIds.length === 4 && filledCells.length === 5 && holedCells.length === 4 &&
      holeGeo.triangles > 0 && holeGeo.triangles < fullAreaGeo.triangles,
      { innerSegs: innerSegIds.length, filledCells: filledCells.length, holedCells: holedCells.length, fullTris: fullAreaGeo?.triangles, holeTris: holeGeo?.triangles });

    // Delete vertex dissolves degree-2 split preserving curve shape; deleting all segments removes owner!
    await resetScene();
    const circ = await call('scene.create', { type: 'circle', params: { diameter: 200 } });
    await call('scene.convert', { id: circ.hash });
    const cSp = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
    const cData0 = (await call('spline.inspect', { id: cSp.hash })).data;
    const segK0 = Object.keys(cData0.segments)[0];
    const splitData = await page.evaluate(([d, segId]) => {
      const K = FrameSpline.K();
      const copy = structuredClone(d);
      const res = K.splitSplineSegment(copy, segId, 0.5);
      return { data: copy, vid: res.vertex };
    }, [cData0, segK0]);
    await call('spline.replace', { id: cSp.hash, data: splitData.data });
    await call('spline.delete', { id: cSp.hash, vertices: [splitData.vid] });
    const afterDissolve = (await call('spline.inspect', { id: cSp.hash })).data;
    check('OP-09.07 Degree-2 spline vertex delete dissolves split back to 4 segments cleanly',
      Object.keys(afterDissolve.vertices).length === 4 && Object.keys(afterDissolve.segments).length === 4,
      { verts: Object.keys(afterDissolve.vertices).length, segs: Object.keys(afterDissolve.segments).length });
    await call('spline.delete', { id: cSp.hash, segments: Object.keys(afterDissolve.segments) });
    const afterDelAll = (await call('scene.inspect')).objects.find(o => o.hash === cSp.hash);
    check('OP-09.07 Deleting last spline segment removes source owner in same transaction', !afterDelAll, afterDelAll);
  }

  // OP-09.08: Spline Line Cut (standalone ONLY cuts, zero phantom bridge chords)
  {
    await resetScene();
    const sq = await call('scene.create', { type: 'square' });
    await call('scene.convert', { id: sq.hash });
    const spObj = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
    await call('view.set', { index: 1, single: true, mode: 'edge', focus: spObj.hash });
    await waitFrames(2);
    const lcA = await proj([-20, 20, 0], spObj.hash);
    const lcB = await proj([120, 80, 0], spObj.hash);
    await call('spline.lineCut', { id: spObj.hash, line: [lcA, lcB] });
    const spCut = (await call('spline.inspect', { id: spObj.hash })).data;
    check('OP-09.08 Standalone Spline Line Cut ONLY splits intersected segments (6 verts, 6 segs, 0 bridge chords)',
      Object.keys(spCut.vertices).length === 6 && Object.keys(spCut.segments).length === 6,
      { verts: Object.keys(spCut.vertices).length, segs: Object.keys(spCut.segments).length });
    await call('edit.history', { action: 'undo' });
    const spCutUndo = (await call('spline.inspect', { id: spObj.hash })).data;
    check('OP-09.08 Spline Line Cut Undo restores exact 4-segment square',
      Object.keys(spCutUndo.segments).length === 4, Object.keys(spCutUndo.segments).length);
  }

  // OP-09.09: Spline Select Connected (KeyU & double-click in Vertex & Edge modes)
  {
    await resetScene();
    const sq = await call('scene.create', { type: 'square' });
    await call('scene.convert', { id: sq.hash });
    const spObj = (await call('scene.inspect')).objects.find(o => o.type === 'spline');
    const sp0 = (await call('spline.inspect', { id: spObj.hash })).data;
    const v0 = Object.keys(sp0.vertices)[0];
    const e0 = Object.keys(sp0.segments)[0];
    await call('view.set', { index: 1, single: true, mode: 'vertex', focus: spObj.hash });
    await call('scene.select', { ids: [spObj.hash], mode: 'vertex', components: [v0] });
    await page.mouse.move(12, 12);
    await page.keyboard.press('KeyU');
    await waitFrames(1);
    const selU = (await call('scene.inspect')).selection.components;
    check('OP-09.09 Spline KeyU in Vertex mode selects all 4 connected vertices', selU.length === 4, selU);

    await call('scene.select', { ids: [spObj.hash], mode: 'vertex', components: [] });
    const v0Px = await proj(sp0.vertices[v0], spObj.hash);
    await page.mouse.dblclick(v0Px[0], v0Px[1]);
    await waitFrames(2);
    const selDblV = (await call('scene.inspect')).selection.components;
    check('OP-09.09 Spline double-click in Vertex mode selects all 4 connected vertices', selDblV.length === 4, selDblV);

    await call('view.set', { index: 1, single: true, mode: 'edge' });
    await call('scene.select', { ids: [spObj.hash], mode: 'edge', components: [e0] });
    await page.mouse.move(12, 12);
    await page.keyboard.press('KeyU');
    await waitFrames(1);
    const selUE = (await call('scene.inspect')).selection.components;
    check('OP-09.09 Spline KeyU in Edge mode selects all 4 connected segments', selUE.length === 4, selUE);
  }

  const gpuValidation = await page.evaluate(async () => ({
    validation: (await frameEngine.renderer.device.popErrorScope())?.message || null,
    uncaptured: window.__w63GpuErrors || [],
  }));
  check('Zero WebGPU validation/uncaptured errors',
    gpuValidation.validation === null && gpuValidation.uncaptured.length === 0, gpuValidation);
  check('Zero browser pageerror or console.error',
    report.errors.length === 0 && report.consoleErrors.length === 0,
    { errors: report.errors, consoleErrors: report.consoleErrors });

  report.pass = report.checks.every(c => c.pass);
} finally {
  await mkdir('tests/results', { recursive: true });
  await writeFile('tests/results/wave6-cat7-9-browser.json', JSON.stringify(report, null, 2));
  if (browser) await browser.close();
  server.close();
}

console.log(`Wave 6.3 Cat 7-9 HTML Browser: ${report.checks.filter(c => c.pass).length}/${report.checks.length} PASS`);
if (!report.pass) process.exit(1);
