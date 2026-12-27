// G7-03. Exercise the embedded adapter and the current WASM through the actual codec.
import assert from 'node:assert/strict';
import {authorRuntime} from './scene-data-runtime.mjs';

const {FrameAuthorData: data} = authorRuntime();
const [a,b,c,d,e] = [...'abcde'].map(c => c.repeat(32));
const ref = id => ({kind:'record', owner:'scene', id});
const record = (id, refs, value = null) => ({
  id, name:'Transfer', revision:3, kind:'opaque', refs,
  payload:{format:'frame.test',version:1,data:value}
});
const owner = (refs, value) => ({
  authoring:{authorData:{version:1, revision:4, records:[record(a, refs, value)]}}
});
const root = {version:1, revision:8, records:[
  record(a, [ref(a), ref(b)]), record(b, [ref(a)]), record(c, [ref(a)])
], retired:[d,e]};
const expected = {...root, records:root.records.slice(0,2)};

// Each owner is valid on its own. Sending all three payloads to the root graph
// would exhaust the aggregate decoder budget before any reference is visited.
const large = Array(256).fill('界'.repeat(8180));
const objects = [owner([ref(a)], large), owner([ref(a)], large), owner([ref(b)], large)];
assert.deepEqual(data.closure(root, objects), expected);
assert.throws(() => data.closure(root, [owner([ref(a)], () => {})]), /JSON|author data/i);
assert.deepEqual(data.closure(root, [owner([ref(b)])]), expected);
assert.equal(data.closure(root, [owner([{...ref(c),unresolved:true}])]), null);

const retiredOnly = {...root, records:[]};
for (const input of [root, retiredOnly]) {
  const refs = [ref(d), ref(d), {...ref(e),unresolved:true}];
  assert.deepEqual(data.closure(input, [owner(refs)]), {...retiredOnly, retired:[d]});
  assert.equal(data.closure(input, [owner([])]), null);
}
assert.equal(data.merge(null, retiredOnly, new Map(), new Map()), null);
assert.deepEqual(data.merge(root, retiredOnly, new Map(), new Map()), root);
console.log('PASS G7-03 live, retired-only, unresolved, cyclic and large-owner closures');
