import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { launch, ready } from '../tools/browser.mjs';

export async function booleanSphereDragChecks(page) {
  const checks = [];
  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const check = (name, pass, detail) => {
    checks.push({ name, pass: !!pass, detail });
    assert.ok(pass, name + ': ' + JSON.stringify(detail));
  };

  const inspectVisibility = async (boolHash, aHash, bHash) => page.evaluate(([boolH, aH, bH]) => {
    const meshes = frameEngine.scene.meshes;
    const visHashes = meshes.filter(m => !m.replicaMatrix && m.frameVisible !== false).map(m => m.hashId);
    const boolMesh = meshes.find(m => !m.replicaMatrix && m.hashId === boolH);
    const aMesh = meshes.find(m => !m.replicaMatrix && m.hashId === aH);
    const bMesh = meshes.find(m => !m.replicaMatrix && m.hashId === bH);
    const bNode = frameNodeByHash(boolH);
    const dA = frameEngine.splineDisplays.get(aH);
    const dB = frameEngine.splineDisplays.get(bH);
    const dBool = frameEngine.splineDisplays.get(boolH);
    return {
      buildError: bNode?.splineError || null,
      boolTriangles: boolMesh?.triangleCount || 0,
      boolVisible: boolMesh ? boolMesh.frameVisible !== false : false,
      aVisible: aMesh ? aMesh.frameVisible !== false : false,
      bVisible: bMesh ? bMesh.frameVisible !== false : false,
      visHashes,
      aIsoparmsShown: !!(dA && dA.visible && !dA.consumed),
      bIsoparmsShown: !!(dB && dB.visible && !dB.consumed),
      boolIsoparmsShown: !!(dBool && dBool.visible && !dBool.consumed),
    };
  }, [boolHash, aHash, bHash]);

  const setSpherePosLive = async (hash, pos) => {
    await call('transform.apply', { ids: [hash], position: pos });
  };

  // 1. Overlapping, grazing, and separated sphere Boolean across Union / Subtract / Intersect
  for (const op of ['union', 'subtract', 'intersect']) {
    await call('scene.new');
    await call('view.set', { index: 0, single: true, mode: 'object', shading: 'solid-isoparms' });
    const a = await call('scene.create', { type: 'sphere' });
    const b = await call('scene.create', { type: 'sphere' });
    await call('transform.apply', { ids: [b.hash], position: [45, 0, 0] });
    const boolNode = await call('scene.create', { type: 'boolean', inputs: [a.hash, b.hash], params: { op } });
    check(`Sphere Boolean ${op} initial overlapping state`,
      !boolNode.buildError && boolNode.evaluation?.report?.trusted && boolNode.mesh?.triangles > 0,
      { err: boolNode.buildError, report: boolNode.evaluation?.report });

    const visInit = await inspectVisibility(boolNode.hash, a.hash, b.hash);
    check(`Sphere Boolean ${op} hides operand meshes & operand isoparms on publish`,
      visInit.boolVisible && visInit.boolTriangles > 0 && !visInit.aVisible && !visInit.bVisible && !visInit.aIsoparmsShown && !visInit.bIsoparmsShown,
      visInit);

    // Move across overlapping, near-grazing, and separated offsets
    const offsets = [[60, 12, -5], [99.5, 0, 0], [100.0, 0, 0], [100.05, 0, 0], [150, 0, 0], [50, 0, 0]];
    for (const pos of offsets) {
      await setSpherePosLive(b.hash, pos);
      const v = await inspectVisibility(boolNode.hash, a.hash, b.hash);
      const expectNonEmpty = !(op === 'intersect' && pos[0] >= 100);
      check(`Sphere Boolean ${op} at [${pos.join(',')}] valid without operand ghosting`,
        !v.buildError && (!expectNonEmpty ? v.boolTriangles === 0 : (!v.aVisible && !v.bVisible && !v.aIsoparmsShown && !v.bIsoparmsShown && v.boolVisible && v.boolTriangles > 0)),
        v);
    }
  }

  // 2. Real pointer drag on second sphere inside Union Boolean
  await call('scene.new');
  await call('view.set', { index: 0, single: true, mode: 'object', shading: 'solid-isoparms' });
  const a = await call('scene.create', { type: 'sphere' });
  const b = await call('scene.create', { type: 'sphere' });
  await call('transform.apply', { ids: [b.hash], position: [40, 0, 0] });
  const boolNode = await call('scene.create', { type: 'boolean', inputs: [a.hash, b.hash], params: { op: 'union' } });
  await call('scene.select', { ids: [b.hash], mode: 'object' });
  await call('diagnostics.frame', { frames: 2 });

  const handle = await page.evaluate(() => frameEngine.gizmoState?.handles?.find(h => h.part === 'move0')?.suggested || null);
  check('Move gizmo handle available for Boolean child sphere drag', Array.isArray(handle) && handle.length === 2, handle);

  await page.mouse.move(handle[0], handle[1]);
  await page.mouse.down();
  for (let s = 1; s <= 4; s++) {
    await page.mouse.move(handle[0] + s * 18, handle[1] - s * 5, { steps: 3 });
    await page.waitForTimeout(40);
    const liveVis = await inspectVisibility(boolNode.hash, a.hash, b.hash);
    check(`Live pointer drag step ${s} keeps operands hidden and Boolean visible`,
      !liveVis.buildError && !liveVis.aVisible && !liveVis.bVisible && !liveVis.aIsoparmsShown && !liveVis.bIsoparmsShown && liveVis.boolVisible && liveVis.boolTriangles > 0,
      liveVis);
  }
  await page.mouse.up();
  await page.waitForFunction(() => !FrameSpline.busy, { timeout: 10000 });
  const afterDrag = await inspectVisibility(boolNode.hash, a.hash, b.hash);
  check('Completed pointer drag publishes clean Union sphere Boolean',
    !afterDrag.buildError && afterDrag.boolVisible && afterDrag.boolTriangles > 0 && !afterDrag.aVisible && !afterDrag.bVisible,
    afterDrag);

  return { pass: true, checks };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const session = await launch({ headless: true });
  const errors = [];
  try {
    session.page.on('pageerror', e => errors.push(e.message || String(e)));
    await ready(session.page);
    await session.page.evaluate(() => {
      window.__booleanDragGPU = [];
      const d = frameEngine.renderer.device;
      d.addEventListener('uncapturederror', e => window.__booleanDragGPU.push(e.error.message));
      d.pushErrorScope('validation');
    });
    const res = await booleanSphereDragChecks(session.page);
    const gpu = await session.page.evaluate(async () => ({
      validation: (await frameEngine.renderer.device.popErrorScope())?.message || null,
      uncaptured: window.__booleanDragGPU,
    }));
    const pass = res.pass && !errors.length && !gpu.validation && !gpu.uncaptured.length;
    console.log(JSON.stringify({ pass, checks: res.checks.length, errors, gpu }, null, 2));
    process.exitCode = pass ? 0 : 1;
  } finally {
    await session.close();
  }
}
