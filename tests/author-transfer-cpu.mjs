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

// A query can discover a resolved address after a prior unresolved mention.
// Only its request is compacted. The actual records and their order stay authored.
const query = data.closureQuery(root), repeated = Array(256).fill(ref(d));
assert.equal(query([owner([{...ref(d),unresolved:true}])]), null);
const liveLink = owner(repeated);
assert.deepEqual(query([liveLink]), {...retiredOnly,retired:[d]});
assert.deepEqual(query([owner([ref(b)])]), expected);
assert.deepEqual(query([owner([])]), expected);
assert.throws(()=>query([owner([],()=>{})]), /JSON|author data/i);
assert.deepEqual(liveLink.authoring.authorData.records[0].refs, Array(256).fill(ref(d)));

// Run the actual part adapter and record collector. Resolve each owner once,
// including when the first selected child is reached again under its parent.
const partSource = ['function objectDescendants(', 'function hashPartDependencies(',
  'function clipboardRecords(', 'async function exportPartHash('].map(s=>fragment(s)).join('\n');
async function subset(rows, ids, graph) {
  const none = ()=>{}, resolved = [];
  const nodes = rows.map(o=>({nativeHash:o.hash,type:'group',params:o.params || {}}));
  const index = new Map(nodes.map(n=>[n.nativeHash,n]));
  const native = {
    nodes, FrameWasmCore:globalThis.frameWasm, scene:{records:new Map()}, materials:[], renderer:{device:{createCommandEncoder:()=>({finish:none}),queue:{submit:none}}},
    FramePlugins:{flush:none,referenceField:(_,field)=>field==='declared'},
    FrameMorph:{flush:none}, FrameSpline:{flush:none}, frameSyncEngineVisibility:none,
    FrameHash:{K:{all:'ids',version:'version',parameters:'root',materials:'materials'},T:{},address:(h,f)=>h+':'+f},
    FrameAuthorData:{root:()=>graph,closureQuery:data.closureQuery},
    refs:values=>values.map(v=>index.get(v)), resolve:h=>{resolved.push(h);return index.get(h);},
    objectReference:h=>index.get(h), poseRecordCache:{objects:rows}, poseObjects:()=>rows,
    FM:{pack:h=>[h]},objectWorld:h=>h,frameSyncMaterials:none,nativeIOStart:none,nativeIOEnd:none,
    clipboardBlob:clip=>clip.records
  };
  const run = new Function(...Object.keys(native),partSource+';return exportPartHash;')(...Object.values(native));
  const result = await run(ids);
  return {resolved,objects:result.get('ids').value,authorData:result.get('root')?.value.authorData};
}
const link = owner => ({kind:'object',owner}), absent = 'f'.repeat(32);
const graph = {...root,records:[record(c,[link(e)]),record(b,[link(d),ref(a),{...link(absent),unresolved:true}]),record(a,[ref(b)])]};
const rows = [
  {hash:d,...owner([ref(c)])}, {hash:a,parent:b,...owner([ref(a),{...ref(c),unresolved:true}])},
  {hash:absent}, {hash:e,params:{object:absent,file:'external',declared:a},...owner([link(a)])},
  {hash:c,parent:b,authoring:{instanceCloud:[{source:b}]}}, {hash:b}
];
const baseline = structuredClone({rows,graph});
assert.deepEqual(await subset(rows,[a,b,b],graph),{resolved:[a,b,c,d,e],objects:[d,a,e,c,b],authorData:graph});
assert.deepEqual({rows,graph},baseline);
const cycle = Array.from({length:1024},(_,i)=>({hash:String(i+1).padStart(32,'0')}));
for (const [i,o] of cycle.entries()) o.params={object:cycle[(i+1)%cycle.length].hash};
const selected = await subset(cycle,[cycle[0].hash],null);
assert.deepEqual(selected.resolved,cycle.map(o=>o.hash));
assert.deepEqual(selected.objects,selected.resolved);
assert.equal(selected.authorData,undefined);

// G15-03/04. Exercise both transfer plans up to their first expensive effect.
const admitted = Error('Reached history capture'), scene = {meshes:[]};
const remapAuthoring = new Function('FrameAuthorData','tagDefinitions','owner','referenceField',
  fragment('function remapAuthoring(')+';return remapAuthoring;')(data,{},()=>null,()=>false);
