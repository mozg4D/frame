import assert from 'node:assert/strict';
import {test} from 'node:test';
import {authorRuntime, fragment, frameWasm} from './scene-data-runtime.mjs';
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
  assert.equal(data.json(Array(8192).fill({[key]: 0})).length, 8192);
  assert.throws(() => data.json(Array(8193).fill({[key]: 0})), /text limit/);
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

test('G11-03 standalone author reference validation returns the captured data', () => {
  const source = {owner, kind: 'field', field: 'name'};
  const validated = data.reference(source);
  source.field = 'visible';
  assert.deepEqual(validated, {owner, kind: 'field', field: 'name'});

  let gets = 0;
  const {FrameAuthorData: local} = authorRuntime({nodes: [{nativeHash: owner}]});
  const proxy = new Proxy({owner, kind: 'object'}, {get() { gets++; return undefined; }});
  assert.equal(local.availability(proxy).status, 'available');
  assert.equal(gets, 0);
});

test('G11-03 reference and envelope reject the same non-JSON properties before reading them', () => {
  let gets = 0;
  const plain = {kind: 'object', owner};
  for (const ref of [
    {kind: 'object', get owner() { gets++; return owner; }},
    Object.defineProperty({...plain}, 'unresolved', {value: true}),
    {...plain, extra() {}}, {...plain, [Symbol()]: true}
  ]) {
    assert.throws(() => data.envelope({version: 1, revision: 1, records: [{...row(0), refs: [ref]}]}), invalid);
    assert.throws(() => data.reference(ref), invalid);
    assert.throws(() => data.availability(ref), invalid);
    assert.equal(gets, 0);
  }
});

test('G13-04 typed references keep fields, order and identity after transport and remap', () => {
  const id = row(0).id, other = 'b'.repeat(32);
  const refs = [
    {kind: 'object', owner},
    {kind: 'field', owner, field: 'name'},
    {kind: 'field', owner, field: 'param:"Ω"\\📐'},
    {kind: 'record', owner: 'scene', id},
    {kind: 'record', owner: 'scene', id, unresolved: true},
    {kind: 'object', owner: other},
    {kind: 'record', owner, id}
  ];
  const envelope = {version: 1, revision: 1, records: [{...row(0), refs}]};
  const nodes = [{nativeHash: owner, type: 'group', name: 'Object', params: {}}];
  const {FrameAuthorData: store} = authorRuntime({nodes});
  let root = FrameValue.decode(FrameValue.encode(envelope));
  store.attach(() => root, v => { root = v; });
  for (const ref of refs) {
    assert.deepEqual(store.reference(structuredClone(ref)), ref);
    assert.equal(frameWasm.authorValidate(1, FrameValue.encode(ref)), '');
  }
  const status = ['available', 'available', 'unsupported-field', 'available',
    'unresolved-reference', 'missing-owner', 'missing-record'];
  const inspected = store.inspect('scene');
  assert.deepEqual(inspected.data, envelope);
  assert.deepEqual(inspected.references, refs.map((ref, index) => ({record: id, index, ref, status: status[index]})));
  const changed = store.remap(envelope, new Map([[owner, other]]));
  assert.deepEqual(changed.records[0].refs, refs.map(r => r.owner === owner ? {...r, owner: other} : r));
  inspected.references[0].ref.owner = other;
  assert.deepEqual(store.get('scene').data, envelope);
  for (const ref of [owner, {kind: 'field', owner: 'scene', field: 'name'},
    {kind: 'object', owner, unresolved: false}, {kind: 'record', owner, id: 'bad'}]) {
    assert.throws(() => store.reference(ref), invalid);
    assert.notEqual(frameWasm.authorValidate(1, FrameValue.encode(ref)), '');
  }
});

