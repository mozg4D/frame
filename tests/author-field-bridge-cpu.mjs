import assert from 'node:assert/strict';
import {test} from 'node:test';
import {authorRuntime, frameWasm} from './scene-data-runtime.mjs';

const nodesFor = size => Array.from({length: size}, (_, i) => ({
  id: i + 1, nativeHash: (i + 1).toString(16).padStart(32, '0'),
  type: 'group', name: 'Probe ' + i, visible: true
}));

test('B2-05 author text reuses the WASM destination until the scratch arena moves', () => {
  const encodeInto = TextEncoder.prototype.encodeInto;
  const views = [];
  let capacity;
  TextEncoder.prototype.encodeInto = function(text, target) {
    capacity ??= target.byteLength;
    views.push(target);
    return encodeInto.call(this, text, target);
  };
  try {
    const owner = nodesFor(1)[0].nativeHash;
    for (let i = 0; i < 2; i++) {
      assert.equal(frameWasm.authorValidateText(1, owner), true);
      assert.equal(frameWasm.authorValidateText(0, '__proto__'), true);
      assert.equal(frameWasm.authorValidateText(0, 'ordinary'), false);
      assert.equal(frameWasm.validateFieldText(0, 'Valid 📐'), true);
      assert.equal(frameWasm.validateFieldText(1, 'bad\ud800'), false);
      assert.equal(frameWasm.validateFieldText(2, 'Ω'.repeat(16384)), true);
      assert.equal(frameWasm.validateFieldText(2, 'Ω'.repeat(16385)), false);
    }
    assert.equal(views.length, 6);
    assert.ok(views[0] === views[1] && views[1] === views[2]);
    assert.ok(views[3] === views[4] && views[4] === views[5]);
    if (capacity < 32772) assert.ok(views[3] !== views[0]);
  } finally {
    TextEncoder.prototype.encodeInto = encodeInto;
  }
});

test('B2-05 UTF-16 names and write preflight preserve order on shared scratch', () => {
  const nodes = nodesFor(128);
  let commits = 0;
  const {FrameAuthorData: store, FrameFields: fields} = authorRuntime({
    nodes, commit(fn) { fn(); commits++; store.changed(); }
  });
  const reads = nodes.map(({nativeHash: owner}) => ({owner, field: 'name'}));
  const before = fields.readBatch(reads).items;
  const edits = before.map((r, i) => ({...r, value: 'Δ 😀 ' + i}));
  const bad = edits.map((r, i) => i === 127 ? {...r, value: 'bad\udfff'} : r);
  assert.throws(() => fields.write(bad), {code: 'INVALID_ARGUMENT'});
  assert.deepEqual(fields.readBatch(reads).items, before);
  assert.equal(commits, 0);
  const results = fields.write(edits);
  assert.deepEqual(results.map(r => r.value), edits.map(r => r.value));
  assert.equal(commits, 1);
  assert.deepEqual(fields.write(results), results);
  assert.throws(() => fields.write(edits), {code: 'CONFLICT'});
  assert.equal(commits, 1);
  assert.deepEqual(fields.readBatch(reads).items, results);
});
