#!/usr/bin/env node
// Real portable C++ CommandBus platform contracts. Run from the repository root:
//   node tests/pro-api-behavior-platform.mjs [--filter=<id substring>] [--json]
// No mocks, expected-failure allowances, browser, GPU, or persistent test fixtures.
// Every case owns a fresh native process; temporary files are removed in finally.
import assert from 'node:assert/strict';
import {mkdtemp, readFile, writeFile, rm, stat, utimes} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {performance} from 'node:perf_hooks';
import {connectNativeBridge, decodeNativeEnvelope} from './native-bridge.mjs';
// This existing, read-only codec decodes bytes EXPORTED BY C++; it never supplies
// scene responses or substitutes for the native commands under test.
import {H} from './hash-codec-fixture.mjs';

const cases = [];
const test = (id, run) => cases.push({id, run});
const connect = () => connectNativeBridge({
  executable: process.env.FRAME_NATIVE_CORE_BRIDGE || (process.platform === 'win32' ? 'native/build/cpu/frame_core_bridge.exe' : 'native/build/cpu/frame_core_bridge'),
  repoRoot: process.cwd(),
  mode: 'cpu-core',
});
const inspect = t => t.call('scene.inspect');
const history = (t, action = 'status') => t.call('edit.history', {action});
const create = (t, type = 'group', name = type, extra = {}) =>
  t.call('scene.create', {type, name, ...extra});
async function object(t, ref) {
  const found = (await inspect(t)).objects.find(o => o.hash === ref || o.id === ref);
  t.ok(found, `Object ${ref} must be present in the real scene`);
  return found;
}
const sceneSignature = scene => scene.objects.map(o => ({
  hash: o.hash, name: o.name, parent: o.parent, type: o.type,
  visible: o.visible, enabled: o.enabled, pos: o.pos,
})).sort((a, b) => a.hash.localeCompare(b.hash));
const envelopeData = e => decodeNativeEnvelope('api.batch step', e);

async function exported(t, format = 'hash') {
  const result = await t.call('scene.export', {format, includeData: true});
  t.ok(typeof result.base64 === 'string', `${format} must return its actual encoded bytes`);
  const bytes = Buffer.from(result.base64, 'base64url');
  t.equal(bytes.length, result.bytes, `${format} declared byte count`);
  return bytes;
}
async function records(t) {
  const reader = H.reader(new Blob([await exported(t)]));
  const index = await reader.index();
  return async (owner, key) => {
    const address = owner ? H.address(owner, key) : H.K[key];
    const record = index.get(address);
    return record ? reader.read(record) : undefined;
  };
}
// Small independent SPL1 metadata reader for the camera's authored parameters.
// Layout is documented by spline_patch.hpp/decodeSplineBlob: u32 magic, u8 type,
// u16 count, then UTF-8 u16-length key, u8 kind, f64/string/bool, u8 cage flag.
function splineParameters(bytes) {
  assert.ok(bytes instanceof Uint8Array, 'Native export must contain an SPL1 record');
  const buffer = Buffer.from(bytes);
  assert.equal(buffer.readUInt32LE(0), 0x31504c53);
  const count = buffer.readUInt16LE(5);
  let at = 7;
  const string = () => {
    const n = buffer.readUInt16LE(at); at += 2;
    assert.ok(at + n <= buffer.length, 'SPL1 string must stay inside its record');
    const result = buffer.toString('utf8', at, at + n); at += n;
    return result;
  };
  const params = {};
  for (let i = 0; i < count; ++i) {
    const key = string(), kind = buffer.readUInt8(at++);
    if (kind === 0) { params[key] = buffer.readDoubleLE(at); at += 8; }
    else if (kind === 1) params[key] = string();
    else { assert.equal(kind, 2); params[key] = !!buffer.readUInt8(at++); }
  }
  assert.equal(buffer.readUInt8(at++), 0, 'Camera metadata has no spline cage');
  assert.equal(at, buffer.length, 'Consume the complete camera metadata record');
  return params;
}
async function cameraState(t, hash) {
  const read = await records(t);
  return {params: splineParameters(await read(hash, 'spline')),
    matrix: Array.from(await read(hash, 'matrix'))};
}
async function stlTriangles(t) {
  const b = await exported(t, 'stl');
  t.ok(b.length >= 84, 'Binary STL header');
  const count = b.readUInt32LE(80);
  t.equal(b.length, 84 + 50 * count, 'Binary STL count matches independent byte length');
  return count;
}
async function withTemp(t, run) {
  const dir = await mkdtemp(join(tmpdir(), 'frame-platform-'));
  try { return await run(dir); }
  finally { await rm(dir, {recursive: true, force: true}); }
}
async function withPeer(t, run) {
  const bridge = await connect();
  try { return await run(t.forBridge(bridge)); }
  finally {
    const exit = await bridge.close();
    assert.equal(exit.code, 0, 'External writer bridge exits cleanly');
    assert.equal(exit.protocolError, undefined, 'External writer protocol remains healthy');
  }
}
async function externalScene(t, file, name = 'External update') {
  await withPeer(t, async peer => {
    await create(peer, 'cube', name, {params: {'size x': 150}});
    await peer.call('scene.saveAs', {path: file});
  });
  // Avoid timer sleeps and filesystem timestamp granularity races. Both content
  // and an explicit monotonic mtime change identify the new external version.
  const info = await stat(file);
  await utimes(file, info.atime, new Date(info.mtimeMs + 2000));
}

test('registry/platform-schema', async t => {
  for (const name of [
    'api.batch', 'collab.join', 'collab.update', 'collab.participants', 'collab.claim',
    'collab.claims', 'collab.release', 'collab.message', 'collab.events', 'collab.run',
    'collab.request', 'collab.leave', 'programs.set', 'programs.get', 'programs.list',
    'programs.delete', 'programs.run', 'plugins.list', 'plugins.describe',
    'plugins.create', 'plugins.command', 'docs.create', 'docs.get', 'docs.inspect',
    'docs.update', 'docs.replace', 'docs.search', 'docs.delete', 'scene.isolate',
    'scene.clearIsolate', 'instance.files', 'scene.file', 'scene.file.changes',
    'scene.file.wait', 'scene.file.reload', 'scene.file.request', 'scene.file.cancel',
    'scene.file.sync', 'scene.save', 'scene.saveAs', 'scene.merge', 'scene.share',
    'scene.catalogue', 'light.configure', 'camera.configure', 'plant.create',
  ]) t.ok(t.schemas.has(name), `Registered platform tool: ${name}`);
  t.equal(new Set(t.bridge.listTools().map(s => s.name)).size, t.bridge.listTools().length,
    'Every registered tool has a unique name');
});

for (const reference of ['positional', 'alias-string', 'alias-object']) {
  test(`batch/${reference}-create-transform-inspect`, async t => {
    const ref = reference === 'positional' ? '$ref:0'
      : reference === 'alias-string' ? '$ref:part.hash' : {$ref: 'part.hash'};
    const result = await t.batch({commands: [
      {name: 'scene.create', args: {type: 'group', name: 'Batch part'}, as: 'part'},
      {name: 'transform.apply', args: {ids: [ref], position: [125, -50, 20]}},
      {name: 'scene.inspect', as: 'view'},
      {name: 'scene.update', args: {id: '$ref:view.objects.0.hash', name: 'Inspected alias'}},
    ]});
    t.equal(result.ok, true); t.equal(result.results.length, 4);
    t.deepEqual(result.results.map(r => r.ok), [true, true, true, true]);
    const created = envelopeData(result.results[0]), view = envelopeData(result.results[2]);
    t.equal(view.objects[0].hash, created.hash);
    t.vector(view.objects[0].pos, [0.125, -0.05, 0.02]);
    t.equal((await object(t, created.hash)).name, 'Inspected alias');
    t.equal((await history(t)).undoDepth, 3, 'Batch preserves one Undo entry per mutating command');
    await history(t, 'undo'); t.equal((await object(t, created.hash)).name, 'Batch part');
    await history(t, 'undo'); t.vector((await object(t, created.hash)).pos, [0, 0, 0]);
    await history(t, 'redo'); t.vector((await object(t, created.hash)).pos, [0.125, -0.05, 0.02]);
  });
}

test('batch/transform-set-settles-before-inspect', async t => {
  const result = await t.batch({commands: [
    {name: 'scene.create', args: {type: 'group', name: 'Batch part'}},
    {name: 'transform.set', args: {ids: ['$ref:0'], channel: 'position', axis: 0, value: 125, coordinates: 'world'}},
    {name: 'scene.inspect'},
  ]});
  t.equal(result.ok, true);
  const inBatch = envelopeData(result.results[2]), after = await inspect(t);
  t.vector(after.objects[0].pos, [0.125, 0, 0]);
  t.deepEqual(inBatch.objects[0].pos, after.objects[0].pos,
    'A dependent inspection inside the batch observes the completed preceding transform');
});

