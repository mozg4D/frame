import assert from 'node:assert/strict';
import {isMainModule, runBrowserSuite} from './test-policy.mjs';

// One public authoring fixture. Reopen its bytes for repeated gestures so that
// occurrence tints, the camera anchor and every draw ID have the same inputs.
export async function navigationFixture({count = 132, dense = false} = {}) {
  const call = (name, args = {}) => frameAI.call(name, args);
  await call('scene.new');
  async function box(x, y, z, subdivision, auto = true) {
    const cube = await call('scene.create', {type: 'cube', params: {'size x': x, 'size y': y, 'size z': z}});
    const {hash} = await call('scene.convert', {id: cube.hash});
    await call('scene.update', {id: hash, params: {mode: 'organic', subdivision, 'auto lod': auto}});
    return hash;
  }
  const src = await box(100, 100, 100, 8);
  if (dense) {
    const mat = await call('material.create', {name: 'Panel', params: {h: 160, s: 50, l: 40}});
    await call('material.assign', {id: src, material: mat.uid});
    const base = await box(18, 24, 12, 2, false);
    await call('material.assign', {id: base, material: mat.uid});
    const fixed = await call('scene.create', {type: 'cloner', inputs: [base], params: {
      type: 'matrix', 'count x': 24, 'count y': 24, 'count z': 1, 'spacing x': 4, 'spacing y': 4, 'spacing z': 0
    }});
    await call('scene.create', {type: 'instance', params: {object: fixed.hash}});
  }
  const copies = await call('scene.create', {type: 'cloner', inputs: [src], params: {type: 'radial', count}});
  const {hash: nested} = await call('scene.create', {type: 'instance', params: {object: copies.hash}});
  await call('scene.select', {ids: [nested], mode: 'object'});
  await call('view.set', {index: 0, single: true, shading: 'solid-isoparms', focus: src});
  const {base64} = await call('scene.export', {includeData: true});
  return {src, nested, count, dense, base64};
}

async function raster(colorOnly = false) {
  const r = frameEngine.renderer, {device, width, height} = r;
  const bytesPerRow = Math.ceil(width / 64) * 256, size = bytesPerRow * height;
  const targets = colorOnly ? [r.cachedColor] : [r.cachedColor, r.triangleIds];
  const read = device.createBuffer({size: size * targets.length, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ});
  try {
    const encoder = device.createCommandEncoder();
    for (const [i, texture] of targets.entries())
      encoder.copyTextureToBuffer({texture}, {buffer: read, bytesPerRow, offset: i * size}, [width, height]);
    device.queue.submit([encoder.finish()]);
    await read.mapAsync(GPUMapMode.READ);
    const bytes = read.getMappedRange();
    const digest = async offset => [...new Uint8Array(await crypto.subtle.digest('SHA-256',
      new Uint8Array(bytes, offset, size)))].map(n => n.toString(16).padStart(2, '0')).join('');
    if (colorOnly) return digest(0);
    const words = new Uint32Array(bytes, size), color = await digest(0), ids = await digest(size);
    let hits = 0, invalid = 0, sample = null, best = Infinity;
    const total = frameEngine.scene.triangleCount;
    for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) {
      const value = words[y * (bytesPerRow / 4) + x];
      if (!value) continue;
      hits++;
      if (value > total) invalid++;
      const dist = (x - width / 2) ** 2 + (y - height / 2) ** 2;
      if (dist < best) {
        sample = {x: x + 0.5, y: y + 0.5, id: value};
        best = dist;
      }
    }
    read.unmap();
    return {color, ids, hits, invalid, width, height, total, sample};
  } finally { read.destroy(); }
}

