import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';

function makeHarness(page, {
  checkPrefix = 'Atomic: ',
  timingPrefix = 'Atomic ',
  fastLimit = 3000,
  slowLimit = 15000,
  enforceCallLatency = true,
} = {}) {
  const checks = [], timings = [];
  const rawCall = (name, args = {}) =>
    page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const call = async (name, args = {}) => {
    const begin = performance.now();
    const result = await rawCall(name, args);
    const ms = performance.now() - begin;
    const limit = name === 'render.export' || args.operation === 'step' || args.forces
      ? slowLimit
      : fastLimit;
    timings.push({ name: `${timingPrefix}${name}${args.operation ? ' ' + args.operation : ''}`, ms, limit });
    if (enforceCallLatency && ms > limit) throw Error(`${name} latency ${ms} > ${limit}`);
    return result;
  };
  const check = (name, pass, detail) => {
    checks.push({ name: checkPrefix + name, pass: !!pass, detail });
    if (!pass) throw Error(`${name}: ${JSON.stringify(detail)}`);
  };
  const timed = async (name, limit, fn) => {
    const t = performance.now(), r = await fn(), ms = performance.now() - t;
    timings.push({ name: timingPrefix + name, ms, limit });
    check(`${name} latency`, ms < limit, { ms, limit });
    return r;
  };
  const clearRoots = async () => {
    const objects = (await rawCall('scene.inspect')).objects;
    const roots = objects.filter(n => !n.parent).map(n => n.hash);
    if (roots.length) await rawCall('scene.delete', { ids: roots });
  };
  return { checks, timings, rawCall, call, check, timed, clearRoots };
}

async function extendedChecks(page) {
  const { checks, timings, call, check, clearRoots } = makeHarness(page);
  try {
    const a = await call('plugins.create', { plugin: 'atomic' }), h = a.hash;
    const c = (operation, args = {}) => call('plugins.command', { id: h, operation, args });
    await c('create-atoms', {
      atoms: [{ species: 6, position: [0, 0, 0] }, { species: 6, position: [10, 0, 0] }],
    });
    await c('settings', { Temperature: -273.15, Damping: 0 });
    const v = await c('create-selection', { tag: 'Velocity', ids: [1], name: 'Launch' });
    await c('selection', { selection: v.hash, params: { 'Velocity x': 0.02 } });
    await c('store-state');
    await c('step', { timeFs: 0.25 });
    const velocities = await c('inspect', { runtime: true });
    check(
      'Velocity initializes only the assigned atoms',
      Math.abs(velocities.atoms[0].velocity[0] - 0.02) < 1e-7 &&
        velocities.atoms[1].velocity.every(val => val === 0),
      velocities
    );

    await c('selection', { selection: v.hash, params: { 'Velocity x': 0.5 } });
    await c('step', { timeFs: 0.25 });
    const resumed = await c('inspect', { runtime: true });
    check(
      'Velocity is not a continuously imposed speed',
      Math.abs(resumed.atoms[0].velocity[0] - 0.02) < 1e-7,
      resumed
    );

    await c('restore-state');
    await c('selection', { selection: v.hash, delete: true });
    const f = await c('create-selection', { tag: 'Force', ids: [1], name: 'Push' });
    await c('selection', { selection: f.hash, params: { 'Force x': 40, 'Speed limit': 0.01 } });
    await c('step', { timeFs: 1 });
    const forced = await c('inspect', { runtime: true });
    check(
      'constant force acts on members with the speed cap',
      forced.atoms[0].position[0] > 0 &&
        forced.atoms[0].velocity[0] > 0.009 &&
        Math.hypot(...forced.atoms[0].velocity) <= 0.01000001 &&
        forced.atoms[1].velocity.every(val => val === 0),
      forced
    );

    let forbidden = false;
    try {
      await call('animation.key', { id: f.hash, path: 'position', frame: 1, value: [1, 0, 0] });
    } catch {
      forbidden = true;
    }
    check('non-Fixed internal PSR animation rejects before mutation', forbidden);

    await c('restore-state');
    await c('selection', { selection: f.hash, delete: true });
    const driven = await c('create-selection', { tag: 'Fixed', ids: [1, 2], name: 'Animated pair' });
    await call('scene.select', { ids: [driven.hash] });
    await call('transform.set', { channel: 'position', axis: 0, value: 8 });
    const authored = await c('inspect');
    check(
      'native Fixed row frame moves physical positions immediately',
      authored.atoms.every((at, i) => Math.abs(at.position[0] - [3, 13][i]) < 1e-5),
      authored
    );
    await call('edit.history', { action: 'undo' });
    const revertedFrame = await c('inspect');
    check(
      'Fixed row frame Undo restores actual physical positions',
      revertedFrame.atoms.every((at, i) => Math.abs(at.position[0] - [0, 10][i]) < 1e-5),
      revertedFrame
    );
    for (const [path, zero, last] of [
      ['rotation', [0, 0, 0], [0, 0, 90]],
      ['scale', [1, 1, 1], [2, 2, 2]],
    ]) {
      await call('animation.key', { id: driven.hash, path, frame: 0, value: zero, interpolation: 'hard' });
      await call('animation.key', { id: driven.hash, path, frame: 10, value: last, interpolation: 'hard' });
    }
    await call('animation.seek', { frame: 10 });
    const posed = await c('inspect');
    check(
      'Fixed rotation and scale animate physical positions about the native pivot',
      posed.atoms[0].position.every((val, k) => Math.abs(val - [5, -10, 0][k]) < 1e-5) &&
        posed.atoms[1].position.every((val, k) => Math.abs(val - [5, 10, 0][k]) < 1e-5),
      posed
    );
    await c('store-state');
    await c('restore-state');
    const storedPose = await c('inspect');
    check(
      'Store State captures animated GPU Fixed positions',
      storedPose.atoms.every((at, i) =>
        at.position.every((val, k) => Math.abs(val - posed.atoms[i].position[k]) < 1e-5)
      ),
      storedPose
    );

    const crystal = await call('plugins.create', { plugin: 'atomic' }), ch = crystal.hash;
    const cc = (operation, args = {}) => call('plugins.command', { id: ch, operation, args });
    const t = performance.now();
    await cc('create-crystal', { species: 6, lattice: 10, cells: [6, 6, 6] });
    timings.push({ name: 'Atomic 216-atom structure', ms: performance.now() - t, limit: 10000 });
    const row = await cc('create-selection', {
      tag: 'Fixed',
      ids: Array.from({ length: 216 }, (_, i) => i + 1),
      name: 'Detached atoms',
    });
    await call('scene.update', { id: row.hash, parent: '' });
    let scene = await call('scene.inspect');
    check(
      'detaching removes atoms from physics and creates a compact native group',
      (await cc('status')).atoms === 0 &&
        scene.objects.find(n => n.hash === row.hash)?.type === 'group' &&
        scene.objects.filter(n => n.parent === row.hash).length === 1,
      scene.objects.filter(n => n.hash === row.hash || n.parent === row.hash)
    );

    await call('edit.history', { action: 'undo' });
    scene = await call('scene.inspect');
    check(
      'detach and reparent Undo is one native transaction',
      (await cc('status')).atoms === 216 &&
        scene.objects.find(n => n.hash === row.hash)?.type === 'atomic_fixed' &&
        scene.objects.find(n => n.hash === row.hash)?.parent === ch
    );
    await call('edit.history', { action: 'redo' });
    check(
      'detach Redo restores static native instances',
      (await cc('status')).atoms === 0 &&
        (await call('scene.inspect')).objects.find(n => n.hash === row.hash)?.type === 'group'
    );

    await call('scene.select', { ids: [row.hash] });
    await call('view.set', { index: 0, single: true, shading: 'solid', focus: row.hash });
    await call('diagnostics.frame', { frames: 2 });
    const stl = await call('scene.export', { format: 'stl' });
    check('detached spheres use native interchange export', stl.bytes === 84 + 216 * 20 * 50, stl);

    const cloudSave = await call('scene.export', { includeData: true });
    await call('scene.open', { base64: cloudSave.base64, name: 'native-instances.hash' });
    check(
      'native instance cloud survives HASH without atom solver state',
      (await cc('status')).atoms === 0 &&
        (await call('scene.inspect')).objects.find(n => n.hash === row.hash)?.type === 'group'
    );
    const { children: parts } = await call('scene.convert', { id: row.hash });
    check('Make Editable expands all detached placements with their materials',
      parts.length === 216 && parts.every(o => o.type === 'mesh' && o.tags.some(t => t.kind === 'material')));
    const distant = parts.at(-1);
    await call('scene.select', { ids: [distant.hash] });
    check('A distant detached placement can be selected and revealed', await page.locator('#row-' + distant.id + '.sel').isVisible());
    const sameSTL = async () => (await call('scene.export', { format: 'stl' })).bytes === stl.bytes;
    check('The hidden sphere template is not an extra placement', await sameSTL());
    await call('edit.history', { action: 'undo' });
    check('Undo restores compact storage without losing spheres',
      (await call('scene.inspect')).objects.filter(o => o.parent === row.hash).length === 1 && await sameSTL());
    await call('edit.history', { action: 'redo' });
    check('Redo restores editable placements once',
      (await call('scene.inspect')).objects.filter(o => o.parent === row.hash).length === 216 && await sameSTL());
    await call('edit.history', { action: 'undo' });
    const connected = await call('scene.connect', { ids: [row.hash] });
    check('Connect includes every compact placement once',
      connected.objects.length === 1 && connected.objects[0].type === 'mesh' && await sameSTL());
    await call('edit.history', { action: 'undo' });
    await call('scene.update', { id: row.hash, parent: ch });
    check('regular instances placed back inside Atomic are ignored', (await cc('status')).atoms === 0);

    await call('scene.select', { ids: [h] });
    await call('view.set', { index: 0, single: true, shading: 'solid', focus: h });
    await call('scene.create', {
      type: 'render',
      params: { renderer: 'Viewport', 'resolution x': 320, 'resolution y': 240, realtime: 'off' },
    });
    await c('settings', { 'Time scale': 7.5 });
    const before = await c('status');
    const image = await call('render.export', { kind: 'image', download: false });
    const after = await c('status');
    check(
      'Still image captures the current state without advancing physics',
      image.bytes > 100 && after.timeFs === before.timeFs,
      { image, before, after }
    );

    await clearRoots();
    return { pass: true, checks, timings };
  } catch (error) {
    return { pass: false, checks, timings, error: error.stack };
  }
}

