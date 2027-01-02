import assert from 'node:assert/strict';
import {test} from 'node:test';
import {runInNewContext} from 'node:vm';
import {FrameValue} from './hash-codec-fixture.mjs';
import {authorRuntime, frameWasm} from './scene-data-runtime.mjs';

const nodesFor = size => Array.from({length: size}, (_, i) => ({
  id: i + 1, nativeHash: (i + 1).toString(16).padStart(32, '0'),
  type: 'group', name: 'Probe ' + i, visible: true
}));
const writeRow = (r, value = r.value) => ({
  owner: r.owner, field: r.field, value, epoch: r.epoch, revision: r.revision
});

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
      assert.equal(frameWasm.validateFieldText(2, 'Ω'.repeat(16385)), true);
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
  const {FrameAuthorData: store, fields} = authorRuntime({
    nodes, commit(fn) { fn(); commits++; store.changed(); }
  });
  const reads = nodes.map(({nativeHash: owner}) => ({owner, field: 'name'}));
  const before = fields.readBatch(reads).items;
  const edits = before.map((r, i) => writeRow(r, 'Δ 😀 ' + i));
  const bad = edits.map((r, i) => i === 127 ? {...r, value: 'bad\udfff'} : r);
  assert.throws(() => fields.write(bad), {code: 'INVALID_ARGUMENT'});
  assert.deepEqual(fields.readBatch(reads).items, before);
  assert.equal(commits, 0);
  const results = fields.write(edits);
  assert.deepEqual(results.map(r => r.value), edits.map(r => r.value));
  assert.equal(commits, 1);
  assert.deepEqual(fields.write(results.map(r => writeRow(r))), results);
  assert.throws(() => fields.write(edits), {code: 'CONFLICT'});
  assert.equal(commits, 1);
  assert.deepEqual(fields.readBatch(reads).items, results);
});

test('B2-06 author wire operations honor byte ranges in local and cross-realm views', () => {
  const previous = {version: 1, revision: 0, records: []};
  const remap = {input: previous, ownerMap: [], rootMap: [], hasRootMap: false};
  for (const [value, invoke] of [
    [previous, bytes => frameWasm.authorValidate(3, bytes)],
    [remap, bytes => FrameValue.decode(frameWasm.authorTransform(0, bytes))]
  ]) {
    const wire = FrameValue.encode(value), expected = invoke(wire);
    if (value === previous) assert.equal(expected, '');
    if (value === remap) assert.deepEqual(expected.value, previous);
    const padded = new Uint8Array(wire.length + 7).fill(255);
    padded.set(wire, 3);
    const foreign = runInNewContext('new Uint8Array(input).subarray(3, -4)', {input: padded});
    for (const bytes of [wire.buffer, padded.subarray(3, -4), foreign,
      new DataView(padded.buffer, 3, wire.length)]) assert.deepEqual(invoke(bytes), expected);
    assert.notEqual(frameWasm.authorValidate(0, padded), '');
  }
  assert.equal(frameWasm.validateFieldText('field', 'name'), true);
  assert.equal(frameWasm.authorValidateText('forbidden', 'constructor'), true);
  assert.equal(frameWasm.authorValidateText('unknown', 'constructor'), false);
});

