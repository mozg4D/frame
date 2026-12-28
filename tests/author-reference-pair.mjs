// G13-04. Use the document-author-checks helpers from the paired host suite.
import assert from 'node:assert/strict';
import {checkAuthor, guid, history, replace, save} from './document-author-checks.mjs';

const escaped = 'param:"Ω"\\📐';
const boundary = 'param:' + 'x'.repeat(120) + '📐';

function fixture(owner, revision = 0) {
  const id = guid(7), unresolved = {kind: 'record', owner: 'scene', id, unresolved: true};
  const refs = [
    {kind: 'field', owner, field: escaped},
    {kind: 'object', owner},
    {kind: 'field', owner, field: revision ? 'visible' : 'name'},
    {kind: 'record', owner: 'scene', id},
    {...unresolved},
    {kind: 'field', owner, field: boundary},
    {...unresolved},
    {kind: 'field', owner, field: escaped},
    {kind: 'record', owner, id},
    {kind: 'object', owner: guid(812)},
    {kind: 'record', owner: 'scene', id: guid(813)}
  ];
  const statuses = [
    'unsupported-field', 'available', 'available', 'available', 'unresolved-reference',
    'unsupported-field', 'unresolved-reference', 'unsupported-field',
    'missing-record', 'missing-owner', 'missing-record'
  ];
  if (revision) {
    refs.push(refs.shift());
    statuses.push(statuses.shift());
  }
  const record = {
    id, revision, name: 'Typed links', kind: 'opaque', refs,
    payload: {format: 'frame.test', version: 1, data: {
      owner, field: escaped, unresolved: true,
      nested: [{label:'Beam\b\f\t\r\n\"\\\u0001📐',values:[1.2345678901234567e-15,2**50+0.25,Number.MAX_SAFE_INTEGER]}]
    }}
  };
  return {revision: revision + 1, records: [record], statuses};
}

async function reopen(call, file, owner, label) {
  const check = revision => checkAuthor(call, 'scene', fixture(owner, revision), label);
  await call('scene.open', file);
  const before = await check(0);
  await replace(call, 'scene', fixture(owner, 1).records, before);
  await check(1);
  await history(call, 'undo');
  const pending = await check(0);
  const depths = async () => {
    const {undoDepth, redoDepth} = await history(call, 'status');
    return [undoDepth, redoDepth];
  };
  assert.deepEqual(await depths(), [0, 1], label);
  for (const bad of [
    {kind: 'field', owner, field: boundary + 'x'},
    {kind: 'object', owner, unresolved: false}
  ]) {
    const {records} = fixture(owner, 1);
    records[0].refs.push(bad);
    await assert.rejects(() => replace(call, 'scene', records, pending),
      e => e.code ? e.code === 'INVALID_ARGUMENT' : /invalid.*reference/i.test(e.message),
      label + ' invalid reference');
    assert.deepEqual(await check(0), pending);
    assert.deepEqual(await depths(), [0, 1], label);
  }
  await replace(call, 'scene', fixture(owner).records, pending);
  assert.deepEqual(await check(0), pending);
  assert.deepEqual(await depths(), [0, 1], label);
  await history(call, 'redo');
  await check(1);
  return save(call);
}

// Supply two isolated throwing Frame API adapters. Both readers receive exactly
// the same bytes, then return an edited HASH to the original writer.
export async function authorReferenceInterchange(web, desktop) {
  const hosts = [['Web', web], ['EXE', desktop]], results = [];
  for (const [writer, from] of hosts) {
    await from('scene.new');
    const {hash: owner} = await from('scene.create', {type: 'group', name: 'Link owner'});
    await replace(from, 'scene', fixture(owner).records);
    await checkAuthor(from, 'scene', fixture(owner), 'G13-04 ' + writer + ' initial');
    const file = await save(from);
    for (const [reader, to] of hosts) {
      const label = 'G13-04 ' + writer + ' to ' + reader;
      console.log('START', label);
      const edited = await reopen(to, file, owner, label);
      await from('scene.open', edited);
      await checkAuthor(from, 'scene', fixture(owner, 1), label + ' return');
      results.push({id: 'G13-04', writer, reader});
      console.log('PASS', label);
    }
  }
  for (const [, call] of hosts) await call('scene.new');
  return results;
}