async function navigationHost(page) {
  const checks = [], timings = [];
  function check(name, pass, detail) {
    assert.ok(pass, name + ' ' + JSON.stringify(detail));
    checks.push({name, pass: true, detail});
  }
  const call = (name, args = {}) => page.evaluate(([name,args]) => frameAI.call(name, args), [name,args]);
  const adapter = await page.evaluate(() => {
    const {vendor, architecture, isFallbackAdapter, description} = frameEngine.renderer.device.adapterInfo;
    return {vendor, architecture, isFallbackAdapter, description, dpr: devicePixelRatio};
  });
  check('Hardware WebGPU at DPR 1', adapter.dpr === 1 && adapter.isFallbackAdapter === false &&
    !/swiftshader|llvmpipe|software/i.test(JSON.stringify(adapter)), adapter);
  return {checks, timings, check, call};
}

async function navigationInput(page) {
  const {checks, timings, check, call} = await navigationHost(page);
  const fixture = await page.evaluate(navigationFixture, {dense: true});
  const {src, nested} = fixture;
  const load = async () => {
    await call('scene.open', {name: 'Navigation.hash', base64: fixture.base64});
    await call('scene.select', {ids: [nested], mode: 'object'});
    return (await call('view.set', {index: 0, single: true, shading: 'solid-isoparms', focus: src})).camera;
  };
  const near = await load(), far = near.slice();
  for (let i = 8; i < 11; i++) far[i] *= 100;
  const canvas = await page.locator('#frame-engine-canvas').boundingBox();
  const x = Math.round(canvas.x + canvas.width * .67), y = Math.round(canvas.y + canvas.height * .35);
  const set = camera => call('view.set', {index: 0, camera});
  async function settle(coarse) {
    await page.waitForFunction(({src,coarse}) => {
      const scene = frameEngine.scene;
      const patch = scene.meshes.find(m => m.hashId === src && !m.replicaMatrix)?.fastPatch;
      return patch && (patch.activeLod < patch.fullLod) === coarse &&
        !scene.lodFrameTimer && !scene.checkPatchLod && !(scene.lodMotionUntil > performance.now());
    }, {src,coarse}, {timeout: 3000});
    await page.evaluate(() => frameEngine.renderer.device.queue.onSubmittedWorkDone());
  }
  async function picture(coarse) {
    await settle(coarse);
    const result = await page.evaluate(raster);
    check('Classified surface covers valid IDs', result.hits > 0 && !result.invalid, result);
    const {point} = await call('view.pick', {x: canvas.x + result.sample.x, y: canvas.y + result.sample.y});
    check('Pick at a covered sample returns a world position', point?.length === 3 && point.every(Number.isFinite), point);
    return {...result, point};
  }
  const geometry = async () => {
    const {positionsSHA256,indicesSHA256,finite,indicesValid} = await call('diagnostics.mesh', {id: src, geometry: true});
    assert.ok(positionsSHA256 && indicesSHA256 && finite && indicesValid);
    return {positionsSHA256,indicesSHA256};
  };
  const exact = await geometry();
  await set(far);
  const distant = await picture(true);
  await set(near);
  const close = await picture(false);
  check('Near view restores more triangles than the distant view', close.total > distant.total, [close.total,distant.total]);

  // Drive the same visible ray beyond the floating origin radius and back.
  // Frame timing can change the number of coalesced packets in either direction.
  await page.mouse.move(Math.round(canvas.x + close.sample.x), Math.round(canvas.y + close.sample.y));
  const center = () => page.evaluate(() => [...frameEngine.scene.center]);
  const startCenter = await center();
  for (let i = 0; i < 18; i++) await page.mouse.wheel(0, 260);
  await page.waitForFunction(p => Math.hypot(...frameEngine.scene.center.map((v,i) => v-p[i])) > 128000,
    startCenter, {timeout: 2000});
  for (let i = 0; i < 18; i++) await page.mouse.wheel(0, -260);
  await settle(false);
  const back = (await call('view.set', {index: 0})).camera;
  const drift = Math.hypot(...back.slice(8,11).map((v,i) => v - near[8+i]));
  check('Trusted surface wheel reversal retains scale and eye after rebasing',
    Math.abs(back[2] / near[2] - 1) < 1e-10 && drift < .05, {driftMm: drift});
  // A reversed wheel can finish in a different sector. Check the world hit
  // there, then compare the full raster and IDs in the original sector.
  await set(near);
  const hit = await call('view.pick', {x: canvas.x + close.sample.x, y: canvas.y + close.sample.y});
  const offset = Math.hypot(...hit.point.map((v,i) => v - close.point[i]));
  check('Ray hit stays within the floating origin precision budget', offset < .015, offset);
  // Simulate the opposite worker completion order just before the first
  // topology publication. Keep occurrence slots and GPU resources intact.
  const order = await page.evaluate(async base64 => {
    const flush = FrameSpline.flush;
    let staged;
    FrameSpline.flush = async function(...args) {
      const result = await flush.apply(this, args);
      if (!frameEngine.restoringSplines || staged) return result;
      const scene = frameEngine.scene, slots = new Map();
      for (const m of scene.meshes) if (!m.replicaMatrix) slots.set(m.hashId, m);
      const expected = scene.records.get(FrameHash.K.all).value.filter(h => slots.has(h));
      let end = expected.length;
      for (let i = 0; i < scene.meshes.length; ++i)
        if (!scene.meshes[i].replicaMatrix) scene.meshes[i] = slots.get(expected[--end]);
      staged = expected;
      return result;
    };
    try { await frameAI.call('scene.open', {name: 'Navigation.hash', base64}); }
    finally { FrameSpline.flush = flush; }
    return {expected: staged, actual: frameEngine.scene.meshes.filter(m => !m.replicaMatrix).map(m => m.hashId)};
  }, fixture.base64);
  check('HASH first frame follows document order after reversed surface completion',
    order.expected?.length > 1 && order.actual.join() === order.expected.join(), order);
  await call('scene.select', {ids: [nested], mode: 'object'});
  assert.deepEqual((await call('view.set', {index: 0, single: true, shading: 'solid-isoparms', focus: src})).camera, near);
  await set(near);
  assert.deepEqual(await picture(false), close, 'Original sector pixels, IDs and world hit after wheel and reopen');

  const watch = () => page.evaluate(() => {
    const view = document.querySelector('#frame-engine-canvas'), r = frameEngine.renderer;
    const events = [], frames = [], changes = [];
    const start = performance.now(), before = frameEngine.scene.topologyRevision;
    const atlas = r.navigationAtlas;
    const listen = e => {
      if (e.type === 'frame-engine-transform') changes.push(e.type);
      else if (e.isTrusted) events.push({ms: performance.now() - start, type: e.type});
    };
    const types = ['pointermove', 'wheel', 'frame-engine-transform'];
    for (const type of types) window.addEventListener(type, listen, true);
    const observer = new MutationObserver(() => {
      const {geometry,heldPointers} = JSON.parse(view.dataset.gpuPasses);
      if (geometry) frames.push({ms: performance.now() - start, heldPointers, revision: frameEngine.scene.topologyRevision});
    });
    observer.observe(view, {attributeFilter: ['data-hover']});
    window.endNavigationWatch = () => {
      for (const type of types) window.removeEventListener(type, listen, true);
      observer.disconnect();
      delete window.endNavigationWatch;
      return {events, frames, changes, before, after: frameEngine.scene.topologyRevision,
        packed: atlas?.packed.size, sameHeap: !!atlas && atlas.heap === r.navigationAtlas?.heap};
    };
  });
  const finish = () => page.evaluate(() => window.endNavigationWatch());
  const mouse = page.mouse;
  await mouse.move(x, y);
  await watch();
  await mouse.down({button: 'left'});
  let held;
  try {
    await mouse.move(x + 84, y + 32, {steps: 12});
    await settle(false);
    const count = () => page.evaluate(() => frameEngine.renderer.geometryFrames);
    const frames = await count();
    await page.waitForTimeout(360);
    check('Held orbit with a settled tier produces no geometry work', await count() === frames, frames);
    await mouse.move(x + 58, y + 16, {steps: 4});
    await page.waitForFunction(n => frameEngine.renderer.geometryFrames > n, frames, {timeout: 1000});
  } finally {
    await mouse.up({button: 'left'});
    held = await finish();
  }
  check('Trusted resumed orbit makes frames without edits', held.events.length >= 2 &&
    held.frames.some(f => f.heldPointers === 1) && !held.changes.length, held);
  await set(near);
  await mouse.move(x, y);
  await settle(false);
  await watch();
  let zoom;
  const start = performance.now();
  try {
    for (let i = 0; i < 16; i++) await mouse.wheel(0, 260);
    await settle(true);
  } finally { zoom = await finish(); }
  const ms = performance.now() - start;
  timings.push({name: 'Wheel and automatic assembly detail', ms, budgetMs: 2000});
  check('Real wheel input settles without another draw or transform', ms < 2000 &&
    zoom.events.some(e => e.type === 'wheel') && zoom.frames.length && !zoom.changes.length &&
    zoom.after > zoom.before, zoom);
  check('Cached smaller tiers retain the dense geometry allocation', zoom.packed >= 512 && zoom.sameHeap, zoom);

  await set(near);
  assert.deepEqual(await picture(false), close, 'Restored full pixels, IDs and cursor hit');
  await set(far);
  assert.deepEqual(await picture(true), distant, 'Restored distant pixels, IDs and cursor hit');
  assert.deepEqual(await geometry(), exact, 'Geometry reads pin canonical detail after a distant frame');
  await set(near);
  await settle(false);
  const exported = async () => page.evaluate(async () => {
    const {base64} = await frameAI.call('scene.export', {format: 'stl', includeData: true});
    const bytes = Uint8Array.from(atob(base64), c => c.charCodeAt(0));
    const count = new DataView(bytes.buffer).getUint32(80, true);
    return {count, size: bytes.length, digest: Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', bytes)))};
  });
  const full = await exported();
  check('STL has visible geometry', full.count > 0 && full.size === 84 + 50 * full.count, full.count);
  await set(far);
  await settle(true);
  assert.deepEqual(await exported(), full, 'Export is independent of the displayed tier');
  const reopened = await load();
  assert.deepEqual(reopened, near, 'Reopened focus');
  await set(near);
  assert.deepEqual(await picture(false), close, 'Reopened scene has fresh bindings and the same full raster');
  checks.push({name: 'Exact reads, exports, hits and reopen', pass: true});

  const mid = near.slice();
  for (let i = 8; i < 11; i++) mid[i] *= 35;
  await set(mid);
  const middle = await picture(true);
  const level = await page.evaluate(id => frameEngine.scene.meshes.find(
    m => m.hashId === id && !m.replicaMatrix).fastPatch.activeLod, src);
  check('Intermediate camera selects tier 3 between full and distant geometry',
    level === 3 && middle.total > distant.total && middle.total < close.total,
    {level, triangles: middle.total});
  await set(near);
  assert.deepEqual(await picture(false), close, 'Revisiting full detail after a third tier restores every sample');

  // Use a full-detail orthographic view beside the distant perspective view.
  await set(far);
  await settle(true);
  await call('view.set', {index: 1, single: false, focus: src});
  const quad = await call('view.set', {index: 0});
  await settle(false);
  const single = await call('view.set', {index: 0, single: true, camera: far});
  await settle(true);
  check('Finest visible view wins until returning to single perspective',
    !quad.single && single.single && quad.camera.slice(0, 12).every((v, i) => v === far[i]), {quad, single});
  await call('scene.select', {ids: [src], mode: 'polygon'});
  await set(far);
  await settle(false);
  const red = await call('material.create', {name: 'Mask', params: {h: 5, s: 90, l: 50}});
  await call('material.assign', {id: src, material: red.uid, faces: [0]});
  await call('scene.select', {ids: [nested], mode: 'object'});
  await set(near);
  await set(far);
  await settle(false);
  const mask = await call('diagnostics.appearance', {id: src, faces: [0]});
  check('Masked full-detail face remains attached after camera switches',
    mask.materials.findLast(m => m.samples[0].selected)?.material === red.uid, mask);
  assert.deepEqual(await geometry(), exact, 'A face mask does not edit the surface');
  const away = near.slice();
  away[8] += 500000.25;
  const origin = () => page.evaluate(() => [...frameEngine.scene.center]);
  for (const camera of [away, near, away, near]) {
    await set(camera);
    await settle(false);
    assert.deepEqual(await origin(), camera.slice(8, 11), 'Rebase uses the authored eye exactly');
  }
  checks.push({name: 'Exact authored perspective on repeated origin changes', pass: true});
  return {checks, timings};
}

async function nestedNavigation(page) {
  const {checks, timings, check, call} = await navigationHost(page);
  const {nested} = await page.evaluate(navigationFixture, {count: 32});
  await call('transform.apply', {ids: [nested], position: [280, 0, 0]});
  await call('view.set', {index: 0, single: true, shading: 'solid-isoparms', focus: nested});
  async function picture(ids) {
    if (ids) await call('scene.select', {ids, mode: 'object'});
    await call('diagnostics.frame', {frames: 3});
    const result = await page.evaluate(raster);
    assert.ok(result.hits && !result.invalid);
    return result;
  }
  const selected = await picture([nested]);
  const packed = await page.evaluate(() => {
    const r = frameEngine.renderer, plan = r.orderedReplicas;
    const lines = JSON.parse(document.querySelector('#frame-engine-canvas').dataset.surfaceLines);
    return {meshes: frameEngine.scene.meshes.length, starts: plan?.runs.filter(v => v.source).map(v => v.start),
      draws: r.replicaDraws?.get(0), lines};
  });
  check('Two 32-copy runs share their position and line buffers across both Instance levels',
    packed.meshes >= 64 && packed.meshes < 256 && packed.starts?.join() === '0,32' &&
    packed.draws?.packed === 64 && packed.lines.instances > packed.lines.draws, packed);
  const normal = await picture([]);
  check('Selection changes the classified line color and preserves visible face IDs',
    normal.color !== selected.color && normal.ids === selected.ids, {normal, selected});
  assert.deepEqual(await picture([nested]), selected);
  await call('scene.update', {id: nested, visible: false});
  const hidden = await picture();
  check('Hiding the second run retires its visible IDs', hidden.ids !== selected.ids, {hidden});
  for (const [action, reference] of [['undo', selected], ['redo', hidden], ['undo', selected]]) {
    await call('edit.history', {action});
    assert.deepEqual(await picture(), reference);
  }
  checks.push({name:'Undo and Redo restore every line pixel and face ID across the visibility change', pass:true});
  const {base64} = await call('scene.export', {includeData: true});
  await call('scene.open', {name:'Nested.hash', base64});
  const reopened = await picture([nested]);
  check('The nested selection keeps its pixels after HASH reopen',
    reopened.color === selected.color && reopened.hits === selected.hits, {reopened});
  return {checks, timings};
}

async function wireNavigation(page) {
  const {checks, timings, check, call} = await navigationHost(page);
  const {src, nested} = await page.evaluate(navigationFixture, {count: 32});
  const small = {vertices: [-76,-20,70, 43,51,69, 46,-63,63], indices: [0,1,2]};
  const {hash} = await call('mesh.create', {...small, storage: 'texture'});
  // Fan rows with 63/64/65 and 4095/4096/4097 edges exercise both
  // cutoffs, including the last ordinary tile before the wide instance range.
  for (const n of [30,31,32,2046,2047,2048]) {
    const vertices = [0,0,80], indices = [];
    for (let i = 0; i <= n; i++) {
      const angle = (i / n - .5) * Math.PI + n;
      vertices.push(145 * Math.cos(angle), 145 * Math.sin(angle), 80);
      if (i) indices.push(0,i,i+1);
    }
    if (n === 30 || n === 2046) {
      vertices.push(-70,10,80, 0,50,80, 25,-35,80);
      indices.push(n+2,n+3,n+4);
    }
    await call('mesh.create', {vertices, indices});
  }
  const large = {vertices: [], indices: []};
  for (let y = 0; y <= 40; y++) for (let x = 0; x <= 40; x++) {
    const i = y * 41 + x;
    large.vertices.push(x * 3 - 60, y * 3 - 60, 0);
    if (x && y) large.indices.push(i - 42, i - 1, i, i - 42, i, i - 41);
  }
  await call('mesh.create', large);
  await page.mouse.move(2, 2);
  const {camera} = await call('view.set', {index: 0, single: true, shading: 'wireframe', focus: src});
  await page.waitForFunction(() => !!frameEngine.renderer.wireRaster?.tileView);
  const rows = await page.evaluate(id => {
    const r = frameEngine.renderer, list = frameEngine.scene.meshes;
    const edges = list.flatMap(m => (m.parts || [m]).map(p => p.wireRaster?.edges || 0));
    return {short: edges.filter(n => n && n <= 4096).length, long: edges.filter(n => n > 4096).length,
      boundary: [63,64,65,4095,4096,4097].every(n => edges.includes(n) &&
        r.wireRaster.targets.get(0).rows?.some(row => row.edges === n && !!row.wide === (n <= 64)) === (n <= 4096)),
      paged: list.some(m => m.hashId === id && m.paged && m.parts.some(p => p.wireRaster)),
      lanes: r.wireRaster.tile.width * r.wireRaster.tile.height};
  }, hash);
  check('Wire uses paged and buffer rows alongside a long compute row',
    rows.lanes === 16 && rows.short > 12 && rows.long > 0 && rows.paged && rows.boundary, rows);
  // Compare the full color attachment against the same shader run only in compute.
  const render = async tiles => {
    await page.evaluate(tiles => {
      const w = frameEngine.renderer.wireRaster;
      window.__wireTiles ??= w.tiles;
      w.tiles = tiles ? window.__wireTiles : null;
    }, tiles);
    await call('diagnostics.frame', {frames: 2});
    return page.evaluate(raster, true);
  };
  const colors = new Set();
  let selectedColor;
  try {
    for (const [shading, ids] of [['wireframe', []], ['wireframe', [nested]], ['isoparms', [hash]]]) {
      await call('view.set', {shading});
      await call('scene.select', {ids, mode: 'object'});
      const before = await render(false), after = await render(true);
      check(shading + ' compute and tile pixels agree for ' + ids.length + ' selected',
        before === after, {before, after});
      if (ids[0] === nested) selectedColor = before;
      colors.add(after);
    }
    const far = camera.slice();
    for (let i = 8; i <= 10; i++) far[i] = camera[i-3] + (camera[i] - camera[i-3]) * 512;
    far[11] *= 512;
    await call('view.set', {camera: far, shading: 'wireframe'});
    // The first redraw after a large zoom can still change the active surface tier.
    await call('diagnostics.frame', {frames: 6});
    const narrow = await page.evaluate(async () => {
      const target = () => frameEngine.renderer.wireRaster.targets.get(0);
      const first = target().bundle;
      await frameAI.call('diagnostics.frame', {frames: 3});
      return {reused: !!first && first === target().bundle, wide: target().rows?.filter(row => row.wide).length};
    });
    const distant = await page.evaluate(raster, true);
    const reference = await render(false);
    check('Distant rows switch back to one lane without losing pixels',
      narrow.reused && narrow.wide === 0 && distant === reference, {...narrow, distant, reference});
    await call('view.set', {camera, shading: 'wireframe'});
    await call('diagnostics.frame', {frames: 6});
    await render(true);
  } finally {
    await page.evaluate(() => {
      if (window.__wireTiles) frameEngine.renderer.wireRaster.tiles = window.__wireTiles;
      delete window.__wireTiles;
    });
  }
  check('Selection and Isoparms change the visible result', colors.size === 3);
  await call('view.set', {shading: 'wireframe'});
  const reuse = await page.evaluate(async ({hash,nested}) => {
    const call = (n,a) => frameAI.call(n,a);
    const draw = async () => {
      await call('diagnostics.frame', {frames: 3});
      return frameEngine.renderer.wireRaster.targets.get(0).bundle;
    };
    const first = await draw();
    await call('scene.select', {mode: 'object', ids: [nested]});
    const selected = await draw();
    await call('scene.update', {id: hash, visible: false});
    const hidden = await draw();
    await call('edit.history', {action: 'undo'});
    const restored = await draw();
    return {reused: !!first && first === selected, changed: !!hidden && hidden !== selected,
      restored: !!restored && restored !== hidden};
  }, {hash,nested});
  check('Stable Wire draws reuse their bundle and changed visibility invalidates it',
    reuse.reused && reuse.changed && reuse.restored, reuse);
  check('Restored Wire bundle matches compute pixels', selectedColor === await page.evaluate(raster, true));
  return {checks, timings};
}

async function cornerAdjacency(page) {
  const {checks, timings, check, call} = await navigationHost(page);
  // One right-angle seam and a separate edge incident on three triangles.
  const vertices = [0,0,0, 10,0,0, 0,10,0, 0,0,10, 22,0,0, 32,0,0, 22,10,0, 22,-10,0, 22,0,10];
  const indices = [0,1,2, 1,0,3, 4,5,6, 5,4,7, 4,5,8];
  async function inspect(id) {
    return page.evaluate(async id => {
      const {renderer,scene} = frameEngine, d = renderer.device, m = scene.meshes.find(m => m.hashId === id);
      async function words(src, n) {
        const buf = d.createBuffer({size: n * 4, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ});
        try {
          const e = d.createCommandEncoder();
          e.copyBufferToBuffer(src, 0, buf, 0, n * 4);
          d.queue.submit([e.finish()]);
          await buf.mapAsync(GPUMapMode.READ);
          return Array.from(new Uint32Array(buf.getMappedRange()));
        } finally { buf.destroy(); }
      }
      const edges = [];
      for (const p of m.parts || [m]) {
        const lines = await words(p.lines, (p.edgeCount ?? m.edgeCounts[0]) * 2);
        for (let i = 0; i < lines.length; i += 2) edges.push(lines[i] + '>' + lines[i+1]);
      }
      const mates = m.paged ? null : await words(m.mates, m.count);
      return {edges: edges.sort(), mates, paged: !!m.paged};
    }, id);
  }
  const expected = ['0>1','1>2','2>0','0>3','3>1','4>5','5>6','6>4','4>7','7>5','5>8','8>4'].sort();
  await call('scene.new');
  for (const storage of ['auto','texture']) {
    // Reverse which face is submitted first for each shared edge.
    for (const order of [indices, [...indices.slice(9), ...indices.slice(3,9), ...indices.slice(0,3)]]) {
      const {hash} = await call('mesh.create', {vertices, indices: order, storage});
      const result = await inspect(hash);
      check(storage + ' stable internal Wire and directed borders',
        result.paged === (storage === 'texture') && result.edges.join() === expected.join(), result);
      if (result.mates) {
        const pair = result.mates.flatMap((m,c) => m < order.length ? [[c,m]] : []);
        check('Only two-sided edges have reciprocal corner indices', pair.length === 2 &&
          pair.every(([c,m]) => result.mates[m] === c && c !== m && order[c] + order[m] === 1), pair);
      }
      if (order !== indices) continue;
      const normals = () => call('diagnostics.normals', {id:hash, corners:[0,4]});
      // Both nearby angles round to 90 in Float32. Compute the threshold before
      // narrowing and make the tie smooth on both GPU storage backends.
      for (const [step,soft] of [['initial',false],[100,true],['undo',false],['redo',true],
                                 [89.999999,false],[90,true],[90.000001,true]]) {
        if (typeof step === 'number') await call('scene.update', {id:hash, params:{'crease angle':step}});
        else if (step !== 'initial') await call('edit.history', {action:step});
        const n = await normals(), [a,b] = n.samples;
        const dot = a.normal.reduce((s,x,i) => s + x * b.normal[i], 0);
        check(storage + ' crease after ' + step, !n.invalidAliases && !n.logicalVertexMismatches &&
          a.vertex === b.vertex && (soft ? dot > .9999 : Math.abs(dot) < .0001), {dot,n});
      }
    }
  }
  return {checks, timings};
}

// Exercise a default editor first. Legacy probes can be enabled without
// changing the command results, drawing backend or selection semantics.
async function viewportDiagnostics(page) {
  const {checks, timings, check, call} = await navigationHost(page);
  const initial = await page.evaluate(() => !window.frameDatasetDiagnostics);
  check('No opt-in to DOM diagnostics on startup', initial);
  await call('scene.new');
  const {hash} = await call('mesh.create', {vertices: [-10,-10,0, 10,-10,0, 0,10,0], indices: [0,1,2]});
  await call('view.set', {index: 2, single: true, focus: hash, mode:'object', shading:'solid-isoparms'});
  const result = await page.evaluate(async () => {
    const canvas = document.getElementById('frame-engine-canvas'), c = canvas.getBoundingClientRect();
    const call = (name, args={}) => frameAI.call(name, args);
    const rect = [c.left+2,c.top+2,c.right-2,c.bottom-2];
    const attributes = ['camera','frame-count','grid','clip','zoom','hover','frame-timing','gpu-passes',
      'surface-lines','floating-origin','box-selection','connected','transform-background'].map(s=>'data-'+s);
    await call('diagnostics.frame', {frames: 2});
    const writes = [], observer = new MutationObserver(records=>writes.push(...records.map(r=>r.attributeName)));
    observer.observe(canvas, {attributeFilter: attributes});
    const stringify=JSON.stringify, parse=JSON.parse;
    let strings=0, parses=0;
    JSON.stringify=function(...args){++strings;return stringify(...args);};
    JSON.parse=function(...args){++parses;return parse(...args);};
    let frames, rectangle, connected;
    try {
      ({frames}=await call('diagnostics.frame',{frames: 4}));
      ({rectangle}=await call('selection.rectangle',{rect}));
      await call('view.set',{mode:'vertex'});
      ({connected}=await call('selection.pick',{x:c.left+c.width/2,y:c.top+c.height/2,connected:true}));
    } finally {
      observer.disconnect();
      JSON.stringify=stringify;
      JSON.parse=parse;
    }
    const present=attributes.filter(a=>canvas.hasAttribute(a));
    window.frameDatasetDiagnostics=true;
    try {
      await call('diagnostics.frame',{frames:2});
      const reports=['frameTiming','camera','gpuPasses','hover','clip','floatingOrigin'].map(k=>JSON.parse(canvas.dataset[k]));
      return {strings,parses,writes,present,frames,rectangle,connected,reports};
    } finally {window.frameDatasetDiagnostics=false;}
  });
  check('Default viewport emits no diagnostic attributes or JSON', result.strings===0 && result.parses===0 &&
    !result.writes.length && !result.present.length, result);
  check('Typed frame observations survive with DOM reports off', result.frames.length===4 &&
    result.frames.every((f,i,a)=>Number.isFinite(f.gpuMs)&&Number.isFinite(f.cpuMs)&&(!i||f.id>a[i-1].id)), result.frames);
  check('Typed marquee response', result.rectangle?.objects===1 && result.rectangle?.gpu, result.rectangle);
  check('Typed connected response', result.connected?.hit && result.connected?.count===3, result.connected);
  const [time,camera,passes,hover,clip,origin]=result.reports;
  check('Opt-in diagnostic fields remain live', time.id>result.frames.at(-1).id && camera.view===2 &&
    typeof passes.geometry==='boolean' && hover.presentations>=time.id && clip.length===2 &&
    origin.radiusMm===128000,result.reports);
  timings.push(...result.frames);
  return {checks,timings};
}

export const navigationInputBrowserStages = [
  {id: 'viewportDiagnostics', run: viewportDiagnostics, isolated: true, datasetDiagnostics: false},
  {id: 'cornerAdjacency', run: cornerAdjacency, isolated: true},
  {id: 'navigationInput', run: navigationInput, isolated: true},
  {id: 'nestedNavigation', run: nestedNavigation, isolated: true},
  {id: 'wireNavigation', run: wireNavigation, isolated: true}
];
if (isMainModule(import.meta.url))
  await runBrowserSuite('navigation-input-browser', navigationInputBrowserStages, {cli: true});