test('B2-04 ordinary JSON skips binary scratch, exact UTF-8 boundary still checked', () => {
  let encodes = 0;
  const source = fragment('const FrameAuthorData=', 'const FrameParameters=');
  const {json, limits} = new Function('FrameValue', source + ';return FrameAuthorData;')({
    encode(v) { encodes++; return FrameValue.encode(v); }
  });
  const records = Array.from({length: 512}, (_, i) => row(i));
  const ordinary = {records, vectors: [[-0, Math.PI, 1e255], [2147483647, -2147483648, 0]],
    safe: [-Number.MAX_SAFE_INTEGER, Number.MAX_SAFE_INTEGER], key: '測📐'};
  assert.deepEqual(json(ordinary), ordinary);
  assert.equal(encodes, 0);

  // Array tag and count, then two string tags and respective 4/3-byte lengths.
  const exact = ['測'.repeat(1000000), '量'.repeat(398097) + 'xy'];
  const bytes = FrameValue.encode(exact);
  assert.equal(bytes.byteLength, limits.bytes);
  assert.deepEqual(json(exact), exact);
  assert.equal(frameWasm.authorValidate(0, bytes), '');
  assert.throws(() => json([exact[0], exact[1] + '!']), /encoded limit/);
  assert.equal(encodes, 2);
  // Repeated strings intern on the wire, although every occurrence counts as text.
  assert.deepEqual(json([exact[0], exact[0]]), [exact[0], exact[0]]);
  assert.equal(encodes, 3);
});

test('G21-01 text budget charges keys and string values at the same Web and WASM boundary', () => {
  const units = v => {
    if (typeof v === 'string') return v.length;
    if (Array.isArray(v)) return v.reduce((n, child) => n + units(child), 0);
    return v && typeof v === 'object' ?
      Object.entries(v).reduce((n, [k, child]) => n + k.length + units(child), 0) : 0;
  };
  const limit = 2097152;
  for (const count of [0, 10, 127]) {
    const retired = Array.from({length: count}, (_, i) => (i + 3).toString(16).padStart(32, '0'));
    const records = [row(0), row(1)];
    const value = {version: 1, revision: 2, records, ...(count ? {retired} : {})};
    records[0].payload.text = records[1].payload.text = '';
    const available = limit - units(value);
    records[0].payload.text = 'a'.repeat(Math.floor(available / 2));
    for (const offset of [-1, 0, 1]) {
      records[1].payload.text = 'b'.repeat(Math.ceil(available / 2) + offset);
      assert.equal(units(value), limit + offset);
      const error = frameWasm.authorValidate(3, FrameValue.encode(value));
      if (offset > 0) {
        assert.match(error, /text limit/);
        assert.throws(() => data.envelope(value), /text limit/);
      } else {
        assert.equal(error, '');
        assert.deepEqual(data.envelope(value), value);
      }
    }
  }
});

test('G21-01 numeric object keys still count and array shape stays strict', () => {
  const text = 'z'.repeat(1048576);
  const object = {0: text, 1: text.slice(1)};
  assert.deepEqual(data.json([text, text]), [text, text]);
  assert.equal(frameWasm.authorValidate(0, FrameValue.encode([text, text])), '');
  assert.throws(() => data.json(object), /text limit/);
  assert.match(frameWasm.authorValidate(0, FrameValue.encode(object)), /text limit/);
  object[1] = text.slice(2);
  assert.deepEqual(data.json(object), object);
  assert.equal(frameWasm.authorValidate(0, FrameValue.encode(object)), '');
  for (const a of [[, text], [text, ,], Object.assign([text], {'01': 'x'}),
    Object.defineProperty([text], '0', {enumerable: false})])
    assert.throws(() => data.json(a), invalid);
});

test('B2-08 dense arrays use their own length descriptor and keep index order', () => {
  const values = Array.from({length: 128}, (_, i) => i % 2 ? -i : i);
  let gets = 0;
  const input = new Proxy(values, {
    ownKeys(target) { return Reflect.ownKeys(target).reverse(); },
    get(target, key) { gets++; return target[key]; }
  });
  const detached = data.json(input);
  assert.equal(gets, 0);
  assert.deepEqual(detached, values);
  assert.deepEqual(FrameValue.encode(detached), FrameValue.encode(values));
  const hole = new Proxy([1, , 3], {
    get() { throw Error('untrusted length'); }
  });
  assert.throws(() => data.json(hole), invalid);
  const fakeLength = new Proxy([1, 2], {
    getOwnPropertyDescriptor(target, key) {
      if (key !== 'length') return Object.getOwnPropertyDescriptor(target, key);
      return {value: {valueOf() { gets++; return 2; }}, writable: true};
    }
  });
  assert.throws(() => data.json(fakeLength), invalid);
  assert.equal(gets, 0);
});

