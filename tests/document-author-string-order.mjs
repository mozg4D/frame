import assert from 'node:assert/strict';
import {isDeepStrictEqual} from 'node:util';
import {FrameValue} from './hash-codec-fixture.mjs';

// G11-06. With refs before payload, the repeated string moves from dictionary
// index 127 to 128 at the 111th owner. The 9999 references then cost one more
// byte each. All three inputs leave 4096 bytes for the public request wrapper.
const sizes = new Map([[110, 694232], [111, 694225], [256, 693210]]);
export function authorStringOrderRecords(count, revision = 0) {
  const units = sizes.get(count);
  assert.ok(units);
  const refs = Array.from({length: count}, (_, i) => ({
    kind: 'object', owner: (i + 1).toString(16).padStart(32, '0')
  }));
  const data = {
    a: Array(10000).fill('hot'),
    b: '一'.repeat(units) + 'x'.repeat(count === 256 ? 4 : 5),
    c: '丁'.repeat(units)
  };
  return [{
    id: 'a'.repeat(32), kind: 'opaque', name: revision ? 'After' : 'Codec',
    payload: {data, format: 'test.fmt', version: 1}, refs, revision
  }];
}

const owner = 'scene';
async function read(call, revision, records, label) {
  const state = await call('authorData.get', {owner});
  assert.equal(state.data.revision, revision, label + ' envelope revision');
  assert.ok(isDeepStrictEqual(state.data.records, records), label + ' exact payload and references');
  return {epoch: state.epoch, revision};
}

export async function authorStringOrderWrite(call, count, revision, label) {
  const before = revision ? authorStringOrderRecords(count) : [];
  const expected = await read(call, revision, before, label);
  const records = authorStringOrderRecords(count, revision);
  const request = {owner, expected, records};
  assert.equal(FrameValue.encode({records, revision: revision + 1, version: 1}).length, 4190208);
  assert.ok(FrameValue.encode(request).length <= 4194304, label + ' complete public request fits');
  await call('authorData.replace', request);
  return read(call, revision + 1, records, label);
}

// Use the paired runner's existing HASH export and transfer-release helper.
export async function authorStringOrderInterchange(web, desktop, save) {
  const results = [];
  for (const count of sizes.keys()) {
    const label = 'G11-06-order-' + count;
    console.log('START', label);
    await web('scene.new');
    await authorStringOrderWrite(web, count, 0, label + ' Web');
    await desktop('scene.open', await save(web));
    const expected = await authorStringOrderWrite(desktop, count, 1, label + ' EXE');
    const records = authorStringOrderRecords(count, 1);
    await desktop('authorData.replace', {owner, expected, records});
    assert.deepEqual(await read(desktop, 2, records, label + ' no-op'), expected);
    await web('scene.open', await save(desktop));
    await read(web, 2, records, label + ' Web return');
    results.push({id: label, count});
    console.log('PASS', label);
  }
  for (const call of [web, desktop]) await call('scene.new');
  return results;
}