async function nepChecks(page) {
  const reference = JSON.parse(await readFile(new URL('./nep-reference.json', import.meta.url), 'utf8'));
  const checks = [], timings = [];
  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  try {
    for (const fixture of reference.cases) {
      const start = performance.now();
      const a = await call('plugins.create', { plugin: 'atomic' });
      const cmd = (operation, args = {}) => call('plugins.command', { id: a.hash, operation, args });
      await cmd('settings', { Temperature: -273.15, Damping: 0 });
      await cmd('create-atoms', { atoms: fixture.atoms });
      const measured = await cmd('inspect', { forces: true });
      const maxForceError = Math.max(
        ...measured.atoms.flatMap((at, i) =>
          at.force.map((v, k) => Math.abs(v - fixture.forces[i][k]) / Math.max(1, Math.abs(fixture.forces[i][k])))
        )
      );
      const energy = measured.atoms.reduce((sum, at) => sum + at.energy, 0);
      const energyError = Math.abs(energy - fixture.energyEV) / Math.max(1, Math.abs(fixture.energyEV));
      const ms = performance.now() - start;
      const pass = maxForceError < 2e-5 && energyError < 2e-5 && ms < 10000;
      checks.push({
        name: 'Atomic original r47 NEP/ZBL: ' + fixture.name,
        pass,
        detail: { maxRelativeForceError: maxForceError, relativeEnergyError: energyError, energyEV: energy },
      });
      timings.push({ name: 'Atomic reference ' + fixture.name, ms, limit: 10000 });
      if (!pass) throw Error('Reference mismatch: ' + fixture.name);
      await call('scene.delete', { ids: [a.hash] });
    }
    return { pass: true, checks, timings };
  } catch (error) {
    return { pass: false, checks, timings, error: error.stack };
  }
}

async function nativeUIChecks(page) {
  const { checks, timings, call, check } = makeHarness(page, { checkPrefix: 'Atomic native UI: ' });
  try {
    const a = await call('plugins.create', { plugin: 'atomic' }), h = a.hash;
    const c = (operation, args = {}) => call('plugins.command', { id: h, operation, args });
    await c('create-crystal', { species: 6, lattice: 8, cells: [3, 1, 1] });
    await call('scene.select', { ids: [h] });
    await call('view.set', { single: true, index: 1, shading: 'solid', focus: h });
    const project = async p => (await call('view.project', { id: h, point: p })).screen;
    const points = await Promise.all([[0, 0, 0], [8, 0, 0], [16, 0, 0]].map(project));

    await page.mouse.click(...points[0]);
    check('click picks the actual atom', (await c('status')).selected.join() === '1');
    await page.keyboard.down('Shift');
    await page.mouse.click(...points[2]);
    await page.keyboard.up('Shift');
    check('Shift adds an atom', (await c('status')).selected.sort().join() === '1,3');
    await page.keyboard.down('Control');
    await page.mouse.click(...points[0]);
    await page.keyboard.up('Control');
    check('Ctrl toggles an atom', (await c('status')).selected.join() === '3');

    const left = Math.min(...points.map(p => p[0])) - 4;
    const right = Math.max(...points.map(p => p[0])) + 4;
    const y = points[0][1];
    await page.keyboard.down('Alt');
    await page.mouse.move(left, y - 30);
    await page.mouse.down();
    await page.mouse.move(right, y + 30, { steps: 8 });
    await page.mouse.up();
    await page.keyboard.up('Alt');
    const marqueeState = await c('status');
    check('Alt marquee selects atom centers', marqueeState.selected.sort().join() === '1,2,3', marqueeState);

    await page.keyboard.press('Delete');
    check('native Delete removes atom components', (await c('status')).atoms === 0);
    await call('edit.history', { action: 'undo' });
    check('native atom Delete has exact Undo', (await c('status')).atoms === 3);

    await c('select-atoms', { ids: [1, 3] });
    const before = await c('inspect', { runtime: true });
    await call('view.set', { index: 0, single: true, focus: h });
    const camera = (await call('scene.inspect')).view.camera;
    const area = await page.locator('#frame-engine-canvas').boundingBox();
    await page.mouse.move(area.x + area.width * 0.75, area.y + area.height * 0.65);
    await page.mouse.down();
    await page.mouse.move(area.x + area.width * 0.75 + 60, area.y + area.height * 0.65 + 25, { steps: 8 });
    await page.mouse.up();
    check(
      'drag away from gizmo orbits without moving atoms',
      JSON.stringify((await c('inspect', { runtime: true })).atoms) === JSON.stringify(before.atoms) &&
        JSON.stringify((await call('scene.inspect')).view.camera) !== JSON.stringify(camera)
    );

    await call('scene.select', { ids: [h] });
    await call('transform.set', { channel: 'position', axis: 0, value: 12 });
    const object = (await call('scene.inspect')).objects.find(n => n.hash === h);
    check(
      'ordinary Atomic object Move updates its native frame',
      Math.abs(object.worldMatrix[12] + object.pivot[9] - 12) < 1e-8,
      object
    );
    await call('transform.set', { channel: 'position', axis: 0, value: 0 });

    const row = await c('create-selection', { ids: [1], tag: 'Selection', name: 'Red atom' });
    const red = await call('material.create', { name: 'Atomic red', params: { h: 0, s: 100, l: 50 } });
    await call('material.assign', { id: row.hash, material: red.uid });
    await call('scene.select', { ids: [h] });
    await call('view.set', { index: 1, shading: 'solid', focus: h });
    await call('diagnostics.frame', { frames: 2 });
    const pixel = async p => (await call('diagnostics.pixels', { points: [await project(p)] })).colors[0];
    const colors = [await pixel([0, 0, 0]), await pixel([8, 0, 0])];
    check(
      'normal Material Editor colors only a named selection',
      colors[0][0] > colors[0][1] * 1.5 && colors[1][2] > colors[1][0],
      {
        scan: await call('diagnostics.pixels', {
          points: await Promise.all([-4, -2, 0, 2, 4].map(async x => {
            const p = await project([0, 0, 0]);
            return [p[0] + x, p[1] + 2];
          })),
        }),
        visualization: await c('visualization'),
        materials: (await call('scene.inspect')).materials.map(m => ({ name: m.name, h: m.h, s: m.s, l: m.l })),
        colors,
        atoms: await c('inspect'),
        scene: (await call('scene.inspect')).objects.map(n => ({
          type: n.type, hash: n.hash, matrix: n.worldMatrix, tags: n.tags,
        })),
      }
    );

    const cube = await call('scene.create', {
      type: 'cube',
      params: { 'size x': 4, 'size y': 4, 'size z': 4 },
    });
    for (const axis of [0, 1, 2]) await call('transform.set', { channel: 'position', axis, value: -2 });
    await call('scene.select', { ids: [h] });
    await call('diagnostics.frame', { frames: 2 });
    const covered = await project([8, 0, 0]);
    await call('selection.pick', { x: covered[0], y: covered[1] });
    const picked = await call('scene.inspect');
    check(
      'shared depth prevents picking atoms behind native geometry',
      picked.objects.some(n => n.hash === cube.hash && n.selected) && !(await c('status')).selected.length,
      picked.selection
    );
    await call('scene.delete', { ids: [cube.hash] });

    await call('scene.select', { ids: [h] });
    await call('view.set', { index: 1, focus: h, quantize: true });
    if (!(await page.locator('#frame-plugin-overlay-atomic').count())) await c('elements');
    await call('diagnostics.frame', { frames: 2 });
    await page.locator('[data-plugin-element="Si"]').click();
    const rectangle = await page.locator('#frame-engine-canvas').boundingBox();
    await page.mouse.click(rectangle.x + rectangle.width * 0.63, rectangle.y + rectangle.height * 0.62);
    const placed = (await c('inspect')).atoms.at(-1);
    check(
      'orthographic placement snaps both visible grid coordinates',
      Math.abs(placed.position[0] - Math.round(placed.position[0])) < 1e-6 &&
        Math.abs(placed.position[2] - Math.round(placed.position[2])) < 1e-6,
      placed
    );
    await page.keyboard.press('Escape');
    await call('scene.delete', { ids: [h] });
    return { pass: true, checks, timings };
  } catch (error) {
    return { pass: false, checks, timings, error: error.stack };
  }
}