const host = {FrameAuthorData:data, FrameWasmCore:globalThis.frameWasm, FramePlugins:{flush:async()=>{},remapAuthoring},
  FrameHash:{K:{parameters:'root'},address:(id,key)=>id+':'+key,newId:()=>b},
  scene, renderer:{}, poseObjects:()=>[], objectSelection:[], objectDescendants:id=>[id],
  snapshotFrames(){throw admitted;}, matchHashMaterials:()=>new Set()};
const paste = new Function(...Object.keys(host), fragment('function planRowCopy(',
  '    let nativeClipboard=')+';return duplicateGizmoObjects;')(...Object.values(host));
const merge = new Function(...Object.keys(host), 'plan',
  'const options={clipboard:true},newTracks=new Map();let specs,preparedAuthor,importedAuthorData,rootMapping,authorMapping;'+
  fragment('const {K,T}=FrameHash,get=(h,f)=>plan.records','          for(let i=0;i<plan.objects.length;i++)')+
  ';return specs;').bind(null,...Object.values(host));
// A remapped unresolved link can cross the old envelope threshold.
for (const extra of [0, 1024]) {
  const value = ['x'.repeat(1048576), 'y'.repeat(1048576 + extra)];
  const source = {hash:a,type:1,...owner([ref(d)],value)};
  data.envelope(source.authoring.authorData);
  const plan = {roots:[a],objects:[source],records:new Map()};
  const g = {space:scene, clipboard:plan};
  await assert.rejects(paste(g), err => err === admitted);
  assert.equal(data.busy, false);
  assert.equal(g.copyBefore, undefined);
  assert.deepEqual(scene.meshes, []);
  const record=merge(plan)[0].authoring.authorData.records[0];
  assert.equal(record.refs[0].unresolved, true);
  assert.deepEqual(record.payload.data,value);
}

// An owner has already reached the ledger when afterCopy or the final history
// snapshot fails. The old Redo branch and both identity namespaces must survive.
const transferSource = ['function planRowCopy(', 'async function duplicateGizmoObjects(', 'function pasteSelection(',
  'async function publishObjectCopy(', 'async function cancelObjectCopy(', 'function sameCopyValue(', 'function copiedLinks(', 'function commitObjectCopy(', 'function importKind(', 'async function mergeFile(']
  .map(name=>fragment(name)).join('\n');
