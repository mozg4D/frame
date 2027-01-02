import {isMainModule, runCPUSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {H, codecSource, FrameValue} from "./hash-codec-fixture.mjs";
import {extractFunction, extractBetween, extractStatement, replaceCode} from "./source-extract.mjs";
import {execFileSync} from "node:child_process";
import {fileURLToPath} from "node:url";
import {join} from "node:path";
import {randomBytes, createHash, webcrypto} from "node:crypto";
import {authorRuntime,frameWasm} from "./scene-data-runtime.mjs";
import {freshBrowserCore} from "./wasm-browser-core.mjs";
import vm from "node:vm";
import {performance as _imp1_performance} from "node:perf_hooks";
import {readFileSync} from "node:fs";

// HASH native state
export async function hashNativeStateChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const value={name:'\ufeffРусский 😀\n\t',empty:'',surrogates:'\ud800x\udfff',nullable:null,missing:undefined,flags:[true,false],numbers:[0,-0,Math.PI,Number.MIN_VALUE,Number.MAX_SAFE_INTEGER,-Number.MAX_SAFE_INTEGER,Infinity,-Infinity,NaN],typed:new Float64Array([0,-0,1/3]),bytes:new Uint8Array([0,255,13]),nested:[{name:'\ufeffРусский 😀\n\t'}]};
assert.deepEqual(H.values.decode(H.values.encode(value)),value);
{
  const depth=16384;
  let nested=-0;
  for(let i=0;i<depth;i++)nested=i%2?{x:nested}:[nested];
  const bytes=FrameValue.encode(nested);
  let item=FrameValue.decode(bytes);
  for(let i=depth-1;i>=0;i--)item=i%2?item.x:item[0];
  assert.ok(Object.is(item,-0));
  assert.throws(()=>FrameValue.decode(bytes.subarray(0,-1)));
  const loop=[];loop.push(loop);
  assert.throws(()=>FrameValue.encode(loop),/cyclic/);
}
const snapshot=H.snapshot(value);assert.deepEqual(H.openSnapshot(snapshot),value);assert.equal(snapshot.byteLength,26+H.values.encode(value).byteLength);
const ui={nodes:[{id:'n1',type:'render'}],nativeFrames:[{hash:'a'.repeat(32),matrix:[1,0,0]}],nativePivot:[0,0,0]},uiBytes=H.snapshot(ui),navigated=H.snapshot({...ui,nativeFrames:[{hash:'a'.repeat(32),matrix:[2,0,0]}]});
assert.deepEqual(H.openSnapshot(uiBytes),ui);assert(H.sameSnapshotContent(uiBytes,navigated),'Navigation records cannot create authoring Undo entries');assert(!H.sameSnapshotContent(uiBytes,H.snapshot({...ui,nodes:[]})));
assert.equal((await H.index(new Blob([uiBytes]))).size,3,'Frames and pivots use separate native HASH records');
assert(H.references(snapshot).has(value.name));assert(!H.references(snapshot).has('Русский'));
const stored=H.values.storage(value);assert(stored.startsWith('hash:'));assert.deepEqual(H.values.fromStorage(stored),value);
const original=new Uint8Array(snapshot);value.typed[0]=99;assert.equal(H.openSnapshot(original).typed[0],0,'Snapshot must own its immutable bytes');
const unsafe=Object.defineProperty({},'__proto__',{value:{polluted:true},enumerable:true});const safe=H.values.decode(H.values.encode(unsafe));assert.equal(Object.getPrototypeOf(safe),Object.prototype);assert.equal(safe.__proto__.polluted,true);assert.equal({}.polluted,undefined);
for(const bad of [new Uint8Array(),new Uint8Array([7,10,65]),new Uint8Array([8,0]),new Uint8Array([9,255,255,255,255,127]),new Uint8Array([0,0]),new Uint8Array([4,128,0])])assert.throws(()=>H.values.decode(bad));
assert.throws(()=>H.openSnapshot(snapshot.subarray(0,-1)));const cycle={};cycle.self=cycle;assert.throws(()=>H.snapshot(cycle),/cyclic/);
const id=H.K.parameters,record=await H.pack({id,type:H.T.value,value}),file=record.blob,input=H.reader(file),index=await input.index();assert.equal(index.get(id).type,H.T.value);assert.deepEqual(await input.read(index.get(id)),value);
const repeated={nodes:Array.from({length:1000},(_,i)=>({name:'Object',visible:true,enabled:true,params:{size:i,segments:16}}))};
assert(H.snapshot(repeated).byteLength<JSON.stringify(repeated).length,'Repeated authoring keys must be interned');
for(const symbol of ['snapshot','checkpoint','restore','frameApplyUiLease','transferHistory']){const fn=extractFunction(html,symbol);assert(!/JSON\./.test(fn),symbol+' cannot use JSON');}
console.log({pass:true,checks:14,historyBytes:snapshot.byteLength,nativeType:H.T.value});
    return finalizeCapturedScript("hashNativeState", _logs);
  })();
}

// HASH bulk reader
export async function hashBulkReaderChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const html=await readFile(process.argv.slice(2).find(a=>!a.startsWith('--'))||new URL('../index.html',import.meta.url),'utf8'),H=Function(extractBetween(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+'\nreturn createFrameHashCodec();')();
const id=i=>i.toString(16).padStart(32,'0'),rows=[];
for(let i=1;i<=12000;i++)rows.push({id:id(i),type:H.T.uint32,value:new Uint32Array([i,0xffffffff-i])});
rows.push({id:id(12001),type:H.T.float64,value:new Float64Array([0,-0,Math.PI,Number.MIN_VALUE])},{id:id(12002),type:H.T.text,value:'UTF-8: Ω русский 😀 '.repeat(100)},{id:id(12003),type:H.T.float32,value:new Float32Array([0,-0,1/3,-1e20])});
const file=new Blob((await Promise.all(rows.map(r=>H.pack(r)))).map(r=>r.blob));let slices=0,reads=0;
const counters=frameWasm.diagnostics().stats;
const observed={size:file.size,arrayBuffer:()=>{reads++;return file.arrayBuffer();},slice:(...a)=>{slices++;return file.slice(...a);}},input=H.reader(observed),map=await input.index();assert.equal(map.size,rows.length);
for(const row of rows){const value=await input.read(map.get(row.id));assert.deepEqual(value,row.value);if(ArrayBuffer.isView(value))assert.equal(value.buffer.byteLength,value.byteLength,'Metadata must not retain the whole packed file');}
assert.equal(reads,1);assert.equal(slices,0);
const indexed=frameWasm.diagnostics().stats;
assert.equal(indexed.hashHeadersRead-counters.hashHeadersRead,rows.length);
assert.ok(indexed.hashHeaderBatches-counters.hashHeaderBatches<rows.length/100,'Read headers by page');
// Large inputs retain bounded pages. Concurrent misses must return their own bytes.
function raw(id,type,payload){const h=new Uint8Array(26),v=new DataView(h.buffer);v.setUint16(0,type,true);h.set(Buffer.from(id,'hex'),2);v.setBigUint64(18,BigInt(payload.length),true);return [h,payload];}
const huge=new Uint8Array(18*1024*1024+13);huge.fill(173);const tail=new Uint8Array([2,7,19,251]),large=new Blob([...raw(id(1),H.T.bytes,huge),...raw(id(2),H.T.bytes,tail)]);let largest=0;
const big=H.reader({size:large.size,slice:(a,b)=>{largest=Math.max(largest,b-a);return large.slice(a,b);}}),bigMap=await big.index();assert.equal(bigMap.size,2);assert.ok(largest<=1024*1024,'Indexing may not read the huge payload');
const [last,first]=await Promise.all([big.read(bigMap.get(id(2))),big.range(100,32)]);assert.deepEqual(last,tail);assert.deepEqual(first,new Uint8Array(32).fill(173));assert.equal(last.buffer.byteLength,tail.length);
const page=1024*1024;let requests=0,failNext=true;
const grouped=H.reader({size:large.size,slice(a,b){requests++;return {async arrayBuffer(){if(failNext){failNext=false;throw Error('read interrupted');}return large.slice(a,b).arrayBuffer();}};}});
await assert.rejects(grouped.range(321,8),/read interrupted/);
const together=await Promise.all(Array.from({length:16},(_,i)=>grouped.range(300+i,8)));
assert(together.every(b=>b.length===8&&b.every(v=>v===173)));assert.equal(requests,2);
for(const offset of [page,2*page,3*page,0,4*page,0])await grouped.range(offset+300,4);
assert.equal(requests,6,'a recently used metadata page survives eviction');
await grouped.range(page+300,4);assert.equal(requests,7,'least recently used page was released');
assert.deepEqual(await grouped.range(page-3,9),new Uint8Array(9).fill(173));
const makeDecoder=Function('Uint8Array','atob','fail',extractFunction(html,'sceneBase64Bytes')+'\nreturn sceneBase64Bytes;');
class WithoutNativeBase64 extends Uint8Array {static fromBase64=undefined;}
const binary=Uint8Array.from({length:65537},(_,i)=>i%256),encoded=Buffer.from(binary).toString('base64');
for(const bytes of [Uint8Array,WithoutNativeBase64]){
 const decode=makeDecoder(bytes,atob,(code,message)=>{throw Object.assign(Error(message),{code});});
 assert.deepEqual(Buffer.from(decode(encoded)),Buffer.from(binary));assert.throws(()=>decode('@%'),{code:'INVALID_ARGUMENT'});
}
await assert.rejects(()=>H.index(new Blob([new Uint8Array(25)])),/Truncated/);
const good=raw(id(2),H.T.bytes,tail);await assert.rejects(()=>H.index(new Blob([...good,...good])),/Duplicate/);
const h=new Uint8Array(26),view=new DataView(h.buffer);view.setUint16(0,H.T.bytes,true);view.setBigUint64(18,1000n,true);await assert.rejects(()=>H.index(new Blob([h])),/size/);
console.log(JSON.stringify({pass:true,metadataRecords:rows.length,inputBytes:file.size,wholeFileReads:reads,sliceReads:slices,maxLargeIndexRead:largest,checks:['native typed/compressed/predicted records preserve bits','one input read for small scenes','metadata owns only its decoded bytes','bounded large-file indexing','concurrent block reads','truncation/duplicate/length rejection']}));
    return finalizeCapturedScript("hashBulkReader", _logs, _exitCode);
  })();
}

// HASH binary contract
export async function hashBinaryContractChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const root=fileURLToPath(new URL('../',import.meta.url)),paths=execFileSync('git',['ls-files','-z','--','*.hash'],{cwd:root,encoding:'utf8'}).split('\0').filter(Boolean);
let metadataRecords=0;
for(const path of paths){const input=H.reader(new Blob([await readFile(join(root,path))])),index=await input.index(),owners=index.get(H.K.all)?await input.read(index.get(H.K.all)):[],addresses=[H.K.parameters,...owners.map(h=>H.address(h,'parameters'))];
 for(const address of addresses){const record=index.get(address);if(!record)continue;assert.equal(record.type,H.T.value,path+': authoring must be native binary data');const value=await input.read(record);assert(value&&typeof value==='object'&&!Array.isArray(value),path+': authoring must decode as a binary structure');metadataRecords++;}}
const html=await readFile(join(root,'index.html'),'utf8'),reader=extractFunction(html,'nativeDecodePlan');
assert(!/JSON\.(?:parse|stringify)/.test(reader),'HASH admission cannot contain a JSON codec');assert(!html.includes('binaryValues'),'No legacy plugin JSON migration is retained');
console.log({pass:true,files:paths.length,binaryMetadataRecords:metadataRecords});
    return finalizeCapturedScript("hashBinaryContract", _logs);
  })();
}