async function revisionChecks(page) {
  const { checks, timings, call, check } = makeHarness(page, {
    checkPrefix: 'Atomic revision: ',
    timingPrefix: 'Atomic revision ',
    fastLimit: 15000,
    slowLimit: 15000,
  });
  try {
    const a = await call('plugins.create', { plugin: 'atomic' }), h = a.hash;
    const c = (operation, args = {}) => call('plugins.command', { id: h, operation, args });
    check('Restore starts disabled', await page.locator('[data-plugin-action-button="restore-state"]').isDisabled());
    await c('create-atoms', {
      atoms: [
        { species: 6, position: [0, 0, 0] },
        { species: 8, position: [10, 0, 0] },
        { species: 6, position: [20, 0, 0] },
      ],
    });
    await page.locator('[data-plugin-action-button="store-state"]').click();
    await c('status');
    check(
      'State row shares store and enabled restore',
      (await page.locator('[data-plugin-action-row="state"] button').count()) === 2 &&
        (await page.locator('[data-plugin-action-button="restore-state"]').isEnabled())
    );
    check(
      'Time scale displays fs/s',
      await page.locator('[data-field="Time scale"]').evaluate(el => el.closest('.attr-row').textContent.includes('fs/s'))
    );

    let scene = await call('scene.inspect');
    const rows = scene.objects.filter(o => o.type === 'atomic_element' && o.parent === h);
    check(
      'One material owner per present species',
      rows.length === 2 && rows.every(r => r.tags.some(t => t.kind === 'material')),
      rows
    );
    const carbon = rows.find(r => r.name === 'C'), oxygen = rows.find(r => r.name === 'O');
    const red = await call('material.create', { name: 'Carbon red', params: { h: 0, s: 100, l: 50 } });
    await call('material.assign', { id: carbon.hash, material: red.uid });
    const visual = await c('visualization');
    check(
      'Element material affects every matching atom only',
      visual.colors[0][0] > 0.99 && visual.colors[0][1] < 0.01 &&
        visual.colors[2][0] > 0.99 && visual.colors[1][1] > 0.01,
      visual.colors
    );
    await page.locator('#obInner .ob-row[data-type="atomic_element"] .ob-name').filter({ hasText: 'C' }).click();
    check('Click element opens native Material Editor', await page.locator('#matEditorPanel').isVisible());

    await c('select-atoms', { ids: [1, 3] });
    await call('view.set', { index: 1, single: true, focus: h, quantize: false });
    await call('diagnostics.frame', { frames: 2 });
    const original = await c('inspect');
    const radii = (await c('visualization')).colors.map(col => col[3]);
    check(
      'Multiple atoms use full native gizmo',
      (await page.locator('#frame-gizmo [data-part^="scale"]').count()) > 0 &&
        (await page.locator('#frame-gizmo [data-part^="rotate"]').count()) > 0
    );
    await call('transform.set', { channel: 'size', axis: 0, value: 40 });
    const scaled = await c('inspect');
    check(
      'Scale changes selected centers and preserves radii',
      Math.abs(scaled.atoms[0].position[0] + 10) < 1e-5 &&
        Math.abs(scaled.atoms[2].position[0] - 30) < 1e-5 &&
        scaled.atoms[1].position[0] === 10 &&
        JSON.stringify((await c('visualization')).colors.map(col => col[3])) === JSON.stringify(radii),
      scaled
    );
    await call('edit.history', { action: 'undo' });

    await call('diagnostics.frame', { frames: 2 });
    const handle = await page.evaluate(
      () => frameEngine.gizmoState.handles.find(x => x.part === 'move0').suggested
    );
    const hitBefore = await page.evaluate(
      p => ({ html: document.elementFromPoint(...p)?.outerHTML, scope: frameEngine.transformState }),
      handle
    );
    const copyStatus = await c('status'), copyStart = performance.now();
    await page.keyboard.down('Control');
    await page.mouse.move(...handle);
    await page.mouse.down();
    await page.mouse.move(handle[0] + 55, handle[1], { steps: 8 });
    await page.mouse.up();
    await page.keyboard.up('Control');
    const copied = await c('inspect');
    timings.push({ name: 'Native gizmo Ctrl-copy completes', ms: performance.now() - copyStart, limit: 3000 });
    check(
      'Ctrl-drag gizmo copies selected atoms and preserves originals',
      copied.total === 5 &&
        original.atoms.every((at, i) => JSON.stringify(at.position) === JSON.stringify(copied.atoms[i].position)),
      { copied, handle, hitBefore, copyStatus, after: await c('status') }
    );
    await call('edit.history', { action: 'undo' });
    check('Gizmo copy has exact single Undo', JSON.stringify((await c('inspect')).atoms) === JSON.stringify(original.atoms));

    await c('select-atoms', { ids: [2] });
    await call('diagnostics.frame', { frames: 2 });
    check(
      'One atom has reduced move-only gizmo',
      (await page.locator('#frame-gizmo [data-part^="move"]').count()) > 0 &&
        (await page.locator('#frame-gizmo [data-part^="scale"],#frame-gizmo [data-part^="rotate"]').count()) === 0
    );

    const fixed = await c('create-selection', { tag: 'Fixed', ids: [1], name: 'Fixed carbon' });
    const green = await call('material.create', { name: 'Fixed green', params: { h: 120, s: 100, l: 50 } });
    await call('material.assign', { id: fixed.hash, material: green.uid });
    const overrides = await c('visualization');
    check(
      'Fixed material overrides species material',
      overrides.colors[0][1] > 0.99 && overrides.colors[0][0] < 0.01 && overrides.colors[2][0] > 0.99,
      overrides.colors
    );

    await call('scene.select', { ids: [h] });
    await c('elements');
    await call('diagnostics.frame', { frames: 2 });
    if (!(await page.locator('#frame-plugin-overlay-atomic').count())) {
      await c('elements');
      await call('diagnostics.frame', { frames: 2 });
    }
    check(
      'Table uses this Atomic element materials',
      (await page.locator('#frame-plugin-overlay-atomic [data-plugin-element="C"]').evaluate(el => getComputedStyle(el).color)) === 'rgb(255, 0, 0)'
    );

    const second = await call('plugins.create', { plugin: 'atomic' });
    check(
      'Elements switch is shared between Atomic owners',
      await page.locator('[data-plugin-action-button="elements"]').evaluate(el => el.classList.contains('on'))
    );
    await call('scene.select', { ids: [h] });

    const fixedNode = (await call('scene.inspect')).objects.find(o => o.hash === fixed.hash);
    await page.locator(`#row-${fixedNode.id} .ob-name`).click();
    await call('diagnostics.frame', { frames: 2 });
    check(
      'Fixed has full ordinary gizmo',
      (await page.locator('#frame-gizmo [data-part^="rotate"]').count()) > 0 &&
        (await page.locator('#frame-gizmo [data-part^="scale"]').count()) > 0
    );

    const velocity = await c('create-selection', { tag: 'Velocity', ids: [2], name: 'Vector velocity' });
    await call('scene.select', { ids: [velocity.hash] });
    check(
      'Vector controls share one row and carry axis colors and units',
      await page.locator('[data-field="Velocity x"]').evaluate(el => {
        const row = el.closest('.attr-row');
        return row.querySelectorAll('input').length === 3 &&
          row.textContent.includes('Å/fs') &&
          ['x', 'y', 'z'].every(k => row.querySelector(`[data-field="Velocity ${k}"]`).classList.contains(`ax-${k}`));
      })
    );
    await c('selection', { selection: velocity.hash, params: { 'Velocity y': 0.02, 'Velocity z': -0.01 } });
    await c('settings', { Temperature: -273.15, Damping: 0 });
    await c('step', { timeFs: 0.25 });
    const moved = await c('inspect', { runtime: true });
    check(
      'Velocity Y/Z components reach physical solver',
      Math.abs(moved.atoms[1].velocity[1] - 0.02) < 1e-6 && Math.abs(moved.atoms[1].velocity[2] + 0.01) < 1e-6,
      moved.atoms[1]
    );

    await call('scene.select', { ids: [h] });
    await call('view.set', { single: true, index: 1, focus: h, quantize: false });
    await c('add-mode', { species: 14 });
    let rect = await page.locator('#frame-engine-canvas').boundingBox();
    await page.mouse.click(rect.x + rect.width * 0.713, rect.y + rect.height * 0.627);
    let placed = (await c('inspect')).atoms.at(-1);
    const placeCount = (await c('status')).atoms;
    await page.mouse.move(rect.x + rect.width * 0.75, rect.y + rect.height * 0.65);
    await page.mouse.down();
    await page.mouse.move(rect.x + rect.width * 0.75 + 35, rect.y + rect.height * 0.65 + 20, { steps: 6 });
    await page.mouse.up();
    check('Placement drag navigates without adding atoms', (await c('status')).atoms === placeCount);
    check(
      'Unquantized Top placement uses grid plane without rounding',
      Math.abs(placed.position[1]) < 1e-6 && placed.position.some(v => Math.abs(v - Math.round(v)) > 1e-4),
      placed
    );
    await page.keyboard.press('Escape');

    for (const index of [2, 3]) {
      await call('view.set', { index, focus: h, quantize: false });
      await c('add-mode', { species: 14 });
      rect = await page.locator('#frame-engine-canvas').boundingBox();
      await page.mouse.click(rect.x + rect.width * 0.731, rect.y + rect.height * 0.637);
      placed = (await c('inspect')).atoms.at(-1);
      check(`Orthogonal ${index} placement lies on its grid plane`, Math.abs(placed.position[index === 2 ? 2 : 0]) < 1e-6, placed);
      await page.keyboard.press('Escape');
    }

    const group = await call('scene.create', { type: 'group', parent: h });
    await call('scene.update', { id: carbon.hash, parent: group.hash });
    check('Arbitrary internal hierarchy retains element color', (await c('visualization')).colors[2][0] > 0.99);

    const blue = await call('material.create', { name: 'Oxygen blue', params: { h: 240, s: 100, l: 50 } });
    await call('material.assign', { id: oxygen.hash, material: blue.uid });
    await call('scene.update', { id: oxygen.hash, parent: second.hash });
    scene = await call('scene.inspect');
    check(
      'Cross-Atomic drag is allowed and unrecognized native content is ignored',
      (await c('status')).atoms === 5 &&
        scene.objects.find(o => o.hash === oxygen.hash)?.type === 'group' &&
        (await call('plugins.command', { id: second.hash, operation: 'status' })).atoms === 0,
      scene.objects.find(o => o.hash === oxygen.hash)
    );

    await call('scene.select', { ids: [oxygen.hash] });
    const instances = scene.objects.filter(o => o.parent === oxygen.hash && o.type === 'instance');
    check('Small detached sets retain individual instances', instances.length > 0);
    {
      const tag = scene.objects.find(n => n.hash === oxygen.hash).tags.find(t => t.kind === 'material');
      const mat = scene.materials[tag.material];
      check('Detached atom preserves its assigned species material color', Math.abs(mat.h - 240) < 1e-6 && mat.s > 99, mat);
      await call('scene.select', { ids: [instances[0].hash] });
      check('Detached atom has no meaningless source attribute', (await page.locator('#attrContent [data-field="object"]').count()) === 0);
    }

    const parent = await call('scene.create', { type: 'group', name: 'Large ordinary branch' });
    const t = performance.now();
    await page.evaluate(async hash => {
      for (let i = 0; i < 129; i++) await frameAI.call('scene.create', { type: 'group', parent: hash });
    }, parent.hash);
    timings.push({ name: '129 ordinary children complete', ms: performance.now() - t, limit: 15000 });
    await call('scene.select', { ids: [parent.hash] });
    scene = await call('scene.inspect');
    const pn = scene.objects.find(n => n.hash === parent.hash), branch = page.locator(`#row-${pn.id}`);
    const fold = branch.locator('[data-action="fold"]');
    check('Browser opens a large ordinary branch', (await branch.getAttribute('aria-expanded')) === 'true');
    await fold.click();
    check('The branch collapses on request', (await branch.getAttribute('aria-expanded')) === 'false');
    await fold.click();
    const children = scene.objects.filter(o => o.parent === parent.hash);
    check('The branch reopens with all children', (await branch.getAttribute('aria-expanded')) === 'true' &&
      children.length === 129 && await page.evaluate(ids => ids.every(id => frameBrowserWindow.index.has(id)), children.map(o => o.id)));
    const last = children.at(-1);
    await call('scene.select', { ids: [last.hash] });
    check('A distant child can be selected and revealed', await page.locator(`#row-${last.id}.sel`).isVisible());

    await call('scene.delete', { ids: scene.objects.filter(o => !o.parent).map(o => o.hash) });
    await call('diagnostics.frame', { frames: 2 });
    check('Deleting Atomic removes periodic table', (await page.locator('#frame-plugin-overlay-atomic').count()) === 0);
    return { pass: true, checks, timings };
  } catch (error) {
    return { pass: false, checks, timings, error: error.stack };
  }
}

