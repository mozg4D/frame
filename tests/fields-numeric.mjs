// Run directly for the shipped WASM field adapter. Use --headless on a rebuilt release pair.
import assert from 'node:assert/strict';
import {pathToFileURL} from 'node:url';

const next44 = 44.00000000000001;
const owner = 'a'.repeat(32), missing = 'f'.repeat(32);
const angle = 'param:crease angle';
const smoothing = 'param:smoothing', next03 = 0.030000000000000002;
const unite = 'b'.repeat(32), camera = 'c'.repeat(32);
const samples = 'param:samples', maxSamples = 0xffffffff;
const row = ({owner, field, epoch, revision}, value) => ({owner, field, epoch, revision, value});

function readErrors(id) {
  return [
    ['bad', '', 'INVALID_ARGUMENT', 'Canonical native owner hash required'],
    [missing, '', 'NOT_FOUND', 'Native owner is missing'],
    [missing, 'constructor', 'NOT_FOUND', 'Native owner is missing'],
    [missing, 'param:absent', 'NOT_FOUND', 'Native owner is missing'],
    [id, '', 'UNSUPPORTED', 'Unsupported native field'],
    [id, 'constructor', 'UNSUPPORTED', 'Unsupported native field'],
    [id, 'param:absent', 'UNSUPPORTED', 'Unsupported native field']
  ];
}

async function checkShapeCodec(definitions, FrameParameters, frameWasm) {
  const {fragment} = await import('./scene-data-runtime.mjs');
  const {shape, restore} = new Function('definitions', 'FrameParameters',
    fragment('const defaults = (type,') +
    '\nconst supported = new Set(["unite"]), special = new Set(), bakedHashes = new Set();\n' +
    fragment('function shape(n){', 'const isEditing=') +
    ';return {shape, restore};')(definitions, FrameParameters);
  for (const fast of [true, false]) for (const smoothing of [0, .03, next03, 8]) {
    const params = {resolution: 8, smoothing, optimize: 0, fast};
    const record = shape({type: 'unite', params});
    // Reopen fresh bytes. Reusing the output object hits the encoder's WeakMap.
    const bytes = frameWasm.encodeSplineShape(record);
    const decoded = frameWasm.decodeSplineShape(bytes.slice());
    const reopened = {};
    restore(reopened, decoded);
    assert.equal(reopened.params.smoothing, smoothing);
    assert.equal(reopened.params.fast, fast);
    assert.equal(reopened.uniteLegacySmoothing, undefined);
    assert.deepEqual(frameWasm.encodeSplineShape(shape(reopened)), bytes);
    if (fast && !smoothing) assert.ok(!Object.hasOwn(decoded.params, 'fast'));
  }
  // New cameras default to the scene environment. Omitted SPL1 fields mean off.
  const camera = params => frameWasm.encodeSplineShape({type: 'render', params}).slice();
  const omitted = camera({});
  assert.deepEqual(camera({environment: 'off'}), omitted);
  assert.notDeepEqual(camera({environment: 'default'}), omitted);
  for (const environment of ['off', 'default', 'image']) {
    const bytes = camera({environment}), reopened = {};
    restore(reopened, frameWasm.decodeSplineShape(bytes));
    assert.equal(reopened.params.environment, environment);
    assert.deepEqual(camera(reopened.params), bytes);
  }
  const patch = params => frameWasm.decodeSplineShape(frameWasm.encodeSplineShape({type:'spline_patch', params}).slice());
  assert.deepEqual(patch({fsubdivision:7, 'fast surface':true, 'auto lod':false}).params,
    {mode:'organic', subdivision:7, 'auto lod':false});
  assert.deepEqual(patch({fsubdivision:7, subdivision:5}).params, {subdivision:5});
  assert.deepEqual(patch({fsubdivision:0}).params, {});
  assert.throws(() => patch({fsubdivision:-1}), /subdivision/);
  const legacy = {};
  restore(legacy, {type: 'unite', params: {resolution: 8, smoothing: 10}});
  assert.equal(legacy.uniteLegacySmoothing, 10);
  assert.equal(legacy.params.smoothing, 0);
}