test('B2-07 field and owner checks are scoped to one batch and one text kind', () => {
  const nodes = nodesFor(128);
  nodes[0].type = 'cube';
  nodes[0].params = {'size x': 15};
  const definitions = {cube: ['Cube', 'native', {'size x': 1}]};
  const {fields} = authorRuntime({nodes, definitions});
  const traced = Object.create(frameWasm);
  const calls = [];
  for (const key of ['validateFieldText', 'authorValidateText', 'editorSessionExec']) {
    Object.defineProperty(traced, key, {value(...args) {
      calls.push([key, ...args.slice(0, 2)]);
      return frameWasm[key](...args);
    }});
  }
  const owner = nodes[0].nativeHash;
  const repeated = Array(128).fill({owner, field: 'param:size x'});
  const requests = nodes.map(({nativeHash: owner}) => ({owner, field: 'name'}));
  globalThis.frameWasm = traced;
  try {
    for (let i = 0; i < 2; i++) {
      calls.length = 0;
      const items = fields.readBatch(repeated).items;
      assert.ok(items.every(r => r.value === 15));
      assert.notEqual(items[0], items[1]);
      assert.equal(calls.filter(([k]) => k === 'validateFieldText' || k === 'authorValidateText').length, 0);
      assert.equal(calls.filter(([k]) => k === 'editorSessionExec').length, 2);
    }
    const readItems = fields.readBatch(requests).items;
    const writes = readItems.map(r => writeRow(r));
    calls.length = 0;
    assert.deepEqual(fields.write(writes), readItems);
    assert.equal(calls.filter(([k]) => k === 'validateFieldText' || k === 'authorValidateText').length, 0);
    assert.equal(calls.filter(([k]) => k === 'editorSessionExec').length, 2);
    calls.length = 0;
    const mutated = fields.write([writeRow(readItems[0], 'Renamed 0')]);
    assert.equal(mutated[0].value, 'Renamed 0');
    assert.equal(calls.filter(([k]) => k === 'editorSessionExec').length, 3);
    for (const run of [
      () => fields.readBatch([{owner, field: 'name'}, {owner: 'name', field: owner}]),
      () => fields.readBatch([{owner, field: 'name'}, {owner, field: 'bad\ud800'}]),
      () => fields.write([writeRow(mutated[0]), {...writes[1], field: 'bad\ud800'}])
    ]) {
      calls.length = 0;
      assert.throws(run, {code: 'INVALID_ARGUMENT'});
      assert.equal(calls.filter(([k]) => k === 'validateFieldText' || k === 'authorValidateText').length, 0);
      assert.ok(calls.filter(([k]) => k === 'editorSessionExec').length <= 2);
    }
  } finally {
    globalThis.frameWasm = frameWasm;
  }
});

test('B2-14 Unicode field responses cross 256 KiB without per-name encoding', () => {
  const labels = [
    'ASCII\u007f\u0080\u07ff\u0800\uffff',
    '"\\\b\t\n\f\r\u000b\u0000\u001f',
    'Δ 📐 \ud800\udc00\udbff\udfff',
    '\ud800 \udfff\udfff\ud800-\ud800'
  ];
  for (const label of labels) {
    const nodes = nodesFor(128), reads = nodes.map(({nativeHash: owner}) => ({owner, field: 'name'}));
    const {fields} = authorRuntime({nodes});
    for (const n of nodes) n.name = label;
    const read = () => fields.readBatch(reads);
    const bytes = value => Buffer.byteLength(JSON.stringify(value), 'utf8');
    const limit = 262144, extra = limit - bytes(read());
    for (let i = 0; i < nodes.length; i++)
      nodes[i].name += 'x'.repeat(Math.floor(extra / nodes.length) + Number(i < extra % nodes.length));
    const boundary = read();
    assert.equal(bytes(boundary), limit);
    nodes[0].name += 'x';
    assert.equal(bytes(read()), limit + 1);
    nodes[0].name = nodes[0].name.slice(0, -2);
    assert.equal(bytes(read()), limit - 1);
  }

  const nodes = nodesFor(128), reads = nodes.map(({nativeHash: owner}) => ({owner, field: 'name'}));
  const {fields} = authorRuntime({nodes});
  for (const n of nodes) n.name = 'Δ 📐 "' + n.id + '"';
  const before = fields.readBatch(reads).items;
  const noOpWrites = before.map(r => writeRow(r));
  const encode = TextEncoder.prototype.encode, stringify = JSON.stringify;
  let encoded = 0, serialized = 0, after;
  try {
    TextEncoder.prototype.encode = function(...args) { encoded++; return Reflect.apply(encode, this, args); };
    JSON.stringify = function(...args) { serialized++; return Reflect.apply(stringify, this, args); };
    after = fields.write(noOpWrites);
  } finally {
    TextEncoder.prototype.encode = encode;
    JSON.stringify = stringify;
  }
  assert.deepEqual(after, before);
  assert.equal(serialized, 0);
  assert.ok(encoded <= 4, 'No per-name TextEncoder.encode calls across 128 owners (saw ' + encoded + ')');
});