async function feedbackChecks(page) {
  const { checks, timings, call, check } = makeHarness(page, {
    checkPrefix: 'Atomic feedback: ',
    timingPrefix: 'Atomic feedback ',
    fastLimit: 15000,
    slowLimit: 15000,
    enforceCallLatency: false,
  });
  try {
    const owner = await call('plugins.create', { plugin: 'atomic' }), h = owner.hash;
    const c = (operation, args = {}) => call('plugins.command', { id: h, operation, args });
    await c('create-atoms', { atoms: [0, 10, 20].map(x => ({ species: 6, position: [x, 0, 0] })) });
    await c('settings', { Temperature: -273.15, Damping: 0 });
    await call('view.set', { index: 1, single: true, focus: h, shading: 'solid' });
    if (!(await page.locator('#frame-plugin-overlay-atomic').count())) await c('elements');
    await call('diagnostics.frame', { frames: 2 });

    const table = await page.locator('#frame-plugin-overlay-atomic').evaluate(el => ({
      top: el.getBoundingClientRect().top,
      rows: [...el.children].map(b => +b.style.gridRow),
      ac: el.querySelector('[data-plugin-element="Ac"]').style.gridRow,
      ce: el.querySelector('[data-plugin-element="Ce"]').style.gridRow,
    }));
    check('Supported f-block and Ac share the seventh and final row', Math.max(...table.rows) === 7 && table.ac === table.ce, table);
    const canvas = await page.locator('#frame-engine-canvas').boundingBox();
    check('Table sits six pixels below the viewport edge', Math.abs(table.top - canvas.y - 6) < 1, table);

    const carbon = page.locator('[data-plugin-element="C"]');
    await carbon.click();
    await call('diagnostics.frame', { frames: 1 });
    check(
      'Selected element becomes a pressed button',
      await carbon.evaluate(el =>
        el.getAttribute('aria-pressed') === 'true' &&
        getComputedStyle(el).backgroundColor !== 'rgba(0, 0, 0, 0)' &&
        getComputedStyle(el).boxShadow !== 'none'
      )
    );

    await page.mouse.move(canvas.x + canvas.width * 0.75, canvas.y + canvas.height * 0.68);
    await page.mouse.down();
    await page.mouse.move(canvas.x + canvas.width * 0.75 + 20, canvas.y + canvas.height * 0.68 + 10, { steps: 4 });
    await page.mouse.up();
    await call('diagnostics.frame', { frames: 1 });
    check('Navigation retains placement', (await carbon.getAttribute('aria-pressed')) === 'true');

    await page.mouse.click(canvas.x + canvas.width * 0.7, canvas.y + canvas.height * 0.65, { button: 'right' });
    await call('diagnostics.frame', { frames: 1 });
    check('Right click ends placement', (await carbon.getAttribute('aria-pressed')) === 'false');
    await page.keyboard.press('Escape');

    await carbon.click();
    await call('diagnostics.frame', { frames: 1 });
    check('Placement is active before attribute interaction', (await carbon.getAttribute('aria-pressed')) === 'true');
    const attributeStarted = performance.now();
    await page.locator('[data-field="Temperature"]').click();
    await call('diagnostics.frame', { frames: 1 });
    check('Attribute interaction ends placement', (await carbon.getAttribute('aria-pressed')) === 'false');
    const attributeMs = performance.now() - attributeStarted;
    timings.push({ name: 'Atomic feedback attribute placement cancellation', ms: attributeMs, limit: 1000 });
    check('Attribute placement cancellation latency', attributeMs < 1000, { ms: attributeMs, limit: 1000 });

    for (const [name, action] of [
      ['Repeated element click', () => carbon.click()],
      ['Escape', () => page.keyboard.press('Escape')],
      ['Modified viewport click', async () => {
        await page.keyboard.down('Shift');
        try {
          await page.mouse.click(canvas.x + canvas.width * 0.7, canvas.y + canvas.height * 0.65);
        } finally {
          await page.keyboard.up('Shift');
        }
      }],
    ]) {
      await carbon.click();
      await call('diagnostics.frame', { frames: 1 });
      check(`${name} starts with active placement`, (await carbon.getAttribute('aria-pressed')) === 'true');
      const started = performance.now();
      await action();
      await call('diagnostics.frame', { frames: 1 });
      check(`${name} ends placement`, (await carbon.getAttribute('aria-pressed')) === 'false');
      const ms = performance.now() - started;
      timings.push({ name: `Atomic feedback ${name} cancellation`, ms, limit: 1000 });
      check(`${name} cancellation latency`, ms < 1000, { ms, limit: 1000 });
    }

    for (const tag of ['Force', 'Velocity']) {
      await c('select-atoms', { ids: [1] });
      await page.mouse.click(canvas.x + canvas.width * 0.7, canvas.y + canvas.height * 0.65, { button: 'right' });
      await page.locator('#menu').getByText(tag, { exact: true }).click();
      await page.waitForFunction(t => {
        const e = document.querySelector(`[data-field="${t} x"]`);
        return e && e.getBoundingClientRect().height > 0;
      }, tag);
      check(`${tag} context command immediately opens new attributes`, await page.locator(`[data-field="${tag} x"]`).isVisible());
      const row = (await call('scene.inspect')).objects.find(n => n.type === `atomic_${tag.toLowerCase()}` && n.parent === h);
      await call('scene.select', { ids: [h] });
      await page.locator('#tabMaterials').click();
      const n = (await call('scene.inspect')).objects.find(node => node.hash === row.hash);
      await page.locator(`#row-${n.id} .ob-name`).click();
      await call('diagnostics.frame', { frames: 1 });
      check(`${tag} Browser click opens its attributes`, await page.locator(`[data-field="${tag} x"]`).isVisible());
      await c('selection', { selection: row.hash, delete: true });
    }

    await call('scene.select', { ids: [h] });
    await page.locator('#tabAttributes').click();
    await page.locator('#tlTotal').fill('10000');
    await page.locator('#tlTotal').press('Enter');
    await call('animation.seek', { frame: 0 });
    await c('store-state');
    await call('animation.play');
    await page.waitForFunction(
      async id => (await frameAI.call('plugins.command', { id, operation: 'status' })).steps > 0,
      h
    );
    await page.locator('[data-plugin-action-button="restore-state"]').click();
    check('Restore keeps a running world running', (await c('status')).playing);
    await call('animation.pause');
    await c('restore-state');
    check('Restore keeps a paused world paused', !(await c('status')).playing);

    await call('animation.play');
    await call('animation.pause');
    await c('select-atoms', { ids: [1] });
    await call('view.set', { index: 1, focus: h });
    await call('diagnostics.frame', { frames: 2 });
    const untouched = (await call('view.project', { id: h, point: [20, 0, 0] })).screen;
    const readPixel = () => page.evaluate(async p => {
      await frameEngine.draw(true);
      const r = frameEngine.renderer, d = r.device;
      const rect = document.querySelector('#frame-engine-canvas').getBoundingClientRect();
      const b = d.createBuffer({ size: 256, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });
      const e = d.createCommandEncoder();
      e.copyTextureToBuffer(
        {
          texture: r.cachedColor,
          origin: [Math.floor((p[0] - rect.left) * r.width / rect.width), Math.floor((p[1] - rect.top) * r.height / rect.height)],
        },
        { buffer: b, bytesPerRow: 256 },
        [1, 1]
      );
      d.queue.submit([e.finish()]);
      await b.mapAsync(GPUMapMode.READ);
      const color = Array.from(new Uint8Array(b.getMappedRange()).subarray(0, 4));
      b.unmap();
      b.destroy();
      return color;
    }, untouched);

    for (const mode of ['Element', 'Force', 'Charge']) {
      await c('settings', { Color: mode });
      await call('diagnostics.frame', { frames: 2 });
      const reference = await readPixel();
      const handle = await page.evaluate(() => frameEngine.gizmoState.handles.find(x => x.part === 'move0').suggested);
      const samples = [];
      await page.mouse.move(...handle);
      await page.mouse.down();
      for (let i = 1; i <= 8; i++) {
        await page.mouse.move(handle[0] + i * 5, handle[1]);
        samples.push(await readPixel());
      }
      await page.mouse.up();
      await c('status');
      check(
        `Untouched atoms remain rendered throughout post-Play ${mode} gizmo drag`,
        Math.max(...reference.slice(0, 3)) > 80 && samples.every(col => col.every((v, i) => Math.abs(v - reference[i]) < 3)),
        { reference, samples }
      );
    }
    await c('settings', { Color: 'Element' });

    const row = await c('create-selection', { tag: 'Selection', ids: [1, 2, 3], name: 'Group material' });
    await call('scene.update', { id: row.hash, parent: '' });
    const scene = await call('scene.inspect');
    const group = scene.objects.find(n => n.hash === row.hash);
    const instances = scene.objects.filter(n => n.parent === row.hash && n.type === 'instance');
    check(
      'Detached atoms inherit one group material',
      group.tags.filter(t => t.kind === 'material').length === 1 &&
        instances.length === 3 &&
        instances.every(n => !n.tags.some(t => t.kind === 'material')),
      { group, instances }
    );

    await c('create-atoms', { atoms: [{ species: 6, position: [0, 0, 0] }, { species: 8, position: [8, 0, 0] }] });
    const mixed = await c('create-selection', {
      tag: 'Selection',
      ids: (await c('inspect')).atoms.map(at => at.id),
      name: 'Mixed detached colors',
    });
    await call('scene.update', { id: mixed.hash, parent: '' });
    const mixedScene = await call('scene.inspect');
    const batches = mixedScene.objects.filter(n => n.parent === mixed.hash && n.type === 'group');
    check(
      'Mixed detached elements use colored subgroups without atom materials',
      batches.length === 2 &&
        batches.every(n => n.tags.filter(t => t.kind === 'material').length === 1) &&
        mixedScene.objects.filter(n => batches.some(b => n.parent === b.hash) && n.type === 'instance').every(n => !n.tags.length),
      batches
    );
    await call('scene.delete', { ids: [h, row.hash, mixed.hash] });
    return { pass: true, checks, timings };
  } catch (error) {
    return { pass: false, checks, timings, error: error.stack };
  }
}