// HASH save streaming
const {hashSaveStreamingChecks} = (() => {
  const createFrameHashWriteBatch=Function(codecSource+'return createFrameHashWriteBatch;')();

async function hashSaveStreamingChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),source=extractFunction(html,'saveHash');
 const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
 const core=await loadActualBrowserFrameWasmCore(),pack=extractFunction(html,'packNativeRecords');
 const H=Function(codecSource+';return createFrameHashCodec();')();
 H.attachWasm(core);
 const id=i=>i.toString(16).padStart(32,'0'),rows=Array.from({length:4000},(_,i)=>({id:id(i+1),type:H.T.text,value:'Object '+i})),large={id:id(4001),type:H.T.bytes,value:randomBytes(5*1024*1024+7)},position={id:id(4002),type:H.T.float32,value:{gpu:true,field:'positions',mesh:{hashId:'mesh'},resource:'current',count:3}},base=new Float32Array([1,2,3]);rows.splice(2000,0,large,position);
 const checks=[],check=(name,pass)=>{assert(pass,name);checks.push({name,pass:true});};
 function harness(){
  let clock=0,yields=0,locks=0,unlocks=0,readbacks=0;
  const scene={records:new Map(rows.map(r=>[r.id,r])),meshes:[]},context={scene,renderer:{},nodes:[],FrameHash:H,createFrameHashWriteBatch,FramePlugins:{flush:async()=>{}},FrameMorph:{flush:async()=>{}},window:{FrameSpline:{flush:async()=>{}}},animationSerial:Promise.resolve(),appearanceQueue:Promise.resolve(),selectionQueue:Promise.resolve(),editSerial:Promise.resolve(),lazyTask:null,fastPatchFullLodLocks:0,ensureFastPatchFullLOD:async()=>{},frameSyncEngineVisibility(){},frameSyncMaterials(){},checkSession(){},ensureImportedUV(){},nativeCamera:()=>new Float64Array([1,2,3]),nativePut:(map,key,unused,type,value)=>map.set(key,{id:key,type,value}),nativeRecord:(id,type,value)=>({id,type,value}),displayUnitIndex:2,rescaleUnitIndex:2,morphStates:new Map([['mesh',{base:'rest'}]]),nativeReadGPU:async(gpu,resource,count)=>{assert.equal(resource,'rest');assert.equal(count,3);readbacks++;return new Uint8Array(base.slice().buffer);},performance:{now:()=>clock+=.25},setTimeout:fn=>{yields++;queueMicrotask(fn);},nativeIOStart:()=>{locks++;return ()=>{};},nativeIOEnd:()=>unlocks++,canvas:{dataset:{}}};
  context.FrameWasmCore=core;
  context.frameDefaultMaterials=[{uid:id(5010)}];
  context.nativeValue=(uid,key)=>scene.records.get(H.address(uid,key))?.value;
  context.frameMaterialUses=()=>new Map();
  context.FrameMorph.sceneChannels=()=>new Map();
  const save=Function('context','with(context){'+extractFunction(html,'ensureFullPatchSources')+';'+pack+';return '+source+';}')(context);
  return {context,save,stats:()=>({yields,locks,unlocks,readbacks})};
 }
 const ids=[id(4),id(2),id(1),id(3),id(5)];
 // The real visibility sync installs both mandatory records. Deliberately
 // place them out of order in this isolated writer test.
 const version={id:H.K.version,type:H.T.uint32,value:Uint32Array.of(1)};
 rows.unshift({id:H.K.all,type:H.T.ids,value:ids},version);
 const counters=core.diagnostics().stats,start=counters.hashOwnerBlocks;
 const plain=harness(),blob=await plain.save(),bytes=Buffer.from(await blob.arrayBuffer()),digest=b=>createHash('sha256').update(b).digest('hex'),input=H.reader(blob),index=await input.index();
 assert.deepEqual(await input.read(index.get(H.K.all)),ids);
 check('Save emits the ordered header before user metadata even when version was installed later',
   [...index.keys()].slice(0,3).every((key,i)=>key===[H.K.version,H.K.all,H.K.camera][i]));
 check('Every metadata record, camera and large payload survives native Blob save',index.size===rows.length+1&&digest(await input.read(index.get(large.id)))===digest(large.value));
 assert.deepEqual(await input.read(index.get(position.id)),base);
 check('GPU records serialize rest geometry exactly once',plain.stats().readbacks===1);
 const streamed=harness(),chunks=[];let closes=0,aborts=0;
 await streamed.save({write:async part=>chunks.push(part),close:async()=>closes++,abort:async()=>aborts++});
 check('Streaming preserves exact native record order and bytes',digest(Buffer.from(await new Blob(chunks).arrayBuffer()))===digest(bytes));
 check('Blob and stream both pass K.all through the shared writer',core.diagnostics().stats.hashOwnerBlocks===start+2);
 const after=core.diagnostics().stats;
 check('Each save splits 4000 labels, version, owners and camera only at large and GPU payloads',
   after.hashRecordsEncoded-counters.hashRecordsEncoded===8006&&after.hashRecordBatches-counters.hashRecordBatches===4);
 for(const badType of [false,true]){
   const invalid=harness(),map=invalid.context.scene.records;
   if(badType)map.set(H.K.version,{...version,type:H.T.bytes});
   else map.delete(H.K.all);
   let writes=0,aborts=0;
   await assert.rejects(()=>invalid.save({write:async()=>writes++,abort:async()=>aborts++}),
     badType?/Invalid HASH header field/:/Missing HASH header field/);
   check((badType?'Mistyped version':'Missing owner list')+' aborts before stream output or GPU reads',
     !writes&&aborts===1&&invalid.stats().unlocks===1&&!invalid.stats().readbacks);
 }
 const shelf=harness(),entries=shelf.context.scene.records,first=id(5010),other=id(5011);
 entries.clear();
 for(const r of [version,{id:H.K.all,type:H.T.ids,value:[]},{id:H.K.materials,type:H.T.ids,value:[first,other]}])entries.set(r.id,r);
 for(const uid of [first,other]){
   const put=(key,type,value)=>{const k=H.address(uid,key);entries.set(k,{id:k,type,value});};
   put('name',H.T.text,'Default');
   put('parameters',H.T.float64,Float64Array.of(0,0,50,0,50,0,0,0,4,0,0,0,0,50,100,0,1,1.5,0,1));
 }
 for(const keep of [false,true]){
   shelf.context.frameMaterialUses=()=>new Map(keep?[[first,1]]:[]);
   const saved=H.reader(await shelf.save()),catalog=await saved.index();
   assert.deepEqual(await saved.read(catalog.get(H.K.materials)),keep?[first,other]:[other]);
   for(const key of ['name','parameters']){
     assert.equal(catalog.has(H.address(first,key)),keep);
     assert(catalog.has(H.address(other,key)));
   }
   assert.deepEqual(entries.get(H.K.materials).value,[first,other]);
   check(keep?'Retain a referenced generated material':'Omit only the unused generated UID and keep an identical authored row',true);
 }
 {
  const linked=harness(),ctx=linked.context,records=ctx.scene.records,{K,T}=H;
  const [root,child,visible,grand,light,tag]=[30,31,32,33,34,35].map(id);
  const [shared,hidden,animated,texture,removed,env]=[40,41,42,43,44,45].map(id);
  const plugin='ab'.repeat(16),all=[root,child,visible,grand,light],kept=[];
  const entry=(hash,more={})=>({id:hash,nativeHash:hash,type:'instance',tags:[],...more});
  ctx.nodes=[
    entry(root,{fileMount:'library'}),
    entry(child,{fileSource:'file-A',tags:[{uid:tag}]}),
    entry(visible,{type:'cube',tags:[{kind:'material',material:0}]}),
    entry(grand,{fileSource:'file-B',type:'mesh',pluginRecords:{[plugin]:true}}),
    entry(light,{type:'render',params:{'environment image':env}})
  ];
  ctx.materials=[{uid:shared}];
  ctx.ownedMaterials=new Set([shared,hidden,animated]);
  ctx.ownedAssets=new Set([texture,removed,env]);
  ctx.FrameMorph.sceneChannels=()=>new Map([['mat:'+animated,new Map()]]);
  ctx.FrameSpline={encodeShape:s=>core.encodeSplineShape(s),decodeShape:b=>core.decodeSplineShape(b)};
  ctx.frameCurves={};ctx.framePolygonCreaseType=()=>false;ctx.FramePlugins.owner=()=>null;
  ctx.window.frameFiles=Function('ctx','globalThis','with(ctx){'+extractFunction(html,'frameAuthoring')+
    ';return {serialization:'+extractFunction(html,'serialization')+'};}')(ctx,{frameWasm:core});
  records.clear();
  const put=(id,type,value,retain=true)=>{records.set(id,{id,type,value});if(retain)kept.push(id);};
  put(K.all,T.ids,all);
  put(K.version,version.type,version.value);
  put(K.materials,T.ids,[animated,hidden,shared]);
  put(K.assets,T.ids,[env,removed,texture]);
  const file='lib/деталь.hash',next='../CAD/test.hash',shape=H.address(root,'spline'),params=H.address(root,'parameters');
  put(shape,T.bytes,core.encodeSplineShape({type:'instance',params:{file}}));
  put(params,T.value,{fileMount:'library'});
  put(H.address(shared,'maps'),T.ids,[K.zero,texture]);
  put(H.address(visible,'name'),T.text,'Preserved');
  for(const [owner,fields] of [[child,['type','spline','tags']],[grand,['positions','indices',plugin]],
      [hidden,['name','maps','parameters']],[removed,['image','path']],[tag,['faces','uv','material']]])
    for(const field of fields)put(H.address(owner,field),T.bytes,Uint8Array.of(42),false);
  const initial=ctx.window.frameFiles.serialization(records);
  assert.deepEqual(initial.map(row=>row.id),kept);
  const plain=await linked.save(),output=[],copy=[];
  await linked.save({write:async part=>output.push(part),close:async()=>{}});
  await linked.save({write:async part=>copy.push(part),close:async()=>{},projectPaths:[{target:()=>ctx.nodes[0],file:next}]});
  assert.deepEqual(new Uint8Array(await new Blob(output).arrayBuffer()),new Uint8Array(await plain.arrayBuffer()));
  for(const [blob,path] of [[plain,file],[new Blob(copy),next]]){
    const read=H.reader(blob),idx=await read.index();
    assert.deepEqual([...idx.keys()],[K.version,K.all,K.camera,...kept.slice(2).filter(k=>k!==params||path===file)]);
    assert.deepEqual(await read.read(idx.get(K.all)),[root,visible,light]);
    assert.deepEqual(await read.read(idx.get(K.materials)),[animated,shared]);
    assert.deepEqual(await read.read(idx.get(K.assets)),[env,texture]);
    assert.equal(core.decodeSplineShape(await read.read(idx.get(shape))).params.file,path);
  }
  assert.deepEqual(records.get(K.all).value,all);
  assert.equal(records.get(params).value.fileMount,'library');
  assert.equal(core.decodeSplineShape(records.get(shape).value.slice()).params.file,file);
  check('Nested File saves preserve authored order, shared assets and staged Save As paths without mutating the document',true);
 }
 const fileIndex=Function('FrameHash',extractFunction(html,'createFrameFileIndex')+';return createFrameFileIndex;')(H);
 const indexed=harness(),written=fileIndex(),chunksWithIndex=[],owner=id(51),long='\uFEFF'+'Ω'.repeat(240);
 const fields=[
   version,
   {id:H.K.all,type:H.T.ids,value:[owner]},
   {id:H.address(owner,'name'),type:H.T.text,value:long},
   {id:H.address(owner,'matrix'),type:H.T.float64,value:new Float64Array([1,0,0,0,1,0,0,0,1,42.25,0,0])},
   ...[127,128,65535,65536].map((n,i)=>({id:id(130+i),type:H.T.bytes,value:randomBytes(n)}))
 ];
 indexed.context.scene.records=new Map(fields.map(r=>[r.id,r]));
 let visited=0;
 await indexed.save({indexRecord:async(record,packed,value)=>{
   visited++;await Promise.resolve();
   assert.equal(packed.blob.size,packed.storedBytes+26);
   await written.record(record,packed,value);
 },write:async part=>chunksWithIndex.push(part),close:async()=>{}});
 const received=await fileIndex().read(new Blob(chunksWithIndex)),snapshot=await written.written();
 check('The asynchronous save index covers every header and agrees with a fresh read at both size thresholds',
   visited===fields.length+1&&received.version===snapshot.version&&received.names.get(owner)===long&&received.positions.get(owner)[0]===42.25);
 assert.deepEqual(received,snapshot);
 check('Small metadata records share bounded writes around an oversized record',chunks.length===3&&chunks[0].size<=4*1024*1024&&chunks[1].size>4*1024*1024&&chunks[2].size<=4*1024*1024);
 check('Save yields by elapsed work instead of pausing for every record',streamed.stats().yields>0&&streamed.stats().yields<rows.length/10);
 check('Successful output closes once and releases native IO',closes===1&&aborts===0&&streamed.stats().locks===1&&streamed.stats().unlocks===1);
 const bounded=harness(),payload=randomBytes(60000),medium=Array.from({length:150},(_,i)=>({id:id(i+1),type:H.T.bytes,value:payload})),boundedChunks=[];
 medium.unshift(version,{id:H.K.all,type:H.T.ids,value:[]});
 bounded.context.scene.records=new Map(medium.map(r=>[r.id,r]));
 await bounded.save({write:async part=>boundedChunks.push(part),close:async()=>{},abort:async()=>{}});
 const boundedBlob=new Blob(boundedChunks),boundedReader=H.reader(boundedBlob),boundedIndex=await boundedReader.index();
 check('Accumulated small records flush before exceeding the 4 MiB batch cap',boundedChunks.length===3&&boundedChunks.every(b=>b.size<=4*1024*1024)&&boundedIndex.size===medium.length+1);
 assert.deepEqual(await boundedReader.read(boundedIndex.get(medium.at(-1).id)),new Uint8Array(payload));
 const failed=harness();let writes=0,failedClose=0,failedAbort=0;
 await assert.rejects(()=>failed.save({write:async()=>{if(++writes===2)throw Error('disk failure');},close:async()=>failedClose++,abort:async()=>{failedAbort++;throw Error('secondary abort failure');}}),/disk failure/);
 check('A failed write preserves its error, aborts and releases native IO',writes===2&&failedClose===0&&failedAbort===1&&failed.stats().unlocks===1);
 const changed=harness();let changedClose=0,changedAbort=0;
 await assert.rejects(()=>changed.save({write:async()=>{changed.context.scene={};},close:async()=>changedClose++,abort:async()=>changedAbort++}),/Scene changed/);
 check('Document replacement during streaming aborts before the next record',changedClose===0&&changedAbort===1&&changed.stats().unlocks===1);
 return {pass:true,checks,records:index.size,bytes:bytes.length,writes:chunks.map(b=>b.size),yields:streamed.stats().yields};
}
  return {hashSaveStreamingChecks};
})();
export {hashSaveStreamingChecks};

