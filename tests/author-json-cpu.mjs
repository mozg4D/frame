import assert from 'node:assert/strict';
import {test} from 'node:test';
import {authorRuntime, frameWasm} from './scene-data-runtime.mjs';
import {FrameValue} from './hash-codec-fixture.mjs';

const owner = 'a'.repeat(32);
const row = i => ({
  id: (i + 1).toString(16).padStart(32, '0'), revision: 0,
  name: 'Record ' + i, kind: 'source', payload: {language: 'text', text: 'Unicode 📐 ' + i},
  refs: [{kind: 'field', owner, field: 'name'}]
});
const {FrameAuthorData: data} = authorRuntime();
const invalid = e => e.code === 'INVALID_ARGUMENT';

test('B2-02 detached JSON keeps primitive precision, aliases by value and stable binary order', () => {
  const leaf = Object.assign(Object.create(null), {beta: [null, true, -0, Number.MIN_VALUE], alpha: '密😀'});
  const input = {c: leaf, a: [leaf, leaf], b: null};
  const copy = data.json(input);
  const expected = {beta: [null, true, -0, Number.MIN_VALUE], alpha: '密😀'};
  assert.deepEqual(copy, {c: expected, a: [expected, expected], b: null});
  assert.deepEqual(FrameValue.encode(copy), FrameValue.encode(input));
  assert.notEqual(copy.c, copy.a[0]);
  assert.notEqual(copy.a[0].beta, copy.a[1].beta);
  leaf.beta[2] = 2;
  copy.c.beta[2] = 3;
  assert.ok(Object.is(copy.a[0].beta[2], -0));
  const siblings = {a: new Proxy({}, {ownKeys() { siblings.b = 3; return []; }}), b: 1};
  assert.deepEqual(data.json(siblings), {a: {}, b: 1});
});

test('B2-02 refusal never invokes a getter and does not cache acceptance of a shape', () => {
  let hits = 0;
  const cycle = {}; cycle.self = cycle;
  const read = {get value() { hits++; return 'owner'; }};
  const shared = {value: 'ok'};
  const good = data.json([shared, shared]);
  assert.equal(good[1].value, 'ok');
  for (const bad of [
    cycle, [shared, read], [shared, {value: Infinity}], 'bad\ud800', {['\udfff']: 0},
    {['x'.repeat(257)]: 1}, {['__proto__']: 1}, {constructor: 1}, {prototype: 1},
    new Date(), new Uint8Array(1), Object.create({hidden: 1}), {toJSON() { hits++; }},
    Object.defineProperty({}, 'value', {value: 2}), {[Symbol()]: true}, Array(1),
    Object.assign(['a'], {'01': 'a'}), Object.assign([], {'-1': 0}), Object.assign([], {extra: 0}),
    Object.assign([], {[Symbol()]: 0}), Object.defineProperty([], 0, {enumerable: true, get() { hits++; }})
  ]) assert.throws(() => data.json(bad), invalid);
  assert.equal(hits, 0);
  const key = '📐'.repeat(128);
  assert.deepEqual(data.json({[key]: true}), {[key]: true});
  assert.throws(() => data.json(Array(8192).fill({[key]: 0})), /text limit/);
  const nested = Array.from({length: data.limits.depth}).reduce(v => [v], null);
  assert.deepEqual(data.json(nested), nested);
  assert.throws(() => data.json([nested]), /structural limit/);
});

test('B2-02 shared WASM key checks scale with distinct property names', () => {
  const calls = [];
  const traced = Object.create(frameWasm);
  Object.defineProperty(traced, 'authorValidateText', {value(kind, value) {
    if (kind === 0) calls.push(value);
    return frameWasm.authorValidateText(kind, value);
  }});
  const records = Array.from({length: 512}, (_, i) => row(i));
  const envelope = {records, revision: 1, version: 1};
  globalThis.frameWasm = traced;
  try {
    assert.deepEqual(data.envelope(envelope), envelope);
    assert.ok(calls.length <= 12, '512-record key crossings: ' + calls.length);
    calls.length = 0;
    const writes = records.slice(0, 128).map(({id}) => ({
      owner: id, field: 'name', value: 'name', epoch: 'e', revision: 1
    }));
    assert.deepEqual(data.json({writes}), {writes});
    assert.ok(calls.length <= 6, '128-field key crossings: ' + calls.length);
    assert.throws(() => data.json([row(0), {...row(1), constructor: null}]), invalid);
  } finally {
    globalThis.frameWasm = frameWasm;
  }
});

test('B2-03 CAS uses one detached owner snapshot through an unchanged replacement', () => {
  let reads = 0, commits = 0, writes = 0;
  const {FrameAuthorData: store} = authorRuntime({commit(fn) { commits++; fn(); }});
  const root = {version: 1, revision: 5, records: [row(0)]};
  store.attach(() => { reads++; return root; }, () => { writes++; });
  const expected = {epoch: store.epoch, revision: 5};
  const input = structuredClone(root.records);
  const result = store.replace('scene', expected, input);
  assert.equal(reads, 1);
  assert.deepEqual(result.data, root);
  result.data.records[0].payload.text = 'changed externally';
  input[0].refs[0].field = 'visible';
  assert.deepEqual(root.records, [row(0)]);
  assert.throws(() => store.replace('scene', {...expected, revision: 4}, input), {code: 'CONFLICT'});
  assert.throws(() => store.replace('invalid', {...expected, epoch: 'stale'}, []), {code: 'CONFLICT'});
  assert.equal(reads, 2);
  assert.equal(commits, 0);
  assert.equal(writes, 0);
});
