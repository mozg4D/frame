import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript, pluginEnabled} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {H} from "./hash-codec-fixture.mjs";
import {validatedBooleanVolume} from "./wasm-browser-core.mjs";
import fs, {readFile} from "node:fs/promises";
import {createHash} from "node:crypto";
import {fileURLToPath} from "node:url";
import {readyWithDiagnostics as ready} from "../tools/browser.mjs";
import path from "node:path";

// Cross a 4 MiB readback boundary with a partial last row. Keep the reference
// in the isolated test realm and compare every actual GPU position and index.
export async function measurePagedReadback(page) {
  return page.evaluate(async () => {
    const call = (tool,args = {}) => frameAI.call(tool,args);
    const info = frameEngine.renderer.device.adapterInfo, n = 450, w = n+1;
    const vertices = [], indices = [];
    for (let y=0;y<w;y++) for (let x=0;x<w;x++) {
      const i = y*w+x;
      vertices.push(x,y,((x+y)%8)/8);
      if (x && y) indices.push(i-w-1,i-w,i,i-w-1,i,i-1);
    }
    const verify = raw => {
      if (raw.vertices.length !== vertices.length || raw.indices.length !== indices.length ||
          !raw.vertices.every((v,i) => v === vertices[i]) || !raw.indices.every((v,i) => v === indices[i]))
        throw Error('Readback differed from the authored grid');
    };
    await call('scene.new');
    const {hash} = await call('mesh.create',{vertices,indices,storage:'texture'});
    const storage = (await call('scene.inspect')).objects.find(o => o.hash === hash).mesh.storage;
    const read = () => frameEngine.readGeometry(hash);
    const copies = [];
    const proto = GPUCommandEncoder.prototype, copy = proto.copyTextureToBuffer;
    try {
      proto.copyTextureToBuffer = function(src,dst,extent) {
        if (dst.buffer.label.startsWith('bounded HASH')) copies.push([extent[1],dst.buffer.size]);
        return copy.apply(this,arguments);
      };
      verify(await read());
    } finally { proto.copyTextureToBuffer = copy; }
    const samples = [];
    for (let i=0;i<7;i++) {
      const t = performance.now();
      const raw = await read();
      samples.push(performance.now()-t);
      verify(raw);
    }
    const saved = await call('scene.export',{includeData:true});
    await call('scene.open',{name:'paged-grid.hash',base64:saved.base64});
    verify(await read());
    const reopened = (await call('scene.inspect')).objects.find(o => o.hash === hash).mesh.storage;
    await call('scene.new');
    return {storage,reopened,vertices:vertices.length/3,triangles:indices.length/3,
      bytes:4*(vertices.length+indices.length),copies,samples,adapter:info.vendor,
      fallback:info.isFallbackAdapter,dpr:devicePixelRatio};
  });
}

export async function hashPagedReadbackChecks(page) {
  const r = await measurePagedReadback(page);
  assert.equal(r.storage,'texture');
  assert.equal(r.fallback,false);
  assert.ok(r.copies.length >= 2 && r.copies.length <= 4, 'Expected batched page reads, got '+r.copies.length);
  assert.ok(r.copies.some(([rows]) => rows > 1) && r.copies.every(([,size]) => size <= 4*1024*1024));
  return {pass:true,checks:[{name:'Paged positions and indices across staging boundaries and HASH reopen',pass:true,...r}]};
}