async function cpuFields() {
  const {authorRuntime, fragment, frameWasm} = await import('./scene-data-runtime.mjs');
  const definitions = new Function(fragment('const boltLabels =') +
    fragment('const approximation =', 'const generatorTypes =') + ';return definitions;')();
  // Mirror the editor's boot-time installation of shared field metadata.
  for (const [type, options] of Object.entries(frameWasm.nativeFieldOptions())) {
    if (definitions[type]) definitions[type][3] = options;
  }
  const params = {'crease angle': 44};
  const nodes = [{id: 'mesh', nativeHash: owner, type: 'mesh', name: 'Fold', visible: true, params}];
  nodes.push({id: 'unite', nativeHash: unite, type: 'unite', name: 'Fillet', visible: true,
    params: {resolution: 8, smoothing: 0, optimize: 0, fast: true}});
  nodes.push({id: 'camera', nativeHash: camera, type: 'render', name: 'Camera', visible: true, params: {samples: 64}});
  let commits = 0;
  const rt = authorRuntime({nodes, definitions,
    FramePlugins: {owner: () => null, referenceField: () => false, parameterPatch: (_, p) => p},
    commit(fn) { fn(); commits++; rt.FrameAuthorData.changed(); }
  });
  rt.FrameAuthorData.installed();
  const fields = rt.FrameFields;
  await checkShapeCodec(definitions, rt.FrameParameters, frameWasm);
  for (const value of [next44, 44, 44.1, 0, 180]) {
    const before = fields.read(owner, angle);
    const [after] = fields.write([row(before, value)]);
    assert.equal(after.value, value);
    assert.equal(after.revision, before.revision + 1);
    assert.deepEqual(fields.write([row(after, value)]), [after]);
    assert.throws(() => fields.write([row(before, value)]), {code: 'CONFLICT'});
    assert.throws(() => fields.write([row(fields.read(owner, 'name'), 'Rejected'), row(after, 181)]),
      {code: 'INVALID_ARGUMENT'});
    assert.equal(nodes[0].name, 'Fold');
    assert.deepEqual(fields.read(owner, angle), after);
  }
  assert.equal(commits, 5);
  for (const value of [.03, next03, 0]) {
    const before = fields.read(unite, smoothing);
    const [after] = fields.write([row(before, value)]);
    assert.equal(after.value, value);
    assert.equal(after.revision, before.revision + 1);
    assert.deepEqual(fields.write([row(after, value)]), [after]);
    assert.throws(() => fields.write([row(before, value)]), {code: 'CONFLICT'});
    const res = fields.read(unite, 'param:resolution');
    for (const bad of [-1e100, -1, 0, 8.5, 32762, 1e100]) {
      assert.throws(() => fields.write([row(after, 8), row(res, bad)]), {code: 'INVALID_ARGUMENT'});
    }
    assert.throws(() => fields.write([row(after, 8), row(res, 1e100), row(before, 0)]),
      {code: 'INVALID_ARGUMENT', message: 'Parameter outside declared range: resolution'});
    assert.throws(() => fields.write([row(before, 0), row(res, 1e100)]), {code: 'CONFLICT'});
    assert.throws(() => fields.write([row(after, -1)]), {code: 'INVALID_ARGUMENT'});
    assert.deepEqual(fields.read(unite, smoothing), after);
    assert.deepEqual(fields.write([row(res, 8)]), [res]);
  }
  for (const [hash, field, code, message] of readErrors(owner)) {
    assert.throws(() => fields.read(hash, field), {code, message});
  }
  const badRow = {owner: missing, field: ''};
  assert.throws(() => fields.readBatch([badRow]), {code: 'INVALID_ARGUMENT', message: 'Invalid field batch item'});
  assert.throws(() => fields.write([{...row(fields.read(owner, angle), 45), ...badRow}]),
    {code: 'INVALID_ARGUMENT', message: 'Invalid field write item'});
  for (const [value, availability] of [[undefined, 'missing-value'], [NaN, 'invalid-value'], ['44', 'invalid-value']]) {
    if (value === undefined) delete nodes[0].params['crease angle'];
    else nodes[0].params['crease angle'] = value;
    const field = fields.read(owner, angle);
    assert.equal(field.availability, availability);
    assert.ok(!Object.hasOwn(field, 'value'));
    assert.throws(() => fields.write([row(field, 44)]), {code: 'NOT_READY'});
  }
  for (const value of [1, 0x7fffffff, 0x80000000, maxSamples]) {
    const before = fields.read(camera, samples);
    assert.equal(before.maximum, maxSamples);
    const [after] = fields.write([row(before, value)]);
    assert.equal(after.value, value);
    assert.deepEqual(fields.write([row(after, value)]), [after]);
    assert.throws(() => fields.write([row(after, maxSamples + 1)]), {code: 'INVALID_ARGUMENT'});
  }
  assert.equal(commits, 12);
  console.log('PASS G16-01/02/03, G12-03 and G9-01, PWA field adapter, shipped WASM, exact repeats and CAS');
}