// HASH parent membership
const {hashParentMembershipChecks} = await (async () => {
  // Actual native preflight with explicit inert adapters; no GPU or alternate scene model.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
function section(start,end='\n'){return end==='\n'?extractStatement(html,start):extractBetween(html,start,end);}
const H=new Function('crypto',extractFunction(html,'createFrameHashCodec')+';return createFrameHashCodec();')(webcrypto);
const source=section('function nativePlanningYield(){','async function nativeDecodeMesh(file,o){');
const id=n=>n.toString(16).padStart(32,'0'),row=(id,type,value)=>({id,type,value});
const hash=async(ids,parents=new Map(),reverse=false)=>{const rows=[row(H.K.version,H.T.uint32,new Uint32Array([1])),row(H.K.all,H.T.ids,ids)];for(const uid of new Set(ids)){rows.push(row(H.address(uid,'type'),H.T.bytes,new Uint8Array([0])));if(parents.has(uid))rows.push(row(H.address(uid,'parent'),H.T.ids,parents.get(uid)));}if(reverse)rows.reverse();return new Blob((await Promise.all(rows.map(r=>H.pack(r)))).map(r=>r.blob));};
function preflight(codec=H){
 const code=section('const frameMapFields=')+section('    async function decodeAppearancePlan(','    function appearanceUVTag(')+source;
 return new Function('FrameHash','frameValidateAuthoring','nativeRecord','FrameSpline','FramePlugins','FrameAuthorData','validNativeCamera',code+';return nativeDecodePlan;')(
  codec,v=>{assert.equal(v,undefined);return null;},row,{decodeShape:()=>{throw Error('Unexpected spline fixture');}},
  {owner:()=>null,prepareAuthoring:async()=>{}},{preflightDocument(){}},()=>true);
}
async function hashParentMembershipChecks(){
 const checks=[],timings=[];async function check(name,fn){await fn();checks.push({name,pass:true});}
 const A=id(1),B=id(2),C=id(3),unknown=id(99),decode=preflight();
 await check('Parents may follow their children and wire-record order does not change object order',async()=>{
  const ids=[C,A,B],parents=new Map([[C,[B]],[A,[B]]]);for(const reverse of [false,true]){const p=await decode(await hash(ids,parents,reverse));assert.deepEqual(p.objects.map(o=>o.hash),ids);assert.deepEqual(p.objects.map(o=>o.parent),[B,B,null]);assert.deepEqual(p.records.get(H.K.all).value,ids);}
 });
 await check('Empty roots and independent root objects remain valid',async()=>{assert.equal((await decode(await hash([]))).objects.length,0);assert((await decode(await hash([A,B,C]))).objects.every(o=>o.parent===null));});
 await check('Duplicate owner identities still reject before object reconstruction',async()=>{await assert.rejects(()=>hash([A,A]).then(decode),/Invalid HASH objects/);});
 await check('Missing parents and zero/multiple parent references still reject',async()=>{for(const parent of [[unknown],[],[B,C]])await assert.rejects(()=>hash([A,B,C],new Map([[A,parent]])).then(decode),/Invalid HASH object metadata/);});
 await check('A matching addressed record does not make a non-owner ID a valid parent',async()=>{const file=await hash([A],new Map([[A,[unknown]]])),extra=(await H.pack(row(unknown,H.T.bytes,new Uint8Array([1])))).blob;await assert.rejects(()=>decode(new Blob([file,extra])),/Invalid HASH object metadata/);});
 await check('Self-reference and cycles still reject with the native hierarchy guard',async()=>{for(const parents of [new Map([[A,[A]]]),new Map([[A,[B]],[B,[A]]]),new Map([[A,[B]],[B,[C]],[C,[A]]])])await assert.rejects(()=>hash([A,B,C],parents).then(decode),/Invalid HASH hierarchy/);});
 await check('An oversized owner payload without indexed object evidence is rejected by the actual reader',async()=>{
  const owners=Array.from({length:400},(_,i)=>id(i+1)),pieces=[row(H.K.version,H.T.uint32,new Uint32Array([1])),row(H.K.all,H.T.ids,owners)];
  const blob=new Blob((await Promise.all(pieces.map(r=>H.pack(r)))).map(r=>r.blob));
  await assert.rejects(()=>decode(blob),/HASH.*(?:limit|large)|exceeds/i);
 });
 await check('The shared plan validates 100000 parent links without reordering the input',async()=>{
  const count=100001,root=id(count),objects=Object.freeze(Array.from({length:count},(_,i)=>
   i===count-1?{id:root,rawType:0,bits:1}:{id:id(i+1),parent:root,rawType:0,bits:3}));
  const start=performance.now(),plan=frameWasm.hashValidatePlan({objects}),ms=performance.now()-start,budgetMs=1000;
  assert.equal(plan.status,0);assert.equal(plan.resolvedTypes.length,count);
  assert.equal(objects[0].id,A);assert.equal(objects.at(-1).id,root);
  assert(ms<budgetMs);timings.push({operation:'100001-owner membership build and 100000 parent validations',ms,budgetMs});
 });
 await check('Full HASH import preserves paths, alpha and ordered tags and rejects invalid masks, indices and UVs',async()=>{
  const {K,T,address}=H,texture=id(4),base=id(5),skip=id(6),uv=id(7),mask=id(8);
  const source='maps/'+'長'.repeat(18000)+'/glass #1.png';
  const params=new Float64Array([120,90,35,200,40,10,7,15,4,3,2,1,3,55,90,-0,-1,2,1.5,2]);
  const doc=async({path=source,bits=1,corners=[0,1,2],coords=[0,0,1,0,0,1],ref=C,position=1}={})=>{
   const rows=[row(K.version,T.uint32,new Uint32Array([1])),row(K.all,T.ids,[A,B]),
    row(address(A,'positions'),T.float32,new Float32Array([0,0,0,position,0,0,0,1,0])),
    row(address(A,'indices'),T.uint32,new Uint32Array(corners)),row(address(A,'parent'),T.ids,[B]),
    row(address(B,'type'),T.bytes,new Uint8Array([0])),row(K.materials,T.ids,[C]),row(K.assets,T.ids,[texture]),
    row(address(C,'parameters'),T.float64,params),row(address(C,'maps'),T.ids,[texture,texture]),
    row(address(texture,'path'),T.text,path),row(address(A,'tags'),T.ids,[base,skip,uv,mask]),
    row(address(base,'material'),T.ids,[C]),row(address(uv,'uv'),T.float32,new Float32Array(coords)),
    row(address(mask,'material'),T.ids,[ref]),row(address(mask,'faces'),T.bytes,new Uint8Array([bits]))];
   const file=new Blob((await Promise.all(rows.map(r=>H.pack(r)))).map(r=>r.blob));
   const plan=await decode(file);
   const mesh=await new Function('FrameHash','frameDefaultCreaseAngle',section('    async function nativeDecodeMesh(file,o){','    function captureMergeAppearance(')+';return nativeDecodeMesh;')(H,44)(file,plan.objects[0]);
   return {plan,mesh};
  };
  const {plan,mesh}=await doc(),value=(id,f)=>plan.records.get(address(id,f)).value;
  assert.equal(value(texture,'path'),source);assert.equal(plan.objects[0].parent,B);
  assert.deepEqual(value(A,'tags'),[base,uv,mask]);assert.deepEqual(value(C,'parameters'),params);
  assert.deepEqual(value(C,'maps'),[texture,texture]);assert(plan.appearance.ids.has(address(uv,'uv')));
  assert.deepEqual([...mesh.uv],[0,0,1,0,0,1]);assert.equal(plan.appearance.faces[0].bytes[0],1);
  assert.equal(plan.objects[0].maskTriangles,1);assert.equal(mesh.triangleCount,1);
  for(const path of ['',source+'\0','bLOB:x','DATA:x','JavaScript:x'])await assert.rejects(()=>doc({path}),/texture source/);
  await assert.rejects(()=>doc({ref:B}),/material tag/);
  await assert.rejects(()=>doc({bits:2}),/polygon selection/);
  await assert.rejects(()=>doc({corners:[0,1,3]}),/geometry/);
  await assert.rejects(()=>doc({coords:[0,0]}),/UV coordinates/);
  await assert.rejects(()=>doc({coords:[0,0,1,0,0,NaN]}),/UV coordinates/);
  await assert.rejects(()=>doc({position:Infinity}),/geometry/);
 });
 await check('Full native HASH preflight of 2000 owners keeps owner-list access linear',async()=>{
  const count=2000,ids=Array.from({length:count},(_,i)=>id(i+1)),parents=new Map(ids.slice(0,-1).map(uid=>[uid,[ids.at(-1)]])),file=await hash(ids,parents,true);let indexReads=0;
  const codec={...H,reader:file=>{const input=H.reader(file);return {...input,ownerIds:async map=>{const value=await input.ownerIds(map);return new Proxy(value,{get(target,key,receiver){if(typeof key==='string'&&/^\d+$/.test(key))indexReads++;return Reflect.get(target,key,receiver);}});}};}};
  const start=performance.now(),p=await preflight(codec)(file),ms=performance.now()-start,budgetMs=2000;assert.equal(p.objects.length,count);assert.equal(p.objects[0].parent,ids.at(-1));assert.equal(p.objects.at(-1).parent,null);assert(indexReads>=count,'The actual shared reader must be instrumented');assert(indexReads<=count*6,'Owner list must not be scanned once per child');assert(ms<budgetMs);timings.push({operation:'2000-owner full binary HASH preflight',ms,budgetMs,ownerArrayIndexReads:indexReads,maxOwnerArrayIndexReads:count*6,hashBytes:file.size});
 });
 return {pass:true,checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),scope:'CPU native metadata/parent validation only. No GPU, complete standard/stress, opaque-record or canonical-store qualification.'};
}
  return {hashParentMembershipChecks};
})();
export {hashParentMembershipChecks};