test('Field replies retain large nested enum choices', async () => {
  const owner = nodesFor(1)[0].nativeHash;
  const choices = n => Array.from({length:n}, (_, i) => 'item ' + i);
  const fields = {common:choices(110), tail:choices(10)};
  const nodes = [{id:1,nativeHash:owner,type:'example',params:{common:'item 0',tail:'item 0'}}];
  const {fields: api} = authorRuntime({nodes, definitions:{example:['Example','',fields]}});
  const reads = Array.from({length:64}, (_, i) => ({owner,field:i === 63 ? 'param:tail' : 'param:common'}));
  const read = () => api.readBatch(reads);
  const size = v => v && typeof v === 'object' ? 1 + Object.values(v).reduce((n,x) => n + size(x),0) : 1;
  const gap = 8192 - size(read());
  assert.ok(gap > 0 && gap + 10 < 128);
  fields.tail = choices(gap + 10);
  assert.equal(size(read()), 8192);
  fields.tail.push('one extra choice');
  assert.equal(size(read()), 8193);
  fields.tail.splice(-2);
  assert.equal(size(read()), 8191);
  const {loadFrameWasm} = await import('../native/wasm/frame_wasm_loader.mjs');
  const {readFile} = await import('node:fs/promises');
  const loader = await loadFrameWasm();
  for (const core of [frameWasm,loader]) {
    assert.equal(core.validateFieldText(1,'name'.repeat(1024)),true);
    assert.equal(core.validateFieldText(2,'Ω'.repeat(32768)),true);
    const h = core.editorSession();
    core.editorSessionHost(h, 1, {owners: [{hash: owner, parentHash: ''}]}, FrameValue);
    let step = core.editorSessionExec(h, 0, {
      name: 'fields.write',
      args: {writes: Array.from({length:257}, () => ({owner, field: 'name', value: 'v', epoch: 'e', revision: 0}))}
    }, FrameValue);
    if (step.status === 1) {
      step = core.editorSessionExec(h, 1, {
        execId: step.execId,
        replies: step.requests.map(({slot, kind}) => ({
          slot, kind, ok: true,
          data: {epoch: 'e', revision: 0, observedFrame: 0, owners: [{status: 'ok', type: 'group', name: 'Probe', visible: true, ignoredPlugin: false, isPlugin: false, runtimeLoaded: true, params: {}, animated: []}]}
        }))
      }, FrameValue);
    }
    assert.equal(step.ok, false);
    assert.equal(step.code, 'INVALID_ARGUMENT');
    assert.match(step.message, /Duplicate/i);
  }
});

test('Author admission uses owner deltas, with no partial change or stale publication', async () => {
  const {loadFrameWasm} = await import('../native/wasm/frame_wasm_loader.mjs');
  const {readFile} = await import('node:fs/promises');
  const loader = await loadFrameWasm();
  for (const core of [frameWasm, loader]) {
    for (const [change, expected] of [
      [[0,0,0,1,0,4609],[2,4610]], [[4095,4095,0,1,0,1],[4097,4097]], [[16,65535,4095,4096,0,1],[17,65537]]
    ]) {
      assert.equal(core.authorLedger(change),'');
      assert.deepEqual(change.slice(0,2),expected);
    }
    for (const invalid of [-1,NaN,2**32,Infinity,'1',0.5]) assert.match(core.authorLedger([0,0,0,invalid]),/count/i);
    for (const [initial, reason] of [
      [[1,0xffffffff,0,1], /overflow/i],
      [[1,10,10,9], /discard/i],
      [[0,1,0,1], /totals/i],
      [[0,0,1], /packet/i]
    ]) {
      const change = initial.slice();
      assert.match(core.authorLedger(change), reason);
      assert.deepEqual(change, initial);
    }
    const change = [15,61440,0,4095,4095,4096];
    assert.equal(core.authorLedger(change), '');
    assert.deepEqual(change.slice(0,2), [16,65536]);
  }
  const ex = loader.exports, p = ex.frame_wasm_alloc(24);
  assert.ok(p);
  try {
    for (const args of [[0,4,0],[p+1,4,0],[p,1],[p,3],[p,0xffffffff,0],[loader.memory.buffer.byteLength-4,4,0]])
      assert.equal(ex.frame_wasm_author_ledger(...args),0);
  } finally { ex.frame_wasm_free(p); }
  const {FrameAuthorData: store} = authorRuntime();
  const tombstone = 'e'.repeat(32);
  const rows = nodesFor(4097).map(n => ({...n,
    authorData: {version:1, revision:1, records:[], retired:[tombstone]}}));
  const plan = owners => store.reserveNodes(owners, [], null);
  const calls = () => frameWasm.diagnostics().stats.authorLedgerChecks;
  const before = calls();
  plan(rows.slice(0,4095))();
  assert.equal(calls() - before, 32, '128 changes per packet');
  const a = rows[4095], b = rows[4096];
  const first = plan([a,a]);
  const cancel = store.provisionalCopies([{hash:b.nativeHash}]);
  plan([b])();
  first();
  assert.deepEqual(store.history(null,null,a.nativeHash).retired, [tombstone]);
  cancel(false);
  assert.equal(store.history(null,null,b.nativeHash), null);
  assert.deepEqual(store.history(null,null,a.nativeHash).retired, [tombstone]);
  const stable = calls();
  plan([a,a])();
  assert.equal(calls(),stable,'No ledger traffic for retained sets');
  const pending = plan([{...a,authorData:{...a.authorData,retired:['d'.repeat(32)]}}]);
  store.invalidateDocument();
  pending();
  assert.equal(store.history(null,null,a.nativeHash), null);
});