const invalidBatchSteps = [
  ['unknown-key', {name: 'scene.create', args: {type: 'group', unregistered: true}}],
  ['wrong-vector-length', {name: 'transform.apply', args: {ids: ['$ref:0'], position: [1, 2]}}],
  ['missing-required', {name: 'transform.set', args: {ids: ['$ref:0'], axis: 0, value: 2}}],
  ['unknown-tool', {name: 'platform.missing_tool'}],
  ['forward-reference', {name: 'scene.update', args: {id: '$ref:2', name: 'invalid'}}],
  ['duplicate-alias', {name: 'scene.create', args: {type: 'group'}, as: 'first'}],
];
for (const [label, invalid] of invalidBatchSteps) {
  test(`batch/preflight-atomicity/${label}`, async t => {
    const before = await inspect(t), depth = await history(t);
    // Deliberate invalid nested inputs go through the real wire validator, not
    // through the harness's schema-key check. No command should be admitted.
    const result = await t.batch({continueOnError: false, commands: [
      {name: 'scene.create', args: {type: 'group', name: 'Must not exist'}, as: 'first'}, invalid,
    ]});
    t.equal(result.ok, false); t.deepEqual(result.results, []);
    t.ok(typeof result.message === 'string' && result.message.length > 0);
    t.deepEqual(await inspect(t), before); t.deepEqual(await history(t), depth);
  });
}

for (const continueOnError of [false, true]) {
  test(`batch/runtime-partial/continue=${continueOnError}`, async t => {
    const result = await t.batch({continueOnError, commands: [
      {name: 'scene.create', args: {type: 'group', name: 'Before failure'}, as: 'part'},
      {name: 'transform.apply', args: {ids: [{$ref: 'part.hash'}], size: [-1, 1, 1]}},
      {name: 'scene.create', args: {type: 'group', name: 'After failure'}},
    ]});
    t.equal(result.ok, false);
    t.deepEqual(result.results.map(r => r.ok), continueOnError ? [true, false, true] : [true, false]);
    t.ok(/non-negative|size/i.test(result.results[1].message));
    t.deepEqual((await inspect(t)).objects.map(o => o.name),
      continueOnError ? ['Before failure', 'After failure'] : ['Before failure']);
    t.equal((await history(t)).undoDepth, continueOnError ? 2 : 1);
    // Runtime batches are explicitly non-atomic in AGENTS.md; only direct
    // schema preflight is required to prevent all earlier side effects.
  });
}

for (const nested of ['collab.participants', 'api.batch']) {
  test(`batch/reject-nested-${nested}`, async t => {
    const step = nested === 'api.batch' ? {name: nested, args: {commands: [
      {name: 'scene.create', args: {type: 'group', name: 'Nested'}},
    ]}} : {name: nested};
    const result = await t.batch({commands: [
      {name: 'scene.create', args: {type: 'group', name: 'Must not exist'}}, step,
    ]});
    const after = await inspect(t);
    t.deepEqual({ok: result.ok, count: after.count}, {ok: false, count: 0},
      'Forbidden nested admission must reject before any outer mutation');
  });
}

const joinParticipant = (t, name, extra = {}) => t.call('collab.join', {name, ...extra});

test('collab/multi-participant-presence-pagination-leave', async t => {
  const a = await joinParticipant(t, 'Alice', {task: 'Housing', ttlSeconds: 120});
  const b = await joinParticipant(t, 'Bob'), c = await joinParticipant(t, 'Carol');
  t.equal(new Set([a.participant.id, b.participant.id, c.participant.id]).size, 3);
  t.equal(a.document.ready, true); t.equal(a.participant.pending, 0);
  const update = await t.call('collab.update', {session: a.participant.id,
    name: 'Алиса', task: 'Корпус 😀', ttlSeconds: 300});
  t.equal(update.participant.name, 'Алиса'); t.equal(update.participant.task, 'Корпус 😀');
  t.equal(update.participant.expiresAt - update.participant.lastSeenAt, 300000);
  const page = await t.call('collab.participants', {offset: 0, limit: 2});
  t.equal(page.total, 3); t.equal(page.items.length, 2); t.equal(page.nextOffset, 2);
  const tail = await t.call('collab.participants', {offset: page.nextOffset, limit: 2});
  t.equal(tail.items.length, 1); t.equal(tail.nextOffset, null);
  t.equal(new Set([...page.items, ...tail.items].map(p => p.id)).size, 3);
  for (const p of [a, b, c]) t.equal((await t.call('collab.leave', {session: p.participant.id})).left, true);
  t.equal((await t.call('collab.leave', {session: a.participant.id})).left, false);
  await t.rejects('collab.update', {session: a.participant.id}, /SESSION_EXPIRED/);
  t.equal((await t.call('collab.participants')).total, 0);
});

test('collab/hierarchy-claims-overlap-advisory-and-release', async t => {
  const parent = await create(t, 'group', 'Assembly');
  const child = await create(t, 'group', 'Child', {parent: parent.hash});
  const a = (await joinParticipant(t, 'Alice')).participant.id;
  const b = (await joinParticipant(t, 'Bob')).participant.id;
  const first = await t.call('collab.claim', {session: a, ids: [parent.hash], descendants: true, task: 'Assembly'});
  const second = await t.call('collab.claim', {session: b, ids: [child.hash], task: 'Mount holes'});
  t.equal(first.advisory, true); t.equal(second.advisory, true);
  t.equal(second.overlapCount, 1); t.equal(second.overlaps[0].id, first.claim.id);
  t.deepEqual(first.claim.roots, [parent.hash]);
  t.equal((await t.call('collab.claims', {ids: [child.hash]})).total, 2);
  t.equal((await t.call('collab.claims', {session: a})).total, 1);
  const count = (await t.call('collab.claims')).total;
  await t.rejects('collab.release', {session: b, claim: first.claim.id}, /NOT_OWNER/);
  t.equal((await t.call('collab.claims')).total, count);
  await t.call('scene.update', {id: child.hash, name: 'Editable despite claims'});
  t.equal((await object(t, child.hash)).name, 'Editable despite claims');
  t.deepEqual((await t.call('collab.release', {session: a, claim: first.claim.id})).released, [first.claim.id]);
  t.equal((await t.call('collab.claims')).total, 1);
  await t.call('collab.leave', {session: b});
  t.equal((await t.call('collab.claims')).total, 0, 'Leave releases the participant\'s remaining work notes');
  const sceneNote = await t.call('collab.claim', {session: a, ids: ['scene'], task: 'Whole document'});
  t.equal(sceneNote.advisory, true);
  t.deepEqual((await t.call('collab.release', {session: a})).released, [sceneNote.claim.id]);
});

test('collab/messages-events-cursors-and-stream-reset', async t => {
  const a = (await joinParticipant(t, 'Alice')).participant.id;
  const b = (await joinParticipant(t, 'Bob')).participant.id;
  const c = (await joinParticipant(t, 'Carol')).participant.id;
  const before = await t.call('collab.events');
  const sent = await t.call('collab.message', {session: a, to: b, text: 'Отверстия готовы 🚀'});
  t.equal(sent.delivered, true); t.ok(sent.cursor > before.nextCursor);
  const bob = await t.call('collab.events', {session: b, stream: before.stream, after: before.nextCursor});
  const carol = await t.call('collab.events', {session: c, stream: before.stream, after: before.nextCursor});
  t.ok(bob.events.some(e => e.text === 'Отверстия готовы 🚀'));
  t.deepEqual(carol.events, []); t.equal(carol.nextCursor, bob.nextCursor);
  t.deepEqual((await t.call('collab.events', {session: b, stream: before.stream, after: bob.nextCursor})).events, []);
  t.equal((await t.call('collab.events', {stream: 'wrong-stream', after: 0})).reset, true);
  await t.call('collab.message', {session: a, text: 'Public update 😀'});
  t.ok((await t.call('collab.events', {session: c, after: carol.nextCursor})).events.some(e => e.text === 'Public update 😀'));
});

test('collab/idempotent-run-receipt-and-payload-reuse', async t => {
  const session = (await joinParticipant(t, 'Alice')).participant.id;
  const request = {session, requestId: 'once', name: 'scene.create', args: {type: 'group', name: 'Only once'}};
  const first = await t.call('collab.run', request);
  const replay = await t.call('collab.run', request);
  t.equal(first.state, 'complete'); t.equal(first.resultAvailable, true);
  t.deepEqual(replay, first, 'Replay returns the cached receipt, including result and timestamps');
  t.equal((await inspect(t)).count, 1);
  t.deepEqual(await t.call('collab.request', {session, requestId: 'once', includeResult: true}), first);
  const brief = await t.call('collab.request', {session, requestId: 'once', includeResult: false});
  t.equal(brief.resultAvailable, true); t.equal(Object.hasOwn(brief, 'result'), false);
  await t.rejects('collab.run', {...request, args: {type: 'group', name: 'Different payload'}}, /REQUEST_ID_REUSED/);
  t.equal((await inspect(t)).count, 1);
  await t.rejects('collab.request', {session, requestId: 'never-admitted'}, /REQUEST|found|UNKNOWN/i);
});

test('collab/idempotency-ignores-object-key-order', async t => {
  const session = (await joinParticipant(t, 'Alice')).participant.id;
  const base = {session, requestId: 'same-object', name: 'scene.create'};
  const first = await t.call('collab.run', {...base, args: {type: 'group', name: 'Same'}});
  const replay = await t.call('collab.run', {...base, args: {name: 'Same', type: 'group'}});
  t.deepEqual(replay, first); t.equal((await inspect(t)).count, 1);
});