async function motionChecks(page) {
  const checks = [], timings = [];
  const call = (n, a = {}) => page.evaluate(([name, args]) => frameAI.call(name, args), [n, a]);
  const check = (name, pass, detail) => {
    checks.push({ name: 'Atomic motion: ' + name, pass: !!pass, detail });
    if (!pass) throw Error(name + JSON.stringify(detail));
  };
  try {
    const h = (await call('plugins.create', { plugin: 'atomic' })).hash;
    const c = (operation, args = {}) => call('plugins.command', { id: h, operation, args });
    check(
      'Default time scale is 60 fs/s with no per-world FPS',
      (await page.locator('[data-field="Time scale"]').inputValue()) === '60' &&
        !(await page.locator('[data-field="Target FPS"]').count())
    );
    await c('create-atoms', {
      atoms: [
        { species: 6, position: [0, 0, 0] },
        { species: 6, position: [0, 3, 0] },
        { species: 6, position: [10, 0, 0] },
      ],
    });
    await call('view.set', { index: 1, single: true, focus: h, shading: 'solid' });
    await call('diagnostics.frame', { frames: 3 });
    const p = (await call('view.project', { id: h, point: [0, 3, 0] })).screen;
    const t = performance.now();
    await page.keyboard.down('Alt');
    await page.mouse.move(p[0] - 15, p[1] - 15);
    await page.mouse.down();
    await page.mouse.move(p[0] + 15, p[1] + 15, { steps: 5 });
    await page.mouse.up();
    await page.keyboard.up('Alt');
    const status = await c('status');
    timings.push({ name: 'Occluded atom marquee', ms: performance.now() - t, limit: 3000 });
    check('Marquee includes atoms hidden behind other atoms', status.selectedCount === 2, status);

    await call('scene.select', { ids: [h] });
    await call('view.set', { index: 0, single: true, focus: h });
    await call('diagnostics.frame', { frames: 2 });
    const point = (await call('view.project', { id: h, point: [10, 0, 0] })).screen;
    const navStart = performance.now();
    const picked = await call('view.pick', { x: point[0], y: point[1] });
    timings.push({ name: 'Atomic surface navigation query', ms: performance.now() - navStart, limit: 1000 });
    check('Navigation query latency', performance.now() - navStart < 1000);
    check(
      'Navigation finds plugin atom world coordinates',
      Math.hypot(...picked.point.map((v, k) => v - [10, 0, 0][k])) < 0.7 &&
        Math.hypot(...(await call('view.project', { id: h, point: picked.point })).screen.map((v, k) => v - point[k])) < 0.1,
      picked
    );
    await call('scene.delete', { ids: [h] });

    const h2 = (await call('plugins.create', { plugin: 'atomic' })).hash;
    const d = (operation, args = {}) => call('plugins.command', { id: h2, operation, args });
    await d('create-atoms', {
      atoms: [{ species: 6, position: [0, 0, 0] }, { species: 6, position: [1.42, 0, 0] }],
    });
    await d('settings', { Temperature: -273.15, Damping: 0 });
    const grip = await d('create-selection', { tag: 'Fixed', ids: [1], name: 'Driven atom' });
    await d('store-state');
    await d('step', { timeFs: 10 });
    const baseline = await d('inspect', { runtime: true });
    await d('restore-state');
    await call('animation.key', { id: grip.hash, path: 'position', frame: 0, value: [0, 0, 0], interpolation: 'hard' });
    await call('animation.key', { id: grip.hash, path: 'position', frame: 10, value: [-0.2, 0, 0], interpolation: 'hard' });
    await call('animation.seek', { frame: 10 });
    await d('step', { timeFs: 10 });
    const pulled = await d('inspect', { runtime: true });
    check(
      'Animated Fixed atom changes the physical response of its mobile neighbor',
      Math.abs(pulled.atoms[1].position[0] - baseline.atoms[1].position[0]) > 0.001,
      { baseline: baseline.atoms, pulled: pulled.atoms }
    );
    await call('scene.delete', { ids: [h2] });
    await call('animation.seek', { frame: 0 });
    return { pass: true, checks, timings };
  } catch (error) {
    return { pass: false, checks, timings, error: error.stack };
  }
}

async function autotuneChecks(page) {
  const checks = [], timings = [];
  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const check = (name, pass, detail) => {
    checks.push({ name: 'Atomic autotune: ' + name, pass: !!pass, detail });
    if (!pass) throw Error(`${name}: ${JSON.stringify(detail)}`);
  };
  try {
    const fcc = [[0, 0, 0], [0, 0.5, 0.5], [0.5, 0, 0.5], [0.5, 0.5, 0]];
    const basis = [...fcc, ...fcc.map(p => p.map(v => v + 0.25))], cluster = [];
    for (let z = 0; z < 3; z++) {
      for (let y = 0; y < 3; y++) {
        for (let x = 0; x < 3; x++) {
          for (const p of basis) {
            cluster.push({ species: 6, position: p.map((v, k) => (v + [x, y, z][k]) * 3.567) });
          }
        }
      }
    }
    const reference = (await call('plugins.create', { plugin: 'atomic' })).hash;
    const c = (id, operation, args = {}) => call('plugins.command', { id, operation, args });
    await c(reference, 'settings', { Temperature: -273.15, Damping: 0 });
    await c(reference, 'create-atoms', { atoms: cluster });
    const expected = await c(reference, 'inspect', { count: 216, forces: true });
    await call('scene.delete', { ids: [reference] });

    const h = (await call('plugins.create', { plugin: 'atomic' })).hash, atoms = [];
    for (let z = 0; z < 2; z++) {
      for (let y = 0; y < 4; y++) {
        for (let x = 0; x < 5; x++) {
          for (const a of cluster) {
            atoms.push({ species: 6, position: a.position.map((v, k) => v + 16 * [x, y, z][k]) });
          }
        }
      }
    }
    await c(h, 'settings', { Temperature: -273.15, Damping: 0 });
    await c(h, 'create-atoms', { atoms });
    const fixedIds = Array.from({ length: 216 }, (_, i) => i + 217);
    const velocityIds = Array.from({ length: 216 }, (_, i) => i + 649);
    await c(h, 'create-selection', { tag: 'Fixed', ids: fixedIds, name: 'Fixed replica' });
    const force = await c(h, 'create-selection', { tag: 'Force', ids: [433], name: 'Loaded replica' });
    const velocity = await c(h, 'create-selection', { tag: 'Velocity', ids: velocityIds, name: 'Moving replica' });
    await c(h, 'selection', { selection: force.hash, params: { 'Force x': 0.02 } });
    await c(h, 'selection', { selection: velocity.hash, params: { 'Velocity x': 0.03 } });

    const begin = performance.now();
    const actual = await c(h, 'inspect', { count: 216, forces: true });
    const state = await c(h, 'status');
    timings.push({ name: '8640-atom cold initialization and tuning', ms: performance.now() - begin, limit: 15000 });
    check(
      'Large world has measured serial/cooperative profiles',
      state.atoms === 8640 &&
        ['descriptors', 'directedForces', 'gatherForces'].every(k =>
          state.kernelProfiles?.[k]?.serial?.length === 2 &&
          state.kernelProfiles[k].cooperative.length === 2 &&
          [...state.kernelProfiles[k].serial, ...state.kernelProfiles[k].cooperative].every(v => Number.isFinite(v) && v >= 0)
        ),
      state.kernelModes
    );

    const forceError = Math.max(
      ...actual.atoms.flatMap((at, i) =>
        at.force.map((v, k) => Math.abs(v - expected.atoms[i].force[k]) / Math.max(1, Math.abs(expected.atoms[i].force[k])))
      )
    );
    const energyError = Math.max(
      ...actual.atoms.map((at, i) => Math.abs(at.energy - expected.atoms[i].energy) / Math.max(1, Math.abs(expected.atoms[i].energy)))
    );
    check('Tuned replicas match the independent serial world', forceError < 0.002 && energyError < 0.001, { forceError, energyError });

    const fixedBefore = await c(h, 'inspect', { offset: 216, count: 216, runtime: true, forces: true });
    const loaded = await c(h, 'inspect', { offset: 432, count: 1, forces: true });
    check(
      'External force survives tuned gathering',
      Math.abs(loaded.atoms[0].force[0] - expected.atoms[0].force[0] - 0.02) < 0.002,
      loaded.atoms[0].force
    );

    const t = performance.now();
    await c(h, 'step', { timeFs: 0.5 });
    timings.push({ name: '8640-atom tuned exact interval', ms: performance.now() - t, limit: 1000 });
    const mobile = await c(h, 'inspect', { count: 216, runtime: true });
    const fixedAfter = await c(h, 'inspect', { offset: 216, count: 216, runtime: true });
    const moving = await c(h, 'inspect', { offset: 648, count: 216, runtime: true });
    check(
      'Fixed atoms retain their centers with tuned kernels',
      fixedAfter.atoms.every((at, i) => at.position.every((v, k) => v === fixedBefore.atoms[i].position[k]))
    );
    const velocityError = Math.max(
      ...moving.atoms.map((at, i) => Math.abs(at.position[0] - 48 - mobile.atoms[i].position[0] - 0.015))
    );
    check('Uniform Velocity remains physical with tuned kernels', velocityError < 0.0002, { velocityError });

    const metadata = await call('plugins.describe', { plugin: 'atomic' });
    check(
      'Atomic has no independent playback operations',
      !metadata.operations.some(o => ['play', 'pause', 'toggle-play'].includes(o.id))
    );
    await call('scene.select', { ids: [h] });
    await call('animation.seek', { frame: 0 });
    await call('animation.play');
    await page.waitForFunction(() => document.querySelector('#tlCur').value !== '0');

    const invalidStart = performance.now();
    let invalid = false;
    try {
      await call('animation.pause', { unexpected: true });
    } catch {
      invalid = true;
    }
    check(
      'Invalid Pause arguments do not stop playback',
      invalid && performance.now() - invalidStart < 100 && (await page.locator('#tlPlay').getAttribute('aria-pressed')) === 'true'
    );
    const pauseStart = performance.now();
    await page.locator('#tlPlay').click();
    await call('animation.pause');
    const paused = await c(h, 'status'), pauseMs = performance.now() - pauseStart;
    timings.push({ name: 'Native timeline Pause drains the current compute frame', ms: pauseMs, limit: 1000 });
    check('Native timeline Pause prevents continued computation', !paused.playing && pauseMs < 1000, { pauseMs });

    const fast = await c(h, 'status');
    check(
      'Queued GPU work remains bounded for the measured step cost',
      fast.packetBudgetMs === 8 && fast.maxQueuedPackets === ((fast.simulationMs || 0) > 1000 / 60 ? 8 : 2),
      fast
    );
    await call('scene.delete', { ids: [h] });
    return { pass: true, checks, timings };
  } catch (error) {
    return { pass: false, checks, timings, error: error.stack };
  }
}