async function checkHistory(call, undo, redo) {
  const status = await call('edit.history', {action: 'status'});
  assert.deepEqual([status.undoDepth, status.redoDepth], [undo, redo]);
}

async function checkAngle(call, id, value) {
  const read = await call('fields.read', {owner: id, field: angle});
  assert.equal(read.value, value);
  const scene = await call('scene.inspect');
  assert.equal(scene.objects.find(o => o.hash === id).params['crease angle'], value);
  const mesh = await call('mesh.inspect', {id, topology: true});
  assert.equal(mesh.topology.angle, value);
  const normals = await call('diagnostics.normals', {id, corners: [0, 4]});
  const [a, b] = normals.cornerSamples ?? normals.samples.map(s => s.normal);
  const dot = a.reduce((sum, x, i) => sum + x * b[i], 0);
  assert.ok(value < 90 ? Math.abs(dot) < .001 : dot > .999, '90 degree fold, corner normal dot ' + dot);
  return read;
}

async function angleCases(call) {
  await call('scene.new');
  const {hash: id} = await call('mesh.create', {name: 'Fold', creaseAngle: 44.1,
    vertices: [0,0,0, 100,0,0, 0,100,0, 0,0,100], indices: [0,1,2, 1,0,3]});
  const history = action => call('edit.history', {action});
  const write = (...writes) => call('fields.write', {writes});
  await checkAngle(call, id, 44.1);
  await call('scene.update', {id, params: {'crease angle': 44}});
  await history('clear');
  const initial = await checkAngle(call, id, 44);
  const [changed] = await write(row(initial, next44));
  assert.equal(changed.value, next44);
  assert.equal(changed.revision, initial.revision + 1);
  await checkAngle(call, id, next44);
  await history('undo');
  const fresh = await checkAngle(call, id, 44);
  await assert.rejects(write(row(initial, 30)), {code: 'CONFLICT'});
  for (const [owner, field, code, message] of readErrors(id)) {
    await assert.rejects(call('fields.read', {owner, field}), {code, message});
  }
  const badRow = {owner: missing, field: ''};
  await assert.rejects(call('fields.readBatch', {reads: [badRow]}),
    {code: 'INVALID_ARGUMENT', message: 'Invalid field batch item'});
  await assert.rejects(write({...row(fresh, 45), ...badRow}),
    {code: 'INVALID_ARGUMENT', message: 'Invalid field write item'});
  for (const bad of [-1, 181, '44', null]) {
    await assert.rejects(write(row({...fresh, field: 'name'}, 'Rejected'), row(fresh, bad)),
      {code: 'INVALID_ARGUMENT'});
  }
  assert.deepEqual(await write(row(fresh, 44)), [fresh]);
  await call('scene.update', {id, params: {'crease angle': 44}});
  assert.equal((await call('fields.read', {owner: id, field: 'name'})).value, 'Fold');
  assert.deepEqual(await checkAngle(call, id, 44), fresh);
  await checkHistory(call, 0, 1);
  await history('redo');
  let current = await checkAngle(call, id, next44);
  for (const value of [0, 180, 44.1]) {
    await write(row(current, value));
    current = await checkAngle(call, id, value);
  }
  await checkHistory(call, 4, 0);
  await call('scene.update', {id, params: {'crease angle': next44}});
  await checkAngle(call, id, next44);
  await call('scene.update', {id, params: {'crease angle': 44}});
  await history('undo');
  await checkAngle(call, id, next44);
  await history('redo');
  await checkAngle(call, id, 44);
  await history('undo');
  return {id, file: (await call('scene.export', {format: 'hash', includeData: true})).base64};
}

async function checkSmoothing(call, id, mm) {
  const field = await call('fields.read', {owner: id, field: smoothing});
  assert.equal(field.value, mm);
  const scene = await call('scene.inspect');
  assert.equal(scene.objects.find(o => o.hash === id).params.smoothing, mm);
  return field;
}

