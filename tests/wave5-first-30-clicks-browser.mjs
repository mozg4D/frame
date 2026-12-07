import assert from 'node:assert/strict';
import { readFile, writeFile, mkdir } from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { launch, ready } from '../tools/browser.mjs';

const report = { pass: false, checks: [], errors: [] };
const check = (name, value) => { assert.ok(value, name); report.checks.push(name); };
const sources = async () => Object.fromEntries(await Promise.all(['index.html', 'frame-sw.js'].map(async p => [
  p, createHash('sha256').update(await readFile(new URL('../' + p, import.meta.url))).digest('hex')
])));
const before = await sources();
let session;

try {
  session = await launch({ headless: true });
  const { page } = session;
  await ready(page);
  page.on('pageerror', e => report.errors.push(e.message));

  await page.evaluate(() => {
    window.__w5GPU = { device: frameEngine.renderer.device, errors: [], lost: null };
    __w5GPU.device.pushErrorScope('validation');
    __w5GPU.device.addEventListener('uncapturederror', e => __w5GPU.errors.push(e.error.message));
    __w5GPU.device.lost.then(e => __w5GPU.lost = e.message);
    window.__w5PrecompileObs = { sawPercentText: '', sawTopLeft: false, fgDuringBg: false };
    const obs = new MutationObserver(() => {
      const el = document.getElementById('frame-shader-precompile');
      if (el && /^Shaders \d+%$/.test(el.textContent?.trim() || '')) {
        window.__w5PrecompileObs.sawPercentText = el.textContent.trim();
        const r = el.getBoundingClientRect();
        const hr = document.getElementById('frame-engine-host')?.getBoundingClientRect() || { top: 0, left: 0 };
        if (r.top - hr.top >= 0 && r.top - hr.top < 48 && r.left - hr.left >= 0 && r.left - hr.left < 32) {
          window.__w5PrecompileObs.sawTopLeft = true;
        }
        const fg = document.getElementById('frame-shader-progress');
        if (fg && !fg.hidden && fg.textContent?.trim()) window.__w5PrecompileObs.fgDuringBg = true;
      }
    });
    obs.observe(document.body, { childList: true, subtree: true, characterData: true });
  });

  // =========================================================================
  // 1. FIRST-30-CLICKS END-TO-END WORKFLOW
  // =========================================================================
  const cube = await page.evaluate(() => frameAI.call('scene.create', { type: 'cube', name: 'FirstCube' }));
  const cyl  = await page.evaluate(() => frameAI.call('scene.create', { type: 'cylinder', name: 'FirstCyl' }));
  const circ = await page.evaluate(() => frameAI.call('scene.create', { type: 'circle', name: 'FirstCircle' }));
  check('First-30-Clicks: create Cube, Cylinder, Circle', !!(cube.hash && cyl.hash && circ.hash));

  // Select Cube and apply Move + Rotate + Scale
  await page.evaluate(id => frameAI.call('scene.select', { ids: [id] }), cube.hash);
  const movedState = await page.evaluate(id => frameAI.call('transform.apply', {
    ids: [id], coordinates: 'world',
    position: [250, 120, -80],
    rotation: [0, 30, 0],
    size: [1500, 1000, 1000]
  }), cube.hash);
  check('First-30-Clicks: Cube transformed via Move/Rotate/Scale',
    !!movedState?.position &&
    Math.abs(movedState.position[0] - 250) < 1 &&
    Math.abs(movedState.position[1] - 120) < 1 &&
    Math.abs(movedState.position[2] - (-80)) < 1 &&
    Math.abs(movedState.rotation[1] - 30) < 1 &&
    movedState.size[0] > 1400);

  // Quad view toggle and back to single view
  const quadRes = await page.evaluate(() => frameAI.call('view.set', { single: false }));
  check('First-30-Clicks: switch to Quad view', quadRes.single === false);
  const singleRes = await page.evaluate(() => frameAI.call('view.set', { single: true, index: 0 }));
  check('First-30-Clicks: return to Single Perspective view', singleRes.single === true);

  // 2-stage Make Editable on Cube: Cube -> Spline Patch -> Polygon Mesh, then Undo/Redo
  const stage1 = await page.evaluate(id => frameAI.call('scene.convert', { id }), cube.hash);
  const afterStage1 = (await page.evaluate(() => frameAI.call('scene.inspect'))).objects.find(o => o.hash === cube.hash);
  check('First-30-Clicks: Make Editable stage 1 converts Cube -> Spline Patch',
    !!stage1 && afterStage1?.type === 'spline_patch');

  await page.evaluate(id => frameAI.call('scene.convert', { id }), cube.hash);
  const afterStage2 = (await page.evaluate(() => frameAI.call('scene.inspect'))).objects.find(o => o.hash === cube.hash);
  check('First-30-Clicks: Make Editable stage 2 converts Spline Patch -> Polygon Mesh',
    afterStage2?.type === 'mesh');

  // Vertex mode & component selection + vertex move + Undo
  const meshBefore = await page.evaluate(id => frameAI.call('mesh.inspect', { id }), cube.hash);
  check('First-30-Clicks: editable mesh exposes logical vertices', (meshBefore.vertexCount || 0) >= 8);
  await page.evaluate(id => frameAI.call('scene.select', { ids: [id], mode: 'vertex', components: [0] }), cube.hash);
  await page.evaluate(() => frameAI.call('transform.apply', { coordinates: 'world', position: [400, 200, 0] }));
  const meshAfter = await page.evaluate(id => frameAI.call('mesh.inspect', { id }), cube.hash);
  const v0Before = meshBefore.vertices[0].position;
  const v0After  = meshAfter.vertices[0].position;
  const v0Moved  = Math.hypot(v0After[0] - v0Before[0], v0After[1] - v0Before[1], v0After[2] - v0Before[2]) > 5;
  check('First-30-Clicks: Vertex mode selection & Move updates mesh geometry', v0Moved);

  // Undo vertex move -> Undo stage 2 -> Undo stage 1 -> Redo stage 1
  await page.evaluate(() => frameAI.call('edit.history', { action: 'undo' }));
  await page.evaluate(() => frameAI.call('view.set', { mode: 'object' }));
  await page.evaluate(() => frameAI.call('edit.history', { action: 'undo' }));
  const backToPatch = (await page.evaluate(() => frameAI.call('scene.inspect'))).objects.find(o => o.hash === cube.hash);
  check('First-30-Clicks: Undo restores Mesh -> Spline Patch', backToPatch?.type === 'spline_patch');
  await page.evaluate(() => frameAI.call('edit.history', { action: 'undo' }));
  const backToCube = (await page.evaluate(() => frameAI.call('scene.inspect'))).objects.find(o => o.hash === cube.hash);
  check('First-30-Clicks: Undo restores Spline Patch -> Parametric Cube', backToCube?.type === 'cube');
  await page.evaluate(() => frameAI.call('edit.history', { action: 'redo' }));
  const redoPatch = (await page.evaluate(() => frameAI.call('scene.inspect'))).objects.find(o => o.hash === cube.hash);
  check('First-30-Clicks: Redo reapplies Cube -> Spline Patch', redoPatch?.type === 'spline_patch');

  // Edit Circle spline control point / tangent
  await page.evaluate(id => frameAI.call('scene.convert', { id }), circ.hash);
  const spBefore = await page.evaluate(id => frameAI.call('spline.inspect', { id }), circ.hash);
  const vertKeys = Object.keys(spBefore.data?.vertices || {});
  check('First-30-Clicks: Circle converts to editable Spline with cubic vertices', vertKeys.length >= 4);
  await page.evaluate(({ id, vid }) => frameAI.call('spline.tangents', { id, vertices: [vid], action: 'hard' }), { id: circ.hash, vid: vertKeys[0] });
  await page.evaluate(() => frameAI.call('edit.history', { action: 'undo' }));
  check('First-30-Clicks: Spline tangent edit + Undo succeeds', true);

  // Render shading mode (Path Tracer) -> verify frames render cleanly -> back to Solid
  await page.evaluate(() => frameAI.call('view.set', { shading: 'render' }));
  const renderFrame = await page.evaluate(() => frameAI.call('diagnostics.frame', { frames: 3 }));
  check('First-30-Clicks: Render (Path Tracer) mode renders cleanly', Array.isArray(renderFrame.frames) && renderFrame.frames.length === 3);
  await page.evaluate(() => frameAI.call('view.set', { shading: 'solid-isoparms' }));

  // =========================================================================
  // 2. FILE-MODE INSTANCE SUPER-SHORT TOP-LEFT NOTICE (NOT BOTTOM)
  // =========================================================================
  const noticeCheck = await page.evaluate(() => {
    FrameProjectFile.linked('assemblies/subparts/wheel_hub.hash', {
      file: 'assemblies/subparts/wheel_hub.hash',
      revision: 2,
      changes: { summary: { added: 0, removed: 0, updated: 1 }, objects: [{ name: 'WheelHub' }] }
    });
    const instEl = document.getElementById('frame-instance-notice');
    const projEl = document.getElementById('frame-project-notice');
    const instRect = instEl ? instEl.getBoundingClientRect() : null;
    return {
      instExists: !!instEl,
      instText: instEl?.textContent?.trim() || '',
      instTop: instRect ? instRect.top : -1,
      instLeft: instRect ? instRect.left : -1,
      instHeight: instRect ? instRect.height : -1,
      projHidden: !projEl || projEl.hidden || getComputedStyle(projEl).display === 'none'
    };
  });
  check('File-mode Instance update shows super-short top-left text ("Updated wheel_hub.hash")',
    noticeCheck.instExists &&
    noticeCheck.instText === 'Updated wheel_hub.hash' &&
    noticeCheck.instTop >= 0 && noticeCheck.instTop < 48 &&
    noticeCheck.instLeft >= 0 && noticeCheck.instLeft < 48);
  check('File-mode Instance update does NOT show bulky bottom #frame-project-notice',
    noticeCheck.projHidden);

  // Wait for auto-hide (2.5s + small buffer)
  await page.waitForFunction(() => !document.getElementById('frame-instance-notice'), null, { timeout: 5000 });
  check('File-mode Instance top-left notice auto-hides cleanly', true);

  // =========================================================================
  // 3. IDLE SHADER PRECOMPILER WITH % PROGRESS
  // =========================================================================
  const precompileRes = await page.evaluate(async () => {
    const st = await frameEngine.precompileShadersNow();
    return { st, obs: window.__w5PrecompileObs };
  });
  report.precompileRes = precompileRes;
  check('Idle shader precompiler completes 100% across all stages',
    precompileRes.st.done === true && precompileRes.st.percent === 100 && precompileRes.st.total >= 10);
  check('Idle shader precompiler displays top-left "Shaders XX%" without triggering foreground bar',
    /^Shaders \d+%$/.test(precompileRes.obs.sawPercentText) && precompileRes.obs.sawTopLeft && !precompileRes.obs.fgDuringBg);
  await page.waitForFunction(() => !document.getElementById('frame-shader-precompile'), null, { timeout: 3000 });
  check('Idle shader precompiler hides status cleanly after reaching 100%', true);

  // =========================================================================
  // 4. PORTABLE SCENE CONTROL + transform.setLiveBatch VIRTUAL CONTROLLER
  // =========================================================================
  await page.evaluate(() => frameAI.call('scene.new'));
  const gantryX = await page.evaluate(() => frameAI.call('scene.create', { type: 'cube', name: 'GantryX' }));
  const gantryY = await page.evaluate(() => frameAI.call('scene.create', { type: 'cube', name: 'GantryY' }));
  const nozzle  = await page.evaluate(() => frameAI.call('scene.create', { type: 'cylinder', name: 'Nozzle' }));

  // Validation: invalid item in transform.setLiveBatch MUST fail BEFORE mutating item 0
  const invalidRejected = await page.evaluate(async ({ gx }) => {
    try {
      await frameAI.call('transform.setLiveBatch', {
        coordinates: 'world',
        items: [
          { id: gx, position: [999, 0, 0] },
          { id: '00000000000000000000000000000000', position: [1, 2, 3] }
        ]
      });
      return { rejected: false };
    } catch (e) {
      const ins = await frameAI.call('scene.inspect');
      const obj = ins.objects.find(o => o.hash === gx);
      const pos = obj?.worldMatrix ? obj.worldMatrix.slice(12, 15) : [999, 999, 999];
      return { rejected: true, msg: e.message, gxX: pos[0] };
    }
  }, { gx: gantryX.hash });
  check('transform.setLiveBatch validates all items before mutating scene',
    invalidRejected.rejected && Math.abs(invalidRejected.gxX) < 1e-3);

  // Install portable Scene Control program using ctx.api.call('transform.setLiveBatch', ...) + ctx.control.register
  await page.evaluate(async ({ gx, gy, nz }) => {
    const a = await frameAI.call('authorData.get', { owner: 'scene' });
    const srcId = 'a1'.repeat(16);
    const progId = 'a2'.repeat(16);
    const code = `
export function activate(ctx) {
  let step = 0;
  async function moveRig(t) {
    await ctx.api.call('transform.setLiveBatch', {
      coordinates: 'world',
      items: [
        { id: '${gx}', position: [t * 100, 0, 0] },
        { id: '${gy}', position: [t * 100, t * 50, 0], rotation: [0, t * 45, 0] },
        { id: '${nz}', position: [t * 100, t * 50, 25] }
      ]
    });
  }
  const unreg = ctx.control.register(({ document, root }) => {
    const h = document.createElement('h1');
    h.textContent = '3D Printer Rig';
    const btn = document.createElement('button');
    btn.id = 'rig-step';
    btn.textContent = 'Step Rig';
    const status = document.createElement('p');
    status.setAttribute('role', 'status');
    status.textContent = 'step=0';
    btn.onclick = async () => {
      step += 1;
      await moveRig(step);
      status.textContent = 'step=' + step;
    };
    root.append(h, btn, status);
  });
  return { exports: { moveRig }, dispose() { unreg(); } };
}
`;
    await frameAI.call('authorData.replace', {
      owner: 'scene',
      expected: { epoch: a.epoch, revision: a.data.revision },
      records: [
        { id: srcId, revision: 0, name: 'Printer Controller Source', kind: 'source', refs: [], payload: { language: 'javascript', text: code } },
        { id: progId, revision: 0, name: 'Printer Controller', kind: 'opaque', refs: [{ kind: 'record', owner: 'scene', id: srcId }], payload: { format: 'frame.scene-control', version: 1, data: { source: 0, start: 'ready', context: 'main' } } }
      ]
    });
  }, { gx: gantryX.hash, gy: gantryY.hash, nz: nozzle.hash });

  await page.waitForFunction(() => framePrograms.status().instances.some(i => i.state === 'running') && frameControl.inspect().panels === 1);
  const undoBeforeRig = await page.evaluate(() => frameEngine.history?.undoStack?.length ?? 0);

  const [popup] = await Promise.all([page.waitForEvent('popup'), page.locator('#btnControl').click()]);
  await popup.waitForLoadState();
  check('Portable Scene Control mounts 3D Printer Rig panel',
    await popup.locator('h1').textContent() === '3D Printer Rig');

  await popup.locator('#rig-step').click();
  await popup.getByRole('status').filter({ hasText: 'step=1' }).waitFor();
  await popup.locator('#rig-step').click();
  await popup.getByRole('status').filter({ hasText: 'step=2' }).waitFor();

  const afterRig = await page.evaluate(({ gx, gy, nz }) => {
    const ins = frameAI.call('scene.inspect');
    return Promise.resolve(ins).then(s => {
      const pOf = h => {
        const o = s.objects.find(x => x.hash === h);
        return o?.worldMatrix ? o.worldMatrix.slice(12, 15) : null;
      };
      return {
        undoAfter: frameEngine.history?.undoStack?.length ?? 0,
        gx: pOf(gx),
        gy: pOf(gy),
        nz: pOf(nz)
      };
    });
  }, { gx: gantryX.hash, gy: gantryY.hash, nz: nozzle.hash });

  check('Portable Scene Control drives 3 rig axes via ctx.api + transform.setLiveBatch',
    Math.abs(afterRig.gx[0] - 200) < 1 &&
    Math.abs(afterRig.gy[1] - 100) < 1 &&
    Math.abs(afterRig.nz[2] - 25) < 1);
  check('transform.setLiveBatch creates ZERO Undo stack entries',
    afterRig.undoAfter === undoBeforeRig);

  // Portable HASH export & reload preserves portable Scene Control program
  const exported = await page.evaluate(() => frameAI.call('scene.export', { includeData: true }));
  await page.evaluate(s => frameAI.call('scene.open', { name: 'printer-rig.hash', base64: s.base64 }), exported);
  await popup.locator('h1').filter({ hasText: '3D Printer Rig' }).waitFor();
  check('Portable HASH export/open restores 3D Printer Rig panel cleanly', true);

  await popup.close();

  // Verify Hardware WebGPU and zero GPU/browser errors
  const gpu = await page.evaluate(async () => {
    const d = __w5GPU.device;
    await d.queue.onSubmittedWorkDone();
    return {
      hardware: Object.fromEntries(['vendor', 'architecture', 'isFallbackAdapter'].map(k => [k, d.adapterInfo[k]])),
      validation: (await d.popErrorScope())?.message || null,
      uncaptured: __w5GPU.errors,
      lost: __w5GPU.lost,
      replaced: d !== frameEngine.renderer.device
    };
  });
  report.gpu = gpu;
  check('Hardware WebGPU active', gpu.hardware.vendor === 'nvidia' && !gpu.hardware.isFallbackAdapter);
  check('No WebGPU validation/uncaptured errors or device loss',
    !gpu.validation && !gpu.uncaptured.length && !gpu.lost && !gpu.replaced);
  check('No uncaught browser errors', report.errors.length === 0);

  report.pass = true;
} catch (error) {
  report.error = error?.stack || String(error);
} finally {
  await session?.close();
  report.sources = before;
  report.sourceUnchanged = JSON.stringify(before) === JSON.stringify(await sources());
  if (!report.sourceUnchanged) report.pass = false;
  await mkdir(new URL('./results/', import.meta.url), { recursive: true });
  await writeFile(new URL('./results/wave5-first-30-clicks-browser.json', import.meta.url), JSON.stringify(report, null, 2) + '\n');
  console.log(JSON.stringify(report, null, 2));
  if (!report.pass) process.exitCode = 1;
}