test('B2-09 repeated key order never reuses a value, a descriptor or a collation tie', () => {
  const first = {z: 1, é: 'composed', ['e\u0301']: 'combining', a: 2};
  const reversed = Object.fromEntries(Object.entries(first).reverse());
  const rows = [first, first, {...first, z: 3}, reversed, {...reversed, z: 4},
    {z: 5, b: 'same size', a: 6, c: 'new keys'}, {...first, a: 7}];
  const copy = data.json(rows);
  assert.deepEqual(copy, rows);
  assert.deepEqual(FrameValue.encode(copy), FrameValue.encode(rows));
  assert.notEqual(copy[0], copy[1]);
  let reads = 0;
  const accessor = Object.defineProperty({...first}, 'a', {get() { reads++; return 4; }});
  assert.throws(() => data.json([first, first, first, accessor]), invalid);
  assert.equal(reads, 0);
  assert.throws(() => data.json([first, first, {...first, constructor: 0}]), invalid);
});

test('B2-09 opaque keys never depend on locale', () => {
  const records = Array.from({length: 512}, (_, i) => row(i));
  const compare = String.prototype.localeCompare;
  let calls = 0;
  String.prototype.localeCompare = function(...args) {
    calls++;
    return Reflect.apply(compare, this, args);
  };
  let copy;
  try { copy = data.json(records); }
  finally { String.prototype.localeCompare = compare; }
  assert.deepEqual(copy, records);
  assert.equal(calls, 0);
});

test('G13-04 independent UTF-8, UTF-16 and interned reference bytes agree', () => {
  // Build these two spellings independently of the production encoder.
  const literal = (text, wide = false) => {
    const bytes = Buffer.from(text, wide ? 'utf16le' : 'utf8');
    const n = wide ? text.length : bytes.length;
    const count = n < 128 ? [n] : [128 | (n & 127), n >> 7];
    return [wide ? 12 : 7, ...count, ...bytes];
  };
  const wire = (field, wide, key = 1) => Uint8Array.from([
    10, 3, ...literal('kind'), ...literal('field'),
    ...literal('owner'), ...literal(owner),
    8, key, ...literal(field, wide)
  ]);
  const boundary = 'param:' + 'x'.repeat(120) + '📐';
  for (const wide of [false, true]) {
    for (const field of ['param:"Ω"\\📐', boundary]) {
      const input = wire(field, wide), expected = {kind: 'field', owner, field};
      assert.equal(frameWasm.authorValidate(1, input), '');
      const ref = data.reference(FrameValue.decode(input));
      input.fill(0);
      assert.deepEqual(ref, expected);
      assert.deepEqual(FrameValue.encode(expected), wire(field, false));
    }
    for (const invalidBytes of [wire('', wide), wire(boundary + 'x', wide),
      wire('name', wide, 0), wire('name', wide, 9)]) {
      assert.notEqual(frameWasm.authorValidate(1, invalidBytes), '');
      assert.throws(() => data.reference(FrameValue.decode(invalidBytes)));
    }
  }
  const malformed = wire('bad\udfff', true);
  assert.notEqual(frameWasm.authorValidate(1, malformed), '');
  assert.throws(() => data.reference(FrameValue.decode(malformed)), invalid);
});

test('B2-10 WASM checks canonical bytes when UTF-16 input expands near the limit', () => {
  // Both lengths use three varint bytes in tag 12. A canonical UTF-8
  // representation expands the CJK text and may intern repeated strings.
  const wide = text => {
    const n = text.length;
    assert.ok(n >= 16384 && n < 2097152);
    return Buffer.concat([Buffer.from([12, 128 | (n & 127), 128 | ((n >> 7) & 127), n >> 14]),
      Buffer.from(text, 'utf16le')]);
  };
  const prefix = '測'.repeat(1000000), start = wide(prefix);
  for (const suffix of ['x', 'xy', 'xyz']) {
    const tail = '量'.repeat(398097) + suffix;
    const wire = Buffer.concat([Buffer.from([9, 2]), start, wide(tail)]);
    assert.ok(wire.byteLength < data.limits.bytes);
    const canonical = FrameValue.encode([prefix, tail]);
    assert.equal(canonical.byteLength, data.limits.bytes - 2 + suffix.length);
    const result = frameWasm.authorValidate(0, wire);
    if (suffix === 'xyz') assert.match(result, /encoded limit/);
    else assert.equal(result, '');
  }
  const interned = Buffer.concat([Buffer.from([9, 2]), start, Buffer.from([8, 0])]);
  assert.equal(frameWasm.authorValidate(0, interned), '');
});