test('collab/optimistic-concurrency-matching-and-stale', async t => {
  const entity = await create(t, 'group', 'Original');
  const session = (await joinParticipant(t, 'Alice')).participant.id;
  const observed = (await t.call('collab.participants')).document;
  const first = await t.call('collab.run', {session, requestId: 'cas-pass', name: 'scene.update',
    args: {id: entity.hash, name: 'Permitted'}, document: observed.id,
    expected: {epoch: observed.epoch, revision: observed.revision}});
  t.equal(first.state, 'complete'); t.equal((await object(t, entity.hash)).name, 'Permitted');
  const fresh = (await t.call('collab.participants')).document;
  t.ok(fresh.revision > observed.revision);
  const depth = await history(t);
  const invalid = [
    ['revision', observed.id, {epoch: observed.epoch, revision: observed.revision}],
    ['epoch', fresh.id, {epoch: 'obsolete-epoch', revision: fresh.revision}],
    ['document', 'obsolete-document', {epoch: fresh.epoch, revision: fresh.revision}],
  ];
  for (const [key, document, expected] of invalid) {
    await t.rejects('collab.run', {session, requestId: `stale-${key}`, name: 'scene.update',
      args: {id: entity.hash, name: 'Must not change'}, document, expected}, /CONFLICT/);
    t.equal((await object(t, entity.hash)).name, 'Permitted');
    t.deepEqual(await history(t), depth);
  }
});

test('collab/failed-and-partial-results-are-cached', async t => {
  const session = (await joinParticipant(t, 'Alice')).participant.id;
  const failedRequest = {session, requestId: 'failed-once', name: 'transform.apply', args: {ids: [], position: [1, 2, 3]}};
  const failed = await t.call('collab.run', failedRequest);
  t.equal(failed.state, 'failed'); t.equal(failed.error.code, 'COMMAND_FAILED');
  t.deepEqual(await t.call('collab.run', failedRequest), failed);
  const request = {session, requestId: 'partial-once', name: 'api.batch', args: {
    continueOnError: true, commands: [
      {name: 'scene.create', args: {type: 'group', name: 'First'}, as: 'part'},
      {name: 'transform.apply', args: {ids: ['$ref:part.hash'], size: [-1, 1, 1]}},
      {name: 'scene.create', args: {type: 'group', name: 'Last'}},
    ],
  }};
  const partial = await t.call('collab.run', request);
  t.equal(partial.state, 'complete'); t.equal(partial.result.ok, false);
  t.deepEqual(partial.result.results.map(r => r.ok), [true, false, true]);
  t.deepEqual(await t.call('collab.run', request), partial);
  t.equal((await inspect(t)).count, 2);
});

test('collab/new-clears-claims-retains-participants-and-receipts', async t => {
  const joined = await joinParticipant(t, 'Alice'), session = joined.participant.id;
  const request = {session, requestId: 'old-document', name: 'scene.create', args: {type: 'group', name: 'Old'}};
  const receipt = await t.call('collab.run', request);
  const old = (await inspect(t)).objects[0];
  await t.call('collab.claim', {session, ids: [old.hash]});
  const document = (await t.call('collab.participants')).document;
  await t.call('scene.new');
  const after = await t.call('collab.participants');
  t.equal((await inspect(t)).count, 0); t.equal((await t.call('collab.claims')).total, 0);
  t.ok(after.document.id !== document.id); t.ok(after.document.epoch !== document.epoch);
  t.deepEqual(after.items.map(p => p.id), [session]);
  t.deepEqual(await t.call('collab.request', {session, requestId: 'old-document', includeResult: true}), receipt);
  t.deepEqual(await t.call('collab.run', request), receipt);
  t.equal((await inspect(t)).count, 0, 'A prior-document replay must not recreate its entity');
});

test('collab/rejected-update-does-not-partially-mutate-presence', async t => {
  const session = (await joinParticipant(t, 'Alice', {task: 'Original'})).participant.id;
  const before = (await t.call('collab.participants')).items[0];
  await t.rejects('collab.update', {session, name: 'Changed despite error', task: 'Changed task', ttlSeconds: 0}, /ttlSeconds/);
  const after = (await t.call('collab.participants')).items[0];
  t.deepEqual({name: after.name, task: after.task}, {name: before.name, task: before.task});
});

const formulaSource = [
  'slider gain 0 10 3 Control pos.x',
  'formula Control pos.y = gain * 2 + bias',
  'formula Control pos.z = sin(pi / 2) + sqrt(16)',
  'formula material:Finish mat.rough = gain * 10',
  'formula * field.output = gain ^ 2 + bias',
  'formula Control field.owned = max(gain, bias)',
].join('\n');
async function setupProgram(t) {
  const control = await create(t, 'group', 'Control');
  await t.call('material.create', {name: 'Finish', params: {rough: 20}});
  await t.call('fields.write', {name: 'bias', numValue: 4});
  await t.call('fields.write', {name: 'output', numValue: -2});
  await t.call('fields.write', {name: 'owned', entity: control.hash, numValue: -3});
  await t.call('programs.set', {id: 'calc', title: 'Расчёт', source: formulaSource});
  return control;
}
async function programValues(t, control) {
  const scene = await inspect(t);
  return {
    position: scene.objects.find(o => o.hash === control.hash).pos,
    rough: scene.materials.find(m => m.name === 'Finish').rough,
    root: (await t.call('fields.read', {name: 'output'})).value,
    owned: (await t.call('fields.read', {name: 'owned', entity: control.hash})).value,
  };
}

test('programs/declarative-crud-and-unicode-title', async t => {
  t.deepEqual(await t.call('programs.list'), []);
  await t.call('programs.set', {id: 'calc', title: 'Расчёт', source: 'formula * field.result = 2 + 3'});
  t.equal((await t.call('programs.list')).length, 1);
  t.equal((await t.call('programs.list'))[0].title, 'Расчёт');
  t.equal((await t.call('programs.get', {id: 'calc'})).message, 'formula * field.result = 2 + 3');
  await t.call('programs.set', {id: 'calc', title: 'Updated', source: 'formula * field.result = 7'});
  t.equal((await t.call('programs.list')).length, 1, 'Upsert preserves program identity');
  await t.call('programs.run', {id: 'calc'});
  t.equal((await t.call('fields.read', {name: 'result'})).value, 7);
  await t.call('programs.delete', {id: 'calc'}); t.deepEqual(await t.call('programs.list'), []);
  await t.rejects('programs.get', {id: 'calc'}, /not found/i);
  await t.rejects('programs.run', {id: 'calc'}, /not found/i);
  await t.rejects('programs.delete', {id: 'calc'}, /not found/i);
});

test('programs/formulas-transform-material-and-root-owned-fields', async t => {
  const control = await setupProgram(t);
  await t.call('programs.run', {id: 'calc'});
  t.deepEqual(await programValues(t, control), {position: [3, 10, 5], rough: 30, root: 13, owned: 4});
  await t.call('programs.run', {id: 'calc', widgetId: 'gain', value: 7});
  t.deepEqual(await programValues(t, control), {position: [7, 18, 5], rough: 70, root: 53, owned: 7});
  await t.call('programs.run', {id: 'calc', widgetId: 'gain', value: 200});
  t.deepEqual(await programValues(t, control), {position: [10, 24, 5], rough: 100, root: 104, owned: 10});
  await t.call('programs.run', {id: 'calc', widgetId: 'gain', value: -200});
  t.deepEqual(await programValues(t, control), {position: [0, 4, 5], rough: 0, root: 4, owned: 4});
});

test('programs/invalid-formulas-are-inert-and-disabled-formula', async t => {
  const control = await create(t, 'group', 'Control');
  for (const expression of ['1 / 0', 'missingVariable', 'sqrt(-1)']) {
    await t.call('programs.set', {id: 'invalid', source: `formula Control pos.x = ${expression}`});
    await t.rejects('programs.run', {id: 'invalid'}, /Invalid|expression|binding/i);
    t.vector((await object(t, control.hash)).pos, [0, 0, 0]);
  }
  await t.call('programs.set', {id: 'disabled', enabled: false, source: 'formula Control pos.x = 50'});
  await t.call('programs.run', {id: 'disabled'});
  t.vector((await object(t, control.hash)).pos, [0, 0, 0]);
  t.equal((await t.call('programs.list')).find(p => p.id === 'disabled').enabled, false);
});

test('programs/disabled-button-must-be-inert', async t => {
  await t.call('programs.set', {id: 'disabled', enabled: false, source: 'button add scene.createGroup'});
  const before = await inspect(t), depth = await history(t);
  await t.call('programs.run', {id: 'disabled'});
  t.deepEqual(await inspect(t), before, 'Disabled programs must not execute button commands');
  t.deepEqual(await history(t), depth);
});