// HASH best effort
export async function hashBestEffortChecks(){
 const {FrameAuthorData}=authorRuntime();const runtimeFunction=(...args)=>new Function('FrameAuthorData',...args).bind(null,FrameAuthorData);
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];
 const section=(a,b)=>extractBetween(html,a,b),line=a=>extractStatement(html,a),check=(name,fn)=>{fn();checks.push(name);};
 const A='a'.repeat(32),B='b'.repeat(32),C='c'.repeat(32),D='d'.repeat(32),F='f'.repeat(32),E='e'.repeat(32),H='1'.repeat(32),known={manifest:{id:'known',objects:[{type:'known_type',fields:{Owner:'',Text:'',Count:1},textFields:['Text']}]}};
 const types=new Map([['known_type',known]]),tagDefinitions={known_tag:{plugin:'known',fields:{Count:1}}},definitions={known_type:['Known','',known.manifest.objects[0].fields],extrude:['Extrude','',{}]};
 const FramePlugins=runtimeFunction('types','tagDefinitions',[line('  function owner(n)'),line('  function referenceField('),line('  function remapAuthoring(')].join('\n')+';return {owner,referenceField,remapAuthoring,prepareAuthoring:async()=>{}};')(types,tagDefinitions);
 const FramePluginTags={params:(s,p)=>{for(const [k,v]of Object.entries(p))if(!Object.hasOwn(s.fields,k)||typeof v!==typeof s.fields[k])throw Error('Invalid plugin tag parameter');return {...s.fields,...p};}},FramePluginRecords={restore:structuredClone,native:structuredClone};
 const validate=runtimeFunction('FramePlugins','definitions','tagDefinitions','FramePluginTags',line('const stockCarAsset=')+';'+line('function frameValidateAuthoring(')+';return frameValidateAuthoring;')(FramePlugins,definitions,tagDefinitions,FramePluginTags);
 const channels=new Map(),restore=runtimeFunction('FramePlugins','definitions','tagDefinitions','FramePluginTags','FramePluginRecords','defaults','frameRestoreChannels','frameCreaseAngleKey','frameDefaultCreaseAngle',line('function frameRestoreAuthoring(')+';return frameRestoreAuthoring;')(FramePlugins,definitions,tagDefinitions,FramePluginTags,FramePluginRecords,f=>Object.fromEntries(Object.entries(f).map(([k,v])=>[k,Array.isArray(v)?v[0]:v])),(rows,owners)=>{for(const owner of owners)channels.delete(owner);for(const [id,p,t]of rows){if(!channels.has(id))channels.set(id,new Map());channels.get(id).set(p,t);}},'crease angle',44);
 const author=runtimeFunction('FramePlugins','FramePluginRecords','FrameMorph','frameCurves','framePackTrack','framePolygonCreaseType','frameCreaseAngleKey','framePolygonCreaseAngle','frameDefaultCreaseAngle',line('function frameAuthoring(')+';return frameAuthoring;')(FramePlugins,FramePluginRecords,{sceneChannels:()=>channels,serializedTags:(_n,t)=>structuredClone(t)},{},t=>t,()=>false,'crease angle',()=>44,44);
 const numeric={kind:'number',dimensions:1,base:1,keys:[[0,{v:1}],[60,{v:2}]]},vector={kind:'number',dimensions:3,base:[0,0,0],keys:[[0,{v:[0,0,0]}],[60,{v:[1,2,3]}]]},metadata={version:1,plugin:{id:'absent',type:'missing_type',params:{Owner:A,Text:B,Nested:{value:[1,true,'safe']}}},tags:[{uid:D,kind:'missing_tag',params:{Text:A}}],animation:[['param:gain',numeric],['tag:'+D+':Gain',numeric],['position',vector]]};
 try{
 check('Car material slots preserve sparse uint32 indices and reject duplicates and non-integers',()=>{
  const car=(x,y)=>({version:1,tags:[],animation:[],library:{type:'car',asset:'car-hatchback-2',params:{},slots:[
   {uid:A,materialUID:B,index:x},{uid:C,materialUID:D,index:y}
  ]}});
  assert.deepEqual(validate(car(10000,0xffffffff)),car(10000,0xffffffff));
  for(const bad of [10000,-1,1.5,0x100000000,'1'])assert.throws(()=>validate(car(10000,bad)),/library slot index/);
 });
 check('Unknown well-formed plugin and tag validate without installed definitions',()=>assert.deepEqual(validate(metadata),metadata));
 for(const plugin of [null,[],{id:'../bad',type:'missing_type',params:{}},{id:'absent',type:'../bad',params:{}},{id:'absent',type:'missing_type',params:[]},{id:'absent',type:'missing_type'}])check('Malformed unknown descriptor rejects '+JSON.stringify(plugin),()=>{if(plugin===null)return assert.doesNotThrow(()=>validate({...metadata,plugin}));assert.throws(()=>validate({...metadata,plugin}),/plugin/);});
 check('Malformed known plugin fields still reject',()=>assert.throws(()=>validate({...metadata,plugin:{id:'known',type:'known_type',params:{Count:'bad'}}}),/parameters/));
 check('Foreign manifest ID sharing known type does not use installed parameter schema',()=>assert.doesNotThrow(()=>validate({...metadata,plugin:{id:'foreign',type:'known_type',params:{Unknown:[1,2]}}})));
 for(const tag of [null,{kind:'missing',params:[]},{kind:'missing',params:{},uid:'bad'},{kind:'../bad',params:{}}])check('Malformed tag rejects '+JSON.stringify(tag),()=>assert.throws(()=>validate({...metadata,tags:[tag]}),/tag/));
 for(const a of [null,[],{}, {...metadata,animation:null},{...metadata,pluginReferencesUnresolved:false}])check('Malformed authoring envelope rejects '+JSON.stringify(a),()=>assert.throws(()=>validate(a)));
 check('Native Quad Patch survives reopen as a built-in generator, with its UID and target',()=>{
   const tag={kind:'quad_patch',uid:E,params:{cells:4294967295}}, node={id:H,type:'mesh',tags:[],params:{}};
   restore(node,validate({version:1,tags:[tag],animation:[]}));
   assert.deepEqual(node.tags,[]);assert.deepEqual(node.quadPatch,tag);assert.equal(node.ignoredAuthoring,undefined);
   const saved=author(node);assert.deepEqual(saved.tags,[tag]);
   restore(node,validate(saved));assert.deepEqual(node.quadPatch,tag);assert.deepEqual(author(node).tags,[tag]);
   restore(node,null);assert.equal(node.quadPatch,undefined);
 });
 const n={id:'n',type:'group',tags:[],params:{}},input=validate(metadata);restore(n,input);
 check('Unavailable payload is outside active node type, params and tags',()=>{assert.equal(n.type,'group');assert.deepEqual(n.params,{});assert.deepEqual(n.tags,[]);assert.deepEqual(n.ignoredAuthoring.plugin,metadata.plugin);});
 check('Only native transform animation remains live',()=>{assert.deepEqual([...channels.get(n.id).keys()],['position']);assert.deepEqual(n.ignoredAuthoring.animation.map(r=>r[0]),['param:gain','tag:'+D+':Gain']);});
 check('Authoring save restores opaque metadata and supported animation',()=>{const saved=author(n);assert.deepEqual(saved.plugin,metadata.plugin);assert.deepEqual(saved.tags,metadata.tags);assert.deepEqual(new Map(saved.animation),new Map(metadata.animation));});
 check('Edited live transform takes precedence without duplicate path',()=>{channels.get(n.id).set('position',{...vector,base:[7,8,9]});const saved=author(n);assert.equal(saved.animation.filter(r=>r[0]==='position').length,1);assert.deepEqual(new Map(saved.animation).get('position').base,[7,8,9]);});
 check('Native metadata restore clears old unavailable payload',()=>{restore(n,null);assert.equal(n.ignoredAuthoring,undefined);});restore(n,input);
 const mapping=new Map([[A,B],[B,C],[D,E]]),broad=x=>typeof x==='string'?mapping.get(x)||x.replace(/^(pose|tag|mat):([^:]+)(.*)$/,(all,p,id,tail)=>mapping.has(id)?p+':'+mapping.get(id)+tail:all):Array.isArray(x)?x.map(broad):x&&typeof x==='object'?Object.fromEntries(Object.entries(x).map(([k,v])=>[k,broad(v)])):x;
 const records={[A]:{type:0,value:new Uint8Array([1,2,255])},[B]:{type:3,value:new Uint32Array([1,4000000000])},[C]:{type:4,value:[A,H]},[D]:{type:5,value:new Float32Array([1.25,2.5])},[E]:{type:6,value:new Float64Array([Math.PI,2.5])},[F]:{type:7,value:A}},source={...metadata,pluginRecords:Object.entries(records).map(([key,r])=>({key,type:r.type})),recordValues:records,instanceCloud:[{field:A,source:B}]},remapped=FramePlugins.remapAuthoring(source,mapping,broad);
 check('Unknown plugin strings remain literal and activation is quarantined after remap',()=>{assert.deepEqual(remapped.plugin,metadata.plugin);assert.equal(remapped.pluginReferencesUnresolved,true);});
 check('Unknown tag UID remaps but its opaque text does not',()=>{assert.equal(remapped.tags[0].uid,E);assert.equal(remapped.tags[0].params.Text,A);assert.equal(remapped.tags[0].referencesUnresolved,true);});
 check('Unknown tag animation path follows native tag identity',()=>assert.ok(remapped.animation.some(r=>r[0]==='tag:'+E+':Gain')));
 check('Record field identifiers never remap despite matching object IDs',()=>assert.deepEqual(remapped.pluginRecords,source.pluginRecords));
 check('Compact instance source remaps but record field identifier does not',()=>assert.deepEqual(remapped.instanceCloud,[{field:A,source:C}]));
 check('Native type-4 references remap internal IDs only',()=>assert.deepEqual(remapped.recordValues[C].value,[B,H]));
 for(const key of [A,B,D,E,F])check('Typed payload preserved without string rewriting '+records[key].type,()=>{assert.deepEqual(remapped.recordValues[key],records[key]);if(records[key].type!==7)assert.notEqual(remapped.recordValues[key].value,records[key].value);});
 check('Remap cannot mutate source records or opaque authoring',()=>{assert.equal(source.plugin.params.Owner,A);assert.equal(source.tags[0].uid,D);assert.deepEqual(records[C].value,[A,H]);});
 const foreign={...source,plugin:{id:'foreign',type:'known_type',params:{Owner:A,Text:B,Count:4}}};
 check('Foreign ID cannot borrow known reference schema on copy',()=>{const r=FramePlugins.remapAuthoring(foreign,mapping,broad);assert.equal(r.plugin.params.Owner,A);assert.equal(r.pluginReferencesUnresolved,true);});
 check('Known reference schema still remaps only declared references',()=>{const r=FramePlugins.remapAuthoring({...source,plugin:{id:'known',type:'known_type',params:{Owner:A,Text:B,Count:4}}},mapping,broad);assert.equal(r.plugin.params.Owner,B);assert.equal(r.plugin.params.Text,B);assert.equal(r.pluginReferencesUnresolved,undefined);});
 types.set('missing_type',{manifest:{id:'absent'}});tagDefinitions.missing_tag={fields:{}};
 const late={id:'late',type:'group',params:{},tags:[]};restore(late,validate(remapped));
 check('Unresolved copied plugin and tags never activate when implementation appears later',()=>{assert.equal(late.type,'group');assert.deepEqual(late.tags,[]);assert.equal(late.ignoredAuthoring.pluginReferencesUnresolved,true);assert.equal(channels.get('late').size,1);});types.delete('missing_type');delete tagDefinitions.missing_tag;
 const codec=runtimeFunction(section('function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+';return createFrameHashCodec();')();
 const knownBlob=(await codec.pack({id:A,type:codec.T.text,value:'known'})).blob,raw=new Uint8Array(29),view=new DataView(raw.buffer);view.setUint16(0,222,true);raw.set(Uint8Array.from(B.match(/../g),x=>parseInt(x,16)),2);view.setBigUint64(18,3n,true);raw.set([9,8,7],26);
 const file=new Blob([knownBlob,raw]),indexed=await codec.index(file);
 check('Future extension type is structurally indexed without decoding',()=>{assert.equal(indexed.get(B).unsupported,true);assert.equal(indexed.size,2);});
 assert.equal(await codec.read(file,indexed.get(A)),'known');checks.push('Known record remains independently readable');
 await assert.rejects(()=>codec.read(file,indexed.get(B)),/Unsupported HASH record type/);checks.push('Required unknown encoding fails instead of reinterpretation');
 for(const damaged of [new Blob([raw.subarray(0,28)]),new Blob([raw,raw]),new Blob([raw.subarray(0,15)])]){await assert.rejects(()=>codec.index(damaged));checks.push('Corrupt bounds/duplicates still reject');}
 const planSource=section('    async function nativeDecodePlan(file){','    async function nativeDecodeMesh(file,o){');
 const decode=runtimeFunction('FrameHash','frameValidateAuthoring','FramePlugins','tagDefinitions','nativeRecord','FrameSpline','FM','decodeAppearancePlan','nativePlanningYield',planSource+';return nativeDecodePlan;')(codec,validate,FramePlugins,tagDefinitions,(id,type,value)=>({id,type,value}),{decodeShape:()=>{throw Error('Unexpected spline fixture');}},{},async()=>({faces:[],uvs:[],ids:new Set()}),()=>async()=>{});
 const nativeBlob=async({authoring=metadata,parent=null,otherParent=A,extra=[]}={})=>{const rows=[{id:codec.K.version,type:codec.T.uint32,value:new Uint32Array([1])},{id:codec.K.all,type:codec.T.ids,value:[A,B]},{id:codec.address(A,'type'),type:codec.T.bytes,value:new Uint8Array([0])},{id:codec.address(B,'type'),type:codec.T.bytes,value:new Uint8Array([0])},{id:codec.address(A,'parameters'),type:codec.T.value,value:authoring}];if(parent)rows.push({id:codec.address(A,'parent'),type:codec.T.ids,value:[parent]});if(otherParent)rows.push({id:codec.address(B,'parent'),type:codec.T.ids,value:[otherParent]});return new Blob([...(await Promise.all(rows.map(r=>codec.pack(r)))).map(p=>p.blob),...extra]);};
 const plan=await decode(await nativeBlob({extra:[raw]}));
 check('Actual native preflight keeps unknown ancestor and known child hierarchy',()=>{assert.equal(plan.objects.length,2);assert.equal(plan.objects[1].parent,A);assert.deepEqual(plan.objects[0].authoring.plugin,metadata.plugin);});
 check('Actual native import report distinguishes unavailable semantics from omitted extension',()=>{assert.equal(plan.importReport.unavailablePlugins[0].hash,A);assert.equal(plan.importReport.unavailableTags[0].kind,'missing_tag');assert.deepEqual(plan.importReport.ignoredExtensionRecords,[B]);});
 await assert.rejects(()=>nativeBlob({parent:B}).then(decode),/hierarchy/);checks.push('Actual preflight still rejects cycles');
 await assert.rejects(()=>nativeBlob({parent:F}).then(decode),/metadata/);checks.push('Actual preflight still rejects missing parent');
 await assert.rejects(()=>nativeBlob({authoring:{...metadata,recordValues:{[F]:{type:6,value:[1]}}}}).then(decode),/Inline plugin record values/);checks.push('Inline runtime-only binary data cannot bypass typed native preflight');
 const extensionRows=Array.from({length:257},(_,i)=>({key:(BigInt(i)+0xabc000n).toString(16).padStart(32,'0'),type:7}));
 const extras=await Promise.all(extensionRows.map(async({key,type})=>(await codec.pack({id:codec.address(A,key),type,value:key})).blob));
 const expanded=await nativeBlob({authoring:{...metadata,pluginRecords:extensionRows},extra:extras}).then(decode);
 check('Plugin records use their actual HASH addresses beyond 64 entries',()=>{
   const a=expanded.objects[0].authoring;
   assert.deepEqual(a.pluginRecords,extensionRows);
   for(const {key} of extensionRows)assert.equal(a.recordValues[key].value,key);
 });
 const aliasAuthoring={...metadata,pluginRecords:[{key:codec.address(A,'all'),type:4}]};
 await assert.rejects(()=>nativeBlob({authoring:aliasAuthoring}).then(decode),/overlaps a native property/);checks.push('XOR-address alias cannot overwrite global native roots');
 const aliasField={...metadata,pluginRecords:[{key:codec.K.parent,type:4}]};
 await assert.rejects(()=>nativeBlob({parent:B,otherParent:null,authoring:aliasField}).then(decode),/overlaps a native property/);checks.push('Declared extension cannot own a core parent field');
 // A bare owner ID is not a stored property. Nor is the null-reference sentinel a field.
 for(const address of [B,codec.K.zero,codec.K.type,codec.address(B,'maps')]){
  const key=codec.address(A,address),extension=(await codec.pack({id:address,type:codec.T.text,value:'opaque literal'})).blob;
  const accepted=await decode(await nativeBlob({authoring:{...metadata,pluginRecords:[{key,type:codec.T.text}]},extra:[extension]}));
  check('Actual namespace accepts non-native extension address '+address,()=>{assert.equal(accepted.objects[0].authoring.recordValues[key].value,'opaque literal');assert.equal(accepted.objects[1].parent,A);assert.deepEqual(accepted.records.get(codec.K.all).value,[A,B]);});
 }
 for(const name of ['camera','units','materials','assets']){
  const address=codec.K[name],key=codec.address(A,address),extension=(await codec.pack({id:address,type:codec.T.text,value:'not a native value'})).blob;
  await assert.rejects(()=>nativeBlob({authoring:{...metadata,pluginRecords:[{key,type:codec.T.text}]},extra:[extension]}).then(decode));checks.push('Required native global remains protected '+name);
 }
 const guard=address=>{
  const owner=address===A?B:A;
  const key=codec.address(owner,address);
  const res=frameWasm.hashValidatePlan({
   global:{hasSchemaVersion:true,schemaVersion:1},
   objects:[
    {id:A,rawType:0,flags:3,bits:1|(owner===A?4096:0),pluginRecStart:0,pluginRecCount:owner===A?1:0},
    {id:B,rawType:0,flags:3,bits:1|(owner===B?4096:0),pluginRecStart:0,pluginRecCount:owner===B?1:0}
   ],
   pluginRecords:[{key,type:7,valuesFinite:true}],
   materials:[{uid:C}],assets:[{uid:D,path:'texture.png'}],tags:[{uid:E,owner:0,refs:[C]}]
  });
  if(res.status!==0)throw Error(res.error||'Invalid HASH document');
  return true;
 };
 const spaces=[[A,['type','name','parent','flags','matrix','pivot','projection','light','spline','parameters','tags','positions','indices']],[C,['name','parameters','maps']],[D,['image','path']],[E,['material','faces','uv']]];
 for(const field of ['version','all','parameters','camera','units','materials','assets'])check('Actual guard protects global '+field,()=>assert.throws(()=>guard(codec.K[field]),/overlaps a native property/));
 for(const [owner,fields]of spaces)for(const field of fields)check('Actual guard protects '+owner[0]+' owner '+field,()=>assert.throws(()=>guard(codec.address(owner,field)),/overlaps a native property/));
 for(const address of [A,B,C,D,E,codec.K.zero,codec.K.type,codec.address(A,'maps'),codec.address(C,'parent'),codec.address(D,'uv'),codec.address(E,'image')])check('Actual guard accepts unused namespace '+address,()=>assert.equal(guard(address),true));
 const sharedAddress=F,keyA=codec.address(A,F),keyB=codec.address(B,F),sharedBlob=(await codec.pack({id:sharedAddress,type:7,value:'one physical record'})).blob,secondAuthor=(await codec.pack({id:codec.address(B,'parameters'),type:8,value:{...metadata,pluginRecords:[{key:keyB,type:7}]}})).blob;
 await assert.rejects(()=>nativeBlob({authoring:{...metadata,pluginRecords:[{key:keyA,type:7}]},extra:[sharedBlob,secondAuthor]}).then(decode),/conflicting owners/);checks.push('Two extension owners cannot share one physical record address');
 const mergeSource=section('const {K,T}=FrameHash,get=(h,f)=>plan.records','          for(let i=0;i<plan.objects.length;i++)'),merge=runtimeFunction('FrameHash','FramePlugins','plan','matchHashMaterials','const options={clipboard:true},newTracks=new Map();let specs,preparedAuthor,importedAuthorData,authorMapping,rootMapping;'+mergeSource+';return specs;');
 for(const poses of ['future-shape',[null],{other:'uninterpreted'}]){const opaque=structuredClone({...plan,input:undefined});opaque.objects[0].authoring.tags[0].poses=poses;const result=merge(FrameHashSafe(codec),FramePlugins,opaque,()=>new Set());check('Opaque unknown tag poses never interpreted by Merge '+JSON.stringify(poses),()=>assert.deepEqual(result[0].authoring.tags[0].poses,poses));}
 function FrameHashSafe(c){let count=0;return {...c,newId:()=>String(++count).padStart(32,'0')};}
 const start=performance.now();for(let i=0;i<10000;i++)FramePlugins.remapAuthoring(source,mapping,broad);const ms=performance.now()-start;timings.push({operation:'10000 full unknown authoring remaps',ms,budgetMs:1500});check('Completed remap latency budget',()=>assert.ok(ms<1500));
 const validationStart=performance.now();for(let i=0;i<10000;i++)validate(metadata);const vms=performance.now()-validationStart;timings.push({operation:'10000 completed validation operations',ms:vms,budgetMs:1500});check('Completed decode validation latency budget',()=>assert.ok(vms<1500));
 return {pass:true,checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};
 }catch(error){return {pass:false,checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),error:error.stack};}
}

