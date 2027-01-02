import {zooFixture} from './scenes/zoo-fixture.mjs';
import {isMainModule, runCPUSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readFile, writeFile, mkdir} from "node:fs/promises";
import {webcrypto, createHash} from "node:crypto";
import {extractBetween, extractFunction, extractStatement, replaceCode, hasCode, extractValue, countCode, extractScript, findCode} from "./source-extract.mjs";
import {panelCage, beamCage} from "./scenes/generate-engineering-zoo.mjs";
import {H, keySource} from "./hash-codec-fixture.mjs";
import vm from "node:vm";
import {buildZooScene, gridCage, ringCage} from "./scenes/generate-zoo-10k.mjs";
import {loadActualBrowserFrameWasmCore} from "./wasm-browser-core.mjs";

function actualSyncSource(html){
  return [
    extractFunction(html,'retainBorrowed'),extractFunction(html,'ensureReplicaFlags'),extractFunction(html,'setFaceBase'),
    extractBetween(html,'const frameReplicaArrayMax=','const frameReplicaFeatureLayouts='),
    extractBetween(html,'let replicaAuthoringIndexCache=null;','function syncNativeObjects(')
  ].join('\n');
}

// HASH address cache
export async function hashAddressCacheChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const maps=[];let watching=false,lookups=0,longKeys=0;
class ObservedMap extends Map{constructor(...args){super(...args);maps.push(this);}get(key){if(watching){lookups++;if(typeof key==='string'&&key.length>32)longKeys++;}return super.get(key);}}
const H=Function('crypto','Map',extractBetween(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+';return createFrameHashCodec();')(webcrypto,ObservedMap),checks=[];
const check=(name,fn)=>{fn();checks.push({name,pass:true});},id=n=>n.toString(16).padStart(32,'0');
const oracle=(a,b)=>Array.from({length:32},(_,i)=>(parseInt(a[i],16)^parseInt(b[i],16)).toString(16)).join('');
check('Address results preserve exact native XOR identity for field names and explicit field IDs',()=>{for(let i=0;i<1000;i++)for(const field of ['matrix','pivot','name','parent','type','spline']){const owner=id(i+1),expected=oracle(owner,H.K[field]);assert.equal(H.address(owner,field),expected);assert.equal(H.address(owner,H.K[field]),expected);}});
check('Warm field lookups reuse owner and field keys without constructing compound address keys',()=>{const owner=id(1);H.address(owner,'matrix');watching=true;for(let i=0;i<10000;i++)assert.equal(H.address(owner,'matrix'),oracle(owner,H.K.matrix));watching=false;assert.equal(longKeys,0);assert.equal(lookups,20000);});
check('Invalid owner and field identities reject without entering the cache',()=>{for(const owner of ['',null,'ABC',id(0).toUpperCase()+'0',{}])assert.throws(()=>H.address(owner,'matrix'),/Invalid HASH identifier/);for(const field of ['unknown','',null,{}])assert.throws(()=>H.address(id(99999),field),/Invalid HASH identifier/);});
check('FIFO eviction bounds 140000 distinct owners and recreates retired owner rows exactly',()=>{
 for(let i=1;i<=140000;i++)H.address(id(i),'matrix');
 const owners=maps.find(map=>map.size===131072&&map.values().next().value instanceof Map);
 assert(owners);assert(!owners.has(id(1)));
 assert.equal(H.address(id(1),'matrix'),oracle(id(1),H.K.matrix));
 assert.equal(owners.size,131072);assert(owners.has(id(1)));
 for(const [key,row] of owners){assert.equal(row.size,1);assert.equal(row.get(H.K.matrix),oracle(key,H.K.matrix));}
});
check('Owner eviction during a new field lookup publishes the new row and keeps remaining fields reachable',()=>{
 const owner=id(999999);H.address(owner,'matrix');for(let i=140001;i<271073;i++)H.address(id(i),'matrix');assert.equal(H.address(owner,'pivot'),oracle(owner,H.K.pivot));assert.equal(H.address(owner,'matrix'),oracle(owner,H.K.matrix));assert.equal(H.address(owner,'pivot'),oracle(owner,H.K.pivot));
});
check('Scoped address calculation reuses exact known masks and validates arbitrary declared field IDs',()=>{
 const fields=['type','name','parent','flags','matrix','pivot','parameters','spline','tags','positions','indices','projection','light',id(281732)];
 const ids=Array.from({length:1000},(_,i)=>id(i*104729+1)),address=H.addresses(ids);
 for(const [i,owner] of ids.entries())for(const field of fields){
   const key=H.K[field]||field;
   assert.equal(address(i,field),oracle(owner,key));assert.equal(address(i,key),oracle(owner,key));
 }
 for(const bad of ['',null,'u'.repeat(32),'A'.repeat(32),id(0)+'0']){
   assert.throws(()=>H.addresses([bad])(0,'matrix'),/Invalid HASH identifier/);
   assert.throws(()=>address(0,bad),/Invalid HASH identifier/);
 }
});
const report={pass:true,checks,indexSHA256:createHash('sha256').update(html).digest('hex')};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/hash-address-cache.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("hashAddressCache", _logs);
  })();
}

// HASH identifier codec
export async function hashIdentifierCodecChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Source-executed identifier hot path; persisted HASH bytes remain identical.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),source=extractBetween(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();');
const H=Function(source+';return createFrameHashCodec();')(),checks=[];
H.attachWasm(await loadActualBrowserFrameWasmCore());
const check=async(name,fn)=>{await fn();checks.push({name,pass:true});},oldBytes=id=>Uint8Array.from({length:16},(_,i)=>parseInt(id.slice(i*2,i*2+2),16)),oldHex=bytes=>Array.from(bytes,b=>b.toString(16).padStart(2,'0')).join('');
await check('Every byte and10000 mixed lowercase identifiers preserve the native hexadecimal representation',()=>{assert.equal(H.hex(Uint8Array.from({length:256},(_,i)=>i)),oldHex(Uint8Array.from({length:256},(_,i)=>i)));for(let i=0;i<10000;i++){const id=(Math.imul(i+1,31312813)>>>0).toString(16).padStart(8,'0').repeat(4);assert.deepEqual(H.idBytes(id),oldBytes(id));assert.equal(H.hex(H.idBytes(id)),id);}assert.equal(H.hex(new Uint8Array()),'');});
await check('Invalid types, uppercase, whitespace, nonhex and wrong lengths keep exact rejection',()=>{for(const id of [null,undefined,0,{},new String('0'.repeat(32)),'','0'.repeat(31),'0'.repeat(33),'A'.repeat(32),'g'.repeat(32),'0'.repeat(31)+'\n',' '.repeat(32),'１'.repeat(32)])assert.throws(()=>H.idBytes(id),/^Error: Invalid HASH identifier$/);});
await check('Real HASH headers and record payloads retain their exact on-disk bytes',async()=>{
 const hashes=['c66b9a2f778978227f40f40fcf594fb5797aa81a878779433cafd3b409fef9c4',
   'd677ed7f1a1204791d3f0bb816d3f192464c1d2334433d284547871751edf388','a7fffb6c3fd4999163f27695a3e08ad13ceb943a94ac087cf23b9d45f7233e3c'];
 const rows=[{id:H.K.all,type:H.T.ids,value:[H.K.matrix,H.K.spline,H.K.all]},{id:H.K.parameters,type:H.T.value,value:{x:-0,unicode:'Ковш 🚜',path:['panel','hose'],nested:{size:12.5}}},{id:H.K.name,type:H.T.text,value:'Engineering workload'}];
 for(const [i,record] of rows.entries()){
   const {blob}=await H.pack(record);
   assert.equal(createHash('sha256').update(new Uint8Array(await blob.arrayBuffer())).digest('hex'),hashes[i]);
   const index=await H.index(blob);
   assert.deepEqual(await H.read(blob,index.get(record.id)),record.value);
 }
});
const report={pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/hash-identifier-codec.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report));
    return finalizeCapturedScript("hashIdentifierCodec", _logs);
  })();
}

// Exercise the shipped adapter. The two digests below are from the original
// records before the move to C++, independent of the reader under test.
export async function splineCodecTextCacheChecks(){
  const core=await loadActualBrowserFrameWasmCore(),{encodeSplineShape:encode,decodeSplineShape:decode}=core;
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],details=[];
  async function check(name,fn){await fn();checks.push({name,pass:true});}
  await check('Every SLP1 type has its stable wire ID and independent decode',()=>{
    const types=['spline','square','circle','polyhedron','text','helix','gear','pulley','spline_patch',
      'extrude','sweep','lathe','boolean','cube','cylinder','tube','sphere','capsule','nut','washer','bolt',
      'render','instance','cloner','symmetry','target','unite'];
    for(const [id,type] of types.entries()){
      const bytes=Uint8Array.of(83,76,80,49,id,0,0,0);
      assert.deepEqual(decode(bytes),{type,params:{}});
      assert.deepEqual(encode({type,params:core.creationCatalog().byKey.get(type).hashDefaults}),bytes);
    }
    for(const bytes of [Uint8Array.of(0,1,2,3),Uint8Array.of(83,76,80,49,255)])
      assert.throws(()=>decode(bytes),e=>e.frameUnsupportedSpline===true);
    for(const bytes of [Uint8Array.of(83,76,80),Uint8Array.of(83,76,80,49),Uint8Array.of(83,76,80,49,0,0,0,1)])
      assert.throws(()=>decode(bytes),e=>!e.frameUnsupportedSpline);
  });
  await check('Distinct complex cages preserve exact SLP1 bytes',()=>{
    const hash=createHash('sha256');
    for(let i=0;i<128;i++){
      const shape={type:'spline',params:{'angle approximation':14},data:i%2?panelCage(i):beamCage(i)};
      const bytes=encode(shape);
      hash.update(bytes);
      assert.deepEqual(encode(decode(bytes.slice())),bytes);
    }
    assert.equal(hash.digest('hex'),'a6d86a68901cf2f04ed970c4365dbed2fe1a1cc61ee482d39e001fa663e2a69a');
  });
  await check('Large cages mix ASCII and Unicode IDs without retaining a WASM view',()=>{
    const data=panelCage(1);
    for(let i=0;i<4100;i++)data.vertices['extra:'+i]=[i,1,-1];
    for(const id of ['a'.repeat(254)+'é','prefix:曲面🚜','broken:\ud800','x'.repeat(257)])data.vertices[id]=[4,5,6];
    const bytes=encode({type:'spline',params:{},data});
    assert.equal(createHash('sha256').update(bytes).digest('hex'),'09b75ecddd2f0594588b8481704872795857f2ac62693cd78f67c34d1257856c');
    const prefix=new Uint8Array(bytes.length+3);
    prefix.set(bytes,3);
    const shape=decode(prefix.subarray(3));
    assert.ok(Object.hasOwn(shape.data.vertices,'broken:\ufffd'));
    assert.deepEqual(encode(shape),bytes);
  });
  await check('Hardware retains unknown imported family and size labels, ignoring non-string labels',()=>{
    for(const type of ['nut','washer','bolt'])for(const key of ['type','size']){
      for(const label of ['DIN 7985','M3×17','未登録','']){
        const bytes=encode({type,params:{[key]:label}}),record=decode(bytes.slice());
        assert.equal(record.params[key]??core.creationCatalog().byKey.get(type).hashDefaults[key],label);
        assert.deepEqual(encode(record),bytes);
      }
      for(const invalid of [true,10]){
        const bytes=encode({type,params:{[key]:invalid}});
        assert.ok(!Object.hasOwn(decode(bytes.slice()).params,key));
      }
    }
  });
  await check('Unicode, BOM and surrogate replacement preserve TextEncoder semantics',()=>{
    const te=new TextEncoder();
    for(const object of ['\ufeff\u0424\u0440\u0435\u0439\u043c \ud83d\ude9c','\ud800x\udfff','c63:v180','ha','object']){
      const bytes=encode({type:'instance',params:{object}});
      assert.deepEqual(bytes.subarray(18,-1),te.encode(object));
    }
  });
  await check('Coordinate, parameter and ID edits stay live and returned records stay independent',()=>{
    const shape={type:'spline',params:{'angle approximation':14},data:panelCage(3)},initial=encode(shape),saved=initial.slice();
    initial.fill(0);assert.deepEqual(encode(shape),saved);
    shape.data.vertices.v0[0]+=.125;assert.notDeepEqual(encode(shape),saved);
    shape.data.vertices.v0[0]-=.125;assert.deepEqual(encode(shape),saved);
    shape.params['angle approximation']=13;assert.notDeepEqual(encode(shape),saved);
  });
  await check('SLP1 string lengths use UTF-8 byte counts in a UInt16 field',()=>{
    const shape=object=>({type:'instance',params:{object}});
    for(let i=0;i<18000;i++)encode(shape(i.toString(36)+':'+('x'.repeat(i%240))));
    assert.equal(decode(encode(shape('x'.repeat(65535))).slice()).params.object.length,65535);
    for(const s of ['x'.repeat(65536),'\u00e9'.repeat(32768)])assert.throws(()=>encode(shape(s)),/Spline string is too long/);
  });
  await check('The committed engineering1k authoring records stream and re-encode byte-for-byte',async()=>{
    const blob=new Blob([await readFile(new URL('scenes/engineering-zoo-1000.hash',import.meta.url))]);
    const reader=H.reader(blob),index=await reader.index(),ids=await reader.read(index.get(H.K.all));
    let count=0;
    for(const id of ids){
      const record=index.get(H.address(id,'spline'));
      if(!record)continue;
      const bytes=await reader.read(record);
      assert.deepEqual(encode(decode(bytes)),bytes);
      count++;
    }
    assert.equal(count,975);
    details.push({frozenAuthoringRecords:count});
  });
  return {pass:true,native:true,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks,details};
}

// Zoo metadata work
async function zooReferenceChecks() {
  const checks = [];
  for (const kind of ['engineering', 'stress']) {
    for (const count of [1000, 10000]) {
      const {path, metadata} = await zooFixture(kind, count);
      const bytes = await readFile(path);
      assert.equal(bytes.length, metadata.bytes);
      assert.equal(createHash('sha256').update(bytes).digest('hex'), metadata.sha256);
      const file = new Blob([bytes]), index = await H.index(file);
      const ids = await H.read(file, index.get(H.K.all));
      assert.equal(new Set(ids).size, count);
      checks.push({name: kind + ' ' + count + ' frozen HASH bytes and unique owners', pass: true});
    }
  }
  return {pass: true, checks};
}

export async function zooMetadataWorkChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const take=(start,end)=>extractBetween(html,start,end);
const checks=[];
const check=(name,fn)=>{fn();checks.push({name,pass:true});};
const plain=value=>JSON.parse(JSON.stringify(value));
const boxSource=extractFunction(html,'transformedBox');

check('Descendant traversal preserves authored depth-first order, reparenting and same-length reordering',()=>{
 const e={frameReadNodeIndex:null,nodes:[{id:'a',parent:null},{id:'b',parent:'a'},{id:'c',parent:'a'},{id:'d',parent:'b'},{id:'e',parent:'d'}],frameLoadNodes:()=>null};vm.createContext(e);vm.runInContext(take('const frameHierarchyIndices=', 'function frameLoadNodes(')+take('function descendants(id){','function roots('),e);
 assert.deepEqual(Array.from(e.descendants('a')),['b','d','e','c']);assert.deepEqual(Array.from(e.descendants('b')),['d','e']);
 e.nodes[4].parent='c';assert.deepEqual(Array.from(e.descendants('a')),['b','d','c','e']);[e.nodes[1],e.nodes[2]]=[e.nodes[2],e.nodes[1]];assert.deepEqual(Array.from(e.descendants('a')),['c','e','b','d']);
 e.nodes[0].parent='e';assert.deepEqual(Array.from(e.descendants('a')),['c','e','b','d']);
});
check('A completed 10000-owner subtree traversal reads the authoring array once',()=>{
 let reads=0;const rows=Array.from({length:10000},(_,i)=>({id:'n'+i,parent:i?'n'+((i-1)>>1):null})),nodes=new Proxy(rows,{get:(target,key,receiver)=>{if(typeof key==='string'&&/^\d+$/.test(key))reads++;return Reflect.get(target,key,receiver);}}),e={frameReadNodeIndex:null,nodes,frameLoadNodes:()=>null};vm.createContext(e);vm.runInContext(take('const frameHierarchyIndices=', 'function frameLoadNodes(')+take('function descendants(id){','function roots('),e);const result=e.descendants('n0');assert.equal(result.length,9999);assert.equal(new Set(result).size,9999);assert.equal(reads,10000);
});
check('One synchronous hierarchy read indexes 10000 owners once and releases on exceptions and between frames',()=>{
 let reads=0;const rows=Array.from({length:10000},(_,i)=>({id:'n'+i,parent:i?'n0':null})),e={nodes:new Proxy(rows,{get:(target,key,receiver)=>{if(typeof key==='string'&&/^\d+$/.test(key))reads++;return Reflect.get(target,key,receiver);}}),frameReadNodeIndex:null,frameLoadNodes:()=>null,window:{}};vm.createContext(e);vm.runInContext(take('function frameReadHierarchy(','function frameLoadNodes(')+'\n'+extractStatement(html,'const children =')+'\nfunction readChildren(id){return children(id);}',e);
 e.frameReadHierarchy(()=>{for(let i=0;i<10000;i++)e.readChildren('n'+i);const outer=e.frameReadNodeIndex;e.frameReadHierarchy(()=>assert.equal(e.frameReadNodeIndex.byParent,outer.byParent));assert.equal(e.frameReadNodeIndex,outer);});assert.equal(reads,20000);assert.equal(e.frameReadNodeIndex,null);rows[1].parent='n2';e.frameReadHierarchy(()=>assert.equal(e.readChildren('n2')[0],rows[1]));assert.equal(e.frameReadNodeIndex,null);assert.throws(()=>e.frameReadHierarchy(()=>{throw Error('render stopped');}),/render stopped/);assert.equal(e.frameReadNodeIndex,null);
});
check('Native affine bounds retain all corners under shear and reflection',()=>{
 const e={};vm.createContext(e);vm.runInContext(boxSource,e);
 const box={min:[0,-2,4],max:[3,1,9]},matrix=[1,2,0,0,-.5,1,3,0,2,0,-1,0,7,-4,5,1];assert.deepEqual(plain(e.transformedBox(box,matrix)),{min:[14.5,-6,-10],max:[29,3,4],center:[21.75,-1.5,-3]});
 for(let i=0;i<100;i++){const m=Array.from({length:16},(_,j)=>Math.sin(i*7+j*.37)*10),got=e.transformedBox(box,m),corners=[];for(const x of [0,3])for(const y of [-2,1])for(const z of [4,9])corners.push([0,1,2].map(j=>m[12+j]+m[j]*x+m[4+j]*y+m[8+j]*z));assert.deepEqual(Array.from(got.min),[0,1,2].map(j=>Math.min(...corners.map(p=>p[j]))));assert.deepEqual(Array.from(got.max),[0,1,2].map(j=>Math.max(...corners.map(p=>p[j]))));}
});
check('Displayed spline bounds reuse unchanged affine results and refresh after control, world and display replacement',()=>{
 const display={min:[0,0,0],max:[3,4,5]},e={splineDisplays:new Map([['s',display]]),world:[1,0,0,0,0,1,0,0,0,0,1,0,10,20,30,1],calls:0};e.objectWorld=()=>e.world;vm.createContext(e);vm.runInContext(boxSource,e);const native=e.transformedBox;e.transformedBox=(...args)=>{e.calls++;return native(...args);};vm.runInContext(take('    function splineBounds(','    function splineInFrame('),e);const first=e.splineBounds('s');for(let i=0;i<10000;i++)assert.equal(e.splineBounds('s'),first);assert.equal(e.calls,1);display.max[0]=7;assert.equal(e.splineBounds('s').max[0],17);e.world=[...e.world];e.world[12]=100;assert.equal(e.splineBounds('s').min[0],100);e.splineDisplays.set('s',{min:[-5,0,0],max:[0,1,2]});assert.equal(e.splineBounds('s').min[0],95);assert.equal(e.calls,4);e.splineDisplays.delete('s');assert.equal(e.splineBounds('s'),null);
});
check('Bulk bounds of10000 owners index mesh membership once without reading polygon geometry',()=>{
 let reads=0;const rows=Array.from({length:10000},(_,i)=>({hashId:'m'+i,splineGenerated:true,replicaMatrix:null,boundsMin:[i,-i,0],boundsMax:[i+1,0,2],get positions(){throw Error('No polygon readback');}})),e={flushReplicaPublication:()=>{},objectOccurrenceTransform:()=>null,scene:{meshes:new Proxy(rows,{get:(target,key,receiver)=>{if(typeof key==='string'&&/^\d+$/.test(key))reads++;return Reflect.get(target,key,receiver);}}),curveReplicas:[]},objectSelection:rows.map(m=>m.hashId),cloudBounds:()=>null,pluginBounds:()=>null,frameNodeByHash:()=>({type:'mesh'}),splineDisplays:new Map(),nativeValue:()=>new Uint8Array([1]),unionSelectionBounds:boxes=>{if(!boxes.length)return null;const min=[0,1,2].map(i=>Math.min(...boxes.map(b=>b.min[i]))),max=[0,1,2].map(i=>Math.max(...boxes.map(b=>b.max[i])));return {min,max,center:min.map((v,i)=>(v+max[i])/2)};}};vm.createContext(e);vm.runInContext(take('let replicaPublicationPending=null,replicaPublicationOwners=null;', 'function cancelReplicaPublication(')+take('    function boundsOwnerIndex(','    function objectPivot('),e);assert.deepEqual(plain(e.objectBoundsUnion()),{min:[0,-9999,0],max:[10000,0,2],center:[5000,-4999.5,1]});assert.equal(reads,10000);assert.equal(e.objectBoundsUnion([]),null);
});

check('Canonical object notifications and structure restore index 10000 mesh rows once without repeated indexOf scans',()=>{
 let reads=0;const rows=Array.from({length:10000},(_,i)=>({hashId:'owner'+(i%5000),replicaMatrix:i%3===0?[1]:null})),scene={meshes:new Proxy(rows,{get(target,key,receiver){if(key==='indexOf')throw Error('No repeated mesh scan');if(typeof key==='string'&&/^\d+$/.test(key))reads++;return Reflect.get(target,key,receiver);}})},e={scene};vm.createContext(e);vm.runInContext(take('    function canonicalMeshIndices(','    function notifyObjects('),e);const index=e.canonicalMeshIndices();assert.equal(reads,10000);for(let i=0;i<rows.length;i++)if(!rows[i].replicaMatrix){const expected=rows.findLastIndex(m=>m.hashId===rows[i].hashId&&!m.replicaMatrix);assert.equal(index.get(rows[i].hashId),expected);}
});

const report={pass:true,checks,indexSHA256:createHash('sha256').update(html).digest('hex')};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/zoo-metadata-work.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("zooMetadataWork", _logs);
  })();
}

// Node lookup
export async function nodeLookupChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];
 const check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const factory=Function(extractFunction(html,'createFrameNodeLookup')+';return createFrameNodeLookup;')();let nodes=[],reads=0;
  const indexed=list=>new Proxy(list,{get(target,key,receiver){if(typeof key==='string'&&/^\d+$/.test(key))reads++;return Reflect.get(target,key,receiver);}});
  const owners=Array.from({length:10000},(_,i)=>({id:'n'+i,nativeHash:i.toString(16).padStart(32,'0'),parent:i?'n'+((i-1)>>1):null}));
  nodes=indexed(owners);const get=factory(()=>nodes);get('n0');reads=0;const at=performance.now();
  for(let pass=0;pass<4;pass++)for(let i=0;i<owners.length;i++){assert.equal(get(owners[i].id),owners[i]);assert.equal(get(owners[i].nativeHash,'nativeHash'),owners[i]);}
  const elapsed=performance.now()-at;timings.push({name:'80000 valid lookups in 10000 owners',ms:elapsed,numericArrayReads:reads});
  check('Warm valid owner lookups use one slot check each, independent of scene size',()=>assert.equal(reads,80000));
  check('Ungroup order projection reads one live slot per owner without rebuilding the index',()=>{
    reads=0;
    for(let i=0;i<owners.length;i++){
      assert.equal(get(owners[i].id,'slot'),i);
      assert.equal(reads,i+1);
    }
  });
  check('All 10000 authored parents resolve using current owner records',()=>{for(let i=1;i<owners.length;i++)assert.equal(get(owners[i].parent),owners[(i-1)>>1]);});
  check('Reparented owner retains identity and current parent',()=>{owners[9].parent='n5';assert.equal(get('n9').parent,'n5');});
  check('Live native hash reassignment resolves new and retires old hash',()=>{const old=owners[9].nativeHash;owners[9].nativeHash='f'.repeat(32);assert.equal(get(owners[9].nativeHash,'nativeHash'),owners[9]);assert.equal(get(old,'nativeHash'),undefined);});
  check('Live ID reassignment resolves new and retires old key',()=>{owners[11].id='renamed';assert.equal(get('renamed'),owners[11]);assert.equal(get('n11'),undefined);});
  check('Same-length owner replacement invalidates cached slots',()=>{const removed=owners[12],replacement={id:'replacement',nativeHash:'e'.repeat(32),parent:null};nodes[12]=replacement;assert.equal(get(removed.id),undefined);assert.equal(get(replacement.id),replacement);assert.equal(get(replacement.nativeHash,'nativeHash'),replacement);});
  check('In-place reorder retains first-match identity',()=>{const first=owners[0],last=owners.at(-1);nodes.reverse();assert.equal(get(first.id),first);assert.equal(get(last.nativeHash,'nativeHash'),last);});
  check('Same-length document replacement drops all prior owners',()=>{nodes=[{id:'fresh',nativeHash:'d'.repeat(32),parent:null}];assert.equal(get('n0'),undefined);assert.equal(get('fresh'),nodes[0]);});
  check('Insertion and deletion refresh structural membership',()=>{const added={id:'added',nativeHash:'c'.repeat(32),parent:'fresh'};nodes.push(added);assert.equal(get('added'),added);nodes.splice(1,1);assert.equal(get('added'),undefined);});
  check('Combined references resolve IDs and hashes before name fallbacks',()=>{assert.equal(get('fresh',null),nodes[0]);assert.equal(get(nodes[0].nativeHash,null),nodes[0]);assert.equal(get('absent',null),undefined);});
  check('Unassigned hashes retain Array.find first-match semantics',()=>{nodes=[{id:'a'},{id:'b'}];assert.equal(get(undefined,'nativeHash'),nodes[0]);assert.equal(get(null),undefined);});
  const apiOwners=Array.from({length:10000},(_,i)=>({id:'n'+i,nativeHash:i.toString(16).padStart(32,'0')}));let apiReads=0;
  const apiNodes=new Proxy(apiOwners,{get(target,key,receiver){if(typeof key==='string'&&/^\d+$/.test(key))assert.ok(++apiReads<=20000,'AI reference lookup exceeded 20000 owner-slot reads');return Reflect.get(target,key,receiver);}}),lookup=factory(()=>apiNodes);
  const ai=extractFunction(html,'initializeFrameAI');
  const resolverStmt=extractStatement(ai,'const resolve=ref=>')+(hasCode(ai,'const refs=')?'\n'+extractStatement(ai,'const refs='):'');
  const api=Function('nodes','frameNodeByReference','fail',resolverStmt+';return {resolve,refs};')(apiNodes,ref=>lookup(ref,null),(code,message)=>{throw Object.assign(new Error(message),{code});});
  lookup('n0',null);apiReads=0;
  check('AI resolves 10000 mixed UI/native references with one owner-slot check each',()=>{const refs=apiOwners.map((n,i)=>i%2?n.id:n.nativeHash);assert.deepEqual(api.refs(refs),apiOwners);assert.equal(apiReads,apiOwners.length);timings.push({name:'AI batch resolves 10000 owners',numericArrayReads:apiReads});});
  check('AI resolver preserves NOT_FOUND for missing references',()=>{apiReads=0;assert.throws(()=>api.resolve('missing'),e=>e.code==='NOT_FOUND'&&e.message==='Object not found: missing');});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Transform metadata work
export async function transformMetadataWorkChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
const take=(a,b)=>extractBetween(html,a,b);
const FrameWasmCore=await loadActualBrowserFrameWasmCore();
check('Camera-only and identical transform-option requests preserve cached measurements and emit no frame-change work',()=>{
 const old={},buttons=new Map(),count={notify:0,draw:0,curves:0},e={FrameWasmCore,coordinateMode:'object',pivotEditing:false,quantize:false,snapping:false,uvEditing:false,measurementCache:old,notifyTransformUI:()=>count.notify++,draw:()=>count.draw++,frameDrawCurves:()=>count.curves++,document:{getElementById:id=>{let b=buttons.get(id);if(!b)buttons.set(id,b={classList:{toggle:(name,value)=>b.on=value}});return b;}}};vm.createContext(e);vm.runInContext(take('    function setTransformOptions(','    function quantStepForView('),e);
 for(let i=0;i<10000;i++)e.setTransformOptions({camera:[i,0]});assert.equal(e.measurementCache,old);assert.deepEqual(count,{notify:0,draw:0,curves:0});assert.equal(buttons.size,4);assert.equal(buttons.get('btnQuant').ariaPressed,'false');
 e.setTransformOptions({coordinates:'world',pivot:true,quantize:true});assert.deepEqual(count,{notify:1,draw:1,curves:1});assert.equal(e.measurementCache,null);assert.equal(e.coordinateMode,'world');assert.equal(e.pivotEditing,true);assert.equal(e.quantize,true);assert.equal(e.snapping,false);
 e.setTransformOptions({coordinates:'world',pivot:true,quantize:true});assert.equal(count.notify,1);e.setTransformOptions({snap:true});assert.equal(e.quantize,false);assert.equal(e.snapping,true);assert.equal(count.notify,2);e.uvEditing=true;e.setTransformOptions({pivot:true});assert.equal(e.pivotEditing,false);assert.equal(count.notify,3);assert.equal(buttons.get('btnPivot').ariaPressed,'false');
});
check('UI frame restoration reads the HASH owner list once without repopulating stale poses',()=>{
 const source=extractValue(html,'restoreUIFrames:');
 const hash=i=>i.toString(16).padStart(32,'0');
 const owners=Array.from({length:10000},(_,i)=>hash(i+1));
 const count={owners:0,sync:0,notify:0,draw:0,writes:0};
 const records=new class extends Map {
   get(key){if(key===H.K.all)count.owners++;return super.get(key);}
 };
 const values=owners.map((hash,i)=>({hash,matrix:[1,0,0,0,1,0,0,0,1,i,2,3],
   ...i%2?{pivot:[1,0,0,0,1,0,0,0,1,0,0,0]}:{}}));
 const missing=hash(10001),identity=owners[0];
 records.set(H.K.all,{value:owners});
 records.set(H.address(identity,'projection'),{value:'old'});
 records.set(H.address(identity,'matrix'),{value:[42.25]});
 values.push({hash:missing,matrix:[0]});
 const restore=Function('FrameHash','records','count',`
   let componentPivot=null,poseRecordCache={records,objects:[]};
   const scene={records},poseObjects=()=>{throw Error('Stale pose cache read during restore');},
     nativePut=(r,h,f,t,v)=>{count.writes++;r.set(FrameHash.address(h,f),{type:t,value:v});},
     syncPoseWorld=()=>{if(poseRecordCache!==null)throw Error('Stale poses survived restore');count.sync++;},
     notifyTransformUI=()=>count.notify++,draw=()=>count.draw++;
   return ${source};`)(H,records,count);
 restore(values,[1,0,0,0,1,0,0,0,1,5,6,7]);
 assert.deepEqual(count,{owners:1,sync:1,notify:1,draw:1,writes:15000});
 assert.equal(records.has(H.address(missing,'matrix')),false);
 assert.equal(records.has(H.address(identity,'projection')),false);
 const matrix=records.get(H.address(owners.at(-1),'matrix')).value;
 assert.deepEqual(Array.from(matrix),values[9999].matrix);
 assert.notEqual(matrix,values[9999].matrix);
 // A missing matrix restores the implicit identity after dissolution.
 restore([{hash:identity}],null);
 assert.equal(records.has(H.address(identity,'matrix')),false);
 assert.equal(count.owners,2);
 assert.equal(count.writes,15000);
});
check('Transform dependency notifications share one synchronous hierarchy read across 10000 owners and observe later reparenting',()=>{
 let reads=0,requests=0;const rows=Array.from({length:10000},(_,i)=>({id:'n'+i,nativeHash:'h'+i,type:i<2000?'spline_patch':'spline',parent:i<2000?null:'n'+(i%2000)})),byId=new Map(rows.map(n=>[n.id,n])),e={nodes:new Proxy(rows,{get(target,key,receiver){if(typeof key==='string'&&/^\d+$/.test(key))reads++;return Reflect.get(target,key,receiver);}}),frameReadNodeIndex:null,frameLoadNodes:()=>null,window:{frameEngine:{splineOccurrenceFrames:(_target,links)=>links.map(()=>[]),packLocalPivot:()=>[]}},states:new Map([['ready',{}]]),dirty:false,uniteAfterGesture:false,polygonGenerator:()=>false,isEditing:()=>false,request:()=>requests++,generators:new Set(['spline_patch']),liveVersions:new WeakMap(),frameValueKey:JSON.stringify,node:id=>byId.get(id),FrameViewWindows:{onWindow(name,callback){assert.equal(name,'frame-engine-transform');e.notify=callback;}}};vm.createContext(e);vm.runInContext(take('function frameReadHierarchy(','function frameLoadNodes(')+'\n'+extractStatement(html,'const children =')+'\nfunction generatorSources(n){return children(n.id).map(node=>({node,instances:[]}));}\n'+take('const poseSignatures=new WeakMap();','let splineRequestRevision=0, pendingShapes=null;')+'\n'+take('let lastPoseNotice=null;',"FrameViewWindows.onWindow('frame-engine-selection',()=>{if(edit"),e);e.notify({detail:{}});assert.equal(reads,20000);assert.equal(requests,1);assert(rows.slice(0,2000).every(n=>e.liveVersions.get(n)===1));assert.equal(e.frameReadNodeIndex,null);reads=0;e.notify({detail:{}});assert.equal(reads,20000);assert.equal(requests,1);assert(rows.slice(0,2000).every(n=>e.liveVersions.get(n)===1));rows[2000].parent='n1';e.notify({detail:{}});assert.equal(requests,2);assert.equal(e.liveVersions.get(rows[0]),2);assert.equal(e.liveVersions.get(rows[1]),2);assert(rows.slice(2,2000).every(n=>e.liveVersions.get(n)===1));assert.equal(e.frameReadNodeIndex,null);
});

const report={pass:true,checks,indexSHA256:createHash('sha256').update(html).digest('hex')};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/transform-metadata-work.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("transformMetadataWork", _logs);
  })();
}

// Transform notification work
export async function transformNotificationWorkChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),commit=extractFunction(html,'commitFrames'),notify=extractBetween(html,'let previousTransformNotice=null;','function transformPoseScope('),finish=extractBetween(html,'function finishNumeric(','async function rescaleScene('),checks=[];
const FrameWasmCore=await loadActualBrowserFrameWasmCore();
function fixture(legacy=false){const H1='1'.repeat(32);const mkMat=v=>new Float64Array([1,0,0,0,1,0,0,0,1,v,0,0]);const sess=FrameWasmCore.editorSession();FrameWasmCore.editorSessionHistory(sess,8);FrameWasmCore.editorSessionHistory(sess,0,{totalLimit:1024*1024*1024,uiLimit:256*1024*1024,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});const env={FrameWasmCore,value:1,scene:{records:new Map()},poseEpoch:0,componentPivot:null,coreNumeric:{active:true},coordinateCache:{},metaUndo:[],firstSerial:FrameWasmCore.editorSessionHistory(sess,2).lastSerial,events:[],plugins:[],draws:[],trimmed:0,redoReleased:0,editSerial:Promise.resolve(),editDrag:{},liveBatchOverridden:new Set(),FM:{equal:(a,b,t=1e-12)=>a.every((n,i)=>Math.abs(n-b[i])<=t*Math.max(1,Math.abs(n),Math.abs(b[i]))),pack:a=>new Float64Array([0,1,2,4,5,6,8,9,10,12,13,14].map(i=>a[i])),I:()=>new Float64Array([1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1])},nativeValue:(h,f)=>f==='matrix'?mkMat(env.value):null,snapshotFrames:()=>({hashes:[H1],records:new Map([[H1,{matrix:mkMat(env.value),pivot:null,projection:null,parent:null}]]),worlds:new Map(),units:[0,0],componentPivot:env.componentPivot&&new Float64Array(env.componentPivot)}),measureMetadataBytes:()=>256,commitHostMetadataLease:(kind,action,bytes,label)=>{env.redoReleased++;const id=FrameWasmCore.editorSessionHistory(sess,3,{kind,approxBytes:bytes,uiBytes:0,flags:2,label}).leaseId;action.sequence=id;env.metaUndo.push(action);return id;},reportUndo:()=>env.trimmed++,releaseMetadataAction:()=>{},CustomEvent:class{constructor(type){this.type=type;}},FramePlugins:{dispatch:kind=>env.plugins.push(kind)},window:{dispatchEvent:e=>env.events.push({type:e.type,value:env.value,numeric:env.coreNumeric,pivot:env.componentPivot})},draw:dirty=>env.draws.push(dirty),FrameSpline:{finishTransform:()=>env.finishedSpline=true},finishMotion:()=>env.finishedMotion=true,editError:e=>{throw e;}};let api;env.restoreFrames=before=>{const m=before.records?.get(H1)?.matrix;env.value=m?m[9]:before.value;env.componentPivot=before.componentPivot??before.pivot??null;api.notifyTransformUI();};env.endTransform=()=>api.commitFrames({hashes:[H1],records:new Map([[H1,{matrix:mkMat(0),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null});let body=finish;if(legacy)body=replaceCode(body,'if(!notified)notifyTransformUI();','notifyTransformUI();');api=Function('env','with(env){'+commit+'\n'+notify+'\n'+body+';return {commitFrames,notifyTransformUI,finishNumeric};}')(env);return {env,api,H1,mkMat};}
const check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
await check('Changed numeric object PSR publishes one final-frame event and one Undo action; previous double-dispatch is reproduced',()=>{for(const legacy of [false,true]){const {env,api,H1,mkMat}=fixture(legacy);api.finishNumeric({before:{hashes:[H1],records:new Map([[H1,{matrix:mkMat(0),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null}},true);assert.equal(env.events.length,legacy?2:1);assert.equal(env.metaUndo.length,1);assert.equal(env.trimmed,1);assert.equal(env.redoReleased,1);assert.equal(env.metaUndo[0].sequence,env.firstSerial+1);assert.deepEqual(env.draws,[false]);assert(env.events.every(e=>e.type==='frame-engine-transform'&&e.value===1&&e.numeric===null));}});
await check('No-op numeric completion still refreshes its final UI without history',()=>{const {env,api,H1,mkMat}=fixture();api.finishNumeric({before:{hashes:[H1],records:new Map([[H1,{matrix:mkMat(1),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null}},true);assert.equal(env.events.length,1);assert.equal(env.metaUndo.length,0);assert.equal(env.redoReleased,0);});
await check('Spline and plugin pivot commits notify after their final pivot state exactly once',()=>{for(const scope of ['spline','plugin']){const {env,api,H1,mkMat}=fixture(),pivot=new Float64Array([1,0,0,0,0,1,0,0,0,0,1,0,2,0,0,1]);api.finishNumeric({scope,before:{hashes:[H1],records:new Map([[H1,{matrix:mkMat(1),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null},pivotOnly:true,pivotResult:pivot,plugin:{finish:()=>env.componentPivot=pivot}},true);assert.equal(env.events.length,1);assert.deepEqual(env.events[0].pivot,pivot);assert.equal(env.metaUndo.length,1);}});
await check('Nonpivot component, motion and plugin completions retain their existing UI publication',()=>{for(const scope of ['spline','motion','plugin']){const {env,api,H1,mkMat}=fixture();api.finishNumeric({scope,before:{hashes:[H1],records:new Map([[H1,{matrix:mkMat(0),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null},plugin:{finish(){}}},true);assert.equal(env.events.length,1);assert.equal(env.metaUndo.length,0);}});
await check('Cancellation retains restore notification and clears the numeric transaction before both existing publications',()=>{const {env,api,H1,mkMat}=fixture();api.finishNumeric({before:{hashes:[H1],records:new Map([[H1,{matrix:mkMat(0),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null}},false);assert.equal(env.value,0);assert.equal(env.events.length,2);assert.equal(env.metaUndo.length,0);assert(env.events.every(e=>e.numeric===null&&e.value===0));});
await check('Pending geometry completion retains immediate and eventual frame publications',async()=>{const {env,api,H1,mkMat}=fixture(),drag={ready:true};api.finishNumeric({before:{hashes:[H1],records:new Map([[H1,{matrix:mkMat(0),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null},drag},true);assert.equal(env.events.length,1);assert(drag.released&&!drag.cancel);await env.editSerial;assert.equal(env.events.length,2);assert.equal(env.metaUndo.length,1);});
await check('Frame commit reports actual publication and an equal frame preserves Redo',()=>{const {env,api,H1,mkMat}=fixture();assert.equal(api.commitFrames({hashes:[H1],records:new Map([[H1,{matrix:mkMat(1),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null}),false);assert.equal(env.redoReleased,0);assert.equal(api.commitFrames({hashes:[H1],records:new Map([[H1,{matrix:mkMat(0),pivot:null,projection:null,parent:null}]]),units:[0,0],componentPivot:null}),true);assert.equal(env.events.length,1);});
await check('Actual scene rescale and automatic object/component pivots publish their final frame once',async()=>{const frameWasm=await loadActualBrowserFrameWasmCore(),FM=Function('FrameWasmCore','return ('+extractValue(html,'const FM=')+')')(frameWasm),wrappers=extractBetween(html,'async function rescaleScene(','let gpuEpoch=0;');for(const operation of ['rescale','objectPivot','componentPivot']){const {env,H1}=fixture();let piv=null;Object.assign(env,{FM,FrameWasmCore:frameWasm,scene:{scale:1,center:[0,0,0],records:new Map()},editDrag:null,editFinishing:false,nativeIOBusy:false,selected:new Set(['id']),node:()=>({nativeHash:H1}),poseObjects:()=>[{hash:H1,parent:null}],transformParent:()=>null,objectOccurrenceTransform:()=>null,objectLocal:()=>FM.I(),objectWorld:()=>FM.I(),objectPivot:()=>piv?FM.unpack(piv):FM.I(),nativeValue:(h,f)=>f==='matrix'?new Float64Array([1,0,0,0,1,0,0,0,1,env.value,0,0]):f==='pivot'?piv:null,freezePivots(){},putFrame:(h,f,m)=>{if(f==='pivot')piv=FM.pack(m);else env.value++;},syncPoseWorld(){},syncReplicas:()=>false,objectBoundsUnion:()=>({min:[0,0,0],max:[1,1,1]}),selectionBox:{min:[0,0,0],max:[1,1,1]},selectionFrame:()=>FM.I(),cameraRay:()=>({origin:[0,0,10]}),canvas:{clientWidth:100,clientHeight:100,getBoundingClientRect:()=>({left:0,top:0})},selectionScope:operation==='componentPivot'?'components':'objects',selectedRoots:()=>[H1]});const api=Function('env','with(env){'+commit+'\n'+notify+'\n'+wrappers+';return {rescaleScene,autoPivot};}')(env);if(operation==='rescale')await api.rescaleScene(.1);else api.autoPivot();assert.equal(env.events.length,1,operation);assert.equal(env.metaUndo.length,1,operation);assert.equal(env.draws.length,1,operation);assert.equal(env.events[0].pivot,env.componentPivot);}});
const report={pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/transform-notification-work.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report));
    return finalizeCapturedScript("transformNotificationWork", _logs);
  })();
}

// Scene bounds reduction
export async function sceneBoundsReductionChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],source=extractFunction(html,'updateSceneBounds'),run=scene=>Function('scene',source+';updateSceneBounds();return scene;')(scene),check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  check('An empty scene preserves its last bounds',()=>{const scene={meshes:[],boundsMin:[1,2,3],boundsMax:[4,5,6]},lo=scene.boundsMin,hi=scene.boundsMax;run(scene);assert.equal(scene.boundsMin,lo);assert.equal(scene.boundsMax,hi);assert.equal(run(null),null);});
  check('Independent meshes contribute all three extrema without changing their bounds',()=>{const meshes=[{boundsMin:[-7,2,0],boundsMax:[1,4,8]},{boundsMin:[3,-9,-2],boundsMax:[12,6,4]}],saved=structuredClone(meshes),scene=run({meshes});assert.deepEqual(scene.boundsMin,[-7,-9,-2]);assert.deepEqual(scene.boundsMax,[12,6,8]);assert.deepEqual(meshes,saved);});
  check('Native signed-zero and non-finite extrema retain Math.min/max behavior',()=>{const scene=run({meshes:[{boundsMin:[0,-0,NaN],boundsMax:[-0,Infinity,NaN]},{boundsMin:[-0,0,3],boundsMax:[0,-Infinity,1]}]});assert.ok(Object.is(scene.boundsMin[0],-0));assert.ok(Object.is(scene.boundsMin[1],-0));assert.ok(Object.is(scene.boundsMax[0],0));assert.equal(scene.boundsMax[1],Infinity);assert.ok(Number.isNaN(scene.boundsMin[2])&&Number.isNaN(scene.boundsMax[2]));});
  let reads=0;const count=10000,meshes=Array.from({length:count},(_,i)=>{const lo=[i-5000,i%7,-i],hi=[lo[0]+2,lo[1]+3,lo[2]+1];return {get boundsMin(){reads++;return lo;},get boundsMax(){reads++;return hi;}};}),at=performance.now(),scene=run({meshes});timings.push({name:'Ten thousand native owner bounds',ms:performance.now()-at,boundReads:reads});
  check('Ten thousand owner bounds use one current range per mesh',()=>{assert.deepEqual(scene.boundsMin,[-5000,0,-9999]);assert.deepEqual(scene.boundsMax,[5001,9,1]);assert.equal(reads,count*2);});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Material binding cache
const {materialBindingFixture, materialBindingCacheChecks} = (() => {
  // CPU regression over the owning runtime functions. GPU resources below only
// record writes/copies/bindings; this test makes no native GPU timing claim.

function materialFixture(html,core){
 const extract=(name,next)=>extractBetween(html,'function '+name+'(','function '+next+'(');
 const FM=Function('FrameWasmCore','return ('+extractValue(html,'const FM=')+')')(core);
 const counters={libraryScans:0,libraryReads:0,projectionBuilds:0,allocations:0,groups:0,writes:0,copies:0,releases:0};
 const allocations=[],projections=new Map(),sets=new Map(),state={meshLayout:{}},scene={records:new Map()},FrameHash={K:{materials:'library'}},GPUBufferUsage={STORAGE:1,COPY_DST:2,UNIFORM:4};
 const allocate=(label,size=64)=>{const b={label,size,bytes:new Uint8Array(size),destroyed:false};allocations.push(b);counters.allocations++;return b;};
 const sourceBytes=(data,offset=0,length)=>ArrayBuffer.isView(data)?new Uint8Array(data.buffer,data.byteOffset+(offset||0)*data.BYTES_PER_ELEMENT,(length??data.length)*data.BYTES_PER_ELEMENT):new Uint8Array(data,offset,length);
 const r={dummyBuffer:allocate('dummy'),dummyReadBuffer:allocate('dummy read'),dummyTexture:{view:{}},meshModePaged:allocate('paged mode'),meshModeBuffer:allocate('buffer mode')};
 r.device={queue:{writeBuffer(buffer,offset,data,dataOffset,size){assert.ok(!buffer.destroyed);buffer.bytes.set(sourceBytes(data,dataOffset,size),offset);counters.writes++;},submit(commands){for(const command of commands)for(const copy of command){const [from,a,to,b,size]=copy;assert.ok(!from.destroyed&&!to.destroyed);to.bytes.set(from.bytes.subarray(a,a+size),b);counters.copies++;}}},createCommandEncoder(){const commands=[];return {copyBufferToBuffer(...args){commands.push(args);},finish(){return commands;}};},createBindGroup(descriptor){counters.groups++;return descriptor;}};
 const releaseGPU=b=>{if(b){assert.ok(!b.destroyed,'resource releases exactly once');b.destroyed=true;counters.releases++;}};
 const nativeValue=(hash,field)=>field==='projection'?projections.get(hash):undefined;
 const scope=extractBetween(html,'let renderMaterialCache=','function appearanceId(');assert.ok(hasCode(scope,'function currentRenderMaterialCache('));
 const source=scope+'\n'+replaceCode(extract('projectionNormalMatrix','projectionOwner'),'function projectionMatrix(','function nativeProjectionMatrix(')+'\nfunction projectionMatrix(mesh){counters.projectionBuilds++;return nativeProjectionMatrix(mesh);}\n'+extract('releaseMaterialTable','releaseMaterialState')+
   "\nconst shadingMode='solid';\n"+['polygonWire','meshUsesMaterialMaps','sameBundleMaterial'].map(n=>extractFunction(html,n)).join('\n');
 const api=Function('scene','FrameHash','materialLibraryGPU','ensureImportedUV','localMeshBox','polygonSet','makeGPUBuffer','releaseGPU','GPUBufferUsage','nativeValue','FM','meshAllocator','counters','renderer',source+';return {materialMeshGPU,rebindPatchMaterials,releaseMaterialTable,projectionMatrix,sameBundleMaterial,withRenderMaterials,invalidateRenderMaterials,currentRenderMaterialCache};')(scene,FrameHash,()=>{counters.materialCalls=(counters.materialCalls||0)+1;return state;},mesh=>mesh.uv,mesh=>mesh.box,id=>sets.get(id),(device,descriptor)=>allocate(descriptor.label,descriptor.size),releaseGPU,GPUBufferUsage,nativeValue,FM,()=>allocate,counters,r);
 const library=ids=>{const value=new Proxy([...ids],{get(target,key,receiver){if(key==='map'||key==='join')counters.libraryScans++;if(typeof key==='string'&&/^\d+$/.test(key))counters.libraryReads++;return Reflect.get(target,key,receiver);}});scene.records.set('library',{value});return value;};
 const mesh=(hash='source',source=null)=>({hashId:hash,materialTags:[{materialUID:'a'}],appearanceKey:'base:a',positions:source?.positions||allocate(hash+' positions'),indices:source?.indices||allocate(hash+' indices'),normals:allocate(hash+' normals'),connected:{flags:allocate(hash+' flags')},renderIndices:allocate(hash+' render indices'),shadingBindGroup:{},drawIds:new Map([[0,allocate(hash+' draw IDs')]]),objectFrame:allocate(hash+' frame'),frameWorld:FM.I(),box:{min:[-2,-3,-4],max:[8,17,26]},triangleCount:24,...source?{replicaSource:source}:{}});
 const mask=(token,words=[0x5,0xa],byteLength=words.length*4)=>{const resource=allocate(token,words.length*4);resource.bytes.set(new Uint8Array(Uint32Array.from(words).buffer));const set={token,resource,count:words.length,byteLength};sets.set(token,set);return set;};
 const words=mesh=>new Uint32Array(mesh.materialTable.bytes.buffer),floats=mesh=>new Float32Array(mesh.materialTable.bytes.buffer),binding=(mesh,index,part=mesh)=>mesh.materialBindings.groups.get(part).group.entries.find(e=>e.binding===index).resource;
 const invoke=mesh=>api.materialMeshGPU(r,mesh);
 return {api,r,state,scene,counters,allocations,projections,sets,allocate,library,mesh,mask,words,floats,binding,invoke,FM};
}


async function materialBindingCacheChecks(root=new URL('../',import.meta.url)){
 const core=await loadActualBrowserFrameWasmCore(),fixture=html=>materialFixture(html,core);
 const html=await readFile(new URL('index.html',root),'utf8'),checks=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 check('Material reorder, insertion, deletion and missing references use current library indices',()=>{
  const f=fixture(html),m=f.mesh();f.library(['a','b']);f.invoke(m);assert.equal(f.words(m)[0],1);const first=m.materialTable;
  f.library(['b','a']);f.invoke(m);assert.equal(f.words(m)[0],2);assert.ok(first.destroyed);
  f.library(['new','b','a']);f.invoke(m);assert.equal(f.words(m)[0],3);
  f.library(['b']);f.invoke(m);assert.equal(f.words(m)[0],0,'deleted reference resolves Default');
  f.library(['b','a']);f.invoke(m);assert.equal(f.words(m)[0],2,'restored library reference resolves again');
 });
 check('Fresh native library records with unchanged ordering retain every compiled table and binding',()=>{
  const f=fixture(html),m=f.mesh();f.library(['a','b']);f.invoke(m);const table=m.materialTable,bindings=m.materialBindings,before={...f.counters};for(let i=0;i<1000;i++){f.library(['a','b']);f.invoke(m);}assert.equal(m.materialTable,table);assert.equal(m.materialBindings,bindings);assert.equal(f.counters.allocations,before.allocations);assert.equal(f.counters.groups,before.groups);assert.equal(f.counters.writes,before.writes);assert.equal(f.counters.releases,before.releases);
 });
 check('Library parameter writes reuse GPU bindings while buffer, atlas, sampler and layout replacements rebind exactly',()=>{
  const bind=Function(extractFunction(html,'materialLibraryBindings')+';return materialLibraryBindings;')();let groups=0,views=0;const atlas=()=>({createView:options=>({id:++views,options})}),r={device:{createBindGroup:descriptor=>{groups++;return descriptor;}}},state={data:{},atlas:atlas(),sampler:{},libraryLayout:{}};const first=bind(r,state);for(let i=0;i<10000;i++)assert.equal(bind(r,state),first);assert.equal(groups,1);assert.equal(views,8);for(const field of ['data','atlas','sampler','libraryLayout']){state[field]=field==='atlas'?atlas():{};const next=bind(r,state);assert.notEqual(next,first);assert.equal(next.entries[0].resource.buffer,state.data);assert.equal(next.entries[2].resource,state.sampler);assert.equal(next.layout,state.libraryLayout);}assert.equal(groups,5);
 });
 check('Rightmost whole-material tag resets earlier masks and later masks retain exact copied bits',()=>{
  const f=fixture(html),m=f.mesh();f.library(['a','b','c']);f.mask('earlier',[0xffffffff]);f.mask('later',[0x105,0x20]);
  m.materialTags=[{materialUID:'a'},{materialUID:'b',mask:'earlier'},{materialUID:'c'},{materialUID:'a',mask:'later'},{materialUID:'b',mask:'missing'}];m.appearanceKey='precedence';f.invoke(m);
  const w=f.words(m);assert.equal(w[0],3);assert.equal(w[1],1);assert.equal(w[16],1);assert.equal(w[17],20);assert.equal(w[18],24,'mask range is clipped to actual mesh triangles');assert.deepEqual([...w.slice(20,22)],[0x105,0x20]);assert.equal(m.materialBindings.grouped,true);
  m.materialTags=[{materialUID:'b'}];m.appearanceKey='whole:b';f.invoke(m);assert.equal(f.words(m)[0],2);assert.equal(f.words(m)[1],0);assert.equal(m.materialBindings.grouped,false);
 });
 check('New appearance/mask and native shading bind-group revisions refresh bindings',()=>{
  const f=fixture(html),m=f.mesh();f.library(['a','b']);f.mask('mask-one',[1]);m.materialTags=[{materialUID:'a'},{materialUID:'b',mask:'mask-one'}];m.appearanceKey='masked:one';f.invoke(m);const before=m.materialTable,group=m.materialBindings.groups.get(m).group;
  f.mask('mask-two',[2]);m.materialTags=[{materialUID:'a'},{materialUID:'b',mask:'mask-two'}];m.appearanceKey='masked:two';f.invoke(m);assert.ok(before.destroyed);assert.equal(f.words(m).at(-1),2);assert.notEqual(m.materialBindings.groups.get(m).group,group);
  const table=m.materialTable,groups=f.counters.groups;m.shadingBindGroup={};f.invoke(m);assert.equal(m.materialTable,table);assert.equal(f.counters.groups,groups+1);
 });
 check('A patch changing LOD between path tracing and raster rebinds only that replica in the same frame',()=>{
  const f=fixture(html),source=f.mesh(),m=f.mesh('copy',source);
  f.r.materialState=f.state;f.library(['a']);
  f.api.withRenderMaterials(()=>{
   const parent=f.invoke(source),before=f.invoke(m),table=m.materialTable,cache=f.api.currentRenderMaterialCache();
   cache.uv.set(m,{});cache.ensuredUV.set(m,{});
   m.positions=f.allocate('another tier');m.normals=f.allocate('tier normals');m.shadingBindGroup={};
   f.api.rebindPatchMaterials(m,{});
   assert.ok(!cache.uv.has(m)&&!cache.ensuredUV.has(m));
   assert.equal(f.invoke(source),parent);
   assert.notEqual(f.invoke(m),before);
   assert.equal(m.materialTable,table);
   assert.equal(f.binding(m,0).buffer,m.positions);
   assert.equal(f.binding(m,3).buffer,m.normals);
  });
 });
 check('UV replacement, geometry replacement and paged parts bind current native resources',()=>{
  const f=fixture(html),m=f.mesh();f.library(['a']);m.uv={resource:f.allocate('UV one')};f.invoke(m);assert.equal(f.binding(m,11).buffer,m.uv.resource);
  const old=m.materialBindings;m.uv={resource:f.allocate('UV two')};f.invoke(m);assert.notEqual(m.materialBindings,old);assert.equal(f.binding(m,11).buffer,m.uv.resource);
  m.positions=f.allocate('replacement positions');f.invoke(m);assert.equal(f.binding(m,0).buffer,m.positions);
  delete m.uv;f.invoke(m);assert.equal(f.binding(m,11).buffer,f.r.dummyReadBuffer);
  const p=f.mesh('paged');p.paged=true;p.positions={view:{identity:'paged geometry'}};p.parts=[{faceStart:0,normals:f.allocate('part normals'),renderIndices:f.allocate('part indices'),shadingBindGroup:{}}];f.invoke(p);assert.equal(f.binding(p,0,p.parts[0]).buffer,f.r.dummyBuffer);assert.equal(f.binding(p,6,p.parts[0]),p.positions.view);assert.equal(f.binding(p,3,p.parts[0]).buffer,p.parts[0].normals);
 });
 check('In-place bounds updates and replaced native projection records refresh exact mapping uniforms',()=>{
  const f=fixture(html),m=f.mesh();f.library(['a']);f.invoke(m);const initialBuilds=f.counters.projectionBuilds,uniform=m.mappingUniform,original=new Float32Array(uniform.bytes.buffer).slice();
  m.box.min[0]=-12;m.box.max[1]=37;f.invoke(m);assert.deepEqual([...f.floats(m).slice(4,7)],[-12,-3,-4]);assert.equal(f.counters.projectionBuilds,initialBuilds);assert.deepEqual(new Float32Array(uniform.bytes.buffer),original,'Model bounds do not size the projection');
  const custom=f.FM.I();custom[0]=4;custom[5]=5;custom[10]=6;custom[12]=12;f.projections.set(m.hashId,Array.from(f.FM.pack(custom)));f.invoke(m);assert.equal(m.mappingUniform,uniform);assert.deepEqual([...new Float32Array(uniform.bytes.buffer).slice(0,16)],[...Float32Array.from(f.FM.inv(custom))]);
  const writes=f.counters.writes;m.box.max[2]+=5;f.invoke(m);assert.equal(f.counters.writes,writes+1,'bounds update rebuilds tags but leaves explicitly authored projection unchanged');
  const changed=f.FM.I();changed[12]=7;f.projections.set(m.hashId,Array.from(f.FM.pack(changed)));f.invoke(m);assert.equal(new Float32Array(uniform.bytes.buffer)[12],-7);
  f.projections.delete(m.hashId);f.invoke(m);assert.notEqual(new Float32Array(uniform.bytes.buffer)[12],-7,'removing authored projection restores the metre repeat');
 });
 check('Translations reuse local projection bytes and bundle guards still detect basis, UV and authored mapping changes',()=>{
  const f=fixture(html),m=f.mesh(),order=f.library(['a']);
  f.state.mappedMaterials=new Set();f.state.group={};
  m.frameWorld[0]=2;m.frameWorld[4]=.35;m.frameWorld[10]=-3;
  f.invoke(m);
  const b=m.materialBindings,words=m.mappingWords;
  const draw={library:f.state.group,parts:[{indices:m.renderIndices,count:m.count,group:b.groups.get(m).group}],
    materialGuard:{mesh:m,bindings:b,shading:m.shadingBindGroup,library:f.state,order,posed:m.posed,
      wireEdges:m.splineWireEdges,mapped:false,transparent:false}};
  const same=()=>f.api.sameBundleMaterial(f.r,m,draw);
  const before={...f.counters};
  for(let i=0;i<128;i++){
    m.frameWorld=m.frameWorld.slice();
    m.frameWorld[12+i%3]=1e7+i;
    if(i%2)assert.equal(same(),true);
    else f.invoke(m);
    assert.equal(m.mappingFrameSource,m.frameWorld);
    assert.equal(m.mappingWords,words);
  }
  assert.equal(f.counters.projectionBuilds,before.projectionBuilds);
  assert.equal(f.counters.writes,before.writes);
  m.frameWorld=m.frameWorld.slice();m.frameWorld[4]+=.001;
  assert.equal(same(),false);f.invoke(m);
  assert.equal(f.counters.projectionBuilds,before.projectionBuilds+1);
  assert.notDeepEqual(m.mappingWords,words);
  assert.equal(same(),true);
  m.uv={resource:f.allocate('updated UV')};assert.equal(same(),false);delete m.uv;
  f.projections.set(m.hashId,Array.from(f.FM.pack(f.FM.I())));assert.equal(same(),false);f.invoke(m);
  assert.equal(same(),true);f.projections.delete(m.hashId);assert.equal(same(),false);
 });
 check('Source and nested replicas share tables, release only at the last user and leave no unused pool entries',()=>{
  const f=fixture(html),source=f.mesh(),copy=f.mesh('copy',source),nested=f.mesh('nested',copy);f.library(['a','b']);f.invoke(source);f.invoke(copy);f.invoke(nested);const table=source.materialTable,entry=source.materialTableEntry;assert.equal(copy.materialTable,table);assert.equal(nested.materialTable,table);assert.equal(entry.users.size,3);assert.equal(source.materialTables.size,1);
  f.api.releaseMaterialTable(copy);assert.equal(entry.users.size,2);assert.equal(table.destroyed,false);assert.equal(copy.materialTable,null);
  nested.materialTags=[{materialUID:'b'}];nested.appearanceKey='base:b';f.invoke(nested);assert.equal(source.materialTables.size,2);assert.notEqual(nested.materialTable,table);
  f.api.releaseMaterialTable(source);assert.ok(table.destroyed);assert.equal(source.materialTables.size,1);const second=nested.materialTable;f.api.releaseMaterialTable(nested);assert.ok(second.destroyed);assert.equal(source.materialTables.size,0);
  f.api.releaseMaterialTable(nested);assert.equal(source.materialTables.size,0,'repeated release is harmless');
 });
 check('Removing material tags releases the compiled table and returns the ordinary material path',()=>{
  const f=fixture(html),m=f.mesh();f.library(['a']);f.invoke(m);const table=m.materialTable;m.materialTags=[];assert.equal(f.invoke(m),null);assert.ok(table.destroyed);assert.equal(m.materialTableEntry,null);assert.equal(m.materialTables.size,0);
 });
 check('10000 unchanged mesh lookups perform no library scans, projection serialization, GPU allocations or writes',()=>{
  const f=fixture(html);f.library(Array.from({length:128},(_,i)=>i?'material-'+i:'a'));const m=f.mesh();f.invoke(m);const before={...f.counters},entry=m.materialTableEntry,bindings=m.materialBindings;
  for(let i=0;i<10000;i++){const result=f.invoke(m);assert.equal(result.bindings,bindings);}
  assert.equal(m.materialTableEntry,entry);for(const key of ['libraryScans','libraryReads','projectionBuilds','allocations','groups','writes','copies','releases'])assert.equal(f.counters[key],before[key],key+' remains bounded after warmup');
 });
 check('128-material index table is compiled once across 100 distinct appearances and reused by later source lookups',()=>{
  const f=fixture(html);f.library(Array.from({length:128},(_,i)=>'material-'+i));const meshes=Array.from({length:100},(_,i)=>{const m=f.mesh('mesh-'+i);m.materialTags=[{materialUID:'material-'+i}];m.appearanceKey='material-'+i;return m;});
  meshes.forEach(f.invoke);assert.equal(f.counters.libraryScans,2,'one index map scan and one key serialization per library revision');assert.equal(f.counters.libraryReads,256);
  f.library(['material-99',...Array.from({length:99},(_,i)=>'material-'+i)]);const scans=f.counters.libraryScans;meshes.forEach(f.invoke);assert.equal(f.counters.libraryScans-scans,2,'library reorder rebuilds shared indices once');assert.equal(f.words(meshes[99])[0],1);assert.equal(f.words(meshes[0])[0],2);
 });
 return {pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};
}
  return {materialBindingFixture: materialFixture, materialBindingCacheChecks};
})();
export {materialBindingFixture, materialBindingCacheChecks};

// Mesh render group cache
export async function meshRenderGroupCacheChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],details=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const source=extractFunction(html,'setFaceBase')+extractBetween(html,'function allocateDrawBinding(','function releaseBorrowed('),poseSource=extractFunction(html,'poseUniform');
  let sequence=0;const resource=()=>({id:++sequence}),pipeline=()=>({getBindGroupLayout:index=>({index,id:++sequence})});
  function fixture(){
   const calls={groups:0,poses:0,writes:[],allocations:0,throwAt:Infinity},device={limits:{minUniformBufferOffsetAlignment:256},queue:{writeBuffer:(buffer,offset,value,start=0,count=value.length)=>calls.writes.push({buffer,offset,data:Array.from(value.subarray(start,start+count))})},createBindGroup:descriptor=>{calls.groups++;if(calls.groups===calls.throwAt)throw Error('injected bind group failure');return {...resource(),descriptor};}},gpu={device,pipeline:pipeline(),edgePipeline:pipeline(),dummyBuffer:resource(),dummyReadBuffer:resource(),dummyTexture:{view:resource()},meshModePaged:resource(),meshModeBuffer:resource()},allocate=(_gpu,mesh)=>(label,size,usage)=>{calls.allocations++;const buffer={...resource(),label,size,usage};mesh.buffers.push(buffer);return buffer;},env={GPUBufferUsage:{UNIFORM:1,COPY_DST:2},makeGPUBuffer:(_d,descriptor)=>{calls.allocations++;return {...resource(),...descriptor};},meshAllocator:allocate,FM:{I:()=>new Float64Array(16)},writePoseUniform:(mesh,frame)=>{calls.poses++;mesh.poseWritten=frame;}},run=Function(...Object.keys(env),poseSource+source+';return Object.assign(meshRenderGroups,{setFaceBase});')(...Object.values(env)),mesh=(paged=false)=>({gpu,paged,buffers:[],faceBase:0,positions:paged?{view:resource()}:resource(),indices:resource(),normals:resource(),renderIndices:resource(),connected:{flags:resource()}});
   return {calls,gpu,mesh,run};
  }
  check('Ten thousand initial owners create one shading/edge pair each and repeated publication creates none',()=>{
   const {calls,gpu,mesh,run}=fixture(),rows=Array.from({length:10000},()=>mesh()),before=performance.now();for(const row of rows)run(gpu,row);assert.equal(calls.groups,20000);const writes=calls.writes.length,allocations=calls.allocations;for(let repeat=0;repeat<4;repeat++)for(const row of rows)run(gpu,row);assert.equal(calls.groups,20000);assert.equal(calls.writes.length,writes);assert.equal(calls.allocations,allocations);details.push({owners:rows.length,initialGroups:20000,unchangedCalls:40000,newGroups:0,ms:performance.now()-before});
  });
  check('Face-ID content updates remain visible through stable uniform bindings without creating groups',()=>{
   const {calls,gpu,mesh,run}=fixture(),row=mesh();run(gpu,row);const shading=row.shadingBindGroup,edge=row.edgeBindGroup,id=row.drawIds.get(0);run.setFaceBase(gpu,row,123);run(gpu,row);assert.equal(calls.groups,2);assert.equal(row.shadingBindGroup,shading);assert.equal(row.edgeBindGroup,edge);assert.equal(shading.descriptor.entries.find(e=>e.binding===8).resource,id);assert.deepEqual(calls.writes.at(-1),{buffer:id.buffer,offset:id.offset,data:[124]});
  });
  check('Every effective buffer, texture, mode, affine, wire, ID and pipeline replacement rebuilds both groups',()=>{
   const changes=[(g,m)=>m.positions=resource(),(g,m)=>m.indices=resource(),(g,m)=>m.normals=resource(),(g,m)=>m.connected.flags=resource(),(g,m)=>m.renderIndices=resource(),(g,m)=>g.dummyTexture.view=resource(),(g,m)=>g.meshModeBuffer=resource(),(g,m)=>m.objectFrame=resource(),(g,m)=>m.splineWireEdges=resource(),(g,m)=>m.drawIds.set(0,resource()),(g,m)=>g.pipeline=pipeline(),(g,m)=>g.edgePipeline=pipeline(),(g,m)=>g.device={...g.device}];
   for(const change of changes){const {calls,gpu,mesh,run}=fixture(),row=mesh();run(gpu,row);change(gpu,row);run(gpu,row);assert.equal(calls.groups,4);run(gpu,row);assert.equal(calls.groups,4);}
  });
  check('Default wire fallback and external shading/edge-group replacements invalidate cached bindings',()=>{
   const changes=[(g,m)=>g.dummyReadBuffer=resource(),(g,m)=>m.shadingBindGroup=resource(),(g,m)=>m.edgeBindGroup=resource(),(g,m)=>{m.splineWireEdges=resource();}];for(const change of changes){const {calls,gpu,mesh,run}=fixture(),row=mesh();run(gpu,row);change(gpu,row);run(gpu,row);assert.equal(calls.groups,4);}const f=fixture(),row=f.mesh();row.splineWireEdges=resource();f.run(f.gpu,row);row.splineWireEdges=null;f.run(f.gpu,row);assert.equal(f.calls.groups,4);
  });
  check('Paged parts bind effective texture resources and independently refresh changed parts',()=>{
   const {calls,gpu,mesh,run}=fixture(),row=mesh(true);row.parts=[{faceStart:0,normals:resource(),renderIndices:resource()},{faceStart:20,normals:resource(),renderIndices:resource()}];run(gpu,row);assert.equal(calls.groups,4);const other=row.parts[1].shadingBindGroup;row.parts[0].normals=resource();run(gpu,row);assert.equal(calls.groups,6);assert.equal(row.parts[1].shadingBindGroup,other);row.indices=resource();run(gpu,row);assert.equal(calls.groups,6,'paged index texture is not a shading binding');for(const change of [()=>row.positions.view=resource(),()=>gpu.dummyBuffer=resource(),()=>gpu.meshModePaged=resource()]){const n=calls.groups;change();run(gpu,row);assert.equal(calls.groups,n+4);}const entries=row.parts[0].shadingBindGroup.descriptor.entries;assert.equal(entries.find(e=>e.binding===0).resource.buffer,gpu.dummyBuffer);assert.equal(entries.find(e=>e.binding===2).resource.buffer,gpu.dummyBuffer);assert.equal(entries.find(e=>e.binding===6).resource,row.positions.view);
  });
  check('A new owner, COW mesh spread and copied parts never inherit an old owner binding certificate',()=>{
   const {calls,gpu,mesh,run}=fixture(),original=mesh();run(gpu,original);const clone={...original,buffers:[],objectFrame:null,drawIds:new Map(),connected:{flags:resource()}};run(gpu,clone);assert.equal(calls.groups,4);assert.notEqual(clone.shadingBindGroup,original.shadingBindGroup);assert.notEqual(clone.objectFrame,original.objectFrame);const part={faceStart:0,normals:resource(),renderIndices:resource()},a={...mesh(true),parts:[part]};run(gpu,a);const b={...a,buffers:[]};run(gpu,b);assert.equal(calls.groups,8,'the same part reused for another owner must rebind');const c={...b,parts:[{...part}]};run(gpu,c);assert.equal(calls.groups,10,'part spread must rebind');
  });
  check('Renderer identity is checked even if another renderer shares the same device and state map',()=>{
   const {calls,gpu,mesh,run}=fixture(),row=mesh();run(gpu,row);const other={...gpu};run(other,row);assert.equal(calls.groups,4);run(other,row);assert.equal(calls.groups,4);
  });
  check('A failed second construction publishes neither group nor certificate and retry rebuilds atomically',()=>{
   const {calls,gpu,mesh,run}=fixture(),row=mesh();run(gpu,row);const shading=row.shadingBindGroup,edge=row.edgeBindGroup;row.normals=resource();calls.throwAt=4;assert.throws(()=>run(gpu,row),/injected/);assert.equal(row.shadingBindGroup,shading);assert.equal(row.edgeBindGroup,edge);calls.throwAt=Infinity;run(gpu,row);assert.equal(calls.groups,6);assert.notEqual(row.shadingBindGroup,shading);assert.notEqual(row.edgeBindGroup,edge);run(gpu,row);assert.equal(calls.groups,6);const first=mesh();calls.throwAt=8;assert.throws(()=>run(gpu,first),/injected/);assert.equal(first.shadingBindGroup,undefined);assert.equal(first.edgeBindGroup,undefined);calls.throwAt=Infinity;run(gpu,first);assert.equal(calls.groups,10);
  });
  return {pass:true,native:false,checks,details};
 }catch(error){return {pass:false,native:false,checks,details,error:error.stack};}
}

// Render material frame cache
export async function renderMaterialFrameCacheChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],details=[],check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 try{
  const range=(a,b)=>extractBetween(html,a,b),scope=range('let renderMaterialCache=','function appearanceId('),appearance=range('function appearanceId(','function appearanceTags('),uv=range('function appearanceUVTag(','function uploadImportedUV('),transparent=range('function materialTransparent(','function clearMaterialTransparency('),frame=range('let renderClipCache=','function renderFrameNow(');
  const count={address:0,records:0,copy:0,write:0},Records=class extends Map{get(k){count.records++;return super.get(k);}},records=()=>new Records(),state={alphaAssets:new Map()},env={navigationScene:null,frameNavigation:null,navigationRevision:0,single:false,scene:{records:records()},renderer:{materialState:state,device:{queue:{writeBuffer(){count.write++;},submit(){}},createCommandEncoder:()=>({copyBufferToBuffer(){count.copy++;},finish(){return {};}})}},shadingMode:'solid',uvResources:new Map(),polygonResources:new Map(),FrameHash:{address(h,f){count.address++;return h+'|'+f;},K:{zero:'zero'},T:{float32:1}},nativeRecord:(id,type,value)=>({id,type,value}),makeGPUBuffer:(_device,descriptor)=>({...descriptor}),releaseGPU(){},GPUBufferUsage:{STORAGE:1,COPY_SRC:2,COPY_DST:4},frameReadHierarchy:read=>read(),renderFrameNow:()=>env.hook()},api=Function('env',`with(env){${scope}\n${appearance}\n${uv}\n${transparent}\n${frame}\nreturn {frame:renderFrame,scope:withRenderMaterials,invalidate:invalidateRenderMaterials,plugin:renderMaterialPluginPass,record:appearanceRecord,value:appearanceValue,put:putAppearance,uv:importedUV,ensure:ensureImportedUV,transparent:materialTransparent,get cache(){return renderMaterialCache;}};}`)(env),put=(h,f,value)=>env.scene.records.set(h+'|'+f,{value}),data={kind:'imported-uv',count:12,resource:{name:'original UV'}},mesh={hashId:'owner',count:6,triangleCount:2,materialTags:[{materialUID:'paint'}]},params=Array(13).fill(0);params[12]=1;put('owner','tags',['paintTag','uvTag']);put('paintTag','material',['paint']);put('uvTag','uv',data);put('paint','parameters',params);put('paint','maps',[]);
  await check('One synchronous native frame deduplicates repeated appearance and UV reads including absent fields',()=>{const before={...count};env.hook=()=>{for(let i=0;i<10000;i++){assert.equal(api.uv(mesh),data);assert.equal(api.ensure(mesh),data);assert.equal(api.transparent(mesh),false);assert.equal(api.value('missing','maps'),undefined);}};api.frame();assert.equal(api.cache,null);assert.ok(count.address-before.address<=8);assert.equal(count.address-before.address,count.records-before.records);details.push({reads:10000*4,addresses:count.address-before.address,recordReads:count.records-before.records});});
  await check('Outside a render frame reads remain live and no cache spans separate frames',()=>{const before=count.records;api.value('paint','parameters');api.value('paint','parameters');assert.equal(count.records-before,2);put('paint','parameters',[0,0,0,0,0,0,1]);env.hook=()=>assert.equal(api.transparent(mesh),true);api.frame();put('paint','parameters',params);env.hook=()=>assert.equal(api.transparent(mesh),false);api.frame();});
  await check('Canonical appearance publication invalidates reads, transparency and inherited UV within the same frame',()=>{env.hook=()=>{assert.equal(api.transparent(mesh),false);api.put('paint','parameters',1,[0,0,0,0,0,0,1]);assert.equal(api.transparent(mesh),true);assert.equal(api.uv(mesh),data);const next={...data,resource:{name:'new UV'}};api.put('uvTag','uv',1,next);assert.equal(api.uv(mesh),next);};api.frame();api.put('paint','parameters',1,params);api.put('uvTag','uv',1,data);});
  await check('Scene, renderer and records identities are checked before memoized reads are used',()=>{const scene=env.scene,renderer=env.renderer;env.hook=()=>{assert.equal(api.uv(mesh),data);env.scene={records:records()};assert.equal(api.uv(mesh),null);put('owner','tags',['uvTag']);put('uvTag','uv',data);env.renderer={...renderer,materialState:{alphaAssets:new Map()}};assert.equal(api.uv(mesh),data);env.scene.records=records();assert.equal(api.uv(mesh),null);};api.frame();env.scene=scene;env.renderer=renderer;});
  await check('Nested frame writes invalidate the restored outer snapshot and exceptions always clean the scope',()=>{env.hook=()=>{assert.equal(api.transparent(mesh),false);api.scope(()=>{api.put('paint','parameters',1,[0,0,0,0,0,0,1]);});assert.equal(api.transparent(mesh),true);throw Error('cancelled frame');};assert.throws(()=>api.frame(),/cancelled frame/);assert.equal(api.cache,null);api.put('paint','parameters',1,params);});
  await check('External plugin callbacks suspend reads and force a fresh snapshot after raw record changes',()=>{env.renderer.pluginViewports=new Map([['plugin',{}]]);env.hook=()=>{assert.equal(api.transparent(mesh),false);api.plugin(env.renderer,()=>{assert.equal(api.cache,null);put('paint','parameters',[0,0,0,0,0,0,1]);});assert.equal(api.transparent(mesh),true);};api.frame();env.renderer.pluginViewports.clear();put('paint','parameters',params);});
  await check('No material snapshot survives an asynchronous continuation',async()=>{await api.scope(async()=>{assert.ok(api.cache);assert.equal(api.transparent(mesh),false);await Promise.resolve();assert.equal(api.cache,null);put('paint','parameters',[0,0,0,0,0,0,1]);assert.equal(api.transparent(mesh),true);});put('paint','parameters',params);});
  await check('UV resizing publishes one current canonical resource and subsequent scoped queries see it',()=>{const oldCount=mesh.count;mesh.count=9;env.hook=()=>{assert.equal(api.uv(mesh),data);const next=api.ensure(mesh);assert.equal(next.count,18);assert.equal(api.uv(mesh),next);assert.equal(api.ensure(mesh),next);};api.frame();assert.equal(count.copy,1);mesh.count=oldCount;api.put('uvTag','uv',1,data);});
  await check('Material-state and alpha classification changes refresh transparency within a synchronous frame',()=>{put('paint','maps',['image']);const p=[...params];p[12]=0;put('paint','parameters',p);env.renderer.materialState.alphaAssets=new Map([['image',false]]);env.hook=()=>{assert.equal(api.transparent(mesh),false);env.renderer.materialState={alphaAssets:new Map([['image',true]])};assert.equal(api.transparent(mesh),true);env.shadingMode='wireframe';assert.equal(api.transparent(mesh),false);env.shadingMode='solid';};api.frame();put('paint','parameters',params);put('paint','maps',[]);});
  await check('Navigation planning and drawing share one mask and alpha decision per effective tag chain',()=>{
    const masked=[...params],blend=[...params];
    masked[6]=blend[6]=.5;masked[12]=2;
    put('cutout','parameters',masked);put('glass','parameters',blend);
    const tags=[{materialUID:'paint'},{materialUID:'cutout',mask:'region'}];
    const meshes=Array.from({length:1600},()=>({materialTags:tags}));
    let masks=0;
    Object.assign(env,{single:true,FrameViewWindows:new Map(),elementMode:'object',viewIndex:0,nodes:[],
      isSurfaceShading:()=>true,pathTracerWantsDisplay:()=>false,gizmoSession:null,editDrag:null,coreNumeric:null,
      editFinishing:false,FrameSpline:{drawing:false},sceneFrameDirty:true,poseEpoch:0,frameReadNodeIndex:null,
      pluginSurfaceStyle:()=>null,pluginSurfaceFilter:()=>null,
      polygonResources:{get(key){masks++;return key==='region'?{}:undefined;}}});
    env.scene.meshes=meshes;
    env.hook=()=>{
      assert.equal(env.frameNavigation.transparent,false,'Binary holes need no blend pass');
      for(const m of meshes){assert.equal(api.transparent(m),true);assert.equal(api.transparent(m,true),false);}
      assert.equal(masks,1,'One polygon resource read, including navigation planning');
      const m=meshes[0];
      m.materialTags=[{materialUID:'glass'},tags[1]];
      assert.equal(api.transparent(m),true);
      assert.equal(api.transparent(m,true),true,'A cutout above glass still needs a blend pass');
      m.materialTags=[{materialUID:'glass'},tags[0],{materialUID:'cutout',mask:'missing'}];
      assert.equal(api.transparent(m,true),false,'A whole opaque tag supersedes earlier glass');
      assert.equal(api.transparent(m),false,'Absent face masks do not create coverage');
      m.materialTags=tags;
      api.put('cutout','parameters',1,blend);
      assert.equal(api.transparent(meshes[1],true),true,'Changing a shared material invalidates all users');
    };
    api.frame();
    assert.equal(api.cache,null);
    env.single=false;
  });
  await check('Actual native material binding publication runs once per mesh in a frame while shared GPU state stays current',async()=>{const f=materialBindingFixture(html,await loadActualBrowserFrameWasmCore());f.r.materialState=f.state;f.library(['a']);const meshes=Array.from({length:1000},(_,i)=>f.mesh('mesh-'+i));meshes.forEach(f.invoke);const before=f.counters.materialCalls;f.api.withRenderMaterials(()=>{for(let repeat=0;repeat<4;repeat++)for(const m of meshes)f.invoke(m);});assert.equal(f.counters.materialCalls-before,meshes.length);details.push({materialQueries:4000,materialPublications:f.counters.materialCalls-before});f.api.withRenderMaterials(()=>{const m=meshes[0],first=f.invoke(m);m.materialBindings=null;assert.notEqual(f.invoke(m).bindings,first.bindings);});});
  return {pass:true,native:false,checks,details};
 }catch(error){return {pass:false,native:false,checks,details,error:error.stack};}
}

// Material thumbnail cache
export async function materialThumbnailCacheChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];const check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const thumbSrc=extractStatement(html,'const frameMaterialDefaults=')+'\n'+extractFunction(html,'frameMaterialThumbnailStamp')+'\n'+extractFunction(html,'materialThumbnail');let encodes=0,draws=0;
  const materials=[{uid:'default',name:'Default',h:0,s:0,l:50,emm:0,rough:50,metal:0,opac:0,bump:0},{uid:'metal',name:'Metal',h:30,s:80,l:40,emm:0,rough:10,metal:100,opac:0,bump:0}],cache=new Map();
  const document={createElement:()=>({getContext:()=>({}),toDataURL:()=>`data:image/png;fixture,${++encodes}`})};
  const api=Function('materials','materialThumbnails','document','renderMatToCanvas',thumbSrc+';return {thumbnail:materialThumbnail};')(materials,cache,document,()=>{draws++;});
  const first=api.thumbnail(0),at=performance.now();for(let i=0;i<10000;i++)assert.equal(api.thumbnail(0),first);timings.push({name:'10000 unchanged browser chips',ms:performance.now()-at,pngEncodes:encodes,previewDraws:draws});
  check('10000 unchanged material chips share one canvas without PNG readback',()=>{assert.equal(encodes,0);assert.equal(draws,1);});
  check('Name-only editing preserves the rendered preview',()=>{materials[0].name='Renamed';assert.equal(api.thumbnail(0),first);assert.equal(draws,1);});
  check('Undo/restoration object replacement preserves an unchanged visual fingerprint',()=>{materials[0]={...materials[0]};assert.equal(api.thumbnail(0),first);assert.equal(draws,1);});
  const second=api.thumbnail(1);materials.reverse();
  check('Material reordering follows stable UIDs instead of stale numeric slots',()=>{assert.equal(api.thumbnail(0),second);assert.equal(api.thumbnail(1),first);assert.equal(draws,2);assert.equal(encodes,0);});
  check('Every numeric preview input invalidates only the edited material',()=>{for(const field of ['h','s','l','emm','rough','metal','opac','bump','ior','sss']){const previous=api.thumbnail(1);materials[1][field]=(materials[1][field]??(field==='ior'?1.5:0))+1;assert.notEqual(api.thumbnail(1),previous);assert.equal(api.thumbnail(0),second);}});
  check('Replacing a base-color image invalidates its preview',()=>{const before=api.thumbnail(1);materials[1].map={complete:false,naturalWidth:0,naturalHeight:0,currentSrc:'',src:'one.png'};assert.notEqual(api.thumbnail(1),before);});
  check('Asynchronous image completion invalidates the initially untextured preview',()=>{const before=api.thumbnail(1);Object.assign(materials[1].map,{complete:true,naturalWidth:128,naturalHeight:128,currentSrc:'one.png'});assert.notEqual(api.thumbnail(1),before);});
  check('Changing the source of the same decoded image invalidates the preview',()=>{const before=api.thumbnail(1);Object.assign(materials[1].map,{currentSrc:'two.png',src:'two.png'});assert.notEqual(api.thumbnail(1),before);});
  check('Opacity image readiness and selected channel invalidate the preview',()=>{let before=api.thumbnail(1);materials[1].opacityMap={complete:true,naturalWidth:128,naturalHeight:128,currentSrc:'mask.png',src:'mask.png'};assert.notEqual(api.thumbnail(1),before);before=api.thumbnail(1);materials[1].opacityChannel=2;assert.notEqual(api.thumbnail(1),before);});
  check('Removing textures restores a newly rendered untextured preview',()=>{const before=api.thumbnail(1);materials[1].map=null;materials[1].opacityMap=null;assert.notEqual(api.thumbnail(1),before);});
  check('Explicit texture refresh clears preview reuse',()=>{const before=api.thumbnail(0);cache.clear();assert.notEqual(api.thumbnail(0),before);});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Instance UV bindings
export async function instanceUvBindingsChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Native-owner resolution and exact GPU copy commands; no hardware GPU executed.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const uvBlock=extractBetween(html,'function appearanceUVTag(','function uploadImportedUV(');
const inactiveCache=extractBetween(html,'let renderMaterialCache=null,','function appearanceId(');
const tags=new Map(),values=new Map(),copies=[],released=[],allocations=[];
const device={createCommandEncoder(){const commands=[];return {copyBufferToBuffer(...args){commands.push(args);},finish(){return commands;}};},queue:{submit(commands){for(const batch of commands)for(const [source,from,destination,to,size]of batch){copies.push({source,destination,size});destination.bytes.set(source.bytes.subarray(from,from+size),to);}}}};
const ensure=Function('appearanceValue','renderer','makeGPUBuffer','GPUBufferUsage','putAppearance','FrameHash','releaseGPU',inactiveCache+'\n'+uvBlock+';return ensureImportedUV;')((uid,field)=>{if(field==='faces')throw Error('UV resolution must never read material masks');if(field==='tags')return (tags.get(uid)||[]).map(t=>t.uid);if(field==='material'){for(const rows of tags.values()){const tag=rows.find(t=>t.uid===uid);if(tag)return tag.kind==='material'?['material']:undefined;}}return values.get(uid+':'+field);},{device},(device,descriptor)=>{const buffer={bytes:new Uint8Array(descriptor.size)};allocations.push(buffer);return buffer;},{STORAGE:1,COPY_SRC:2,COPY_DST:4},(uid,field,type,value)=>values.set(uid+':'+field,value),{T:{float32:5}},buffer=>{buffer.destroyed=true;released.push(buffer);});
const record=(uid,count)=>{const bytes=new Uint8Array(count*4),floats=new Float32Array(bytes.buffer);for(let i=0;i<count;i++)floats[i]=(i+1)/count;const value={kind:'imported-uv',resource:{bytes},count};values.set(uid+':uv',value);return value;};
const source={hashId:'source',count:6},copy={hashId:'copy',count:6,replicaSource:source},nested={hashId:'nested',count:6,replicaSource:copy};
assert.equal(ensure(nested),null,'unmapped occurrences retain cubic projection');
tags.set('source',[{uid:'sourceUV',kind:'uv'}]);const uv=record('sourceUV',12);
assert.equal(ensure(source),uv);assert.equal(ensure(copy),uv,'instance binds source corner resource');assert.equal(ensure(nested),uv,'nested instance binds exact resolved owner');assert.equal(allocations.length,0,'valid source resource is shared without copies');
tags.set('copy',[{uid:'copyUV',kind:'uv'}]);const own=record('copyUV',12);assert.equal(ensure(copy),own,'occurrence UV override wins');assert.equal(ensure(nested),own,'nested occurrence respects nearest override');assert.equal(ensure(source),uv,'override never changes canonical source');
copy.count=12;const resized=ensure(nested);assert.equal(resized.count,24);assert.equal(copy.uvSource,resized);assert.equal(copy.materialBindings,null);assert.ok(own.resource.destroyed);assert.equal(source.uvSource,undefined);assert.equal(ensure(source),uv);assert.equal(copies.length,1);assert.equal(copies[0].size,48);assert.deepEqual([...resized.resource.bytes.slice(0,48)],[...own.resource.bytes]);assert.ok(resized.resource.bytes.slice(48).every(value=>value===0),'new topology UV tail is zero initialized');
assert.equal(ensure(nested),resized);assert.equal(allocations.length,1,'subsequent occurrences reuse resized owner resource');
tags.delete('copy');source.count=9;const sourceResized=ensure(copy);assert.equal(sourceResized.count,18);assert.equal(source.uvSource,sourceResized);assert.equal(ensure(nested),sourceResized);assert.equal(released.length,2);assert.equal(copies.length,2);
console.log('PASS: Instance and nested UV ownership, nearest override precedence, canonical topology resizing, exact prefix GPU copy, zero tail and unchanged resource sharing (CPU only)');
    return finalizeCapturedScript("instanceUvBindings", _logs);
  })();
}

// Spline display lookup
export async function splineDisplayLookupChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 const check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const factory=Function(extractFunction(html,'createFrameSplineDisplayLookup')+';return createFrameSplineDisplayLookup;')();
  const displays=new Map(),lookup=factory(displays),data=()=>({vertices:{a:[0,0,0],b:[2,0,0]}});
  const make=(hash,cage=data())=>{const display={hash,data:cage,unboundCAD:cage};displays.set(hash,display);lookup.set(display);return display;};
  const live=make('live');
  check('CAD display lookup uses exact authored cage identity',()=>{
    assert.equal(lookup.get(live.data).find(d=>d.unboundCAD===live.data),live);
    assert.deepEqual(lookup.get(structuredClone(live.data)),[]);
  });
  check('Negative and positive lookup never scan unrelated displays',()=>{
    for(let i=0;i<10000;i++)make('unrelated'+i);
    displays.values=()=>{throw Error('Unexpected display scan');};
    assert.deepEqual(lookup.get(data()),[]);assert.deepEqual(lookup.get(live.data),[live]);
  });
  check('Preview replacement retires the previous cage identity',()=>{
    const old=live.data,next=data();lookup.set(live,next);
    assert.deepEqual(lookup.get(old),[]);assert.deepEqual(lookup.get(next),[live]);
  });
  check('A retired display cannot be reached through its old authored cage',()=>{
    displays.delete(live.hash);assert.deepEqual(lookup.get(live.data),[]);
  });
  check('Same-owner replacement selects only the published complete display',()=>{const next=make(live.hash);assert.deepEqual(lookup.get(live.data),[]);assert.deepEqual(lookup.get(next.data),[next]);});
  check('Deletion of another shared display leaves the current registration',()=>{const shared=data(),one=make('one',shared),two=make('two',shared);lookup.delete(one);assert.deepEqual(lookup.get(shared),[two]);lookup.delete(two);assert.deepEqual(lookup.get(shared),[]);});
  check('Unpublished pending displays are excluded',()=>{const pending={hash:'pending',data:data()};lookup.set(pending);assert.deepEqual(lookup.get(pending.data),[]);});
  check('Document clear releases all identity registrations',()=>{const n=make('last');lookup.clear();assert.deepEqual(lookup.get(n.data),[]);});
  return {pass:true,checks};
 }catch(error){return {pass:false,checks,error:error.stack};}
}

// Spline highlight work
export async function splineHighlightWorkChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Execute the owning selection/highlight synchronizer without a native GPU.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),source=extractBetween(html,'let splineHighlightState=null;','function clearSplineWire('),checks=[];
const core=await loadActualBrowserFrameWasmCore();
function fixture(count=10000){
 const counters={world:0,active:0,owners:0,allocations:0,writes:0},owners=new Map(),displays=new Map(),identity=[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
 const display=i=>{const d={hash:String(i),selection:new Set(),selectionRevision:0,lineValues:new Float32Array(6),ranges:new Map([['edge',{line:0,length:6}]]),data:{},buffers:[],groups:[]};prepare(env.renderer,d);return d;};
 const env={scene:{meshes:Array.from({length:count},()=>({objectFrame:{},splineHighlightActive:false}))},elementMode:'object',objectSelection:[],splineHover:null,renderer:{device:{queue:{writeBuffer(){counters.writes++;}}}},splineDisplays:displays,frameNodeByHash(hash){counters.owners++;return owners.get(hash);},objectWorld(){counters.world++;return identity;},FrameSpline:{isActive(){counters.active++;return false;},isEditable(){return true;},componentEdges(data,selection){return selection;},generatorSources(){return [];}},makeGPUBuffer(){counters.allocations++;return {};},GPUBufferUsage:{STORAGE:1,COPY_DST:2},releaseGPU(){},FrameWasmCore:core,FM:{...core.affine,inv:m=>core.inverseAffine(m),I:()=>identity}};
 env.splineWireToken=0;
 const bind=extractFunction(html,'bindPatchWire')+extractFunction(html,'splineWireTable');
 const {sync,prepare,register}=Function('env',`with(env){${source};${bind};return {sync:syncSplineHighlights,prepare:prepareSplineLineFlags,register:bindPatchWire};}`)(env);
 for(let i=0;i<count;i++){const d=display(i);displays.set(d.hash,d);owners.set(d.hash,{hash:d.hash});}
 return {env,counters,displays,display,sync,prepare,register};
}
function check(name,fn){fn();checks.push({name,pass:true});}
check('10000 inactive cages allocate once and camera/affine changes perform no world-frame or active-source queries',()=>{const f=fixture();f.sync();assert.equal(f.counters.allocations,10000);assert.equal(f.counters.world,0);assert.equal(f.counters.active,0);const before={...f.counters};for(let i=0;i<10;i++)f.sync();assert.deepEqual(f.counters,before);});
check('Edge selection uploads highlights and switching back clears exactly before entering the idle path',()=>{const f=fixture(2);f.sync();f.env.elementMode='edge';f.env.objectSelection=['0'];const d=f.displays.get('0');d.selection.add('edge');d.selectionRevision++;f.sync();assert.equal(d.lineStates[0],1);assert.equal(f.counters.world,2);f.env.elementMode='object';f.sync();assert.equal(d.lineStates[0],0);const before={...f.counters};f.env.splineHover={hash:'0',key:'edge',segment:true};f.sync();assert.deepEqual(f.counters,before,'irrelevant component hover does not rebuild zero object-mode edge states');});
check('New and same-count replacement displays allocate their current line flags in inactive modes',()=>{const f=fixture(3);f.sync();const before=f.counters.allocations;const next=f.display(1);assert(next.lineFlags);f.displays.set('1',next);f.sync();assert.equal(f.counters.allocations,before+1);assert(next.lineFlags);const added=f.display(9);f.displays.set('9',added);f.sync();assert.equal(f.counters.allocations,before+2);assert(added.lineFlags);});
check('A published cage has bindable flags before any camera or highlight pass and after a sample count change',()=>{
 const f=fixture(1),d=f.displays.get('0'),first=d.lineFlags;
 assert.ok(first);assert.equal(d.lineStates.length,1);
 d.groups.push(new Map());d.lineValues=new Float32Array(18);f.prepare(f.env.renderer,d);
 assert.ok(d.lineFlags);assert.notEqual(d.lineFlags,first);assert.deepEqual(d.buffers,[d.lineFlags]);
 assert.equal(d.groups.length,0);assert.equal(d.lineStates.length,3);assert.equal(f.counters.writes,0);
 f.prepare(f.env.renderer,d);f.sync();assert.equal(f.counters.allocations,2);
});
check('Transformed source highlights follow the exact wire slot and disappear on motion',()=>{
  const f=fixture(2),source=f.displays.get('0'),target=f.displays.get('1');
  f.env.elementMode='edge';f.env.objectSelection=['0'];
  source.lineValues[3]=1;
  source.selection.add('edge');
  target.lineValues.set([4,0,0,3,0,0]);
  const table=Function('FrameWasmCore',extractFunction(html,'splineWireTable')+';return splineWireTable;')(core)(target,0);
  const at=8*target.wireSlots[0]+3;
  let offset=3;
  f.env.objectWorld=h=>{const m=f.env.FM.I().slice();if(h==='0')m[12]=offset;return m;};
  f.env.FrameSpline.generatorSources=()=>[{instances:[],node:{nativeHash:'0'}}];
  f.sync();assert.equal(table[at],3);
  f.env.splineHover={hash:'0',key:'edge',segment:true};
  f.sync();assert.equal(table[at],7);
  offset=5;
  f.sync();assert.equal(table[at],1);
  offset=3;
  f.sync();assert.equal(table[at],7);
});
check('Fast Patch defers slot links until a source highlights and updates every ready tier',()=>{
 const f=fixture(3),source=f.displays.get('0'),target=f.displays.get('1'),other=f.displays.get('2');
 const mesh=f.env.scene.meshes[1],unused=f.env.scene.meshes[2];
 const lod=()=>({splineWireEdges:{},splineHighlightOffset:0}),tiers=[lod(),lod()];
 mesh.fastPatch={lods:new Map([[0,tiers[0]],[1,tiers[1]]])};mesh.splineWireEdges=tiers[0].splineWireEdges;
 unused.fastPatch={lods:new Map([[0,lod()]])};
 let hashes=0,links=0,fail=false;
 const writes=[];
 f.env.renderer.device.queue.writeBuffer=(buffer)=>writes.push(buffer);
 f.env.FrameWasmCore={...core,splineWire(...args){hashes++;return core.splineWire(...args);}};
 f.env.FrameSpline.generatorSources=o=>o.hash==='1'?[{node:{nativeHash:'0'},instances:[]}]:[];
 f.env.applyFastPatchWireTable=(_gpu,m,t,d)=>{
   if(fail)throw Error('Simulated binding failure');
   assert.equal(m,mesh);assert.equal(d,target);assert.ok(d.wireTable);links++;
   t.splineHighlightOffset=7;
 };
 f.register(unused,other);f.register(mesh,target);f.sync();
 for(let i=1;i<=15;i++){
   target.wireVersion=i;source.lineValues[3]=target.lineValues[3]=i;
   f.register(mesh,target);f.sync();
 }
 assert.equal(mesh.wireDisplayVersion,15);assert.equal(mesh.wireHighlightDisplay,target);
 f.env.elementMode='edge';f.env.objectSelection=['0'];f.sync();
 assert.equal(hashes,0);assert.equal(links,0);
 source.selection.add('edge');source.selectionRevision++;f.sync();
 assert.equal(hashes,1);assert.equal(links,2);
 assert.equal(mesh.wireHighlightTable,target.wireTable);assert.equal(mesh.splineHighlightActive,true);
 assert.equal(unused.wireHighlightTable,null);assert.equal(other.wireTable,null);
 f.register(mesh,target);f.sync();assert.equal(hashes,1);assert.equal(links,2);
 writes.length=0;f.env.splineHover={hash:'0',key:'edge',segment:true};f.sync();
 for(const t of tiers)assert.equal(writes.filter(b=>b===t.splineWireEdges).length,1);
 assert.equal(target.wireTable[8*target.wireSlots[0]+3],7);
 f.env.elementMode='object';f.sync();
 assert.equal(mesh.splineHighlightActive,false);
 target.wireVersion++;f.register(mesh,target);f.sync();
 assert.equal(mesh.wireHighlightTable,null);assert.equal(target.wireTable,null);
 f.env.elementMode='polygon';fail=true;assert.throws(f.sync,/Simulated binding failure/);
 assert.equal(mesh.wireHighlightTable,null);assert.equal(mesh.splineHighlightActive,false);
 fail=false;f.sync();
 assert.equal(mesh.splineHighlightActive,true);assert.equal(hashes,2);assert.equal(links,4);
});
check('Selected hover states remain exact in edge and polygon modes',()=>{const f=fixture(1);f.env.elementMode='polygon';f.env.objectSelection=['0'];f.env.splineHover={hash:'0',key:'edge',cell:true};const d=f.displays.get('0');d.selection.add('edge');f.sync();assert.equal(d.lineStates[0],3);f.env.splineHover=null;d.selectionRevision++;f.sync();assert.equal(d.lineStates[0],1);});
const report={pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/spline-highlight-work.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("splineHighlightWork", _logs);
  })();
}

// Spline navigation bounds
const {splineNavigationBoundsChecks} = (() => {
  // Exact owning navigation loop versus the same loop with its broadphase omitted.
// No browser/GPU, fixtures on disk, alternate sampling or polygon scene.

function runtime(html,FrameWasmCore){
 const FM=Function('FrameWasmCore','return ('+extractValue(html,'const FM=')+')')(FrameWasmCore);
 const env={FrameWasmCore,scene:{center:[0,0,0],scale:1},splineDisplays:new Map(),viewIndex:0,shadingMode:'isoparms',elementMode:'object',selected:new Set(),projectionCalls:0,reference:false,navigationScene:null,FM,
  frameNodeByHash:hash=>({id:hash}),splineShown:d=>d.visible!==false,FrameSpline:{isEditable:()=>true},objectWorld:hash=>env.splineDisplays.get(hash).world,splineProjectionKey:()=>'',splineProjection:d=>d.cache,frameViewKind:()=>env.ortho?2:0,
  cameraRay:(x,y)=>env.ortho?{origin:[x,-y,3.2],direction:[0,0,-1]}:{origin:[0,0,3.2],direction:[x,-y,-1]}};
 let source=extractBetween(html,'function projectSplineCached(','function curveReplicaDisplays(')+'\n'+extractBetween(html,'const splineNavigationSampleBoxes=','function splineSnapPoint(');
 assert.equal(countCode(source,'if(!splineNavigationBoxHit(d,cache,x,y,8,undefined,true))continue;'),1);
 source=replaceCode(replaceCode(replaceCode(source,'if(!splineNavigationBoxHit(d,cache,x,y,8,undefined,true))continue;','if(!reference&&!splineNavigationBoxHit(d,cache,x,y,8,undefined,true))continue;'),'of navigationSegmentRows(d,cache,x,y)','of (reference?d.samples:navigationSegmentRows(d,cache,x,y))'),'function projectedSplineSegment(cache,id,samples){','function projectedSplineSegment(cache,id,samples){projectionCalls++;');
 const api=Function('env',`with(env){${source};return {point:splineNavigationPoint,box:splineNavigationSampleBox,tree:navigationSegmentTree,screen:splineNavigationScreenBox,hit:splineNavigationBoxHit,project:projectSplineCached};}`)(env);
 const cache=(frame=FM.I(),options={})=>({frame,cx:0,cy:0,pixels:1,ortho:true,segments:new Map(),controls:new Map(),...options});
 const display=(hash,points,c=cache())=>({hash,world:c.frame,wireVersion:0,lineValues:new Float32Array(Math.max(0,points.length-1)*6),samples:new Map([['edge',points.map((position,i)=>({t:i/Math.max(1,points.length-1),position:[...position]}))]]),cache:c});
 const parity=(displays,x,y)=>{env.splineDisplays=new Map(displays.map(d=>[d.hash,d]));env.ortho=displays[0]?.cache.ortho;env.reference=true;env.projectionCalls=0;const original=api.point(x,y),before=env.projectionCalls;env.reference=false;env.projectionCalls=0;const fast=api.point(x,y),after=env.projectionCalls;assert.deepEqual(fast,original,'exact hash/segment/point/depth/distance');return {original,before,after};};
 return {api,env,FM,cache,display,parity};
}

async function splineNavigationBoundsChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),core=await loadActualBrowserFrameWasmCore(),f=runtime(html,core),checks=[],details={},check=(name,fn)=>{fn();checks.push({name,pass:true});};
 check('A sloped chord crosses the ray in front of the middle plane in either traversal direction',()=>{
  const a=[-1,0,2.2], b=[9,0,-5.8];
  for(const points of [[a,b],[b,a]]){
   const chord=f.display('slope',points,f.cache(f.FM.I(),{ortho:false}));
   const hit=f.parity([chord],0,0).original;
   assert.ok(Math.abs(hit.depth-1.8)<1e-12&&Math.abs(hit.point[0])<1e-12);
   for(const z of [1,2]){
    const plane=f.display('plane',[[-1,0,3.2-z],[1,0,3.2-z]],f.cache(f.FM.I(),{ortho:false}));
    assert.equal(f.parity([plane,chord],0,0).original.hash,z===1?'plane':'slope');
   }
  }
 });
 check('Median partitions retain authored hit order, tied boxes and conservative nonfinite leaves',()=>{
  const points=Array.from({length:8193},(_,i)=>[i%7===0?0:i%53,i%3===0?0:i%17,0]);points.at(-1)[0]=NaN;
  const rows=points.map((p,order)=>({min:p,max:p,order,value:order}));
  const tree=core.navigationIndex(rows,true),camera=[0,0,0,0,0,0,0,0,0,.8,0,7,0,1,400,200,.1,10];
  for(let x=0;x<55;x+=3){
   const hit=b=>b.max[0]>=x&&b.min[0]<=x+4&&b.max[1]>=3&&b.min[1]<=11;
   const accepts=id=>!Number.isFinite(points[id][0])||hit(rows[id]);
   const projection=f.cache(f.FM.I(),{pixels:1});
   const set=core.splineCandidates(tree,projection,x+2,-7,4);
   assert.deepEqual(set.filter(accepts),rows.map(r=>r.value).filter(accepts));
   const cone=core.raySurfaces(tree,{origin:[x,0,3],direction:[0,0,-1],clip:[0,4]},f.env.scene);
   const ray=id=>!Number.isFinite(points[id][0])||points[id][0]===x&&points[id][1]===0;
   assert.deepEqual(cone.filter(ray),rows.map(r=>r.value).filter(ray));
   camera[10]=x+2;
   core.setViewVolume(camera);
   const expected=rows.filter(b=>!Number.isFinite(b.min[0])||core.viewBox(b.min,b.max)).map(r=>r.value);
   assert.deepEqual(core.visibleSurfaces(tree),expected);
   // Exercise an allocation change and a cold return to both cached tables.
   core.navigationIndex(rows.slice(1,7),true);
   core.freeNavigationIndices();
   assert.deepEqual(core.visibleSurfaces(tree),expected);
  }
 });
 check('Outward screen intervals enclose Float64 points, including cancellation and subnormals',()=>{
  for(const x of [0,-0,Number.MIN_VALUE,-Number.MIN_VALUE,-1,1,1e-300,-1e20,1e300]){
   const c=f.cache(),p=[x,0,0],b=core.projectedSplineBox({min:p,max:p},c,x,0,0,true);
   assert.ok(b.valid&&b.minX<x&&b.maxX>x&&b.hit);
  }
 });
 check('Unclamped queries preserve exact hits outside each viewport edge and at the8CSS-pixel boundary',()=>{
  for(const points of [[[-12,0,0],[-10,0,0]],[[1010,0,0],[1012,0,0]],[[0,12,0],[0,10,0]],[[0,-1010,0],[0,-1012,0]]]){const d=f.display('outside',points);for(const offset of [-8,-7.999,0,7.999,8]){const p=new Float64Array(3);f.api.project(d.cache,points[0],p);const x=p[0]+(points[0][0]?offset:0),y=p[1]+(points[0][0]?0:offset);f.parity([d],x,y);}}
 });
 check('Bounds use actual double samples rather than scaled-handle extents or Float32 line copies',()=>{
  const d=f.display('double',[[1e12+.125,40,0],[1e12+.5,40,0]],f.cache(f.FM.I(),{cx:-1e12}));d.min=[1e12,0,0];d.max=[1e12,0,0];d.lineValues.fill(Math.fround(1e12));const out=f.parity([d],.25,-40);assert(out.original);assert.equal(out.original.hash,d.hash);assert(f.api.box(d).max[1]>d.max[1]);assert.notEqual(Math.fround(d.samples.get('edge')[0].position[0]),d.samples.get('edge')[0].position[0]);
 });
 check('Perspective near-eye crossing, uncertain depth and non-finite values fail open',()=>{
  for(const points of [[[0,0,3],[1,1,4]],[[0,0,3.2-Number.EPSILON*4],[1,1,3.2-Number.EPSILON*8]],[[Infinity,0,0],[1,1,0]]]){const d=f.display('eye',points,f.cache(f.FM.I(),{ortho:false,pixels:500}));assert.equal(f.api.hit(d,d.cache,1e6,-1e6),true);assert.equal(f.api.screen(d,d.cache).valid,false);}
  const rear=f.display('behind',[[0,0,5],[1,1,6]],f.cache(f.FM.I(),{ortho:false,pixels:500}));assert.equal(f.api.hit(rear,rear.cache,0,0,8,undefined,true),false);assert.equal(f.parity([rear],0,0).original,null);
  const d=f.display('nonfinite',[[0,0,0],[1,1,0]]);d.cache.frame[0]=NaN;assert.equal(f.api.hit(d,d.cache,1e6,1e6),true);assert.equal(f.api.hit(d,d.cache,NaN,0),true);
 });
 check('Display revision, line identity/length, sample-map replacement and mutable previews invalidate exact local bounds',()=>{
  let reads=0;const d=f.display('mutable',[[0,0,0],[1,1,0]]);for(const sample of d.samples.get('edge')){const p=sample.position;Object.defineProperty(sample,'position',{get(){reads++;return p;}});}const first=f.api.box(d);assert.equal(reads,2);for(let i=0;i<100;i++)assert.equal(f.api.box(d),first);assert.equal(reads,2);
  d.samples.get('edge')[0].position[0]=-90;d.wireVersion++;const second=f.api.box(d);assert.notEqual(second,first);assert.equal(second.min[0],-90);assert.equal(reads,5);
  for(const mutate of [()=>d.lineValues=new Float32Array(d.lineValues.length),()=>d.lineValues=new Float32Array(d.lineValues.length+6),()=>d.samples=new Map(d.samples),()=>d.samples.set('added',[{position:[400,0,0],t:0},{position:[401,0,0],t:1}])]){const old=f.api.box(d);mutate();assert.notEqual(f.api.box(d),old);}
  const old=f.api.screen(d,d.cache);d.samples.get('edge')[1].position[1]=500;d.wireVersion++;assert.notEqual(f.api.screen(d,d.cache),old);const projected=f.api.screen(d,{...d.cache,frame:f.FM.translation([100,0,0])});assert.notEqual(projected,old);
 });
 check('Packed display bounds preserve exact samples across empty, split, cloned and nonfinite rows',()=>{
  const blank=[Infinity,Infinity,Infinity,-Infinity,-Infinity,-Infinity];
  assert.deepEqual(core.sampleBounds(new Map()),Float64Array.from(blank));
  const lo=1e12+.125,hi=1e12+.5,z=Number.MIN_VALUE;
  const long=Array.from({length:12001},(_,i)=>({position:[i===0?lo:i===12000?hi:lo+.25,i===1?-z:z,-0]}));
  const d=f.display('split',[]);
  d.samples=new Map([['empty',[]],['long',long],[47,[{position:[-0,-0,-0]}]],['tail',[{position:[0,+0,+0]},{position:[-0,-0,-0]}]]]);
  assert.deepEqual(core.sampleBounds(d.samples),Float64Array.from([
   -0,-z,-0,hi,z,+0,...blank,lo,-z,-0,hi,z,-0,-0,-0,-0,-0,-0,-0,-0,-0,-0,+0,+0,+0]));
  const first=f.api.box(d),table=first.bounds;
  d.samples=structuredClone(d.samples);d.samples.get('long')[11999].position[0]=hi+7;
  const second=f.api.box(d);
  assert.notEqual(second,first);assert.equal(second.bounds,table);assert.equal(first.bounds,null);assert.equal(first.max[0],hi);assert.equal(second.max[0],hi+7);
  for(const invalid of [NaN,-NaN,-Infinity,Infinity]){
   long[8191].position[0]=invalid;
   const b=core.sampleBounds(new Map([[1,long],[2,[{position:[3,4,5]}]]]));
   assert.ok(b.subarray(0,12).every(Number.isNaN));
   assert.deepEqual(Array.from(b.subarray(12)),[3,4,5,3,4,5]);
  }
 });
 check('Several parked spline trees keep entry identity, insertion order and exact hit parity after reload',()=>{
  const items=[37,1033,73].map((count,j)=>{
   const d=f.display('multi'+j,[]);
   d.samples=new Map(Array.from({length:count},(_,i)=>{
    const x=i%21*100;
    return [i%2?'row'+(count-i):i,[{t:0,position:[x,0,0]},{t:1,position:[x+1,0,0]}]];
   }));
   const tree=f.api.tree(d);
   assert.deepEqual(tree.values,Array.from(d.samples));
   for(const [id,points] of tree.values)assert.equal(points,d.samples.get(id));
   return {d,tree,before:core.splineCandidates(tree,d.cache,100.5,0,8,true)};
  });
  assert.throws(()=>core.navigationIndex(items[0].tree.values,false,new Float64Array(6)),/Invalid navigation bounds/);
  for(const i of [0,2,1,2,0,1]){
   core.freeNavigationIndices();
   const {d,tree}=items[i],hits=core.splineCandidates(tree,d.cache,100.5,0,8,true);
   assert.equal(f.api.tree(d),tree);
   assert.deepEqual(hits,items[i].before);
   const crosses=([,row])=>row[0].position[0]===100;
   assert.deepEqual(hits.filter(crosses),tree.values.filter(crosses));
   for(const h of hits)assert.equal(h[1],d.samples.get(h[0]));
   assert.equal(f.parity([d],100.5,0).original.hash,d.hash);
  }
  const {d,tree}=items[0],before=tree.values[1];
  d.samples=structuredClone(d.samples);
  const clone=f.api.tree(d);
  assert.notEqual(clone,tree);assert.notEqual(clone.values[1][1],before[1]);
  for(const sample of clone.values[1][1])sample.position[0]+=5000;
  d.wireVersion++;
  const moved=f.api.tree(d);
  assert.notEqual(moved,clone);
  assert.ok(core.splineCandidates(moved,d.cache,5100.5,0,8,true).includes(moved.values[1]));
  assert.equal(core.splineCandidates(tree,d.cache,5100.5,0,8,true).length,0);
 });
 check('A cached projected box conservatively contains all actual sample and interior projections under shear/reflection/nonuniform frames',()=>{
  let seed=0x8923abcd;const random=()=>{seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed/4294967296;};let projected=0;
  for(let test=0;test<100;test++){
   const scale=f.FM.I();scale[0]=(test%2?-1:1)*(random()*3+.01);scale[5]=random()*4+.01;scale[10]=random()*2+.01;const frame=f.FM.mul(f.FM.translation([(random()-.5)*300,(random()-.5)*300,-1000-random()*1000]),f.FM.mul(f.FM.rotation([.3,.7,.2],random()*6),f.FM.mul(Object.assign(f.FM.I(),{4:random()*3-1.5}),scale))),points=Array.from({length:12},()=>[(random()-.5)*100,(random()-.5)*100,(random()-.5)*100]),d=f.display('random',points,f.cache(frame,{cx:(random()-.5)*1000,cy:(random()-.5)*1000,pixels:100+random()*10000,ortho:test%2===0})),box=f.api.screen(d,d.cache);assert.equal(box.valid,true);
   for(let j=0;j<40;j++){const p=j<points.length?points[j]:[0,1,2].map(k=>box.local.min[k]+random()*(box.local.max[k]-box.local.min[k])),q=new Float64Array(3);f.api.project(d.cache,p,q);assert(q[0]>=box.minX&&q[0]<=box.maxX&&q[1]>=box.minY&&q[1]<=box.maxY);projected++;}
   for(let j=0;j<points.length-1;j++){const a=new Float64Array(3),b=new Float64Array(3);f.api.project(d.cache,points[j],a);f.api.project(d.cache,points[j+1],b);for(const offset of [-8,0,8])f.parity([d],(a[0]+b[0])*.5+offset,(a[1]+b[1])*.5);}
  }details.randomProjectedPoints=projected;
 });
  check('Transform publication keeps the same dependencies for small and large groups and refits shared leaves once',()=>{
  const nodes=[{id:0,nativeHash:'root',type:'group'},{id:1,nativeHash:'m1',type:'mesh',parent:0}];
  const scene={meshes:[],topologyRevision:0},env={FrameWasmCore:core,scene,nodes,navigationScene:null,poseEpoch:0,
   frameLookupNode:id=>id,frameNodeByHash:h=>byHash.get(h),objectReference:v=>nodes[v],poseObjects:()=>nodes,
   flushReplicaPublication(){},pluginViewport:()=>false,movesSurfacePlacements:()=>false,splineDisplays:new Map()};
  const byHash=new Map(nodes.map(n=>[n.nativeHash,n]));
  const names=['transformPoseScope','fitNavigationBounds','retainObjectPose'];
  const {scope,retain}=Function('env','with(env){'+names.map(n=>extractFunction(html,n)).join('\n')+
   ';return {scope:transformPoseScope,retain:retainObjectPose};}')(env);
  const before={hashes:['root']},run=()=>scope(before,before.hashes);
  scene.meshes.push({hashId:'m1'});
  assert.equal(run().retain,true);
  for(let i=2;i<=1031;i++){
   const n={id:i,nativeHash:'m'+i,parent:0,type:'mesh'};
   nodes.push(n);byHash.set(n.nativeHash,n);scene.meshes.push({hashId:n.nativeHash});
  }
  const full=run();
  assert.equal(full.owners.size,1032);assert.equal(full.meshes.length,1031);
  assert.ok(full.retain);assert.equal(full,run());
  const segment={rows:[],boundsMin:[],boundsMax:[]};
  const rows=full.meshes.map((mesh,i)=>{
   mesh.boundsMin=[i-300, -i, 0];mesh.boundsMax=[i+200,i,1];
   const row={mesh,min:[0,0,0],max:[0,0,0]};segment.rows.push(row);return row;
  });
  const leaves=new Map(),tree=core.navigationIndex(rows.map((row,index)=>{
   const value={row,segment,index,posed:false};leaves.set(row.mesh,value);return {...row,value};
  }),true);
  env.navigationScene={scene,epoch:0,ready:true,surfaceTree:tree,surfaceLeaves:leaves};
  // This frustum reaches only the rightmost tip of the moving leaf.
  core.setViewVolume([0,0,0,0,0,0,0,0,0,32,1230,0,0,1,200,200,.1,10]);
  assert.deepEqual(core.visibleSurfaces(tree),[]);
  env.poseEpoch=1;assert.equal(retain(full),true);
  assert.deepEqual(segment.boundsMin,[-300,-1030,0]);assert.deepEqual(segment.boundsMax,[1230,1030,1]);
  const end=rows.at(-1).mesh;
  assert.deepEqual(core.visibleSurfaces(tree),[leaves.get(end)]);
  end.boundsMin=[0,0,0];end.boundsMax=[1,1,1];
  env.poseEpoch=2;assert.equal(retain({...full,meshes:[end]}),true);
  assert.deepEqual(segment.boundsMin,[-300,-1029,0]);assert.deepEqual(segment.boundsMax,[1229,1029,1]);
  assert.deepEqual(core.visibleSurfaces(tree),[]);
  end.boundsMin=[1230,0,0];end.boundsMax=[1231,1,1];
  env.poseEpoch=3;assert.equal(retain({...full,meshes:[end]}),true);
  assert.deepEqual(core.visibleSurfaces(tree),[leaves.get(end)]);
  nodes[1].type='target';scene.topologyRevision++;
  assert.equal(run(),null);
 });
 check('Exact patch bounds skip detached meshes and update nested copies without rescanning unrelated owners',()=>{
    const mesh=(x=0)=>({boundsMin:[x,0,0],boundsMax:[x+1,1,1],frameWorld:x||.01});
    const source={...mesh(),fastPatch:{},frameWorld:0},copy={...mesh(2),replicaSource:source},
      nested={...mesh(6),replicaSource:copy},rows=[source,copy,nested,...Array.from({length:10000},()=>mesh(4))];
    let scans=0;
    const scene={meshes:new Proxy(rows,{get(a,i){if(i===Symbol.iterator)scans++;return a[i];}}),
      boundsMin:[-5,-5,-5],boundsMax:[10,10,10]};
    rows.push({boundsMin:[-5,-5,-5],boundsMax:[10,10,10]});
    const env={scene,navigationScene:null,renderer:null,meshWorldMatrix:m=>m.frameWorld,
      localMeshBox:m=>({min:m.localBoundsMin,max:m.localBoundsMax}),
      transformedBox:({min,max},x)=>({min:[min[0]+x,min[1],min[2]],max:[max[0]+x,max[1],max[2]]})};
    const parts=['replicaOwner','trackSceneBounds','updateSceneBounds','patchReplicaTable','applyFastPatchExactBounds'];
    const put=Function('env','with(env){const patchReplicaTables=new WeakMap();'+
      parts.map(n=>extractFunction(html,n)).join('\n')+';return applyFastPatchExactBounds;}')(env);
    put({...mesh(),fastPatch:{}},[0,0,0],[20,20,20],false);
    assert.equal(scans,0);
    for(let i=1;i<=36;i++)put(source,[0,0,0],[i,1,1],true);
    assert.deepEqual(nested.boundsMax,[42,1,1]);
    assert.deepEqual(scene.boundsMax,[42,10,10]);
    assert.equal(scans,1);
    put(source,[0,0,0],[1,1,1],true);
    assert.equal(scans,2);
    assert.deepEqual(scene.boundsMax,[10,10,10]);
    const replacement={...mesh(7),replicaSource:source};
    scene.meshes=[source,copy,replacement,...rows.slice(3)];
    put(source,[0,0,0],[10,1,1],true);
    assert.deepEqual(nested.boundsMax,[7,1,1]);
    assert.deepEqual(replacement.boundsMax,[17,1,1]);
    assert.deepEqual(scene.boundsMax,[17,10,10]);
  });
 check('Far cages skip their actual segment scans while the full closest-hit result remains exact',()=>{
  const displays=Array.from({length:200},(_,i)=>f.display('cage'+i,[[i*1000,0,0],[i*1000+1,0,0]])),result=f.parity(displays,.5,0);assert(result.original);assert.equal(result.original.hash,'cage0');assert.equal(result.before,200);assert.equal(result.after,1);details.segmentCalls=result;
 });
 return {pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks,details};
}
  return {splineNavigationBoundsChecks};
})();
export {splineNavigationBoundsChecks};

// Replica source hierarchy
export async function replicaSourceHierarchyChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const FrameWasmCore=await loadActualBrowserFrameWasmCore();
  const source=actualSyncSource(html),I=()=>[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
  function fixture(count=10000){const rows=[{id:'root',nativeHash:'root',parent:null,type:'group',params:{},enabled:true,visible:true},...Array.from({length:count},(_,i)=>({id:'i'+i,nativeHash:'h'+i,parent:null,type:'instance',params:{object:'root'},enabled:true,visible:true}))],byId=new Map(rows.map(n=>[n.id,n])),byHash=new Map(rows.map(n=>[n.nativeHash,n]));let arrayReads=0;
   const nodes=new Proxy(rows,{get(target,key,receiver){if(typeof key==='string'&&/^\d+$/.test(key))arrayReads++;return Reflect.get(target,key,receiver);}}),scene={meshes:[],curveReplicas:[]};
   const env={FrameWasmCore,nodes,scene,renderer:{},polygonGenerator:()=>false,classifiedSurfaceWire:()=>false,draw:()=>{},FM:{I,inv:I,mul:I,fromEuler:I,equal:(a,b)=>a.length===b.length&&a.every((v,i)=>v===b[i])},node:id=>byId.get(id),objectReference:id=>byHash.get(id)||byId.get(id),meshLocalMatrix:()=>null,objectWorld:I,objectPivot:I,frameSoloContains:()=>true,FramePlugins:{owner:()=>null},FrameSpline:{generators:new Set(),states:new Map(),generatorSources:()=>[]},splineDisplays:new Map(),replicaPlacements:new Map(),surfaceSamplers:new Map(),disposeSurfaceSampler:()=>{},selectionScope:'objects',objectSelection:[],objectDescendants:()=>[],syncPoseWorld:()=>false,unionSelectionBounds:()=>null,replicaBuilding:false,splineLoadBatch:false,appearanceSignature:'',deferHoverMaps:()=>{},children:()=>{throw Error('Global children scan during replica synchronization');},descendants:()=>{throw Error('Global descendant scan during replica synchronization');}};
   const names=Object.keys(env),sync=Function(...names,source+';return syncReplicas;')(...Object.values(env));return {rows,nodes,scene,sync,reads:()=>arrayReads};
  }
  const f=fixture(),at=performance.now();f.sync();timings.push({name:'10000 independent native Instance owners using one source hierarchy',ms:performance.now()-at,ownerArrayReads:f.reads()});
  check('Ten thousand leaf Instances synchronize without global child or descendant scans',()=>{assert.equal(f.rows.find(n=>n.splineError)?.splineError,undefined);assert.equal(f.scene.meshes.length,0);assert.ok(f.reads()<150000);});
  check('A source inside an Instance subtree still rejects the dependency cycle',()=>{const c=fixture(1);c.rows[0].parent='i0';c.sync();assert.match(c.rows[1].splineError,/Instance requires an independent source/);});
  check('Hierarchy mutation between synchronizations is observed without a stale global index',()=>{const c=fixture(1);c.rows[0].parent='i0';c.sync();assert.ok(c.rows[1].splineError);c.rows[0].parent=null;c.sync();assert.equal(c.rows[1].splineError,undefined);});
  const children=new Map([['a',[{id:'b'}]],['b',[{id:'c'}]],['c',[{id:'a'}]]]),member=Function('sourceChildren',extractFunction(source,'sourceDescendant')+';return sourceDescendant;')(children);
  check('Nested membership checks terminate on malformed cyclic hierarchy',()=>{assert.equal(member('a','c'),true);assert.equal(member('a','missing'),false);assert.equal(member('leaf','a'),false);});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Replica visibility work
export async function replicaVisibilityWorkChecks({html:providedHTML}={}){
 const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
 const FrameWasmCore=await loadActualBrowserFrameWasmCore();
 const html=providedHTML??await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],details=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const source=actualSyncSource(html);
  const visSource=extractFunction(source,'vis');assert.ok(hasCode(source,'const ownerByHash=nodeByHash;'));
  const legacy="function vis(n,child=false){return !!n&&n.visible&&(n.enabled||FramePlugins.owner(n)?.viewport?.enabledAffectsVisibility===false||child&&(window.FrameSpline?.generators.has(n.type)||['cloner','symmetry'].includes(n.type)))&&(!n.parent||vis(node(n.parent),true));}",K={generators:new Set(['extrude','spline_patch','boolean'])},plugins={owner:n=>n.pluginParent?{viewport:{enabledAffectsVisibility:false}}:null},makeVis=(node,old=false)=>Function('node','FramePlugins','window',`const visibility=new WeakMap();${old?legacy:visSource};return vis;`)(node,plugins,{FrameSpline:K});
  check('Both completed visibility modes preserve disabled generator, Cloner, Symmetry and plugin-parent semantics',()=>{for(const type of ['group','extrude','cloner','symmetry','plugin'])for(const enabled of [false,true])for(const visible of [false,true]){const n={type,enabled,visible,parent:null,pluginParent:type==='plugin'},actual=makeVis(()=>null),old=makeVis(()=>null);for(const child of [false,true,false,true])assert.equal(actual(n,child),old(n,child),JSON.stringify({type,enabled,visible,child}));}const vis=makeVis(()=>null);for(const n of [null,undefined,false,0])assert.equal(vis(n),false);});
  check('Shared ancestry is read once per completed node mode rather than per occurrence',()=>{let reads=0;const rows=new Map(),depth=64,count=10000;for(let i=0;i<depth;i++){const parent=i?'p'+(i-1):null;rows.set('p'+i,{id:'p'+i,type:'group',visible:true,enabled:true,get parent(){reads++;return parent;}});}const leaves=Array.from({length:count},(_,i)=>({id:'i'+i,type:'instance',visible:true,enabled:true,get parent(){reads++;return 'p63';}})),vis=makeVis(id=>rows.get(id));for(let repeat=0;repeat<4;repeat++)for(const n of leaves)assert.equal(vis(n),true);assert.equal(reads,2*(count+depth)-1);details.push({occurrenceChecks:count*4,parentReads:reads,depth});});
  check('Later synchronization scopes see parent, visibility and enabled mutations without a persistent cache',()=>{const parent={id:'p',type:'group',visible:true,enabled:true,parent:null},child={type:'instance',visible:true,enabled:true,parent:'p'},lookup=id=>id==='p'?parent:null;assert.equal(makeVis(lookup)(child),true);parent.visible=false;assert.equal(makeVis(lookup)(child),false);parent.visible=true;parent.enabled=false;assert.equal(makeVis(lookup)(child),false);parent.type='extrude';assert.equal(makeVis(lookup)(child),true);child.parent='missing';assert.equal(makeVis(lookup)(child),false);});
  check('Visible hierarchy cycles retain the original failure and do not memoize incomplete results',()=>{const a={id:'a',type:'group',visible:true,enabled:true,parent:'b'},b={...a,id:'b',parent:'a'},vis=makeVis(id=>id==='a'?a:b);assert.throws(()=>vis(a),RangeError);b.parent=null;assert.equal(vis(a),true);});
  const I=()=>[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],owner=(id,type='instance',parent=null)=>({id,nativeHash:id,type,parent,visible:true,enabled:true,params:type==='instance'?{object:'source'}:type==='symmetry'?{X:true}:type==='cloner'?{type:'matrix','count x':2,'count y':1,'count z':1,'spacing x':5,'spacing y':0,'spacing z':0}: {}});
  function fixture(old=false){const group=owner('root','group'),cloner=owner('cloner','cloner','root'),symmetry=owner('symmetry','symmetry','root'),disabled=owner('disabled','extrude','root'),hidden=owner('hidden','group','root'),plugin=owner('plugin','plugin','root'),rows=[group,cloner,symmetry,disabled,hidden,plugin,owner('source','mesh','cloner'),owner('underDisabled','instance','disabled'),owner('underHidden','instance','hidden'),owner('underPlugin','instance','plugin'),owner('symInput','instance','symmetry'),owner('unrelated','instance','root')];disabled.enabled=false;hidden.visible=false;plugin.enabled=false;plugin.pluginParent=true;const solo=new Set(),byId=()=>new Map(rows.map(n=>[n.id,n])),node=id=>byId().get(id),mesh={hashId:'source',positions:{},indices:{},normals:{},renderIndices:{},vertexCount:3,triangleCount:1,count:3,connected:{flags:{},range:{}},version:1,geometryRevision:1,normalCount:1,localBoundsMin:[0,0,0],localBoundsMax:[1,1,1],boundsMin:[0,0,0],boundsMax:[1,1,1],buffers:[],replicaFlags:{size:16}},scene={meshes:[mesh],curveReplicas:[]},renderer={device:{queue:{writeBuffer(){}}}},env={FrameWasmCore,nodes:rows,scene,renderer,polygonGenerator:()=>false,classifiedSurfaceWire:()=>false,draw:()=>{},FM:{I,inv:I,mul:a=>a.slice(),fromEuler:I,equal:(a,b)=>a.length===b.length&&a.every((v,i)=>v===b[i]),translation:p=>{const m=I();m.splice(12,3,...p);return m;}},node,objectReference:id=>node(id),meshLocalMatrix:m=>m?.localOrigin?[1,0,0,0,0,1,0,0,0,0,1,0,...m.localOrigin,1]:null,objectRelativeFrames:requests=>requests.map(I),objectWorld:I,objectPivot:I,frameSoloContains:n=>!solo.has(n.id),FramePlugins:plugins,window:{FrameSpline:K},FrameSpline:{...K,states:new Map(),generatorSources:()=>[]},splineDisplays:new Map(),replicaPlacements:new Map(),surfaceSamplers:new Map(),disposeSurfaceSampler(){},selectionScope:'objects',objectSelection:['cloner'],selectedMeshes:[],selectedMesh:null,selectionBox:null,objectDescendants:hash=>[hash],syncPoseWorld:()=>false,objectBoundsUnion:()=>null,replicaBuilding:false,splineLoadBatch:false,appearanceSignature:'',deferHoverMaps(){},replicaResources:()=>[],gpuLeases:new Map(),meshAllocator:(_r,m)=>(label,size)=>{const b={label,size};m.buffers.push(b);return b;},GPUBufferUsage:{STORAGE:1,UNIFORM:2,COPY_DST:4,COPY_SRC:8},meshRenderGroups(){},disposeMesh(){},releaseGPU(){},publishTopology(){},clearFeatureDraws(){},clearPickGroups(){},refreshMaterialOwners(){},poseSplineLoadMesh(){}};const actual=old?replaceCode(source.replace(visSource,legacy),'const ownerByHash=nodeByHash;','const ownerByHash=new Map(owners.map(n=>[n.nativeHash,n]));'):source,sync=Function(...Object.keys(env),actual+';return syncReplicas;')(...Object.values(env));return {rows,node,scene,solo,sync,flags:()=>scene.meshes.map(m=>({hash:m.hashId,key:m.replicaKey,visible:m.frameVisible,consumed:m.frameSourceConsumed})),errors:()=>rows.filter(n=>n.splineError).map(n=>[n.id,n.splineError])};}
  check('Actual synchronization retains Instance, Cloner, Symmetry, disabled/hidden ancestry, Solo and unrelated visibility flags',()=>{const actual=fixture(),old=fixture(true),mutations=[f=>{},f=>f.solo.add('unrelated'),f=>f.node('hidden').visible=true,f=>f.node('disabled').type='group',f=>f.node('underHidden').parent='disabled',f=>{f.node('root').visible=false;},f=>{f.node('root').visible=true;f.node('cloner').enabled=false;}];for(const mutate of mutations){for(const f of [actual,old]){mutate(f);f.sync();}assert.deepEqual(actual.flags(),old.flags());assert.deepEqual(actual.errors(),[]);assert.deepEqual(old.errors(),[]);}assert.ok(actual.scene.meshes.some(m=>m.hashId==='symmetry'));});
  check('Requested synchronization still updates normal visibility of preserved unrelated owners',()=>{const actual=fixture(),old=fixture(true);for(const f of [actual,old]){f.sync();f.node('unrelated').visible=false;f.sync(new Set(['symInput']));}assert.deepEqual(actual.flags(),old.flags());assert.equal(actual.scene.meshes.find(m=>m.hashId==='unrelated').frameVisible,false);});
  return {pass:true,native:false,checks,details};
 }catch(error){return {pass:false,native:false,checks,details,error:error.stack};}
}

// Selected roots
export async function selectedRootsChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const frameWasm=await loadActualBrowserFrameWasmCore();
  const rootsBlock=extractBetween(html,'function roots(ids){','function treeOrder(');
  const lookupFactory=Function(extractFunction(html,'createFrameNodeLookup')+';return createFrameNodeLookup;')();let nodes=[],visits=0;const get=lookupFactory(()=>nodes),roots=Function('frameWasm','node',rootsBlock+';return roots;')(frameWasm,id=>{visits++;return get(id);});
  nodes=[{id:'a',parent:null},{id:'b',parent:'a'},{id:'c',parent:'b'},{id:'d',parent:null},{id:'e',parent:'missing'}];
  check('Selected descendants collapse under the nearest selected ancestor',()=>assert.deepEqual(roots(new Set(['c','a','b'])),['a']));
  check('Unselected intermediate owners do not break selected ancestry',()=>assert.deepEqual(roots(new Set(['c','a'])),['a']));
  check('Independent selected roots preserve input order',()=>assert.deepEqual(roots(new Set(['d','c'])),['d','c']));
  check('Missing owners and absent parents retain existing root semantics',()=>assert.deepEqual(roots(new Set(['missing','e'])),['missing','e']));
  check('Empty selection remains empty',()=>assert.deepEqual(roots(new Set()),[]));
  nodes=Array.from({length:10000},(_,i)=>({id:'n'+i,parent:i?'n'+(i-1):null}));visits=0;let at=performance.now();const all=roots(new Set(nodes.map(n=>n.id)));timings.push({name:'All 10000 selected owners in a deep hierarchy',ms:performance.now()-at,lookups:visits});
  check('Selecting all 10000 nested owners returns one root in linear lookups',()=>{assert.deepEqual(all,['n0']);assert.ok(visits<=20000);});
  nodes=Array.from({length:5000},(_,i)=>({id:'p'+i,parent:i?'p'+(i-1):null}));nodes.push(...Array.from({length:5000},(_,i)=>({id:'leaf'+i,parent:'p4999'})));visits=0;at=performance.now();const leaves=roots(new Set(nodes.slice(5000).map(n=>n.id)));timings.push({name:'5000 selected leaves sharing 5000 unselected ancestors',ms:performance.now()-at,lookups:visits});
  check('Shared unselected ancestry is traversed once per root selection calculation',()=>{assert.equal(leaves.length,5000);assert.ok(visits<=20000);});
  nodes=[{id:'x',parent:'y'},{id:'y',parent:'x'}];visits=0;
  check('Corrupt cyclic hierarchy is bounded instead of recursively overflowing',()=>{assert.deepEqual(roots(new Set(['x'])),['x']);assert.ok(visits<=4);});
  const nativeSource=extractFunction(html,'selectedRoots');
  const parents=new Map([['leaf','group'],['group','root'],['cloned',null]]),selection=[];let reads=0;
  const native=Function('frameWasm','objectSelection','transformParent',rootsBlock+'\n'+nativeSource+';return selectedRoots;')(frameWasm,selection,hash=>{reads++;return parents.get(hash);});
  check('Native empty and single-object gizmos read no parent records',()=>{assert.deepEqual(native(),[]);selection.push('leaf');assert.deepEqual(native(),['leaf']);assert.equal(reads,0);});
  check('Native transforms collapse selected ancestors and respect independent Cloner inputs',()=>{selection.push('root','cloned','leaf');assert.deepEqual(native(),['root','cloned']);assert.ok(reads<=5);});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Selection hierarchy work
export async function selectionHierarchyChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});},take=(start,end)=>extractBetween(html,start,end);
 try{
  let reads=0;const rows=Array.from({length:10000},(_,i)=>({id:'n'+i,nativeHash:'h'+i,parent:i?'n'+((i-1)>>1):null})),nodes=new Proxy(rows,{get(target,key,receiver){if(typeof key==='string'&&/^\d+$/.test(key))reads++;return Reflect.get(target,key,receiver);}}),selected=new Set(rows.map(n=>n.id));let call;
  const runtime=Function('frameWasm','nodes','selected','window',take('function createFrameNodeLookup(','const current =')+take('function descendants(id){','function treeOrder(')+take('function frameSelectEngineObjects(','function frameSyncEngineVisibility(')+';return {select:frameSelectEngineObjects,active:()=>frameReadNodeIndex};')(await loadActualBrowserFrameWasmCore(),nodes,selected,{frameEngine:{scene:{meshes:rows.map(n=>({hashId:n.nativeHash}))},selectObjects:(indices,options)=>{call={indices,options};return Promise.resolve();}}});
  reads=0;let at=performance.now();runtime.select();timings.push({name:'All10000 selected hierarchy closure',ms:performance.now()-at,ownerArrayReads:reads});
  check('All selected owners preserve every authored object hash and one geometry closure in bounded reads',()=>{assert.equal(call.indices.length,10000);assert.equal(call.options.objectHashes.length,10000);assert.deepEqual(call.options.objectHashes,rows.map(n=>n.nativeHash));assert.ok(reads<150000);assert.equal(runtime.active(),null);});
  check('Parent-only and mixed selections retain descendant geometry without changing explicit object hashes',()=>{selected.clear();selected.add('n1');selected.add('n3');selected.add('n9999');runtime.select(false);assert.deepEqual(call.options.objectHashes,['h1','h3','h9999']);assert.equal(call.options.flash,false);assert.equal(call.options.preserveTags,true);const expected=[];for(let i=0;i<rows.length;i++){let n=rows[i];while(n&&!selected.has(n.id))n=n.parent?rows[+n.parent.slice(1)]:null;if(n)expected.push(i);}assert.deepEqual(call.indices,expected);});
  check('Empty selection preserves empty native hashes and geometry selection',()=>{selected.clear();runtime.select();assert.deepEqual(call.indices,[]);assert.deepEqual(call.options.objectHashes,[]);});
  check('Render hierarchy scopes begin after authoring callbacks and end before native synchronization',()=>{
   const context={nodes:[{id:'parent',parent:null},{id:'child',parent:'parent'}],events:[],throwRead:false},source=take('let frameReadNodeIndex=null;','function frameLoadNodes('),renderLine=extractFunction(html,'render',findCode(html,'function render() {').start);
   const read=Function('context',source+`const nodes=context.nodes,window={};const assertScope=()=>{if(!frameReadNodeIndex)throw Error('Missing readonly hierarchy scope');context.events.push('read');};const FramePlugins={dispatch(){if(frameReadNodeIndex)throw Error('Authoring callback retained readonly scope');nodes[1].parent='other';context.events.push('author');}};const renderTree=()=>{assertScope();if(frameReadNodeIndex.byParent.get('other')?.[0]!==nodes[1])throw Error('Snapshot predates authoring callback');},renderAttributes=()=>{assertScope();if(context.throwRead)throw Error('render failed');},frameSyncMaterialUV=assertScope,syncHUD=assertScope,refreshTabActions=assertScope,frameRefreshAnimationUI=assertScope,frameSyncEngineVisibility=()=>{if(frameReadNodeIndex)throw Error('Native synchronization retained readonly scope');context.events.push('native');},frameSyncMaterials=()=>{};`+renderLine+';return {render,active:()=>frameReadNodeIndex};')(context);
   read.render();assert.equal(context.events[0],'author');assert.equal(context.events.at(-1),'native');assert.equal(read.active(),null);context.throwRead=true;assert.throws(()=>read.render(),/render failed/);assert.equal(read.active(),null);
  });
  const display=(i)=>{const d={hash:'d'+i,samples:new Map(),data:{vertices:{v0:[1,2,3],v1:[4,5,6]},segments:{s:{a:'v0',b:'v1'}}},controlKeys:['v0','h:s:ha','h:s:hb'],pointFlags:new Uint32Array([0,12,12]),flags:{id:i},selection:new Set()};d.emptyPointState={data:d.data,controls:d.controlKeys,flags:d.pointFlags,buffer:d.flags,hover:null};return d;},displays=new Map(Array.from({length:10000},(_,i)=>{const d=display(i);return[d.hash,d];})),writes=[];let selectedCalls=0;
  const selectionAPI=Function('splineDisplays','renderer','FrameSpline','FM','frameReadHierarchy',`let splineHover=null,selectionArea='viewport',selectionScope='objects',selectionBox=null,componentPivot=null,coordinateCache=null,sceneFrameDirty=false;const objectWorld=()=>null,notifyTransformUI=()=>{},draw=()=>{};${take('    function splineHandleVertex(','    function replicaDisplay(')};return {refresh:refreshSplineSelection,hover:value=>splineHover=value,bounds:()=>selectionBox};`)(displays,{device:{queue:{writeBuffer:(buffer,_offset,values)=>writes.push({buffer,values:Array.from(values)})}}},{selectedControls:(data,keys)=>{selectedCalls++;return [...keys].filter(k=>data.vertices[k]).map(k=>data.vertices[k]);},isEditing:()=>false},{point:(_matrix,p)=>p.map(v=>v+10)},fn=>fn());
  at=performance.now();selectionAPI.refresh(null,new Set());selectionAPI.refresh(null,new Set());timings.push({name:'Repeated empty component selection across10000 displays',ms:performance.now()-at,flagUploads:writes.length,selectedControlTraversals:selectedCalls});
  check('Unchanged empty component selection uploads no flags and traverses no control geometry',()=>{assert.equal(writes.length,0);assert.equal(selectedCalls,0);});
  check('Active vertex selection retains handle visibility and world component bounds',()=>{selectionAPI.refresh('d0',new Set(['v0']));assert.equal(writes.length,1);assert.deepEqual(writes[0].values,[1,4,12]);assert.deepEqual(selectionAPI.bounds(),{min:[11,12,13],max:[11,12,13],center:[11,12,13]});});
  check('Clearing the last component selection resets its flags exactly once',()=>{writes.length=0;selectionAPI.refresh(null,new Set());assert.equal(writes.length,1);assert.deepEqual(writes[0].values,[0,12,12]);writes.length=0;selectionAPI.refresh(null,new Set());assert.equal(writes.length,0);});
  check('Hover transitions on unselected controls are refreshed without stale highlights',()=>{selectionAPI.hover({hash:'d1',key:'v0'});selectionAPI.refresh(null,new Set());assert.deepEqual(writes.at(-1).values,[2,12,12]);writes.length=0;selectionAPI.refresh(null,new Set());assert.equal(writes.length,0);selectionAPI.hover(null);selectionAPI.refresh(null,new Set());assert.deepEqual(writes.at(-1).values,[0,12,12]);});
  check('Handle, control-array, GPU-buffer and cage replacement invalidate empty flag state',()=>{writes.length=0;const d=displays.get('d2');d.controlKeys=[...d.controlKeys,'v1'];d.pointFlags=new Uint32Array(4);d.flags={id:'replacement'};d.data=structuredClone(d.data);selectionAPI.hover({hash:'d2',key:'h:s:ha'});selectionAPI.refresh(null,new Set());assert.equal(writes.length,1);assert.deepEqual(writes[0].values,[0,14,12,0]);});
  const flags=Array.from({length:100},(_,i)=>({id:i})),meshes=Array.from({length:10000},(_,i)=>({hashId:'m'+i,connected:{flags:flags[i%100]}})),cleared=[];
  const apply=Function('scene','renderer','nodeBounds','unionSelectionBounds',`let objectPickCycle=null,selectionSignature='',preserveSelectionTags=false,coreNumeric=null,selectionScope='objects',objectSelection=[],componentPivot=null,measurementCache=null,selectedMeshes=[],selectedMesh=null,selectionBox=null,coordinateCache=null,elementMode='object',selectedTag=null;const selectedTags=new Set(),selected=new Set(),nodes=[];const objectOccurrenceTransform=()=>null,flushReplicaPublication=()=>{},clearBoxSelection=()=>{},flashObjectBounds=()=>{};${take('let replicaPublicationPending=null,replicaPublicationOwners=null;', 'function cancelReplicaPublication(')}${take('    function boundsOwnerIndex(','    function nodeBounds(')}${take('    function applyObjectSelection(','    async function selectObjects(')};return applyObjectSelection;`)({meshes},{device:{createCommandEncoder:()=>({clearBuffer:buffer=>cleared.push(buffer),finish:()=>({})}),queue:{submit:()=>{},writeBuffer:()=>{}}}},()=>({min:[0,0,0],max:[1,1,1]}),()=>({min:[0,0,0],max:[1,1,1]}));
  apply(meshes.map((_,i)=>i),{objectHashes:meshes.map(m=>m.hashId),flash:false});
  check('Shared occurrence selection masks clear once per GPU buffer across10000 selected meshes',()=>{assert.equal(cleared.length,100);assert.equal(new Set(cleared).size,100);});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// AI selection work
export async function aiSelectionWorkChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),line=extractFunction(extractFunction(html,'initializeFrameAI'),'choose');assert(line);
const events=[],env={selected:new Set(['old']),focusId:'old',anchorId:'old',selectedTag:{owner:'old'},selectedTags:new Set(['old:0']),selectionArea:'viewport',FrameSpline:{setSelection:(...a)=>events.push(['spline',...a])},clearMotionSelection:()=>events.push(['motion']),refreshSelection:()=>events.push(['selection']),scrollToFocus:()=>events.push(['reveal']),frameSyncMaterialUV:()=>events.push(['uv']),frameRefreshAnimationUI:()=>events.push(['animation']),frameSelectEngineObjects:()=>{events.push(['engine']);return 'selected';},render:()=>{throw Error('Selection must not dispatch documentChanged or request full-scene serialization/evaluation');}};vm.createContext(env);vm.runInContext(line,env);assert.equal(env.choose([{id:'a'},{id:'b'}]),'selected');assert.deepEqual([...env.selected],['a','b']);assert.equal(env.focusId,'a');assert.equal(env.anchorId,'a');assert.equal(env.selectedTag,null);assert.equal(env.selectedTags.size,0);assert.equal(env.selectionArea,'objects');assert.deepEqual(events.map(e=>e[0]),['motion','spline','selection','reveal','uv','animation','engine']);events.length=0;env.choose([]);assert.equal(env.selected.size,0);assert.equal(env.focusId,null);assert.equal(env.anchorId,null);assert.deepEqual(events.map(e=>e[0]),['motion','spline','selection','reveal','uv','animation','engine']);console.log('PASS: API object selection refreshes native selection, attributes, UV and animation state without a document mutation/evaluator sweep; empty selection clears focus and tags. CPU only.');
    return finalizeCapturedScript("aiSelectionWork", _logs);
  })();
}

// Baked cloner selection
export async function bakedClonerSelectionChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 try{
  const bakeBody=extractFunction(html,'bakeCloner'),fragment=extractFunction(html,'retainBorrowed')+'\n'+extractBetween(bakeBody,'const token=canonical.cowToken','scene.meshes.push(mesh)'),connectedSource=extractBetween(html,'function createConnectedState(','let selectionGeneration');
  assert.ok(fragment.length>500&&hasCode(connectedSource,'async function traverseConnected'));
  let nextId=0;const makeBuffer=descriptor=>({...descriptor,id:++nextId}),usage={STORAGE:1,COPY_SRC:2,COPY_DST:4,UNIFORM:8,INDIRECT:16,MAP_READ:32},workspace={capacity:12,a:makeBuffer({}),b:makeBuffer({}),control:makeBuffer({}),args:[makeBuffer({}),makeBuffer({})],buffers:[]},sourceFlags=makeBuffer({label:'source selection',size:16}),sourceGroups=[{wave:{resources:['indices','heads','next',sourceFlags]}},{wave:{resources:['indices','heads','next',sourceFlags]}}],canonical={vertexCount:12,triangleCount:20,positions:makeBuffer({}),indices:makeBuffer({}),heads:makeBuffer({}),next:makeBuffer({}),boundsMin:[0,0,0],boundsMax:[1,1,1],connected:{flags:sourceFlags,range:makeBuffer({}),workspace,groups:sourceGroups,a:workspace.a,b:workspace.b,control:workspace.control,args:workspace.args}},gpu={device:{limits:{maxComputeWorkgroupsPerDimension:65535},queue:{writeBuffer(){}}},connectedWorkspace:workspace,connected:{prepare:{name:'prepare'},wave:{name:'wave'}}},gpuLeases=new Map(),meshAllocator=(_gpu,mesh)=>(label,size,bufferUsage)=>{const buffer=makeBuffer({label,size,usage:bufferUsage});mesh.buffers.push(buffer);return buffer;},environment={canonical,child:{nativeHash:'copy'},renderer:gpu,gpuLeases,replicaResources:m=>[m.positions,m.indices],meshAllocator,GPUBufferUsage:usage},createCopy=source=>Function(...Object.keys(environment),source+'return mesh;')(...Object.values(environment)),copy=createCopy(fragment),oldCopy=createCopy(replaceCode(fragment,'workspace:null,groups:null,',''));
  assert.notEqual(copy.connected.flags,sourceFlags);assert.notEqual(copy.connected.range,canonical.connected.range);assert.equal(copy.connected.workspace,null);assert.equal(copy.connected.groups,null);checks.push({name:'Baking allocates private selection state and invalidates inherited connected bindings',pass:true});
  Object.assign(canonical,{wireDisplay:{name:'source display'},wireDisplayVersion:7,wireHighlightDisplay:{name:'source highlight'},wireHighlightTable:{name:'source cells'},splineWireEdges:makeBuffer({label:'source mutable highlights'}),splineHighlightOffset:4,splineHighlightActive:true,parts:[{splineWireEdges:makeBuffer({label:'source part highlights'}),splineHighlightOffset:8}]});const wireCopy=createCopy(fragment);
  for(const field of ['wireDisplay','wireDisplayVersion','wireHighlightDisplay','wireHighlightTable','splineWireEdges'])assert.equal(wireCopy[field],null,field);assert.equal(wireCopy.splineHighlightOffset,0);assert.equal(wireCopy.splineHighlightActive,false);assert.notEqual(wireCopy.parts,canonical.parts);assert.notEqual(wireCopy.parts[0],canonical.parts[0]);assert.equal(wireCopy.parts[0].owner,wireCopy);assert.equal(wireCopy.parts[0].splineWireEdges,null);assert.equal(wireCopy.parts[0].splineHighlightOffset,0);assert.equal(canonical.splineHighlightOffset,4);assert.equal(canonical.parts[0].splineHighlightOffset,8);assert.ok(canonical.wireHighlightTable);checks.push({name:'Baked owner and parts start with private unbound wire highlight metadata without changing their source',pass:true});
  const connectedEnv={GPUBufferUsage:usage,GPUMapMode:{READ:1},makeGPUBuffer:(_device,descriptor)=>makeBuffer(descriptor),releaseGPU(){},computeGroup:(_gpu,pipeline,resources)=>({pipeline,resources}),meshAllocator},traverse=Function(...Object.keys(connectedEnv),connectedSource+'return traverseConnected;')(...Object.values(connectedEnv));
  await traverse(gpu,copy,{},()=>false);
  assert.equal(copy.connected.workspace,workspace);assert.equal(copy.connected.groups.length,2);for(const group of copy.connected.groups){assert.equal(group.wave.resources[3],copy.connected.flags);assert.notEqual(group.wave.resources[3],sourceFlags);}assert.equal(canonical.connected.groups,sourceGroups);assert.equal(canonical.connected.flags,sourceFlags);checks.push({name:'Actual lazy connected setup binds both phases to the baked owner private flags',pass:true});
  const fresh=copy.connected.groups;await traverse(gpu,copy,{},()=>false);assert.equal(copy.connected.groups,fresh);checks.push({name:'The correctly rebound copy reuses groups while the workspace remains current',pass:true});
  await traverse(gpu,oldCopy,{},()=>false);assert.equal(oldCopy.connected.groups,sourceGroups);assert.notEqual(oldCopy.connected.flags,sourceFlags);assert.equal(oldCopy.connected.groups[0].wave.resources[3],sourceFlags);checks.push({name:'Historical baked copy is a negative control: matching workspace incorrectly preserves source flags',pass:true});
  Object.assign(canonical,{hashId:'patch',splineGenerated:true,splineCells:[[0,12]],splineFaceRanges:[[0,20]],splineCellSources:[{hash:'source-cage',cell:0,editable:true}],splineMaterialLayout:{edges:[['source-edge']]},faceBase:0,version:0});const polygonCopy=createCopy(fragment);polygonCopy.faceBase=20;
  for(const field of ['splineCells','splineFaceRanges','splineCellSources','splineMaterialLayout'])assert.equal(polygonCopy[field],null,field);assert.equal(polygonCopy.splineGenerated,false);assert.equal(canonical.splineCellSources[0].hash,'source-cage');checks.push({name:'Independent polygon copies retain no editable cage cell provenance or worker token',pass:true});
  const pickSource=extractFunction(html,'pickSplineCell'),space={meshes:[canonical,polygonCopy]},staleCopy=createCopy(replaceCode(fragment,'splineFaceRanges:null,splineCellSources:null,',''));staleCopy.faceBase=20;space.meshes[1]=staleCopy;let pickedFace=25;const pickEnvironment={scene:space,renderer:{device:{queue:{submit(){}},createCommandEncoder:()=>({copyBufferToBuffer(){},finish(){return {};}})}},viewIndex:0,canvas:{},frameViewportAt:()=>0,cameraRay:()=>({}),createRayPick:()=>({closest:{},encode(){},read:{async mapAsync(){},getMappedRange:()=>new Uint32Array([0,pickedFace,0,0]).buffer,unmap(){}}}),GPUMapMode:{READ:1},releaseGPU(){}},makePick=source=>Function(...Object.keys(pickEnvironment),source+'return pickSplineCell;')(...Object.values(pickEnvironment)),pickCell=makePick(pickSource);
  assert.equal(await pickCell(100,100),null);checks.push({name:'Native cell picking never redirects a hit polygon copy to inherited source cage provenance',pass:true});
  pickedFace=5;assert.deepEqual(await pickCell(100,100),{hash:'source-cage',cell:'cell:0'});checks.push({name:'Native generated patch hits still resolve their editable source cells',pass:true});
  pickedFace=25;const historicalPick=makePick(replaceCode(pickSource,'if(!m?.splineGenerated)return null;',''));assert.deepEqual(await historicalPick(100,100),{hash:'source-cage',cell:'cell:0'});checks.push({name:'Historical pick is a negative control: an independent polygon hit incorrectly selects original cage controls',pass:true});
  return {pass:true,checks};
 }catch(error){return {pass:false,checks,error:error.stack};}
}

// Affine source invalidation
export async function affineSourceInvalidationChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),FM=Function('FrameWasmCore','return ('+extractValue(html,'const FM=')+')')(await loadActualBrowserFrameWasmCore()),locals=new Map(),parents=new Map(),types=new Map(),refs=new Map(),pivots=new Map(),constraints=new Map(),worldOverrides=new Map();
const add=(hash,parent,matrix=FM.I(),type='group')=>{locals.set(hash,matrix);parents.set(hash,parent);types.set(hash,type);return hash;},parent=hash=>types.get(parents.get(hash))==='cloner'?null:parents.get(hash),world=hash=>worldOverrides.get(hash)||(parent(hash)?FM.mul(world(parent(hash)),locals.get(hash)):locals.get(hash))||FM.I(),near=(a,b)=>assert.ok(a.every((v,i)=>Math.abs(v-b[i])<=2e-8*Math.max(1,Math.abs(v),Math.abs(b[i]))));
add('root',null);add('stock','root',FM.translation([1000,20,-5]));add('family','stock',FM.translation([30,40,50]));add('source','family',FM.translation([4,5,6]),'spline');add('target','root',FM.translation([-80,7,13]));add('outer','target',FM.translation([21,-12,4]),'instance');add('inner','stock',FM.translation([17,2,3]),'instance');refs.set('familyRef',{nativeHash:'family'});refs.set('stockRef',{nativeHash:'stock'});pivots.set('family',FM.translation([2,3,4]));pivots.set('stock',FM.translation([5,6,7]));pivots.set('source',FM.translation([1,2,3]));
const relativeSource=extractBetween(html,'function objectRelativeFrame(','function splineInFrame('),occurrenceSource=extractBetween(html,'function splineOccurrenceInFrame(','function instanceCreationFrame(');
const api=Function('FM','objectLocal','transformParent','poseConstraints','frameNodeByHash','objectWorld','objectPivot','objectReference',relativeSource+occurrenceSource+';return {relative:objectRelativeFrame,occurrence:objectRelativeFrame,pivot:splineOccurrencePivot};')(FM,hash=>locals.get(hash)||FM.I(),parent,constraints,hash=>({type:types.get(hash)}),world,hash=>pivots.get(hash)||FM.I(),ref=>refs.get(ref));
const instances=[{nativeHash:'outer',params:{object:'stockRef'}},{nativeHash:'inner',params:{object:'familyRef'}}],legacyOccurrence=()=>{let matrix=world('source');for(let i=instances.length-1;i>=0;i--){const n=instances[i],ref=refs.get(n.params.object).nativeHash;matrix=FM.mul(FM.mul(world(n.nativeHash),FM.inv(FM.mul(world(ref),pivots.get(ref)||FM.I()))),matrix);}return FM.mul(FM.inv(world('target')),matrix);};
const baseline=api.relative('source','target'),nested=api.occurrence('source','target',instances),pivot=api.pivot('source','target',instances);
near(baseline,FM.mul(FM.inv(world('target')),world('source')));near(nested,legacyOccurrence());
for(let i=0;i<64;i++){
 const m=FM.mul(FM.translation([i*1e6+.13,-i*27.1,i*.73]),FM.rotation([1,2,3],i*.17));m[0]*=i%2?-1.7:1.7;m[1]*=i%2?-1.7:1.7;m[2]*=i%2?-1.7:1.7;m[4]+=.23;m[9]-=.11;locals.set('root',m);
 assert.deepEqual(api.relative('source','target'),baseline,'common ancestor affine cancels algebraically, with exact unchanged local bytes');assert.deepEqual(api.occurrence('source','target',instances),nested,'nested occurrence authoring signatures remain exact');assert.deepEqual(api.pivot('source','target',instances),pivot,'profile pivot remains exact across parent PSR/shear/reflection');near(api.occurrence('source','target',instances),legacyOccurrence());
}
locals.get('source')[12]+=.5;assert.notDeepEqual(api.relative('source','target'),baseline,'authored child transform still changes generator input');locals.get('source')[12]-=.5;
add('cloner','root',FM.translation([200,300,400]),'cloner');add('input','cloner',FM.translation([7,8,9]),'spline');near(api.relative('input','target'),FM.mul(FM.inv(world('target')),world('input')));assert.equal(parent('input'),null,'Cloner authored links are independent world frames');
constraints.set('source',{});worldOverrides.set('source',FM.mul(FM.translation([123,234,345]),FM.rotation([0,1,0],.9)));assert.deepEqual(api.relative('source','target'),FM.mul(FM.inv(world('target')),world('source')),'Target-constrained frames preserve evaluated-world fallback');constraints.clear();worldOverrides.clear();
constraints.set('root',{});const constrainedCommon=api.relative('source','target');worldOverrides.set('root',FM.mul(FM.translation([435,837,-22]),FM.rotation([0,1,0],.72)));assert.deepEqual(api.relative('source','target'),constrainedCommon,'constraint on common ancestor cancels and never enters world fallback');assert.deepEqual(api.pivot('source','target',instances),pivot,'common constrained ancestor cannot perturb profile pivots');constraints.clear();worldOverrides.clear();
types.set('family','render');worldOverrides.set('family',FM.mul(FM.translation([22,33,44]),FM.rotation([1,0,0],.7)));assert.deepEqual(api.relative('source','target'),FM.mul(FM.inv(world('target')),world('source')),'Camera leveling below common ancestor keeps evaluated-world semantics');types.set('family','group');worldOverrides.clear();locals.set('root',FM.I());

// Exercise the real batch collector against the scalar contracts above.
{
const packets=[];
const makePaths=Function('FM','objectLocal','transformParent','poseConstraints','frameNodeByHash','objectWorld',
  relativeSource+extractFunction(html,'replicaFrameTable')+';return replicaFrameTable;')(
  {...FM,relativeFrames:(rows,queries,...args)=>{
    packets.push([rows.length,queries.length]);
    return FM.relativeFrames(rows,queries,...args);
  }},hash=>locals.get(hash)||FM.I(),parent,constraints,hash=>({type:types.get(hash)}),world);
const paths=makePaths(),a=paths.get('source','target'),b=paths.get('family','target');
assert.equal(paths.get('source','target'),a);
paths.resolve();assert.deepEqual(packets,[[5,2]],'one row per ancestor and one query per distinct path');
assert.deepEqual(a.matrix,baseline);assert.deepEqual(b.matrix,api.relative('family','target'));
assert.equal(paths.get('source','target'),a);paths.resolve();assert.equal(packets.length,1);
locals.get('source')[12]+=.75;
const changedPaths=makePaths(),moved=changedPaths.get('source','target'),input=changedPaths.get('input','target');
changedPaths.resolve();assert.notDeepEqual(moved.matrix,a.matrix);
assert.deepEqual(moved.matrix,api.relative('source','target'));assert.deepEqual(input.matrix,api.relative('input','target'));
locals.get('source')[12]-=.75;
constraints.set('family',{});worldOverrides.set('family',FM.translation([7,8,9]));
const mixed=makePaths(),aimed=mixed.get('source','target'),common=mixed.get('source','family');
mixed.resolve();assert.deepEqual(aimed.matrix,api.relative('source','target'));assert.deepEqual(common.matrix,locals.get('source'));
constraints.clear();worldOverrides.clear();
parents.set('family','source');
const invalid=makePaths();invalid.get('source','target');assert.throws(()=>invalid.resolve(),/Invalid affine parent/);
const independent=invalid.get('input',null);invalid.resolve();assert.deepEqual(independent.matrix,locals.get('input'));
parents.set('family','stock');
}

// Execute the owning Boolean signature expression, including canonical GPU
// geometry identity and source-local occurrence transforms.
const a={id:'a',nativeHash:'source',enabled:true,visible:true,tags:[]},b={id:'b',nativeHash:'target',enabled:true,visible:true,tags:[]},n={nativeHash:'root',params:{op:'subtract'}},meshes=[a,b].map((node,i)=>({hashId:node.nativeHash,positions:{},indices:{},version:7,frameRevision:3,vertexCount:8,triangleCount:12,appearanceKey:'material-'+i})),scene={meshes},identities=new WeakMap();let serial=0;
const boolBody=extractFunction(html,'evaluateBoolean'),signatureSource=extractBetween(boolBody,'const signature=()=>frameReadHierarchy(','const key=signature();'),hierarchySource=extractBetween(html,'function frameReadHierarchy(','function frameLoadNodes(');
const signature=Function('n','roots','descendants','node','scene','FrameSpline','objectLocal','objectRelativeFrame','pluginIdentity','frameValueKey','let frameReadNodeIndex=null;const nodes=roots;'+hierarchySource+'\n'+extractBetween(html,'let replicaPublicationPending=','function cancelReplicaPublication(')+'\n'+signatureSource+';return signature;')(n,[a,b],()=>[],id=>[a,b].find(n=>n.id===id),scene,{shape:()=>null},hash=>locals.get(hash)||FM.I(),api.relative,object=>{let value=identities.get(object);if(!value)identities.set(object,value=++serial);return value;},value=>JSON.stringify(value));
const original=signature();meshes.forEach(m=>{m.version++;m.frameRevision++;});locals.set('root',FM.rotation([0,1,0],.37));assert.equal(signature(),original,'whole-root affine frame revisions cannot rebuild Boolean geometry');meshes[0].version++;assert.notEqual(signature(),original,'real canonical geometry revision invalidates Boolean');meshes[0].version--;meshes[0].positions={};assert.notEqual(signature(),original,'replacement geometry invalidates even with equal counts/revision');
console.log('PASS: exact local/LCA signature invariance through64common-root transforms, nested Instances/pivots, Cloner links, Target/Camera world fallbacks and affine-independent Boolean revisions');
    return finalizeCapturedScript("affineSourceInvalidation", _logs);
  })();
}

// Boolean signature work
export async function booleanSignatureWorkChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Exact Boolean operand metadata and work bounds, using the owning signature.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],take=(a,b)=>extractBetween(html,a,b),signatureSource=extractBetween(extractFunction(html,'evaluateBoolean'),'const signature=()=>frameReadHierarchy(','const key=signature();');
function fixture(extra=10000){let meshReads=0,ownerReads=0;const I=[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],rows=[{id:'bool',nativeHash:'B',parent:null,params:{op:'subtract'}},{id:'left',nativeHash:'L',parent:'bool',enabled:true,visible:true,tags:[]},{id:'child',nativeHash:'C',parent:'left',enabled:true,visible:false,tags:[{uid:'paint'}]},{id:'right',nativeHash:'R',parent:'bool',enabled:true,visible:true,tags:[]}],byId=new Map(rows.map(n=>[n.id,n])),canonical={version:10,frameRevision:3,positions:{},indices:{}},meshes=[{hashId:'L',appearanceKey:'left',version:4,frameRevision:2,positions:{},indices:{},vertexCount:3,triangleCount:1},{hashId:'C',replicaKey:'first',appearanceKey:'masked',replicaSource:canonical,replicaMatrix:I,vertexCount:4,triangleCount:2},{hashId:'C',replicaKey:'second',appearanceKey:'override',replicaSource:canonical,replicaMatrix:I,vertexCount:4,triangleCount:2},...Array.from({length:extra},(_,i)=>({hashId:'unrelated'+i}))],ids=new WeakMap();let next=0;
 const env={nodes:new Proxy(rows,{get(target,key,receiver){if(typeof key==='string'&&/^\d+$/.test(key))ownerReads++;return Reflect.get(target,key,receiver);}}),frameReadNodeIndex:null,frameLoadNodes:()=>null,window:{frameEngine:{}},scene:{meshes:new Proxy(meshes,{get(target,key,receiver){if(typeof key==='string'&&/^\d+$/.test(key))meshReads++;return Reflect.get(target,key,receiver);}})},n:rows[0],roots:[rows[1],rows[3]],node:id=>byId.get(id),FrameSpline:{shape:c=>({type:c.id,params:{}})},objectLocal:()=>I,objectRelativeFrame:()=>I,pluginIdentity:v=>{if(!ids.has(v))ids.set(v,++next);return ids.get(v);},frameValueKey:JSON.stringify};vm.createContext(env);vm.runInContext(take('    let replicaPublicationPending=', '    function cancelReplicaPublication(')+take('function frameReadHierarchy(','function frameLoadNodes(')+take('function descendants(id){','function roots(')+signatureSource+'\nfunction readSignature(){return signature();}',env);return {env,rows,meshes,canonical,I,read:()=>JSON.parse(env.readSignature()),counts:()=>({meshReads,ownerReads}),identity:env.pluginIdentity};}
function check(name,fn){fn();checks.push({name,pass:true});}
check('Boolean signatures preserve authored operand order, all occurrence rows, masks, affine frames and geometry-only canonical versions',()=>{const f=fixture(0),got=f.read(),left=f.meshes[0],row=(m,version,source=m)=>[m.replicaKey??null,m.appearanceKey,version,f.identity(source.positions),f.identity(source.indices),m.vertexCount,m.triangleCount,f.I,m.replicaMatrix||null,m.localOrigin||null];assert.deepEqual(got,[{op:'subtract'},[['left',[['L',true,true,{type:'left',params:{}},f.I,[],[row(left,2)]],['C',true,false,{type:'child',params:{}},f.I,[{uid:'paint'}],[row(f.meshes[1],7,f.canonical),row(f.meshes[2],7,f.canonical)]]]],['right',[['R',true,true,{type:'right',params:{}},f.I,[],[]]]]]]);assert.equal(f.env.frameReadNodeIndex,null);});
check('10000 unrelated surfaces are indexed once per synchronous signature without per-descendant mesh scans',()=>{const f=fixture();f.read();assert.deepEqual(f.counts(),{meshReads:10003,ownerReads:4});assert.equal(f.env.frameReadNodeIndex,null);});
check('Subsequent topology, occurrence order, parentage, material and true geometry changes are observed on the next signature read',()=>{const f=fixture(0),first=JSON.stringify(f.read());f.canonical.version++;assert.notEqual(JSON.stringify(f.read()),first);f.canonical.version--;assert.equal(JSON.stringify(f.read()),first);[f.meshes[1],f.meshes[2]]=[f.meshes[2],f.meshes[1]];assert.notEqual(JSON.stringify(f.read()),first);[f.meshes[1],f.meshes[2]]=[f.meshes[2],f.meshes[1]];f.rows[2].parent='right';const changed=f.read();assert.equal(changed[1][0][1].length,1);assert.equal(changed[1][1][1][1][0],'C');f.rows[2].parent='left';f.rows[2].tags=[];assert.notEqual(JSON.stringify(f.read()),first);f.rows[2].tags=[{uid:'paint'}];assert.equal(JSON.stringify(f.read()),first);});
check('Affine-only source version changes retain the same signature while resource replacement invalidates it',()=>{const f=fixture(0),first=JSON.stringify(f.read());f.canonical.version++;f.canonical.frameRevision++;assert.equal(JSON.stringify(f.read()),first);f.canonical.positions={};assert.notEqual(JSON.stringify(f.read()),first);});
const report={pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/boolean-signature-work.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("booleanSignatureWork", _logs);
  })();
}

// Boolean material signature
export async function booleanMaterialSignatureChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const FrameWasmCore = await loadActualBrowserFrameWasmCore();
    // Boolean operand material identities survive catalogue maintenance while all
// effective tag, occurrence, mask, frame and geometry dependencies remain exact.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
const take=(a,b)=>extractBetween(html,a,b);
const boolBody=extractFunction(html,'evaluateBoolean');
const signatureSource=extractBetween(boolBody,'const signature=()=>frameReadHierarchy(','const key=signature();'),canonical="c.tags.map(t=>{if(t.kind!=='material')return t;const {material,materialUID,...tag}=t;return [(materials[material||0]||materials[0]).uid,tag];})";assert(hasCode(signatureSource,canonical));
const legacySignature=replaceCode(signatureSource,canonical,'c.tags'),valueSource=keySource;
function fixture(){
 const I=[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],materials=['default','unused','A','B','C'].map(uid=>({uid})),tag=(uid,material,extra={})=>({uid,kind:'material',material,params:{},...extra}),rows=[
 {id:'ancestor',nativeHash:'ancestor',parent:null,type:'group',enabled:true,visible:true,tags:[tag('ancestor-tag',2)]},
 {id:'bool',nativeHash:'bool',parent:'ancestor',type:'boolean',params:{op:'subtract'},enabled:true,visible:true,tags:[]},
 {id:'left',nativeHash:'left',parent:'bool',type:'group',enabled:true,visible:true,tags:[]},
 {id:'leaf',nativeHash:'leaf',parent:'left',type:'spline_patch',params:{},enabled:true,visible:true,tags:[tag('leaf-tag',3,{materialUID:'stale-index-memo'}),{uid:'uv-tag',kind:'uv',params:{angle:7}}]},
 {id:'occurrence',nativeHash:'occurrence',parent:'left',type:'instance',params:{object:'source'},enabled:true,visible:true,tags:[]},
 {id:'right',nativeHash:'right',parent:'bool',type:'spline_patch',params:{},enabled:true,visible:true,tags:[tag('right-base',4),tag('right-mask',2,{mask:'face-set'})]},
 {id:'external-parent',nativeHash:'external-parent',parent:null,type:'group',enabled:true,visible:true,tags:[tag('external-tag',2)]},
 {id:'source',nativeHash:'source',parent:'external-parent',type:'spline_patch',params:{},enabled:true,visible:true,tags:[]}
 ],byId=new Map(rows.map(n=>[n.id,n])),mesh=hashId=>({hashId,version:10,frameRevision:3,positions:{},indices:{},vertexCount:8,triangleCount:12}),source=mesh('source'),leaf=mesh('leaf'),right=mesh('right'),occurrence={...mesh('occurrence'),replicaSource:source,replicaKey:'occurrence:source:0',replicaMatrix:[...I]},meshes=[source,leaf,right,occurrence],identities=new WeakMap();let serial=0,releases=0;
 const env={FrameWasmCore,materials,nodes:rows,n:rows[1],roots:[rows[2],rows[5]],scene:{meshes},frameReadNodeIndex:null,frameLoadNodes:()=>null,window:{frameEngine:{}},node:id=>byId.get(id),FrameSpline:{shape:n=>({type:n.type,params:n.params})},objectLocal:()=>I,objectRelativeFrame:()=>I,pluginIdentity:value=>{if(!identities.has(value))identities.set(value,++serial);return identities.get(value);},nativeValue:(hash,field)=>field==='parent'&&byId.get(hash)?.parent?[byId.get(hash).parent]:undefined,importedUV:()=>null,appearanceValue:()=>null,appearanceTags:hash=>(byId.get(hash)?.tags||[]).map(t=>t.kind==='material'?{uid:t.uid,kind:t.kind,materialUID:(materials[t.material||0]||materials[0]).uid,mask:t.mask||null,params:{}}:{uid:t.uid,kind:t.kind,params:t.params}),invalidateRenderMaterials:()=>{},releaseMaterialTable:()=>{releases++;},activeMaterial:3,materialAnchor:3,selectedMaterials:new Set([2,3]),materialThumbnails:new Map()};
 vm.createContext(env);vm.runInContext(valueSource+take('    let replicaPublicationPending=', '    function cancelReplicaPublication(')+take('function frameReadHierarchy(','function frameLoadNodes(')+take('function descendants(id){','function roots(')+take('    function refreshMaterialOwners(','    function releaseAppearance(')+take('function replaceMaterials(','function insertMaterialCopies(')+signatureSource+'\nfunction readSignature(){return signature();}\nfunction legacySignature(){'+legacySignature+'return signature();}',env);
 env.refreshMaterialOwners();return {env,rows,materials,meshes,source,leaf,right,occurrence,byId,I,read:()=>env.readSignature(),legacy:()=>env.legacySignature(),refresh:()=>env.refreshMaterialOwners(),replace:next=>env.replaceMaterials(next),tag,releases:()=>releases};
}
function check(name,fn){fn();checks.push({name,pass:true});}
check('Removing an unrelated catalogue entry preserves exact signatures and GPU-owned effective tag keys; previous source invalidated',()=>{const f=fixture(),before=f.read(),legacy=f.legacy(),keys=f.meshes.map(m=>m.appearanceKey);f.replace(f.materials.filter(m=>m.uid!=='unused'));f.refresh();assert.equal(f.read(),before);assert.notEqual(f.legacy(),legacy);assert.deepEqual(f.meshes.map(m=>m.appearanceKey),keys);assert.equal(f.rows[3].tags[0].material,2);assert.equal(f.rows[3].tags[0].materialUID,'B');});
check('Actual catalogue reorder and redundant materialUID repair preserve a tag reference to the same authored material',()=>{const f=fixture(),before=f.read(),byUID=new Map(f.materials.map(m=>[m.uid,m]));f.replace(['default','C','unused','B','A'].map(uid=>byUID.get(uid)));f.refresh();assert.equal(f.read(),before);assert.equal(f.rows[5].tags[0].material,1);assert.equal(f.rows[3].tags[0].materialUID,'B');});
check('A real material change uses the authoritative catalogue index even when a stale redundant UID still names the previous material',()=>{const f=fixture(),before=f.read();f.rows[3].tags[0].material=2;assert.equal(f.rows[3].tags[0].materialUID,'stale-index-memo');assert.notEqual(f.read(),before);f.refresh();assert(f.leaf.materialTags.some(t=>t.materialUID==='A'));});
check('Missing or deleted material indices retain the actual publication fallback to the first material',()=>{const f=fixture(),before=f.read();f.rows[3].tags[0].material=999;assert.notEqual(f.read(),before);f.refresh();assert.equal(f.leaf.materialTags[0].materialUID,'default');const fallback=f.read();f.rows[3].tags[0].material=undefined;assert.equal(f.read(),fallback);});
check('Material masks, arbitrary remaining tag fields and exact authored tag order still invalidate Boolean results',()=>{for(const mutate of [f=>f.rows[5].tags[1].mask='other-mask',f=>f.rows[5].tags[1].params.extra=17,f=>f.rows[5].tags.reverse(),f=>f.rows[3].tags.reverse(),f=>f.rows[3].tags[1].params.angle++]){const f=fixture(),before=f.read();mutate(f);assert.notEqual(f.read(),before);}});
check('Effective ancestor and canonical-source appearance still invalidates an untagged occurrence outside the operand authored ancestry',()=>{const f=fixture(),before=f.read(),oldKey=f.occurrence.appearanceKey;f.rows[6].tags[0].material=4;f.refresh();assert.notEqual(f.occurrence.appearanceKey,oldKey);assert.notEqual(f.read(),before);assert.equal(f.occurrence.materialTags[0].materialUID,'C');});
check('Occurrence overrides and their masks remain independent from canonical-source and ancestor tags',()=>{const f=fixture(),before=f.read();f.rows[4].tags=[f.tag('instance-override',4,{mask:'instance-mask'})];f.refresh();assert.notEqual(f.read(),before);assert.equal(f.occurrence.materialTags[0].mask,'instance-mask');assert.equal(f.occurrence.materialTags[0].materialUID,'C');const overridden=f.read();f.rows[4].tags[0].material=2;f.refresh();assert.notEqual(f.read(),overridden);assert.equal(f.source.materialTags[0].materialUID,'A');});
check('Geometry resources, canonical geometry revision and occurrence-relative placement retain independent invalidation',()=>{for(const mutate of [f=>f.source.positions={},f=>f.source.indices={},f=>f.source.version++,f=>f.occurrence.replicaMatrix[12]=2,f=>f.occurrence.triangleCount++]){const f=fixture(),before=f.read();mutate(f);assert.notEqual(f.read(),before);}const f=fixture(),before=f.read();f.source.version++;f.source.frameRevision++;assert.equal(f.read(),before);});
check('Nonmaterial authoring tags are not canonicalized or discarded',()=>{const f=fixture(),before=f.read();f.rows[3].tags.push({uid:'morph',kind:'morph',params:{mode:'Modelling',weight:1},material:7});assert.notEqual(f.read(),before);const added=f.read();f.rows[3].tags.at(-1).material=8;assert.notEqual(f.read(),added);});
const report={pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/boolean-material-signature.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("booleanMaterialSignature", _logs);
  })();
}

// Spline sample cache exact
const {splineSampleCacheExactChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function splineSampleCacheExactChecks(){
 const frameWasm=await loadActualBrowserFrameWasmCore();globalThis.frameWasm=frameWasm;
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],details=[],check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 try{
  const kernel=extractScript(html,'frame-spline-kernel'),factory=Function('return('+kernel+')')();
  const fixture=H.values.decode(await readFile(new URL('./scenes/spline-sample-cache-cages.value',import.meta.url))),sweep=fixture.owners.find(n=>n.type==='sweep'),sample=(K,d,id)=>K.sampleSplineSegment(d,id).map(q=>({t:q.t,position:q.position,exactTangent:q.exactTangent}));assert.equal(fixture.owners.length,4);
  await check('Production segment packets preserve exact knots, flags and positions',()=>{
   // Four authoring cages sampled before moving the whole span into C++
   // (embedded WASM sha256-zcGcajIRWpGUEo26aq4QC3sVL/MbEduM006JkSUOzzc=).
   const K=factory(),knots=createHash('sha256'),xyz=createHash('sha256');
   let count=0;
   for(const {data} of fixture.owners)for(const id of Object.keys(data.segments)){
    const rows=K.sampleSplineSegment(data,id);
    assert.deepEqual(frameWasm.sampleSplineSegment(data,id),rows);
    for(const row of rows){
     knots.update(Float64Array.of(row.t,+!!row.stationary,row.precisionLimited===undefined?-1:+row.precisionLimited));
     xyz.update(Float64Array.from(row.position));
     count++;
    }
   }
   assert.equal(count,1648);
   assert.equal(knots.digest('base64'),'G8OB2BcZcPm1xGfEkDKCFAHE5lfkJAd0mTvRYV5m6bc=');
   assert.equal(xyz.digest('base64'),'Gy9ADR1eoacahw/2X7ZuIj9j0/jwRgIIWNeP2HLzDHs=');
  });
  const mainKey=Function(keySource+'return frameValueKey;')();
  await check('Scene Control source preserves native cages, numeric runs and validation boundaries',()=>{
   const workerKey=Function('return ('+mainKey.toString()+')')();
   const values=[null,undefined,false,'0:;Ω',0,-0,NaN,Infinity,Number.MIN_VALUE,[],[3,'n3;',4,null,,false,[]],new Uint32Array([0,0xffffffff]),new Float64Array([0,-0,NaN,-Infinity]),Array.from({length:12000},(_,i)=>i+.125),...fixture.owners.map(o=>o.data)];
   for(const v of values)assert.equal(mainKey(v),workerKey(v));
   let nested=3;for(let i=0;i<16384;i++)nested=[nested];assert.equal(mainKey(nested),workerKey(nested));
   const cyclic=[];cyclic.push(cyclic);
   for(const key of [mainKey,workerKey]){assert.equal(key([nested]).length,3*16385+3);assert.throws(()=>key(cyclic),/Invalid value/);assert.throws(()=>key([1n]),/Invalid value/);}
  });
  await check('Similar Sweep edges stay distinct across cache warm orders',()=>{
   const K=factory(),expected={s4:0.162008163714332,sd:0.16200816371433246};
   for(const id of ['s4','sd','sd','s4'])assert.equal(sample(K,sweep.data,id)[1].t,expected[id]);
  });
  await check('In-place edits preserve tiny coordinates and translation-relative knots',()=>{
   const K=factory(),data=K.createSplineData(),q=K.addSplineSequence(data);
   const a=K.addSplineVertex(data,[0,0,0]),b=K.addSplineVertex(data,[20,0,0]),id=K.addSplineSegment(data,q,a,b);
   const edge=data.segments[id];edge.ha=[4,9,0];edge.hb=[-4,9,0];
   const base=sample(K,data,id);
   edge.ha[2]=1e-14;
   assert.ok(sample(K,data,id).some(row=>row.position[2]>0));
   edge.ha[2]=0;
   assert.deepEqual(sample(K,data,id),base);
   for(const p of Object.values(data.vertices))for(let i=0;i<3;i++)p[i]+=64;
   assert.deepEqual(sample(K,data,id).map(row=>row.t),base.map(row=>row.t));
   assert.notEqual(mainKey([16,[[0,-0,0]]]),mainKey([16,[[0,0,0]]]));
  });
  await check('Dense runs of unique live edits reuse WASM memory after warmup',()=>{
   const K=factory(),data=K.createSplineData(),q=K.addSplineSequence(data);
   const a=K.addSplineVertex(data,[0,0,0]),b=K.addSplineVertex(data,[20,0,0]),id=K.addSplineSegment(data,q,a,b);
   const edge=data.segments[id];edge.ha=[4,9,0];edge.hb=[-4,9,0];
   const run=()=>{
    for(let i=0;i<2052;i++){
     edge.ha[0]=4+i/1024;
     const rows=K.sampleSplineSegment(data,id);
     assert.equal(rows[0].t,0);assert.equal(rows.at(-1).t,1);
    }
   };
   run();const warm=frameWasm.diagnostics().memoryBytes;
   run();assert.equal(frameWasm.diagnostics().memoryBytes,warm);
  });
  await check('All four frozen native cages sample bit-exactly after unrelated history and reversed segment traversal',()=>{for(const row of fixture.owners){const K=factory();for(const other of fixture.owners.filter(n=>n!==row))for(const id of Object.keys(other.data.segments).reverse())sample(K,other.data,id);for(const id of Object.keys(row.data.segments).reverse())assert.deepEqual(sample(K,row.data,id),sample(factory(),row.data,id),row.name+':'+id);}});
  await check('Four real Sweep/Lathe builds match shared geometry across worker reuse and cold initialization',()=>{
   const warm=createSplineWorker(html,frameWasm);
   for(const row of fixture.owners){
    const args={type:row.type,inputs:row.inputs,params:{...row.shape.params,...row.type==='sweep'?{profilePivot:row.inputPivots[0]}:{}}};
    const {data,resolved}=warm('generate',args);
    const expected=frameWasm.compileFastPatchTopology(data,resolved,{
     mode:'cad',subdiv:0,lodScale:1,controls:true,cacheParameters:true,captureSubdivKey:true
    });
    // Whole plan equality includes the authored ID order, alias tasks, cap
    // diagonals, GPU controls, angular knots, masks and incidence tables.
    assert.throws(()=>warm('generate',{...args,patch:[0,-1]}),/device limits/);
    const direct=warm('generate',{...args,patch:[0,0]});
    assert.deepEqual(direct.data,data);
    assert.deepEqual(direct.resolved,resolved);
    assert.deepEqual(direct.compiled,expected);
    const a=compareWorkerCells(warm,frameWasm,data);
    const cold=createSplineWorker(html,frameWasm),b=compareWorkerCells(cold,frameWasm,cold('generate',args).data);
    assert.deepEqual(a.positions,b.positions,row.name+' positions');
    assert.deepEqual(a.indices,b.indices,row.name+' indices');
    assert.deepEqual(a.report.meshValidation,b.report.meshValidation);
    details.push({name:row.name,indexSHA256:createHash('sha256').update(a.indices).digest('hex')});
   }
  });
  return {pass:true,native:false,checks,details};
 }catch(error){return {pass:false,native:false,checks,details,error:error.stack};}
}
  return {splineSampleCacheExactChecks};
})();
export {splineSampleCacheExactChecks};


function createSplineWorker(html,core){
  const scripts=[core.splineWorkerRuntimeSource(),extractScript(html,'frame-spline-worker')];
  let reply,id=0;
  const receive=Function('globalThis','postMessage','let onmessage;\n'+scripts.join(';\n')+'\nreturn onmessage;')(
    {},(value,transfer=[])=>{
      assert.equal(reply,undefined,'Exactly one message per request');
      reply=structuredClone(value,{transfer});
      for(const buffer of transfer)assert.equal(buffer.byteLength,0,'Transferred geometry leaves the worker');
    });
  receive({data:{op:'init-wasm',module:core.compiledModule()}});
  assert.equal(reply,undefined);
  return (op,args={})=>{
    reply=undefined;
    receive({data:structuredClone({op,id:++id,...args})});
    assert.equal(reply?.id,id);
    if(reply.error)throw Error(reply.stack||reply.error);
    if(op==='resolve')assert.equal(reply.wasmStats.cageResolves,1);
    if(op==='generate'){
      assert.ok(reply.result.sgo instanceof Uint8Array);
      return core.decodeGenerator(reply.result,args.type==='sweep');
    }
    return reply.result;
  };
}
function compareWorkerCells(send,core,data){
  const cells=send('resolve',{data});
  assert.deepEqual(cells,core.resolveCage(data));
  const actual=core.buildSplineSurface(data,{cells}),expected=core.buildSplineSurface(data);
  assert.deepEqual(actual.positions,expected.positions);
  assert.deepEqual(actual.indices,expected.indices);
  assert.deepEqual(actual.report.meshValidation,expected.report.meshValidation);
  return actual;
}
export async function splineWorkerSingleMessageChecks(){
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
  const core=await loadActualBrowserFrameWasmCore(),send=createSplineWorker(html,core),checks=[];
  const zoo=buildZooScene({count:500}),path={
    version:2,approximation:{angle:15},next:10,vertices:{a:[0,0,0],b:[0,0,40]},
    segments:{e:{id:'e',a:'a',b:'b',ha:[10,0,12],hb:[-10,0,-12],soft:true,sequence:'q'}},
    sequences:[{id:'q',closed:false,first:'a',segments:['e']}],freeHandles:{}
  };
  for(const [type,params] of [['square',{'side 1':24,'side 2':17}],['circle',{diameter:12}],['text',{text:'A'}]]){
    const {data}=send('primitive',{type,params});
    assert.deepEqual(data,core.splinePrimitive(type,params,true).data);
    assert(compareWorkerCells(send,core,data).indices.length>0);
    checks.push({name:type+' worker preserves the profile and its cells',pass:true});
  }
  for(const type of ['cube','cylinder','tube','sphere','capsule','nut','washer','bolt']){
    const params=zoo.objects.find(n=>n.type===type).params;
    const {data,resolved}=send('primitive',{type,params,resolve:true});
    assert(resolved?.fills?.length);
    assert(compareWorkerCells(send,core,data).indices.length>0);
    checks.push({name:type+' worker matches the shared builder',pass:true});
  }
  for(const args of [
    {type:'extrude',params:{offset:23,'start cap':true,'end cap':true},inputs:[ringCage(8)]},
    {type:'lathe',params:{angle:270},inputs:[ringCage(5,18)]},
    {type:'sweep',params:{movement:'tangent'},inputs:[ringCage(4),path]}
  ]){
    const {data}=send('generate',args);
    assert(compareWorkerCells(send,core,data).indices.length>0);
    checks.push({name:args.type+' generated cage resolves the same ordered cells',pass:true});
  }
  const params={movement:'tangent'},inputs=[ringCage(4),structuredClone(path)];
  const sweep=(data,options=params)=>send('generate',{type:'sweep',inputs:data,params:options});
  const first=sweep(inputs),reuse=(base,parts,options=params)=>core.reuseSweep(base.data,base.resolved,parts,options);
  inputs[0].approximation.angle=23.51;
  inputs[1].approximation.angle=8.25;
  inputs[1].segments.e.approximation={angle:8.25};
  const updated=reuse(first,inputs);
  assert.equal(updated.data.vertices,first.data.vertices);
  assert.equal(updated.resolved.fills,first.resolved.fills);
  assert.deepEqual(updated,sweep(inputs));
  assert.equal(first.data.approximation.angle,15);
  assert.equal(core.reuseSweep(first.data,updated.resolved,inputs,params),undefined);
  for(const change of [
    ([ring])=>ring.vertices.v0[0]+=1e-13,
    ([ring])=>ring.segments.s1.boundary=true,
    ([ring])=>ring.segments.s1.approximation={angle:7},
    ([ring])=>ring.sequences[0].segments.reverse(),
    ([ring])=>ring.segments=Object.fromEntries(Object.entries(ring.segments).reverse()),
    (parts,options)=>options.movement='parallel'
  ]){
    const parts=structuredClone(inputs),options={...params};
    change(parts,options);
    const {packed}=reuse(updated,parts,options);
    assert.ok(packed instanceof Uint8Array);
    assert.deepEqual(sweep(packed,options),sweep(parts,options));
  }
  checks.push({name:'Sweep shares the control net only for matching inputs and uniform angles',pass:true});
  const data=gridCage(3,3,10,2);
  const initial=compareWorkerCells(send,core,data);
  assert.throws(()=>send('surface',{data}),/Unknown spline operation/);
  Object.values(data.vertices)[0][0]+=.5;
  const moved=compareWorkerCells(send,core,data);
  assert.notDeepEqual(moved.positions,initial.positions);
  checks.push({name:'Failed and repeated requests retain no stale surface state',pass:true});
  return {pass:true,native:false,checks};
}

// Spline evaluation session
  // Own native evaluator/session guards; no GPU is destroyed by this CPU test.

export async function splineEvaluationSessionChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],line=extractFunction(html,'requireEvaluationScene');assert(line);const requireCurrent=Function(line+';return requireEvaluationScene;')(),check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 await check('Active evaluation keeps its scene while replacements and retired GPU sessions abort with the primary loss message',()=>{const space={gpu:{dead:false}},engine={scene:space};requireCurrent(engine,space);engine.scene={gpu:{}};assert.throws(()=>requireCurrent(engine,space),e=>e.name==='AbortError'&&/scene changed/.test(e.message));engine.scene=space;space.gpu.dead=true;space.gpu.loss={reason:'unknown',message:'Descriptor heap allocation failed'};assert.throws(()=>requireCurrent(engine,space),e=>e.name==='AbortError'&&e.message===space.gpu.loss.message);engine.scene=null;assert.throws(()=>requireCurrent(engine,space),e=>e.name==='AbortError'&&e.message===space.gpu.loss.message);});
 const body='let checkedAll=false,scope=null;const syncedAtEntry=true,dirty=false,publicationChanged=true,booleanVisibilityChanged=false;'+extractBetween(html,'const finishRecordBatch=engine.beginSplineRecordBatch(scope);','if (!scope && !drawing');
 await check('A loss during an awaited build closes the record batch and prevents old bounds or scene selection publication',async()=>{for(const replacement of [false,true]){let depth=0,sync=0,visibility=0;const space={gpu:{}},engine={scene:space,beginSplineRecordBatch(){depth++;return()=>depth--;},updateSplineVisibility:async()=>{visibility++;throw Error('Retired bounds must never execute');}},n={id:'a',type:'spline_patch'},env={engine,evaluationSpace:space,requireEvaluationScene:requireCurrent,frameReadHierarchy:fn=>fn(),generators:new Set([n.type]),poseSignatures:new WeakMap(),generatorPose:x=>x.id,nodes:[n],supported:new Set(['spline_patch']),node:()=>null,parallel:false,seen:new Set(),evaluate:async()=>{await Promise.resolve();engine.scene=replacement?{gpu:{}}:null;if(!replacement){space.gpu.dead=true;space.gpu.loss={reason:'unknown',message:'Primary device failure'};}env.seen.add(n.id);},isEditing:()=>false,frameSyncEngineVisibility(){sync++;}};await assert.rejects(Function('env',`with(env){return(async()=>{${body}})();}`)(env),e=>e.name==='AbortError'&&e.message===(replacement?'Native scene changed during spline evaluation':'Primary device failure'));assert.equal(depth,0);assert.equal(sync,0);assert.equal(visibility,0);}});
 await check('Successful publication still synchronizes records and visibility, then catches a session lost during its awaited frame',async()=>{for(const loseAfterDraw of [false,true]){let depth=0,sync=0,visibility=0;const space={gpu:{}},engine={scene:space,beginSplineRecordBatch(){depth++;return()=>depth--;},updateSplineVisibility:async()=>{visibility++;if(loseAfterDraw){space.gpu.dead=true;space.gpu.loss={reason:'destroyed',message:''};engine.scene=null;}}},n={id:'a',type:'spline_patch'},env={engine,evaluationSpace:space,requireEvaluationScene:requireCurrent,frameReadHierarchy:fn=>fn(),generators:new Set([n.type]),poseSignatures:new WeakMap(),generatorPose:x=>x.id,nodes:[n],supported:new Set(['spline_patch']),node:()=>null,parallel:false,seen:new Set(),evaluate:async()=>env.seen.add(n.id),isEditing:()=>false,frameSyncEngineVisibility(){sync++;}};const run=Function('env',`with(env){return(async()=>{${body}})();}`)(env);if(loseAfterDraw)await assert.rejects(run,e=>e.name==='AbortError'&&e.message==='GPU device was lost: destroyed');else await run;assert.equal(depth,0);assert.equal(sync,1);assert.equal(visibility,1);}});
 await check('The owning device-loss callback records its reason before session disposal and ignores a stale renderer',async()=>{const handler=extractStatement(html,'device.lost.then(info=>{if(renderer!==session)return;session.loss=');assert(handler);for(const stale of [false,true]){let resolve,resets=0;const session={},device={lost:new Promise(r=>resolve=r)},canvas={dataset:{}},info={reason:'unknown',message:'D3D12 descriptor heap exhausted'};Function('device','renderer','session','resetGPUSession','canvas',handler)(device,stale?{}:session,session,gpu=>{assert.equal(gpu,session);assert.deepEqual(gpu.loss,info);resets++;},canvas);resolve(info);await device.lost;await Promise.resolve();assert.equal(resets,stale?0:1);assert.equal(canvas.dataset.operationError,stale?undefined:info.message);}});
 return {pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};
}

// Spline live admission
const {splineLiveAdmissionChecks} = (() => {
  // Owning evaluateNode admission/state creation plus the actual preview and
// finishTransform handlers. Geometry work is an inert admission counter.

function fixture(html,{legacy=false,type='spline_patch'}={}){
 const splineBlock=extractBetween(html,'window.FrameSpline=(()=>{','</script>');
 const shape=extractFunction(splineBlock,'shape'),preview=extractStatement(splineBlock,'function preview(n,'),finish=extractFunction(splineBlock,'finishTransform');
 let source=extractBetween(splineBlock,'const editingNow=isEditing(),version=liveVersions.get(n)||0,old=states.get(n.id);','try{publicationChanged=true;');
 if(legacy){const a=findCode(source,'const staticSignature='),b=a?findCode(source,'const changes=',a.end):null;assert(a&&b);source=source.slice(0,a.start)+'const signature=editingNow?null:frameValueKey([n.enabled,shape(n),inputs,inputPivots]);if(!editingNow&&old?.signature===signature)return old.data;\n'+source.slice(b.start);}
 const data=()=>({version:2,vertices:{v0:[0,0,0],v1:[4,0,0]},segments:{s0:{a:'v0',b:'v1',ha:[1,0,0],hb:[-1,0,0]}},sequences:[{id:'q0',segments:['s0'],closed:false}]}),n={id:'owner',nativeHash:'hash',enabled:true,type,params:{offset:5},...type==='spline'?{splineData:data()}:{}},counts={keys:0,admissions:0,requests:0,refreshes:0,checkpoints:0,previews:0},env={n,states:new Map(),liveChanges:new WeakMap(),liveVersions:new WeakMap(),inputs:type==='spline'?[]:[data()],inputPivots:type==='spline'?[]:[[1,0,0,0,1,0,0,0,1,0,0,0]],dependencies:[],inputSources:[],inputFrames:[],transformEdit:null,edit:{selection:new Set(['v0'])},supported:new Set(['spline','spline_patch','extrude','instance']),special:new Set(),objectReference:()=>null,node:()=>null,counts,
  frameValueKey:value=>{counts.keys++;return H.values.key(value);},isEditing:()=>!!env.transformEdit,patchOwner:()=>null,previewIncidentCells:()=>false,FrameMorph:{previewEdit:()=>false,afterEdit:()=>{}},FrameMorphMath:{points:()=>({})},window:{frameEngine:{previewSplineData:()=>counts.previews++,setSplineDisplay:async()=>{}}},request:()=>counts.requests++,refresh:()=>counts.refreshes++,finishTopology:()=>{},weldSingle:()=>{},checkpoint:()=>counts.checkpoints++};
 const versions=extractBetween(splineBlock,'function createCageVersions()','function restore(n,s)');
 env.inputSources=env.inputs.map(()=>({node:{id:'profile'}}));
 const run=Function('env',`with(env){${shape};${versions};return function(){${source};counts.admissions++;state.data={admission:counts.admissions};return state.data;};}`)(env),handlers=Function('env',`with(env){${preview}\n${finish};return {preview,finishTransform};}`)(env);
 const baseline=()=>run(),editing=value=>{env.transformEdit=value?{}:null;},state=()=>env.states.get(n.id),version=value=>env.liveVersions.set(n,value);
 return {env,n,counts,run,baseline,editing,state,version,handlers,data};
}
async function splineLiveAdmissionChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 check('First live admission reuses exact static output, preserves its signature and promotes only the live version',()=>{const f=fixture(html),old=f.baseline(),sig=f.state().signature;assert.equal(f.state().liveVersion,null);f.editing(true);const keys=f.counts.keys;assert.equal(f.run(),old);assert.equal(f.counts.keys,keys+1);assert.equal(f.state().signature,sig);assert.equal(f.state().liveVersion,0);for(let i=0;i<50;i++)assert.equal(f.run(),old);assert.equal(f.counts.keys,keys+1);assert.equal(f.counts.admissions,1);});
 check('The previous global editing transition is a behavioral negative control that readmits unrelated geometry',()=>{const f=fixture(html,{legacy:true}),old=f.baseline();f.editing(true);assert.notEqual(f.run(),old);assert.equal(f.counts.admissions,2);assert.equal(f.state().signature,null);});
 check('Changed parameters, inputs, pivots and enabled state cannot reuse a static surface',()=>{for(const mutate of [f=>f.n.params.offset++,f=>f.env.inputs[0].vertices.v0[0]=.25,f=>f.env.inputPivots[0][9]=.125,f=>f.n.enabled=false]){const f=fixture(html),old=f.baseline();f.editing(true);mutate(f);assert.notEqual(f.run(),old);assert.equal(f.counts.admissions,2);assert.equal(f.state().signature,null,'changed live publication keeps existing null-signature contract');assert.equal(f.state().liveVersion,0);}});
 check('Equal structural inputs are reusable even when their containers are replaced',()=>{const f=fixture(html),old=f.baseline();f.env.inputs=structuredClone(f.env.inputs);f.env.inputPivots=structuredClone(f.env.inputPivots);f.n.params={...f.n.params};f.editing(true);assert.equal(f.run(),old);assert.equal(f.counts.admissions,1);});
 check('Cached spline feeds dependents the replayed owner after a graph replacement',()=>{
  const f=fixture(html,{type:'spline'});f.baseline();
  f.state().data=f.n.splineData;
  f.env.n=structuredClone(f.n);
  assert.equal(f.run(),f.env.n.splineData);
  assert.equal(f.state().data,f.env.n.splineData);
  assert.notEqual(f.state().data,f.n.splineData);
  assert.equal(f.counts.admissions,1);
 });
 check('History may replace every JS owner and cage while preserving unrelated native geometry',()=>{
  const f=fixture(html),original=f.baseline();
  f.env.n=structuredClone(f.n);f.env.inputs=structuredClone(f.env.inputs);
  f.env.inputSources=structuredClone(f.env.inputSources);
  assert.equal(f.run(),original);assert.equal(f.counts.admissions,1);
  f.env.inputs[0].vertices.v0[2]=-0;assert.notEqual(f.run(),original);
 });
 check('Instance paths retain full snapshot checks and changed referenced input still readmits live geometry',()=>{const f=fixture(html);f.env.dependencies=[{instances:[{id:'occurrence'}]}];const old=f.baseline();f.editing(true);assert.equal(f.run(),old);const keys=f.counts.keys;for(let i=0;i<5;i++)assert.equal(f.run(),old);assert.equal(f.counts.keys,keys+5);f.env.inputs[0].vertices.v1[1]=2;assert.notEqual(f.run(),old);assert.equal(f.state().signature,null);});
 check('Null static signatures are never accepted as proof, while version changes keep the existing live invalidation',()=>{const f=fixture(html),old=f.baseline();f.state().signature=null;f.editing(true);assert.notEqual(f.run(),old);assert.equal(f.state().signature,null);const live=f.state().data;f.version(1);assert.notEqual(f.run(),live);assert.equal(f.state().liveVersion,1);assert.equal(f.state().signature,null);});
 check('An unchanged release retains the same static surface and exact signature',()=>{const f=fixture(html),old=f.baseline(),signature=f.state().signature;f.editing(true);assert.equal(f.run(),old);f.editing(false);assert.equal(f.run(),old);assert.equal(f.state().signature,signature);assert.equal(f.counts.admissions,1);});
 check('Actual preview and Cancel handlers restore controls and force a fresh static signature without checkpointing',()=>{const f=fixture(html,{type:'spline'}),original=structuredClone(f.n.splineData);f.baseline();f.editing(true);f.run();f.n.splineData=structuredClone(original);f.n.splineData.vertices.v0[0]=2;f.handlers.preview(f.n,new Set(['s0']));assert.equal(f.state().signature,null);f.run();assert.equal(f.state().signature,null);f.handlers.finishTransform({n:f.n,plan:{segments:new Set(['s0'])},originalData:original,originalSelection:new Set(['v0']),before:{}},false);assert.deepEqual(f.n.splineData,original);assert.equal(f.env.transformEdit,null);assert.equal(f.counts.checkpoints,0);assert.equal(f.state().signature,null);f.run();assert.equal(typeof f.state().signature,'string');assert.equal(f.state().liveVersion,null);assert.equal(f.counts.previews,2);});
 check('Actual accepted release checkpoints once and validates changed controls through ordinary static admission',()=>{const f=fixture(html,{type:'spline'});f.baseline();f.editing(true);f.run();f.n.splineData.vertices.v0[2]=3;f.handlers.preview(f.n,new Set(['s0']));f.run();assert.equal(f.state().signature,null);f.handlers.finishTransform({n:f.n,plan:{segments:new Set(['s0'])},data:f.n.splineData,before:{}},true);assert.equal(f.env.transformEdit,null);assert.equal(f.counts.checkpoints,1);const before=f.counts.admissions;f.run();assert.equal(f.counts.admissions,before+1);assert.equal(typeof f.state().signature,'string');assert.equal(f.n.splineData.vertices.v0[2],3);});
 return {pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};
}
  return {splineLiveAdmissionChecks};
})();
export {splineLiveAdmissionChecks};

// Cold construction pipeline
const {coldConstructionPipelineChecks} = (() => {
  const deferred=()=>{let resolve,reject;const promise=new Promise((ok,no)=>{resolve=ok;reject=no;});return {promise,resolve,reject};};
async function coldConstructionPipelineChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 try{
  const source=extractBetween(html,'async function evaluate(n){','for(const n of nodes)if(supported.has(n.type)&&n.engineIndex'),buildSource=extractBetween(html,'function constructible(n)','function constructionPool(');
  function fixture({type='cube',enabled=true,baked=false,rejectBuild=false,earlyRelease=true,dependencyOnSecond=false}={}){
   const nodes=['first','second'].map((id,index)=>({id,nativeHash:id,type,enabled,params:{index},tags:[],...baked?{engineIndex:index}:{}})),gpuEntered=deferred(),gpuRelease=deferred(),secondWorker=deferred(),events=[],state=new Map();let activePlans=0,maxPlans=0;
   const data=()=>({version:2,vertices:{a:[0,0,0]},segments:{},sequences:[],freeHandles:{}});
   const engine={scene:{meshes:baked?nodes.map(n=>({hashId:n.nativeHash})):[]},installSplineSurface:async(n)=>{events.push('gpu:'+n.id);if(n.id===(dependencyOnSecond?'second':'first')){gpuEntered.resolve();await gpuRelease.promise;}events.push('gpuDone:'+n.id);return true;},installFastPatch:async(n)=>{events.push('gpu:'+n.id);if(n.id===(dependencyOnSecond?'second':'first')){gpuEntered.resolve();await gpuRelease.promise;}events.push('gpuDone:'+n.id);return true;},fastPatchSubdivKey:()=>'subdiv',setSplineDisplay:async(hash)=>{events.push('display:'+hash);if(type!=='cube'||!enabled||baked){if(hash==='first'){gpuEntered.resolve();await gpuRelease.promise;}}return true;},setSplineError:(hash,error)=>events.push('error:'+hash+':'+error),removeSpline:()=>{},splineDisplays:new Map(),splineOccurrenceInFrame:x=>x,splineOccurrencePivot:()=>[],splineOccurrenceFrame:()=>[],packLocalPivot:()=>[]};
   const dataOwner=new WeakMap();
   const call=async(_lane,operation,args)=>{if(operation==='resolve'){const owner=dataOwner.get(args.data);await buildNow(args.data,(owner?.id||'node')+':'+(owner?.type||type));return {fills:[{id:'0',loops:[]}],diagnostics:{}};}events.push(operation+':'+args.params.index);if(args.params.index===1&&(type!=='cube'||!enabled||baked))secondWorker.resolve();const d=data();dataOwner.set(d,nodes[args.params.index]);return {data:d};};
   const buildNow=async(_data,key)=>{events.push('worker:'+key);activePlans++;maxPlans=Math.max(maxPlans,activePlans);if(key.startsWith('second'))secondWorker.resolve();await new Promise(resolve=>setTimeout(resolve,0));activePlans--;events.push('workerDone:'+key);if(rejectBuild&&key.startsWith('first'))throw Error('worker failed');return {report:{cells:1},unchanged:false};};
   const env={nodes,sweepJobs:0,node:id=>nodes.find(n=>n.id===id),profiles:new Map(),sourceLinks:()=>[],publicationChanged:false,engine,call,buildNow,states:state,solids:new Set(type==='cube'?['cube']:[]),generators:new Set(type==='extrude'?['extrude']:[]),polygonGenerator:()=>false,supported:new Set([type]),special:new Set(),bakedHashes:new Set(baked?nodes.map(n=>n.nativeHash):[]),isEditing:()=>false,isEditable:()=>false,patchConfig:()=>({mode:'cad',subdiv:8,autoLod:false}),frameSplineTopologyKey:()=>'t',offsetDisplayBases:new WeakMap(),ringParameters:new WeakMap(),frameValueKey:JSON.stringify,shape:n=>({type:n.type,params:n.params}),liveVersions:new Map(),liveChanges:new Map(),generatorSources:()=>[],directSurfaces:new WeakMap(),resolvedCages:new WeakMap(),generatedSources:new WeakMap(),loadFont:async()=>{},FrameHash:{newId:()=>{throw Error('Unexpected owner creation');}},K:()=>({createSplineData:data,classifySurfaceKinds:(_,fills)=>({gpuCells:fills.length,knownSurfaceKinds:{flat:fills.length,translation:0,ruled:0}})}),current:()=>null,renderAttributes:()=>{},generate:()=>{throw Error('Unexpected generator input');},mergeData:()=>{throw Error('Unexpected merge');},dependenciesFor:n=>dependencyOnSecond&&n.id==='first'?[nodes[1]]:[],seen:new Set(),evaluating:new Set(),pending:new Map(),dirty:false,parallel:true,lanes:new Map(),pool:{next:0,groups:[{id:0,tail:Promise.resolve()}]},constructionSerial:Promise.resolve(),buildSerial:Promise.resolve()};
   env.requireEvaluationScene=Function(extractFunction(html,'requireEvaluationScene')+';return requireEvaluationScene;')();env.evaluationSpace=engine.scene;
   const versions=extractBetween(html,'function createCageVersions()','function restore(n,s)');
   const names=Object.keys(env),values=Object.values(env),evaluate=Function(...names,versions+'\n'+buildSource+'\n'+(earlyRelease?source:replaceCode(source,'await finishConstruction?.();','',{all:true}))+';return evaluate;')(...values);
   return {nodes,engine,events,evaluate,gpuEntered,gpuRelease,secondWorker,state,get groupTail(){return env.pool.groups[0].tail;},get maxPlans(){return maxPlans;}};
  }
  const timeout=async p=>{let timer;try{return await Promise.race([p,new Promise((_,reject)=>{timer=setTimeout(()=>reject(Error('Cold construction overlap timed out')),1000);})]);}finally{clearTimeout(timer);}};
  await check('Next cold worker build overlaps prior GPU publication while the native build plan remains serial',async()=>{const f=fixture(),first=f.evaluate(f.nodes[0]),second=f.evaluate(f.nodes[1]);await timeout(f.gpuEntered.promise);await timeout(f.secondWorker.promise);assert.ok(!f.events.includes('gpuDone:first'));f.gpuRelease.resolve();await Promise.all([first,second]);assert.equal(f.maxPlans,1);assert.ok(f.events.indexOf('worker:second:cube')>f.events.indexOf('workerDone:first:cube'));assert.ok(f.events.indexOf('worker:second:cube')<f.events.indexOf('gpuDone:first'));});
  await check('The historical whole-evaluation fence is rejected by the overlap oracle',async()=>{const f=fixture({earlyRelease:false}),first=f.evaluate(f.nodes[0]),second=f.evaluate(f.nodes[1]);await timeout(f.gpuEntered.promise);await new Promise(resolve=>setTimeout(resolve,0));assert.ok(!f.events.includes('worker:second:cube'));f.gpuRelease.resolve();await Promise.all([first,second]);assert.ok(f.events.indexOf('worker:second:cube')>f.events.indexOf('gpuDone:first'));});
  for(const options of [{type:'circle'},{enabled:false},{baked:true}])await check('Curve/disabled/baked path releases construction before delayed native display '+JSON.stringify(options),async()=>{const f=fixture(options),first=f.evaluate(f.nodes[0]),second=f.evaluate(f.nodes[1]);await timeout(f.gpuEntered.promise);await timeout(f.secondWorker.promise);assert.ok(!f.events.includes('gpuDone:first'));f.gpuRelease.resolve();await Promise.all([first,second]);assert.ok(f.events.some(e=>e==='display:first'));});
  await check('Empty generator and worker rejection release the native construction queue without deadlock',async()=>{const empty=fixture({type:'extrude'});await Promise.all(empty.nodes.map(n=>empty.evaluate(n)));assert.ok(empty.nodes.every(n=>empty.state.get(n.id).empty));const failed=fixture({rejectBuild:true}),first=failed.evaluate(failed.nodes[0]),second=failed.evaluate(failed.nodes[1]);await timeout(failed.secondWorker.promise);failed.gpuRelease.resolve();await Promise.all([first,second]);assert.equal(failed.state.get('first').error,'worker failed');assert.equal(failed.maxPlans,1);});
  await check('Repeated dependency evaluation retains one pending native owner task',async()=>{const f=fixture(),one=f.evaluate(f.nodes[0]),two=f.evaluate(f.nodes[0]);await timeout(f.gpuEntered.promise);f.gpuRelease.resolve();await Promise.all([one,two]);assert.equal(f.events.filter(e=>e==='worker:first:cube').length,1);assert.equal(f.events.filter(e=>e==='gpu:first').length,1);});
  await check('Actual evaluator reserves no worker group while an input dependency waits for publication',async()=>{const f=fixture({dependencyOnSecond:true}),pending=f.evaluate(f.nodes[0]);await timeout(f.gpuEntered.promise);assert.ok(f.events.includes('gpu:second'));assert.ok(!f.events.includes('worker:first:cube'));await timeout(f.groupTail);f.gpuRelease.resolve();await timeout(pending);assert.ok(f.events.indexOf('worker:first:cube')>f.events.indexOf('gpuDone:second'));});
  timings.push({name:'Actual source construction coordinator, worker plans delayed and GPU publication gated',checks:checks.length});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}
  return {coldConstructionPipelineChecks};
})();
export {coldConstructionPipelineChecks};

// Cold construction groups
export async function coldConstructionGroupChecks(){
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
  const body=extractBetween(html,'let holdingWorkers=false;','function generatedResult(');
  const guard=extractFunction(html,'requireEvaluationScene');
  function createBatch(count,threads){
    const lanes=new Map(),engine={scene:{}};
    const api=Function('navigator','lanes','engine',body+guard+
      ';let running=null;return {constructionPool,withConstruction,holdWorkers,releaseConstructionWorkers,requireEvaluationScene};')(
      {hardwareConcurrency:threads},lanes,engine);
    const pool=api.constructionPool(count),space=engine.scene;
    const run=work=>api.withConstruction(pool,job=>{
      api.requireEvaluationScene(engine,space);
      return work(job);
    });
    return {api,lanes,engine,pool,run};
  }
  const checks=[];
  for(const [n,t,expected] of [[0,0,1],[1,16,1],[8,5,4],[12,1,1],[7,32,7]]){
    const {api,pool}=createBatch(n,t);
    assert.equal(pool.groups.length,expected);
    api.releaseConstructionWorkers();
  }
  checks.push({name:'Lane ownership follows live owners and hardware concurrency',pass:true});
  const {api,lanes,engine,run}=createBatch(4,3),first=Promise.withResolvers(),published=Promise.withResolvers();
  const gpu=Promise.withResolvers(),entered=[];
  const a=run(async ({group,finish})=>{
    entered.push(group.id);
    await first.promise;
    finish();
    finish();
    await gpu.promise;
  });
  const b=run(async ({group})=>{entered.push(group.id);});
  const c=run(async ({group})=>{entered.push(group.id);published.resolve();});
  await b;
  assert.deepEqual(entered,[0,1]);
  first.resolve();
  await published.promise;
  assert.deepEqual(entered,[0,1,0]);
  gpu.resolve();
  await Promise.all([a,c]);
  checks.push({name:'Release admits the next owner before prior GPU publication',pass:true});
  await assert.rejects(run(()=>{throw Error('failed construction');}),/failed construction/);
  await Promise.all([0,1].map(()=>run(()=>{})));
  checks.push({name:'Failed construction releases its lane',pass:true});
  const wait=Promise.withResolvers(),pending=Promise.withResolvers();
  let terminated=false;
  lanes.set('build:0',{worker:{terminate(){terminated=true;}},pending:new Map([[0,pending]])});
  lanes.set(0,{worker:{terminate(){assert.fail('The foreground worker must survive');}}});
  api.holdWorkers(true);
  api.releaseConstructionWorkers();
  assert(!terminated&&lanes.has('build:0'));
  checks.push({name:'A held control gesture keeps its worker across adjacent poses',pass:true});
  const active=run(async()=>wait.promise);
  const next=run(()=>{});
  const stale=run(()=>assert.fail('Stale work reached a new scene'));
  await next;
  engine.scene={};
  api.holdWorkers(false);
  wait.resolve();
  await Promise.all([active,assert.rejects(stale,{name:'AbortError'}),assert.rejects(pending.promise,{name:'AbortError'})]);
  assert(terminated);
  assert.deepEqual([...lanes.keys()],[0]);
  api.releaseConstructionWorkers();
  await assert.rejects(run(()=>{}),{name:'AbortError'});
  checks.push({name:'Scene replacement aborts pending cold work and preserves the foreground worker',pass:true});
  return {pass:true,native:false,checks};
}

// Spline record batch
export async function splineRecordBatchChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Actual record-batch coordinator and surface publication; no native GPU executed.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const source=extractStatement(html,'let splineRecordBatch=null;')+'\n'+extractFunction(html,'beginSplineRecordBatch')+'\n'+extractFunction(html,'publishSplineMesh')+'\n'+extractFunction(html,'installSplineSurface'),checks=[];
function fixture(){const counters={sync:0,pose:0,material:0,draw:0},node={nativeHash:'source'},space={meshes:[]},env={scene:space,nodes:[node],selectionQueue:Promise.resolve(),editSerial:Promise.resolve(),splineDisplays:new Map(),splineLoadBatch:false,FrameSpline:{surfaceCells:()=>[],isEditing:()=>false},getRenderer:async()=>({}),checkSession(){},freezeAncestorPivots(){},uploadAndCompute:async()=>({buffers:[]}),prepareSplineMaterials:async()=>()=>{},applyAdaptivePatchUV(){},remapSplineMaterials:async()=>{},publishTopology(_gpu,rows){for(const {mesh,next}of rows)Object.assign(mesh,next);},syncMaterials(){counters.material++;},frameSyncEngineVisibility(){counters.sync++;},syncPoseWorld(){counters.pose++;},nativeSceneStats(){},canvas:{dataset:{}},deferHoverMaps(){},draw:async()=>{counters.draw++;},poseSplineLoadMesh(){},objectWorld(){return [];},meshWorldMatrix(m){return m?.frameWorld||[];}};const api=Function('env',`with(env){${source};return {beginSplineRecordBatch,installSplineSurface,getBatch:()=>splineRecordBatch};}`)(env);return {env,api,counters,node,space,install:()=>api.installSplineSurface(node,{gpuInput:{},report:{}})};}
async function check(name,fn){await fn();checks.push({name,pass:true});}
await check('Generated siblings publish GPU surfaces, materials and poses before one final frame',async()=>{const f=fixture(),finish=f.api.beginSplineRecordBatch();for(let i=0;i<10;i++)assert.equal(await f.install(),true);assert.deepEqual(f.counters,{sync:0,pose:10,material:10,draw:0});finish();assert.equal(f.api.getBatch(),null);await f.install();assert.equal(f.counters.sync,1);});
await check('Nested scopes close once and old-document completion cannot release a current-document scope',async()=>{const f=fixture(),outer=f.api.beginSplineRecordBatch(),inner=f.api.beginSplineRecordBatch();assert.equal(f.api.getBatch().depth,2);inner();inner();assert.equal(f.api.getBatch().depth,1);f.env.scene={meshes:[]};const current=f.api.beginSplineRecordBatch();outer();assert.equal(f.api.getBatch().space,f.env.scene);current();assert.equal(f.api.getBatch(),null);});
await check('Cold-load publication preserves its existing local-pose route',async()=>{const f=fixture();f.env.splineLoadBatch=true;const finish=f.api.beginSplineRecordBatch();await f.install();finish();assert.deepEqual(f.counters,{sync:0,pose:0,material:0,draw:0});});
await check('A retired or replaced scene never creates a new renderer after an awaited publication queue',async()=>{for(const change of ['null','replace','retire']){const f=fixture();let release,renderers=0;f.env.selectionQueue=new Promise(resolve=>release=resolve);f.env.getRenderer=async()=>{renderers++;throw Error('A retired document must not acquire another renderer');};const pending=f.install();if(change==='null')f.env.scene=null;else if(change==='replace')f.env.scene={meshes:[]};else f.space.gpu={dead:true};release();assert.equal(await pending,false);assert.equal(renderers,0);assert.equal(f.space.meshes.length,0);assert.deepEqual(f.counters,{sync:0,pose:0,material:0,draw:0});}const f=fixture();f.env.scene=null;assert.equal(await f.install(),false);});
const coordination=extractBetween(html,'const finishRecordBatch=engine.beginSplineRecordBatch(scope);','requireEvaluationScene(engine, evaluationSpace);\n      if (scope) engine.updateSplineVisibility(scope);');
await check('Unchanged evaluation flushes replicas once; publication and failures resynchronize the native records',async()=>{
 for(const outcome of ['unchanged','changed','rejected']){
  let depth=0,finalSync=0,barriers=0,evaluations=0;
  const rows=[{id:'a',type:'spline_patch'},{id:'b',type:'spline_patch'}],env={
   scope:null,checkedAll:false,syncedAtEntry:true,dirty:false,publicationChanged:outcome==='changed',booleanVisibilityChanged:false,
   generators:new Set(['spline_patch']),frameReadHierarchy:fn=>fn(),poseSignatures:new Map(),generatorPose:n=>n.id,
   requireEvaluationScene:Function(extractFunction(html,'requireEvaluationScene')+';return requireEvaluationScene;')(),
   engine:{beginSplineRecordBatch(){depth++;return()=>depth--;},flushReplicaPublication(){barriers++;}},
   nodes:rows,supported:new Set(['spline_patch']),node:()=>null,parallel:false,seen:new Set(),
   evaluate:async n=>{assert.equal(depth,1);evaluations++;if(outcome==='rejected')throw Error('rejected build');env.seen.add(n.id);},
   isEditing:()=>false,frameSyncEngineVisibility(){finalSync++;}
  };
  env.engine.scene=env.evaluationSpace={gpu:{dead:false}};
  const run=Function('env',`with(env){return(async()=>{${coordination}})();}`)(env);
  if(outcome==='rejected')await assert.rejects(run,/rejected build/);else await run;
  assert.deepEqual([...env.poseSignatures.values()],outcome==='rejected'?[]:['a','b']);
  assert.equal(depth,0);assert.equal(finalSync,outcome==='unchanged'?0:1);assert.equal(barriers,outcome==='unchanged'?1:0);
  assert.equal(evaluations,outcome==='rejected'?1:2);
 }
});
const report={pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/spline-record-batch.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("splineRecordBatch", _logs);
  })();
}

// Replica authoring index
const {replicaAuthoringIndexChecks} = (() => {
  // Execute the owning authoring-index helper against the original synchronous
// preparation, retaining exact identity and lifecycle negative controls.

const sha=s=>createHash('sha256').update(s).digest('hex');
// Exact original syncReplicas authoring preparation, retained as a control.
const legacy=`const owners=nodes.filter(n=>['instance','cloner','symmetry'].includes(n.type)),ownerSet=new Set(owners),nodeByHash=new Map(nodes.map(n=>[n.nativeHash,n]));const sourceChildren=new Map();for(const c of nodes){let list=sourceChildren.get(c.parent);if(!list)sourceChildren.set(c.parent,list=[]);list.push(c);}return {owners,ownerSet,nodeByHash,sourceChildren};`;
async function replicaAuthoringIndexChecks({html:providedHTML}={}){
 const html=providedHTML??await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 try{
  const helper=extractBetween(html,'let replicaAuthoringIndexCache=null;','function syncReplicas('),baseline=Function('nodes',legacy),check=(name,fn)=>{fn();checks.push({name,pass:true});};let maps=0;
  class CountedMap extends Map{constructor(...args){super(...args);maps++;}}
  const env={Map:CountedMap,Set,Object};vm.createContext(env);vm.runInContext(helper+';this.read=replicaAuthoringIndexes;this.current=()=>replicaAuthoringIndexCache;',env);const read=env.read;
  const rows=()=>[{id:'root',nativeHash:'root',type:'group',parent:null,enabled:true,visible:true,params:{}},{id:'source',nativeHash:'source',type:'spline',parent:'root',enabled:true,visible:true,params:{}},{id:'a',nativeHash:'a',type:'instance',parent:'root',enabled:true,visible:true,params:{object:'source'}},{id:'b',nativeHash:'b',type:'cloner',parent:'root',enabled:true,visible:true,params:{count:2}},{id:'c',nativeHash:'c',type:'symmetry',parent:'a',enabled:true,visible:true,params:{X:true}}];
  function equal(actual,expected){const owners=Array.from(actual.owners),membership=Array.from(actual.ownerSet);assert.equal(owners.length,expected.owners.length);assert.equal(membership.length,expected.ownerSet.size);owners.forEach((n,i)=>assert.equal(n,expected.owners[i]));membership.forEach((n,i)=>assert.equal(n,Array.from(expected.ownerSet)[i]));assert.deepEqual(Array.from(actual.nodeByHash.keys()),Array.from(expected.nodeByHash.keys()));for(const[key,n]of expected.nodeByHash)assert.equal(actual.nodeByHash.get(key),n);assert.deepEqual(Array.from(actual.sourceChildren.keys()),Array.from(expected.sourceChildren.keys()));for(const[key,list]of expected.sourceChildren){const got=actual.sourceChildren.get(key);assert.equal(got.length,list.length);list.forEach((n,i)=>assert.equal(got[i],n));}for(const key of ['missing',null,undefined,NaN])assert.equal(actual.nodeByHash.get(key),expected.nodeByHash.get(key));}
  check('Actual authoring preparation retains ordered owners, exact membership, hashes and children',()=>{const data=rows();equal(read({},data),baseline(data));equal(read({},[]),baseline([]));});
  check('100 unchanged completed index reads allocate no Maps',()=>{const data=Array.from({length:1000},(_,i)=>({id:'n'+i,nativeHash:'h'+i,type:i%3?'group':'instance',parent:i?'n0':null})),space={},first=read(space,data),before=maps;for(let i=0;i<100;i++)assert.equal(read(space,data),first);assert.equal(maps,before);equal(first,baseline(data));});
  check('Params, enabled and visibility remain live references without index invalidation',()=>{const data=rows(),space={},first=read(space,data),before=maps;data[2].enabled=false;data[2].visible=false;data[2].params={object:'different'};assert.equal(read(space,data),first);assert.equal(maps,before);assert.equal(first.owners[0].params.object,'different');assert.equal(first.ownerSet.has(data[2]),true);equal(first,baseline(data));});
  const mutations=[['reparent',d=>d[2].parent='source'],['type conversion',d=>d[2].type='group'],['hash replacement',d=>d[2].nativeHash='replacement'],['same-length reorder',d=>{[d[2],d[3]]=[d[3],d[2]];}],['same-id new reference',d=>d[2]={...d[2]}],['id replacement',d=>d[2].id='new-id']];
  check('Same-length parent/type/hash/order/reference/id changes rebuild before returning indexes',()=>{for(const[name,mutate]of mutations){const data=rows(),space={},old=read(space,data),before=maps;mutate(data);const next=read(space,data);assert.notEqual(next,old,name);assert(maps>before,name);equal(next,baseline(data));}});
  check('Array-identity/count-only negative controls miss real in-place changes',()=>{for(const[name,mutate]of mutations.slice(0,5)){const data=rows(),stale=baseline(data);mutate(data);assert.throws(()=>equal(stale,baseline(data)),undefined,name);}});
  check('Deletion and exact Undo restoration replace the single retained snapshot',()=>{const data=rows(),space={},original=data.slice(),a=read(space,data);data.splice(2,1);const b=read(space,data);assert.notEqual(a,b);equal(b,baseline(data));data.splice(0,data.length,...original);const c=read(space,data);assert.notEqual(c,b);equal(c,baseline(data));assert.equal(env.current(),c);});
  check('Equivalent arrays reuse while scene replacement retires the previous snapshot',()=>{const data=rows(),one={},two={},a=read(one,data);assert.equal(read(one,data.slice()),a);const b=read(two,data);assert.notEqual(a,b);assert.equal(env.current(),b);assert.notEqual(read(one,data),a);});
  check('Duplicate, empty, undefined and NaN keys preserve ordinary Map behavior',()=>{const data=rows();data.push({id:'nan',nativeHash:NaN,parent:NaN,type:'instance'},{id:'last',nativeHash:'a',parent:undefined,type:'group'},{id:'empty',nativeHash:'',parent:null,type:'group'});const space={},a=read(space,data);equal(a,baseline(data));assert.equal(a.nodeByHash.get('a'),data.at(-2));assert.equal(a.nodeByHash.get(NaN),data.at(-3));assert.equal(read(space,data),a);});
  check('Actual disposal clears a retained scene and preserves an unrelated current snapshot',()=>{const source=extractFunction(html,'disposeScene');Object.assign(env,{cancelReplicaPublication(){},renderer:null,navigationScene:null,scene:null,objectPickCycle:{},FrameAuthorData:{invalidateDocument(){}},navigationSurfaces:new Map(),animationPending:new Map(),animationSamples:new Map(),replicaPlacements:new Map(),surfaceSamplers:new Map(),morphStates:new Map(),clearPatchPreview(){},releaseGPU(){},disposeSurfaceSampler(){},clearSplineDisplays(){},releaseAppearance(){},clearBoxSelection(){},clearPickGroups(){},clearFeatureDraws(){},disposeMesh(){}});vm.runInContext(source+';this.dispose=disposeScene;',env);const space={meshes:[]},other={meshes:[]},data=rows(),cached=read(space,data);env.scene=space;env.dispose(other);assert.equal(env.current(),cached);env.dispose(space);assert.equal(env.current(),null);const next=read({meshes:[]},[]);assert.notEqual(next,cached);assert.equal(next.rows.length,0);});
  return {pass:true,native:false,sourceSHA256:sha(html),checks,mapAllocations:maps};
 }catch(error){return {pass:false,native:false,sourceSHA256:sha(html),checks,error:error.stack};}
}
  return {replicaAuthoringIndexChecks};
})();
export {replicaAuthoringIndexChecks};

// Replica failed path
const {replicaFailedPathChecks} = (() => {
  let FrameWasmCore;
  const identity=()=>[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
const owner=(id,type='instance',parent=null)=>({id,nativeHash:id,type,parent,enabled:true,visible:true,params:type==='cloner'?{type:'matrix','count x':2,'count y':1,'count z':1,'spacing x':5,'spacing y':0,'spacing z':0}:{object:'source'}});
function legacyFailureSource(source){
 const call='catch(e){failReplicaOwners(n,e);}';
 if(!hasCode(source,call))return source;
 assert.equal(countCode(source,call),1);
 // Negative control: the exact former directly-requested-owner catch. The rest
 // of the tested runtime, including current index/count helpers, is unchanged.
 return replaceCode(source,call,"catch(e){n.splineError=e.message;for(let i=built.length-1;i>=0;i--)if(built[i].hashId===n.nativeHash){const m=built.splice(i,1)[0];if(!existing.includes(m))disposeMesh(m);}for(let i=builtCurves.length-1;i>=0;i--)if(builtCurves[i].hashId===n.nativeHash){const m=builtCurves.splice(i,1)[0];if(!oldCurves.includes(m))for(const b of m.buffers)releaseGPU(b);}wanted.set(n.nativeHash,[]);}");
}
function fixture(source,{polygon=false,failAtAllocation=0}={}){
 const rows=[{id:'source',nativeHash:'source',type:polygon?'mesh':'spline',parent:null,params:{},enabled:true,visible:true}],scene={meshes:[],curveReplicas:[]},splineDisplays=new Map(),released=[],disposed=[],counts={pose:[]};let serial=0;
 const node=id=>id==null?undefined:rows.find(n=>n.id===id),byHash=id=>rows.find(n=>n.nativeHash===id);
 const renderer={device:{queue:{writeBuffer(b,offset,data){b.written=Array.from(data);}}},connected:{init:{}}};
 const allocate=(_device,{label,size})=>{
   if(failAtAllocation&&serial+1===failAtAllocation)
     throw Object.assign(new RangeError('could not allocate replica staging buffer'),{frameReplicaCapacity:true});
   return {id:++serial,label,size};
 };
 const make=(_r,mesh)=>(label,size)=>{const b=allocate(null,{label,size});mesh.buffers.push(b);return b;};
 if(polygon)scene.meshes.push({hashId:'source',vertexCount:3,count:3,triangleCount:1,positions:{},indices:{},normals:{},renderIndices:{},version:1,geometryRevision:1,localBoundsMin:[0,0,0],localBoundsMax:[1,1,1],boundsMin:[0,0,0],boundsMax:[1,1,1],connected:{flags:{},workspace:{range:{label:'connected face range',size:16}}},normalCount:1,buffers:[],replicaFlags:{size:16}});else splineDisplays.set('source',{hash:'source'});
 const K={generators:new Set(),states:new Map(),generatorSources:()=>[]},env={FrameWasmCore,nodes:rows,scene,renderer,node,polygonGenerator:()=>false,classifiedSurfaceWire:()=>false,draw:()=>{},FM:{I:identity,inv:identity,mul:a=>a.slice(),fromEuler:identity,equal:(a,b)=>a.length===b.length&&a.every((v,i)=>v===b[i]),translation:p=>{const m=identity();m.splice(12,3,...p);return m;}},objectReference:id=>byHash(id)||node(id),meshLocalMatrix:m=>m?.localOrigin?[1,0,0,0,0,1,0,0,0,0,1,0,...m.localOrigin,1]:null,objectRelativeFrames:requests=>requests.map(identity),objectWorld:identity,objectPivot:identity,frameSoloContains:()=>true,FramePlugins:{owner:()=>null},FrameSpline:K,window:{FrameSpline:K},splineDisplays,replicaPlacements:new Map(),surfaceSamplers:new Map(),disposeSurfaceSampler(){},selectionScope:'components',objectSelection:[],objectDescendants:()=>[],syncPoseWorld:meshes=>{counts.pose.push((meshes||scene.meshes).map(m=>m.hashId));return false;},objectBoundsUnion:()=>null,replicaBuilding:false,splineLoadBatch:false,appearanceSignature:'',deferHoverMaps(){},replicaResources:()=>[],gpuLeases:new Map(),meshAllocator:make,GPUBufferUsage:{UNIFORM:1,COPY_DST:2,STORAGE:4,COPY_SRC:8},meshRenderGroups:(gpu,m)=>pose(gpu,m),makeGPUBuffer:allocate,writePoseUniform(){},computeGroup:(_gpu,_pipeline,resources)=>resources,disposeMesh:mesh=>{disposed.push(mesh);for(const b of mesh.buffers)released.push(b);},releaseGPU:b=>released.push(b),publishTopology:()=>{for(const [i,m]of scene.meshes.entries())m.faceBase=i;},clearFeatureDraws(){},clearPickGroups(){},refreshMaterialOwners(){},poseSplineLoadMesh(){}};
 // Pose storage is eager. The connected selection range is allocated only on traversal.
 const [sync,pose,seed]=Function(...Object.keys(env),source+';return [syncReplicas,poseUniform,connectedSeedGroup];')(...Object.values(env));
 return {rows,node,scene,splineDisplays,released,disposed,counts,sync,seed:m=>seed(renderer,m,{closest:{}})};
}
function oldCurves(hash,count){const display={hash:'uSource'};return Array.from({length:count},(_,i)=>({curve:true,hashId:hash,replicaKey:hash+':old:'+i,display,buffers:[]}));}
function addUnrelated(f,faces){const u=owner('U','cloner');u.params['count x']=1;f.rows.push(u,{id:'uSource',nativeHash:'uSource',type:'mesh',parent:'U',params:{},enabled:true,visible:true});f.scene.meshes.push({hashId:'U',replicaKey:'U:old:0',replicaMatrix:identity(),triangleCount:faces,buffers:[]});}
function duplicateCase(source,{target='N',polygon=false,newRows=false,nonRecoverable=false,failAtAllocation=0}={}){
 const f=fixture(source,{polygon,failAtAllocation}),q=owner('Q','cloner');f.rows[0].parent='Q';f.rows.push(q);
 if(!newRows)f.sync();const n=owner('N');n.params.object='Q';f.rows.push(n);
 if(nonRecoverable){const bad=owner('B');bad.parent='Q';bad.params.object='missing';f.rows.push(bad);}
 else if(!failAtAllocation){addUnrelated(f,0xfffffffe-3);}
 q.params['count x']=3;
 const oldQ=(polygon?f.scene.meshes:f.scene.curveReplicas).filter(m=>m.hashId==='Q'),before=f.scene.meshes.length+f.scene.curveReplicas.length;f.sync(new Set([target]));const result=(polygon?f.scene.meshes:f.scene.curveReplicas).filter(m=>m.hashId==='Q');
 return {f,q,n,oldQ,before,qRows:result.length,qUnique:new Set(result).size,occurrences:f.scene.meshes.filter(m=>m.replicaMatrix).length+f.scene.curveReplicas.length};
}
function matrixFailureCase(source){
 const f=fixture(source),q=owner('Q','cloner'),n=owner('N'),p=owner('P','cloner');f.rows[0].parent='P';n.params.object='Q';Object.assign(q.params,{'count x':100000,'count y':100000});f.rows.push(q,n,p,{id:'qSource',nativeHash:'qSource',type:'spline',parent:'Q',params:{},enabled:true,visible:true});f.splineDisplays.set('qSource',{hash:'qSource'});f.scene.curveReplicas=oldCurves('Q',2);f.sync(new Set(['N','P']));return {f,q,n,p};
}
async function replicaFailedPathChecks({html:providedHTML}={}){
 const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
 FrameWasmCore=await loadActualBrowserFrameWasmCore();
 const html=providedHTML??await readFile(new URL('../index.html',import.meta.url),'utf8'),source=[actualSyncSource(html),
   extractFunction(html,'poseUniform'),extractFunction(html,'connectedSeedGroup')].join('\n'),
   legacy=legacyFailureSource(source),checks=[],details=[];
 const test=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(error){checks.push({name,pass:false,error:error.stack});}};
 test('Legacy nested matrix failure fails to report cause on failed nested owner Q',()=>{const {f,q,p}=matrixFailureCase(legacy);assert.equal(q.splineError,undefined);assert.equal(p.splineError,undefined);details.push({legacyMatrixFailureCopies:f.scene.curveReplicas.length});});
 test('Legacy nested partial failure duplicates retained objects',()=>{const f=duplicateCase(legacy,{polygon:false,failAtAllocation:3});assert.equal(f.qRows,5);assert.equal(f.qUnique,3);assert.equal(f.q.splineError,undefined);details.push({legacyPartialCopies:f.occurrences,duplicatedRows:f.qRows,uniqueRows:f.qUnique});});
 test('Failed nested matrix capacity owner preserves prior rows while independent owner succeeds',()=>{const {f,q,n,p}=matrixFailureCase(source);assert.match(q.splineError,/Cloner placements exceed/);assert.equal(n.splineError,q.splineError);assert.equal(p.splineError,undefined);assert.deepEqual(f.scene.curveReplicas.map(m=>m.hashId),['Q','Q','P','P']);});
 test('Polygon ranges are owned and initialized on first connected selection only',()=>{
   const f=fixture(source,{polygon:true});f.rows[0].parent='Q';f.rows.push(owner('Q','cloner'));f.sync();
   const copies=f.scene.meshes.filter(m=>m.hashId==='Q');
   assert.equal(copies.length,2);
   for(const m of copies){
     assert.equal(m.connected.range,undefined);
     assert.deepEqual(m.buffers,[m.objectFrame]);
     assert.equal(m.objectFrame.label,'object affine frame');
   }
   const [a,b]=copies, range=f.seed(a).at(-1);
   assert.equal(range.label,'connected face range');
   assert.equal(range.size,16);
   assert.deepEqual(range.written,[a.faceBase,a.triangleCount,0,0]);
   assert.equal(f.seed(a).at(-1),range);
   assert.deepEqual(a.buffers,[a.objectFrame]);
   assert.equal(f.seed(b).at(-1),range);
   assert.deepEqual(range.written,[b.faceBase,b.triangleCount,0,0]);
   assert.equal(b.connected.range,undefined);
 });
 test('Polygon recoverable capacity overflow preserves existing live rows without duplication',()=>{const nested=duplicateCase(source,{polygon:true}),direct=duplicateCase(source,{polygon:true,target:'Q'});assert.equal(nested.qRows,2);assert.equal(nested.qUnique,2);assert.equal(nested.q.splineError,direct.q.splineError);assert.match(nested.q.splineError,/Native occurrence faces exceed 32-bit viewport IDs/);assert.equal(nested.f.disposed.length,0);});
 for(const polygon of [false,true])test((polygon?'Polygon':'Curve')+' nested non-recoverable partial failure matches direct-owner retirement and releases prior resources once',()=>{const nested=duplicateCase(source,{polygon,nonRecoverable:true}),direct=duplicateCase(source,{polygon,target:'Q',nonRecoverable:true});assert.equal(nested.occurrences,0);assert.equal(nested.qRows,0);assert.equal(nested.q.splineError,direct.q.splineError);assert.match(nested.q.splineError,/Instance requires an independent source/);assert.deepEqual(nested.f.released.map(b=>b.id),direct.f.released.map(b=>b.id));assert.equal(new Set(nested.f.released).size,nested.f.released.length);assert.equal(nested.f.released.length,2);assert.equal(nested.f.disposed.length,polygon?2:0);});
 for(const polygon of [false,true])test((polygon?'Polygon':'Curve')+' newly allocated partial resources are discarded once and never published',()=>{const result=duplicateCase(source,{polygon,newRows:true,failAtAllocation:3});assert.equal(result.qRows,0);assert.equal(result.occurrences,0);assert.equal(result.f.released.length,2);assert.equal(new Set(result.f.released).size,2);assert.equal(result.f.disposed.length,polygon?3:0);});
 test('Successful nested dependency remains published while only the failed active path gets the original cause',()=>{const f=fixture(source),q=owner('Q','cloner'),n=owner('N'),r=owner('R'),b=owner('B');n.params.object='Q';r.parent=b.parent='Q';b.params.object='missing';f.rows.push(n,q,r,b);f.sync(new Set(['N','Q']));assert.deepEqual(f.scene.curveReplicas.map(m=>m.hashId),['R']);assert.equal(r.splineError,undefined);for(const node of [n,q,b])assert.equal(node.splineError,'Instance requires an independent source');});
 test('A failed dependency cycle does not leak partial rows or prevent a later independent owner from settling',()=>{const f=fixture(source),a=owner('A'),b=owner('B'),valid=owner('valid');a.params.object='B';b.params.object='A';f.rows.push(a,b,valid);f.sync(new Set(['A','B','valid']));assert.equal(a.splineError,'Instance dependency cycle');assert.equal(b.splineError,a.splineError);assert.equal(valid.splineError,undefined);assert.deepEqual(f.scene.curveReplicas.map(m=>m.hashId),['valid']);});
 return {pass:checks.every(c=>c.pass),native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks,details};
}
  return {replicaFailedPathChecks};
})();
export {replicaFailedPathChecks};

// Replica publication
export async function replicaPublicationChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const app=new URL('../index.html',import.meta.url),html=await readFile(app,'utf8');
const source='let splineRecordBatch=null;'+extractFunction(html,'flushSplineTopology')+
  extractBetween(html,'let replicaAuthoringIndexCache=null;','function syncReplicas('),checks=[];
function fixture(count=3){
 const owner={id:'bool',nativeHash:'B',type:'boolean',parent:null,params:{},enabled:true},ancestor={id:'gen',nativeHash:'G',type:'extrude',parent:'bool',params:{},enabled:true},spline={id:'src',nativeHash:'S',type:'spline',parent:null,params:{},enabled:true};
 const occurrences=Array.from({length:count},(_,i)=>({id:'i'+i,nativeHash:'I'+i,type:'instance',parent:'gen',params:{object:'S'},enabled:true})),data={vertices:{v:[0,0,0]},segments:{s:{}},sequences:[]},display={hash:'S',data,wireVersion:0,lineValues:new Float32Array(6),controlValues:new Float32Array(3),selection:new Set(),pointFlags:new Uint32Array(1)},renderer={},scene={meshes:[{hashId:'G'}],curveReplicas:occurrences.map(n=>({hashId:n.nativeHash,display,replicaSource:{hashId:'S'},replicaMatrix:[],frameVisible:true})),gpu:renderer,center:[0,0,0],scale:1},calls=[],nodes=[owner,ancestor,spline,...occurrences],states=new Map([['src',{data}],['gen',{data}]]),env={nodes,scene,renderer,splineDisplays:new Map([['S',display]]),FrameSpline:{states},replicaBuilding:false,splineLoadBatch:false,editDrag:null};
 env.node=id=>env.nodes.find(n=>n.id===id);env.objectReference=hash=>env.nodes.find(n=>n.nativeHash===hash||n.id===hash);env.frameNodeByHash=env.objectReference;env.replicaDisplay=m=>m.display;
 let api;env.syncReplicas=requested=>{api.acknowledge(requested);calls.push(requested?{ids:[...requested],sources:[...requested].map(id=>env.node(id)?.params.object)}:{full:true});if(env.syncError)throw env.syncError;if(env.onSync)env.onSync();for(const row of env.scene.curveReplicas||[]){const n=env.nodes.find(n=>n.nativeHash===row.hashId),s=n&&env.objectReference(n.params.object);if(s&&(!requested||requested.has(n.id)))row.display=env.splineDisplays.get(s.nativeHash);}return true;};
 const bounds=extractFunction(html,'boundsOwnerIndex'),clip=extractFunction(html,'clippingPlanes');
 env.renderClipCache=null;env.calculateClippingPlanes=()=>{env.clipCalls=(env.clipCalls||0)+1;return [1,9];};
 api=Function('env',`with(env){${source}\n${bounds}\n${clip};return {prepare:prepareBooleanReplicas,flush:flushReplicaPublication,cancel:cancelReplicaPublication,acknowledge:acknowledgeReplicaPublication,index:replicaPublicationIndex,hit:replicaHitDisplay,bounds:boundsOwnerIndex,clip:clippingPlanes,pending:()=>replicaPublicationPending,ownership:()=>replicaPublicationOwners};}`)(env);
 return {env,api,owner,ancestor,spline,occurrences,display,data,scene,nodes,calls,states};
}
const check=(name,fn)=>{fn();checks.push({name,pass:true});};
const FrameWasmCore=await loadActualBrowserFrameWasmCore();
const boundsSource=extractBetween(html,'function nodeBounds(','function putFrame(');
const readBounds=Function('env',`with(env){
  ${extractStatement(html,'const FM=')}
  ${extractStatement(html,'const resolve=ref=>frameNodeByReference(ref)||fail(')}
  ${extractBetween(html,'function objectSelectionBounds(','function nodeBounds(')}
  ${boundsSource}
  ${extractBetween(html,'function describe(n, inspection = null)','function selectionInfo()')}
  ${['unionSelectionBounds','localMeshBox','objectDescendants','frameHierarchyIndex','transformedBox','nativeInputHashes']
      .map(name=>extractFunction(html,name)).join('\n')}
  const frameHierarchyIndices=new WeakMap(),poseRecordCache=null,selected=new Set(),objectSelection=[];
  const objectWorld=FM.I,objectLocal=FM.I,worldPerPixel=()=>1,objectOccurrenceTransform=()=>null;
  const cloudBounds=()=>null,pluginBounds=()=>null,splineBounds=()=>null,pluginHelper=()=>null;
  return {FM,nodeBounds,objectBoundsUnion,objectPivot,describe,inspectionIndex,inspectSceneObjects};
}`);
function boundsFixture(){
 const f=fixture(1),{env,api,nodes}=f;
 for(const n of nodes)n.tags=[];
 Object.assign(env,{FrameWasmCore,boundsOwnerIndex:api.bounds,replicaPublicationIndex:api.index,nativeValue:()=>null,
   poseObjects:()=>nodes.map(n=>({hash:n.nativeHash,parent:env.node(n.parent)?.nativeHash}))});
 Object.assign(env.FrameSpline,{supported:new Set(['spline','extrude']),isEditable:()=>false,generatorSources:()=>[],
   K:()=>({catalogue:()=>null,primitivePivot:()=>null})});
 const a=readBounds(env);
 Object.assign(f.scene.meshes[0],{splineGenerated:true,vertexCount:11,triangleCount:5,boundsMin:[1,2,3],boundsMax:[5,6,7],
   localBoundsMin:[-7,3,6],localOrigin:[1,1,2]});
 f.scene.curveReplicas[0].replicaMatrix=a.FM.translation([10,0,0]);
 Object.assign(f.display,{min:[0,0,0],max:[1,1,1]});
 return {...f,...a};
}
check('A suppressed source keeps its own bounds and pivot, without contributing to ancestor bounds or mesh replies',()=>{
 const f=boundsFixture(),m=f.scene.meshes[0],index=f.inspectionIndex();
 assert.equal(index.meshes,f.api.index().meshes);
 assert.equal(index.curves,f.api.index().curves);
 m.frameSourceHidden=true;
 for(const count of [1,8,9,100]){
   assert.deepEqual(f.objectBoundsUnion(Array(count).fill('G')),f.nodeBounds('G'));
   assert.deepEqual(f.nodeBounds('G',index).min,[1,2,3]);
 }
 for(const r of [f.describe(f.ancestor),f.describe(f.ancestor,index)]){
   assert.deepEqual(r.pivot.slice(9),[-6,4,8]);
   assert.equal(r.mesh,null);
 }
 const group={id:'group',type:'group',nativeHash:'R',params:{},tags:[]};
 f.nodes.push(group,{...group,id:'other',nativeHash:'M',parent:group.id,type:'mesh'});
 f.scene.meshes.push({hashId:'M',boundsMin:[20,0,0],boundsMax:[25,1,2]});
 f.ancestor.parent=group.id;
 assert.deepEqual(f.inspectSceneObjects([group])[0].bounds.min,[20,0,0]);
 assert.deepEqual(f.nodeBounds('R').min,[20,0,0]);
 const owners=f.api.index();
 m.frameSourceHidden=false;m.frameVisible=false;
 assert.deepEqual(f.inspectSceneObjects([group])[0].bounds.min,[1,0,0]);
 assert.equal(f.describe(f.ancestor,index).mesh.visible,false);
 assert.equal(f.api.index(),owners);
 assert.ok(!('children' in owners)&&!('branches' in owners));
 f.ancestor.parent=null;
 assert.deepEqual(f.inspectSceneObjects([group])[0].bounds.min,[20,0,0]);
});
check('Bounds drain staged replacements and read visibility from current rows, including retained pose scopes',()=>{
 const f=boundsFixture(),before=f.api.index(),curve=f.scene.curveReplicas[0];
 f.api.prepare(f.owner,f.occurrences);
 f.env.onSync=()=>f.scene.curveReplicas[0]={...curve,replicaMatrix:f.FM.translation([25,4,1])};
 assert.deepEqual(f.nodeBounds('I0').min,[25,4,1]);
 assert.equal(f.calls.length,1);
 assert.notEqual(f.api.index(),before);
 const mesh={hashId:'I0',boundsMin:[2,-3,-1],boundsMax:[7,5,2],replicaMatrix:f.FM.I()};
 f.scene.meshes.push(mesh);
 const owners=f.api.bounds(),live=f.scene.curveReplicas[0];
 assert.deepEqual(f.nodeBounds('I0',owners).max,[26,5,2]);
 live.frameSourceHidden=true;
 assert.deepEqual(f.nodeBounds('I0',owners).max,[7,5,2]);
 mesh.frameSourceHidden=true;
 assert.deepEqual(f.objectBoundsUnion(['I0'],{meshes:owners.meshes,curves:new Map()}).min,[-12,-12,-12]);
 live.frameSourceHidden=false;
 assert.deepEqual(f.nodeBounds('I0',owners).min,[25,4,1]);
 assert.equal(f.api.index(),owners);
});
check('Single-owner descriptions flush before reading mesh metadata, geometry and the default pivot',()=>{
 const f=boundsFixture();
 f.api.prepare(f.owner,f.occurrences);
 f.env.onSync=()=>f.scene.meshes[0]={...f.scene.meshes[0],vertexCount:17,boundsMin:[-5,-6,-7],localOrigin:[40,60,80]};
 const reply=f.describe(f.ancestor);
 assert.equal(f.calls.length,1);
 assert.equal(reply.mesh.vertices,17);
 assert.deepEqual(reply.bounds.min,[-5,-6,-7]);
 assert.deepEqual(reply.pivot.slice(9),[33,63,86]);
});
check('Consumed curve requests coalesce once, preserve every owner and leave source geometry untouched',()=>{const f=fixture(211),mesh=f.scene.meshes[0];for(const n of f.occurrences)f.api.prepare(f.owner,[n]);assert.equal(f.calls.length,0);assert.equal(f.api.pending().owners.size,211);assert.equal(f.api.flush(),true);assert.equal(f.calls.length,1);assert.equal(f.calls[0].ids.length,211);assert.equal(f.scene.meshes[0],mesh);assert.equal(f.api.flush(),false);});
check('Repeated requests are idempotent and direct explicit/full synchronization acknowledges them',()=>{const f=fixture();f.api.prepare(f.owner,f.occurrences);f.api.prepare(f.owner,f.occurrences);f.api.acknowledge(new Set(['i1']));f.api.flush();assert.deepEqual(f.calls[0].ids,['i0','i2']);f.api.prepare(f.owner,f.occurrences);f.api.acknowledge(null);assert.equal(f.api.flush(),false);});
check('Direct planar operands and uncovered occurrences retain immediate synchronization',()=>{const f=fixture();for(const n of f.occurrences)n.parent='bool';f.api.prepare(f.owner,f.occurrences);assert.equal(f.calls.length,1);assert.equal(f.api.pending(),null);});
check('Disabled, failed, empty, absent or noncanonical covering surfaces cannot certify deferral',()=>{for(const mutate of [f=>f.ancestor.enabled=false,f=>f.ancestor.splineError='bad',f=>f.states.set('gen',{data:f.data,empty:true}),f=>f.states.delete('gen'),f=>f.scene.meshes=[],f=>f.scene.meshes[0].replicaMatrix=[]]){const f=fixture();mutate(f);f.api.prepare(f.owner,f.occurrences);assert.equal(f.calls.length,1);assert.equal(f.api.pending(),null);}});
check('Groups, nested references, source children, authored occurrence children and malformed cycles fall back',()=>{for(const mutate of [f=>f.spline.type='group',f=>f.spline.type='instance',f=>f.nodes.push({id:'extra',nativeHash:'X',parent:'src',type:'cube'}),f=>f.nodes.push({id:'extra',nativeHash:'X',parent:'i0',type:'cube'}),f=>f.ancestor.parent='gen']){const f=fixture(1);mutate(f);f.api.prepare(f.owner,f.occurrences);assert.equal(f.calls.length,1);}});
check('Stale surface occurrences and newly replaced source displays must synchronize immediately',()=>{for(const mutate of [f=>f.scene.meshes.push({hashId:'I0'}),f=>f.scene.meshes.push({hashId:'S'}),f=>f.env.splineDisplays.set('S',{...f.display}),f=>f.scene.curveReplicas=[]]){const f=fixture(1);mutate(f);f.api.prepare(f.owner,f.occurrences);assert.equal(f.calls.length,1);}});
check('Pending source-reference and display replacements resolve current state at the actual consumer',()=>{const f=fixture(1);f.api.prepare(f.owner,f.occurrences);const other={...f.spline,id:'other',nativeHash:'OTHER'},d={...f.display,hash:'OTHER'};f.nodes.push(other);f.occurrences[0].params.object='OTHER';f.env.splineDisplays.set('OTHER',d);f.api.flush();assert.deepEqual(f.calls[0].sources,['OTHER']);assert.equal(f.scene.curveReplicas[0].display,d);});
check('An owner restored with the same ID but a new reference cannot revive an obsolete request',()=>{const f=fixture(1);f.api.prepare(f.owner,f.occurrences);f.nodes[f.nodes.indexOf(f.occurrences[0])]={...f.occurrences[0]};assert.equal(f.api.flush(),false);assert.equal(f.calls.length,0);});
check('Document/device retirement cancels pending work without invoking the renderer',()=>{for(const mutate of [f=>f.env.scene={meshes:[],curveReplicas:[],gpu:f.env.renderer},f=>f.env.renderer={},f=>f.env.renderer.dead=true,f=>f.scene.gpu.dead=true]){const f=fixture(1);f.api.prepare(f.owner,f.occurrences);mutate(f);assert.equal(f.api.flush(),false);assert.equal(f.calls.length,0);assert.equal(f.api.pending(),null);}});
check('Disposal releases only the retired scene ownership cache and pending owner references',()=>{const f=fixture();f.api.prepare(f.owner,f.occurrences);const cache=f.api.ownership();f.api.cancel({});assert.equal(f.api.ownership(),cache);f.api.cancel(f.scene);assert.equal(f.api.pending(),null);assert.equal(f.api.ownership(),null);});
check('Recursive consumers cannot enter a half-built synchronization',()=>{const f=fixture();f.api.prepare(f.owner,f.occurrences);f.env.onSync=()=>assert.equal(f.api.flush(),false);f.api.flush();assert.equal(f.calls.length,1);});
check('Unexpected synchronous failures preserve live requests for a later safe retry',()=>{const f=fixture();f.api.prepare(f.owner,f.occurrences);f.env.syncError=new Error('test failure');assert.throws(()=>f.api.flush(),/test failure/);assert.equal(f.api.pending().owners.size,3);f.env.syncError=null;f.api.flush();assert.equal(f.api.pending().owners.size,0);});
check('Ownership indexes validate same-length row, hash and order mutations without retaining wrong owners',()=>{const f=fixture();const a=f.api.index();assert.equal(f.api.index(),a);f.scene.meshes[0].hashId='NEW';const b=f.api.index();assert.notEqual(a,b);assert.equal(b.meshes.has('G'),false);f.scene.curveReplicas.reverse();assert.notEqual(f.api.index(),b);});
check('Bounds and clipping are actual publication consumers, including ordinary-to-live transitions',()=>{const f=fixture();f.api.prepare(f.owner,f.occurrences);const b=f.api.bounds();assert.equal(f.calls.length,1);assert.equal(b.curves.size,3);f.api.prepare(f.owner,f.occurrences);assert.deepEqual(f.api.clip(),[1,9]);assert.equal(f.calls.length,2);});
check('Replica hit caches refresh after same-hash replacement, mutable previews and adaptive buffer growth',()=>{const f=fixture(1),m=f.scene.curveReplicas[0];let hit=f.api.hit(m,true);assert.equal(hit.generated,false);hit.projected={old:true};assert.equal(f.api.hit(m,true),hit);f.display.wireVersion++;assert.notEqual(f.api.hit(m,true),hit);hit=f.api.hit(m,true);f.display.lineValues=new Float32Array(12);assert.notEqual(f.api.hit(m,true),hit);hit=f.api.hit(m,true);m.display={...f.display,data:{...f.data}};assert.notEqual(f.api.hit(m,true),hit);assert.equal(f.api.hit(m,true).data,m.display.data);});
check('Symmetry hit ownership resolves nested reflections but retains Instance ownership',()=>{const f=fixture(1),m=f.scene.curveReplicas[0];assert.equal(f.api.hit(m,true).pickHash,'I0');f.occurrences[0].type='symmetry';assert.equal(f.api.hit(m,true).pickHash,'S');const inner={...f.occurrences[0],id:'inner',nativeHash:'INNER'};f.nodes.push(inner);m.replicaSource={hashId:'INNER',replicaSource:{hashId:'S'}};assert.equal(f.api.hit(m,true).pickHash,'S');inner.type='instance';assert.equal(f.api.hit(m,true).pickHash,'INNER');});
check('Cold construction keeps its existing immediate scoped publication path',()=>{const f=fixture();f.env.splineLoadBatch=true;f.api.prepare(f.owner,f.occurrences);assert.equal(f.calls.length,1);assert.equal(f.api.pending(),null);});
check('Real frame measurement includes publication before GPU deformation and all camera/pick consumers drain first',()=>{assert.ok(hasCode(html,'const cpuStart=performance.now();flushReplicaPublication();flushTransform()'));assert.ok(hasCode(html,'function splineProjectionKey(){flushReplicaPublication();'));assert.ok(hasCode(html,'function flushTransform(){flushReplicaPublication();'));assert.ok(hasCode(html,'else engine.flushReplicaPublication()'));assert.ok(hasCode(html,'prepareBooleanReplicas(n,occurrences)'));});
const report={pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/replica-publication-cpu.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("replicaPublication", _logs);
  })();
}

// Scoped replica sync
export async function scopedReplicaSyncChecks({html:providedHTML}={}){
 const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
 const FrameWasmCore=await loadActualBrowserFrameWasmCore();
 const html=providedHTML??await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];
 const check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const source=actualSyncSource(html);
  const I=()=>[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],owner=(id,type='instance',parent=null)=>({id,nativeHash:id,type,parent,params:type==='instance'?{object:'source'}:type==='symmetry'?{X:true}: {type:'matrix','count x':2,'count y':1,'count z':1,'spacing x':5,'spacing y':0,'spacing z':0},enabled:true,visible:true});
  function fixture(count=3){
   const root={id:'source',nativeHash:'source',parent:null,type:'mesh',params:{},enabled:true,visible:true},rows=[root,...Array.from({length:count},(_,i)=>owner('i'+i))],mesh={hashId:'source',vertexCount:3,count:3,triangleCount:1,positions:{key:'positions1'},indices:{key:'indices1'},normals:{key:'normals1'},renderIndices:{key:'render1'},version:1,geometryRevision:1,localBoundsMin:[0,0,0],localBoundsMax:[1,1,1],boundsMin:[0,0,0],boundsMax:[1,1,1],connected:{flags:{},workspace:{range:{label:'connected face range',size:16}}},normalCount:1,buffers:[],replicaFlags:{size:16}},scene={meshes:[mesh],curveReplicas:[]},disposed=[],released=[],counts={references:0,relative:0,topology:0,pose:0};let allocation=0;
   const node=id=>rows.find(n=>n.id===id),byHash=id=>rows.find(n=>n.nativeHash===id),renderer={device:{queue:{writeBuffer(){}}}},splineDisplays=new Map();
   const env={FrameWasmCore,nodes:rows,scene,renderer,polygonGenerator:()=>false,classifiedSurfaceWire:()=>false,draw:()=>{},FM:{I,inv:I,mul:(a)=>a.slice(),fromEuler:I,equal:(a,b)=>a.length===b.length&&a.every((v,i)=>v===b[i]),translation:p=>{const m=I();m.splice(12,3,...p);return m;}},node,objectReference:id=>{counts.references++;return byHash(id)||node(id);},meshLocalMatrix:m=>m?.localOrigin?[1,0,0,0,0,1,0,0,0,0,1,0,...m.localOrigin,1]:null,objectRelativeFrames:requests=>{counts.relative+=requests.length;return requests.map(I);},objectWorld:I,objectPivot:I,frameSoloContains:()=>true,FramePlugins:{owner:()=>null},FrameSpline:{generators:new Set(),states:new Map(),generatorSources:()=>[]},splineDisplays,replicaPlacements:new Map(),surfaceSamplers:new Map(),disposeSurfaceSampler:()=>{},selectionScope:'components',objectSelection:[],objectDescendants:()=>[],syncPoseWorld:meshes=>{counts.pose++;counts.poseOwners=(meshes||scene.meshes).map(m=>m.hashId);return false;},objectBoundsUnion:()=>null,replicaBuilding:false,splineLoadBatch:false,appearanceSignature:'',deferHoverMaps:()=>{},replicaResources:()=>[],gpuLeases:new Map(),meshAllocator:(r,m)=>(label,size)=>{const buffer={id:++allocation,label,size};m.buffers.push(buffer);return buffer;},GPUBufferUsage:{UNIFORM:1,COPY_DST:2,STORAGE:4,COPY_SRC:8},meshRenderGroups:()=>{},disposeMesh:m=>disposed.push(m),releaseGPU:b=>released.push(b),publishTopology:()=>{counts.topology++;for(const [i,m]of scene.meshes.entries())m.faceBase=i;},clearFeatureDraws:()=>{},clearPickGroups:()=>{},refreshMaterialOwners:()=>{},poseSplineLoadMesh:()=>{}};
   const names=Object.keys(env),sync=Function(...names,source+';return syncReplicas;')(...Object.values(env));return {rows,mesh,scene,sync,disposed,released,counts,splineDisplays,owner,node};
  }
  const f=fixture();f.sync();const before=f.scene.meshes.slice(),unrelated=before.filter(m=>m.hashId!=='i1');f.counts.references=0;f.sync(new Set(['i1']));
  check('Scoped sync retains every unrelated mesh, buffer and occurrence order',()=>{assert.deepEqual(f.scene.meshes,before);for(const m of unrelated)assert.equal(f.scene.meshes.find(n=>n.replicaKey===m.replicaKey),m);assert.equal(f.disposed.length,0);assert.ok(f.counts.references<10);assert.deepEqual(f.counts.poseOwners,['i1']);});
  f.rows.find(n=>n.id==='i1').enabled=false;f.sync(new Set(['i1']));
  check('Disabling one requested owner retires only its occurrences',()=>{assert.equal(f.scene.meshes.some(m=>m.hashId==='i1'),false);assert.deepEqual(f.scene.meshes.map(m=>m.hashId),['source','i0','i2']);assert.equal(f.disposed.length,1);assert.equal(f.disposed[0].hashId,'i1');});
  f.rows.push(owner('new'));f.sync(new Set(['new']));
  check('A newly requested owner is appended without moving previous owners',()=>assert.deepEqual(f.scene.meshes.map(m=>m.hashId),['source','i0','i2','new']));
  f.rows.splice(f.rows.findIndex(n=>n.id==='i2'),1);f.sync(new Set(['i2']));
  check('A disappeared requested owner is cleaned while unrelated owners remain',()=>{assert.deepEqual(f.scene.meshes.map(m=>m.hashId),['source','i0','new']);assert.ok(f.disposed.some(m=>m.hashId==='i2'));});
  const nested=fixture(1),inner=nested.rows.find(n=>n.id==='i0');nested.rows.push({...owner('outer'),params:{object:inner.id}});nested.sync();const oldOuter=nested.scene.meshes.find(m=>m.hashId==='outer'),oldInner=nested.scene.meshes.find(m=>m.hashId==='i0');nested.mesh.positions={key:'positions2'};nested.mesh.version++;nested.sync(new Set(['outer']));
  check('Requested nested Instance refreshes its dependency and shared geometry',()=>{const innerNow=nested.scene.meshes.find(m=>m.hashId==='i0'),outerNow=nested.scene.meshes.find(m=>m.hashId==='outer');assert.notEqual(innerNow,oldInner);assert.notEqual(outerNow,oldOuter);assert.equal(innerNow.positions,nested.mesh.positions);assert.equal(outerNow.positions,nested.mesh.positions);assert.equal(outerNow.replicaSource,innerNow);assert.deepEqual(nested.counts.poseOwners,['i0','outer']);});
  const curves=fixture(2);curves.scene.meshes=[];curves.rows[0].type='spline';curves.splineDisplays.set('source',{hash:'source'});curves.sync();const oldCurves=curves.scene.curveReplicas.slice(),oldBuffer=oldCurves[0].uniform;curves.rows[2].enabled=false;curves.sync(new Set(['i1']));
  check('Curve-only scope retains unrelated occurrences and releases removed curve buffers',()=>{assert.deepEqual(curves.scene.curveReplicas,[oldCurves[0]]);assert.equal(curves.scene.curveReplicas[0].uniform,oldBuffer);assert.deepEqual(curves.released,oldCurves[1].buffers);});
  const cloner=fixture(1),clonerSource=cloner.rows[0],c=owner('cloner','cloner'),sym=owner('sym','symmetry');clonerSource.parent=c.id;c.parent=sym.id;cloner.rows.push(c,sym);cloner.sync();const countsBefore=cloner.scene.meshes.filter(m=>m.hashId==='sym').length;cloner.mesh.positions={key:'updated'};cloner.sync(new Set(['sym']));
  check('Requested Symmetry refreshes nested Cloner source occurrences',()=>{assert.equal(cloner.scene.meshes.filter(m=>m.hashId==='sym').length,countsBefore);assert.ok(countsBefore>0);assert.ok(cloner.scene.meshes.filter(m=>['sym','cloner'].includes(m.hashId)).every(m=>m.positions===cloner.mesh.positions));});
  const many=fixture(10000);
  many.rows.push(owner('assembly','group'));many.rows[0].parent='assembly';
  many.node('i5000').params.object='assembly';
  many.sync();const manyBefore=many.scene.meshes.slice();many.counts.references=0;many.counts.relative=0;const started=performance.now();many.sync(new Set(['i5000']));timings.push({name:'One scoped Instance among ten thousand owners',ms:performance.now()-started,references:many.counts.references,relativeFrames:many.counts.relative});
  check('Scoped evaluation visits one owner rather than recomputing ten thousand source frames',()=>{assert.equal(many.counts.relative,1);assert.ok(many.counts.references<=3);assert.deepEqual(many.scene.meshes,manyBefore);});
  const limit=fixture(1);limit.sync();limit.scene.meshes[1].triangleCount=0xfffffffe-1;limit.rows.push(owner('overflow'));limit.sync(new Set(['overflow']));
  check('Scoped creation counts preserved occurrences against the existing global replica limit',()=>{assert.match(limit.node('overflow').splineError,/Native occurrence faces exceed 32-bit viewport IDs/);assert.equal(limit.scene.meshes.length,2);assert.equal(limit.scene.meshes[1].hashId,'i0');});
  const poseSource=extractFunction(html,'syncPoseWorld')+'\n'+extractFunction(html,'writePoseBatch');
  function poseFixture(building,nodes=[]){const meshes=['a','b'].map(hashId=>({hashId,version:0,boundsMin:[0,0,0],boundsMax:[1,1,1],parts:[]})),scene={meshes},events={posed:[],bounds:0,replicas:0},env={scene,splineLoadBatch:false,editDrag:null,poseWorlds:new Map(),nodes,poseConstraints:new Map(),frameTargetRows:()=>[],replicaPlacements:new Map(),
    objectReference:h=>nodes.find(n=>n.nativeHash===h),frameNodeByHash:h=>nodes.find(n=>n.nativeHash===h),
    frameLookupNode:id=>{const i=nodes.findIndex(n=>n.id===id);return i<0?undefined:i;},
    FM:{I,equal:(a,b)=>a.every((v,i)=>v===b[i]),mul:a=>a},FrameWasmCore,poseUniform:(_,m)=>events.posed.push(m.hashId),objectWorld:h=>{const m=I();m[12]=h==='a'?1:2;return m;},meshWorldMatrix:m=>m?.localOrigin?[1,0,0,0,0,1,0,0,0,0,1,0,...m.localOrigin,1]:I(),packedSurfaceIsoColor:()=>0xff012345,transformedBox:(box,m)=>({min:box.min.map((v,i)=>v+m[12+i]),max:box.max.map((v,i)=>v+m[12+i])}),localMeshBox:m=>({min:m.localBoundsMin,max:m.localBoundsMax}),renderer:{},pluginViewport:()=>false,movesSurfacePlacements:()=>false,updateSceneBounds:()=>events.bounds++,replicaBuilding:building,syncReplicas:ids=>{events.replicas++;events.requested=ids&&[...ids];},poseEpoch:0,geometryPoseEpoch:0,measurementCache:{old:true}};const api=Function(...Object.keys(env),poseSource+';return {sync:syncPoseWorld,after:()=>({epoch:poseEpoch,measurementCache})};')(...Object.values(env));return {meshes,events,api};}
  const scopedPose=poseFixture(true);scopedPose.api.sync([scopedPose.meshes[0]]);
  check('Actual scoped pose touches only the explicit mesh while keeping global settlement',()=>{assert.deepEqual(scopedPose.events.posed,['a']);assert.equal(scopedPose.meshes[1].frameWorld,undefined);assert.equal(scopedPose.events.bounds,1);assert.deepEqual(scopedPose.api.after(),{epoch:1,measurementCache:null});});
  const fullPose=poseFixture(false);fullPose.api.sync();
  check('Default actual pose still updates the whole scene and global epoch',()=>{assert.deepEqual(fullPose.events.posed,['a','b']);assert.equal(fullPose.events.bounds,1);assert.equal(fullPose.api.after().epoch,1);});
  check('A moved leaf republishes dependent Instances through its parent group only',()=>{
    const rows=[owner('a','mesh','g'),owner('g','group'),owner('b'),owner('other'),owner('elsewhere','group')];
    rows[2].params.object='g';rows[3].params.object='elsewhere';
    const f=poseFixture(false,rows);
    Object.assign(f.meshes[1],{replicaSource:f.meshes[0],replicaMatrix:I(),version:1,replicaVersion:1});
    f.api.sync([f.meshes[0]],new Set(['a']));
    assert.deepEqual(f.events.requested,['b']);assert.equal(f.events.replicas,1);
  });
  check('Boolean preparation preserves explicit scopes while only certified curves use the publication barrier',()=>{assert.ok(hasCode(html,'if(occurrences.length)engine.prepareBooleanReplicas(n,occurrences)'));assert.ok(hasCode(html,'if(immediate.size)syncReplicas(immediate)'));assert.ok(hasCode(html,'if(splineLoadBatch){syncReplicas(new Set(occurrences.map(n=>n.id)))'));});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Material replica batches
export async function materialReplicaBatchesChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Execute the owning batch collector with inert GPU records. Native pixel/shader
// qualification is provided separately by material-replica-batches-browser.mjs.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const FrameWasmCore=await loadActualBrowserFrameWasmCore();
const source=extractBetween(html,'function issueReplicaSurface(','function retireOrderedReplicas('),identity=()=>Float64Array.from([1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]);
function fixture(){
 const scene={meshes:[]},record={writes:[],draws:[],bindings:[],released:[]},state={pipeline:{},instances:{}},materialState={...state,material:true},library={group:{}},r={device:{limits:{maxBufferSize:256*1024*1024,maxStorageBufferBindingSize:128*1024*1024},queue:{writeBuffer(buffer,offset,data){buffer.data=new Uint8Array(data.buffer,data.byteOffset,data.byteLength).slice();record.writes.push(buffer);}},createBindGroup:descriptor=>descriptor}},pass={setPipeline(){},setBindGroup(...args){record.bindings.push(args);},setIndexBuffer(){},draw(count,instances){record.draws.push({count,instances,indexed:false});},drawIndexed(count,instances){record.draws.push({count,instances,indexed:true});}},options={safe:true,pending:false};
 const collect=Function('scene','viewIndex','frameCount','pluginSurfaceStyle','pluginSurfaceFilter','meshVisible','materialTransparent','materialMeshGPU','materialReplicaPipeline','replicaPipeline','replicaBatchOrderSafe','releaseGPU','meshAllocator','GPUBufferUsage','FM','polygonWire','floatingOriginRebases',source+';return drawReplicaBatches;')(scene,0,5,m=>m.style,m=>m.filter,m=>m.visible!==false,m=>m.transparent,(r,m)=>m.material,(r,m,a)=>options.pending?null:materialState,()=>options.pending?null:state,()=>options.safe,buffer=>{assert.ok(!buffer.dead);buffer.dead=true;record.released.push(buffer);},(r,owner)=>(label,size)=>{const buffer={label,size};owner.buffers.push(buffer);return buffer;},{STORAGE:1,COPY_DST:2},{determinant:()=>1},()=>false,0);
 const canonical={positions:{},indices:{},normals:{},renderIndices:{},connected:{flags:{}},splineWireEdges:{},buffers:[],shadingBindGroup:{},count:36,faceBase:0,materialTags:[],frameWorld:identity(),frameInverse:identity(),hashId:'source'};scene.meshes.push(canonical);
 const mesh=(id,{material=false,table,projection='identity',uv,geometry}={})=>{const m={...canonical,hashId:id,replicaMatrix:identity(),replicaSource:canonical,frameWorld:identity(),frameInverse:identity(),faceBase:scene.meshes.length*12,materialTags:material?[{materialUID:'paint'}]:[],mappingSignature:projection,materialTable:table||canonical.materialTable||{},...geometry?{positions:geometry}:{}};FrameWasmCore.replicaPackObjectFrames([0,0,0],[[m,m.frameWorld,0xff124897]]);if(material)m.material={state:library,bindings:{grouped:false,uv,groups:new Map([[m,{group:{label:id}}]])}};scene.meshes.push(m);return m;};
 const run=(slot='scene')=>collect(r,pass,()=>true,slot),issue=drawn=>{for(const m of scene.meshes)drawn.draw(m);};
 return {scene,record,options,canonical,mesh,run,issue};
}

{
 const f=fixture(),a=f.mesh('a'),b=f.mesh('b'),drawn=f.run();assert.equal(drawn.size,2);assert.equal(f.record.draws.length,0,'collector never advances draws ahead of scene order');assert.equal(drawn.draw(b),false);assert.equal(drawn.draw(a),true);assert.deepEqual(f.record.draws,[{count:36,instances:2,indexed:true}]);const buffer=f.record.writes[0],words=new Uint32Array(buffer.data.buffer);assert.equal(words[30],a.faceBase+1);assert.equal(words[62],b.faceBase+1);
 const writes=f.record.writes.length;f.run();assert.equal(f.record.writes.length,writes,'steady frames retain affine buffer');b.splineHighlightActive=true;f.run();assert.equal(f.record.writes.length,writes+1);assert.equal(new Uint32Array(buffer.data.buffer)[63],1,'highlight flag belongs to this occurrence');
 const moved=identity();moved[12]=17;FrameWasmCore.replicaPackObjectFrames([0,0,0],[[b,moved,0xff124897]]);f.run();assert.equal(new Float32Array(buffer.data.buffer)[44],17,'updated affine translation reaches second occurrence');
}
{
 const f=fixture(),table={},a=f.mesh('red-a',{material:true,table}),b=f.mesh('red-b',{material:true,table}),c=f.mesh('other projection',{material:true,table,projection:'other'}),d=f.mesh('other table',{material:true,table:{}});a.material.bindings.grouped=b.material.bindings.grouped=true;const drawn=f.run();assert.equal(drawn.size,2);f.issue(drawn);assert.deepEqual(f.record.draws,[{count:36,instances:2,indexed:false}],'masked materials retain corner draw addressing');assert.ok(f.record.bindings.some(([slot])=>slot===3),'instanced material binds group3 frames');assert.ok(!drawn.has(c)&&!drawn.has(d),'projection and compiled material buffers partition batches');
}
{
 const f=fixture(), table={}, uv={};
 f.mesh('a',{material:true,table,uv});
 f.mesh('b',{material:true,table,uv});
 const c=f.mesh('c',{material:true,table,uv:{}});const drawn=f.run();assert.equal(drawn.size,2);f.issue(drawn);assert.equal(f.record.draws[0].indexed,false,'imported UV addresses retain corner draw');assert.ok(!drawn.has(c));
}
{
 const f=fixture();
 f.mesh('a');
 f.mesh('b');
 const c=f.mesh('transparent'), d=f.mesh('filtered'), e=f.mesh('paged');c.transparent=true;d.filter={};e.paged=true;assert.equal(f.run().size,2);f.options.safe=false;assert.equal(f.run().size,0,'failed order certificate keeps native single draws');assert.equal(f.canonical.replicaBatches.size,0,'rejected group retires old affine records');assert.equal(f.record.released.length,1);
 f.options.safe=true;f.options.pending=true;assert.equal(f.run().size,0,'pending pipeline retains ordinary rendering');
}
{
 const f=fixture();f.mesh('a');f.mesh('b');f.run('scene');f.run('background');assert.equal(f.canonical.replicaBatches.size,2);f.scene.meshes[1].visible=false;f.run('scene');assert.equal(f.canonical.replicaBatches.size,1,'current slot cleanup retains live transform background');f.run('background');assert.equal(f.canonical.replicaBatches.size,0);assert.equal(f.record.released.length,2);
}
{
 const f=fixture(),a=f.mesh('a'),b=f.mesh('b');b.connected={flags:{}};assert.equal(f.run().size,0,'different component selection buffers never share a draw');b.connected=a.connected;b.normals={};assert.equal(f.run().size,0,'stale shading publication does not enter source batch');
}
assert.ok(hasCode(html,'[0,3,4,5,10,11,13].map(binding=>'),'material mesh reserves seven vertex storage bindings plus one instance array');
const shader=extractBetween(html,'const shaderSource = `','function clearFeatureDraws(');assert.equal((shader.match(/logicalIndices/g)||[]).length,1,'removed material binding2 is only an unused shared shader declaration');
console.log('PASS: material replica grouping, first-occurrence draw order, affine/face/highlight flags, UV/mask addressing, exclusions, publication resources and bounded slot retirement (CPU only)');
    return finalizeCapturedScript("materialReplicaBatches", _logs);
  })();
}

// Replica batch order
export async function replicaBatchOrderChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const block=extractBetween(html,'function frameReplicaScreenBounds(','let visibilityFrustum=null;');
  const context={scene:null,canvas:{width:1000,height:1000},frame:1,view:0,epoch:0,camera:null};
  const api=Function('context',`let scene,canvas,frameCount,viewIndex,poseEpoch;const cameraUniform=()=>context.camera,meshVisible=mesh=>mesh.visible!==false;${block};return {bounds:frameReplicaScreenBounds,index:createFrameReplicaOrderIndex,safe(list){scene=context.scene;canvas=context.canvas;frameCount=context.frame;viewIndex=context.view;poseEpoch=context.epoch;return replicaBatchOrderSafe(list);}};`)(context);
  const camera=(orthographic=false)=>{const c=new Float32Array(36);c[0]=c[5]=c[10]=c[15]=1;c[19]=1;c[20]=1;c[21]=1;c[24]=.001;c[25]=100;c[26]=orthographic?1:0;c[27]=1;c[28]=c[29]=1000;return c;};
  const box=(name,rect)=>({name,rect,triangleCount:1,boundsMin:[-.1,-.1,0],boundsMax:[.1,.1,0]});
  check('Coplanar and quantized near-depth overlapping pixels keep their authored draw order',()=>{for(const name of ['coplanar','near-depth']){const a=box('first',[100,100,110,110]),middle=box(name,[500,500,510,510]),later=box('later',[505,505,515,515]),rows=[a,middle,later],i=api.index(rows,m=>m.rect,()=>true,1000,1000);assert.equal(i.safe([a,later]),false);}});
  check('Gapped occurrences can batch when every intervening pixel bound is disjoint',()=>{const a=box('first',[0,0,10,10]),middle=box('middle',[30,30,40,40]),later=box('later',[100,100,110,110]),i=api.index([a,middle,later],m=>m.rect,()=>true,1000,1000);assert.equal(i.safe([a,later]),true);});
  check('Contiguous authored members preserve draw order even with overlapping surfaces',()=>{const rows=[box('a',[1,1,9,9]),box('b',[1,1,9,9])],i=api.index(rows,()=>{throw Error('Unnecessary projection');},()=>true,1000,1000);assert.equal(i.safe(rows),true);assert.equal(i.safe(rows.toReversed()),false);});
  check('Invisible intervening owners do not prohibit a safe batch',()=>{const a=box('a',[1,1,9,9]),middle=box('hidden',[1,1,9,9]),b=box('b',[1,1,9,9]),i=api.index([a,middle,b],m=>m.rect,m=>m!==middle,1000,1000);assert.equal(i.safe([a,b]),true);});
  check('Screen-wide and near-plane ambiguous later members fall back safely',()=>{const a=box('a',[1,1,9,9]),middle=box('m',[300,300,400,400]),b=box('b',[0,0,2000,2000]),i=api.index([a,middle,b],m=>m.rect,()=>true,2000,2000);assert.equal(i.safe([a,b]),false);const c=camera();b.boundsMin=[-1,-1,3.19];b.boundsMax=[1,1,3.21];assert.deepEqual(api.bounds(b,c,1000,1000),[0,0,1000,1000]);});
  let projected=0,visited=0;const rows=Array.from({length:10000},(_,i)=>box(String(i),[(i%100)*10,Math.floor(i/100)*10,(i%100)*10+1,Math.floor(i/100)*10+1])),i=api.index(rows,m=>{projected++;return m.rect;},()=>{visited++;return true;},1000,1000),at=performance.now();
  for(let k=0;k<1000;k++)i.safe([rows[k],rows[k+5000]]);timings.push({name:'1000 batch certificates across 10000 scene owners',ms:performance.now()-at});
  check('All groups share one bounded spatial build per index',()=>{assert.equal(projected,10000);assert.equal(visited,10000);});
  check('Pathological screen overlap exhausts bounded work and falls back without quadratic traversal',()=>{const many=Array.from({length:10000},(_,k)=>box(String(k),[1,1,2,2])),index=api.index(many,m=>m.rect,()=>true,1000,1000);for(let k=0;k<1000;k++)assert.equal(index.safe([many[5000],many[5002]]),false);});
  const sample=box('sample');sample.boundsMin=[-.1,-.1,0];sample.boundsMax=[.1,.1,0];const obstacle=box('obstacle');obstacle.boundsMin=[-.1,-.1,0];obstacle.boundsMax=[.1,.1,0];const first=box('first');first.boundsMin=[-2,-2,0];first.boundsMax=[-1.9,-1.9,0];context.scene={meshes:[first,obstacle,sample]};context.camera=camera(true);
  check('Per-view camera changes invalidate the screen certificate within one frame',()=>{assert.equal(api.safe([first,sample]),false);obstacle.boundsMin=[10,-.1,0];obstacle.boundsMax=[11,.1,0];context.epoch++;assert.equal(api.safe([first,sample]),true);context.camera[0]=0;context.camera[8]=1;context.camera[10]=0;context.view=1;assert.equal(api.safe([first,sample]),false);});
  check('Physical canvas and render-output surfaces keep independent order certificates',()=>{context.camera=camera(true);context.canvas={clientWidth:1000,clientHeight:1000};context.frame++;assert.equal(api.safe([first,sample]),true);context.canvas={width:2000,height:500};context.frame++;assert.equal(api.safe([first,sample]),true);});
  const f=Math.fround,mul=(m,p)=>[0,1,2].map(axis=>f(f(f(f(m[axis]*p[0])+f(m[4+axis]*p[1]))+f(m[8+axis]*p[2]))+m[12+axis]));
  function shaderPixel(mesh,c,p,w,h){let q=p.map(f);if(mesh.posed)q=mul(Float32Array.from(mesh.frameWorld),q);q=q.map((v,k)=>f(f(v-c[16+k])*c[19]));const matrix=Float32Array.from(c.slice(0,16));matrix[14]=f(matrix[14]-f(3.2));q=mul(matrix,q);const depth=-q[2],factor=c[26]?c[21]:c[27];return [f(f(f(q[0]+c[22])*factor)/c[20])/(c[26]?1:depth)*w/2+w/2,h/2-f(f(q[1]+c[23])*factor)/(c[26]?1:depth)*h/2,depth];}
  check('Outward bounds cover Float32 shader projection under shear, reflection and far origins',()=>{for(const ortho of [false,true])for(let caseId=0;caseId<80;caseId++){const c=camera(ortho),origin=caseId%3===0?1e8:0,mesh={posed:true,frameWorld:[-1.00000006,.12,0,0,.23,1.0000001,0,0,0,.04,1,0,origin+.1,.2,0,1],localBoundsMin:[-1,-.6,-.2],localBoundsMax:[1,.6,.2],boundsMin:[origin-3,-2,-1],boundsMax:[origin+3,2,1]};c[16]=origin;c[19]=.3;c[22]=caseId*.001;c[23]=caseId*-.0008;const bounds=api.bounds(mesh,c,1000,1000);for(let n=0;n<100;n++){const p=mesh.localBoundsMin.map((v,k)=>v+(mesh.localBoundsMax[k]-v)*((Math.sin(n*13+caseId*7+k*3)+1)/2)),pixel=shaderPixel(mesh,c,p,1000,1000);if(pixel[2]>=c[24]&&pixel[2]<=c[25]&&pixel[0]>=0&&pixel[0]<=1000&&pixel[1]>=0&&pixel[1]<=1000)assert.ok(bounds&&pixel[0]>=bounds[0]&&pixel[0]<=bounds[2]&&pixel[1]>=bounds[1]&&pixel[1]<=bounds[3],JSON.stringify({bounds,pixel}));}}});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Native line batch order
export async function nativeLineBatchOrderChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 try{
  const source=extractFunction(html,'drawNativeSurfaceLines');assert.ok(hasCode(source,'firsts?.get(mesh)'));
  function fixture(code=source){const draws=[],a={name:'selected source A',highlight:true,edgeCounts:[4],classified:true,visible:true},b={name:'source B',highlight:false,edgeCounts:[4],classified:true,visible:false},first={...b,name:'B first',replicaMatrix:{},visible:true},last={...b,name:'B last',replicaMatrix:{},visible:true},batch={viewIndex:0,slot:'scene',surfaceFrame:5,list:[first,last],buffer:{}},scene={meshes:[a,b,first,last]},r={nativeSurfaceLines:{pipeline:'single',instancePipeline:'batch',instanceLayout:{}},device:{createBindGroup:()=>({})}},canvas={dataset:{}},pass={setPipeline(value){this.pipeline=value;},setBindGroup(slot,value){if(slot===1)this.row=value;},draw(_count,instances=1){draws.push({owner:this.row.name,highlight:this.pipeline==='batch'?false:this.row.highlight,instances});}},environment={frameNavigation:null,splineLineStreams:new WeakMap(),shadingMode:'solid-isoparms',scene,canvas,frameCount:5,viewIndex:0,polygonWire:()=>true,meshVisible:m=>m.visible,classifiedSurfaceWire:m=>m.classified,materialTransparent:()=>false,pluginSurfaceStyle:()=>false,pluginSurfaceFilter:m=>m.filter,nativeFilteredLinePipeline:()=>null,nativeLineGlobal:()=>({}),nativeSurfaceLineRow:(_r,_s,m)=>({group:m}),deferPluginSceneLines:()=>false};b.replicaBatches=new Map([['B',batch]]);const edges=extractBetween(html,'function issueNativeLineEdges(','const SPLINE_WIRE_MARK=');const render=Function(...Object.keys(environment),edges+'\n'+code+'\nreturn drawNativeSurfaceLines;')(...Object.values(environment));return {scene,r,draws,first,last,batch,a,b,run(background=null){draws.length=0;render(r,pass,{},{},100,100,background,{});return draws;}};}
  const f=fixture();assert.deepEqual(f.run().map(d=>d.owner),['selected source A','source B']);assert.deepEqual(f.draws.map(d=>d.instances),[1,2]);assert.equal(f.draws.at(-1).highlight,false);checks.push({name:'Native line batches issue at their first authored occurrence after earlier independent owners',pass:true});
  const beforeFirst=replaceCode(source,'for(const item of ordered?.runs||scene.meshes){','for(const item of [...firsts?.keys()||[],...scene.meshes]){');const historical=fixture(replaceCode(beforeFirst,'const batches=firsts?.get(mesh);','const batches=firsts?.get(mesh);firsts?.delete(mesh);'));assert.deepEqual(historical.run().map(d=>d.owner),['source B','selected source A']);assert.equal(historical.draws.at(-1).highlight,true);checks.push({name:'Historical upfront batch schedule is a negative control for a coplanar highlight painter',pass:true});
  const ordinary=fixture();ordinary.b.replicaBatches.clear();assert.deepEqual(ordinary.run().map(d=>d.owner),['selected source A','B first','B last']);assert.deepEqual(ordinary.draws.map(d=>d.instances),[1,1,1]);checks.push({name:'An unbatched scene preserves ordinary owner order and issues no extra draws',pass:true});
  const stale=fixture();stale.batch.surfaceFrame=4;assert.deepEqual(stale.run().map(d=>d.owner),['selected source A','B first','B last']);stale.batch.surfaceFrame=5;stale.batch.viewIndex=1;assert.deepEqual(stale.run().map(d=>d.owner),['selected source A','B first','B last']);checks.push({name:'Stale frames and other view batches fall back to each ordinary owner',pass:true});
  const background=fixture();background.batch.slot='background';background.batch.surfaceFrame=3;assert.deepEqual(background.run({cache:{builtFrame:3}}).map(d=>d.owner),['selected source A','source B']);assert.deepEqual(background.draws.map(d=>d.instances),[1,2]);checks.push({name:'A live transform background line batch retains first-member ordering',pass:true});
  const parts=fixture();parts.b.parts=[{},{},{}];assert.deepEqual(parts.run().map(d=>d.owner),['selected source A','source B','source B','source B']);assert.deepEqual(parts.draws.map(d=>d.instances),[1,2,2,2]);checks.push({name:'Source parts remain adjacent inside the same occurrence batch',pass:true});
  // Two 32-copy runs reference the same source through different Instance levels.
  const row = {positions:{}, normals:{}, indices:{}, renderIndices:{}, lines:{}, splineWireEdges:{},
    connected:{flags:{}}, frameVisible:true, triangleCount:1, boundsMin:[0,0,0], boundsMax:[1,1,1]};
  const meshes = Array.from({length:64}, (_,i) => ({...row, hashId:i<32?'rack':'instance', faceBase:i,
    frameWords:new Uint32Array(32), replicaSource:i<32?row:{replicaSource:row}}));
  const writes=[], mock = {device:{limits:{maxBufferSize:16384,maxStorageBufferBindingSize:16384},
    createBindGroup:()=>({}),queue:{writeBuffer(_b,_offset,data){writes.push(data);}}}};
  const env = {scene:{meshes,topologyRevision:1}, poseEpoch:1, visibilityEpoch:1, floatingOriginRebases:0, frameNavigation:{},
    surfaceLineColorState:{}, classifiedSurfaceWire:m=>!!m.splineWireEdges, GPUBufferUsage:{STORAGE:1,COPY_DST:2},
    makeGPUBuffer:(_d,spec)=>spec, replicaFrameLayout:()=>({}), releaseGPU(){}};
  const build = Function('env', `with(env){${extractFunction(html,'replicaOwner')}
    ${extractFunction(html,'retireOrderedReplicas')}
    ${extractFunction(html,'orderedReplicaFrameBytes')}
    ${extractFunction(html,'copyReplicaFrame')}
    ${extractFunction(html,'orderedReplicaPlan')}return orderedReplicaPlan;}`)(env);
  const plan=build(mock);
  assert.deepEqual(plan.runs.map(r=>[r.from,r.to,r.start]),[[0,32,0],[32,64,32]]);
  assert.equal(build(mock),plan);
  assert.equal(writes.length,1);
  assert.equal(writes[0][63*32+30],64);
  meshes[42].frameWords[19]=173;
  env.surfaceLineColorState={};
  assert.equal(build(mock).buffer,plan.buffer);
  assert.equal(writes[1][42*32+19],173);
  for(const [field,value] of Object.entries({hashId:'other',lines:{},indices:{},splineWireEdges:{},
      connected:{flags:{}},materialTags:[{}],replicaSource:{replicaSource:{}}})){
    const old=meshes[42][field];
    meshes[42][field]=value;
    env.scene.topologyRevision++;
    assert.equal(build(mock).instances,32,field);
    meshes[42][field]=old;
  }
  checks.push({name:'Nested runs share exact geometry and masks, respect owner boundaries and refresh selection tint',pass:true});
  return {pass:true,checks};
 }catch(error){return {pass:false,checks,error:error.stack};}
}

// Render bundle cache
export async function renderBundleCacheChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Command-level regression over the actual runtime. Native pixel coverage is separate.

const sourceOverride=process.argv.find(arg=>arg.startsWith('--source='))?.slice(9);
const html=await readFile(sourceOverride||new URL('../index.html',import.meta.url),'utf8');
const hasDense=hasCode(html,'const NAVIGATION_DRAW_WGSL=');
const source=hasDense
 ?[extractBetween(html,'function opaqueMeshDraw(','const NAVIGATION_DRAW_WGSL='),
   extractFunction(html,'issueNavigationSurfaces'),
   extractFunction(html,'fitNavigationBounds'),
   extractBetween(html,'function tryRenderGeometryBundles(','function makeWireIDTarget(')].join('\n')
 :extractBetween(html,'function opaqueMeshDraw(','function makeWireIDTarget(');
const checks=[];
function fixture(count=513){
 let serial=0;const resource=()=>({id:++serial}),pipeline=resource(),posed=resource(),wire=resource(),plain=resource(),ortho=resource(),library=resource(),materialPipeline={...resource(),material:true};
 const meshes=Array.from({length:count},(_,i)=>({id:i,triangleCount:2,count:6,renderIndices:resource(),shadingBindGroup:resource(),boundsMin:[i,0,0],boundsMax:[i+1,1,1]}));
 const env={frameNavigation:null,elementMode:'object',shadingMode:'solid',viewIndex:0,scene:{meshes},builds:0,clip:Infinity,replicaCalls:0,drawCloudInstances:()=>0,deferPluginSceneLines:()=>false,drawViewGrid:()=>{},drawSplineDisplays:()=>{},splineDisplays:new Map()};
 env.drawOrderedReplicas=()=>null;
 env.drawReplicaBatches=()=>{env.replicaCalls++;return batches();};
 const record=()=>{const state={groups:[],pipeline:null,index:null},draws=[];return {draws,setPipeline(p){state.pipeline=p;},setBindGroup(n,g){state.groups[n]=g;},setIndexBuffer(b){state.index=b;},draw(n){draws.push({pipeline:state.pipeline,groups:[...state.groups],index:null,count:n});},drawIndexed(n){draws.push({pipeline:state.pipeline,groups:[...state.groups],index:state.index,count:n});},executeBundles(bundles){for(const bundle of bundles)draws.push(...bundle);state.groups=[];state.pipeline=null;state.index=null;},finish(){return draws;}};};
 const r={bindGroup:resource(),surfaceTargets:[{format:'bgra8unorm'}],wireTargets:[{format:'bgra8unorm'},{format:'r32uint'},{format:'rgba32float'}],device:{createRenderBundleEncoder(){env.builds++;return record();}}};
 const materialMeshGPU=(r,m)=>m.material?{state:{group:m.library||library},bindings:{groups:new Map((m.parts||[m]).map(p=>[p,{group:p.materialGroup}])),grouped:!!m.grouped}}:null;
 const meshVisible=m=>m.triangleCount>0&&m.frameVisible!==false&&m.boundsMin[0]<env.clip;
   const api2=Function('env','materialMeshGPU','meshPipelines','pluginSurfaceFilter','filteredSurfacePipeline','materialPipeline','polygonWire','classifiedSurfaceWire','plainWireSurfacePipeline','importedUV','pluginSurfaceStyle','frameViewKind','meshVisible',`with(env){${source};return {opaqueMeshDraw,issueOpaqueMesh,tryRenderGeometryBundles,renderGeometry};}`)(env,materialMeshGPU,(r,m)=>({pipeline:env.viewIndex?ortho:m.posed?posed:pipeline,wireSurfacePipeline:wire}),m=>m.filter,(r,m,f)=>f,(r,m)=>m.materialPipeline||materialPipeline,()=>env.shadingMode!=='solid',m=>!!m.classified,()=>plain,m=>m.uv,m=>m.style,i=>i!==0,meshVisible);
 const batches=()=>{const set=new Set(meshes.filter(m=>m.batched));set.draw=m=>{if(!m.batchFirst)return false;const d=api2.opaqueMeshDraw(r,m);api2.issueOpaqueMesh(pass,d);return true;};return set;};let pass;
 const run=(cached=true)=>{pass=record();pass.setBindGroup(0,r.bindGroup);const batch=batches();if(cached){const result=api2.tryRenderGeometryBundles(r,pass,batch);return {draws:pass.draws,result};}for(const m of meshes){if(batch.draw(m)||batch.has(m)||m.style||!meshVisible(m))continue;api2.issueOpaqueMesh(pass,api2.opaqueMeshDraw(r,m),m);}return {draws:pass.draws};};
 const normalize=draws=>draws.map(d=>({pipeline:d.pipeline,index:d.index,count:d.count,groups:[d.groups[0],d.groups[1],...(d.pipeline.material?[d.groups[2]]:[]),...(d.pipeline.filtered?[d.groups[3]]:[])]}));
 const parity=()=>assert.deepEqual(normalize(run(true).draws),normalize(run(false).draws));
 const geometry=(include)=>{pass=record();env.replicaCalls=0;const visible=api2.renderGeometry(r,pass,1024,900,include);return {visible,replicaCalls:env.replicaCalls,draws:pass.draws};};
 return {env,r,meshes,resource,run,parity,geometry,api:api2};
}
function check(name,fn){fn();checks.push({name,pass:true});}
check('Ordered opaque bundles retain mixed material, instanced, paged and plugin fallback command order',()=>{const f=fixture();f.meshes[10].batched=true;f.meshes[10].batchFirst=true;f.meshes[30].batched=true;f.meshes[100].paged=true;f.meshes[200].style={};f.meshes[300].material=true;f.meshes[300].materialGroup=f.resource();f.meshes[350].filter={pipeline:{...f.resource(),filtered:true},group:f.resource()};f.parity();});
check('Idle draws and camera uniform writes reuse bundles; camera binding replacement re-encodes',()=>{const f=fixture();f.parity();const n=f.env.builds;for(let i=0;i<100;i++){f.r.bindGroup.content=i;f.run();}assert.equal(f.env.builds,n);f.r.bindGroup=f.resource();f.parity();assert.equal(f.env.builds,n*2);});
check('Pipeline, shading binding, index resource, count and part replacements invalidate the owning block',()=>{const f=fixture();f.parity();for(const mutate of [m=>m.posed=true,m=>m.shadingBindGroup=f.resource(),m=>m.renderIndices=f.resource(),m=>m.count+=3,m=>m.parts=[{...m,shadingBindGroup:f.resource()}]]){const n=f.env.builds;mutate(f.meshes[10]);f.parity();assert.equal(f.env.builds,n+1);}});
check('Visibility, material resource and dynamically changed batch membership refresh exact commands',()=>{const f=fixture();f.meshes[5].material=true;f.meshes[5].materialGroup=f.resource();f.parity();for(const mutate of [()=>f.meshes[5].library=f.resource(),()=>f.meshes[10].frameVisible=false,()=>{f.meshes[11].batched=true;f.meshes[11].batchFirst=true;},()=>{f.meshes[11].batched=false;f.meshes[11].batchFirst=false;},()=>f.meshes[10].frameVisible=true]){mutate();f.parity();}});
check('Whole-object bounds update coarse culling without re-encoding affine resources',()=>{const f=fixture(256);f.run();const n=f.env.builds;f.env.clip=-1;assert.equal(f.run().draws.length,0);for(const m of f.meshes){m.boundsMin[0]-=300;m.boundsMax[0]-=300;}assert.equal(f.run().draws.length,256);assert.equal(f.env.builds,n);});
check('Replacing the mesh list and shrinking a live list cannot replay retired objects',()=>{const f=fixture();f.run();f.meshes.pop();f.parity();assert.equal(f.run().draws.length,512);f.env.scene.meshes=f.meshes.slice();const old=f.r.geometryBundles,n=f.env.builds;f.run();assert.equal(f.r.geometryBundles,old);assert.equal(f.env.builds,n,'unchanged published occurrence list preserves commands');f.env.scene.meshes=[...f.env.scene.meshes].reverse();f.run();assert(f.env.builds>n);});
check('Perspective and orthographic surface modes own bounded independent command variants',()=>{const f=fixture();for(const view of [0,1,2,3])for(const mode of ['solid','solid-wire','solid-isoparms']){f.env.viewIndex=view;f.env.shadingMode=mode;f.parity();}assert.equal(f.r.geometryBundles.variants.size,6);});
check('Component mode and small scenes keep the ordinary renderer',()=>{const f=fixture();f.env.elementMode='vertex';assert.equal(f.run().result,null);assert.equal(f.env.builds,0);assert.equal(fixture(255).run().result,null);});
check('A full pass after dense navigation records the deferred surface segments once',()=>{
 const f=fixture(),{env}=f;
 Object.assign(env,{
  validateNavigationGeometry(r,plan,segments){plan.geometry=segments;},
  visibleNavigationRows:plan=>plan.geometry.map(segment=>({segment,rows:segment.rows})),
  issueDenseNavigation:()=>true,frameNavigation:{}
 });
 const dense=f.run();
 assert.equal(dense.result,f.meshes.length);
 assert.equal(env.builds,0);
 env.frameNavigation=null;
 f.parity();
 const count=env.builds;
 assert.ok(count>0);
 f.parity();assert.equal(env.builds,count);
 f.meshes[3].shadingBindGroup=f.resource();
 f.parity();assert.equal(env.builds,count+1);
});
check('View-only patch changes rebuild only affected blocks and invalidate stale ranges in each variant', () => {
  const f=fixture(), {env,r,meshes}=f;
  const nav={scene:env.scene,ready:true};
  let topology=0, rebuilds=0;
  Object.assign(env,{
    navigationScene:nav, retireOrderedReplicas() {}, retireNavigationAtlas() {},
    syncReplicas() { rebuilds++; }, publishTopology() { topology++; }
  });
  const sync=Function('env','with(env){'+extractFunction(html,'syncFastPatchLodScene')+';return syncFastPatchLodScene;}')(env);
  const modes=['solid','solid-isoparms'];
  for(const mode of modes){env.shadingMode=mode;f.parity();}
  const cache=r.geometryBundles, initial=env.builds;
  const patch=meshes[63];
  patch.count=12;
  patch.triangleCount=4;
  patch.shadingBindGroup=f.resource();
  patch.renderIndices=f.resource();
  meshes[81].material=true;
  meshes[81].materialGroup=f.resource();
  r.surfaceScene=env.scene;
  sync(r,true,false,true);
  assert.equal(nav.ready,false);
  assert.equal(topology,1);
  assert.equal(r.surfaceScene,null);
  for(const mode of modes){env.shadingMode=mode;f.parity();}
  assert.equal(env.builds-initial,4,'Two 64-owner blocks per variant');
  assert.equal(r.geometryBundles,cache);
  const before=env.builds;
  patch.renderIndices=f.resource();
  sync(r,false,false,true);
  f.parity();
  assert.equal(env.builds-before,1);
  assert.equal(topology,1);
  assert.equal(rebuilds,0);
  sync(r,true,true,false);
  assert.equal(rebuilds,1);
  assert.equal(r.geometryBundles,null);
  f.parity();
});
check('Full-scene bundle admission avoids rebuilding instance groups while other renderer routes retain them',()=>{
 for(const shading of ['solid','solid-wire','solid-isoparms']){const f=fixture(256);f.env.shadingMode=shading;f.meshes[0].replicaMatrix={};const row=f.geometry();assert.equal(row.replicaCalls,0,shading);assert.equal(row.visible,256);assert.equal(row.draws.length,256);}
 for(const configure of [f=>f.env.elementMode='vertex',f=>{delete f.r.device.createRenderBundleEncoder;}]){const f=fixture(256);f.meshes[0].replicaMatrix={};configure(f);assert.equal(f.geometry().replicaCalls,1);}
 const partial=fixture(256);partial.meshes[0].replicaMatrix={};assert.equal(partial.geometry(()=>true).replicaCalls,1);
 const small=fixture(255);small.meshes[0].replicaMatrix={};assert.equal(small.geometry().replicaCalls,1);
 const off=fixture(256);off.meshes[0].replicaMatrix={};off.env.shadingMode='off';assert.equal(off.geometry().replicaCalls,0);
});
const report={pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks};await mkdir(new URL('results/',import.meta.url),{recursive:true});await writeFile(new URL('results/render-bundle-cache-cpu.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("renderBundleCache", _logs, _exitCode);
  })();
}

// Transform background work
export async function transformBackgroundWorkChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],expand=Function(extractFunction(html,'expandTransformTouching')+';return expandTransformTouching;')(),check=(name,fn)=>{fn();checks.push({name,pass:true});},box=(id,x,y=0)=>({id,boundsMin:[x,y,0],boundsMax:[x+1,y+1,1],frameVisible:true});
 const original=(meshes,moving,epsilon)=>{let added=true;while(added){added=false;for(const m of meshes)if(m.frameVisible!==false&&!moving.has(m)&&[...moving].some(a=>a.boundsMin.every((n,i)=>n<=m.boundsMax[i]+epsilon&&a.boundsMax[i]+epsilon>=m.boundsMin[i]))){moving.add(m);added=true;}}return moving;};
 try{
  for(const [name,positions,epsilon]of [['transitive touching',[0,1,2],0],['reflected negative coordinates',[-3,-2,-1],0],['same epsilon contact',[0,1.000001,2.000002],.000002],['disjoint',[0,4,8],0]]){
   const meshes=[...positions.map((x,i)=>box('m'+i,x)),...Array.from({length:8},(_,i)=>box('far'+i,100+i*3))],expected=original(meshes,new Set([meshes[0]]),epsilon),moving=new Set([meshes[0]]),complete=expand(meshes,moving,epsilon);
   check('Exact ordered closure for '+name,()=>{assert.equal(complete,true);assert.deepEqual([...moving],[...expected]);});
  }
  check('Invisible neighbors do not join the transform background closure',()=>{const meshes=[box('selected',0),{...box('hidden',1),frameVisible:false},...Array.from({length:8},(_,i)=>box('far'+i,100+i*3))],moving=new Set([meshes[0]]);assert.equal(expand(meshes,moving,0),true);assert.deepEqual([...moving],[meshes[0]]);});
  check('Moving half the scene chooses ordinary ordered rendering immediately',()=>{const meshes=Array.from({length:10},(_,i)=>box('m'+i,i*3));assert.equal(expand(meshes,new Set(meshes.slice(0,5)),0),false);});
  check('An expanding contact closure chooses ordinary rendering before moving most owners',()=>{const meshes=Array.from({length:20},(_,i)=>box('m'+i,i));assert.equal(expand(meshes,new Set([meshes[0]]),0),false);});
  let pairs=0;const count=10000,meshes=Array.from({length:count},(_,i)=>{const m=box('m'+i,i*3);Object.defineProperty(m.boundsMin,'every',{value(fn){pairs++;return Array.prototype.every.call(this,fn);}});return m;}),at=performance.now(),complete=expand(meshes,new Set(meshes.slice(0,1000)),0);timings.push({name:'Ten thousand separated owners, one thousand moving',ms:performance.now()-at,pairs,budget:count*8});
  check('Actual AABB work stays within eight pairs per scene mesh',()=>{assert.equal(complete,false);assert.equal(pairs,count*8);});
  check('Budget exhaustion returns the existing ordinary render path before cache creation',()=>{const body=extractFunction(html,'transformBackground'),g1=findCode(body,'if(!expandTransformTouching(scene.meshes,moving,epsilon))return null;'),g2=findCode(body,'ensureTransformBackground(r);');assert.ok(g1&&g2&&g1.start<g2.start);});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Material wire specialization
const {materialWireSpecializationChecks} = (() => {
  // Execute the owning pipeline factories with inert GPU objects. The legacy
// control changes only cache keys; all specialization constants stay native.

function sourceOf(html,name,next){
 return extractBetween(html,'function '+name+'(','function '+next+'(');
}
function fixture(html,{legacy=false,filtered=false,mode='solid-wire',classified=true}={}){
 let source=extractBetween(html,'let renderMaterialCache=null,','function appearanceId(')+'\n'+sourceOf(html,'polygonWire','materialLibraryBindings')+'\n'+sourceOf(html,'materialTransparent','clearMaterialTransparency')+'\n'+sourceOf(html,'filteredSurfacePipeline','renderPluginSurfaceStyles');
 if(legacy){assert.equal(countCode(source,',materialWireOverlay].join'),2);source=replaceCode(source,',materialWireOverlay].join','].join',{all:true});}
 const parameters=new Map(),maps=new Map(),masks=new Set(['mask']),descriptors=[],pending=[],errors=[];
 const state={source:'native shader',module:{},layout:{},meshLayout:{},libraryLayout:{},pipelines:new Map(),pending:new Map(),alphaAssets:new Map()};
 let serial=0;const resource=descriptor=>({id:++serial,descriptor}),r={materialState:state,format:'bgra8unorm',surfaceTargets:[{format:'bgra8unorm'}],wireTargets:[{format:'bgra8unorm'},{format:'r32uint'},{format:'rgba32float'}],shaderSource:'native shader',pipeline:{getBindGroupLayout:()=>({})},device:{
  createBindGroupLayout:resource,createBindGroup:resource,createShaderModule:resource,createPipelineLayout:resource,
  createRenderPipelineAsync(descriptor){descriptors.push(descriptor);const job=Promise.resolve(resource(descriptor));pending.push(job);return job;}
 }};
 const env={renderer:r,shadingMode:mode,viewIndex:0,GPUShaderStage:{FRAGMENT:2},FrameHash:{K:{zero:'zero'}}};
 const api=Function('env','ensureMaterialState','frameViewKind','importedUV','appearanceValue','polygonSet','draw','editError',`with(env){${source};return {materialPipeline,filteredSurfacePipeline,materialTransparent};}`)(env,()=>state,i=>i!==0,m=>m.uv,(uid,field)=>(field==='parameters'?parameters:maps).get(uid),id=>masks.has(id)?{}:null,()=>{},e=>errors.push(e));
 const values=(opacity=0)=>{const a=new Array(16).fill(0);a[6]=opacity;a[12]=1;return a;};
 parameters.set('opaque',values());parameters.set('mixed',values(40));maps.set('opaque',[]);maps.set('mixed',[]);
 const mesh=(mixed=false)=>({posed:true,materialBindings:{grouped:true},materialTags:[{materialUID:'opaque'},...mixed?[{materialUID:'mixed',mask:'mask'}]:[]],splineWireEdges:classified?{}:null});
 const opaque=mesh(),mixed=mesh(true),filter={shader:'fn pluginSurfaceKeep(p:vec3f)->bool{return true;}',buffers:[]},material={state};
 const invoke=(m,transparent=false,style=null)=>filtered?api.filteredSurfacePipeline(r,m,filter,material,style,transparent)?.pipeline:api.materialPipeline(r,m,transparent);
 const settle=async()=>{await Promise.all(pending);for(let i=0;i<5;i++)await Promise.resolve();assert.deepEqual(errors,[]);};
 const ready=async(m,transparent=false,style=null)=>{invoke(m,transparent,style);await settle();return invoke(m,transparent,style);};
 return {api,r,state,env,opaque,mixed,parameters,maps,masks,descriptors,invoke,settle,ready,values};
}

async function materialWireSpecializationChecks(root=new URL('../',import.meta.url)){
 const html=await readFile(new URL('index.html',root),'utf8'),checks=[],negativeControls=[];
 const check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 for(const filtered of [false,true]){
  const family=filtered?'Filtered material':'Native material';
  await check(family+' legacy key demonstrably aliases distinct shader constants',async()=>{
   for(const firstMixed of [false,true]){
    const f=fixture(html,{filtered,legacy:true}),first=firstMixed?f.mixed:f.opaque,second=firstMixed?f.opaque:f.mixed;
    assert.equal(f.api.materialTransparent(f.opaque),false);assert.equal(f.api.materialTransparent(f.mixed),true);
    const a=await f.ready(first),b=await f.ready(second);assert.equal(a,b,'old cache returns the first specialization');assert.equal(f.descriptors.length,1);
    assert.notEqual(b.descriptor.fragment.constants.materialWireOverlay,!f.api.materialTransparent(second),'second mesh receives the wrong compile-time constant');
    negativeControls.push({filtered,firstMixed,compiled:f.descriptors.length,compiledOverlay:b.descriptor.fragment.constants.materialWireOverlay,requiredOverlay:!f.api.materialTransparent(second)});
   }
  });
  await check(family+' opaque and mixed transparent cages keep distinct pipelines in both line modes',async()=>{
   for(const mode of ['solid-wire','solid-isoparms'])for(const firstMixed of [false,true]){
    const f=fixture(html,{filtered,mode}),first=firstMixed?f.mixed:f.opaque,second=firstMixed?f.opaque:f.mixed;
    const a=await f.ready(first),b=await f.ready(second);assert.notEqual(a,b);assert.equal(f.descriptors.length,2);
    for(const m of [f.opaque,f.mixed]){const p=f.invoke(m);assert.equal(p.descriptor.fragment.constants.materialWireOverlay,!f.api.materialTransparent(m));assert.equal(p.descriptor.vertex.constants.materialWireOverlay,!f.api.materialTransparent(m));}
    for(let i=0;i<1000;i++){assert.equal(f.invoke(first),a);assert.equal(f.invoke(second),b);}assert.equal(f.descriptors.length,2);
   }
  });
  await check(family+' pending compilation does not collapse incompatible overlay choices',async()=>{
   const f=fixture(html,{filtered});assert.equal(f.invoke(f.opaque)??null,null);assert.equal(f.invoke(f.mixed)??null,null);
   assert.equal(f.descriptors.length,2);await f.settle();assert.notEqual(f.invoke(f.opaque),f.invoke(f.mixed));
  });
  await check(family+' material parameter and alpha-map transitions select the matching cached constant',async()=>{
   const f=fixture(html,{filtered}),a=await f.ready(f.opaque),b=await f.ready(f.mixed);
   f.parameters.get('mixed')[6]=0;assert.equal(f.invoke(f.mixed),a);f.parameters.get('mixed')[6]=75;assert.equal(f.invoke(f.mixed),b);
   f.parameters.get('mixed')[6]=0;f.maps.set('mixed',[null,'opacity']);assert.equal(f.invoke(f.mixed),b);
   f.maps.set('mixed',['color']);f.parameters.get('mixed')[12]=.5;assert.equal(f.invoke(f.mixed),b);f.state.alphaAssets.set('color',false);assert.equal(f.invoke(f.mixed),a);f.state.alphaAssets.set('color',true);assert.equal(f.invoke(f.mixed),b);
   f.maps.set('mixed',[]);assert.equal(f.invoke(f.mixed),a);assert.equal(f.descriptors.length,2,'transitions reuse compiled compatible pipelines');
  });
  await check(family+' plain surfaces, Solid and transparency passes do not multiply equivalent specializations',async()=>{
   for(const options of [{classified:false},{mode:'solid'}]){const f=fixture(html,{filtered,...options}),a=await f.ready(f.opaque),b=await f.ready(f.mixed);assert.equal(a,b);assert.equal(a.descriptor.fragment.constants.materialWireOverlay,false);assert.equal(f.descriptors.length,1);}
   const f=fixture(html,{filtered}),a=await f.ready(f.opaque,true),b=await f.ready(f.mixed,true);assert.equal(a,b);assert.equal(a.descriptor.fragment.constants.materialWireOverlay,false);assert.equal(a.descriptor.depthStencil.depthWriteEnabled,false);
  });
 }
 return {pass:true,native:false,sourceSHA256:createHash('sha256').update(html).digest('hex'),checks,negativeControls};
}
  return {materialWireSpecializationChecks};
})();
export {materialWireSpecializationChecks};

// Spline wire lifecycle
export async function splineWireLifecycleChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Execute the owning retirement/reclassification helpers with inert GPU records.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
const take=(a,b)=>extractBetween(html,a,b);
const writes=[],released=[],buffers=[],flags={},gpu={dummyTexture:{view:{}},device:{queue:{writeBuffer:(buffer,offset,value)=>{assert(buffer,'No write may target missing derived buffer');writes.push({buffer,offset,value});},submit:()=>{}},createComputePipelineAsync:async()=>({getBindGroupLayout:()=>({})}),createShaderModule:()=>({}),createCommandEncoder:()=>({clearBuffer:()=>{},finish:()=>({})}),createBindGroup:()=>({})}};
const make=(device,descriptor)=>{const buffer={...descriptor};buffers.push(buffer);return buffer;},e={scene:{meshes:[]},splineWireToken:0,SPLINE_WIRE_MARK:'',GPUBufferUsage:{STORAGE:1,COPY_DST:2,COPY_SRC:4,UNIFORM:8},releaseGPU:buffer=>released.push(buffer),retireOrderedReplicas:()=>{},meshRenderGroups:()=>e.groups++,groups:0,makeGPUBuffer:make,meshAllocator:(gpu,mesh)=>(label,size,usage)=>{const b=make(gpu.device,{label,size,usage});mesh.buffers.push(b);return b;},dispatchOn:()=>e.dispatches++,dispatches:0,FrameWasmCore:await loadActualBrowserFrameWasmCore()};
vm.createContext(e);vm.runInContext(extractFunction(html,'splineWireTable')+take('    function clearSplineWire(','    async function setSplineDisplay('),e);
const owned={size:256},shared={size:512},mesh={gpu,buffers:[owned],parts:[{splineWireEdges:owned,splineHighlightOffset:7},{splineWireEdges:null,splineHighlightOffset:19},{splineWireEdges:shared,splineHighlightOffset:21}],objectFrame:flags,splineHighlightActive:true,wireHighlightDisplay:{},wireHighlightTable:{},wireDisplay:5,wireDisplayVersion:3};
e.clearSplineWire(mesh);for(const p of mesh.parts){assert.equal(p.splineWireEdges,null);assert.equal(p.splineHighlightOffset,0);}assert.deepEqual(released,[owned]);assert.equal(mesh.wireHighlightDisplay,null);assert.equal(mesh.wireHighlightTable,null);assert.equal(mesh.wireDisplayVersion,null);assert.equal(mesh.splineHighlightActive,false);assert.equal(writes.length,1);assert.equal(writes[0].buffer,flags);assert.equal(writes[0].offset,124);assert.equal(writes[0].value[0],0);e.clearSplineWire(mesh);assert.equal(released.length,1);assert.equal(writes.length,1);checks.push({name:'Retirement clears missing-buffer offsets, source-table identities and active flags without retiring borrowed resources',pass:true});
const part={count:3,edgeCount:3,normals:{},renderIndices:{},lines:{},splineWireEdges:null,splineHighlightOffset:28},owner={hashId:'patch',gpu,triangleCount:1,edgeCounts:[3],parts:[part],buffers:[],wireDisplay:11,wireDisplayVersion:0,positions:{},objectFrame:{},frameWorld:null},display={wireToken:11,wireVersion:0,lineValues:new Float32Array(6)};e.scene.meshes=[owner];await e.markSplineSurface('patch',display);assert(part.splineWireEdges);assert(part.splineHighlightOffset>0);assert.equal(owner.wireHighlightDisplay,display);assert.equal(owner.wireHighlightTable,display.wireTable);assert.equal(e.dispatches,1);const count=buffers.length,writeCount=writes.length;await e.markSplineSurface('patch',display);assert.equal(e.dispatches,1);assert.equal(buffers.length,count);assert.equal(writes.length,writeCount);checks.push({name:'A restored token cannot bypass classification when its native GPU masks are missing, while complete masks reuse their exact resources',pass:true});
const report={pass:true,checks,indexSHA256:createHash('sha256').update(html).digest('hex')};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/spline-wire-lifecycle.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("splineWireLifecycle", _logs);
  })();
}

export const performanceCpuStages = [
  {id: "hashAddressCache", run: hashAddressCacheChecks},
  {id: "hashIdentifierCodec", run: hashIdentifierCodecChecks},
  {id: "splineCodecTextCache", run: splineCodecTextCacheChecks},
  {id: "zooReferences", run: zooReferenceChecks},
  {id: "zooMetadataWork", run: zooMetadataWorkChecks},
  {id: "nodeLookup", run: nodeLookupChecks},
  {id: "transformMetadataWork", run: transformMetadataWorkChecks},
  {id: "transformNotificationWork", run: transformNotificationWorkChecks},
  {id: "sceneBoundsReduction", run: sceneBoundsReductionChecks},
  {id: "materialBindingCache", run: materialBindingCacheChecks},
  {id: "meshRenderGroupCache", run: meshRenderGroupCacheChecks},
  {id: "renderMaterialFrameCache", run: renderMaterialFrameCacheChecks},
  {id: "materialThumbnailCache", run: materialThumbnailCacheChecks},
  {id: "instanceUvBindings", run: instanceUvBindingsChecks},
  {id: "splineDisplayLookup", run: splineDisplayLookupChecks},
  {id: "splineHighlightWork", run: splineHighlightWorkChecks},
  {id: "splineNavigationBounds", run: splineNavigationBoundsChecks},
  {id: "replicaSourceHierarchy", run: replicaSourceHierarchyChecks},
  {id: "replicaVisibilityWork", run: replicaVisibilityWorkChecks},
  {id: "selectedRoots", run: selectedRootsChecks},
  {id: "selectionHierarchyWork", run: selectionHierarchyChecks},
  {id: "aiSelectionWork", run: aiSelectionWorkChecks},
  {id: "bakedClonerSelection", run: bakedClonerSelectionChecks},
  {id: "affineSourceInvalidation", run: affineSourceInvalidationChecks},
  {id: "booleanSignatureWork", run: booleanSignatureWorkChecks},
  {id: "booleanMaterialSignature", run: booleanMaterialSignatureChecks},
  {id: "splineSampleCacheExact", run: splineSampleCacheExactChecks},
  {id: "splineWorkerSingleMessage", run: splineWorkerSingleMessageChecks},
  {id: "splineEvaluationSession", run: splineEvaluationSessionChecks},
  {id: "splineLiveAdmission", run: splineLiveAdmissionChecks},
  {id: "coldConstructionPipeline", run: coldConstructionPipelineChecks},
  {id: "coldConstructionGroups", run: coldConstructionGroupChecks},
  {id: "splineRecordBatch", run: splineRecordBatchChecks},
  {id: "replicaAuthoringIndex", run: replicaAuthoringIndexChecks},
  {id: "replicaFailedPath", run: replicaFailedPathChecks},
  {id: "replicaPublication", run: replicaPublicationChecks},
  {id: "scopedReplicaSync", run: scopedReplicaSyncChecks},
  {id: "materialReplicaBatches", run: materialReplicaBatchesChecks},
  {id: "replicaBatchOrder", run: replicaBatchOrderChecks},
  {id: "nativeLineBatchOrder", run: nativeLineBatchOrderChecks},
  {id: "renderBundleCache", run: renderBundleCacheChecks},
  {id: "transformBackgroundWork", run: transformBackgroundWorkChecks},
  {id: "materialWireSpecialization", run: materialWireSpecializationChecks},
  {id: "splineWireLifecycle", run: splineWireLifecycleChecks},
];

export const performanceCpuChecks = (options = {}) => runCPUSuite("performance-cpu", performanceCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("performance-cpu", performanceCpuStages, {cli: true, reportFile: "performance-cpu.json"}));
}