test('B2-15 inspection indexes only referenced live owners and retains ambiguity and order', () => {
  const nodes = nodesFor(1024);
  const id = 'f'.repeat(32), owner = nodes[0].nativeHash;
  const duplicate = nodes[1].nativeHash, hidden = nodes[2].nativeHash;
  nodes.at(-1).nativeHash = duplicate;
  const refs = [
    {kind: 'record', owner: 'scene', id},
    {kind: 'field', owner, field: 'name'},
    {kind: 'field', owner: duplicate, field: 'name'},
    {kind: 'object', owner: hidden, unresolved: true},
    {kind: 'object', owner: 'b'.repeat(32)},
    {kind: 'record', owner, id},
    {kind: 'field', owner, field: 'name'}
  ];
  const record = {id, name: 'Refs', kind: 'source', revision: 0, refs,
    payload: {language: 'text', text: ''}};
  let root = {version: 1, revision: 1, records: [record]};
  const {FrameAuthorData: store, fields} = authorRuntime({nodes});
  store.attach(() => root, () => {});
  const all = store.owners();
  assert.equal(all.size, 1023);
  assert.deepEqual(all.get(duplicate), [nodes[1], nodes.at(-1)]);

  const counted = run => {
    const indexed = [], set = Map.prototype.set;
    Map.prototype.set = function(key, value) {
      if (typeof key === 'string' && Array.isArray(value) && value[0]?.nativeHash === key)
        indexed.push(key);
      return Reflect.apply(set, this, [key, value]);
    };
    try { return {result: run(), indexed}; }
    finally { Map.prototype.set = set; }
  };
  const {result, indexed} = counted(() => store.inspect('scene'));
  const statuses = ['available', 'available', 'ambiguous-owner', 'unresolved-reference',
    'missing-owner', 'missing-record', 'available'];
  assert.deepEqual(result.references, refs.map((ref, index) => ({record: id, index, ref, status: statuses[index]})));
  assert.equal(indexed.length, 2);
  assert.deepEqual(indexed, [owner, duplicate]);

  const reads = [{owner: duplicate, field: 'name'}, {owner, field: 'name'}];
  assert.deepEqual(fields.readBatch(reads).items.map(r => r.availability), ['ambiguous-owner', 'available']);
  nodes.at(-1).nativeHash = 'b'.repeat(32);
  assert.equal(store.inspect('scene').references[2].status, 'available');
  assert.equal(store.inspect('scene').references[4].status, 'available');
  root = {...root, records: [{...record, refs: [refs[0], refs[3]]}]};
  assert.deepEqual(counted(() => store.inspect('scene')).indexed, []);
  root = {version: 1, revision: 1, records: [{...record, refs: [{}]}]};
  assert.throws(() => store.inspect(owner), {code: 'INVALID_ARGUMENT'});
});