async function timelineChecks(page) {
  const checks = [], timings = [];
  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const check = (name, pass, detail) => {
    checks.push({ name: 'Atomic timeline: ' + name, pass: !!pass, detail });
    if (!pass) throw Error(`${name}: ${JSON.stringify(detail)}`);
  };
  const c = (id, operation, args = {}) => call('plugins.command', { id, operation, args });
  const create = async (name, scale) => {
    const a = await call('plugins.create', { plugin: 'atomic' });
    await call('scene.update', { id: a.hash, name });
    await c(a.hash, 'settings', { Temperature: -273.15, Damping: 0, 'Time scale': scale });
    await c(a.hash, 'create-atoms', { atoms: [{ species: 6, position: [0, 0, 0] }] });
    return a;
  };
  const run = async frames => {
    const start = (await call('animation.inspect')).frame;
    await page.locator('#tlPlay').click();
    await page.waitForFunction(target => +document.querySelector('#tlCur').value >= target, start + frames);
    await page.locator('#tlPlay').click();
    return call('animation.pause');
  };
  try {
    await call('animation.pause');
    const old = (await call('scene.inspect')).objects.filter(n => !n.parent).map(n => n.hash);
    if (old.length) await call('scene.delete', { ids: old });

    const a = await create('Fast world', 120);
    const b = await create('Slow world', 30);
    const zero = await create('Zero time', 0);
    await call('animation.seek', { frame: 0 });
    const launch = await c(a.hash, 'create-selection', { tag: 'Velocity', ids: [1], name: 'Initial velocity' });
    await c(a.hash, 'selection', { selection: launch.hash, params: { 'Velocity x': 0.02 } });
    await c(a.hash, 'store-state');

    await call('scene.select', { ids: [a.hash] });
    check(
      'Atomic exposes only Time scale, no Play or FPS controls',
      (await page.locator('[data-field="Time scale"]').inputValue()) === '120' &&
        !(await page.locator('[data-field="Target FPS"],[data-field="Fixed Time"],[data-plugin-action-button="toggle-play"]').count())
    );
    const t = performance.now(), paused = await run(3), elapsed = performance.now() - t;
    const sa = await c(a.hash, 'status'), sb = await c(b.hash, 'status'), sz = await c(zero.hash, 'status');
    timings.push({ name: 'Shared timeline completes three multi-world frames', ms: elapsed, limit: 10000 });
    check(
      'Different Time scales advance exact independent intervals on the same frames',
      Math.abs(sa.timeFs - paused.frame * 2) < 1e-10 &&
        Math.abs(sb.timeFs - paused.frame * 0.5) < 1e-10 &&
        sz.timeFs === 0 && sz.residentBytes < 1000000,
      { paused, sa, sb, sz }
    );
    check(
      'Heavy playback slows the timeline without skipping physical frames',
      paused.fps === 60 && paused.speed > 0 && paused.speed <= 1 &&
        sa.steps >= paused.frame * 4 && elapsed >= paused.frame * 1000 / 60 - 20,
      { elapsed, paused, steps: sa.steps }
    );

    const objects = (await call('scene.inspect')).objects, arow = objects.find(n => n.hash === a.hash);
    await page.locator(`#row-${arow.id} [data-action="enabled"]`).click();
    const frozen = (await c(a.hash, 'inspect', { runtime: true })).atoms[0];
    await run(2);
    check(
      'Disabled Atomic stays visible, freezes its clock and preserves velocity',
      !(await c(a.hash, 'status')).playing &&
        (await c(a.hash, 'status')).timeFs === sa.timeFs &&
        (await c(a.hash, 'visualization')).colors[0][3] > 0 &&
        JSON.stringify((await c(a.hash, 'inspect', { runtime: true })).atoms[0]) === JSON.stringify(frozen)
    );

    const child = await call('scene.create', { type: 'cube', parent: a.hash, name: 'Ordinary nested geometry' });
    await call('diagnostics.frame', { frames: 2 });
    check(
      'Disabling Atomic keeps ordinary nested geometry rendered',
      await page.evaluate(id => frameEngine.scene.meshes.some(m => m.hashId === id && m.frameVisible), child.hash)
    );
    await call('scene.update', { id: zero.hash, enabled: false });
    await c(zero.hash, 'settings', { Color: 'Force' });
    check('Disabled color visualization does not initialize the NEP solver', (await c(zero.hash, 'status')).residentBytes < 1000000);
    await c(zero.hash, 'settings', { Color: 'Element' });

    await page.locator(`#row-${arow.id} [data-action="enabled"]`).click();
    await call('scene.update', { id: a.hash, visible: false });
    const beforeHidden = await c(a.hash, 'status');
    await run(1);
    check('Hidden Atomic continues physical calculation', (await c(a.hash, 'status')).timeFs > beforeHidden.timeFs);
    await call('scene.update', { id: a.hash, visible: true });

    await call('scene.delete', { ids: [a.hash, b.hash, zero.hash] });
    const d = await create('Constraint switches', 60), h = d.hash;
    const fixed = await c(h, 'create-selection', { tag: 'Fixed', ids: [1], name: 'Clamp' });
    const force = await c(h, 'create-selection', { tag: 'Force', ids: [1], name: 'Load' });
    const velocity = await c(h, 'create-selection', { tag: 'Velocity', ids: [1], name: 'Launch' });
    const group = await c(h, 'create-selection', { tag: 'Selection', ids: [1], name: 'Material membership' });
    await c(h, 'selection', { selection: force.hash, params: { 'Force x': 1 } });
    await c(h, 'selection', { selection: velocity.hash, params: { 'Velocity x': 0.02 } });
    await c(h, 'store-state');

    const rows = (await call('scene.inspect')).objects, physical = [h, fixed.hash, force.hash, velocity.hash];
    check(
      'Green controls exist only for the world and physical selections',
      rows.filter(n => physical.includes(n.hash)).length === 4 &&
        (await Promise.all(rows.filter(n => physical.includes(n.hash)).map(n => page.locator(`#row-${n.id} [data-action="enabled"]`).count()))).every(n => n === 1) &&
        (await Promise.all(rows.filter(n => n.hash === group.hash || n.type === 'atomic_element').map(n => page.locator(`#row-${n.id} [data-action="enabled"]`).count()))).every(n => n === 0)
    );
    await c(h, 'step', { timeFs: 1 });
    check('Enabled Fixed retains its center', Math.abs((await c(h, 'inspect')).atoms[0].position[0]) < 1e-7);

    await call('scene.update', { id: fixed.hash, enabled: false });
    await call('scene.update', { id: force.hash, visible: false });
    await c(h, 'step', { timeFs: 3 });
    const free = (await c(h, 'inspect', { runtime: true, forces: true })).atoms[0];
    check('Hidden Force still accelerates a released Fixed atom', free.position[0] > 0 && free.velocity[0] > 0, free);

    await call('scene.update', { id: fixed.hash, enabled: true });
    const reattached = (await c(h, 'inspect')).atoms[0];
    await c(h, 'step', { timeFs: 1 });
    const held = (await c(h, 'inspect')).atoms[0];
    check(
      'Re-enabling Fixed anchors the current position without jumping',
      Math.abs(reattached.position[0] - free.position[0]) < 1e-6 && Math.abs(held.position[0] - free.position[0]) < 1e-6,
      { free, reattached, held }
    );

    const matrix = (await call('scene.inspect')).objects.find(n => n.hash === fixed.hash).worldMatrix;
    await call('animation.key', { id: fixed.hash, path: 'position', frame: 0, value: matrix.slice(12, 15), interpolation: 'hard' });
    await call('animation.key', { id: fixed.hash, path: 'position', frame: 10, value: [matrix[12] + 0.25, matrix[13], matrix[14]], interpolation: 'hard' });
    await call('animation.seek', { frame: 10 });
    check(
      'Reattached clamp follows subsequent animation from the new anchor',
      Math.abs((await c(h, 'inspect')).atoms[0].position[0] - held.position[0] - 0.25) < 1e-5
    );

    const anchoredSave = await call('scene.export', { includeData: true });
    const anchoredPosition = (await c(h, 'inspect')).atoms[0].position;
    await call('scene.open', { base64: anchoredSave.base64, name: 'reattached-fixed.hash' });
    check(
      'Reattached Fixed reference survives HASH without a jump',
      (await c(h, 'inspect')).atoms[0].position.every((v, k) => Math.abs(v - anchoredPosition[k]) < 1e-5)
    );

    await call('scene.update', { id: fixed.hash, enabled: false });
    await call('scene.update', { id: force.hash, enabled: false, visible: true });
    await c(h, 'step', { timeFs: 1 });
    const coasting = (await c(h, 'inspect', { runtime: true })).atoms[0];
    await c(h, 'step', { timeFs: 1 });
    check(
      'Disabling Force preserves acquired velocity',
      Math.abs((await c(h, 'inspect', { runtime: true })).atoms[0].velocity[0] - coasting.velocity[0]) < 1e-7
    );

    await call('scene.update', { id: velocity.hash, enabled: false });
    await c(h, 'restore-state');
    await c(h, 'step', { timeFs: 1 });
    check('Disabled Velocity is omitted on initialization', (await c(h, 'inspect', { runtime: true })).atoms[0].velocity.every(v => v === 0));
    await call('scene.update', { id: velocity.hash, enabled: true });
    await c(h, 'step', { timeFs: 1 });
    check('Re-enabling Velocity never injects another impulse', (await c(h, 'inspect', { runtime: true })).atoms[0].velocity.every(v => v === 0));
    await c(h, 'restore-state');
    await c(h, 'step', { timeFs: 1 });
    check(
      'Velocity participates in the next explicit initialization',
      Math.abs((await c(h, 'inspect', { runtime: true })).atoms[0].velocity[0] - 0.02) < 1e-7
    );

    await call('scene.update', { id: group.hash, visible: false });
    check('Red membership control hides atoms without disabling physics', (await c(h, 'visualization')).colors[0][3] === 0);
    await call('scene.update', { id: group.hash, visible: true });

    await call('scene.delete', { ids: [h] });
    const e = await create('Export world', 120), eh = e.hash;
    const ev = await c(eh, 'create-selection', { tag: 'Velocity', ids: [1] });
    await c(eh, 'selection', { selection: ev.hash, params: { 'Velocity x': 0.02 } });
    await c(eh, 'store-state');
    await call('view.set', { index: 0, single: true, focus: eh });
    const cam = await call('scene.create', {
      type: 'render',
      params: { renderer: 'Viewport', 'resolution x': 160, 'resolution y': 120, realtime: 'off' },
    });
    await call('scene.select', { ids: [cam.hash] });
    check(
      'Camera offers View, Image and Video with fixed FOV and frame rate',
      (await page.locator('#frameRenderToggle,#frameRenderImage,#frameRenderVideo').count()) === 3 &&
        !(await page.locator('[data-field="fov"],[data-field="fps"]').count())
    );

    const tExport = performance.now();
    const video = await call('render.export', { kind: 'video', start: 2, end: 4, download: false });
    const state = await c(eh, 'status');
    const atom = (await c(eh, 'inspect', { runtime: true })).atoms[0];
    timings.push({ name: 'Three 60 fps output frames with physical preroll', ms: performance.now() - tExport, limit: 15000 });
    check(
      'Export computes preroll and encodes every requested frame at 60 fps',
      video.frames === 3 && video.fps === 60 && state.timeFs === 8 && Math.abs(atom.position[0] - 0.16) < 1e-5,
      { video, state, atom }
    );
    const still = await call('render.export', { kind: 'image', download: false });
    check('Still output does not consume another physical interval', still.bytes > 100 && (await c(eh, 'status')).timeFs === 8);

    const again = await call('render.export', { kind: 'video', start: 0, end: 4, download: false });
    check(
      'Repeated export resets physics and starts frame zero without advancing',
      again.frames === 5 && (await c(eh, 'status')).timeFs === 8 &&
        Math.abs((await c(eh, 'inspect')).atoms[0].position[0] - 0.16) < 1e-5
    );

    const saved = await call('scene.export', { includeData: true });
    const expectedTimeline = await call('animation.inspect');
    const fresh = await page.context().newPage(), freshErrors = [];
    try {
      fresh.on('pageerror', err => freshErrors.push(err.message));
      await fresh.goto(page.url());
      await fresh.waitForFunction(() => window.frameAI && document.querySelector('#frame-engine-canvas')?.dataset.ready === 'true');
      await fresh.evaluate(() => {
        window.__freshGPU = [];
        frameEngine.renderer.device.addEventListener('uncapturederror', ev => __freshGPU.push(ev.error.message));
      });
      await fresh.evaluate(base64 => frameAI.call('scene.open', { name: 'fresh-timeline.hash', base64 }), saved.base64);
      const imported = await fresh.evaluate(() => frameAI.call('animation.inspect'));
      check(
        'Fresh HASH opening preserves frame and range independently of prior editor state',
        imported.frame === expectedTimeline.frame &&
          imported.total === expectedTimeline.total &&
          Number(await fresh.locator('#tlTotal').inputValue()) === imported.total &&
          imported.fps === 60 &&
          !freshErrors.length &&
          !(await fresh.evaluate(() => __freshGPU)).length,
        { expectedTimeline, imported, freshErrors }
      );
    } finally {
      await fresh.close();
    }
    await call('scene.open', { base64: saved.base64, name: 'timeline-60.hash' });
    check(
      'Time scale persists through native HASH',
      (await call('scene.inspect')).objects.find(n => n.hash === eh).params['Time scale'] === 120 &&
        (await call('animation.inspect')).fps === 60
    );

    await call('scene.delete', { ids: (await call('scene.inspect')).objects.filter(n => !n.parent).map(n => n.hash) });
    await call('animation.seek', { frame: 0 });
    return { pass: true, checks, timings };
  } catch (error) {
    await call('animation.pause').catch(() => {});
    return { pass: false, checks, timings, error: error.stack };
  }
}