async function transferFault(paste, fault, populated = false) {
  const none = () => {}, resident = {hash:e,name:'Resident',type:0,matrix:[1],pivot:[2]};
  const objects = [resident], selection = [e], scene = {records:new Map(),meshes:[]};
  const owners = [], F = authorRuntime({nodes:owners}).FrameAuthorData;
  let current = null, serial = 0, flushes = 0;
  const unrelated = {hashId:e}, copied = {hashId:b};
  F.attach(()=>current,value=>{current=value;});
  if (populated) {
    F.setRoot({version:1,revision:2,records:[record(e,[])],retired:[d]});
    Object.assign(resident, owner([ref(e)]));
    F.reserveObjects(objects)();
  }
  const previous = F.root(), retired = F.history(null,null);
  const plan = {gpu:host.renderer,objects:[{hash:a,name:'Copied',type:0,...owner([ref(a)])}], roots:[a],
    appearance:{faces:[],uvs:[]}, records:new Map([['root',{value:{authorData:{...root,records:[record(a,[])]}}}]])};
  const redo = ['Pending'], undo = [], disposed = [], diagnostics = [], failed = Error(fault);
  const native = {...host, scene, nodes:owners, FrameAuthorData:F,
    FrameHash:{...host.FrameHash,newId:()=>[b,c][serial++]},
    FramePlugins:{...host.FramePlugins,dispatch(){
      if (fault === 'afterCopy') { scene.meshes.push(unrelated,copied); throw failed; }
    }},
    objectActionQueue:Promise.resolve(), nativeClipboard:plan, sharedClipboard:async()=>null,
    clipboardSerial:null, selectionQueue:null, editSerial:null, appearanceQueue:null,
    objectSelection:selection, selectedRoots:()=>selection, poseObjects:()=>objects,
    snapshotFrames(){if (fault === 'snapshot' && current?.records.some(r=>r.id===c)) throw failed; return [];},
    restoreStructure(rows, selected) {
      F.reserveObjects(rows)();
      objects.splice(0,objects.length,...rows);
      selection.splice(0,selection.length,...selected);
      owners.splice(0,owners.length,...rows.map(o=>({nativeHash:o.hash,authorData:o.authoring?.authorData})));
    },
    restoreFrames:none, frameBatchDepth:0, selectionFrame:none, copyAppearanceTags:()=>[], unitePasteParent:none,
    releaseMorphState:none, disposeMesh:m=>disposed.push(m.hashId), transformSequence:0,
    measureMetadataBytes:()=>256,
    commitHostMetadataLease:(kind,action)=>{redo.length=0;undo.push(action);return undo.length;},
    releaseMetadataAction:none, reportUndo:none,
    FrameSpline:{request:none,async flush(){
      flushes++;
      if (paste) assert.equal(F.busy, true);
      if (fault === 'flush' || fault === 'success') scene.meshes.push(unrelated,copied);
      if (fault === 'flush') throw failed;
    }},
    nativeDecodePlan:()=>plan, nativeIOStart:none, nativeIOEnd:none, cameraConfig:none,
    captureMergeAppearance:()=>({materialAnchor:0,selectedMaterials:[]}), restoreMergeAppearance:none, releaseMergeAppearance:none,
    frameInstallMaterialState:none, appearanceLibrary:none, uploadPolygonSets:none, status:{},
    activeMaterial:0, materialAnchor:0, selectedMaterials:new Set(), syncMaterials:none, renderMaterials:none,
    syncMaterial:none, refreshMaterialOwners:none, draw:none, editError:err=>diagnostics.push(err),
    window:{frameDocumentation:{get:()=>({text:''}),importText:none}}, FrameDocumentation:{merge:()=>''},
    nativeSceneStats(){if(fault==='stats')throw failed;},lastImportReport:null};
  const replace = fault === 'stale' ?
    ';const flush=FrameSpline.flush;FrameSpline.flush=async()=>{await flush();scene={meshes:[]};};' : '';
  const run = new Function(...Object.keys(native),transferSource+replace+(paste?
    ';return pasteSelection;':';return ()=>mergeFile({name:"transfer.hash"});'))(...Object.values(native));
  if (fault === 'stats' || fault === 'success') {
    assert.deepEqual(await run(), [b]);
    assert.deepEqual(diagnostics, fault === 'stats' ? [failed] : []);
    assert.equal(flushes, 1);
    assert.equal(F.busy, false);
    assert.deepEqual(undo[0].created, []);
    assert.equal(undo.length, 1);
    assert.deepEqual(redo, []);
    assert.equal(current.records[0].id, c);
    return;
  }
  await assert.rejects(run(), err=>fault === 'stale' ? err.name === 'AbortError' : err === failed);
  assert.equal(flushes, fault === 'afterCopy' ? 0 : 1);
  assert.equal(F.busy, false);
  assert.deepEqual(redo, ['Pending']);
  assert.deepEqual(undo, []);
  if (fault === 'stale') {
    assert.deepEqual(disposed, []);
    assert.equal(objects.length, 2);
    return;
  }
  assert.deepEqual(objects, [resident]);
  assert.deepEqual(selection, [e]);
  const derived = fault === 'afterCopy' || fault === 'flush';
  assert.deepEqual(scene.meshes, derived ? [unrelated] : []);
  assert.deepEqual(disposed, derived ? [b] : []);
  assert.deepEqual(current, previous);
  assert.deepEqual(F.history(null,null), retired);
  assert.equal(F.restoreObjects([{hash:b}],[])[0].authoring, undefined);
}
for (const fault of ['afterCopy','flush','stale','success']) await transferFault(true,fault);
for (const paste of [true,false]) {
  await transferFault(paste,'snapshot');
  await transferFault(paste,'snapshot',true);
}
await transferFault(false,'flush');
await transferFault(false,'stats');
console.log('PASS G7-03 closures and G15-03/04 clipboard and HASH admission, rollback and publication');