test('Admitted author snapshots are reusable, input and command replies stay isolated', () => {
  const {FrameAuthorData:F} = authorRuntime(), id = n => n.toString(16).padStart(32,'0');
  const raw = {version:1, revision:1, records:[{id:id(1), name:'Note', kind:'source', revision:0,
    refs:[], payload:{language:'text', text:'Before'}}],
    retired:Array.from({length:4096},(_,i)=>id(4100-i))};
  const source = Object.freeze(structuredClone(raw)), bridge=Object.create(frameWasm);
  let calls=0;
  Object.defineProperty(bridge,'authorValidate',{value(mode,bytes){
    if(mode===3)calls++;
    return frameWasm.authorValidate(mode,bytes);
  }});
  globalThis.frameWasm=bridge;
  try {
    let live;
    F.attach(()=>live,v=>{live=v;});
    const data=F.envelope(source);
    assert.notEqual(data,source);
    assert.equal(calls,1);
    F.setRoot(data);
    const objects=[{hash:id(2),authoring:{authorData:data}}];
    F.reserveObjects(objects)();
    for(let i=0;i<3;i++){
      assert.equal(F.root(),data);
      assert.equal(F.history(data,data),data);
      assert.equal(F.restoreObjects(objects,objects)[0].authoring.authorData,data);
      F.preflightObjects({objects,authorData:data},objects);
      const answer=F.get('scene');
      answer.data.records[0].payload.text='From reply';
      answer.data.retired.reverse();
      assert.deepEqual(F.inspect('scene').data,raw);
    }
    assert.equal(calls,1,'no validation bridge calls for retained snapshots');
    assert.throws(()=>{data.records[0].payload.text='write';}, TypeError);
    assert.throws(()=>data.retired.pop(), TypeError);
    source.records[0].payload.text='Changed input';
    source.retired[4095]=source.retired[0];
    assert.throws(()=>F.envelope(source),/retired/i);
    assert.deepEqual(F.get('scene').data,raw);
    assert.throws(()=>F.envelope({...source,retired:[id(1)]}),/retired/i);
    const clone=structuredClone(data);
    assert.notEqual(F.envelope(clone),data);
    assert.equal(calls,4,'re-read foreign, modified and cloned inputs');
  } finally { globalThis.frameWasm=frameWasm; }
});

test('Merge reuses one portable proposal and rechecks a changed document root', () => {
  const {FrameAuthorData:F} = authorRuntime(), bridge=Object.create(frameWasm);
  const note = n=>({id:String(n).padStart(32,'0'), name:'N'+n, kind:'source', revision:0, refs:[],
    payload:{language:'text', text:'Merge '+n}});
  const block=(n,revision=n)=>({version:1,revision,records:[note(n)]});
  let calls=0, live;
  F.attach(()=>live,v=>{live=v;});
  Object.defineProperty(bridge,'authorTransform',{value(mode,bytes){
    if(mode===1)calls++;
    return frameWasm.authorTransform(mode,bytes);
  }});
  globalThis.frameWasm=bridge;
  try {
    const plan=n=>F.prepareMerge(F.envelope(block(n)),new Map(),new Map([[note(n).id,note(n+10).id]]));
    const first=plan(1);
    assert.equal(calls,1);
    assert.equal(first.resolve(),first.value);
    F.setRoot(first.value);
    assert.equal(calls,1);
    const pending=plan(2);
    assert.equal(calls,2);
    assert.equal(pending.resolve(),pending.value);
    live=F.envelope(block(3,live.revision));
    const refreshed=pending.resolve();
    assert.equal(calls,3,'a different root can have the same revision');
    assert.deepEqual(refreshed.records.map(r=>r.id),[note(3).id,note(12).id]);
    const stale=plan(4);
    F.invalidateDocument();
    assert.throws(()=>stale.resolve(),{code:'CONFLICT'});
    assert.equal(calls,4);
  } finally { globalThis.frameWasm=frameWasm; }
});