export async function lineOcclusionChecks(page, { capture = null } = {}) {
  const checks = [], cases = [], timings = [];
  const call = (n, a = {}) => page.evaluate(([name, args]) => frameAI.call(name, args), [n, a]);
  const check = (name, pass, detail) => {
    checks.push({ name: 'Atomic lines: ' + name, pass: !!pass, detail });
    assert.ok(pass, `${name}: ${JSON.stringify(detail)}`);
  };
  const colors = async point => {
    const p = (await call('view.project', { point })).screen, points = [];
    for (let y = -3; y <= 3; y++) {
      for (let x = -3; x <= 3; x++) points.push([p[0] + x, p[1] + y]);
    }
    const r = await call('diagnostics.pixels', { points });
    return {
      point,
      screen: p,
      cyan: r.colors.filter(c => [46, 90, 106].every((v, k) => Math.abs(c[k] - v) <= 2)).length,
      colors: [...new Map(r.colors.map(c => [c.join(), c])).values()],
    };
  };
  const observe = async index => ({
    front: await colors(index === 0 ? [0, 0.1, -2] : [0, -0.1, 2]),
    rear: await colors(index === 0 ? [0, -0.1, 2] : [0, 0.1, -2]),
  });
  const start = performance.now();
  try {
    await call('scene.new');
    await call('view.set', { index: 2, single: true, mode: 'object', shading: 'solid-isoparms' });
    const atom = await call('plugins.create', { plugin: 'atomic' });
    await call('plugins.command', {
      id: atom.hash,
      operation: 'create-atoms',
      args: { atoms: [{ species: 6, position: [0, 0, 0] }] },
    });
    const spline = await call('scene.create', { type: 'spline' });
    const data = await page.evaluate(() => {
      const K = FrameSpline.K(), d = K.createSplineData();
      for (const [y, z] of [[0.1, -2], [-0.1, 2]]) {
        const q = K.addSplineSequence(d, false);
        const a = K.addSplineVertex(d, [-1.2, y, z]), b = K.addSplineVertex(d, [1.2, y, z]);
        K.addSplineSegment(d, q, a, b);
      }
      return d;
    });
    await call('spline.replace', { id: spline.hash, data });
    await call('scene.select', { ids: [] });
    await page.mouse.move(5, 5);

    for (const index of [0, 2]) {
      for (const shading of ['solid-isoparms', 'solid-wire', 'solid']) {
        const label = `${index === 0 ? 'Perspective' : 'Right'} ${shading}`;
        await call('view.set', { index, single: true, mode: 'object', shading, focus: atom.hash });
        if (index === 0) await call('view.set', { camera: [0, 0, 1, 0, 0, 0, 0, 0, 0, 0, -8, 8] });
        await call('diagnostics.frame', { frames: 2 });
        const row = { label, withAtom: await observe(index) };
        cases.push(row);
        if (capture && shading === 'solid-isoparms') await capture(index === 0 ? 'perspective' : 'right');
        await call('scene.update', { id: atom.hash, visible: false });
        row.withoutAtom = await observe(index);
        check(`${label} both probes are visible without atom`, row.withoutAtom.front.cyan > 0 && row.withoutAtom.rear.cyan > 0, row.withoutAtom);
        await call('scene.update', { id: spline.hash, visible: false });
        row.empty = await observe(index);
        await call('scene.update', { id: atom.hash, visible: true });
        row.atomOnly = await observe(index);
        check(
          `${label} atom covers both probe locations`,
          ['front', 'rear'].every(k =>
            row.atomOnly[k].cyan === 0 &&
            row.atomOnly[k].colors.every(c => !row.empty[k].colors.some(b => c.join() === b.join()))
          ),
          row.atomOnly
        );
        await call('scene.update', { id: spline.hash, visible: true });
        row.repeat = await observe(index);
        check(`${label} front line stays visible`, row.withAtom.front.cyan > 0 && row.repeat.front.cyan > 0, { first: row.withAtom.front, repeat: row.repeat.front });
        check(`${label} rear line stays hidden`, row.withAtom.rear.cyan === 0 && row.repeat.rear.cyan === 0, { first: row.withAtom.rear, repeat: row.repeat.rear });
      }
    }
    const frames = await call('diagnostics.frame', { frames: 5 });
    check('CPU/GPU frame budgets', frames.timestampQueries && frames.frames.every(f => f.cpuMs < 50 && f.gpuMs < 100), frames);
    const ms = performance.now() - start;
    timings.push({ name: 'Atomic six line-occlusion cases', ms, limit: 20000 });
    check('completed fixture latency', ms < 20000, { ms });
    await call('scene.new');
    return { pass: true, checks, cases, timings };
  } catch (error) {
    return { pass: false, checks, cases, timings, error: error.stack };
  }
}