for (const operation of ['create', 'update', 'delete']) {
  test(`programs/${operation}-undo-redo`, async t => {
    const initial = 'formula * field.result = 2', updated = 'formula * field.result = 7';
    if (operation !== 'create') await t.call('programs.set', {id: 'calc', source: initial});
    await history(t, 'clear');
    if (operation === 'delete') await t.call('programs.delete', {id: 'calc'});
    else await t.call('programs.set', {id: 'calc', source: operation === 'create' ? initial : updated});
    t.equal((await history(t)).undoDepth, 1, `Program ${operation} must be a chronological Undo entry`);
    await history(t, 'undo');
    if (operation === 'create') t.deepEqual(await t.call('programs.list'), []);
    else t.equal((await t.call('programs.get', {id: 'calc'})).message, initial);
    await history(t, 'redo');
    if (operation === 'delete') t.deepEqual(await t.call('programs.list'), []);
    else t.equal((await t.call('programs.get', {id: 'calc'})).message, operation === 'create' ? initial : updated);
  });
}

for (const target of ['transform', 'material', 'field']) {
  test(`programs/${target}-effect-undo-redo`, async t => {
    const control = await setupProgram(t);
    const source = target === 'transform' ? 'formula Control pos.x = 5'
      : target === 'material' ? 'formula material:Finish mat.rough = 75' : 'formula * field.output = 19';
    await t.call('programs.set', {id: 'single', source});
    const before = await programValues(t, control);
    await history(t, 'clear');
    await t.call('programs.run', {id: 'single'});
    const after = await programValues(t, control);
    t.ok(JSON.stringify(after) !== JSON.stringify(before), 'Formula actually changed its native target');
    t.equal((await history(t)).undoDepth, 1, `${target} formula must enter unified history`);
    await history(t, 'undo'); t.deepEqual(await programValues(t, control), before);
    await history(t, 'redo'); t.deepEqual(await programValues(t, control), after);
  });
}

test('programs/multiple-effects-one-consistent-undo-redo', async t => {
  const control = await setupProgram(t), before = await programValues(t, control);
  await history(t, 'clear'); await t.call('programs.run', {id: 'calc'});
  const after = await programValues(t, control);
  t.deepEqual(after, {position: [3, 10, 5], rough: 30, root: 13, owned: 4});
  t.equal((await history(t)).undoDepth, 1, 'One evaluation is one consistent transaction across all native targets');
  await history(t, 'undo'); t.deepEqual(await programValues(t, control), before);
  await history(t, 'redo'); t.deepEqual(await programValues(t, control), after);
});

const unicodeDoc = 'Привет 😀\nПуск 🚀!';
async function createDoc(t, text = unicodeDoc) {
  const current = await t.call('docs.get');
  await t.call('docs.create', {text, version: current.version});
  return t.call('docs.get');
}

test('docs/unicode-crud-metadata-and-local-history', async t => {
  const created = await createDoc(t);
  t.equal(created.text, unicodeDoc);
  const info = await t.call('docs.inspect');
  t.equal(info.utf16Units, unicodeDoc.length); t.equal(info.bytes, Buffer.byteLength(unicodeDoc, 'utf8'));
  const updatedText = unicodeDoc + '\nГотово ✅';
  await t.call('docs.update', {text: updatedText, version: created.version});
  const updated = await t.call('docs.get'); t.equal(updated.text, updatedText);
  t.ok(Number(updated.version) > Number(created.version));
  const noOpBefore = await t.call('docs.inspect');
  await t.call('docs.update', {text: updatedText, version: updated.version});
  t.deepEqual(await t.call('docs.get'), updated);
  t.equal((await t.call('docs.inspect')).undoDepth, noOpBefore.undoDepth);
  await t.call('docs.delete', {version: updated.version});
  const deleted = await t.call('docs.get'); t.equal(deleted.text, '');
  await t.call('doc.undo'); const restored = await t.call('docs.get');
  t.equal(restored.text, updatedText); t.ok(Number(restored.version) > Number(deleted.version));
  await t.call('doc.redo'); t.equal((await t.call('docs.get')).text, '');
});

for (const emoji of ['😀', '🚀']) {
  test(`docs/replace-utf16-${emoji}`, async t => {
    const before = await createDoc(t), start = unicodeDoc.indexOf(emoji), end = start + emoji.length;
    const replacement = emoji === '😀' ? '🚀' : '😀';
    await t.call('docs.replace', {start, end, expected: emoji, text: replacement, version: before.version});
    const next = await t.call('docs.get');
    t.equal(next.text, unicodeDoc.slice(0, start) + replacement + unicodeDoc.slice(end));
    t.ok(Number(next.version) > Number(before.version));
    await t.call('doc.undo'); t.equal((await t.call('docs.get')).text, unicodeDoc);
    await t.call('doc.redo'); t.equal((await t.call('docs.get')).text, next.text);
  });
}

test('docs/utf16-insert-delete-and-cyrillic-replacement', async t => {
  let doc = await createDoc(t);
  for (const edit of [
    {start: 0, end: 6, expected: 'Привет', text: 'Здравствуйте'},
    {start: 0, end: 0, expected: '', text: '🚀 '},
    {start: 0, end: 2, expected: '🚀', text: ''},
  ]) {
    const expected = doc.text.slice(0, edit.start) + edit.text + doc.text.slice(edit.end);
    await t.call('docs.replace', {...edit, version: doc.version});
    doc = await t.call('docs.get'); t.equal(doc.text, expected);
    t.equal((await t.call('docs.inspect')).utf16Units, expected.length);
  }
});

const docInvalidRanges = [
  ['negative', -1, 0, ''], ['reversed', 4, 2, ''], ['out-of-bounds', 0, 999, ''],
  ['split-smile-start', 8, 9, ''], ['split-smile-end', 7, 8, ''],
  ['split-rocket-start', 16, 17, ''], ['wrong-expected', 0, 6, 'Other'],
];
for (const [label, start, end, expected] of docInvalidRanges) {
  test(`docs/reject-${label}-without-mutation`, async t => {
    const doc = await createDoc(t), before = await t.call('docs.inspect');
    await t.rejects('docs.replace', {start, end, expected, text: 'X', version: doc.version}, /range|surrogate|Expected/i);
    t.deepEqual(await t.call('docs.get'), doc); t.deepEqual(await t.call('docs.inspect'), before);
  });
}

test('docs/stale-cas-protects-every-edit', async t => {
  const empty = await t.call('docs.get'), doc = await createDoc(t), info = await t.call('docs.inspect');
  const calls = [
    ['docs.create', {text: 'Stale create', version: empty.version}],
    ['docs.update', {text: 'Stale update', version: empty.version}],
    ['docs.delete', {version: empty.version}],
    ['docs.replace', {start: 0, end: 6, expected: 'Привет', text: 'Lost', version: empty.version}],
  ];
  for (const [name, args] of calls) {
    await t.rejects(name, args, /CAS|conflict/i);
    t.deepEqual(await t.call('docs.get'), doc); t.deepEqual(await t.call('docs.inspect'), info);
  }
});

for (const query of ['😀', '🚀', 'Пуск']) {
  test(`docs/search-utf16-offset-${query}`, async t => {
    await createDoc(t);
    const matches = await t.call('docs.search', {query});
    const offset = unicodeDoc.indexOf(query);
    t.deepEqual(matches, [{offset, line: unicodeDoc.slice(0, offset).split('\n').length}],
      'Search offsets must be usable directly as docs.replace UTF-16 indices');
  });
}

test('docs/search-repeated-ascii-and-empty-query', async t => {
  const text = 'go\ngo stop go'; await createDoc(t, text);
  t.deepEqual(await t.call('docs.search', {query: 'go'}), [
    {offset: 0, line: 1}, {offset: 3, line: 2}, {offset: 11, line: 2},
  ]);
  t.deepEqual(await t.call('docs.search', {query: 'missing'}), []);
  await t.rejects('docs.search', {query: ''}, /query.*empty/i);
});

test('plugins/registration-list-describe-and-history', async t => {
  const before = await t.call('plugins.list');
  t.ok(Array.isArray(before) && before.length > 0, 'Plugin list discovers real canonical repository manifests');
  const id = 'circuit';
  t.ok(before.some(p => p.id === id && p.enabled === true), 'Circuit plugin is discovered from plugins/circuit/plugin.json');
  const first = await t.call('plugins.create', {plugin: id, type: 'circuit'});
  t.equal(first.plugin, id); t.equal(first.type, 'circuit');
  t.equal((await object(t, first.id)).name, 'Circuit');
  const desc = await t.call('plugins.describe', {plugin: id});
  t.equal(desc.id, id); t.ok(Array.isArray(desc.objects) && desc.objects.includes('circuit'));
  t.ok(Array.isArray(desc.commands));
  await t.call('plugins.create', {plugin: id, type: 'circuit_resistor'});
  t.equal((await t.call('plugins.list')).filter(p => p.id === id).length, 1,
    'Creating another plugin object does not duplicate its registration');
  await history(t, 'undo'); t.equal((await inspect(t)).count, 1);
  await history(t, 'redo'); t.equal((await inspect(t)).count, 2);
  await t.call('scene.new');
  t.equal((await inspect(t)).count, 0);
  t.ok((await t.call('plugins.list')).some(p => p.id === id), 'Host registration survives document replacement');
});

