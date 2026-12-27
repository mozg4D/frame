// CPU contract for the actual FrameAuthorData adapter and shipped WASM planner.
// The stack below supplies snapshots only. End-to-end editor replay is checked separately.
import assert from 'node:assert/strict';
import {authorRuntime, frameWasm} from './scene-data-runtime.mjs';
import {isMainModule} from './test-policy.mjs';
import {FrameValue} from './hash-codec-fixture.mjs';

const id = n => n.toString(16).padStart(32, '0');
const source = (n, revision = 0, text = 'inert') => ({
  id: id(n), revision, name: 'item', kind: 'source', refs: [], payload: {language: 'text', text}
});
const envelope = (retired, records = [source(10000)]) => ({
  version: 1, revision: 7, records,
  ...(retired ? {retired: Array.from({length: retired}, (_, i) => id(i + 1))} : {})
});

function fixture(initial, owner = 'scene') {
  let root = owner === 'scene' ? initial : null;
  const nodes = owner === 'scene' ? [] : [{nativeHash: owner, authorData: initial}];
  const undo = [], redo = [];
  const {FrameAuthorData: data} = authorRuntime({nodes, commit: change => {
    const previous = current();
    change();
    undo.push(previous);
    redo.length = 0;
    data.changed();
  }});
  data.attach(() => root, value => root = value);
  data.installed();
  function current() { return owner === 'scene' ? root : nodes[0].authorData; }
  const expected = () => ({epoch: data.epoch, revision: current().revision});
  const replace = (records, token = expected()) => data.replace(owner, token, records);
  function replay(from, to) {
    assert(from.length);
    const previous = current(), restored = data.history(from.at(-1), previous, owner);
    if (owner === 'scene') data.setRoot(restored);
    else nodes[0].authorData = restored;
    to.push(previous);
    from.pop();
    data.reset();
  }
  const state = () => ({token: expected(), data: structuredClone(current()), undo: undo.length, redo: redo.length});
  function unchanged(operation, code) {
    const before = state();
    if (code) assert.throws(operation, {code});
    else operation();
    assert.deepEqual(state(), before);
  }
  return {data, current, expected, replace, unchanged, undo: () => replay(undo, redo), redo: () => replay(redo, undo)};
}