// HASH native state
export async function hashNativeStateBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    const session=await launch({headless:true}),page=session.page,errors=[];
page.on('pageerror',e=>errors.push(e.message));
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
const checks=[],check=(name,pass)=>{assert(pass,name);checks.push(name);console.log('PASS',name);};
try{
 await ready(page);await call('scene.new');
 const a=await call('scene.create',{type:'group',name:'First'}),b=await call('scene.create',{type:'group',name:'Second'}),unused=await call('material.create',{name:'Unassigned',params:{h:10,s:50,l:50}}),shared=await call('material.create',{name:'Shared',params:{h:120,s:60,l:50}}),privateMaterial=await call('material.create',{name:'Private',params:{h:240,s:70,l:50}});
 await call('material.assign',{id:a.hash,material:shared.uid});await call('material.assign',{id:b.hash,material:shared.uid});
 const child=await call('scene.create',{type:'group',name:'Child',parent:a.hash});await call('material.assign',{id:child.hash,material:privateMaterial.uid});
 await call('scene.delete',{ids:[a.hash]});
 const library=()=>page.evaluate(()=>materials.map(m=>({uid:m.uid,name:m.name}))),has=async uid=>(await library()).some(m=>m.uid===uid);
 check('Deleting a hierarchy removes its unused material',!await has(privateMaterial.uid));check('Shared and unassigned palette materials survive',await has(shared.uid)&&await has(unused.uid));
 await call('edit.history',{action:'undo'});check('Undo restores deleted objects, materials and bindings',await has(privateMaterial.uid)&&await page.evaluate(([hash,uid])=>nodes.some(n=>n.nativeHash===hash&&n.tags.some(t=>t.kind==='material'&&materials[t.material]?.uid===uid)),[child.hash,privateMaterial.uid]));
 await call('edit.history',{action:'redo'});check('Redo removes the same material again',!await has(privateMaterial.uid));
 await call('scene.delete',{ids:[b.hash]});check('Deleting the last shared owner removes its material',!await has(shared.uid));
 await call('edit.history',{action:'undo'});check('Undo restores the last shared owner and material',await has(shared.uid));
 check('UI Undo and Redo retain valid binary HASH snapshots and compact group journals',await page.evaluate(()=>{
   const saved = frameRetainedSnapshots();
   let full = 0, groups = 0, bytes = 0;
   for (const entry of saved) {
     if (!(entry instanceof Uint8Array)) return false;
     bytes += entry.byteLength;
     const value = FrameHash.openSnapshot(entry);
     if (Array.isArray(value.nodes)) { full++; continue; }
     const {groupOnly,groupEdits,selectionRecord} = value;
     if (groupOnly !== true || typeof groupEdits?.create !== 'boolean' ||
         !(groupEdits.records instanceof Uint8Array) || !groupEdits.records.length || groupEdits.records.length%32 ||
         !(selectionRecord instanceof Uint8Array) || selectionRecord.length<16 || selectionRecord.length%16)
       return false;
     groups++;
   }
   return full > 0 && groups > 0 && frameUIUndoBytes() >= bytes;
 }));
 const doc=await call('docs.get');await call('docs.create',{text:'Native HASH документация 😀',version:doc.version});
 const author=await call('authorData.get',{owner:'scene'}),record={id:'1'.repeat(32),revision:0,name:'Source',kind:'source',refs:[],payload:{language:'text',text:'\ufeffinert 😀'}};
 await call('authorData.replace',{owner:'scene',expected:{epoch:author.epoch,revision:author.data.revision},records:[record]});
 const saved=await call('scene.export',{includeData:true}),blob=new Blob([Buffer.from(saved.base64,'base64')]),input=H.reader(blob),index=await input.index();
 check('Saved scene metadata is a binary HASH value',index.get(H.K.parameters)?.type===H.T.value);for(const id of (await input.read(index.get(H.K.all)))){const r=index.get(H.address(id,'parameters'));if(r)assert.equal(r.type,H.T.value);}
 await call('scene.open',{name:'native.hash',base64:saved.base64});check('HASH round trip retains documentation, author data and shared material',(await call('docs.get')).text==='Native HASH документация 😀'&&(await call('authorData.get',{owner:'scene'})).data.records[0].payload.text===record.payload.text&&await has(shared.uid));
 for(const storage of ['auto','texture']){
  await call('scene.new');const mesh=await call('mesh.create',{name:'Triangles',storage,vertices:[0,0,0,10,0,0,0,10,0,10,10,0],indices:[0,1,2,1,3,2]});
  await call('view.set',{mode:'polygon'});await call('scene.select',{ids:[mesh.hash],mode:'polygon',components:[0]});
  await call('mesh.edit',{id:mesh.hash,op:'delete',mode:'polygon',faces:[0]});await call('edit.history',{action:'undo'});
  check(storage+' topology Undo restores triangles',(await call('scene.inspect')).objects.find(n=>n.id===mesh.id)?.mesh.triangles===2);
  await call('edit.history',{action:'redo'});check(storage+' topology Redo restores deletion',(await call('scene.inspect')).objects.find(n=>n.id===mesh.id)?.mesh.triangles===1);
 }
 await call('scene.open',{url:session.url+'/tests/scenes/component-square.hash'});check('Existing HASH assets remain readable',(await call('scene.inspect')).objects.length>0);
 await call('scene.new');const atomic=await call('plugins.create',{plugin:'atomic'}),command=(operation,args={})=>call('plugins.command',{id:atomic.hash,operation,args});
 await command('create-molecule',{name:'water'});check('Atomic uses native binary authoring records',(await command('inspect')).total===3);
 await call('scene.delete',{ids:[atomic.hash]});await call('edit.history',{action:'undo'});check('Binary Undo retains Atomic record leases after owner deletion',(await command('inspect')).total===3);
 const atoms=await call('scene.export',{includeData:true});await call('scene.open',{name:'atoms.hash',base64:atoms.base64});check('Atomic binary HASH round trip preserves atoms',(await command('inspect')).total===3);
 const parameterInput=H.reader(new Blob([Buffer.from(atoms.base64,'base64')])),parameterIndex=await parameterInput.index(),textParameters=[];for(const record of parameterIndex.values()){let type=record.type,value=await parameterInput.read(record);if(record.id===H.address(atomic.hash,'parameters')){type=H.T.text;value=JSON.stringify(value);}textParameters.push({id:record.id,type,value});}const invalidParameters=new Blob((await Promise.all(textParameters.map(r=>H.pack(r)))).map(r=>r.blob));await assert.rejects(call('scene.open',{name:'json-parameters.hash',base64:Buffer.from(await invalidParameters.arrayBuffer()).toString('base64')}),/JSON parameters are not supported/);check('JSON authoring parameters reject before replacing the native scene',(await command('inspect')).total===3);
 if(pluginEnabled('circuit')){await call('scene.new');const circuit=await call('plugins.create',{plugin:'circuit'}),circuitSaved=await call('scene.export',{includeData:true}),circuitInput=H.reader(new Blob([Buffer.from(circuitSaved.base64,'base64')])),circuitIndex=await circuitInput.index(),legacy=[];
 const field='c17c0170000000000000000000000001';
 for(const record of circuitIndex.values()){let type=record.type,value=await circuitInput.read(record);if(record.id===H.address(circuit.hash,'parameters'))value.pluginRecords.find(r=>r.key===field).type=H.T.text;if(record.id===H.address(circuit.hash,field)){type=H.T.text;value=JSON.stringify(H.values.decode(value));}legacy.push({id:record.id,type,value});}
 const legacyBlob=new Blob((await Promise.all(legacy.map(r=>H.pack(r)))).map(r=>r.blob));await assert.rejects(call('scene.open',{name:'legacy-circuit.hash',base64:Buffer.from(await legacyBlob.arrayBuffer()).toString('base64')}),/Wrong plugin HASH record type/);
 check('JSON plugin records reject before replacing the native scene',await page.evaluate(([hash,key])=>nodes.find(n=>n.nativeHash===hash).pluginRecords[key].type===0,[circuit.hash,field]));
 }else console.log('SKIP Circuit-specific HASH checks: plugin not requested');
 await call('scene.new');const text=await call('scene.create',{type:'text',params:{text:'Frame Текст O8B'}});check('Compact native font builds Text through the actual worker',!text.buildError&&text.spline?.segments>0);
 assert.deepEqual(errors,[]);console.log({pass:true,checks:checks.length});
}finally{await session.close();}
    return finalizeCapturedScript("hashNativeStateBrowser", _logs);
  })();
}