test('plugins/invalid-registration-and-unknown-operation', async t => {
  const before = await t.call('plugins.list');
  for (const plugin of ['', '../outside', 'contains spaces', 'nonexistent_platform_probe'])
    await t.rejects('plugins.create', {plugin}, /plugin|Invalid|not found/i);
  t.deepEqual(await t.call('plugins.list'), before);
  t.equal((await inspect(t)).count, 0);
  await t.rejects('plugins.describe', {plugin: 'missing_platform_plugin'}, /not found/i);
  await t.rejects('plugins.command', {id: 'missing_platform_plugin', operation: 'status'}, /not found/i);
  await t.rejects('plugins.create', {plugin: 'circuit', type: 'undeclared_object_type'}, /does not declare|object/i);
  await t.call('plugins.create', {plugin: 'circuit', type: 'circuit'});
  const state = sceneSignature(await inspect(t));
  await t.rejects('plugins.command', {id: 'circuit', operation: 'missing_operation'}, /Undeclared|does not declare/i);
  t.deepEqual(sceneSignature(await inspect(t)), state);
});

test('plugins/native-no-argument-invocation', async t => {
  await t.call('plugins.create', {plugin: 'circuit', type: 'circuit'});
  const result = await t.call('plugins.command', {id: 'circuit', operation: 'status'});
  t.equal(result.plugin, 'circuit');
  t.equal(result.runtime, 'unavailable');
  t.equal(result.available, false);
});

test('plugins/native-argument-forwarding', async t => {
  await t.call('plugins.create', {plugin: 'circuit', type: 'circuit'});
  const before = sceneSignature(await inspect(t));
  // Per plugins/AGENTS.md, undeclared core commands must not be reachable through plugins.command
  await t.rejects('plugins.command', {
    id: 'circuit', operation: 'scene.create', args: {type: 'group', name: 'ViaPlugin'},
  }, /Undeclared|does not declare/i);
  await t.rejects('plugins.command', {
    id: 'circuit', operation: 'status', args: {unexpected: true},
  }, /Invalid plugin status arguments/i);
  t.deepEqual(sceneSignature(await inspect(t)), before);
});

test('isolation/authored-visibility-selection-and-history', async t => {
  const group = await create(t, 'group', 'Assembly');
  const child = await create(t, 'cube', 'Inside', {parent: group.hash});
  const other = await create(t, 'cube', 'Outside');
  const hidden = await create(t, 'cube', 'Hidden', {parent: group.hash});
  await t.call('scene.update', {id: hidden.hash, visible: false});
  await t.call('scene.select', {ids: [child.hash, other.hash], mode: 'object'});
  const before = await inspect(t), depth = await history(t);
  await t.call('scene.isolate', {entity: group.hash});
  const solo = await inspect(t);
  t.equal(solo.isolated, true);
  t.deepEqual(sceneSignature(solo), sceneSignature(before), 'Solo must preserve authored visibility, enabled, and transforms');
  t.deepEqual(solo.selection, before.selection, 'Explicit isolation does not silently change selection');
  t.deepEqual(await history(t), depth, 'Isolation must not add an Undo entry');
  await t.call('scene.clearIsolate');
  t.equal((await inspect(t)).isolated, false);
  t.deepEqual(sceneSignature(await inspect(t)), sceneSignature(before));
  t.deepEqual((await inspect(t)).selection, before.selection);
});

test('isolation/effective-export-includes-descendants-only', async t => {
  const group = await create(t, 'group', 'Assembly');
  await create(t, 'cube', 'Inside', {parent: group.hash});
  await create(t, 'cube', 'Outside');
  const hidden = await create(t, 'cube', 'Hidden', {parent: group.hash});
  await t.call('scene.update', {id: hidden.hash, visible: false});
  t.equal(await stlTriangles(t), 24, 'Two authored visible cubes before Solo');
  await t.call('scene.isolate', {entity: group.hash});
  t.equal(await stlTriangles(t), 12, 'Only the visible descendant of the isolated group is effective');
  const hash = await records(t);
  t.equal((await hash(null, 'all')).length, 4, 'HASH keeps every authored owner while isolated');
  await t.call('scene.clearIsolate');
  t.equal(await stlTriangles(t), 24);
});

test('isolation/toggle-selection-invalid-id-and-new', async t => {
  const item = await create(t, 'group', 'Selected');
  await t.call('scene.select', {ids: [item.hash]});
  await t.call('scene.isolate'); t.equal((await inspect(t)).isolated, true);
  await t.call('scene.isolate'); t.equal((await inspect(t)).isolated, false);
  const before = sceneSignature(await inspect(t));
  await t.rejects('scene.isolate', {entity: 0}, /alive|entity/i);
  t.deepEqual(sceneSignature(await inspect(t)), before);
  await t.call('scene.select', {ids: []});
  await t.call('scene.isolate'); t.equal((await inspect(t)).isolated, false);
  await t.call('scene.isolate', {entity: item.hash});
  await t.call('scene.new');
  t.equal((await inspect(t)).isolated, false);
  t.deepEqual((await inspect(t)).selection.objects, []);
});

test('files/save-as-open-hash-scene-docs-program-roundtrip', async t => withTemp(t, async dir => {
  const file = join(dir, 'сцена-😀.hash');
  const group = await create(t, 'group', 'Assembly');
  const cube = await create(t, 'cube', 'Part', {parent: group.hash, params: {'size x': 150}});
  await t.call('transform.apply', {ids: [group.hash], position: [100, 200, 300], rotation: [0, 25, 0]});
  await createDoc(t);
  await t.call('programs.set', {id: 'stored', source: 'formula * field.saved = 7', title: 'Сохранённая программа'});
  const before = sceneSignature(await inspect(t));
  await t.call('scene.saveAs', {path: file});
  t.ok((await stat(file)).size > 100); t.equal((await t.call('scene.file')).rootPath, file);
  await t.call('scene.new');
  t.equal((await t.call('scene.file')).rootPath, '');
  await t.call('scene.open', {path: file});
  t.deepEqual(sceneSignature(await inspect(t)), before);
  t.equal((await t.call('docs.get')).text, unicodeDoc);
  t.equal((await t.call('programs.get', {id: 'stored'})).message, 'formula * field.saved = 7');
  t.equal((await object(t, cube.hash)).triangles, 12);
  t.equal((await history(t)).undoDepth, 0, 'Open starts a fresh history');
}));

test('files/save-as-publishes-current-baseline-after-write', async t => withTemp(t, async dir => {
  await create(t, 'cube', 'Saved');
  const file = join(dir, 'root.hash');
  await t.call('scene.saveAs', {path: file});
  const current = await t.call('scene.file');
  t.deepEqual({state: current.state, rootModified: current.rootModified, base: current.baseVersion},
    {state: 'current', rootModified: false, base: current.diskVersion},
    'Successful Save As records the fully written bytes as its baseline');
}));

test('files/plain-save-reuses-binding-and-failed-save-preserves-it', async t => withTemp(t, async dir => {
  const file = join(dir, 'root.hash'), item = await create(t, 'group', 'Before');
  await t.call('scene.saveAs', {path: file});
  await t.call('scene.update', {id: item.hash, name: 'Saved again'});
  await t.call('scene.save');
  t.equal((await t.call('scene.file')).rootPath, file);
  const before = sceneSignature(await inspect(t));
  await t.rejects('scene.saveAs', {path: join(dir, 'missing-directory', 'fail.hash')}, /write|file/i);
  t.equal((await t.call('scene.file')).rootPath, file);
  t.deepEqual(sceneSignature(await inspect(t)), before);
  await t.call('scene.open', {path: file});
  t.equal((await object(t, item.hash)).name, 'Saved again');
}));

test('files/unbound-save-and-file-requests', async t => {
  await t.rejects('scene.save', {}, /path/i);
  await t.rejects('scene.file.reload', {baseVersion: 'none', version: 'none'}, /No open file/i);
  await t.call('scene.file.sync', {verify: true});
  const before = await inspect(t);
  for (const action of ['open', 'save', 'saveAs', 'export']) {
    const request = await t.call('scene.file.request', {action, name: 'temporary.hash'});
    t.equal(request.action, action); t.equal(request.pending, true);
    await t.call('scene.file.cancel');
    t.deepEqual(await inspect(t), before);
    t.equal((await t.call('scene.file')).rootPath, '', 'Queuing/cancelling does not perform native file I/O');
  }
});

test('files/request-rejects-unknown-action', async t => {
  await t.rejects('scene.file.request', {action: 'not-a-file-action'}, /action|invalid|unknown/i);
});

test('files/in-memory-save-as-preserves-binding-and-selection', async t => withTemp(t, async dir => {
  const file = join(dir, 'bound.hash'); await create(t, 'cube', 'In memory');
  await t.call('scene.saveAs', {path: file});
  const before = await inspect(t), disk = await readFile(file);
  const result = await t.call('scene.saveAs', {name: 'payload.hash', includeData: true, download: false});
  t.ok(result.bytes > 0); t.equal(Buffer.from(result.base64, 'base64url').length, result.bytes);
  t.deepEqual(await inspect(t), before); t.deepEqual(await readFile(file), disk);
  t.equal((await t.call('scene.file')).rootPath, file);
}));