// HASH docs lifecycle
const {hashDocsLifecycleChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  /** CPU-only fault injection against verbatim runtime functions. No browser or GPU validation. */

const indexURL=new URL('../index.html',import.meta.url);
const plain=x=>JSON.parse(JSON.stringify(x));
const deferred=()=>{let resolve,reject;const promise=new Promise((a,b)=>{resolve=a;reject=b;});return {promise,resolve,reject};};
async function hashDocsLifecycleChecks(){
 const started=performance.now(),html=await readFile(indexURL,'utf8'),checks=[],timings={budgetMs:5000};
 const ai=extractFunction(html,'initializeFrameAI');
 const fragment=(start,end)=>end==='\n'?extractStatement(html,start):extractBetween(html,start,end);
 const appearance=fragment('function captureMergeAppearance(space)','async function loadHash');
 const newSource=extractFunction(html,'newFile');
 const apiSource=extractFunction(ai,'call');
 const documentation=fragment('const FrameDocumentation=','const FrameUVWindow=');
 const check=async(name,fn)=>{const t=performance.now();try{await fn();checks.push({name,pass:true,elapsedMs:performance.now()-t});}catch(e){checks.push({name,pass:false,error:e.stack,elapsedMs:performance.now()-t});}};
 function env(mode='flush'){
  const originalMesh={hashId:'original'},baseline={id:'baseline'},owned={id:'owned'},uv={id:'uv'},events=[],objects=[{hash:'original',matrix:[1],pivot:[2]}],originalRecords=new Map([['materials',{value:['oldmat']}],['assets',{value:[]}],['oldmat:name',{value:'Old from bytes'}],['parameters',{value:{documentation:'Current text'}}]]);
  const c={copy:structuredClone,FrameValue,$:()=>({hidden:true}),Map,Set,AggregateError,console,events,mode,objects,originalMesh,baseline,owned,uv,originalRecords,renderer:{},scene:{meshes:[originalMesh],records:new Map(originalRecords),appearanceIds:new Set(['oldmat:name']),appearanceActive:new Set(['oldmat'])},polygonResources:new Map([['old',{resource:baseline}]]),uvResources:new Map([['baseuv',{resource:baseline}]]),gpuAllocations:new Set([baseline]),activeMaterial:4,materialAnchor:5,selectedMaterials:new Set([4,5]),appearanceSignature:'old',appearanceRevision:0,objectSelection:['original'],frames:{camera:7},metaUndo:['before'],metaRedo:['redo'],nativeIOBusy:false,selectionQueue:Promise.resolve(),editSerial:Promise.resolve(),appearanceQueue:Promise.resolve(),status:{},library:'Old from bytes',window:{},
   FrameHash:{K:{materials:'materials',assets:'assets',parameters:'parameters'},T:{ids:1},address:(h,f)=>h+':'+f,newId:()=> 'b'.repeat(32)},FramePlugins:{ready:Promise.resolve(),remapAuthoring:a=>a},
   nativeIOStart:()=>{c.nativeIOBusy=true;return ()=>{};},nativeIOEnd:()=>{c.nativeIOBusy=false;events.push('unlock');},syncMaterials:()=>{},poseObjects:()=>c.objects,snapshotFrames:()=>structuredClone(c.frames),restoreFrames:x=>{c.frames=x;},releaseGPU:r=>{assert.notEqual(r,baseline);assert.ok(c.gpuAllocations.delete(r),'release exactly once');events.push('release:'+r.id);},releaseMaterialState:()=>events.push('retire-atlas'),matchHashMaterials:()=>new Set(),appearanceLibrary:()=>c.scene.records.get('oldmat:name')?.value,frameInstallMaterialState:l=>{c.library=l;events.push('install-library');},renderMaterials:()=>{},syncMaterial:()=>{},refreshMaterialOwners:()=>{},draw:()=>{},cameraConfig:()=>null,nativeSceneStats:()=>{},disposeMesh:m=>{events.push('dispose:'+m.hashId);},
   nativeDecodePlan:async()=>({objects:[{hash:'a'.repeat(32),p:1}],records:new Map([['materials',{value:['mat']}],['mat:name',{type:2,value:'Imported'}],['parameters',{value:{documentation:'Incoming'}}]]),appearance:{faces:[],uvs:[]},meshes:1}),nativeDecodeMesh:async()=>({uv:[1]}),
   uploadAndCompute:async()=>{const m={};c.created=m;return m;},uploadImportedUV:(gpu,m)=>{c.gpuAllocations.add(uv);m.uvSource={resource:uv};if(mode==='uv')throw Error('UV registration failed');},
   putAppearance:(h,f,type,value)=>{const id=h+':'+f;c.scene.records.set(id,{type,value});c.scene.appearanceIds.add(id);c.scene.appearanceActive.add(h);c.activeMaterial=9;c.materialAnchor=9;c.selectedMaterials=new Set([9]);if(mode==='pre')throw Error('appearance write failed');},rememberAppearance:(id,type,value)=>c.scene.records.set(id,{type,value}),
   uploadPolygonSets:()=>{c.gpuAllocations.add(owned);c.polygonResources.set('imported',{resource:owned});c.uvResources.set('imported',{resource:owned});c.uvResources.set('importUV',{resource:uv});},
   restoreStructure:async(os,sel)=>{if(mode==='rollback'&&os.length===1)throw Error('rollback structure failed');c.objects=os;c.objectSelection=sel;c.frames={camera:99};},commitObjectCopy:()=>c.metaUndo.push('commit')};
  c.FrameSpline={request:()=>{},flush:async()=>{await Promise.resolve();if(mode==='docConflict'){c.docs.update({text:'Updated',version:c.docs.get().version});c.latestDocs=plain(c.docs.get());c.FrameDocumentation.merge=()=>{throw Error('Conflict at merge')};return;}if(mode==='stale'){c.scene={meshes:[],records:new Map([['replacement',{value:1}]])};c.renderer={replacement:true};c.polygonResources=new Map([['replacement',{resource:baseline}]]);c.uvResources=new Map();c.library='Replacement library';c.docs.reset();c.latestDocs=plain(c.docs.get());throw Error('Scene changed');}throw Error('spline flush failed');}};
  c.frameWasm=frameWasm;
  c.FrameAuthorData=authorRuntime().FrameAuthorData;
  vm.createContext(c);vm.runInContext(documentation+';globalThis.FrameDocumentation=FrameDocumentation;',c);
  c.docs=c.FrameDocumentation.create({read:()=>c.scene.records.get('parameters')?.value?.documentation||'',write:text=>c.scene.records.set('parameters',{value:{documentation:text}}),objects:()=>[],newEpoch:()=>String(events.length)});
  c.window.frameDocumentation={get:()=>c.docs.get(),importText:text=>c.docs.update({text,version:c.docs.get().version})};
  c.beforeDocs=plain(c.docs.get());vm.runInContext(appearance,c);return c;
 }
 for(const mode of ['pre','flush','docConflict','uv'])await check(`Merge ${mode}: same-scene atomic rollback, bytes, selection, docs and owned cleanup`,async()=>{
  const c=env(mode),original=c.scene;await assert.rejects(c.mergeFile({name:'test.hash'}),mode==='docConflict'?/Conflict at merge/:mode==='pre'?/appearance/:mode==='uv'?/UV/:/spline/);
  assert.equal(c.scene,original);assert.deepEqual(plain(c.objects),[{hash:'original',matrix:[1],pivot:[2]}]);assert.deepEqual([...c.objectSelection],['original']);assert.deepEqual(plain(c.frames),{camera:7});assert.deepEqual(c.scene.meshes,[c.originalMesh]);
  for(const [id,r]of c.originalRecords)if(id!=='parameters')assert.equal(c.scene.records.get(id),r);
  assert.deepEqual([...c.scene.appearanceIds],['oldmat:name']);assert.deepEqual([...c.scene.appearanceActive],['oldmat']);assert.equal(c.scene.records.size,c.originalRecords.size);assert.equal(c.library,'Old from bytes');assert.equal(c.activeMaterial,4);assert.equal(c.materialAnchor,5);assert.deepEqual([...c.selectedMaterials],[4,5]);assert.deepEqual(c.metaUndo,['before']);assert.deepEqual(c.metaRedo,['redo']);assert.deepEqual(plain(c.docs.get()),c.latestDocs||c.beforeDocs);assert.equal(c.nativeIOBusy,false);
  assert.equal(c.gpuAllocations.size,1);assert.ok(c.gpuAllocations.has(c.baseline));assert.equal(c.polygonResources.get('old').resource,c.baseline);assert.equal(c.polygonResources.size,1);assert.equal(c.uvResources.size,1);assert.ok(c.events.some(x=>x.startsWith('dispose:')));assert.equal(c.events.filter(x=>x==='release:uv').length,1);if(mode==='flush'||mode==='docConflict')assert.equal(c.events.filter(x=>x==='release:owned').length,1);
 });
 await check('Stale Merge never restores replacement scene, global maps, library or documentation',async()=>{const c=env('stale');await assert.rejects(c.mergeFile({name:'test.hash'}),/Scene changed/);assert.deepEqual([...c.scene.records.keys()],['replacement']);assert.equal(c.library,'Replacement library');assert.deepEqual([...c.polygonResources.keys()],['replacement']);assert.equal(c.uvResources.size,0);assert.deepEqual(plain(c.docs.get()),c.latestDocs);assert.equal(c.events.filter(x=>x==='retire-atlas').length,0);assert.ok(c.events.some(x=>x.startsWith('dispose:')));assert.ok(!c.gpuAllocations.has(c.uv));assert.ok(c.gpuAllocations.has(c.baseline));});
 await check('Rollback failure still disposes owned mesh and UV exactly once',async()=>{const c=env('rollback');await assert.rejects(c.mergeFile({name:'test.hash'}),e=>e instanceof AggregateError&&e.errors.length===2);assert.equal(c.nativeIOBusy,false);assert.ok(c.events.some(x=>x.startsWith('dispose:')));assert.equal(c.gpuAllocations.size,1);});
 await check('New File native lock spans every asynchronous stage and releases on error',async()=>{
  for(const failed of [false,true]){
   const gate=deferred(),drawGate=deferred(),c={elementMode:'object',selectionScope:'components',nativeIOBusy:false,scene:{},timelineWork:gate.promise,selectionQueue:Promise.resolve(),editSerial:Promise.resolve(),button:{},canvas:{dataset:{}},status:{},FrameGeometry:{endOutline:async()=>{assert.ok(c.nativeIOBusy);if(failed)throw Error('outline failed');}},FrameSpline:{flush:async()=>assert.ok(c.nativeIOBusy)},nativeIOStart:()=>{assert.equal(c.nativeIOBusy,false);c.nativeIOBusy=true;},nativeIOEnd:()=>c.nativeIOBusy=false,getRenderer:async()=>{assert.ok(c.nativeIOBusy);return {};},sceneFromMeshes:()=>({}),draw:()=>{assert.ok(c.nativeIOBusy);return drawGate.promise;}};
   for(const name of ['stop','renderStop','clearEdits','disposeScene','clearFeatureDraws','clearPickGroups','installNativeRecords','resetView','nativeSceneEvent','nativeSceneStats','setTimelineLoop'])c[name]=()=>assert.ok(c.nativeIOBusy);
   c.FrameAuthorData=authorRuntime().FrameAuthorData;vm.createContext(c);vm.runInContext(newSource,c);const task=c.newFile();assert.ok(c.nativeIOBusy);gate.resolve();if(failed){await assert.rejects(task,/outline failed/);assert.equal(c.nativeIOBusy,false);}else{for(let i=0;i<25;i++)await Promise.resolve();assert.ok(c.nativeIOBusy);drawGate.resolve();await task;assert.equal(c.nativeIOBusy,false);assert.equal(c.selectionScope,'objects');}
  }
 });
 await check('API lock rejects eagerly and after settle without executing commands',async()=>{
  for(const mode of ['eager','queued','post-settle']){let ran=0,stopped=0;const c={FrameWasmCore:frameWasm,copy:structuredClone,FrameValue,$:()=>({hidden:true}),nativeIOBusy:mode==='eager',tail:Promise.resolve(),sequence:0,tools:new Map([['animation.pause',{inputSchema:{},annotations:{readOnlyHint:false},run:()=>ran++}]]),validate:()=>{},json:x=>x,haltTimeline:()=>stopped++,fail:(code,msg)=>{throw Object.assign(Error(msg),{code});},settle:async()=>{c.nativeIOBusy=true;},window:{dispatchEvent:()=>{}},CustomEvent:class {}};c.scene={};c.FrameAuthorData=authorRuntime().FrameAuthorData;c.FrameAuthorData.installed();vm.createContext(c);vm.runInContext(fragment('let documentationWindow=null;','      async function settleDocument')+apiSource,c);const [operation,,inputSchema]=vm.runInContext("commandCatalog['animation.pause']",c);Object.assign(c.tools.get('animation.pause'),{operation,inputSchema});const pending=c.call('animation.pause');if(mode==='queued')c.nativeIOBusy=true;await assert.rejects(pending,e=>e.code==='BUSY');assert.equal(ran,0);assert.equal(stopped,mode==='eager'?0:1);}
 });
 await check('Scene reset handler notifies Docs only after nodes and parents are rebuilt',async()=>{
  const source=fragment("FrameViewWindows.onWindow('frame-engine-scene',e=>{","FrameViewWindows.onWindow('frame-engine-selection'");let reset=0,serial=0;const c={copy:structuredClone,FrameValue,nodes:[{nativeHash:'obsolete'}],selected:new Set(),selectedTags:new Set(),frameChannels:new Map(),frameCurves:{ranges:new Map(),timeSeen:new Map()},FrameProjectFile:{reset:()=>{}},FramePlugins:{hooks:()=>[]},FrameMorph:{closePose:()=>{}},FramePluginRecords:{collect:()=>{}},frameChangedMaterials:new Set(),frameShareBoundMaterials:()=>{},frameInstallMaterialState:()=>{},frameRestoreChannels:()=>{},frameUIMaterialSlots:()=>new Map(),frameUITags:x=>x,frameRestoreAuthoring:()=>{},render:()=>{},$:()=>({}),create:(type,parent,name)=>{const n={id:++serial,type,parent,name};c.nodes.push(n);return n;},window:{addEventListener:(name,fn)=>c.handler=fn,frameDocumentation:{reset:()=>{reset++;assert.equal(c.nodes.length,2);const child=c.nodes.find(n=>n.nativeHash==='child'),parent=c.nodes.find(n=>n.nativeHash==='parent');assert.equal(child.parent,parent.id);assert.equal(parent.parent,null);}}}};
  c.frameSetSceneFileName=name=>{c.sceneFileName=name;};c.FrameViewWindows={onWindow:(...args)=>c.window.addEventListener(...args)};c.FrameAuthorData=authorRuntime().FrameAuthorData;vm.createContext(c);vm.runInContext(source,c);c.handler({detail:{name:'new.hash',objects:[{hash:'child',parent:'parent',type:1,flags:3},{hash:'parent',type:0,flags:3}]}});assert.equal(reset,1);
 });
 await check('Successful copy history excludes rollback-only appearance snapshots',async()=>{
  const c=env();
  c.FrameSpline.flush=async()=>{};
  Object.assign(c,{FrameWasmCore:frameWasm,measureMetadataBytes:()=>256,commitHostMetadataLease:(k,a)=>{c.metaRedo.length=0;c.metaUndo.push(a);return c.metaUndo.length;},releaseMetadataAction:()=>{},reportUndo:()=>{}});
  vm.runInContext(extractFunction(html,'commitObjectCopy'),c);
  await c.mergeFile({name:'test.hash'});
  const action=c.metaUndo.at(-1);
  assert.deepEqual(Object.keys(action.before).sort(),['authorData','documentation','frames','objects','selection']);
  assert.deepEqual([...action.created],[c.created]);
  assert.equal(action.before.documentation.after,c.docs.get().text);
  assert.ok(!('rollbackAuthor' in action)&&!('appearance' in action));
 });
 await check('Baseline snapshot failure releases native IO without rollback mutation',async()=>{const c=env();c.captureMergeAppearance=()=>{throw Error('capture failure');};await assert.rejects(c.mergeFile({name:'test.hash'}),/capture failure/);assert.equal(c.nativeIOBusy,false);assert.deepEqual(c.events,['unlock']);assert.deepEqual(c.scene.meshes,[c.originalMesh]);});
 const queueSource=extractBetween(ai,'let documentationWindow=null;','async function settleDocument')+'\n'+extractFunction(ai,'settleDocument')+'\n'+extractStatement(ai,'frameNativeFileTask=(run,');
 const openSource=fragment('async function openSceneFile(',"FrameViewWindows.onWindow('dragover'");
 const saveSource=fragment('async function saveSceneFile(',"$('btnNew').onclick");
 const settleSource=extractFunction(ai,'settle');
 const tick=async()=>{for(let i=0;i<100;i++)await Promise.resolve();};
 function queueEnv(){
  const events=[],c={copy:structuredClone,FrameValue,$:()=>({hidden:true}),events,api:{ready:Promise.resolve()},canvas:{dataset:{ready:'true'}},scene:{},objectActionQueue:Promise.resolve(),clipboardSerial:Promise.resolve(),selectionQueue:Promise.resolve(),editSerial:Promise.resolve(),appearanceQueue:Promise.resolve(),replicaQueue:Promise.resolve(),animationSerial:Promise.resolve(),tail:Promise.resolve(),sequence:0,nativeIOBusy:false,tools:new Map(),validate:()=>{},json:x=>x,stop:()=>{},fail:(code,message)=>{throw Object.assign(Error(message),{code});},settle:async()=>{},CustomEvent:class {},sceneFileHandle:null,sceneFileName:'old.hash',lastSavedFormat:'hash',closeMenu:()=>{},FrameProjectFile:{reset:()=>{}},frameClearImportNotice:()=>{},frameImportNotice:()=>{},frameSaveBoundFile:async(_path,handle)=>{const writable=await handle.createWritable();try{await c.window.frameEngine.saveHash(writable);}catch(error){try{await writable.abort?.(error);}catch{}throw error;}c.sceneFileHandle=handle;c.frameSetSceneFileName(handle.name);c.lastSavedFormat='hash';await c.rememberSceneFile(handle);},frameSyncEngineVisibility:()=>events.push('visibility'),rememberSceneFile:async()=>events.push('remember'),fileOperationError:e=>events.push('error:'+e.message),window:{dispatchEvent:()=>{},frameEngine:{loadFile:async()=>events.push('open'),saveHash:async()=>events.push('save')}}};
  Object.assign(c,{FrameWasmCore:frameWasm,heldPointers:new Set(),boxDrag:null,drag:null,numericSession:null,treeGesture:null});
  c.historySerial=Promise.resolve();c.gizmoSession=null;
  c.frameSetSceneFileName=name=>{c.sceneFileName=name;};c.docs={get:()=>({version:'fixture:0'})};c.FrameAuthorData=authorRuntime().FrameAuthorData;c.FrameAuthorData.installed();vm.createContext(c);vm.runInContext(queueSource+'\n'+apiSource+'\n'+openSource+'\n'+saveSource,c);
  const [operation,,inputSchema]=vm.runInContext("commandCatalog['animation.pause']",c);
  c.register=(name,run)=>c.tools.set(name,{operation,inputSchema,annotations:{readOnlyHint:false},run});return c;
 }
 await check('Shared tail serializes API-first and native-first arrivals',async()=>{
  for(const first of ['api','native']){const c=queueEnv(),gate=deferred();c.register('test',async()=>{c.events.push('api-start');if(first==='api')await gate.promise;c.events.push('api-end');});c.window.frameEngine.loadFile=async()=>{c.events.push('native-start');if(first==='native')await gate.promise;c.events.push('native-end');};
   const a=first==='api'?c.call('test'):c.openSceneFile({name:'scene.hash'});await tick();const b=first==='api'?c.openSceneFile({name:'scene.hash'}):c.call('test');await tick();assert.deepEqual(c.events,[first+'-start']);gate.resolve();await Promise.all([a,b]);const relevant=c.events.filter(e=>e!=='remember');assert.deepEqual(relevant,first==='api'?['api-start','api-end','native-start','native-end']:['native-start','native-end','api-start','api-end']);}
 });
 await check('Shared queue recovers after run and initial/final settle failures',async()=>{
  for(const failure of ['run','initial','final']){const c=queueEnv();let settles=0,ran=0;c.settle=async()=>{settles++;if(failure==='initial'&&settles===1||failure==='final'&&settles===2)throw Error('settle fault');};const failed=c.frameNativeFileTask(async()=>{ran++;if(failure==='run')throw Error('run fault');});const rejection=assert.rejects(failed,/fault/);const next=c.frameNativeFileTask(async()=>{c.events.push('recovered');});await rejection;await next;assert.equal(ran,failure==='initial'?0:1);assert.deepEqual(c.events,['recovered']);}
  const c=queueEnv();c.register('failure',()=>{throw Error('API fault');});const failed=c.call('failure'),rejection=assert.rejects(failed,/API fault/),next=c.openSceneFile({name:'ok.hash'});await rejection;await next;assert.deepEqual(c.events,['open','remember']);
 });
 await check('Actual settle waits for clipboard and geometry before native task',async()=>{
  const c=queueEnv(),clipboard=deferred(),geometry=deferred();Object.assign(c,{api:{ready:Promise.resolve(),transforming:false},FrameFileSources:{flush:async()=>{}},FramePlugins:{loadUsed:async()=>{},flush:async()=>{}},objectActionQueue:Promise.resolve(),clipboardSerial:clipboard.promise,FrameMorph:{flush:async()=>{}},canvas:{dataset:{ready:'true'}},scene:{},loadLibraryObjects:async()=>{},selectionPending:Promise.resolve(),selectionQueue:Promise.resolve(),editSerial:Promise.resolve(),appearanceQueue:Promise.resolve(),heldPointers:new Set(),boxDrag:null,drag:null,polygonClick:Promise.resolve(),loopSerial:Promise.resolve(),FrameGeometry:{flush:()=>geometry.promise},FrameSpline:{flush:async()=>{}},replicaQueue:Promise.resolve(),animationSerial:Promise.resolve(),nodes:[],measureQueue:Promise.resolve(),flushCreasePolicies:async()=>{},refreshFastPatchBounds:async()=>{},wheelBusy:false,pendingWheel:false,performance});vm.runInContext(settleSource,c);
  const native=c.openSceneFile({name:'after.hash'});await tick();assert.deepEqual(c.events,[]);clipboard.resolve();await tick();assert.deepEqual(c.events,[]);geometry.resolve();await native;assert.deepEqual(c.events,['open','remember']);
 });
 await check('Save picker is synchronous, reserves shared tail and cancellation never writes',async()=>{
  for(const cancelled of [false,true]){const c=queueEnv(),picker=deferred();c.showSaveFilePicker=()=>{c.events.push('picker');return picker.promise;};c.window.showSaveFilePicker=c.showSaveFilePicker;c.register('test',()=>c.events.push('api'));const saving=c.saveSceneFile({as:true});assert.deepEqual(c.events,['picker']);const next=c.call('test');await tick();assert.deepEqual(c.events,['picker']);if(cancelled)picker.reject(Object.assign(Error('cancelled'),{name:'AbortError'}));else picker.resolve({name:'saved.hash',createWritable:async()=>{c.events.push('writable');return {};}});await saving;await next;assert.deepEqual(c.events,cancelled?['picker','error:cancelled','api']:['picker','visibility','writable','save','remember','api']);}
 });
 await check('Save initial settle failure never opens writable; final failure follows completed write and queue recovers',async()=>{
  for(const failAt of [1,2]){const c=queueEnv();let count=0;c.settle=async()=>{if(++count===failAt)throw Error('settle fault');};c.sceneFileHandle={name:'saved.hash',createWritable:async()=>{c.events.push('writable');return {};}};const save=c.saveSceneFile();const next=c.frameNativeFileTask(()=>c.events.push('after'));await save;await next;assert.equal(c.events.includes('writable'),failAt===2);assert.equal(c.events.includes('save'),failAt===2);assert.ok(c.events.includes('error:settle fault'));assert.equal(c.events.at(-1),'after');}
 });
 function realSettle(c){Object.assign(c,{FrameFileSources:{flush:async()=>{}},FramePlugins:{loadUsed:async()=>{},flush:async()=>{}},FrameMorph:{flush:async()=>{}},loadLibraryObjects:async()=>{},selectionPending:Promise.resolve(),heldPointers:new Set(),boxDrag:null,drag:null,polygonClick:Promise.resolve(),loopSerial:Promise.resolve(),FrameGeometry:{flush:async()=>{}},FrameSpline:{flush:async()=>{}},nodes:[],measureQueue:Promise.resolve(),flushCreasePolicies:async()=>{},refreshFastPatchBounds:async()=>{},wheelBusy:false,pendingWheel:false,performance});vm.runInContext(settleSource,c);}
 await check('Native replacement Open recovers error/null scenes only after all old queues drain',async()=>{
  for(const state of ['error','null']){const c=queueEnv();realSettle(c);if(state==='error')c.canvas.dataset.ready='error';else c.scene=null;
   const names=['objectActionQueue','clipboardSerial','selectionQueue','editSerial','appearanceQueue','replicaQueue','animationSerial'],gates=names.map(()=>deferred());names.forEach((name,i)=>c[name]=gates[i].promise);
   c.window.frameEngine.loadFile=async()=>{c.events.push('open');c.scene={};c.canvas.dataset.ready='true';for(const name of names)c[name]=Promise.resolve();};
   const task=c.openSceneFile({name:'replacement.hash'});await tick();assert.deepEqual(c.events,[]);
   for(let i=0;i<gates.length-1;i++){gates[i].resolve();await tick();assert.deepEqual(c.events,[]);}
   // Rejected stale work must not prevent recovery, and final settle uses the repaired scene.
   gates.at(-1).reject(Error('stale queue failed'));await task;assert.deepEqual(c.events,['open','remember']);assert.ok(c.scene);assert.equal(c.canvas.dataset.ready,'true');
  }
 });
 await check('Save and Merge cannot bypass actual healthy-scene settle in error/null states',async()=>{
  for(const state of ['error','null'])for(const action of ['save','merge']){const c=queueEnv();realSettle(c);if(state==='error')c.canvas.dataset.ready='error';else c.scene=null;c.sceneFileHandle={name:'saved.hash',createWritable:async()=>{c.events.push('writable');return {};}};
   if(action==='save')await c.saveSceneFile();else await c.openSceneFile({name:'merge.hash'},[],true);assert.equal(c.events.length,1);assert.match(c.events[0],/^error:WebGPU is unavailable$/);assert.equal(c.events.includes('open'),false);assert.equal(c.events.includes('writable'),false);
  }
 });
 await check('Recovery still requires final healthy-scene settle after replacement operation',async()=>{const c=queueEnv();realSettle(c);c.scene=null;await c.openSceneFile({name:'invalid.hash'});assert.deepEqual(c.events,['open','remember','error:WebGPU is unavailable']);});
 await check('Save aborts early serializer failure, retains original error, and does not abort success',async()=>{
  for(const outcome of ['success','failure','abort-fails']){const c=queueEnv(),original=Error('serializer preflight failed');let received;c.sceneFileHandle={name:'saved.hash',createWritable:async()=>({abort:async e=>{received=e;c.events.push('abort');if(outcome==='abort-fails')throw Error('abort failed');}})};c.window.frameEngine.saveHash=async()=>{c.events.push('serializer');if(outcome!=='success')throw original;};await c.saveSceneFile();if(outcome==='success'){assert.deepEqual(c.events,['visibility','serializer','remember']);assert.equal(received,undefined);}else{assert.deepEqual(c.events,['visibility','serializer','abort','error:serializer preflight failed']);assert.equal(received,original);assert.equal(c.sceneFileName,'old.hash');}}
 });
 timings.elapsedMs=performance.now()-started;checks.push({name:'CPU regression budget (5 seconds)',pass:timings.elapsedMs<timings.budgetMs});
 return {pass:checks.every(x=>x.pass),checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};
}
  return {hashDocsLifecycleChecks};
})();
export {hashDocsLifecycleChecks};