// HASH best effort
const {hashBestEffortBrowserChecks} = (() => {
  const sourcePaths = ['index.html', 'tests/hash-browser.mjs', 'tools/browser.mjs', 'plugins/index.json'];
const sourceHashes = async () => Object.fromEntries(await Promise.all(sourcePaths.map(async path =>
  [path, createHash('sha256').update(await readFile(new URL('../' + path, import.meta.url))).digest('hex')])));
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const ids = Object.fromEntries(['group', 'mesh', 'known', 'instance', 'external', 'tag'].map((key, i) => [key, String(i + 1).repeat(32)]));
const knownID = 'hash-known-fixture', knownType = 'hash_known_fixture';
const missingID = 'hash-unavailable-fixture', missingType = 'hash_unavailable_fixture', missingMeshType = 'hash_unavailable_mesh';
const missingTag = 'hash_unavailable_tag';
const recordKeys = Object.fromEntries(['bytes', 'uint32', 'ids', 'float32', 'float64', 'text'].map((key, i) => [key, (i + 10).toString(16).repeat(32)]));
// A field key can equal an object identity without becoming an object reference.
recordKeys.text = ids.mesh;
const fixtureConfig = {ids, knownID, knownType, missingID, missingType, missingMeshType, missingTag, recordKeys};

// HASH completion diagnostics are published after the GPU scene is installed.
// dataset.scene can contain counts without a filename. Content is checked separately
// through scene.inspect below; neither a recent filename nor an idle UI suffices.
function nativeOpenComplete({fileBytes, previousHashLoad}) {
  const app = document.querySelector('#app'), canvas = document.querySelector('#frame-engine-canvas');
  if (!app || !canvas || app.inert || !globalThis.frameEngine?.idle || canvas.dataset.ready !== 'true' || canvas.dataset.operationError) return false;
  const raw = canvas.dataset.hashLoad;
  if (!raw || raw === previousHashLoad) return false;
  let load; try { load = JSON.parse(raw); } catch { return false; }
  return load?.fileBytes === fileBytes && Number.isFinite(load.elapsedMs) && load.elapsedMs >= 0;
}

// Executed in the actual application page. This uses the shipped codec, including
// compression, and bounded authored records rather than a parallel HASH encoder.
async function fixtureInPage({config: c, variant = 'normal'}) {
  const {K, T} = FrameHash, h = c.ids, key = c.recordKeys, records = new Map();
  const put = (id, type, value) => records.set(id, {id, type, value});
  const property = (id, field, type, value) => put(FrameHash.address(id, field), type, value);
  const matrix = (x, y, z, sy = 1) => [1, 0, 0, 0, sy, 0, 0, 0, 1, x, y, z];
  const matrices = {group: matrix(3, 5, -7), mesh: matrix(-4, 6, 8, 2), known: matrix(0, 1, 0), instance: matrix(10, 0, 0), external: matrix(-12, 0, 0)};
  const track = (base, value) => ({kind: 'number', dimensions: Array.isArray(base) ? base.length : 1, base, keys: [[0, {v: base, mode: 'hard'}], [10, {v: value, mode: 'hard'}]]});
  const groupAuthoring = {
    version: 1,
    plugin: {id: c.missingID, type: c.missingType, params: {Owner: h.mesh, Note: h.group, Path: 'pose:' + h.mesh + ':x', Value: 7, Nested: {Owner: h.group, list: [h.mesh]}}},
    tags: [{uid: h.tag, kind: c.missingTag, params: {Owner: h.mesh, Note: h.group, Value: 12}, poses: 'future-shape'}],
    animation: [['position', track([3, 5, -7], [31, 5, -7])], ['param:Value', track(7, 77)], ['tag:' + h.tag + ':Value', track(12, 120)]],
    pluginRecords: Object.entries(key).map(([name, key]) => ({key, type: T[name]}))
  };
  const meshAuthoring = {version: 1, plugin: {id: c.knownID, type: c.missingMeshType, params: {Owner: h.group, Note: h.mesh, Value: 3}}, tags: [], animation: []};
  const knownAuthoring = {version: 1, plugin: {id: c.knownID, type: c.knownType, params: {Owner: h.group, Note: h.group, Value: 2}}, tags: [], animation: []};
  const payloads = {
    bytes: new Uint8Array([0, 1, 127, 128, 255]),
    uint32: new Uint32Array([0, 1, 2147483648, 4294967295]),
    ids: [h.mesh, h.external],
    float32: new Float32Array([0, -0, 1.25, -3.5, 1 / 3]),
    float64: new Float64Array([0, -0, Math.PI, 1 / 3, 1e-200, -1e200]),
    text: h.group + '|pose:' + h.mesh + ':x|opaque UTF-8 \u03a9'
  };
  const vertices = new Float32Array([0, 0, 0, 12, 0, 0, 0, 9, 0]), indices = new Uint32Array([0, 1, 2]);
  const expected = {matrices, groupAuthoring: structuredClone(groupAuthoring), meshAuthoring: structuredClone(meshAuthoring), payloads: {}};
  for (const [name, value] of Object.entries(payloads)) expected.payloads[key[name]] = {type: T[name], value: ArrayBuffer.isView(value) || Array.isArray(value) ? Array.from(value) : value, rawHex: ArrayBuffer.isView(value) ? Array.from(new Uint8Array(value.buffer, value.byteOffset, value.byteLength), n => n.toString(16).padStart(2, '0')).join('') : null};
  put(K.version, T.uint32, new Uint32Array([1]));
  put(K.all, T.ids, ['group', 'mesh', 'known', 'instance', 'external'].map(n => h[n]));
  put(K.parameters, T.value, {version: 1, frame: 0, total: 10, materials: []});
  for (const name of ['group', 'mesh', 'known', 'instance', 'external']) {
    property(h[name], 'type', T.bytes, new Uint8Array([name === 'mesh' ? 1 : 0]));
    property(h[name], 'name', T.text, 'Best effort ' + name);
    property(h[name], 'matrix', T.float64, new Float64Array(matrices[name]));
    if (['mesh', 'known', 'instance'].includes(name)) property(h[name], 'parent', T.ids, [h.group]);
  }
  property(h.mesh, 'positions', T.float32, vertices);
  property(h.mesh, 'indices', T.uint32, indices);
  property(h.instance, 'spline', T.bytes, FrameSpline.encodeShape({type: 'instance', params: {object: h.mesh}}));
  for (const [name, value] of Object.entries(payloads)) property(h.group, key[name], T[name], value);
  const extensions = ['fedcba98765432100123456789abcdef', '0123456789abcdeffedcba9876543210'];
  put(extensions[0], T.bytes, new Uint8Array([9, 8, 7]));
  // FrameHash.pack accepts typed bytes; the unknown low type is only addressed
  // extension data, never a replacement for a required native property.
  put(extensions[1], 77, new Uint8Array([6, 5, 4, 3]));
  switch (variant) {
    case 'foreign-id-installed-type': groupAuthoring.plugin.type = c.knownType; break;
    case 'bad-known-parameters': knownAuthoring.plugin.params.Value = 'not a number'; break;
    case 'bad-known-tag': knownAuthoring.tags = [{uid: h.tag, kind: 'morph', params: {mode: 'Solve'}, poses: 'invalid'}]; break;
    case 'bad-unknown-params-array': groupAuthoring.plugin.params = []; break;
    case 'bad-unknown-id': groupAuthoring.plugin.id = 12; break;
    case 'bad-unknown-type': groupAuthoring.plugin.type = 'invalid type'; break;
    case 'bad-unknown-tag': groupAuthoring.tags[0].params = []; break;
    case 'bad-unknown-tag-uid': groupAuthoring.tags[0].uid = 'invalid'; break;
    case 'bad-animation': groupAuthoring.animation[1][1].dimensions = 4; break;
    case 'bad-plugin-record-type': groupAuthoring.pluginRecords[0].type = 77; break;
    case 'bad-plugin-record-value': property(h.group, key.float64, T.float64, new Float64Array([NaN])); break;
    case 'inline-record-values': groupAuthoring.recordValues = {[key.float64]: {type: T.float64, value: [1, 2]}}; break;
    case 'bad-index': property(h.mesh, 'indices', T.uint32, new Uint32Array([0, 1, 100])); break;
    case 'bad-position': property(h.mesh, 'positions', T.float32, new Float32Array([0, 0, 0, NaN, 0, 0, 0, 9, 0])); break;
    case 'missing-positions': records.delete(FrameHash.address(h.mesh, 'positions')); break;
    case 'wrong-position-type': property(h.mesh, 'positions', T.float64, new Float64Array(vertices)); break;
    case 'hierarchy-cycle': property(h.group, 'parent', T.ids, [h.mesh]); break;
    case 'missing-parent': property(h.group, 'parent', T.ids, ['9'.repeat(32)]); break;
    case 'singular-matrix': property(h.group, 'matrix', T.float64, new Float64Array(12)); break;
    case 'future-required-type': put(K.version, 77, new Uint8Array([1, 0, 0, 0])); break;
    case 'bad-version': put(K.version, T.uint32, new Uint32Array([2])); break;
    case 'bad-flags': property(h.group, 'flags', T.bytes, new Uint8Array([255])); break;
  }
  property(h.group, 'parameters', T.value, groupAuthoring);
  property(h.mesh, 'parameters', T.value, meshAuthoring);
  property(h.known, 'parameters', T.value, knownAuthoring);
  const parts = [];
  for (const record of records.values()) parts.push((await FrameHash.pack(record)).blob);
  if (variant === 'duplicate-address') parts.push(parts[0]);
  if (variant === 'truncated-header') parts.push(new Uint8Array([0, 1, 2]));
  let bytes = new Uint8Array(await new Blob(parts).arrayBuffer());
  if (variant === 'truncated-payload') bytes = bytes.slice(0, -1);
  if (variant === 'oversized-header') new DataView(bytes.buffer).setBigUint64(18, BigInt(bytes.length + 1), true);
  if (bytes.length > 65536) throw Error('The best-effort fixture must remain below 64 KiB');
  return {base64: btoa(String.fromCharCode(...bytes)), bytes: bytes.length, records: records.size, expected, extensions, variant};
}

// Inspect an exported file through the same shipped codec, not live internals.
async function decodeInPage(base64) {
  const file = new Blob([Uint8Array.from(atob(base64), c => c.charCodeAt(0))]), index = await FrameHash.index(file), out = {};
  for (const [id, record] of index) {
    const value = await FrameHash.read(file, record);
    out[id] = {type: record.type, value: ArrayBuffer.isView(value) || Array.isArray(value) ? Array.from(value) : value, rawHex: ArrayBuffer.isView(value) ? Array.from(new Uint8Array(value.buffer, value.byteOffset, value.byteLength), n => n.toString(16).padStart(2, '0')).join('') : null};
  }
  return {records: out, objects: out[FrameHash.K.all].value.map(hash => ({hash, authoring: out[FrameHash.address(hash, 'parameters')] ? out[FrameHash.address(hash, 'parameters')].value : null,
    pluginRecords: Object.fromEntries((out[FrameHash.address(hash, 'parameters')] ? out[FrameHash.address(hash, 'parameters')].value.pluginRecords || [] : []).map(r => [r.key, out[FrameHash.address(hash, r.key)]]))}))};
}

// Isolated context: shared-suite callers' working scenes are never modified.
async function hashBestEffortBrowserChecks(parent) {
  const sources = await sourceHashes(), checks = [], timings = [], cases = [], errors = [], consoleErrors = [], diagnostics = {};
  const context = await parent.context().browser().newContext({viewport: {width: 1280, height: 900}, serviceWorkers: 'block'});
  const page = await context.newPage();
  const observe = p => { p.on('pageerror', e => errors.push(e.stack || e.message)); p.on('console', m => { if (m.type() !== 'error') return;const url=m.location().url;if(url?.endsWith('/plugins/'+missingID+'/plugin.json')&&/\b404\b/.test(m.text()))(diagnostics.expectedMissingManifestErrors??=[]).push({url,text:m.text()});else consoleErrors.push(m.text()); }); };
  observe(page);
  const callOn = (p, name, args = {}) => p.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const call = (name, args = {}) => callOn(page, name, args);
  const state = () => call('scene.inspect');
  const make = variant => page.evaluate(fixtureInPage, {config: fixtureConfig, variant});
  const decode = base64 => page.evaluate(decodeInPage, base64);
  const exported = async () => decode((await call('scene.export', {includeData: true})).base64);
  let currentCase = null, result, scoped = false, lateInstalled = false;
  const check = (name, pass, detail) => { checks.push({name, pass: !!pass, ...(detail === undefined ? {} : {detail})}); assert.ok(pass, name + (detail === undefined ? '' : ': ' + JSON.stringify(detail))); };
  const equal = (name, actual, expected) => check(name, same(actual, expected), same(actual, expected) ? undefined : {actual, expected});
  const timed = async (operation, budgetMs, fn) => { const start = performance.now(); const value = await fn(), ms = performance.now() - start; timings.push({operation, ms, budgetMs}); check(operation + ' latency', ms < budgetMs, {ms, budgetMs}); return value; };
  const runCase = async (name, fn) => { currentCase = {name, pass: false}; cases.push(currentCase); await fn(); currentCase.pass = true; currentCase = null; };
  const attachGPU = async p => p.evaluate(() => {
    const device = frameEngine.renderer.device;
    window.__hashBestGPU = {device, errors: [], lost: null};
    device.addEventListener('uncapturederror', e => __hashBestGPU.errors.push(e.error.message));
    device.lost.then(e => { __hashBestGPU.lost = {reason: e.reason, message: e.message}; });
    device.pushErrorScope('validation');
    return device.adapterInfo ? Object.fromEntries(['vendor', 'architecture', 'device', 'description', 'isFallbackAdapter'].map(k => [k, device.adapterInfo[k]])) : null;
  });
  const finishGPU = p => p.evaluate(async () => { const s = __hashBestGPU; await s.device.queue.onSubmittedWorkDone(); return {validation: (await s.device.popErrorScope())?.message || null, uncaptured: s.errors, lost: s.lost, changed: s.device !== frameEngine.renderer.device}; });
  const gpuOK = g => !g.validation && !g.uncaptured.length && !g.lost && !g.changed;
  const checkHardware = (name, h) => check(name, h && Object.values(h).some(v => typeof v === 'string' && v) && !h.isFallbackAdapter && !/swiftshader|llvmpipe|lavapipe|software/i.test(JSON.stringify(h)), h);
  let fixture, saved, remappedSave, copiedHashes;
  try {
    const catalogue = JSON.parse(await readFile(new URL('../plugins/index.json', import.meta.url), 'utf8'));
    const declaration = type => ({type, name: 'HASH fixture', fields: {Owner: '', Note: '', Value: 1}, textFields: ['Note']});
    // The manifest and probe are fulfilled in this context. Neither is an installed runtime.
    const probe = 'hash-probe.mjs';
    await context.route('**/plugins/index.json', route => route.fulfill({json: [...catalogue, knownID + '/plugin.json', ...(lateInstalled ? [missingID + '/plugin.json'] : [])]}));
    await context.route('**/plugins/' + knownID + '/plugin.json', route => route.fulfill({json: {id: knownID, name: 'HASH known fixture', icon: 'icon.svg', module: probe, objects: [declaration(knownType), ...(lateInstalled ? [declaration(missingMeshType)] : [])]}}));
    // HASH now discovers referenced manifests directly, before catalogue loading.
    // A missing package must return 404 until the late-installation case.
    await context.route('**/plugins/' + missingID + '/plugin.json', route => lateInstalled?route.fulfill({json: {id: missingID, name: 'HASH formerly unavailable fixture', icon: 'icon.svg', module: probe, objects: [declaration(missingType)], tags: [{kind: missingTag, name: 'Formerly unavailable tag', text: 'HT', fields: {Value: 12}}]}}):route.fulfill({status:404,contentType:'text/plain',body:'Fixture plugin is not installed'}));
    const module = `export function activate(context) { context.operations.register([{id:'probe',description:'Read known HASH fixture',inputSchema:{type:'object',properties:{},additionalProperties:false},readOnly:true,run(hash) { const n=context.document.object(hash); return {hash:n.nativeHash,type:n.type,params:n.params}; }}]); }`;
    for (const id of [knownID, missingID]) {
      await context.route('**/plugins/' + id + '/icon.svg', route => route.fulfill({
        contentType: 'image/svg+xml', body: '<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16"><circle cx="8" cy="8" r="6"/></svg>'
      }));
      await context.route('**/plugins/' + id + '/' + probe, route => route.fulfill({contentType: 'text/javascript', body: module}));
    }
    await page.goto(parent.url());
    await ready(page);
    diagnostics.hardware = await attachGPU(page); scoped = true;
    checkHardware('Real identifiable hardware WebGPU with no software fallback', diagnostics.hardware);
    fixture = await timed('Build bounded fixture with shipped FrameHash codec', 2000, () => make('normal'));
    diagnostics.fixture = {bytes: fixture.bytes, records: fixture.records, sha256: createHash('sha256').update(Buffer.from(fixture.base64, 'base64')).digest('hex')};

    const assertShells = async (label, groupHash = ids.group, meshHash = ids.mesh) => {
      const s = await state(), group = s.objects.find(n => n.hash === groupHash), mesh = s.objects.find(n => n.hash === meshHash);
      check(label + ' preserves native group and mesh shells', group?.type === 'group' && mesh?.type === 'mesh' && mesh.mesh?.triangles === 1);
      check(label + ' keeps unavailable tags out of active tags', !group.tags.some(t => t.kind === missingTag));
      check(label + ' creates no unavailable plugin parameters on native shells', !Object.hasOwn(group.params, 'Value') && !Object.hasOwn(mesh.params, 'Value'));
      return {s, group, mesh};
    };
    const assertRecords = (label, actual, expectedIDs = [ids.mesh, ids.external]) => {
      for (const [key, expected] of Object.entries(fixture.expected.payloads)) equal(label + ' retains binary/text record type ' + expected.type, actual[key], expected.type === 4 ? {...expected, value: expectedIDs} : expected);
    };

    await runCase('Real Open chooser, native shells, supported children and references', async () => {
      await timed('Native Open file input completion', 6000, async () => {
        const previousHashLoad = await page.locator('#frame-engine-canvas').getAttribute('data-hash-load');
        await page.locator('#frameSceneFile').setInputFiles({name: 'best-effort.hash', mimeType: 'application/x-frame-hash', buffer: Buffer.from(fixture.base64, 'base64')});
        await page.waitForFunction(nativeOpenComplete, {fileBytes: fixture.bytes, previousHashLoad}, {timeout: 6000});
        await state();
      });
      const {s} = await assertShells('Open');
      equal('Open preserves every authored hash and owner count', s.objects.map(n => n.hash).sort(), ['group', 'mesh', 'known', 'instance', 'external'].map(k => ids[k]).sort());
      for (const key of ['group', 'mesh', 'known', 'instance', 'external']) {
        const object = s.objects.find(n => n.hash === ids[key]);
        equal('Open preserves ' + key + ' local affine transform', object.matrix, fixture.expected.matrices[key]);
        equal('Open preserves ' + key + ' native parent', object.parent, ['mesh', 'known', 'instance'].includes(key) ? ids.group : null);
      }
      const known = s.objects.find(n => n.hash === ids.known), instance = s.objects.find(n => n.hash === ids.instance);
      check('Installed child retains type and canonical link to unavailable parent', known.type === knownType && known.params.Owner === ids.group);
      check('Native Instance retains link to unavailable mesh shell', instance.type === 'instance' && instance.params.object === ids.mesh);
      const probe = await call('plugins.command', {id: ids.known, operation: 'probe'});
      check('Installed child plugin is active and callable', probe.type === knownType && probe.params.Value === 2);
      const report = await call('diagnostics.import'); diagnostics.import = report;
      check('HASH import diagnostics expose unavailable plugin identities', report?.format === 'hash' && Array.isArray(report.unavailablePlugins) && report.unavailablePlugins.some(p => p.hash === ids.group && p.id === missingID && p.type === missingType) && report.unavailablePlugins.some(p => p.hash === ids.mesh && p.id === knownID && p.type === missingMeshType), report);
      check('HASH import diagnostics expose unavailable tag identity', Array.isArray(report.unavailableTags) && report.unavailableTags.some(t => t.hash === ids.group && t.uid === ids.tag && t.kind === missingTag), report?.unavailableTags);
      equal('Unknown supported and future addressed records are diagnosed', [...report.ignoredExtensionRecords].sort(), [...fixture.extensions].sort());
    });

    await runCase('Unavailable animation quarantine with live native PSR', async () => {
      const animation = await call('animation.inspect', {id: ids.group});
      equal('Only native PSR track remains active on unavailable owner', animation.channels.map(c => c.path), ['position']);
      await timed('Native PSR seek with unavailable plugin animation', 2000, () => call('animation.seek', {frame: 10}));
      const {group} = await assertShells('Animated');
      equal('Native PSR evaluates the expected frame', group.matrix.slice(9), [31, 5, -7]);
      await call('animation.seek', {frame: 0});
      const decoded = await exported(), owner = decoded.objects.find(n => n.hash === ids.group);
      equal('Quarantined plugin parameters remain authored instead of evaluated', owner.authoring.plugin, fixture.expected.groupAuthoring.plugin);
      equal('Quarantined unknown tag payload remains authored', owner.authoring.tags, fixture.expected.groupAuthoring.tags);
      for (const path of ['param:Value', 'tag:' + ids.tag + ':Value']) equal('Quarantined animation survives canonical authoring: ' + path, owner.authoring.animation.find(r => r[0] === path), fixture.expected.groupAuthoring.animation.find(r => r[0] === path));
      assertRecords('Open', owner.pluginRecords);
      check('Unknown addressed extension payloads are omitted, not retained as blobs', fixture.extensions.every(id => !Object.hasOwn(decoded.records, id)));
    });

    await runCase('Native Save write and API HASH Open round trip', async () => {
      await page.evaluate(() => {
        window.__hashSave = {closed: false, parts: [], name: null};
        window.showSaveFilePicker = async options => ({name: __hashSave.name = options.suggestedName, createWritable: async () => ({write: async part => __hashSave.parts.push(new Blob([part])), close: async () => { __hashSave.closed = true; }, abort: async () => { throw Error('Unexpected Save abort'); }})});
      });
      await timed('Native Save button completed HASH write', 5000, async () => {
        await page.locator('#btnSave').click();
        await page.waitForFunction(() => __hashSave.closed && frameEngine.idle, null, {timeout: 5000});
      });
      saved = await page.evaluate(async () => { const bytes = new Uint8Array(await new Blob(__hashSave.parts).arrayBuffer()); return {base64: btoa(String.fromCharCode(...bytes)), name: __hashSave.name}; });
      check('Native Save chooses a HASH filename', saved.name?.endsWith('.hash'));
      const before = await decode(saved.base64);
      assertRecords('Native Save', before.objects.find(n => n.hash === ids.group).pluginRecords);
      await timed('API HASH Open of completed native Save', 5000, () => call('scene.open', {name: 'best-effort-saved.hash', base64: saved.base64}));
      await assertShells('Save/Open');
      const after = await exported(), group = after.objects.find(n => n.hash === ids.group);
      equal('Save/Open retains ordinary unknown plugin descriptor', group.authoring.plugin, fixture.expected.groupAuthoring.plugin);
      check('Ordinary Open does not mark identities unresolved', !group.authoring.pluginReferencesUnresolved && !group.authoring.tags[0].referencesUnresolved);
      assertRecords('Save/Open', group.pluginRecords);
    });

    const verifyRemap = async (label, roots, externalCopied) => {
      const list = (await state()).objects, group = roots.find(n => n.name === 'Best effort group');
      check(label + ' creates a fresh native root', group && group.hash !== ids.group);
      const mesh = list.find(n => n.name === 'Best effort mesh' && n.parent === group.hash), known = list.find(n => n.name === 'Best effort known' && n.parent === group.hash), instance = list.find(n => n.name === 'Best effort instance' && n.parent === group.hash);
      const external = externalCopied ? roots.find(n => n.name === 'Best effort external')?.hash : ids.external;
      check(label + ' retains children and remaps supported references', mesh && known && instance && mesh.hash !== ids.mesh && known.type === knownType && known.params.Owner === group.hash && known.params.Note === ids.group && instance.params.object === mesh.hash && external);
      await assertShells(label, group.hash, mesh.hash);
      equal(label + ' preserves copied local transforms', [group.matrix, mesh.matrix], [fixture.expected.matrices.group, fixture.expected.matrices.mesh]);
      const decoded = await exported(), owner = decoded.objects.find(n => n.hash === group.hash), meshOwner = decoded.objects.find(n => n.hash === mesh.hash);
      equal(label + ' preserves opaque plugin JSON strings and nested values verbatim', owner.authoring.plugin, fixture.expected.groupAuthoring.plugin);
      check(label + ' keeps an ordinary plugin descriptor plus unresolved-reference flag', owner.authoring.pluginReferencesUnresolved === true && meshOwner.authoring.pluginReferencesUnresolved === true);
      const tag = owner.authoring.tags.find(t => t.kind === missingTag);
      check(label + ' follows native owner-scoped tag identity and marks it unresolved', tag && (externalCopied ? tag.uid !== ids.tag : tag.uid === ids.tag) && tag.referencesUnresolved === true);
      equal(label + ' does not guess references inside unknown tag payload', tag.params, fixture.expected.groupAuthoring.tags[0].params);
      equal(label + ' does not interpret unknown tag poses as Morph data', tag.poses, 'future-shape');
      check(label + ' preserves the quarantined tag animation at its native tag identity', owner.authoring.animation.some(row => row[0] === 'tag:' + tag.uid + ':Value'));
      assertRecords(label, owner.pluginRecords, [mesh.hash, external]);
      const original = decoded.objects.find(n => n.hash === ids.group);
      if (original) {
        assertRecords(label + ' original source', original.pluginRecords);
        equal(label + ' leaves source opaque plugin metadata unchanged', original.authoring.plugin, fixture.expected.groupAuthoring.plugin);
        check(label + ' does not quarantine unchanged source identities', !original.authoring.pluginReferencesUnresolved && !original.authoring.tags[0].referencesUnresolved);
      }
      const active = await call('animation.inspect', {id: group.hash});
      equal(label + ' leaves unknown parameter/tag animation inactive', active.channels.map(c => c.path), ['position']);
      return {group: group.hash, mesh: mesh.hash, known: known.hash, instance: instance.hash, external};
    };

    await runCase('Duplicate, same-tab clipboard, HASH Merge and Undo/Redo', async () => {
      let copied = await timed('Native duplicate of unavailable owner subtree', 3500, () => call('scene.duplicate', {ids: [ids.group]}));
      copiedHashes = await verifyRemap('Duplicate', copied.objects, false);
      await timed('Duplicate Undo', 2500, () => call('edit.history', {action: 'undo'}));
      check('Duplicate Undo removes the copied owner and children', !(await state()).objects.some(n => [copiedHashes.group, copiedHashes.mesh, copiedHashes.known, copiedHashes.instance].includes(n.hash)));
      await timed('Duplicate Redo', 3500, () => call('edit.history', {action: 'redo'}));
      equal('Duplicate Redo keeps the same allocated identities', await verifyRemap('Duplicate Redo', (await state()).objects.filter(n => n.hash === copiedHashes.group), false), copiedHashes);
      await call('scene.delete', {ids: [copiedHashes.group]});
      await call('scene.select', {ids: [ids.group]});
      await timed('Native clipboard capture of unavailable owner', 2500, () => call('edit.copy'));
      copied = await timed('Native clipboard paste of unavailable owner', 3500, () => call('edit.paste'));
      copiedHashes = await verifyRemap('Clipboard', copied.objects, false);
      await call('scene.delete', {ids: [copiedHashes.group]});
      await context.route('**/best-effort-merge.hash', route => route.fulfill({contentType: 'application/x-frame-hash', body: Buffer.from(saved.base64, 'base64')}));
      const prior = (await state()).objects.map(n => n.hash).sort();
      copied = await timed('HASH Merge of unavailable plugin owners', 6000, () => call('scene.merge', {url: 'best-effort-merge.hash'}));
      copiedHashes = await verifyRemap('HASH Merge', copied.objects, true);
      await timed('HASH Merge Undo', 3000, () => call('edit.history', {action: 'undo'}));
      equal('HASH Merge is one Undo transaction', (await state()).objects.map(n => n.hash).sort(), prior);
      await timed('HASH Merge Redo', 3500, () => call('edit.history', {action: 'redo'}));
      const restored = (await state()).objects.filter(n => [copiedHashes.group, copiedHashes.external].includes(n.hash));
      equal('HASH Merge Redo retains remapped identities and quarantine', await verifyRemap('HASH Merge Redo', restored, true), copiedHashes);
      // Only remapped objects are kept in this file. An original, now available
      // descriptor must not obscure whether the unresolved flag prevents activation.
      await call('scene.delete', {ids: [ids.group, ids.external]});
      remappedSave = await call('scene.export', {includeData: true});
      await timed('Reopen remapped unknown descriptors', 5000, () => call('scene.open', {name: 'unresolved.hash', base64: remappedSave.base64}));
      await assertShells('Reopened remap', copiedHashes.group, copiedHashes.mesh);
      const reopened = (await exported()).objects.find(n => n.hash === copiedHashes.group);
      check('Unresolved flag survives HASH Save/Open', reopened.authoring.pluginReferencesUnresolved === true && reopened.authoring.tags[0].referencesUnresolved === true);
      assertRecords('Reopened remap', reopened.pluginRecords, [copiedHashes.mesh, copiedHashes.external]);
    });

    await runCase('Foreign plugin ID cannot inherit an installed type schema', async () => {
      const collision = await make('foreign-id-installed-type');
      await timed('Open foreign plugin ID with an installed type name', 5000, () => call('scene.open', {name: 'foreign-id.hash', base64: collision.base64}));
      await assertShells('Foreign ID');
      const owner = (await exported()).objects.find(n => n.hash === ids.group);
      equal('Foreign ID payload is retained without installed-schema reinterpretation', owner.authoring.plugin, {...fixture.expected.groupAuthoring.plugin, type: knownType});
    });

    await runCase('Corrupt required data still rejects atomically', async () => {
      await call('scene.open', {name: 'atomic-baseline.hash', base64: saved.base64});
      const marker = await call('scene.create', {type: 'group', name: 'History sentinel'});
      const before = (await state()).objects, priorReport = await call('diagnostics.import'), beforeGeometry = await call('diagnostics.mesh', {id: ids.mesh, geometry: true});
      const rejected = ['bad-known-parameters', 'bad-known-tag', 'bad-unknown-params-array', 'bad-unknown-id', 'bad-unknown-type', 'bad-unknown-tag', 'bad-unknown-tag-uid', 'bad-animation', 'bad-plugin-record-type', 'bad-plugin-record-value', 'inline-record-values', 'bad-index', 'bad-position', 'missing-positions', 'wrong-position-type', 'hierarchy-cycle', 'missing-parent', 'singular-matrix', 'future-required-type', 'bad-version', 'bad-flags', 'duplicate-address', 'truncated-header', 'truncated-payload', 'oversized-header'];
      diagnostics.rejections = [];
      for (const variant of rejected) {
        const input = await make(variant); let message = null;
        await timed('Reject ' + variant + ' before scene replacement', 3000, async () => { try { await call('scene.open', {name: variant + '.hash', base64: input.base64}); } catch (error) { message = error.message; } });
        check(variant + ' rejects rather than reporting partial success', !!message);
        equal(variant + ' preserves every current object', (await state()).objects, before);
        equal(variant + ' preserves previous successful import diagnostics', await call('diagnostics.import'), priorReport);
        diagnostics.rejections.push({variant, error: message});
        await page.evaluate(() => { const canvas = document.querySelector('#frame-engine-canvas'); delete canvas.dataset.operationError; delete canvas.dataset.operationStack; });
      }
      const afterGeometry = await call('diagnostics.mesh', {id: ids.mesh, geometry: true});
      equal('All rejection cases preserve canonical GPU positions', afterGeometry.positionsSHA256, beforeGeometry.positionsSHA256);
      equal('All rejection cases preserve canonical GPU indices', afterGeometry.indicesSHA256, beforeGeometry.indicesSHA256);
      await call('edit.history', {action: 'undo'});
      check('Rejected files do not create history entries', !(await state()).objects.some(n => n.hash === marker.hash));
    });

    await runCase('Plugin installation cannot reactivate remapped opaque references', async () => {
      lateInstalled = true;
      const late = await context.newPage(); observe(late); let lateScoped = false;
      try {
        await late.goto(parent.url()); await ready(late);
        diagnostics.lateHardware = await attachGPU(late); lateScoped = true;
        checkHardware('Late-plugin context uses hardware WebGPU', diagnostics.lateHardware);
        await callOn(late, 'plugins.list');
        const available = await callOn(late, 'app.describe');
        check('Both formerly unavailable object types are now installed', Object.hasOwn(available.objects, missingType) && Object.hasOwn(available.objects, missingMeshType));
        check('Formerly unavailable tag kind is now installed', (await callOn(late, 'tag.list')).some(tag => tag.kind === missingTag));
        const opened = await timed('Open unresolved file with newly installed plugins', 6000, () => callOn(late, 'scene.open', {name: 'unresolved-installed.hash', base64: remappedSave.base64}));
        const group = opened.objects.find(n => n.hash === copiedHashes.group), mesh = opened.objects.find(n => n.hash === copiedHashes.mesh);
        check('Persisted unresolved flags keep group/mesh shells inactive after installation', group?.type === 'group' && mesh?.type === 'mesh' && !Object.hasOwn(group.params, 'Value'));
        check('Persisted unresolved flag keeps the now-installed tag inactive', !group.tags.some(tag => tag.kind === missingTag));
        const report = await callOn(late, 'diagnostics.import');
        check('Now-installed unresolved descriptors are still diagnosed', report.unavailablePlugins.some(p => p.hash === copiedHashes.group) && report.unavailablePlugins.some(p => p.hash === copiedHashes.mesh));
        const lateSaved = await callOn(late, 'scene.export', {includeData: true}), lateDecoded = await late.evaluate(decodeInPage, lateSaved.base64), owner = lateDecoded.objects.find(n => n.hash === copiedHashes.group);
        equal('New plugin availability cannot alter opaque authored parameters', owner.authoring.plugin, fixture.expected.groupAuthoring.plugin);
        check('New plugin availability cannot clear unresolved-reference flag', owner.authoring.pluginReferencesUnresolved === true);
        equal('New tag availability cannot reinterpret opaque tag payload', owner.authoring.tags[0].params, fixture.expected.groupAuthoring.tags[0].params);
        check('New tag availability retains the opaque poses field and unresolved flag', owner.authoring.tags[0].poses === 'future-shape' && owner.authoring.tags[0].referencesUnresolved === true);
        assertRecords('Late installation', owner.pluginRecords, [copiedHashes.mesh, copiedHashes.external]);
        diagnostics.lateGPU = await finishGPU(late); lateScoped = false;
        check('Late-plugin context has no GPU validation, uncaptured, loss or replacement error', gpuOK(diagnostics.lateGPU), diagnostics.lateGPU);
      } finally { if (lateScoped) await finishGPU(late).catch(() => {}); await late.close(); }
    });

    diagnostics.frames = await timed('Bounded imported-scene frame measurement', 3000, () => call('diagnostics.frame', {frames: 3}));
    check('Imported scene has measured bounded CPU and GPU frame times', diagnostics.frames.frames.length === 3 && diagnostics.frames.frames.every(f => Number.isFinite(f.cpuMs) && Number.isFinite(f.gpuMs) && f.cpuMs < 100 && f.gpuMs < 100), diagnostics.frames);
    diagnostics.gpu = await finishGPU(page); scoped = false;
    check('No unexpected JavaScript, console, GPU validation, device loss or replacement errors', !errors.length && !consoleErrors.length && gpuOK(diagnostics.gpu), {errors, consoleErrors, gpu: diagnostics.gpu});
    check('No unexpected operation diagnostic remains', !(await page.locator('#frame-engine-canvas').getAttribute('data-operation-error')));
    result = {pass: true, browserVerified: true, gpuVerified: true};
  } catch (error) {
    if (currentCase) currentCase.error = error.message;
    try { diagnostics.failure = await page.evaluate(() => {const canvas=document.querySelector('#frame-engine-canvas');return {ready:canvas?.dataset.ready,operationError:canvas?.dataset.operationError,hashLoad:canvas?.dataset.hashLoad,scene:canvas?.dataset.scene,engineIdle:window.frameEngine?.idle,appInert:document.querySelector('#app')?.inert};}); } catch (captureError) { diagnostics.failureCaptureError = captureError.message; }
    result = {pass: false, browserVerified: false, gpuVerified: false, error: error.stack || String(error)};
  } finally {
    if (scoped) { try { diagnostics.gpu = await finishGPU(page); } catch (error) { diagnostics.gpuCaptureError = error.message; } }
    await context.close();
  }
  const sourcesAfter = await sourceHashes();
  Object.assign(result, {indexSHA256: sources['index.html'], sources, sourcesAfter, checks, cases, timings, diagnostics, errors, consoleErrors});
  if (!same(sources, sourcesAfter)) { result.pass = false; result.browserVerified = false; result.gpuVerified = false; result.error = (result.error || '') + '\nBest-effort HASH test sources changed during the run'; }
  return result;
}
  return {hashBestEffortBrowserChecks};
})();
export {hashBestEffortBrowserChecks};