test('files/merge-guid-collisions-one-undo-preserves-binding', async t => withTemp(t, async dir => {
  const part = join(dir, 'part.hash'), destination = join(dir, 'destination.hash');
  const parent = await create(t, 'group', 'Assembly');
  await create(t, 'cube', 'Part', {parent: parent.hash});
  await t.call('transform.apply', {ids: [parent.hash], position: [100, 20, -40]});
  await t.call('scene.saveAs', {path: part});
  await t.call('scene.saveAs', {path: destination});
  const before = sceneSignature(await inspect(t));
  await history(t, 'clear');
  await t.call('scene.merge', {url: part});
  const merged = await inspect(t), originalHashes = new Set(before.map(o => o.hash));
  t.equal(merged.count, 4); t.equal(new Set(merged.objects.map(o => o.hash)).size, 4);
  t.deepEqual(sceneSignature({...merged, objects: merged.objects.filter(o => originalHashes.has(o.hash))}), before);
  const additions = merged.objects.filter(o => !originalHashes.has(o.hash));
  const addedParent = additions.find(o => o.name === 'Assembly');
  t.equal(additions.find(o => o.name === 'Part').parent, addedParent.hash);
  t.vector(addedParent.pos, before.find(o => o.name === 'Assembly').pos);
  t.equal((await t.call('scene.file')).rootPath, destination);
  t.equal((await history(t)).undoDepth, 1);
  await history(t, 'undo'); t.deepEqual(sceneSignature(await inspect(t)), before);
  await history(t, 'redo'); t.deepEqual(sceneSignature(await inspect(t)), sceneSignature(merged));
}));

test('files/invalid-merge-preserves-scene-binding-and-history', async t => withTemp(t, async dir => {
  const bound = join(dir, 'bound.hash'), invalid = join(dir, 'truncated.hash');
  await create(t, 'cube', 'Destination'); await t.call('scene.saveAs', {path: bound});
  await writeFile(invalid, Buffer.from([1, 2, 3, 4]));
  const before = await inspect(t), depth = await history(t);
  await t.rejects('scene.merge', {url: invalid}, /HASH|truncated|invalid|failed/i);
  t.deepEqual(await inspect(t), before); t.deepEqual(await history(t), depth);
  t.equal((await t.call('scene.file')).rootPath, bound);
}));

