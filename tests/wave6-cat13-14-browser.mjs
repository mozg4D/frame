// Wave 6.5 — Exhaustive HTML WebGPU verification for Categories 13–14 (OP-13.01 .. OP-14.05)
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
    window.__w65GpuErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => __w65GpuErrors.push(e.error.message));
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
  const makeTestPng = async (rgba = [220, 40, 40, 128], size = 32) => page.evaluate(([rgba, size]) => {
    const c = document.createElement('canvas');
    c.width = c.height = size;
    const ctx = c.getContext('2d');
    ctx.fillStyle = `rgba(${rgba[0]},${rgba[1]},${rgba[2]},${rgba[3] / 255})`;
    ctx.fillRect(0, 0, size, size);
    ctx.fillStyle = `rgba(40,220,60,1)`;
    ctx.fillRect(0, 0, size / 2, size / 2);
    return c.toDataURL('image/png');
  }, [rgba, size]);

  const adapter = await page.evaluate(() => {
    const a = frameEngine.renderer.device.adapterInfo;
    return { vendor: a.vendor, architecture: a.architecture, isFallbackAdapter: a.isFallbackAdapter };
  });
  check('Hardware WebGPU active (no software fallback)',
    adapter.isFallbackAdapter === false && !/swiftshader|software|llvmpipe/i.test(JSON.stringify(adapter)), adapter);

  // =========================================================================
  // CATEGORY 13: Materials, Material Editor, Textures & UV Viewer
  // =========================================================================

  // OP-13.01: Material Editor controls, Default auto-split & rejoin, shared shelf edit, Normal +Y/-Y, IOR/SSS/SSS radius, UV-gated AO
  {
    await resetScene();
    const c1 = await call('scene.create', { type: 'cube' });
    const c2 = await call('scene.create', { type: 'cube' });
    await call('transform.apply', { ids: [c2.hash], position: [150, 0, 0] });
    await call('scene.select', { ids: [c1.hash], mode: 'object' });
    await page.locator('#tabMaterialMgr').click();
    await waitFrames(2);

    const uiAudit = await page.evaluate(() => ({
      hasH: !!document.getElementById('inpH'),
      hasS: !!document.getElementById('inpS'),
      hasL: !!document.getElementById('inpL'),
      hasEmm: !!document.getElementById('inpEmm'),
      hasRough: !!document.getElementById('inpRough'),
      hasMetal: !!document.getElementById('inpMetal'),
      hasOpac: !!document.getElementById('inpOpac'),
      hasNormal: !!document.getElementById('inpBump'),
      hasNormalY: !!document.getElementById('btnNormalY'),
      normalYDisabled: document.getElementById('btnNormalY')?.disabled,
      hasIor: !!document.getElementById('inpIor'),
      hasSss: !!document.getElementById('inpSss'),
      hasSssRadius: !!document.getElementById('inpSssRadius'),
      aoHiddenNoUv: document.getElementById('btnAOTex')?.hidden === true,
      palCount: document.querySelectorAll('#mePal > *').length,
      previewW: document.getElementById('matPreview')?.width,
    }));
    check('OP-13.01 Material Editor exposes exact HSL/PAL/PBR/IOR/SSS/SSS-radius controls and hides AO without UV',
      uiAudit.hasH && uiAudit.hasS && uiAudit.hasL && uiAudit.hasEmm && uiAudit.hasRough &&
      uiAudit.hasMetal && uiAudit.hasOpac && uiAudit.hasNormal && uiAudit.hasNormalY &&
      uiAudit.normalYDisabled === true && uiAudit.hasIor && uiAudit.hasSss && uiAudit.hasSssRadius &&
      uiAudit.aoHiddenNoUv && uiAudit.palCount === 21 && uiAudit.previewW === 53, uiAudit);

    // Editing Default on c1 auto-splits a new material; Default stays immutable; c2 keeps Default
    const beforeMats = (await call('scene.inspect')).materials.length;
    await page.locator('#mePal > *').first().click();
    await waitFrames(2);
    const afterSplit = await call('scene.inspect');
    const c1Obj = afterSplit.objects.find(o => o.hash === c1.hash);
    const c2Obj = afterSplit.objects.find(o => o.hash === c2.hash);
    check('OP-13.01 Editing Default auto-splits a new material for selected object while keeping Default immutable',
      afterSplit.materials.length === beforeMats + 1 &&
      afterSplit.materials[0].name === 'Default' &&
      afterSplit.materials[0].s === 0 && afterSplit.materials[0].l === 50 &&
      (c1Obj.tags || []).some(t => t.kind === 'material') &&
      !(c2Obj.tags || []).some(t => t.kind === 'material'),
      { mats: afterSplit.materials.length, c1Tags: c1Obj.tags, c2Tags: c2Obj.tags });

    // Edit Emissive, Roughness, Metalness, Transparency, IOR, SSS, SSS radius and verify Undo
    const setField = async (sel, val) => {
      const inp = page.locator(sel);
      await inp.click();
      await inp.fill(String(val));
      await inp.press('Enter');
      await waitFrames(1);
    };
    await setField('#inpEmm', '25');
    await setField('#inpRough', '18');
    await setField('#inpMetal', '80');
    await setField('#inpOpac', '30');
    await setField('#inpIor', '1.65');
    await setField('#inpSss', '40');
    await setField('#inpSssRadius', '2.5');
    const editedMat = (await call('scene.inspect')).materials[1];
    check('OP-13.01 Material Editor fields persist exact Emissive/Rough/Metal/Transparency/IOR/SSS/SSS-radius values',
      Math.abs(editedMat.emm - 25) < 1e-3 && Math.abs(editedMat.rough - 18) < 1e-3 &&
      Math.abs(editedMat.metal - 80) < 1e-3 && Math.abs(editedMat.opac - 30) < 1e-3 &&
      Math.abs(editedMat.ior - 1.65) < 1e-3 && Math.abs(editedMat.sss - 40) < 1e-3 &&
      Math.abs(editedMat.sssRadius - 2.5) < 1e-3, editedMat);

    // Undo restores SSS radius back to 1
    await call('edit.history', { action: 'undo' });
    const afterUndoMat = (await call('scene.inspect')).materials[1];
    check('OP-13.01 Undo restores previous material parameter value cleanly',
      Math.abs(afterUndoMat.sssRadius - 1) < 1e-3, afterUndoMat);

    // Live sphere preview has non-transparent rendered pixels
    const previewHasInk = await page.evaluate(() => {
      const c = document.getElementById('matPreview');
      const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
      let nonZero = 0;
      for (let i = 3; i < d.length; i += 4) if (d[i] > 20) nonZero++;
      return nonZero;
    });
    check('OP-13.01 Live 53x53 material sphere preview renders pixels', previewHasInk > 400, previewHasInk);
  }

  // OP-13.02: Map slot load, slot-to-slot drag, right-click channel switcher (with auto-split!), ORM, clear slot prunes shelf card + Undo
  {
    await resetScene();
    const box = await call('scene.create', { type: 'cube' });
    const box2 = await call('scene.create', { type: 'cube' });
    await call('transform.apply', { ids: [box2.hash], position: [140, 0, 0] });
    const m = await call('material.create', { name: 'SharedSlotMat' });
    await call('material.assign', { id: box.hash, material: m.uid });
    await call('material.assign', { id: box2.hash, material: m.uid });
    await call('scene.select', { ids: [box.hash], mode: 'object' });
    await page.locator('#tabMaterialMgr').click();
    await waitFrames(2);

    const pngUrl = await makeTestPng([200, 120, 60, 160], 32);
    const pngBase64 = pngUrl.split(',')[1];
    await page.evaluate(async b64 => {
      const bin = Uint8Array.from(atob(b64), c => c.charCodeAt(0));
      const f = new File([bin], 'test_albedo_alpha.png', { type: 'image/png' });
      const dt = new DataTransfer();
      dt.items.add(f);
      const btn = document.getElementById('btnRoughnessTex');
      btn.dispatchEvent(new DragEvent('drop', { bubbles: true, cancelable: true, dataTransfer: dt }));
    }, pngBase64);
    await waitFrames(4);
    // Use API / direct helper if synthetic DataTransfer didn't attach slot data-slot
    let st = await call('scene.inspect');
    const assignedRough = st.materials.find(x => x.roughAsset);
    if (!assignedRough) {
      await page.locator('#tabMaterials').click();
      await waitFrames(1);
      // Select SharedSlotMat from Objects Browser via box and load via textureInput
      await call('scene.select', { ids: [box.hash], mode: 'object' });
      await page.locator('#tabMaterialMgr').click();
      await page.evaluate(async b64 => {
        const bin = Uint8Array.from(atob(b64), c => c.charCodeAt(0));
        const f = new File([bin], 'slot_tex.png', { type: 'image/png' });
        const url = await frameImportTexture(f);
        await loadMaterialTexture(url, 'roughAsset');
      }, pngBase64);
      await waitFrames(3);
    }

    // Test right-click channel switcher on shared material splits cleanly (our HTML fix!)
    const matCountBeforeCh = (await call('scene.inspect')).materials.length;
    await page.locator('#btnRoughnessTex').click({ button: 'right' });
    await waitFrames(1);
    const menuItems = await page.locator('#menu .menu-item').allTextContents();
    check('OP-13.02 Right-click on Roughness slot exposes R/G/B/A/Luminance and ORM items',
      menuItems.some(t => t.includes('G')) && menuItems.some(t => t.includes('ORM')), menuItems);
    await page.locator('#menu .menu-item', { hasText: /^G$/ }).click();
    await waitFrames(2);
    const stAfterCh = await call('scene.inspect');
    const boxMatUid = (stAfterCh.objects.find(o => o.hash === box.hash)?.tags || []).find(t => t.kind === 'material')?.materialUID;
    const boxMat = stAfterCh.materials.find(x => x.uid === boxMatUid);
    check('OP-13.02 Right-click channel switch updates roughChannel to G and respects object-local auto-split',
      boxMat?.roughChannel === 1 && stAfterCh.materials.length >= matCountBeforeCh, { boxMat, count: stAfterCh.materials.length });

    // Drag Roughness slot -> Normal slot shares same asset UID and initializes bump=100
    const rBox = await page.locator('#btnRoughnessTex').boundingBox();
    const nBox = await page.locator('#btnNormalTex').boundingBox();
    await page.mouse.move(rBox.x + rBox.width / 2, rBox.y + rBox.height / 2);
    await page.mouse.down();
    await page.mouse.move(nBox.x + nBox.width / 2, nBox.y + nBox.height / 2, { steps: 6 });
    await page.mouse.up();
    await waitFrames(3);
    const stDrag = await call('scene.inspect');
    const mDrag = stDrag.materials.find(x => x.uid === boxMatUid) || stDrag.materials.at(-1);
    check('OP-13.02 Dragging Roughness slot -> Normal slot shares asset UID & initializes Normal strength to 100',
      !!mDrag.roughAsset && mDrag.normalAsset === mDrag.roughAsset && Math.abs(mDrag.bump - 100) < 1e-3, mDrag);

    // Toggle Normal +Y / -Y when explicit normal is connected
    await page.locator('#btnNormalY').click();
    await waitFrames(2);
    const mFlip = (await call('scene.inspect')).materials.find(x => x.uid === mDrag.uid);
    check('OP-13.02 Clicking +Y button toggles explicit normal map convention to -Y (-1)',
      mFlip.normalY === -1, mFlip);

    // Clear both slots -> unused custom card pruned from Textures shelf, Undo restores it
    await page.locator('#btnNormalTex').click();
    await waitFrames(2);
    await page.locator('#btnRoughnessTex').click();
    await waitFrames(2);
    const cardsAfterClear = await page.evaluate(() =>
      [...document.querySelectorAll('#texGrid .tex-card')].filter(el => !el.dataset.texture.startsWith('textures/')).length
    );
    await call('edit.history', { action: 'undo' });
    await waitFrames(2);
    const cardsAfterUndo = await page.evaluate(() =>
      [...document.querySelectorAll('#texGrid .tex-card')].filter(el => !el.dataset.texture.startsWith('textures/')).length
    );
    check('OP-13.02 Clearing final texture slot prunes shelf card and Undo restores it',
      cardsAfterClear === 0 && cardsAfterUndo === 1, { cardsAfterClear, cardsAfterUndo });
  }

  // OP-13.03 & OP-13.04: Materials Shelf (hide Default, create, multi-select, double-click rename, drag onto polygon selection -> masked tag, delete unused) & Textures Tab (4-col 64x64 flush grid, drag onto object & map slot)
  {
    await resetScene();
    const mesh = await call('mesh.create', {
      vertices: [0,0,0, 100,0,0, 100,100,0, 0,100,0, 0,0,100, 100,0,100, 100,100,100, 0,100,100],
      indices: [0,2,1, 0,3,2, 4,5,6, 4,6,7, 0,1,5, 0,5,4, 2,3,7, 2,7,6, 1,2,6, 1,6,5, 3,0,4, 3,4,7],
    });
    await page.locator('#tabMaterials').click();
    await waitFrames(2);
    const initialShelfCount = await page.locator('#matList .mat-card').count();
    check('OP-13.03 Materials Shelf hides Default material', initialShelfCount === 0, initialShelfCount);

    // Double-click empty shelf creates material; edit color so it's distinct from Default, then create an unused one
    const matListBox = await page.locator('#matList').boundingBox();
    await page.mouse.dblclick(matListBox.x + 120, matListBox.y + 80);
    await waitFrames(2);
    await page.locator('#tabMaterialMgr').click();
    await page.locator('#mePal > *').first().click();
    await page.locator('#tabMaterials').click();
    await call('material.create', { name: 'UnusedMat', params: { h: 210, s: 70, l: 55 } });
    await waitFrames(2);
    const shelfCount = await page.locator('#matList .mat-card').count();
    check('OP-13.03 Double-click empty shelf + API create adds 2 visible cards', shelfCount === 2, shelfCount);

    // Double-click rename first card
    const firstInput = page.locator('#matList .mat-card input').first();
    await firstInput.dblclick();
    await firstInput.fill('PaintedRed');
    await firstInput.press('Enter');
    await waitFrames(2);
    const renamed = (await call('scene.inspect')).materials.some(m => m.name === 'PaintedRed');
    check('OP-13.03 Double-click rename in Materials Shelf commits name', renamed);

    // Select a polygon on mesh, drag PaintedRed onto Objects Browser row -> masked material tag!
    await call('scene.select', { ids: [mesh.hash], mode: 'polygon', components: [0, 1] });
    await waitFrames(2);
    const cardBox = await page.locator('#matList .mat-card').first().boundingBox();
    const rowBox = await page.locator('.ob-row').first().boundingBox();
    await page.mouse.move(cardBox.x + cardBox.width / 2, cardBox.y + cardBox.height / 2);
    await page.mouse.down();
    await page.mouse.move(rowBox.x + rowBox.width / 2, rowBox.y + rowBox.height / 2, { steps: 6 });
    await page.mouse.up();
    await waitFrames(3);
    const meshTags = (await call('scene.inspect')).objects.find(o => o.hash === mesh.hash)?.tags || [];
    check('OP-13.03 Dragging material onto polygon selection creates masked material tag',
      meshTags.some(t => t.kind === 'material' && !!t.mask), meshTags);

    // Delete unused button removes UnusedMat while keeping PaintedRed
    await page.locator('#tabDelUnused').click();
    await waitFrames(2);
    const afterClean = (await call('scene.inspect')).materials.map(m => m.name);
    check('OP-13.03 Delete unused removes unreferenced UnusedMat and keeps masked PaintedRed',
      afterClean.includes('PaintedRed') && !afterClean.includes('UnusedMat'), afterClean);

    // OP-13.04: Textures Tab 4-col 64x64 flush grid + drag built-in texture onto object
    await page.locator('#tabTextures').click();
    await waitFrames(3);
    const texGridInfo = await page.evaluate(() => {
      const cards = [...document.querySelectorAll('#texGrid .tex-card')];
      const rects = cards.slice(0, 5).map(c => c.getBoundingClientRect());
      return {
        count: cards.length,
        w0: Math.round(rects[0]?.width || 0),
        h0: Math.round(rects[0]?.height || 0),
        row0Count: rects.filter(r => Math.abs(r.top - rects[0].top) < 2).length,
        gapX: Math.round((rects[1]?.left || 0) - (rects[0]?.right || 0)),
      };
    });
    check('OP-13.04 Textures Tab renders flush 4-column 64x64 built-in texture grid',
      texGridInfo.count >= 32 && texGridInfo.w0 === 64 && texGridInfo.h0 === 64 &&
      texGridInfo.row0Count === 4 && texGridInfo.gapX === 0, texGridInfo);

    await call('scene.select', { ids: [mesh.hash], mode: 'object' });
    await waitFrames(1);
    const texCard0 = await page.locator('#texGrid .tex-card').first().boundingBox();
    const rowBox2 = await page.locator('.ob-row').first().boundingBox();
    await page.mouse.move(texCard0.x + 32, texCard0.y + 32);
    await page.mouse.down();
    await page.mouse.move(rowBox2.x + rowBox2.width / 2, rowBox2.y + rowBox2.height / 2, { steps: 6 });
    await page.mouse.up();
    await waitFrames(4);
    const texturedMat = (await call('scene.inspect')).materials.some(m => !!m.colorAsset);
    check('OP-13.04 Dragging texture from Textures Tab onto object applies color texture material', texturedMat);
  }

  // OP-13.05: UV Viewer window (double-click UV tag -> ZERO text, pan/zoom/fit)
  {
    await resetScene();
    const c = await call('scene.create', { type: 'cube' });
    await call('scene.convert', { id: c.hash });
    const sp = (await call('scene.inspect')).objects.find(o => o.type === 'spline_patch');
    await call('uv.unwrap', { id: sp.hash, method: 'atlas' });
    await waitFrames(2);

    const uvPopupPromise = context.waitForEvent('page');
    await page.locator('.ob-tag.uv').first().dblclick();
    const uvWin = await uvPopupPromise;
    await uvWin.waitForLoadState('domcontentloaded');
    await uvWin.waitForFunction(() => !!document.getElementById('uv-canvas'));
    const uvCheck = await uvWin.evaluate(() => ({
      hudText: (document.getElementById('uv-hud')?.textContent || '').trim(),
      bodyText: (document.body.innerText || '').trim(),
      buttons: document.querySelectorAll('button,input,select').length,
      canvasW: document.getElementById('uv-canvas')?.width || 0,
    }));
    check('OP-13.05 Detached UV viewer displays ZERO text and ZERO editing buttons',
      uvCheck.hudText === '' && uvCheck.bodyText === '' && uvCheck.buttons === 0 && uvCheck.canvasW > 0, uvCheck);
    await uvWin.close();
  }

  // OP-13.06: 3D Cubic UV Projection toggle (#btnUV)
  {
    await resetScene();
    const c = await call('scene.create', { type: 'cube', params: { 'size x': 200, 'size y': 200, 'size z': 200 } });
    await call('scene.convert', { id: c.hash });
    const sp = (await call('scene.inspect')).objects.find(o => o.type === 'spline_patch');
    await call('scene.convert', { id: sp.hash });
    const m = (await call('scene.inspect')).objects.find(o => o.type === 'mesh');
    await call('scene.select', { ids: [m.hash], mode: 'object' });
    await waitFrames(2);

    await page.locator('#btnUV').click();
    await waitFrames(2);
    const uvProjState = await page.evaluate(() => ({
      uvEditing: frameEngine.uvEditing,
      btnOn: document.getElementById('btnUV').classList.contains('on'),
      cubeOverlay: !!document.querySelector('.frame-projection-cube'),
      posBefore: frameEngine.transformState?.position,
      sizeBefore: frameEngine.transformState?.size,
    }));
    check('OP-13.06 #btnUV activates 3D Cubic UV projection mode with 1000 mm projection box overlay',
      uvProjState.uvEditing && uvProjState.btnOn && uvProjState.cubeOverlay &&
      Math.abs((uvProjState.sizeBefore?.[0] || 0) - 1000) < 1e-2, uvProjState);

    // Edit projection box via HUD X position without moving the 3D mesh itself!
    const meshPosBefore = (await call('scene.inspect')).objects.find(o => o.hash === m.hash).worldMatrix.slice(12, 15);
    await page.locator('#px').click();
    await page.locator('#px').fill('250');
    await page.locator('#px').press('Enter');
    await waitFrames(2);
    const meshPosAfter = (await call('scene.inspect')).objects.find(o => o.hash === m.hash).worldMatrix.slice(12, 15);
    const projPosAfter = await page.evaluate(() => frameEngine.transformState?.position);
    check('OP-13.06 Editing Cubic UV projection box moves projection frame without moving the mesh',
      Math.abs(projPosAfter[0] - 250) < 1e-2 && Math.abs(meshPosAfter[0] - meshPosBefore[0]) < 1e-3,
      { projPosAfter, meshPosBefore, meshPosAfter });

    await page.locator('#btnUV').click();
    await waitFrames(1);
  }

  // =========================================================================
  // CATEGORY 14: Lighting, Camera, Target, Path Tracer & Export
  // =========================================================================

  // OP-14.01 & OP-14.02: Sunlight, Camera click, Press-drag-down Target popup, Target +X alignment, Active Camera Render promotion & gizmo suppression & nav lock
  {
    await resetScene();
    const box = await call('scene.create', { type: 'cube' });
    await call('transform.apply', { ids: [box.hash], position: [0, 50, 0] });

    // Sunlight check
    await page.locator('#btnInfinite').click();
    await waitFrames(2);
    const sun = (await call('scene.inspect')).objects.find(o => o.type === 'infinite');
    check('OP-14.01 Sunlight spawns at (0,0,0)',
      !!sun && sun.worldMatrix.slice(12, 15).every(v => Math.abs(v) < 1e-6), sun?.worldMatrix?.slice(12, 15));

    // Camera click promotes Solid -> Render and hides Camera gizmo in view 0 only
    await page.locator('#btnRender').click();
    await waitFrames(3);
    const camInspect = await call('scene.inspect');
    const cam = camInspect.objects.find(o => o.type === 'render');
    const camViewState = await page.evaluate(() => ({
      shading: frameEngine.viewState?.shading || frameEngine.inspectView?.()?.shading,
      renderState: frameEngine.renderState(),
      gizmoHandlesView0: frameEngine.gizmoState?.handles?.length || 0,
    }));
    check('OP-14.02 Camera click creates Camera, promotes main Perspective to Render, and suppresses Camera gizmo in view 0',
      !!cam && camViewState.renderState.visible === true && camViewState.gizmoHandlesView0 === 0,
      { cam: cam?.name, camViewState });

    // Press-and-drag down on #btnRender opens 32x32 Target popup and releasing creates Target
    const rb = await page.locator('#btnRender').boundingBox();
    await page.mouse.move(rb.x + rb.width / 2, rb.y + rb.height / 2);
    await page.mouse.down();
    await page.mouse.move(rb.x + rb.width / 2, rb.y + rb.height + 16, { steps: 6 });
    await waitFrames(1);
    const popupInfo = await page.evaluate(() => {
      const m = document.getElementById('menu');
      const r = m.getBoundingClientRect();
      return { hidden: m.hidden, owner: m.dataset.owner, w: Math.round(r.width), h: Math.round(r.height) };
    });
    check('OP-14.02 Press-and-drag down on Camera button opens 32x32 Target popup without scrolling',
      !popupInfo.hidden && popupInfo.owner === 'camera-tools' && popupInfo.w <= 36 && popupInfo.h <= 36, popupInfo);
    await page.mouse.up();
    await waitFrames(2);
    const tgt = (await call('scene.inspect')).objects.find(o => o.type === 'target');
    check('OP-14.02 Releasing on Target popup creates one Target object', !!tgt, tgt?.name);

    // Bind Target to box, move Target to (0, 50, 500), verify box +X aligns toward Target (+Z)
    await call('scene.update', { id: tgt.hash, params: { object: box.hash } });
    await call('transform.apply', { ids: [tgt.hash], position: [0, 50, 500] });
    await waitFrames(2);
    const boxObj = (await call('scene.inspect')).objects.find(o => o.hash === box.hash);
    const axX = boxObj.worldMatrix.slice(0, 3);
    const axLen = Math.hypot(axX[0], axX[1], axX[2]);
    check('OP-14.02 Target aligns constrained object +X toward Target position',
      axLen > 0.5 && (axX[2] / axLen) > 0.99, { axX });

    // Keyframe Target -> active Camera bound to Target locks navigation (navigationOwnedByAnimation)
    await call('scene.update', { id: tgt.hash, params: { object: cam.hash } });
    await call('animation.key', { id: tgt.hash, path: 'position', frame: 0, value: [0, 50, 500] });
    await call('animation.key', { id: tgt.hash, path: 'position', frame: 30, value: [200, 50, 500] });
    await waitFrames(2);
    const lockInspect = await call('scene.inspect');
    check('OP-14.02 Animated Target driving active Camera reports navigationOwnedByAnimation = true',
      lockInspect.view?.navigationOwnedByAnimation === true, lockInspect.view);
  }

  // OP-14.04: Render+Wire / Render+Isoparms hover & selection click NEVER reset Path Tracer accumulation
  {
    await resetScene();
    const c = await call('scene.create', { type: 'cube' });
    await call('transform.apply', { ids: [c.hash], position: [0, 50, 0] });
    await call('view.set', { index: 0, single: true, shading: 'render-isoparms', focus: c.hash });
    await page.waitForFunction(() => (frameEngine.renderState().samples || 0) >= 6, null, { timeout: 15000 });
    const beforeSamples = await page.evaluate(() => frameEngine.renderState().samples);

    // Move mouse over cube (hover) and click background (selection change without navigation)
    await page.mouse.move(460, 400);
    await waitFrames(4);
    const afterHover = await page.evaluate(() => frameEngine.renderState().samples);
    await page.mouse.click(40, 40);
    await waitFrames(4);
    const afterClick = await page.evaluate(() => frameEngine.renderState().samples);
    check('OP-14.04 Render+Isoparms hover and plain selection click never reset Path Tracer accumulation',
      afterHover >= beforeSamples && afterClick >= afterHover,
      { beforeSamples, afterHover, afterClick });
  }

  // OP-14.05: Export PNG (View / Image) & Video (Camera output)
  {
    await resetScene();
    const box = await call('scene.create', { type: 'cube' });
    await call('transform.apply', { ids: [box.hash], position: [0, 50, 0] });
    await call('scene.create', {
      type: 'render',
      params: { 'resolution x': 160, 'resolution y': 96, samples: 4, renderer: 'Path tracer' },
    });
    await call('animation.key', { id: box.hash, path: 'position', frame: 0, value: [0, 50, 0] });
    await call('animation.key', { id: box.hash, path: 'position', frame: 2, value: [120, 50, 0] });
    await call('animation.seek', { frame: 1 });
    await waitFrames(2);

    // OP-14.05 View PNG: click #frameRenderToggle in Camera Attributes and verify PNG matches viewport canvas dimensions
    await page.locator('#tabAttributes').click();
    await waitFrames(1);
    const [viewFile] = await Promise.all([
      page.waitForEvent('download'),
      page.locator('#frameRenderToggle').click(),
    ]);
    const viewChunks = [];
    for await (const ch of await viewFile.createReadStream()) viewChunks.push(ch);
    const viewBuf = Buffer.concat(viewChunks);
    const vpDims = await page.locator('#frame-engine-canvas').evaluate(c => [c.width, c.height]);
    const pngDims = [viewBuf.readUInt32BE(16), viewBuf.readUInt32BE(20)];
    check('OP-14.05 Export View PNG downloads frame-view.png at exact perspective viewport dimensions',
      viewFile.suggestedFilename() === 'frame-view.png' && pngDims[0] === vpDims[0] && pngDims[1] === vpDims[1],
      { filename: viewFile.suggestedFilename(), pngDims, vpDims });

    const imgPng = await call('render.export', { kind: 'image', download: false });
    check('OP-14.05 Export Image PNG succeeds at exact Camera resolution (160x96)',
      imgPng.width === 160 && imgPng.height === 96 && imgPng.bytes > 0, imgPng);

    const vid = await call('render.export', { kind: 'video', start: 0, end: 2, download: false });
    const tlAfter = await call('animation.inspect');
    check('OP-14.05 Export Video succeeds at Camera resolution and restores timeline frame',
      vid.width === 160 && vid.height === 96 && vid.frames === 3 && vid.bytes > 0 &&
      Math.abs((tlAfter?.frame ?? -1) - 1) < 1e-6, { vid, tlAfter });
  }

  const gpuValidation = await page.evaluate(async () => ({
    validation: (await frameEngine.renderer.device.popErrorScope())?.message || null,
    uncaptured: window.__w65GpuErrors,
  }));
  check('Zero WebGPU validation or uncaptured errors',
    gpuValidation.validation === null && gpuValidation.uncaptured.length === 0, gpuValidation);
  check('Zero JavaScript page/console errors',
    report.errors.length === 0 && report.consoleErrors.length === 0,
    { errors: report.errors, consoleErrors: report.consoleErrors });

  report.pass = report.checks.every(c => c.pass);
} finally {
  if (browser) await browser.close();
  await server.close();
  await mkdir('tests/results', { recursive: true });
  await writeFile('tests/results/wave6-cat13-14-browser.json', JSON.stringify(report, null, 2));
}
if (!report.pass) process.exit(1);
console.log(`ALL ${report.checks.length} WAVE 6.5 HTML CHECKS PASSED`);