async function smoothingCases(call) {
  await call('scene.new');
  const a = await call('scene.create', {type: 'cube'});
  const b = await call('scene.create', {type: 'cube'});
  await call('transform.apply', {ids: [b.hash], position: [50, 0, 0]});
  const {hash: id} = await call('scene.create', {type: 'unite', inputs: [a.hash, b.hash],
    params: {resolution: 32, smoothing: .03, optimize: 0, fast: true}});
  const history = action => call('edit.history', {action});
  const write = (...writes) => call('fields.write', {writes});
  await history('clear');
  const initial = await checkSmoothing(call, id, .03);
  const [changed] = await write(row(initial, next03));
  assert.equal(changed.value, next03);
  assert.equal(changed.revision, initial.revision + 1);
  await checkSmoothing(call, id, next03);
  await history('undo');
  const fresh = await checkSmoothing(call, id, .03);
  await assert.rejects(write(row(initial, 8)), {code: 'CONFLICT'});
  for (const bad of [-1e100, -1, 0, 8.5, 32762, 1e100]) {
    await assert.rejects(write(row(fresh, 8), row({...fresh, field: 'param:resolution'}, bad)),
      {code: 'INVALID_ARGUMENT'});
  }
  const res = {...fresh, field: 'param:resolution'};
  await assert.rejects(write(row(fresh, 8), row(res, 1e100), row(initial, 0)),
    {code: 'INVALID_ARGUMENT', message: 'Parameter outside declared range: resolution'});
  await assert.rejects(write(row(initial, 0), row(res, 1e100)), {code: 'CONFLICT'});
  await assert.rejects(write(row(fresh, -1)), {code: 'INVALID_ARGUMENT'});
  assert.deepEqual(await write(row(fresh, .03)), [fresh]);
  await call('scene.update', {id, params: {smoothing: .03}});
  assert.deepEqual(await checkSmoothing(call, id, .03), fresh);
  await checkHistory(call, 0, 1);
  await history('redo');
  const adjacent = await checkSmoothing(call, id, next03);
  await write(row(adjacent, 0));
  await checkSmoothing(call, id, 0);
  const mesh = () => call('diagnostics.mesh', {id, geometry: true});
  const sharp = await mesh();
  await call('scene.update', {id, params: {smoothing: 8}});
  await checkSmoothing(call, id, 8);
  const rounded = await mesh();
  assert.ok(sharp.triangles && rounded.triangles);
  assert.ok(Math.abs(sharp.signedVolume - rounded.signedVolume) > .001, '8 mm must affect the actual solid');
  await history('undo');
  await checkSmoothing(call, id, 0);
  await history('redo');
  await checkSmoothing(call, id, 8);
  await call('scene.update', {id, params: {resolution: 8, smoothing: .03}});
  await checkSmoothing(call, id, .03);
  assert.equal((await call('fields.read', {owner: id, field: 'param:resolution'})).value, 8);
  return {id, file: (await call('scene.export', {format: 'hash', includeData: true})).base64};
}

async function sampleCases(call) {
  await call('scene.new');
  // The boundary values are authoring data only. Never start a render.
  const {hash: id} = await call('scene.create', {type: 'render', params: {renderer: 'Viewport', realtime: 'off'}});
  const read = () => call('fields.read', {owner: id, field: samples});
  const write = (field, value) => call('fields.write', {writes: [row(field, value)]});
  await call('edit.history', {action: 'clear'});
  for (const value of [1, 0x7fffffff, 0x80000000, maxSamples]) {
    const [after] = await write(await read(), value);
    assert.equal(after.value, value);
    assert.equal((await read()).value, value);
  }
  await call('edit.history', {action: 'undo'});
  const pending = await read();
  assert.equal(pending.value, 0x80000000);
  await assert.rejects(write(pending, maxSamples + 1), {code: 'INVALID_ARGUMENT'});
  assert.deepEqual(await write(pending, pending.value), [pending]);
  await checkHistory(call, 3, 1);
  await call('edit.history', {action: 'redo'});
  assert.equal((await read()).value, maxSamples);
  return {id, file: (await call('scene.export', {format: 'hash', includeData: true})).base64};
}

async function responseBytes(call) {
  await call('scene.new');
  const head = (await call('scene.create',{type:'group',name:'Head'})).hash;
  const tail = (await call('scene.create',{type:'group',name:'Tail'})).hash;
  const reads = Array.from({length:128},(_,i)=>({owner:i===127?tail:head,field:'name'}));
  const read = () => call('fields.readBatch',{reads});
  const bytes = data => Buffer.byteLength(JSON.stringify(data));
  const set = (a,b) => call('fields.write',{writes:[a,b]});
  let {items} = await read();
  const label = 'Δ📐"' + 'x'.repeat(1500);
  await set(row(items[0],label),row(items.at(-1),'t'));
  const sample = await read(), room = 262144 - 512 - bytes(sample);
  assert.ok(room > 0);
  const name = label + 'x'.repeat(Math.floor(room/127));
  await set(row(sample.items[0],name),row(sample.items.at(-1),'t'));
  const near = await read();
  const end = 't' + 'x'.repeat(262144 - bytes(near));
  await call('fields.write',{writes:[row(near.items.at(-1),end)]});
  const limit = await read();
  assert.equal(bytes(limit),262144);
  assert.equal(limit.items[0].value,name);
  await call('fields.write',{writes:[row(limit.items.at(-1),end+'x')]});
  const status = () => call('edit.history',{action:'status'});
  const before = await status();
  assert.equal(bytes(await read()),262145);
  const after = await status();
  assert.deepEqual([after.undoDepth,after.redoDepth],[before.undoDepth,before.redoDepth]);
  await call('edit.history',{action:'undo'});
  assert.equal((await call('fields.read',{owner:tail,field:'name'})).value,end);
  await call('edit.history',{action:'redo'});
  assert.equal((await call('fields.read',{owner:tail,field:'name'})).value,end+'x');
}

