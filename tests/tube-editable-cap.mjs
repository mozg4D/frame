import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { launch, ready } from '../tools/browser.mjs';

export async function tubeEditableCapChecks(page) {
  const checks = [];
  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const check = (name, pass, detail) => {
    checks.push({ name, pass: !!pass, detail });
    assert.ok(pass, name + ': ' + JSON.stringify(detail));
  };

  const expectedVol = Math.PI * (50 * 50 - 25 * 25) * 100;

  // Test 1: Parametric tube initial closed manifold topology & volume
  await call('scene.new');
  await call('view.set', { index: 0, single: true, mode: 'object', shading: 'solid-isoparms' });
  const tube = await call('scene.create', {
    type: 'tube',
    params: { 'outer diameter': 100, 'inner diameter': 50, height: 100 },
  });
  check('Parametric tube builds without error', !tube.buildError && tube.mesh?.triangles > 0, tube);

  const m1 = await call('mesh.inspect', { id: tube.hash, topology: true });
  check('Parametric tube has closed manifold topology and accurate volume',
    m1.topology.boundary.length === 0 &&
    m1.topology.nonmanifold.length === 0 &&
    m1.topology.orientationWarnings === 0 &&
    m1.topology.degenerate.length === 0 &&
    Math.abs(m1.topology.signedVolume - expectedVol) / expectedVol < 0.05,
    { boundary: m1.topology.boundary.length, nonmanifold: m1.topology.nonmanifold.length, orientationWarnings: m1.topology.orientationWarnings, degenerate: m1.topology.degenerate.length, signedVolume: m1.topology.signedVolume, expectedVol });

  // Test 2: Make Editable -> spline_patch with 16 single-loop quad cells
  const patch = await call('scene.convert', { id: tube.hash });
  check('Tube Make Editable converts cleanly to spline_patch',
    patch.type === 'spline_patch' && !patch.buildError, patch);

  const sp = await call('spline.inspect', { id: patch.hash, cells: true });
  check('Editable tube spline_patch has 16 single-loop quad cells',
    sp.cells.length === 16 && sp.cells.every(c => c.loops.length === 1 && c.loops[0].length === 4),
    { cellCount: sp.cells.length, loopShapes: sp.cells.map(c => c.loops.map(l => l.length)) });

  const m2 = await call('mesh.inspect', { id: patch.hash, topology: true });
  check('Editable tube spline_patch preserves closed manifold volume',
    m2.topology.boundary.length === 0 &&
    m2.topology.nonmanifold.length === 0 &&
    m2.topology.orientationWarnings === 0 &&
    m2.topology.degenerate.length === 0 &&
    Math.abs(m2.topology.signedVolume - expectedVol) / expectedVol < 0.05,
    { boundary: m2.topology.boundary.length, nonmanifold: m2.topology.nonmanifold.length, orientationWarnings: m2.topology.orientationWarnings, degenerate: m2.topology.degenerate.length, signedVolume: m2.topology.signedVolume });

  // Test 3: Lift one top-cap outer vertex +40 mm and verify both CAD & Organic modes
  const sceneInfo = await call('scene.inspect');
  const childHash = sceneInfo.objects.find(o => o.hash === patch.hash)?.sources?.[0];
  check('Spline patch exposes editable source spline', !!childHash, sceneInfo.objects);

  const srcInspect = await call('spline.inspect', { id: childHash });
  const topOuter = Object.entries(srcInspect.data.vertices).find(
    ([, p]) => Math.abs(p[1] - 100) < 1e-3 && Math.hypot(p[0], p[2]) > 45
  );
  check('Found outer top-cap vertex on converted tube', !!topOuter, srcInspect.data.vertices);

  const liftedData = structuredClone(srcInspect.data);
  liftedData.vertices[topOuter[0]][1] += 40;
  await call('spline.replace', { id: childHash, data: liftedData });

  for (const [label, params] of [
    ['CAD', { mode: 'cad', 'auto lod': false }],
    ['Organic', { mode: 'organic', subdivision: 6, 'auto lod': false }],
  ]) {
    const updated = await call('scene.update', { id: patch.hash, params });
    check(`${label} lifted-cap tube has no buildError`, !updated.buildError, updated);

    const spLifted = await call('spline.inspect', { id: patch.hash, cells: true });
    check(`${label} lifted-cap tube retains all 16 single-loop quad cells`,
      spLifted.cells.length === 16 && spLifted.cells.every(c => c.loops.length === 1 && c.loops[0].length === 4),
      { cellCount: spLifted.cells.length });

    const mi = await call('mesh.inspect', { id: patch.hash, topology: true });
    const posByVert = new Map(mi.vertices.map(v => [v.id, v.position]));
    let minVertexRadial = Infinity;
    let maxY = -Infinity;
    for (const v of mi.vertices) {
      const r = Math.hypot(v.position[0], v.position[2]);
      if (r < minVertexRadial) minVertexRadial = r;
      if (v.position[1] > maxY) maxY = v.position[1];
    }
    let minCentroidRadial = Infinity;
    for (const f of mi.faces) {
      const a = posByVert.get(f.vertices[0]);
      const b = posByVert.get(f.vertices[1]);
      const c = posByVert.get(f.vertices[2]);
      const cx = (a[0] + b[0] + c[0]) / 3;
      const cz = (a[2] + b[2] + c[2]) / 3;
      const r = Math.hypot(cx, cz);
      if (r < minCentroidRadial) minCentroidRadial = r;
    }

    check(`${label} lifted-cap tube keeps manifold topology, bore clearance (>=20 mm), apex (>=139.5 mm) & valid volume`,
      mi.topology.boundary.length === 0 &&
      mi.topology.nonmanifold.length === 0 &&
      mi.topology.orientationWarnings === 0 &&
      mi.topology.degenerate.length === 0 &&
      mi.topology.signedVolume > 580000 &&
      mi.topology.signedVolume < 780000 &&
      minVertexRadial >= 20 &&
      minCentroidRadial >= 20 &&
      maxY >= 139.5,
      {
        boundary: mi.topology.boundary.length,
        nonmanifold: mi.topology.nonmanifold.length,
        orientationWarnings: mi.topology.orientationWarnings,
        degenerate: mi.topology.degenerate.length,
        signedVolume: mi.topology.signedVolume,
        minVertexRadial,
        minCentroidRadial,
        maxY,
      });
  }

  // Test 4: Degenerate zero-wall tube edge case does not crash
  await call('scene.new');
  const zeroWall = await call('scene.create', {
    type: 'tube',
    params: { 'outer diameter': 100, 'inner diameter': 100, height: 100 },
  });
  check('Zero-wall degenerate tube creation does not crash', !!zeroWall?.hash, zeroWall);

  return { pass: true, checks };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const session = await launch({ headless: true });
  const errors = [];
  try {
    session.page.on('pageerror', e => errors.push(e.message || String(e)));
    await ready(session.page);
    await session.page.evaluate(() => {
      window.__tubeCapGPU = [];
      const d = frameEngine.renderer.device;
      d.addEventListener('uncapturederror', e => window.__tubeCapGPU.push(e.error.message));
      d.pushErrorScope('validation');
    });
    const res = await tubeEditableCapChecks(session.page);
    const gpu = await session.page.evaluate(async () => ({
      validation: (await frameEngine.renderer.device.popErrorScope())?.message || null,
      uncaptured: window.__tubeCapGPU,
    }));
    const pass = res.pass && !errors.length && !gpu.validation && !gpu.uncaptured.length;
    console.log(JSON.stringify({ pass, checks: res.checks.length, errors, gpu }, null, 2));
    process.exitCode = pass ? 0 : 1;
  } finally {
    await session.close();
  }
}
