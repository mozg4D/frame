// G7-03. Exercise the embedded adapter and the current WASM through the actual codec.
import assert from 'node:assert/strict';
import {authorRuntime,fragment} from './scene-data-runtime.mjs';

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
// G15-03/04. Exercise both transfer plans up to their first expensive effect.
const admitted = Error('Reached history capture'), scene = {meshes:[]};
const remapAuthoring = new Function('FrameAuthorData','tagDefinitions','owner','referenceField',
  fragment('function remapAuthoring(')+';return remapAuthoring;')(data,{},()=>null,()=>false);
const host = {FrameAuthorData:data, FramePlugins:{flush:async()=>{},remapAuthoring},
  FrameHash:{K:{parameters:'root'},address:(id,key)=>id+':'+key,newId:()=>b},
  scene, renderer:{}, poseObjects:()=>[], objectSelection:[], objectDescendants:id=>[id],
  snapshotFrames(){throw admitted;}, matchHashMaterials:()=>new Set()};
const paste = new Function(...Object.keys(host), fragment('async function duplicateGizmoObjects(g){',
  '    let nativeClipboard=')+';return duplicateGizmoObjects;')(...Object.values(host));
const merge = new Function(...Object.keys(host), 'plan',
  'const options={clipboard:true},newTracks=new Map();let specs,importedAuthorData,rootMapping,authorMapping;'+
  fragment('const {K,T}=FrameHash,get=(h,f)=>plan.records','          for(let i=0;i<plan.objects.length;i++)')+
  ';return specs;').bind(null,...Object.values(host));
for (const spare of [9,10]) {
  // The envelope uses 178 UTF-16 units before text. Adding the key
  // unresolved to an outbound scene link costs another ten.
  const value = ['x'.repeat(1048576), 'y'.repeat(1048576 - 178 - spare)];
  const source = {hash:a,type:1,...owner([ref(d)],value)};
  data.envelope(source.authoring.authorData);
  const plan = {roots:[a],objects:[source],records:new Map()};
  const g = {space:scene, clipboard:plan}, limit = err => err.code === 'LIMIT_EXCEEDED';
  await assert.rejects(paste(g), spare === 9 ? limit : err => err === admitted);
  assert.equal(data.busy, false);
  assert.equal(g.copyBefore, undefined);
  assert.deepEqual(scene.meshes, []);
  if (spare === 9) {
    assert.equal(g.copyMapping, undefined);
    assert.throws(() => merge(plan), limit);
  } else {
    assert.equal(merge(plan)[0].authoring.authorData.records[0].refs[0].unresolved, true);
  }
}
console.log('PASS G7-03 closures and G15-03/04 remapped clipboard and HASH capacities');