// HASH physical record count
export async function hashPhysicalRecordCountChecks() {
  return (async (performance) => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const source=extractBetween(html,'function createFrameHashCodec(){','const FrameHash=');
class MillionRows extends Map {
  // Exercise an actual index-guard boundary without a million-entry heap.
  get size(){return 999999+super.size;}
}
const codec=Function('Map',source+'\nreturn createFrameHashCodec();')(MillionRows);
const header=(id,n=0n)=>{
  const a=new Uint8Array(26),v=new DataView(a.buffer);
  v.setUint16(0,codec.T.bytes,true);v.setBigUint64(2,BigInt(id),true);v.setBigUint64(18,n,true);
  return a;
};
const started=performance.now(),past=new Blob([header(1),header(2),header(3)]);
const rows=await codec.index(past);
assert.equal(rows.size,1000002);
const jump=2**45+31,tailAt=jump+26,sparse=await codec.index({size:tailAt+26},async at=>at?header(2):header(1,BigInt(jump)));
assert.deepEqual([...sparse.values()].map(row=>row.offset),[26,tailAt+26]);
assert.deepEqual([...rows.values()].map(row=>row.offset),[26,52,78]);
await assert.rejects(codec.index(new Blob([header(1),header(1)])),/Duplicate HASH property/);
await assert.rejects(codec.index(new Blob([header(1),new Uint8Array(25)])),/Truncated HASH header/);
await assert.rejects(codec.index(new Blob([header(1,1n)])),/Invalid HASH record size/);
assert(performance.now()-started<1500,'Small header validation exceeded 1.5 seconds');
console.log('HASH physical count and native header integrity: PASS');
    return finalizeCapturedScript("hashPhysicalRecordCount", _logs);
  })(_imp1_performance);
}