export function authorHistoryCapacityChecks() {
  const checks = [];
  const check = (name, run) => {
    run();
    checks.push({name, pass: true});
  };
  for (const owner of ['scene', id(20000)]) {
    for (const count of [4095, 4096]) {
      check('G21-01 / WG21-01 ' + owner + ' with ' + count + ' retired IDs', () => {
        const initial = envelope(count), f = fixture(initial, owner), old = f.expected();
        const updated = source(10000, 1, 'edited'), added = source(10001);
        f.unchanged(() => f.replace(initial.records));
        f.replace([updated]);
        if (count === 4095) {
          f.replace([updated, added]);
          // An immediate inverse fits here but the next Undo would require 4097.
          f.unchanged(() => f.replace([updated, added, source(10002)]), 'LIMIT_EXCEEDED');
          f.undo();
          assert.deepEqual(new Set(f.current().retired), new Set([...initial.retired, added.id]));
        } else {
          f.unchanged(() => f.replace([updated, added]), 'LIMIT_EXCEEDED');
          f.unchanged(() => f.replace([]), 'LIMIT_EXCEEDED');
        }
        f.undo();
        assert.deepEqual(f.current().records, initial.records);
        assert.equal(f.current().revision, 7);
        assert.equal(f.current().retired.length, 4096);
        f.unchanged(() => f.replace(initial.records));
        f.unchanged(() => f.replace([updated], old), 'CONFLICT');
        f.unchanged(() => f.replace([...initial.records, source(10003)]), 'LIMIT_EXCEEDED');
        f.unchanged(() => f.replace([...initial.records, source(1)]), 'CONFLICT');
        f.redo();
        if (count === 4095) f.redo();
        assert.deepEqual(f.current().records, count === 4095 ? [updated, added] : [updated]);
        assert.deepEqual(new Set(f.current().retired), new Set(initial.retired));
        const previous = f.current();
        f.replace([source(10000, 2, 'next edit'), ...previous.records.slice(1)]);
        f.undo();
        assert.deepEqual(f.current(), previous);
      });
    }
  }
  check('An abandoned merge reserves nothing and a committed merge preserves prior Undo capacity', () => {
    const f = fixture(envelope(4095));
    const plan = n => f.data.merge(f.current(), envelope(0, [source(n)]), new Map(), new Map());
    f.unchanged(() => plan(10001));
    f.data.setRoot(plan(10001));
    f.unchanged(() => plan(10002), 'LIMIT_EXCEEDED');
    f.unchanged(() => f.replace([...f.current().records, source(10002)]), 'LIMIT_EXCEEDED');
    f.data.clearReplayLimits();
    f.replace([...f.current().records, source(10002)]);
    f.undo();
    assert.equal(f.current().retired.length, 4096);
    assert(f.current().retired.includes(id(10002)));
  });
  check('A tight older text budget blocks fresh IDs only on its own branch', () => {
    const f = fixture(envelope(0, [source(10000), source(10001)]));
    // Two records plus envelope use 196 UTF-16 code units before text.
    // Leave 38 units, one short of "retired" plus a new 32-character ID.
    const first = 'x'.repeat(1048576);
    const big = [source(10000, 1, first), source(10001, 1, 'y'.repeat(1048576 - 196 - 38))];
    f.replace(big);
    f.replace([source(10000, 2, 'small'), source(10001, 2, 'small')]);
    f.unchanged(() => f.replace([...f.current().records, source(10002)]), 'LIMIT_EXCEEDED');
    f.undo();
    f.undo();
    f.replace([...f.current().records, source(10002)]);
    f.undo();
    assert.deepEqual(f.current().retired, [id(10002)]);
  });
  check('An inverse needs both a retired array and one entry in the structural budget', () => {
    for (const spare of [1, 2]) {
      // An envelope with one opaque record contains 14 values before array elements.
      const record = {...source(10000), kind: 'opaque', payload: {
        format: 'test.data', version: 1, data: Array(100000 - 14 - spare).fill(null)
      }};
      const request = {
        previous: envelope(0, [record]), currentEpoch: 'epoch', expectedEpoch: 'epoch',
        expectedRevision: 7, records: [source(10000, 1), source(10001)]
      };
      const plan = FrameValue.decode(globalThis.frameWasm.authorPlanReplace(FrameValue.encode(request)));
      assert.equal(plan.changed, spare === 2);
      assert.equal(plan.code, spare === 2 ? '' : 'LIMIT_EXCEEDED');
    }
  });
  check('Stale reservations preserve later IDs and cannot cross a document replacement', () => {
    const owner = id(20000), {data} = fixture(envelope(0), owner);
    const row = (hash, n) => ({hash, authoring: {authorData: envelope(0, [source(n)])}});
    const publish = data.reserveObjects([row(owner, 10001)]);
    data.reserveObjects([row(owner, 10002), row(id(20001), 10003)])();
    publish();
    assert.deepEqual(new Set(data.history(null, null, owner).retired),
      new Set([id(10000), id(10001), id(10002)]));
    assert.deepEqual(data.history(null, null, id(20001)).retired, [id(10003)]);
    // The currently visible envelope excludes two older reservations.
    assert.throws(() => data.replace(owner, {epoch: data.epoch, revision: 7},
      [source(10000), source(10001)]), {code: 'CONFLICT'});
    const stale = data.reserveObjects([row(id(20002), 10004)]);
    data.invalidateDocument();
    data.installed();
    stale();
    assert.equal(data.history(null, null, id(20002)), null);
  });
  check('A cancelled copy drops only its own IDs and leaves pending Redo intact', () => {
    const f = fixture(envelope(4095)), updated = source(10000, 1, 'edited');
    f.replace([updated]);
    f.undo();
    const before = f.current(), data = f.data;
    const prior = {hash: id(20000), authoring: {authorData: envelope(0)}};
    const copy = {hash: id(20001), authoring: {authorData: envelope(0)}};
    const reserved = row => data.history(null, null, row.hash)?.retired;
    data.reserveObjects([prior])();
    assert.throws(() => data.provisionalCopies([prior]), {code: 'CONFLICT'});
    const specs = [copy], rollback = data.provisionalCopies(specs);
    data.reserveObjects([copy])();
    // Reusing the staging array must not redirect a delayed batch rollback.
    specs[0] = prior;
    const merge = () => data.merge(before, envelope(0, [source(10001)]), new Map(), new Map());
    data.setRoot(merge());
    data.setRoot(before);
    rollback(true);
    assert.deepEqual(reserved(prior), [id(10000)]);
    assert.equal(reserved(copy), undefined);
    assert.deepEqual(f.current(), before);
    assert.equal(merge().records.length, 2);
    data.reserveObjects([copy])();
    rollback(true);
    assert.deepEqual(reserved(copy), [id(10000)]);
    f.redo();
    assert.deepEqual(f.current().records, [updated]);
    assert.equal(f.current().retired.length, 4095);
  });
  check('Delayed copy cleanup cannot release IDs in the replacement document', () => {
    const {data} = fixture(envelope(0));
    const copy = {hash: id(20002), authoring: {authorData: envelope(0)}};
    const rollback = data.provisionalCopies([copy]);
    data.invalidateDocument();
    data.installed();
    data.reserveObjects([copy])();
    rollback(true);
    assert.deepEqual(data.history(null, null, copy.hash).retired, [id(10000)]);
    assert.deepEqual(data.history(null, null).retired, [id(10000)]);
  });
  check('G15-03 remap charges unresolved only in the destination envelope', () => {
    const {data} = fixture(envelope(0));
    // The envelope, one opaque record and its outbound reference use 18 values.
    const incoming = envelope(0, [{...source(10000), kind: 'opaque',
      refs: [{kind: 'record', owner: 'scene', id: id(10001)}],
      payload: {format: 'test.data', version: 1, data: Array(100000 - 18).fill(null)}
    }]);
    const refs = value => value.records[0].refs;
    assert.deepEqual(refs(data.remap(incoming, new Map())), refs(incoming));
    assert.throws(() => data.remap(incoming, new Map(), new Map()), {code: 'LIMIT_EXCEEDED'});
    incoming.records[0].payload.data.pop();
    assert.equal(refs(data.remap(incoming, new Map(), new Map()))[0].unresolved, true);
    incoming.records[0].payload.data.pop();
    incoming.retired = [id(1)];
    // Merge drops the foreign root tombstones before validating the final result.
    const merged = data.merge(null, incoming, new Map(), new Map([[id(10000), id(10002)]]));
    assert.equal(merged.retired, undefined);
    assert.equal(refs(merged)[0].unresolved, true);
    assert.equal(refs(incoming)[0].unresolved, undefined);
  });
  check('Author writes stay outside atomic batches until cancellation is journaled', () => {
    assert.match(frameWasm.checkBatch([[0, 'authorData.replace']], true), /not allowed/i);
  });
  return {pass: true, checks};
}

if (isMainModule(import.meta.url)) {
  const report = authorHistoryCapacityChecks();
  console.log('PASS author history capacity (' + report.checks.length + ' checks)');
}