test('files/share-roundtrip-preserves-authoring-without-file-binding', async t => {
  const cube = await create(t, 'cube', 'Shared');
  await t.call('transform.apply', {ids: [cube.hash], position: [13, 27, -50]});
  await createDoc(t); const before = sceneSignature(await inspect(t)), depth = await history(t);
  const shared = await t.call('scene.share');
  t.ok(/^https:\/\/[^#]+\/#scene=v1\.[A-Za-z0-9_-]+$/.test(shared.url));
  t.equal(shared.length, shared.url.length);
  t.deepEqual(sceneSignature(await inspect(t)), before); t.deepEqual(await history(t), depth);
  await t.call('scene.new'); await t.call('scene.open', {url: shared.url});
  t.deepEqual(sceneSignature(await inspect(t)), before);
  t.equal((await t.call('docs.get')).text, unicodeDoc);
  t.equal((await t.call('scene.file')).rootPath, '');
});

async function boundRoot(t, dir) {
  const path = join(dir, 'root.hash');
  const original = await create(t, 'group', 'Saved original');
  await t.call('scene.saveAs', {path});
  // Open is an explicit lifecycle step; the independent save-baseline test
  // above still fails if Save records the pre-flush empty-file stamp.
  await t.call('scene.open', {path});
  return {path, original};
}

test('files/external-root-change-wait-and-reviewed-reload', async t => withTemp(t, async dir => {
  const {path} = await boundRoot(t, dir);
  const initial = await t.call('scene.file');
  t.equal(initial.state, 'current'); t.equal(initial.baseVersion, initial.diskVersion);
  const unchanged = await t.call('scene.file.wait', {after: initial.latestCursor, timeoutMs: 0});
  t.equal(unchanged.latestCursor, initial.latestCursor);
  await externalScene(t, path, 'External version');
  const changed = await t.call('scene.file.changes', {offset: 0, limit: 1});
  t.equal(changed.rootModified, true); t.equal(changed.state, 'conflict');
  t.equal(changed.baseVersion, initial.baseVersion); t.ok(changed.diskVersion !== initial.diskVersion);
  t.ok(changed.latestCursor > initial.latestCursor); t.equal(changed.lastChange.kind, 'updated');
  const event = await t.call('scene.file.wait', {after: initial.latestCursor, timeoutMs: 0});
  t.equal(event.latestCursor, changed.latestCursor);
  const retained = await t.call('scene.file.changes', {cursor: changed.cursor});
  t.equal(retained.missed, false); t.equal(retained.lastChange.version, changed.diskVersion);
  await t.call('scene.file.reload', {baseVersion: changed.baseVersion, version: changed.diskVersion});
  t.deepEqual((await inspect(t)).objects.map(o => o.name), ['External version']);
  const reloaded = await t.call('scene.file');
  t.equal(reloaded.state, 'current'); t.equal(reloaded.rootModified, false);
  t.equal(reloaded.baseVersion, reloaded.diskVersion);
}));

test('files/local-authoring-marks-bound-document-dirty', async t => withTemp(t, async dir => {
  const {original} = await boundRoot(t, dir);
  t.equal((await t.call('scene.file')).dirty, false);
  await t.call('scene.update', {id: original.hash, name: 'Unsaved local draft'});
  t.equal((await object(t, original.hash)).name, 'Unsaved local draft');
  t.equal((await t.call('scene.file')).dirty, true, 'An unsaved local authoring edit must mark the root dirty');
}));

for (const token of ['baseVersion', 'version']) {
  test(`files/reload-rejects-stale-${token}`, async t => withTemp(t, async dir => {
    const {path, original} = await boundRoot(t, dir);
    await t.call('scene.update', {id: original.hash, name: 'Local draft'});
    await externalScene(t, path, 'External version');
    const changed = await t.call('scene.file.changes');
    const args = {baseVersion: changed.baseVersion, version: changed.diskVersion, [token]: 'stale-token'};
    const before = sceneSignature(await inspect(t)), disk = await readFile(path);
    await t.rejects('scene.file.reload', args, /conflict|version|stale/i);
    t.deepEqual(sceneSignature(await inspect(t)), before); t.deepEqual(await readFile(path), disk);
  }));
}

test('files/sync-never-overwrites-detected-external-change', async t => withTemp(t, async dir => {
  const {path} = await boundRoot(t, dir);
  await externalScene(t, path, 'External must survive');
  const changes = await t.call('scene.file.changes'); t.equal(changes.rootModified, true);
  const externalBytes = await readFile(path);
  // A conflict rejection is safe too. In either supported policy, externally
  // written data must not be overwritten by the stale in-memory document.
  const response = await t.raw('scene.file.sync', {verify: true});
  t.ok(response.ok || /conflict|modified|reload/i.test(response.message));
  const after = await readFile(path);
  t.ok(after.equals(externalBytes), 'scene.file.sync overwrote the detected external HASH version with stale scene bytes');
  if (response.ok) t.deepEqual((await inspect(t)).objects.map(o => o.name), ['External must survive']);
}));

async function linkedAssembly(t, dir) {
  const part = join(dir, 'part.hash'), assembly = join(dir, 'assembly.hash');
  await externalScene(t, part, 'Part one');
  const instance = await create(t, 'instance', 'Linked', {params: {file: part}});
  await t.call('scene.saveAs', {path: assembly});
  await t.call('scene.open', {path: assembly});
  return {part, assembly, instance};
}

test('files/instances-list-detect-linked-changes-and-wait', async t => withTemp(t, async dir => {
  const {part, instance} = await linkedAssembly(t, dir);
  const files = await t.call('instance.files');
  t.equal(files.length, 1); t.equal(files[0].path, part); t.equal(files[0].error, null);
  const before = await t.call('scene.file'); t.equal(before.fileInstances, 1);
  t.equal(before.parts[0].hash, instance.hash); t.equal(before.parts[0].modified, false);
  await externalScene(t, part, 'Part changed');
  const changes = await t.call('scene.file.changes');
  t.equal(changes.lastChange.kind, 'linked'); t.equal(changes.parts[0].modified, true);
  t.ok(changes.parts[0].revision > before.parts[0].revision);
  t.ok(changes.parts[0].version !== before.parts[0].version);
  t.ok(changes.changes.some(c => c.id === instance.hash));
  const waited = await t.call('scene.file.wait', {after: before.latestCursor, timeoutMs: 0});
  t.equal(waited.latestCursor, changes.latestCursor);
  await t.call('scene.new'); t.deepEqual(await t.call('instance.files'), []);
  const cleared = await t.call('scene.file');
  t.equal(cleared.rootPath, ''); t.deepEqual(cleared.parts, []); t.equal(cleared.fileInstances, 0);
}));

test('files/instances-have-evaluated-external-geometry', async t => withTemp(t, async dir => {
  await linkedAssembly(t, dir);
  t.equal(await stlTriangles(t), 12, 'A visible instance must export its valid linked cube');
}));

test('files/instances-sync-rebuilds-updated-external-geometry', async t => withTemp(t, async dir => {
  const {part} = await linkedAssembly(t, dir);
  await withPeer(t, async peer => {
    await create(peer, 'cube', 'Part A'); await create(peer, 'cube', 'Part B');
    await peer.call('scene.saveAs', {path: part});
  });
  t.equal((await t.call('scene.file.changes')).parts[0].modified, true);
  await t.call('scene.file.sync', {verify: true});
  t.equal(await stlTriangles(t), 24, 'Sync must evaluate both cubes from the updated linked file');
}));

test('files/instance-localization-loads-current-data-and-history', async t => withTemp(t, async dir => {
  const {part, instance} = await linkedAssembly(t, dir);
  await externalScene(t, part, 'Current external data');
  await history(t, 'clear'); await t.call('scene.convert', {id: instance.hash});
  t.deepEqual(await t.call('instance.files'), []);
  t.ok((await inspect(t)).objects.some(o => o.name === 'Current external data'));
  t.equal(await stlTriangles(t), 12);
  t.equal((await history(t)).undoDepth, 1);
  await history(t, 'undo'); t.equal((await t.call('instance.files')).length, 1);
  await history(t, 'redo'); t.deepEqual(await t.call('instance.files'), []);
  t.equal(await stlTriangles(t), 12);
}));

for (const type of ['light', 'pointLight']) {
  test(`lights/${type}/configure-transform-undo-redo`, async t => {
    const light = await create(t, type, `Configured ${type}`);
    const original = (await inspect(t)).lights.find(l => l.hash === light.hash);
    await history(t, 'clear');
    await t.call('light.configure', {entity: light.hash, r: 0.2, g: 0.4, b: 0.8,
      intensity: 7.25, radius: 0.35, showHelper: false});
    const changed = (await inspect(t)).lights.find(l => l.hash === light.hash);
    t.vector(changed.color, [0.2, 0.4, 0.8], 1e-6); t.near(changed.intensity, 7.25);
    t.equal((await history(t)).undoDepth, 1);
    const read = await records(t), meta = await read(light.hash, 'parameters');
    t.equal(meta?.lightKind === 'point', type === 'pointLight', 'Persisted light kind agrees with creation type');
    const lightRecord = await read(light.hash, 'light');
    t.near(lightRecord[0], 725); t.near(lightRecord[2], 0.35, 1e-6);
    await history(t, 'undo');
    t.deepEqual((await inspect(t)).lights.find(l => l.hash === light.hash), original);
    await history(t, 'redo');
    t.deepEqual((await inspect(t)).lights.find(l => l.hash === light.hash), changed);
    const matrixBefore = Array.from(await (await records(t))(light.hash, 'matrix'));
    await t.call('transform.apply', {ids: [light.hash], position: [100, 200, 300], rotation: [20, 35, 45]});
    t.vector((await object(t, light.hash)).pos, [0.1, 0.2, 0.3]);
    const direction = (await inspect(t)).lights.find(l => l.hash === light.hash).direction;
    t.near(Math.hypot(...direction), 1, 1e-5);
    const matrixAfter = Array.from(await (await records(t))(light.hash, 'matrix'));
    t.ok(matrixAfter.some((v, i) => v !== matrixBefore[i]));
    await history(t, 'undo');
    t.deepEqual(Array.from(await (await records(t))(light.hash, 'matrix')), matrixBefore);
    await history(t, 'redo');
    t.deepEqual(Array.from(await (await records(t))(light.hash, 'matrix')), matrixAfter);
  });
}

test('lights/ranges-target-validation-and-partial-update', async t => {
  const a = await create(t, 'light', 'A'), b = await create(t, 'pointLight', 'B');
  const beforeB = (await inspect(t)).lights.find(l => l.hash === b.hash);
  await t.call('light.configure', {entity: a.hash, r: 0.25, intensity: 0, radius: 0.01});
  const aLight = (await inspect(t)).lights.find(l => l.hash === a.hash);
  t.near(aLight.color[0], 0.25); t.near(aLight.intensity, 0);
  t.deepEqual((await inspect(t)).lights.find(l => l.hash === b.hash), beforeB);
  const group = await create(t, 'group', 'Not a light');
  const before = await inspect(t), depth = await history(t);
  await t.rejects('light.configure', {entity: group.hash, intensity: 9}, /not a Light/i);
  t.deepEqual(await inspect(t), before); t.deepEqual(await history(t), depth);
});

test('camera/configure-all-registered-properties-and-history', async t => {
  const camera = await create(t, 'camera', 'Lens');
  const before = await cameraState(t, camera.hash);
  await history(t, 'clear');
  await t.call('camera.configure', {entity: camera.hash, fov: 76, resX: 720, resY: 480,
    samples: 8, usePathTracer: false, realtime: false, realtimeDuringNav: false,
    environment: 'off', envImagePath: 'authored-environment.hdr'});
  const after = await cameraState(t, camera.hash);
  t.deepEqual(after.params, {'resolution x': 720, 'resolution y': 480, samples: 8,
    renderer: 'Viewport', realtime: 'off', 'realtime during navigation': false,
    environment: 'off', 'environment image': 'authored-environment.hdr', fov: 76});
  t.deepEqual(after.matrix, before.matrix, 'Optical configuration preserves authored placement');
  t.equal((await history(t)).undoDepth, 1);
  await history(t, 'undo'); t.deepEqual(await cameraState(t, camera.hash), before);
  await history(t, 'redo'); t.deepEqual(await cameraState(t, camera.hash), after);
});

test('camera/fov-boundaries-and-invalid-target', async t => {
  const camera = await create(t, 'camera', 'Lens');
  for (const fov of [10, 45, 140]) {
    await t.call('camera.configure', {entity: camera.hash, fov});
    t.near((await cameraState(t, camera.hash)).params.fov, fov);
  }
  await t.call('camera.configure', {entity: camera.hash, fov: 0, resX: 1, resY: 99999, samples: 0});
  const clamped = (await cameraState(t, camera.hash)).params;
  t.equal(clamped.fov, 10); t.equal(clamped['resolution x'], 64);
  t.equal(clamped['resolution y'], 8192); t.equal(clamped.samples, 1);
  const group = await create(t, 'group', 'Not a camera');
  await t.rejects('camera.configure', {entity: group.hash, fov: 60}, /not a Camera/i);
  t.deepEqual((await cameraState(t, camera.hash)).params, clamped);
});

test('camera/authored-frame-survives-unrelated-undo', async t => {
  const parent = await create(t, 'group', 'Rig');
  const camera = await create(t, 'camera', 'Lens', {parent: parent.hash});
  await t.call('transform.apply', {ids: [parent.hash], position: [300, -20, 70], rotation: [0, 25, 0]});
  await t.call('transform.apply', {ids: [camera.hash], position: [100, 200, 300], rotation: [12, 35, -8]});
  await t.call('camera.configure', {entity: camera.hash, fov: 68});
  const authored = await cameraState(t, camera.hash), world = (await object(t, camera.hash)).pos;
  const other = await create(t, 'cube', 'Unrelated');
  await t.call('transform.apply', {ids: [other.hash], position: [25, 50, 75]});
  await history(t, 'undo');
  t.deepEqual(await cameraState(t, camera.hash), authored); t.deepEqual((await object(t, camera.hash)).pos, world);
  await history(t, 'redo');
  t.deepEqual(await cameraState(t, camera.hash), authored); t.deepEqual((await object(t, camera.hash)).pos, world);
});

for (const capability of ['near', 'far', 'projection']) {
  test(`camera/required-${capability}-capability`, async t => {
    const schema = t.schemas.get('camera.configure');
    const names = schema.params.map(p => p.name);
    const pattern = capability === 'projection' ? /ortho|perspective|projection/i : new RegExp(capability, 'i');
    t.ok(names.some(name => pattern.test(name)),
      `camera.configure lacks required ${capability} control; registered keys: ${names.join(', ')}`);
    // Fail on absent capability instead of sending invented, unregistered keys.
  });
}

test('catalogue/portable-families-and-preset-lists', async t => {
  const before = await inspect(t);
  const catalogue = await t.call('scene.catalogue', {type: 'all'});
  for (const family of ['solids', 'hardware', 'splines', 'generators', 'scene', 'plants', 'stock']) {
    t.ok(Array.isArray(catalogue[family]) && catalogue[family].length > 0, `Nonempty ${family} catalogue`);
    t.equal(new Set(catalogue[family]).size, catalogue[family].length, `Unique ${family} entries`);
  }
  t.deepEqual(catalogue.stock, ['car', 'human']);
  t.equal(catalogue.plants.length, 16);
  t.ok(catalogue.scene.includes('light') && catalogue.scene.includes('pointLight') && catalogue.scene.includes('camera'));
  t.deepEqual(await inspect(t), before, 'Catalogue discovery does not create objects');
});

test('stock/required-create-command', async t => {
  t.ok(t.schemas.has('stock.create'),
    'Required stock.create is absent from bridge.listTools; preset/range/geometry/history cannot be invoked through an unregistered API');
});
for (const type of ['car', 'human']) {
  test(`stock/catalogue-${type}-creation`, async t => {
    t.ok((await t.call('scene.catalogue', {type: 'stock'})).stock.includes(type));
    const item = await create(t, type, `Catalogue ${type}`);
    const geometry = await t.call('mesh.inspect', {id: item.hash});
    t.ok(geometry.triangleCount > 0 && geometry.vertexCount > 0, 'Stock asset has actual generated geometry');
    await history(t, 'undo'); t.equal((await inspect(t)).count, 0);
    await history(t, 'redo'); t.ok((await object(t, item.hash)).triangles > 0);
  });
}

const plantPresets = ['oak', 'spruce', 'pine', 'birch', 'palm', 'willow', 'bush', 'fern',
  'grass', 'daisy', 'poppy', 'lavender', 'iris', 'poplar', 'shrub', 'tall-grass'];
// Test all 16 canonical presets advertised by scene.catalogue.
for (const preset of plantPresets) {
  test(`plants/${preset}/geometry-parameters-history`, async t => {
    const catalogue = await t.call('scene.catalogue', {type: 'plants'});
    t.ok(catalogue.plants.includes(preset), `scene.catalogue advertises ${preset}`);
    const result = await t.call('plant.create', {preset, growth: 70, density: 20, seed: 42});
    const plant = await object(t, result.guid);
    t.equal(plant.kind, 'PL'); t.ok(plant.vertices > 0 && plant.triangles > 0);
    const geometry = await t.call('mesh.inspect', {id: plant.hash, vertices: [0], faces: [0]});
    t.ok(geometry.vertexCount > 0 && geometry.triangleCount > 0);
    const params = (await (await records(t))(plant.hash, 'parameters')).library.params;
    t.equal(params.type, preset); t.equal(params.growth, 70); t.equal(params['leaf density'], 20); t.equal(params.seed, 42);
    t.equal((await history(t)).undoDepth, 1, 'Plant creation is one Undo step');
    await history(t, 'undo'); t.equal((await inspect(t)).count, 0);
    await history(t, 'redo');
    const restored = await object(t, plant.hash);
    t.equal(restored.vertices, plant.vertices); t.equal(restored.triangles, plant.triangles);
    t.deepEqual((await (await records(t))(plant.hash, 'parameters')).library.params, params);
  });
}
for (const unsupported of ['bamboo', 'cactus', 'ivy']) {
  test(`plants/catalogue-excludes-unsupported-${unsupported}`, async t => {
    const catalogue = await t.call('scene.catalogue', {type: 'plants'});
    t.ok(!catalogue.plants.includes(unsupported), `scene.catalogue must not advertise unsupported ${unsupported}`);
    const before = await inspect(t), depth = await history(t);
    await t.rejects('plant.create', {preset: unsupported}, /preset|invalid|unknown/i);
    t.deepEqual(await inspect(t), before); t.deepEqual(await history(t), depth);
  });
}

test('plants/range-boundaries-and-deterministic-seed', async t => {
  for (const [growth, density, seed] of [[1, 1, 1], [100, 100, 99999], [50, 35, 42]]) {
    await t.call('scene.new');
    const first = await t.call('plant.create', {preset: 'grass', growth, density, seed});
    const params = (await (await records(t))(first.guid, 'parameters')).library.params;
    t.equal(params.growth, growth); t.equal(params['leaf density'], density); t.equal(params.seed, seed);
    const bytes1 = await exported(t, 'stl');
    await t.call('scene.new');
    await t.call('plant.create', {preset: 'grass', growth, density, seed});
    const bytes2 = await exported(t, 'stl');
    t.deepEqual(bytes2, bytes1, 'The same authored seed and parameters reproduce the same geometry');
  }
});

test('plants/zero-growth-and-zero-ground-density-are-empty', async t => {
  for (const [growth, density] of [[0, 0], [0, 20], [70, 0]]) {
    await t.call('scene.new');
    const plant = await t.call('plant.create', {preset: 'grass', growth, density, seed: 1});
    const mesh = await t.call('mesh.inspect', {id: plant.guid});
    t.equal(mesh.vertexCount, 0); t.equal(mesh.triangleCount, 0);
    const params = (await (await records(t))(plant.guid, 'parameters')).library.params;
    t.equal(params.growth, growth); t.equal(params['leaf density'], density);
  }
});

test('plants/invalid-preset-rejects-without-mutation', async t => {
  const before = await inspect(t), depth = await history(t);
  await t.rejects('plant.create', {preset: 'not-a-plant-preset'}, /preset|invalid|unknown/i);
  t.deepEqual(await inspect(t), before); t.deepEqual(await history(t), depth);
});

// A deliberately small harness: failed assertions stay failures and the next
// independent case still runs. This file never creates tests/results or changes
// native production sources, and stdout is the complete machine-readable report.
const filter = process.argv.find(arg => arg.startsWith('--filter='))?.slice(9) || '';
const report = {suite: 'pro-api-behavior-platform', qualification: 'Linux CPU C++ CommandBus; no DOM, DX12, WebGPU or hardware certification',
  passed: 0, failed: 0, assertions: 0, calls: 0, cleanupFailures: 0, tools: [], results: []};
const used = new Set();
const compact = value => JSON.parse(JSON.stringify(value, (key, v) =>
  typeof v === 'string' && v.length > 2000 ? `<${v.length} characters>` : v));
for (const entry of cases.filter(c => !filter || c.id.includes(filter))) {
  const row = {id: entry.id, status: 'FAIL', assertions: 0, calls: 0};
  const start = performance.now(), trace = [];
  let bridge;
  try {
    bridge = await connect();
    const makeContext = b => {
      const schemas = new Map(b.listTools().map(s => [s.name, s]));
      report.registeredToolCount = schemas.size;
      const validate = (name, args) => {
        const schema = schemas.get(name);
        assert.ok(schema, `Tool is not registered: ${name}`);
        const params = new Set(schema.params.map(p => p.name));
        for (const key of Object.keys(args)) assert.ok(params.has(key), `Unregistered argument ${name}.${key}`);
      };
      const account = (name, args) => { ++row.calls; used.add(name); trace.push({name, args: compact(args)}); };
      const t = {
        bridge: b, schemas, forBridge: makeContext,
        async call(name, args = {}) { validate(name, args); account(name, args); return b.call(name, args); },
        // Raw envelopes are essential: api.batch carries results at top level,
        // which the existing convenience decoder intentionally does not expose.
        async raw(name, args = {}) { account(name, args); return b.request({op: 'call', tool: name, args}); },
        async batch(args) { validate('api.batch', args); return t.raw('api.batch', args); },
        ok(value, message) { ++row.assertions; assert.ok(value, message); },
        equal(actual, expected, message) { ++row.assertions; assert.equal(actual, expected, message); },
        deepEqual(actual, expected, message) { ++row.assertions; assert.deepEqual(actual, expected, message); },
        near(actual, expected, tolerance = 1e-9) {
          ++row.assertions;
          assert.ok(Number.isFinite(actual) && Math.abs(actual - expected) <= tolerance,
            `Expected ${actual} to equal ${expected} within ${tolerance}`);
        },
        vector(actual, expected, tolerance = 1e-6) {
          t.equal(actual.length, expected.length);
          actual.forEach((v, i) => t.near(v, expected[i], tolerance));
        },
        async rejects(name, args, pattern) {
          ++row.assertions;
          await assert.rejects(() => t.call(name, args), pattern, `${name} must reject invalid input`);
        },
      };
      return t;
    };
    const t = makeContext(bridge);
    await t.call('scene.new');
    await entry.run(t);
    row.status = 'PASS';
  } catch (error) {
    row.error = {message: error.message, code: error.code,
      ...(error.actual === undefined ? {} : {actual: compact(error.actual)}),
      ...(error.expected === undefined ? {} : {expected: compact(error.expected)})};
    row.trace = trace;
  } finally {
    if (bridge) {
      try {
        const exit = await bridge.close();
        if (exit.code !== 0 || exit.protocolError) throw Error(JSON.stringify(exit));
      } catch (error) {
        ++report.cleanupFailures; row.status = 'FAIL'; row.cleanupError = error.message;
      }
    }
    row.ms = Math.round((performance.now() - start) * 10) / 10;
    ++report[row.status === 'PASS' ? 'passed' : 'failed'];
    report.assertions += row.assertions; report.calls += row.calls;
    report.results.push(row);
    console.log(`[platform] ${row.status} ${row.id} (${row.assertions} assertions, ${row.calls} calls)`);
    if (row.error) console.log('  ' + row.error.message.split('\n').slice(0,8).join('\n  '));
  }
}
report.tools = [...used].sort();
report.total = report.results.length;
console.log(`PLATFORM SUMMARY: ${report.passed} passed, ${report.failed} failed, ${report.total} total; ${report.assertions} assertions, ${report.calls} calls; ${report.cleanupFailures} cleanup failures.`);
if (process.argv.includes('--json')) console.log('PLATFORM_RESULT ' + JSON.stringify(report));
if (!report.total) { console.error('No platform test cases matched the filter.'); process.exitCode = 2; }
else process.exitCode = report.failed ? 1 : 0;