export async function fieldsNumeric(web, native) {
  const hosts = [['Web', web], ['Native', native]];
  for (const [from, call] of hosts) {
    await responseBytes(call);
    console.log('PASS field response byte limit, refusal and replay',from);
    const {id, file} = await angleCases(call);
    assert.ok(file);
    for (const [to, open] of hosts) {
      await open('scene.new');
      await open('scene.open', {name: 'fold.hash', base64: file});
      const f = await checkAngle(open, id, next44);
      await open('fields.write', {writes: [row(f, 180)]});
      await checkAngle(open, id, 180);
      await open('edit.history', {action: 'undo'});
      await checkAngle(open, id, next44);
      await open('edit.history', {action: 'redo'});
      await checkAngle(open, id, 180);
      console.log('PASS G16-02/03', from, 'to', to);
    }
    const fillet = await smoothingCases(call);
    assert.ok(fillet.file);
    for (const [to, open] of hosts) {
      await open('scene.new');
      await open('scene.open', {name: 'fillet.hash', base64: fillet.file});
      const f = await checkSmoothing(open, fillet.id, .03);
      await open('fields.write', {writes: [row(f, next03)]});
      await checkSmoothing(open, fillet.id, next03);
      await open('edit.history', {action: 'undo'});
      await checkSmoothing(open, fillet.id, .03);
      await open('edit.history', {action: 'redo'});
      await checkSmoothing(open, fillet.id, next03);
      console.log('PASS G12-03', from, 'to', to);
    }
    const cam = await sampleCases(call);
    assert.ok(cam.file);
    for (const [to, open] of hosts) {
      await open('scene.new');
      await open('scene.open', {name: 'samples.hash', base64: cam.file});
      const field = await open('fields.read', {owner: cam.id, field: samples});
      assert.equal(field.value, maxSamples);
      assert.equal((await open('scene.inspect')).objects.find(o => o.hash === cam.id).params.samples, maxSamples);
      await open('fields.write', {writes: [row(field, 1)]});
      await open('edit.history', {action: 'undo'});
      assert.equal((await open('fields.read', {owner: cam.id, field: samples})).value, maxSamples);
      console.log('PASS G9-01 sample count', from, 'to', to);
    }
  }
}

async function pair() {
  const {launch, ready} = await import('../tools/browser.mjs');
  const {repoRoot} = await import('./native-test-harness.mjs');
  const {desktopHost} = await import('./ungroup-baseline-hosts.mjs');
  const session = await launch({headless: true});
  let desktop;
  try {
    const {page} = session;
    await ready(page);
    const adapter = await page.evaluate(() => {
      const info = frameEngine.renderer.device.adapterInfo;
      return {vendor: info.vendor, description: info.description, fallback: info.isFallbackAdapter, dpr: devicePixelRatio};
    });
    assert.ok(adapter.vendor && !adapter.fallback && !/software|swiftshader|llvmpipe/i.test(JSON.stringify(adapter)));
    assert.equal(adapter.dpr, 1);
    desktop = await desktopHost(repoRoot);
    const web = async (name, args = {}) => {
      const response = await page.evaluate(async ([name, args]) => {
        try { return {result: await frameAI.call(name, args)}; }
        catch ({code, message}) { return {error: {code, message}}; }
      }, [name, args]);
      if (response.error) throw Object.assign(Error(response.error.message), response.error);
      return response.result;
    };
    const source = (await web('diagnostics.frame')).coreSourceId;
    assert.ok(source);
    assert.equal((await desktop.call('diagnostics.frame')).coreSourceId, source);
    console.log(source, adapter, desktop.adapter);
    await fieldsNumeric(web, desktop.call);
  } finally {
    try { await desktop?.close(); } finally { await session.close(); }
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  if (process.argv.includes('--headless')) await pair();
  else await cpuFields();
}