// Export streaming sha256
export async function exportStreamingSha256Checks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const source=readFileSync(process.argv.slice(2).find(a=>!a.startsWith('--'))||'index.html','utf8');
const exportState=extractBetween(source,'const exportTransfers=', 'function hashPartDependencies');
const exportBlock=extractBetween(source,'async function frameExportBlobDigest(','const observeReplicaResources =');
const setup=new Function('env',`
 ${exportState}
 const {active,tools,runtime,FrameWasmCore}=env,crypto=env.crypto,URL=env.URL,document=env.document,
  performance=env.clock,setTimeout=env.yieldTimer,sceneFileName='source.hash',
  encodeBase64=bytes=>Buffer.from(bytes).toString('base64'),register=(name,run)=>tools.set(name,run),refs=ids=>ids,
  fail=(code,message)=>{throw Object.assign(new Error(message),{code});},
  saveHash=()=>active('hash'),saveSTL=()=>active('stl'),savePLY=()=>active('ply'),saveVTK=()=>active('vtk'),
  save3MF=()=>active('3mf'),saveGLB=()=>active('glb'),exportPartHash=ids=>active('part:'+ids.join(',')),
  frameSaveBoundFile=(...a)=>{runtime.bound.push(a);return {bound:true};};
 ${exportBlock}
 register('scene.export',exportAsset);
 register('scene.export.read',runExportRead);
 register('scene.export.release',runExportRelease);
 register('scene.saveAs',runSceneSaveAs);
 return {frameExportBlobDigest,exportTransfers};
`);
let ticks=0,uuids=0;
const env={runtime:{bound:[],clicks:[],yields:0,created:0,released:[],serializer:[],clickError:null},FrameWasmCore:frameWasm,tools:new Map(),
 active:name=>{env.runtime.serializer.push(name);return env.blob;},
 clock:{now:()=>ticks+=20},yieldTimer:cb=>{env.runtime.yields++;queueMicrotask(cb);},
 crypto:{subtle:webcrypto.subtle,randomUUID:()=>String(uuids++)},
 URL:{createObjectURL:()=> 'blob:mock-'+(++env.runtime.created),revokeObjectURL:url=>env.runtime.released.push(url)},
 document:{createElement:type=>{assert.equal(type,'a');return {click(){if(env.runtime.clickError)throw env.runtime.clickError;env.runtime.clicks.push([this.href,this.download]);}};}}
};
const {frameExportBlobDigest,exportTransfers}=setup(env),run=(name,args,context)=>env.tools.get(name)(args,null,context);
const sha=bytes=>createHash('sha256').update(bytes).digest('hex'),bytes=v=>Buffer.from(v);
const vectors=[
 ['', 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855'],
 ['abc','ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad'],
 ['abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq','248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1'],
 ['a'.repeat(1000000),'cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0']
];
for(const [msg,digest] of vectors){
 const h=frameWasm.sha256(),data=bytes(msg);
 for(let at=0;at<data.length;){const end=Math.min(data.length,at+(at%123)+1);h.update(data.subarray(at,end));at=end;}
 assert.equal(h.hex(),digest);assert.equal(h.hex(),digest);assert.throws(()=>h.update(bytes('x')),/finalized/);
}
const MiB=1024*1024;
let seed=402823;
const rnd=()=>seed=(Math.imul(seed,1664525)+1013904223)>>>0;
for(const length of [0,1,55,56,57,63,64,65,119,120,127,128,129,511,512,513,65535,65536,65537]){
 const allocation=Buffer.from(Array.from({length:length+9},()=>rnd()>>>24)),input=allocation.subarray(3,3+length),expected=sha(input);
 for(const step of [1,7,55,56,63,64,65,777,0]){
  const h=frameWasm.sha256();
  for(let at=0;at<input.length;){
   const n=step||(rnd()%150)+1;h.update(input.subarray(at,at+n));h.update(new Uint8Array());at+=n;
  }
  assert.equal(h.hex(),expected,`SHA parity on length ${length}, step ${step}`);
 }
}

const table=Buffer.from(Array.from({length:4096},()=>rnd()>>>24));
function pattern(start,end){
 const result=Buffer.allocUnsafe(end-start);
 let x=0,phase=start%table.length;
 while(x<result.length){const n=Math.min(table.length-phase,result.length-x);table.copy(result,x,phase,phase+n);x+=n;phase=0;}
 return result;
}
class GuardedBlob{
 constructor(size,{inline=false,onSlice=()=>{},shorten=false}={}){
  this.size=size;this.inline=inline;this.onSlice=onSlice;this.shorten=shorten;this.reads=[];this.whole=0;this.inflight=0;this.peak=0;
 }
 async arrayBuffer(){
  this.whole++;
  assert.ok(this.inline,'Non-inline export must never call Blob.arrayBuffer on the source');
  return Uint8Array.from(pattern(0,this.size)).buffer;
 }
 slice(at,end){
  assert.ok(end-at<=MiB,`Requested oversized chunk ${end-at}`);
  assert.ok(at>=0&&end>=at&&end<=this.size);
  return {arrayBuffer:async()=>{
   this.reads.push([at,end]);this.inflight++;this.peak=Math.max(this.peak,this.inflight);
   try{await Promise.resolve();this.onSlice(this.reads.length);return Uint8Array.from(pattern(at,this.shorten?Math.max(at,end-1):end)).buffer;}
   finally{this.inflight--;}
  }};
 }
}
function incrementalExpected(size){const h=createHash('sha256');for(let a=0;a<size;a+=MiB)h.update(pattern(a,Math.min(size,a+MiB)));return h.digest('hex');}
for(const format of ['hash','stl','ply','vtk','3mf','glb']){
 const blob=env.blob=new GuardedBlob(format==='hash'?0:191);
 const a=await run('scene.export',{format});
 assert.deepEqual(a,{name:'source.'+format,format,bytes:blob.size,sha256:incrementalExpected(blob.size)});
 assert.equal(blob.whole,0);assert.equal(env.runtime.serializer.at(-1),format);
}
const large=env.blob=new GuardedBlob(17*MiB+57);
const receipt=await run('scene.saveAs',{ids:['owner'],name:'single.hash'});
assert.equal(env.runtime.serializer.at(-1),'part:owner');
assert.deepEqual(receipt,{name:'single.hash',format:'hash',bytes:large.size,sha256:incrementalExpected(large.size),
 transfer:{id:'0',url:'blob:mock-1',chunkBytes:MiB}});
assert.equal(large.whole,0);assert.equal(large.peak,1);assert.equal(large.reads.length,18);assert.ok(env.runtime.yields>0);
for(const [[at,end],i]of large.reads.map((v,i)=>[v,i]))assert.deepEqual([at,end],[i*MiB,Math.min((i+1)*MiB,large.size)]);
env.blob=new GuardedBlob(MiB);
const concurrent=await run('scene.export',{transfer:true});
assert.equal(exportTransfers.size,2);
assert.notEqual(concurrent.transfer.id,receipt.transfer.id);
assert.equal(concurrent.sha256,incrementalExpected(MiB));
assert.deepEqual(await run('scene.export.release',{id:concurrent.transfer.id}),{released:true});
assert.equal(exportTransfers.size,1);
const readHash=createHash('sha256');let at=0,count=0;
do{
 const r=await run('scene.export.read',{id:receipt.transfer.id,offset:at}),data=Buffer.from(r.base64,'base64');
 assert.equal(r.offset,at);assert.equal(r.bytes,data.length);assert.equal(r.nextOffset,at+data.length);assert.equal(r.totalBytes,large.size);
 readHash.update(data);count+=r.bytes;at=r.nextOffset;if(r.eof)break;
}while(true);
assert.equal(count,receipt.bytes);assert.equal(readHash.digest('hex'),receipt.sha256);
assert.deepEqual(await run('scene.export.read',{id:receipt.transfer.id,offset:at}),{id:'0',offset:at,nextOffset:at,bytes:0,totalBytes:at,eof:true,base64:''});
assert.deepEqual(await run('scene.export.release',{id:receipt.transfer.id}),{released:true});
assert.deepEqual(await run('scene.export.release',{id:receipt.transfer.id}),{released:false});
await assert.rejects(run('scene.export.read',{id:receipt.transfer.id}),{code:'NOT_FOUND'});
assert.deepEqual(env.runtime.released,['blob:mock-2','blob:mock-1']);assert.equal(exportTransfers.size,0);

const legacy=env.blob=new GuardedBlob(16*MiB+65,{inline:true});
const inline=await run('scene.export',{includeData:true});
assert.equal(legacy.whole,1);assert.deepEqual(legacy.reads,[]);
assert.equal(Buffer.from(inline.base64,'base64').length,legacy.size);assert.equal(inline.sha256,incrementalExpected(legacy.size));
assert.equal(sha(Buffer.from(inline.base64,'base64')),inline.sha256);
env.blob=new GuardedBlob(513);
const download=await run('scene.export',{download:true,transfer:true});
assert.equal(download.downloadRequested,true);assert.equal(download.transfer.chunkBytes,MiB);
assert.deepEqual(env.runtime.clicks,[[download.transfer.url,'source.hash']]);
await run('scene.export.release',{id:download.transfer.id});
env.runtime.clickError=new Error('Browser refused download');
await assert.rejects(run('scene.export',{download:true,transfer:true}),/refused download/);
assert.equal(exportTransfers.size,0);assert.equal(env.runtime.released.length,4);env.runtime.clickError=null;

const created=env.runtime.created,abort=new AbortController();
const interrupted=env.blob=new GuardedBlob(4*MiB,{onSlice:n=>{if(n===2)abort.abort();}});
await assert.rejects(run('scene.saveAs',{name:'cancel.hash'},{signal:abort.signal}),{name:'AbortError'});
assert.equal(interrupted.reads.length,2);assert.equal(env.runtime.created,created);assert.equal(exportTransfers.size,0);
env.blob=new GuardedBlob(3*MiB,{shorten:true});
await assert.rejects(run('scene.export',{transfer:true}),/unexpected byte length/);
assert.equal(env.runtime.created,created);
env.blob=new GuardedBlob(513);
await assert.rejects(run('scene.export',{transfer:true},{sessionGuard:()=>{throw Error('Workspace changed');}}),/Workspace changed/);
assert.equal(env.runtime.created,created);
assert.deepEqual(await run('scene.saveAs',{path:'authorized.hash',createOnly:true},{signal:abort.signal}),{bound:true});
assert.deepEqual(env.runtime.bound,[['authorized.hash',undefined,{createOnly:true}]],'Do not change the bound-file stream path');
const real=new Blob([bytes('a'),bytes('bc')]);assert.equal(await frameExportBlobDigest(real,()=>{}),vectors[1][1]);

if(process.argv.includes('--wide')){
 // Cross the SHA-256 low 32-bit length word without storing a 512 MiB Blob.
 const wide=new GuardedBlob(512*MiB+1);
 assert.equal(await frameExportBlobDigest(wide,()=>{}),incrementalExpected(wide.size));
 assert.equal(wide.whole,0);assert.equal(wide.peak,1);assert.equal(wide.reads.length,513);
}
console.log('SHA-256 vectors, chunk boundaries, unchanged export receipts, >16 MiB without a whole read, cancellation and transfer cleanup pass.');
    return finalizeCapturedScript("exportStreamingSha256", _logs, _exitCode);
  })();
}