// WASM PWA
export async function wasmPwaBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Browser WebGPU E2E regression & telemetry gate for Phase 2 unified C++23 WASM core in PWA.

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const headless = process.env.FRAME_HEADLESS !== '0';

const session = await launch({ headless });
const { page } = session;
const errors = [];
page.on('pageerror', (e) => errors.push(e.stack || e.message));

try {
    await ready(page);

    // 1. Verify WASM core compiled, instantiated, attached to FrameHash, and reported in diagnostics.frame
    const frameDiag = await page.evaluate(() => window.frameAI.call('diagnostics.frame', { frames: 1 }));
    const wasm = frameDiag.wasm;
    assert.ok(wasm, 'diagnostics.frame missing wasm telemetry');
    assert.equal(wasm.ready, true, 'FrameWasmCore not ready at startup: ' + JSON.stringify(wasm));
    assert.equal(wasm.abiVersion, 1);
    assert.equal(wasm.profile, 'speed-O3-simd128');
    assert.equal(wasm.error, null);
    assert.ok(wasm.memoryBytes >= 16 * 1024 * 1024, 'Unexpected WASM memory size');
    console.log('PASS Startup WASM ready:', { compileMs: wasm.compileMs, memoryMiB: +(wasm.memoryBytes / 1048576).toFixed(1) });

    // 2. Verify canonical tool registration stayed intact (telemetry exposed via diagnostics.frame.wasm)
    const toolNames = await page.evaluate(() => window.frameAI.listTools().map((t) => t.name));
    assert.ok(toolNames.length >= 120 && toolNames.includes('diagnostics.frame'), `Unexpected tool registration: ${toolNames.length}`);
    console.log('PASS Canonical frameAI tool count preserved:', toolNames.length);

    // 3. Open real HASH fixtures (car.hash + unique-patches.hash) and verify WASM HASH decoder ran
    const carB64 = (await fs.readFile(path.join(ROOT, 'models/car.hash'))).toString('base64');
    await page.evaluate(async (b64) => {
        await window.frameAI.call('scene.open', { name: 'car.hash', base64: b64 });
    }, carB64);
    const afterCar = await page.evaluate(() => window.frameWasm.diagnostics());
    assert.ok(afterCar.stats.hashBlocksDecoded > 0, 'Expected WASM HASH block decode on models/car.hash: ' + JSON.stringify(afterCar.stats));

    // Export HASH back via scene.export and verify WASM HASH encoder ran + round-trip opens cleanly
    const before=await page.evaluate(()=>window.frameWasm.diagnostics().stats);
    const exported = await page.evaluate(() => window.frameAI.call('scene.export', { includeData: true }));
    assert.ok(exported.base64 && exported.base64.length > 1000, 'scene.export returned empty HASH');
    const afterExport = await page.evaluate(() => window.frameWasm.diagnostics());
    assert.ok(afterExport.stats.hashOwnerBlocks>before.hashOwnerBlocks,'Expected shared K.all writer during export');
    assert.ok(afterExport.stats.hashFieldBatches>before.hashFieldBatches,'Expected portable field decisions during export');
    const batches=afterExport.stats.hashRecordBatches-before.hashRecordBatches;
    assert.ok(batches>0&&afterExport.stats.hashRecordsEncoded-before.hashRecordsEncoded>batches,
      'Expected a batch of actual WASM HASH records on car export: '+JSON.stringify(afterExport.stats));
    assert.ok(afterExport.stats.hashBlocksEncoded>before.hashBlocksEncoded,
      'Expected the WASM block encoder on the GPU readback path: '+JSON.stringify(afterExport.stats));
    await page.evaluate(async (b64) => {
        await window.frameAI.call('scene.open', { name: 'car-roundtrip.hash', base64: b64 });
    }, exported.base64);
    const carInspect = await page.evaluate(() => window.frameAI.call('scene.inspect'));
    assert.ok(carInspect.objects.length >= 1 && carInspect.materials.length >= 9, 'Car roundtrip lost scene structure');
    console.log('PASS HASH Open/Export/Reopen via WASM:', afterExport.stats);

    // 4. Open 2,304-cell SplinePatch fixture (exercises parallel HASH workers + WASM FastPatch wire pack!)
    const uniqueB64 = (await fs.readFile(path.join(ROOT, 'tests/scenes/unique-patches.hash'))).toString('base64');
    await page.evaluate(async (b64) => {
        await window.frameAI.call('scene.open', { name: 'unique-patches.hash', base64: b64 });
    }, uniqueB64);
    const uniqueInspect = await page.evaluate(() => window.frameAI.call('scene.inspect'));
    assert.ok(uniqueInspect.objects.length >= 1, 'unique-patches.hash failed to open');
    const afterUnique = await page.evaluate(() => window.frameWasm.diagnostics());
    assert.ok(afterUnique.stats.fastPatchPacks > 0, 'Expected WASM FastPatch wire pack on unique-patches.hash: ' + JSON.stringify(afterUnique.stats));
    console.log('PASS unique-patches.hash opened cleanly (fastPatchPacks=' + afterUnique.stats.fastPatchPacks + ')');

    // The editor sends its operands to the Boolean worker.
    const diff = await page.evaluate(async () => {
        const box = (ox) => ({
            positions: new Float32Array([
                ox,0,0, ox+1,0,0, ox+1,1,0, ox,1,0,
                ox,0,1, ox+1,0,1, ox+1,1,1, ox,1,1,
            ]),
            indices: new Uint32Array([
                0,2,1, 0,3,2, 4,5,6, 4,6,7, 0,1,5, 0,5,4,
                3,6,2, 3,7,6, 0,4,7, 0,7,3, 1,2,6, 1,6,5,
            ]),
        });
        const a = box(0), b = box(0.5);
        const result = await FrameGeometry.worker('boolean', {cmd:'run', op:1, partsA:[a], partsB:[b]},
            [a.positions.buffer,a.indices.buffer,b.positions.buffer,b.indices.buffer]);
        return {positions:Array.from(result.positions), indices:Array.from(result.indices), trusted:result.report.trusted};
    });
    assert.equal(diff.trusted, true);
    const diffVol = validatedBooleanVolume(diff);
    assert.ok(Math.abs(diffVol - 0.5) < 1e-3, 'Browser WASM Boolean volume wrong: ' + diffVol);
    console.log('PASS Browser WASM Boolean worker:', {diffVol, diffTris:diff.indices.length / 3});

    // 6. Verify BUG-P032 fix: case-insensitive SVG physical length units (25.4MM, 101.6Q, 96pX)
    const svgCases = ['25.4MM', '101.6Q', '101.6q', '96pX'];
    for (const wUnit of svgCases) {
        const svg = `<svg xmlns="http://www.w3.org/2000/svg" width="${wUnit}" height="12.7MM" viewBox="0 0 25.4 12.7"><path d="M 0 0 L 25.4 0 L 25.4 12.7 Z"/></svg>`;
        const b64 = Buffer.from(svg, 'utf8').toString('base64');
        const opened = await page.evaluate(async (data) => {
            await window.frameAI.call('scene.open', { name: 'gauge.svg', base64: data });
            return window.frameAI.call('scene.inspect');
        }, b64);
        assert.ok(opened.objects.some((o) => o.type === 'spline'), `SVG unit ${wUnit} failed to import`);
    }
    console.log('PASS SVG case-insensitive physical units (BUG-P032):', svgCases.join(', '));

    // 7. Exercise live WASM worker mesh parsers (OBJ + PLY) and mesh UV unwrap/inspect in Chrome
    const objB64 = (await fs.readFile(path.join(ROOT, 'tests/scenes/obj-import/box.obj'))).toString('base64');
    const plyB64 = (await fs.readFile(path.join(ROOT, 'tests/scenes/ply/tet.ply'))).toString('base64');
    const liveAccel = await page.evaluate(async ({ objData, plyData }) => {
        await window.frameAI.call('scene.open', { name: 'box.obj', base64: objData });
        const scObj = await window.frameAI.call('scene.inspect');
        const meshId = scObj.objects.find((o) => o.type === 'mesh')?.id;
        await window.frameAI.call('uv.unwrap', { id: meshId, method: 'atlas' });
        const uvInfo = await window.frameAI.call('uv.inspect', { id: meshId });
        await window.frameAI.call('scene.open', { name: 'tet.ply', base64: plyData });
        const scPly = await window.frameAI.call('scene.inspect');
        return { meshId, uvInfo, plyObjects: scPly.objects.length, stats: window.frameWasm.diagnostics().stats };
    }, { objData: objB64, plyData: plyB64 });
    assert.ok(liveAccel.uvInfo.uvArea > 0 && liveAccel.uvInfo.islandCount > 0, 'WASM UV unwrap/inspect failed');
    assert.ok(liveAccel.plyObjects >= 1, 'WASM PLY worker import failed');
    assert.ok(liveAccel.stats.meshParses >= 2, 'Expected meshParses >= 2: ' + JSON.stringify(liveAccel.stats));
    assert.ok(liveAccel.stats.uvOps >= 2, 'Expected uvOps >= 2: ' + JSON.stringify(liveAccel.stats));
    console.log('PASS Live browser WASM workers (OBJ/PLY parse + UV + FastPatch):', {
        fastPatchPacks: liveAccel.stats.fastPatchPacks,
        meshParses: liveAccel.stats.meshParses,
        uvOps: liveAccel.stats.uvOps,
    });

    assert.equal(errors.length, 0, 'Page errors: ' + errors.join('; '));
    console.log('ALL PHASE 2+3 BROWSER WASM TESTS PASSED.');
} finally {
    await session.close();
}
    return finalizeCapturedScript("wasmPwaBrowser", _logs, _exitCode);
  })();
}

export const hashBrowserStages = [
  {id: "hashPagedReadback", run: hashPagedReadbackChecks, isolated: true},
  {id: "hashNativeStateBrowser", run: hashNativeStateBrowserChecks, script: true},
  {id: "hashBestEffortBrowser", run: hashBestEffortBrowserChecks, isolated: true},
  {id: "wasmPwaBrowser", run: wasmPwaBrowserChecks, script: true, isolated: true},
];

export const hashBrowserChecks = (options = {}) => runBrowserSuite("hash-browser", hashBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("hash-browser", hashBrowserStages, {cli: true, reportFile: "hash-browser.json"}));
}