export async function pluginChecks(page) {
  const { checks, timings, call, check, timed, clearRoots } = makeHarness(page);
  try {
    await clearRoots();
    const a = await timed('cold native creation', 10000, () => call('plugins.create', { plugin: 'atomic' }));
    const h = a.hash;
    const cmd = (op, args = {}, hash = h) => call('plugins.command', { id: hash, operation: op, args });

    await page.locator('#tabAttributes').click();
    const attributeLabels = await page.locator('#attrContent .attr-lab').allTextContents();
    const confinementIndex = attributeLabels.findIndex(label => label.startsWith('Confinement'));
    check(
      'Confinement appears immediately before Color in native Attributes',
      confinementIndex >= 0 && attributeLabels[confinementIndex + 1] === 'Color',
      attributeLabels
    );
    await cmd('elements');
    await call('diagnostics.frame', { frames: 2 });
    const palette = page.locator('#frame-plugin-overlay-atomic');
    check('all 75 supported elements appear in viewport table', (await palette.locator('button').count()) === 75);
    check('periodic table has no background', await palette.evaluate(el => getComputedStyle(el).backgroundColor === 'rgba(0, 0, 0, 0)'));

    const icon = await page.locator('[data-plugin="atomic"] img').evaluate(async el => {
      await el.decode();
      const svg = await (await fetch(el.src)).text();
      return {
        width: el.naturalWidth,
        height: el.naturalHeight,
        css: getComputedStyle(el).transform,
        thin: svg.includes('stroke-width="1"'),
        scaled: /scale\(/.test(svg),
      };
    });
    check(
      'atomic artwork is native 32px with thinner unscaled strokes',
      icon.width === 32 && icon.height === 32 && icon.css === 'none' && icon.thin && !icon.scaled,
      icon
    );

    await timed('create molecule', 10000, () => cmd('create-molecule', { name: 'water' }));
    const initial = await cmd('inspect', { runtime: true });
    check(
      'water has one oxygen and two hydrogens',
      initial.total === 3 && initial.atoms.map(at => at.species).join() === '8,1,1',
      initial
    );

    await page.locator('[data-field="Color"][data-value="Force"]').click();
    await call('diagnostics.frame', { frames: 2 });
    const forceView = await cmd('status');
    check(
      'native Force color initializes physical forces without advancing time',
      forceView.residentBytes > 100000 && forceView.timeFs === 0 && forceView.steps === 0,
      forceView
    );
    await page.locator('[data-field="Color"][data-value="Charge"]').click();
    await call('diagnostics.frame', { frames: 2 });
    const chargeView = await cmd('status');
    check(
      'native Charge color computes the r47 diagnostic while paused',
      chargeView.charge?.status === 'ready' && chargeView.timeFs === 0 && chargeView.charge.forcesCoupled === false,
      chargeView
    );
    await page.locator('[data-field="Color"][data-value="Element"]').click();

    await cmd('settings', { Temperature: -273.15, Damping: 0 });
    await cmd('store-state');
    const step = await timed('fixed physical interval', 10000, () => cmd('step', { timeFs: 0.73 }));
    check('fractional interval uses stable internal substeps', step.timeFs === 0.73 && step.lastSubsteps >= 3 && step.dtFs <= 0.25, step);

    await cmd('restore-state');
    const reset = await cmd('inspect', { runtime: true });
    check('restore clears velocities', reset.atoms.every(at => at.velocity.every(v => v === 0)), reset);

    await cmd('step', { timeFs: 0.73 });
    const first = await cmd('inspect', { runtime: true });
    await cmd('restore-state');
    await cmd('step', { timeFs: 0.73 });
    const second = await cmd('inspect', { runtime: true });
    check('restore reproduces deterministic trajectory', JSON.stringify(first) === JSON.stringify(second), { first, second });

    await cmd('restore-state');
    await call('scene.select', { ids: [h] });
    await call('transform.set', { channel: 'position', axis: 0, value: 12 });
    check(
      'object transform preserves atom coordinates',
      JSON.stringify((await cmd('inspect')).atoms.map(at => at.position)) === JSON.stringify(reset.atoms.map(at => at.position))
    );

    await cmd('select-atoms', { ids: [1, 2] });
    const before = await cmd('inspect', { runtime: true });
    await timed('component Coordinate Manager', 10000, () => call('transform.set', { channel: 'position', axis: 0, value: 20 }));
    const transformed = await cmd('inspect', { runtime: true });
    check(
      'component transform changes only selected positions and preserves velocity',
      transformed.atoms[0].position[0] !== before.atoms[0].position[0] &&
        JSON.stringify(transformed.atoms[2]) === JSON.stringify(before.atoms[2]) &&
        transformed.atoms.every((at, i) => JSON.stringify(at.velocity) === JSON.stringify(before.atoms[i].velocity)),
      { before, transformed }
    );

    await call('edit.history', { action: 'undo' });
    const undone = await cmd('inspect', { runtime: true });
    check(
      'component Undo restores coordinates',
      undone.atoms.every((at, i) => at.position.every((v, k) => Math.abs(v - before.atoms[i].position[k]) < 1e-6)),
      { undone, before }
    );
    await call('edit.history', { action: 'redo' });

    await cmd('restore-state');
    await cmd('select-atoms', { ids: [1] });
    const fixed = await cmd('create-selection', { tag: 'Fixed', name: 'Anchor' });
    await cmd('step', { timeFs: 0.5 });
    const anchored = await cmd('inspect');
    check(
      'Fixed atom retains its position',
      anchored.atoms[0].position.every((v, k) => Math.abs(v - reset.atoms[0].position[k]) < 1e-6),
      anchored
    );

    await call('animation.key', { id: fixed.hash, path: 'position', frame: 0, value: [0, 0, 0], interpolation: 'hard' });
    await call('animation.key', { id: fixed.hash, path: 'position', frame: 10, value: [1, 0, 0], interpolation: 'hard' });
    await call('animation.seek', { frame: 10 });
    const animated = await cmd('inspect');
    check(
      'Fixed animation updates actual atom positions',
      animated.atoms[0].position[0] > anchored.atoms[0].position[0] + 0.9,
      { animated, anchored }
    );

    await cmd('selection', { selection: fixed.hash, name: 'Renamed anchor' });
    check(
      'selection uses native Browser owner',
      (await call('scene.inspect')).objects.some(n => n.hash === fixed.hash && n.name === 'Renamed anchor' && n.parent === h)
    );

    const saved = await timed('HASH save', 10000, () => call('scene.export', { includeData: true }));
    await timed('HASH open', 10000, () => call('scene.open', { name: 'atomic-check.hash', base64: saved.base64 }));
    check(
      'independent records and selection survive HASH',
      (await cmd('inspect')).total === 3 && (await call('scene.inspect')).objects.some(n => n.hash === fixed.hash)
    );

    const copied = await call('scene.duplicate', { ids: [h] });
    const copy = copied.objects.find(n => n.type === 'atomic');
    check('whole Atomic copies with descendants', !!copy && copy.hash !== h, copied);
    const source = await cmd('inspect');
    await cmd('step', { timeFs: 0.5 }, copy.hash);
    check('independent worlds never alter one another', JSON.stringify(source) === JSON.stringify(await cmd('inspect')));

    await call('scene.select', { ids: [h] });
    await call('view.set', { index: 1, single: true, shading: 'solid', focus: h });
    await page.locator('[data-plugin-element="C"]').click();
    const rect = await page.locator('#frame-engine-canvas').boundingBox();
    await page.mouse.click(rect.x + rect.width * 0.7, rect.y + rect.height * 0.55);
    await call('scene.inspect');
    check('native element button places an atom', (await cmd('status')).atoms === 4);

    await page.keyboard.press('Escape');
    await call('animation.pause');
    await call('scene.select', { ids: [h] });
    await call('view.set', { single: false, index: 0, focus: h });
    const frames = await timed('shared viewport rendering', 10000, () => call('diagnostics.frame', { frames: 3 }));
    check('native frame diagnostics remain available', !!frames, frames);

    await clearRoots();
    const suites = [
      extendedChecks, nepChecks, nativeUIChecks, revisionChecks, feedbackChecks,
      motionChecks, autotuneChecks, timelineChecks, lineOcclusionChecks,
    ];
    for (const run of suites) {
      const r = await run(page);
      checks.push(...r.checks);
      timings.push(...r.timings);
      if (!r.pass) return { ...r, checks, timings };
    }
    return { pass: true, checks, timings };
  } catch (error) {
    return { pass: false, checks, timings, error: error.stack };
  }
}