function shapeHistoryDriver(html,FrameHash,frameWasm,owners,instrument={}) {
 const code=extractBetween(html,'function frameShapeTypeId(type) {','function framePublishShapes(owners) {')+
  extractBetween(html,'function frameApplySessionEvictions(evicted){','function frameLastUiLeaseSnapshot(){')+
  extractBetween(html,'function controlPayload(id) {','async function call(name, args = {}, bridgeGuard')+
  extractBetween(html,'function measureMetadataBytes(action){','function reserveArchiveBytes(')+
  extractBetween(html,'function checkpoint(before) {','function restore(value, heldAnimation = null) {');
 return Function('FrameHash','globalThis','nodes','structuredClone',`
   const byHash=new Map(nodes.map(n=>[n.nativeHash,n])),frameNodeByHash=id=>byHash.get(id);
   const frameChangedMaterials=new Set(),FrameAuthorData={changed(){}};
   const frameHostLeases=new Map(),frameHistoryPins=new Set(),frameHierarchySnapshots=new WeakSet();
   const frameHistoryBudget={uiSlot:192},frameRetainedUiBytes=()=>0,FramePluginRecords={bytes:()=>0,collect(){}};
   const window={},frameTrimHistory=()=>{},renderAttributes=()=>{},framePublishShapes=()=>{};
   const frameBatchContext=null,frameBatchDepth=0;
   const renderer=null,undoReservedBytes=0;
   let frameUITransaction=0,frameLastHistorySerial=0,undoBytes=0;
   ${code}
   const live=(kind,hash)=>{const n=frameNodeByHash(hash);return n&&{exists:true,type:frameShapeTypeId(n.type),name:n.name};};
   const write=(bytes,undo)=>framePublishHistoryBatch(globalThis.frameWasm.replayHistoryBatch(bytes,live,undo));
   return {commit:action=>commit(action,false,{shapes:nodes}),capture:()=>frameCaptureShapeDelta(nodes),
     pack:framePackShapeDelta,restore:saved=>frameRestoreShapeCapture(saved,nodes),write,
     local:blob=>{
       const action={transformBatch:blob};
       return commitHostMetadataLease(2,action,measureMetadataBytes(action),'Transform');
     },
     last:()=>Array.from(frameHostLeases.values()).at(-1),leases:frameHostLeases,
     record:frameSessionHistory,sample:recordControlSample};
 `)(FrameHash,{frameWasm},owners,instrument.clone||structuredClone);
}
function shapeHistorySpline(count,t,id) {
 const vertices={},segments={},sequence={id:'q1',closed:false,first:'v0',segments:[]};
 for(let i=0;i<=count;i++) {
  const a='v'+i,b='v'+(i+1),s='s'+i,theta=(i+t+id)*.163;
  vertices[a]=[i*2+1.22,Math.sin(theta)*.3,Math.cos(theta)*.17];
  if(i<count){
   segments[s]={a,b,ha:[i*2+1.917,Math.sin(theta+.02)*.34,Math.cos(theta+.02)*.14],
     hb:[i*2+2.7,Math.sin(theta+.12)*.31,Math.cos(theta+.12)*.16],sequence:'q1',soft:!!(i%2)};
   sequence.segments.push(s);
  }
 }
 return {version:2,next:count*2+2,vertices,segments,sequences:[sequence],freeHandles:{},approximation:{angle:10}};
}
function shapeHistoryOwners(n,segments=64,t=0) {
 return Array.from({length:n},(_,i)=>({id:i+1,nativeHash:(1000000+i).toString(16).padStart(32,'0'),name:'Path '+(i+1),type:'spline',
  params:{'angle approximation':10},splineData:shapeHistorySpline(segments,t,i)}));
}
export async function hashShapeHistoryChecks() {
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
  const core=await freshBrowserCore();
  let cloned=0,opened=0;
  const rows=shapeHistoryOwners(15,64);
  const shared=[1,-0,.125],view=new Float64Array([123,4.125,-0,99]).subarray(1,3);
  rows[0].params.old='remove';rows[0].params.saved=undefined;
  rows[0].splineData.extra={first:shared,second:shared,view};
  rows[1].splineData.extra={'中🌿':'\ud800','\udfff':'kept'};
  const h=shapeHistoryDriver(html,{...H,openSnapshot(...args){opened++;return H.openSnapshot(...args);}},
    core,rows,{clone(v){cloned++;return structuredClone(v);}});
  const saved=h.capture();
  rows[0].splineData.extra.first[0]=9;
  h.restore(saved);
  const restored=rows[0].splineData.extra;
  assert.equal(restored.first,restored.second);
  assert.equal(restored.first[0],1);assert.ok(Object.is(restored.first[1],-0));
  assert.notEqual(restored.first,shared);
  cloned=0;
  const before=FrameValue.encode(rows);
  function edit(t) {
    h.commit(()=>{
      for(let i=0;i<rows.length;i++){
        rows[i].splineData=shapeHistorySpline(64,t,i);
        rows[i].params['angle approximation']=t+.125;
      }
      delete rows[0].params.old;
      rows[0].params.typed=new Uint16Array([t,65535]);
    });
  }
  const lease=()=>{
    const x=h.last();
    assert.equal(x.uiBytes,x.uiSnapshot.byteLength+192);
    return {id:x.id,bytes:H.openSnapshot(x.uiSnapshot).historyBatch};
  };
  edit(1);const first=lease();
  assert.equal(opened,0);assert.equal(cloned,0);
  const middle=FrameValue.encode(rows);
  h.sample(41,first.id);
  edit(2);const last=lease(),end=FrameValue.encode(rows);
  h.sample(41,last.id);
  assert.equal(h.leases.size,1);
  assert.equal(opened,0);
  const combined=lease().bytes;
  h.write(combined,true);
  assert.deepEqual(FrameValue.encode(rows),before);
  assert.equal(Object.hasOwn(rows[0].params,'saved'),true);
  assert.equal(Object.hasOwn(rows[0].params,'typed'),false);
  assert.deepEqual(rows[0].splineData.extra.view,new Float64Array([4.125,-0]));
  assert.notEqual(rows[0].splineData.extra.view.buffer,view.buffer);
  h.write(first.bytes,false);
  assert.deepEqual(FrameValue.encode(rows),middle);
  h.write(last.bytes,false);
  assert.deepEqual(FrameValue.encode(rows),end);
  h.write(combined,true);h.write(combined,false);
  assert.deepEqual(FrameValue.encode(rows),end);
  const stable=h.last();
  h.commit(()=>{});assert.equal(h.last(),stable);
  h.commit(()=>{delete rows[0].splineData;rows[0].name='Renamed';});
  const removed=lease();
  h.write(removed.bytes,true);
  assert.deepEqual(FrameValue.encode(rows),end);
  h.write(removed.bytes,false);
  assert.equal(Object.hasOwn(rows[0],'splineData'),false);
  assert.equal(rows[0].name,'Renamed');
  rows[0].name='Different';
  assert.throws(()=>h.write(removed.bytes,true),{code:'HISTORY_CONFLICT'});
  const capture=h.capture();
  rows[1].type='cube';
  assert.throws(()=>h.pack(capture),{code:'HISTORY_CONFLICT'});
  return {pass:true,checks:['Preview rollback preserves aliases and signed zero',
    'Scene Control folds two 15-owner spline updates with exact ordered and typed Undo/Redo',
    'No-op, field and spline removal, name and owner conflicts']};
}

export async function hashControlHistoryChecks() {
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
  const core=await freshBrowserCore(),owners=shapeHistoryOwners(2,2);
  const [cage,solid]=owners;
  solid.type='extrude';delete solid.splineData;
  const h=shapeHistoryDriver(html,H,core,owners), op=h.record;
  const matrix=t=>new Float64Array([1,0,0,0,1,0,0,0,1,t,0,0]);
  const locals=new Map();
  const shape=(t,wide=0)=>{
    cage.params={angle:t};cage.splineData={n:t,text:'x'.repeat(wide)};
    solid.name='Solid '+t;solid.params={offset:-t};
  };
  function reset(){
    op(8);op(0,{exactHostLeaseBytes:true});shape(0);
    for(const row of owners)locals.set(row.nativeHash,matrix(0));
  }
  function local(row,t){
    const owner=row.nativeHash,beforeLocal=locals.get(owner),afterLocal=matrix(t);
    const blob=core.planTransformBatch([{owner,mask:1,beforeLocal,afterLocal}]);
    if(blob)assert.ok(h.local(blob));
    locals.set(owner,afterLocal);
  }
  function event(fn,{gesture=7,atomic=false}={}){
    const first=op(2).lastSerial+1;
    if(atomic)assert.ok(op(17,{calls:2}).value);
    fn();
    if(atomic)assert.ok(op(18).committed);
    h.sample(gesture,first);
  }
  function check(depth,count,redo=0){
    const st=op(2);
    assert.deepEqual([st.undoDepth,st.redoDepth,h.leases.size],[depth,redo,count]);
    const all=[...op(22,{branchKind:1}).rows,...op(22,{branchKind:0}).rows];
    assert.equal(all.length,count);
    let actual=0,ui=0;
    for(const row of all){
      const lease=h.leases.get(row.leaseId);
      assert.equal(row.approxBytes,lease.bytes);
      if(lease.kind===1){
        assert.equal(row.uiBytes,lease.uiSnapshot.byteLength+192);
        ui+=row.uiBytes;
      }
      actual+=lease.bytes;
    }
    assert.deepEqual([st.historyBytes,st.uiBytes],[actual,ui]);
  }
  function replay(back,rollback=false){
    let step=rollback?op(19):op(12,{isUndo:back});
    assert.equal(step.kind,2);
    while(step.kind===2){
      const lease=h.leases.get(step.lease.leaseId);
      if(lease.kind===1)h.write(H.openSnapshot(lease.uiSnapshot).historyBatch,step.isUndo);
      else {
        const tx=core.replayTransformBatch(lease.metadata.transformBatch,id=>({local:locals.get(id)}),step.isUndo);
        for(const edit of tx.edits)locals.set(edit.hash,edit.local);
      }
      step=op(13,{hostOk:true});
    }
    assert.equal(step.kind,1);
  }
  function verify(t){
    assert.equal(cage.splineData.n,t);
    assert.equal(solid.name,'Solid '+t);
    assert.ok(Object.is(solid.params.offset,-t));
    assert.deepEqual(locals.get(cage.nativeHash),matrix(t));
  }
  const pose=(t,wide=0)=>{h.commit(()=>shape(t,wide));local(cage,t);};
  for(const atomic of [false,true]){
    reset();
    for(let i=1;i<=4;i++){
      event(()=>pose(i,i%2?0:20000),{atomic});check(1,2);
    }
    replay(true);verify(0);check(0,2,1);
    replay(false);verify(4);check(1,2);
    event(()=>pose(5));check(2,4); // replay is a barrier even with the same gesture ID
    replay(true);verify(4);
    event(()=>{});check(1,4,1);
    assert.ok(op(17,{calls:2}).value);
    assert.equal(op(17,{calls:2}).value,false);
    event(()=>pose(7)); // pending inverses cannot join the live gesture
    replay(true,true);verify(4);check(1,4,1);
    replay(false);verify(5);
  }
  reset();
  for(let i=1;i<=5;i++){
    event(()=>pose(i),{atomic:true});
    if(i>1)check(1,5); // the next follower has not arrived yet
    event(()=>local(solid,-i));check(1,3);
  }
  replay(true);verify(0);assert.deepEqual(locals.get(solid.nativeHash),matrix(0));
  replay(false);verify(5);assert.deepEqual(locals.get(solid.nativeHash),matrix(-5));
  reset();
  event(()=>pose(1));event(()=>pose(0));check(0,0);
  assert.equal(op(12,{isUndo:true}).kind,0);assert.equal(op(12,{isUndo:false}).kind,0);
  event(()=>pose(1));h.commit(()=>shape(2));event(()=>pose(3));check(3,5);
  replay(true);assert.equal(cage.splineData.n,2);assert.deepEqual(locals.get(cage.nativeHash),matrix(1));
  reset();
  // An overlap within one period is order-sensitive. Preserve each inverse.
  for(let t=0;t<3;t++)event(()=>{local(cage,2*t+1);local(cage,2*t+2);});
  check(1,6);replay(true);assert.deepEqual(locals.get(cage.nativeHash),matrix(0));
  replay(false);assert.deepEqual(locals.get(cage.nativeHash),matrix(6));
  reset();
  event(()=>pose(1));event(()=>pose(2),{gesture:8});check(2,4);
  return {pass:true,checks:['Atomic and non-atomic mixed batches, partial followers, exact lease bytes',
    'Return to origin, interrupted gestures, nested cancellation and ordered Undo/Redo']};
}

function hashValueWireChecks() {
  const pack = FrameValue.encode, read = FrameValue.decode;
  const checks = [];
  function exact(value,bytes) {
    const wire=Uint8Array.from(bytes);
    assert.deepEqual(pack(value),wire);
    assert.deepEqual(read(wire),value);
  }
  exact([0,-1,2147483647,-2147483648],[14,4,0,1,254,255,255,255,15,255,255,255,255,15]);
  exact(Number.MAX_SAFE_INTEGER,[4,255,255,255,255,255,255,255,15]);
  exact({x:['x','\ud800']},[10,1,7,1,120,9,2,8,0,12,1,0,216]);
  exact('x😀Ж',[7,7,120,240,159,152,128,208,150]);
  exact('id🌿\ud800',[12,5,105,0,100,0,60,216,63,223,0,216]);
  for(const text of ['α'.repeat(16384),'v'.repeat(1015)+'🌿'.repeat(8192)+'\u0000',
      '\ufeff材料Сфера','\udfff'.repeat(1029),'a'.repeat(2048)+'\ud800']){
    const sample={[text]:[text,'plain',text]};
    assert.deepEqual(read(pack(sample)),sample);
  }
  checks.push('UTF-8 growth, repeated field names, pairs and isolated UTF-16 code units');
  assert.deepEqual(read(pack([1,,3])),[1,undefined,3]);
  assert.deepEqual(read(pack([-0,0.25,1])),[-0,0.25,1]);
  checks.push('Vector kinds, safe integers, interned strings, lone surrogates and absent array entries');
  const arrays=[Uint8Array,Int8Array,Uint16Array,Int16Array,Uint32Array,Int32Array,Float32Array,Float64Array,Uint8ClampedArray];
  for(const [kind,ArrayType] of arrays.entries()){
    const source=new ArrayType([1,2,3]);
    const record=pack(source);
    assert.deepEqual([...record.subarray(0,3)],[11,kind,source.byteLength]);
    const larger=Buffer.alloc(record.byteLength+2,255);
    larger.set(record,1);
    const target=read(larger.subarray(1,-1));
    larger.fill(0);
    assert.deepEqual(target,source);
    checks.push('Exact subview and independent typed payload '+ArrayType.name);
  }
  for(const bytes of [[4,128,0],[5,128,128,128,128,128,128,128,16],
      [11,9,0],[11,6,1,0],[8,0],[10,1,1,0,0],[14,1,128,128,128,128,16],
      [9,2,9,2,0,0],[10,2,7,1,97,0,8,0,1],[12,2,0,0],[7,1,192],[13,1,1],[0,0]]){
    assert.throws(()=>read(Uint8Array.from(bytes)));
    checks.push('Reject invalid packet '+bytes.join(','));
  }
  return {pass:true,checks};
}

export const hashCpuStages = [
  {id: "hashValueWire", run: hashValueWireChecks},
  {id: "hashShapeHistory", run: hashShapeHistoryChecks},
  {id: "hashControlHistory", run: hashControlHistoryChecks},
  {id: "hashNativeState", run: hashNativeStateChecks},
  {id: "hashBulkReader", run: hashBulkReaderChecks},
  {id: "hashBinaryContract", run: hashBinaryContractChecks},
  {id: "hashSaveStreaming", run: hashSaveStreamingChecks},
  {id: "hashParentMembership", run: hashParentMembershipChecks},
  {id: "hashBestEffort", run: hashBestEffortChecks},
  {id: "hashDocsLifecycle", run: hashDocsLifecycleChecks},
  {id: "hashPhysicalRecordCount", run: hashPhysicalRecordCountChecks},
  {id: "exportStreamingSha256", run: exportStreamingSha256Checks},
];

export const hashCpuChecks = (options = {}) => runCPUSuite("hash-cpu", hashCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("hash-cpu", hashCpuStages, {cli: true, reportFile: "hash-cpu.json"}));
}
