#!/usr/bin/env node
// Run: node tests/pro-w4b-wasm-api-matrix.mjs
// The committed binary is compiled directly, without rebuilding or patching it.
// The shipped zero-dependency loader only marshals the real C ABI. No GPU/DOM.
import assert from 'node:assert/strict';
import vm from 'node:vm';
import {readFile, writeFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {gzipSync, gunzipSync} from 'node:zlib';
import {fileURLToPath} from 'node:url';
import path from 'node:path';
import {execFileSync} from 'node:child_process';
import {Worker, isMainThread, parentPort, workerData} from 'node:worker_threads';
import {loadFrameWasm} from '../native/wasm/frame_wasm_loader.mjs';
import {extractStatement, findCode} from './source-extract.mjs';

const ROOT = fileURLToPath(new URL('../', import.meta.url));
const WASM_PATH = path.join(ROOT, 'wasm/frame-core.wasm');
const sha256 = value => createHash('sha256').update(value).digest('hex');
const errorText = error => String(error?.message ?? error);

// Preserve typed-array bytes, signed zeros and all scalar bits. Pointer/handle
// addresses are deliberately absent from the loader's copied semantic results.
// No sorting of mesh vertices, GUID replacement or clock seeding is performed.
function resultBytes(value) {
  const chunks = [];
  const string = s => { const b=Buffer.from(s); const n=Buffer.alloc(4);n.writeUInt32LE(b.length);chunks.push(n,b); };
  const visit = x => {
    if (x === null) {string('null');return;}
    if (x === undefined) {string('undefined');return;}
    if (ArrayBuffer.isView(x)) {string(x.constructor.name);string(String(x.byteLength));chunks.push(Buffer.from(x.buffer,x.byteOffset,x.byteLength));return;}
    if (x instanceof ArrayBuffer) {string('ArrayBuffer');string(String(x.byteLength));chunks.push(Buffer.from(x));return;}
    if (typeof x === 'number') {string('number');const b=Buffer.alloc(8);b.writeDoubleLE(x);chunks.push(b);return;}
    if (typeof x === 'bigint' || typeof x === 'string' || typeof x === 'boolean') {string(typeof x);string(String(x));return;}
    if (Array.isArray(x)) {string('array');string(String(x.length));x.forEach(visit);return;}
    assert.equal(typeof x,'object','Only data results can be compared');
    const keys=Object.keys(x).sort();string('object');string(String(keys.length));
    for (const key of keys) {string(key);visit(x[key]);}
  };
  visit(value);return Buffer.concat(chunks);
}

function byteDifference(a,b) {
  const n=Math.min(a.length,b.length);let offset=0;
  while(offset<n && a[offset]===b[offset])offset++;
  return {equal:offset===n&&a.length===b.length,firstDifferentByte:offset===n&&a.length===b.length?null:offset,
    expectedLength:a.length,actualLength:b.length,
    expectedHex:a.subarray(Math.max(0,offset-8),offset+16).toString('hex'),
    actualHex:b.subarray(Math.max(0,offset-8),offset+16).toString('hex')};
}

function resultSummary(value) {
  if(ArrayBuffer.isView(value))return {type:value.constructor.name,bytes:value.byteLength};
  if(typeof value==='string')return {type:'string',utf8Bytes:Buffer.byteLength(value)};
  if(value?.meshes)return {entityCount:value.entityCount,meshCount:value.meshCount,boundsMin:value.boundsMin,boundsMax:value.boundsMax,
    meshes:value.meshes.map(m=>({vertices:m.vertexCount,triangles:m.triCount,volume:wasmMatrixVolume(m),boundsMin:m.boundsMin,boundsMax:m.boundsMax}))};
  if(value?.positions&&value?.indices)return {vertices:value.vertexCount,triangles:value.triCount,volume:wasmMatrixVolume(value),boundsMin:value.boundsMin,boundsMax:value.boundsMax};
  if(value?.aliasCount)return {mode:value.mode,cells:value.cellCount,aliases:value.aliasCount,triangles:value.triCount};
  if(value?.flags!==undefined&&value?.bytes)return {flags:value.flags,storedBytes:value.bytes.byteLength};
  return null;
}

// The public API has no mallinfo. Linear-memory pages alone can hide a leak
// inside the initial 16 MiB. This read-only observer also walks the current
// wasm32 dlmalloc chunk chain. It is an intentionally guarded, non-public-layout
// measurement: a changed allocator/layout FAILS measurement instead of passing
// a page-only leak check. It never writes metadata or modifies the WASM binary.
function createHeapObserver(api) {
  const ex=api.exports, stackTop=ex.emscripten_stack_get_current(),anchor=ex.frame_wasm_alloc(32);
  assert(anchor && anchor%8===0,'Aligned heap observation anchor');
  const start=anchor-8, mark=Uint8Array.from({length:32},(_,i)=>(i*37+11)&255);
  new Uint8Array(api.memory.buffer,anchor,mark.length).set(mark);
  const header = (p) => new DataView(api.memory.buffer).getUint32(p-4,true);
  assert.equal(header(anchor)&~7,40,'Supported wasm32 allocator chunk layout');
  assert.equal(header(anchor)&3,3,'Anchor is an allocated chunk after the arena boundary');
  assert.equal(start-stackTop,32,'Fresh arena starts at the supported offset above the initial stack top');
  let closed=false;
  function snapshot() {
    assert(!closed,'Heap observer remains active');
    assert.equal(ex.emscripten_stack_get_current(),stackTop,'WASM call restores its stack pointer');
    const d=new DataView(api.memory.buffer), length=api.memory.buffer.byteLength;
    assert.deepEqual(new Uint8Array(api.memory.buffer,anchor,32),mark,'Heap anchor canary survives computation');
    let at=start,liveBytes=0,liveChunks=0,freeBytes=0,freeChunks=0,previousFree=false,previousSize=0;
    for(let chunks=0;chunks<2_000_000;chunks++) {
      assert(at+8<=length,'Allocator walk stays inside linear memory');
      const word=d.getUint32(at+4,true),size=(word&0xfffffff8)>>>0;
      // dlmalloc TOP_FOOT_SIZE=40 followed by the zeroed arena tail. This is
      // separate from the top free chunk and is never counted as allocated.
      if(word===40 && previousFree && at+48<=length && d.getUint32(at+44,true)===0) {
        return {linearBytes:length,arenaSpanBytes:at+40-start,liveBytes,liveChunks,freeBytes,freeChunks,anchor};
      }
      assert(size>=16 && size%8===0 && at+size<=length,'Recognized contiguous dlmalloc chunk size');
      assert.equal(word&4,0,'No unsupported mmap/extended chunk flags');
      assert.equal(Boolean(word&1),!previousFree,'Consistent allocator PINUSE chain');
      if(previousFree)assert.equal(d.getUint32(at,true),previousSize,'Free-chunk footer matches its header');
      const inUse=Boolean(word&2);
      if(inUse){liveBytes+=size;liveChunks++;}else{freeBytes+=size;freeChunks++;}
      previousFree=!inUse;previousSize=size;at+=size;
    }
    throw Error('Allocator chunk-walk bound exceeded');
  }
  const baseline=snapshot(), probes=[];
  try {
    for(const n of [17,4096,65536]) {
      const p=ex.frame_wasm_alloc(n);assert(p>anchor,'All calibration allocations follow the first arena anchor');
      probes.push(p);
      assert.equal(header(p)&3,3,'Controlled allocation is marked live');
    }
    const expected=probes.reduce((n,p)=>n+((header(p)&0xfffffff8)>>>0),0),retained=snapshot();
    assert.equal(retained.liveBytes-baseline.liveBytes,expected,'Observer detects deliberately retained allocations exactly');
    assert.equal(retained.liveChunks-baseline.liveChunks,probes.length,'Observer detects every retained chunk');
  } finally {for(const p of probes.reverse())ex.frame_wasm_free(p);}
  const restored=snapshot();
  assert.equal(restored.liveBytes,baseline.liveBytes,'Free returns controlled live bytes to baseline');
  assert.equal(restored.liveChunks,baseline.liveChunks,'Free returns controlled live chunks to baseline');
  // Verify the measured arena suffix and its position above the initial stack.
  // This does not claim visibility into static/pre-initialize runtime storage.
  assert.equal(baseline.liveChunks,1,'Only the observation anchor is live in the measured fresh arena');
  return {snapshot,calibration:{pass:true,anchor,stackTop,baselineLiveBytes:baseline.liveBytes,probeSizes:[17,4096,65536],
    scope:'Contiguous wasm32 dlmalloc arena beginning at first post-initialize allocation; excludes pre-initialize/runtime static storage'},
    close(){if(!closed){ex.frame_wasm_free(anchor);closed=true;}}};
}

function summarizeMemory(samples,warmup) {
  const first=samples[0],warm=samples[warmup],last=samples.at(-1),steady=samples.slice(warmup);
  assert(warm && last,'Memory samples include warmup and final call');
  const high = key => Math.max(...steady.map(s=>s[key]));
  const growth=[];
  for(let i=warmup+1;i<samples.length;i++) {
    const a=samples[i-1],b=samples[i];
    if(b.liveBytes>a.liveBytes || b.linearBytes>a.linearBytes || b.arenaSpanBytes>a.arenaSpanBytes)
      growth.push({iteration:i,liveBytes:b.liveBytes-a.liveBytes,linearBytes:b.linearBytes-a.linearBytes,arenaSpanBytes:b.arenaSpanBytes-a.arenaSpanBytes});
  }
  return {pass:growth.length===0 && high('liveBytes')===warm.liveBytes && high('linearBytes')===warm.linearBytes && high('arenaSpanBytes')===warm.arenaSpanBytes,
    initial:first,warmup:warm,final:last,steadyMaxLiveBytes:high('liveBytes'),steadyMaxLinearBytes:high('linearBytes'),
    steadyMaxArenaSpanBytes:high('arenaSpanBytes'),afterWarmupGrowth:growth,
    checkpoints:samples.filter((s,i)=>[0,1,5,10,20,50,100,samples.length-1,warmup].includes(i)).map(s=>({...s})),samples};
}

async function repeatInstance(descriptor,module,options) {
  const api=await loadFrameWasm(module), observer=createHeapObserver(api), samples=[{iteration:0,...observer.snapshot()}];
  const errors=new Map(),outputHashes=[],times=[],differences=[];
  let firstBytes=null,lastBytes=null,firstPayload=null,lastPayload=null,firstResult=null,validationFailures=0,operationFailures=0,successfulCalls=0;
  try {
    for(let i=1;i<=options.iterations;i++) {
      const started=performance.now();
      let value,ok=false;
      try {value=await descriptor.run(api);ok=true;successfulCalls++;}
      catch(error) {operationFailures++;errors.set(`operation: ${errorText(error)}`,(errors.get(`operation: ${errorText(error)}`)||0)+1);}
      times.push(performance.now()-started);
      if(ok) {
        try {descriptor.validate?.(value);}
        catch(error) {validationFailures++;errors.set(`validation: ${errorText(error)}`,(errors.get(`validation: ${errorText(error)}`)||0)+1);}
        const bytes=resultBytes(value);outputHashes.push(sha256(bytes));
        if(i===1){firstBytes=bytes;firstResult=resultSummary(value);
          if(ArrayBuffer.isView(value))firstPayload=Buffer.from(new Uint8Array(value.buffer,value.byteOffset,value.byteLength));}
        if(i===options.iterations){lastBytes=bytes;
          if(ArrayBuffer.isView(value))lastPayload=Buffer.from(new Uint8Array(value.buffer,value.byteOffset,value.byteLength));}
        if(firstBytes && !firstBytes.equals(bytes)) {
          if(differences.length<3)differences.push({iteration:i,...byteDifference(firstBytes,bytes)});
        }
      } else outputHashes.push(null);
      try{samples.push({iteration:i,...observer.snapshot()});}
      catch(error){throw Error(`Heap observation failed after ${descriptor.name}, call ${i}: ${errorText(error)}; operation/validation errors: ${JSON.stringify([...errors])}`);}
    }
    const memory=summarizeMemory(samples,options.warmup),firstVsLast=firstBytes&&lastBytes?byteDifference(firstBytes,lastBytes):null;
    const uniqueHashes=new Set(outputHashes.filter(Boolean));
    return {pass:operationFailures===0&&validationFailures===0&&memory.pass&&!!firstVsLast?.equal&&uniqueHashes.size===1,
      calls:options.iterations,successfulCalls,operationFailures,validationFailures,errors:[...errors].map(([message,count])=>({message,count})),
      memory,calibration:observer.calibration,firstVsLast,allCallsEqual:uniqueHashes.size===1&&successfulCalls===options.iterations,
      distinctResults:uniqueHashes.size,firstDifferences:differences,outputHashes,
      outputBytes:firstBytes?.length??0,firstResult,payloadFirstVsLast:firstPayload&&lastPayload?byteDifference(firstPayload,lastPayload):null,
      elapsedMs:times.reduce((a,b)=>a+b,0),minMs:Math.min(...times),maxMs:Math.max(...times),
      firstBytes,lastBytes};
  } finally {observer.close();}
}

async function runRepeated(descriptor,module,options) {
  const a=await repeatInstance(descriptor,module,options),b=await repeatInstance(descriptor,module,options);
  const first=a.firstBytes&&b.firstBytes?byteDifference(a.firstBytes,b.firstBytes):null;
  const last=a.lastBytes&&b.lastBytes?byteDifference(a.lastBytes,b.lastBytes):null;
  const allAligned=a.outputHashes.every((h,i)=>h!==null&&h===b.outputHashes[i]);
  delete a.firstBytes;delete a.lastBytes;delete b.firstBytes;delete b.lastBytes;
  return {name:descriptor.name,category:descriptor.category,kind:'repeat',pass:a.pass&&b.pass&&!!first?.equal&&!!last?.equal&&allAligned,
    instances:[a,b],betweenInstances:{pass:!!first?.equal&&!!last?.equal&&allAligned,first,last,allAligned},notes:descriptor.notes??descriptor.note??null};
}

async function runEdge(descriptor,module) {
  const instances=[];
  for(let instance=0;instance<2;instance++) {
    const api=await loadFrameWasm(module),observer=createHeapObserver(api),errors=[];
    try {
      const recoveryBaseline=descriptor.recovery?await descriptor.recovery(api):null;
      const validateRecovery=descriptor.validateRecovery ?? descriptor.validate;
      if(recoveryBaseline!==null)validateRecovery?.(recoveryBaseline);
      const before=observer.snapshot();let value,error=null,recovery=null,warmed=null;
      // One edge/recovery warmup permits diagnostic strings to retain capacity;
      // the identical second cycle must not allocate retained bytes or more arena.
      for(let cycle=0;cycle<2;cycle++) {
        value=undefined;error=null;
        try{value=await descriptor.run(api);}catch(e){error=e;}
        if(descriptor.expectReject) {
          if(!error)errors.push('Expected an explicit rejection, but the operation succeeded');
          else if(error instanceof WebAssembly.RuntimeError)errors.push(`WASM trap is not a valid rejection: ${errorText(error)}`);
          else if(!descriptor.errorPattern?.test(errorText(error)))errors.push(`Wrong rejection: ${errorText(error)}`);
        } else if(error)errors.push(`Unexpected operation error: ${errorText(error)}`);
        else try{descriptor.validate?.(value);}catch(e){errors.push(`Validation: ${errorText(e)}`);}
        try {
          const normal=descriptor.recovery?await descriptor.recovery(api):null;
          if(normal!==null){validateRecovery?.(normal);recovery=byteDifference(resultBytes(recoveryBaseline),resultBytes(normal));
            if(!recovery.equal)errors.push('Ordinary cube recovery differs from the pre-edge baseline');}
        }catch(e){errors.push(`Recovery: ${errorText(e)}`);}
        if(cycle===0)warmed=observer.snapshot();
      }
      const after=observer.snapshot();
      const memoryPass=['liveBytes','linearBytes','arenaSpanBytes'].every(key=>after[key]<=warmed[key]);
      if(!memoryPass)errors.push('A second identical edge/recovery cycle grows retained memory');
      instances.push({pass:errors.length===0,errors,rejection:error?errorText(error):null,recovery,
        resultHash:!error?sha256(resultBytes(value)):null,before,warmed,after,memoryPass,edgeCalls:2,recoveryCalls:3,calibration:observer.calibration});
    } finally {observer.close();}
  }
  const bothResultsEqual=descriptor.expectReject?instances[0].rejection===instances[1].rejection:instances[0].resultHash===instances[1].resultHash;
  return {name:descriptor.name,category:descriptor.category,kind:'edge',pass:instances.every(x=>x.pass)&&bothResultsEqual,
    expectedRejection:!!descriptor.expectReject,openSurfaceSemanticClaim:descriptor.solidOnly?'Robustness only; open surface is not certified as a closed solid':null,
    betweenInstancesEqual:bothResultsEqual,instances};
}

async function caseDescriptors(module,kind) {
  if(kind==='repeat-geometry')return buildGeometryCases();
  if(kind==='edge-geometry')return buildGeometryEdgeCases();
  if(kind==='edge-io')return buildIoEdgeCases();
  return buildIoCases(await loadFrameWasm(module));
}

async function workerCase(task,module) {
  const descriptor=(await caseDescriptors(module,task.group)).find(x=>x.name===task.name);
  assert(descriptor,`Unknown case: ${task.name}`);
  return task.group.startsWith('repeat-')?runRepeated(descriptor,module,task.options):runEdge(descriptor,module);
}

async function isolatedCase(task,module,timeoutMs) {
  const worker=new Worker(new URL(import.meta.url),{workerData:{matrixTask:task,wasmModule:module}});
  let timer;
  const result=await new Promise(resolve=>{
    let settled=false;
    const done=r=>{if(settled)return;settled=true;clearTimeout(timer);resolve(r);};
    timer=setTimeout(()=>done({name:task.name,kind:task.group.startsWith('repeat-')?'repeat':'edge',pass:false,fatal:`Case exceeded ${timeoutMs} ms; worker terminated`}),timeoutMs);
    worker.on('message',done);
    worker.on('error',e=>done({name:task.name,pass:false,fatal:errorText(e),stack:e.stack}));
    worker.on('exit',code=>{if(!settled)done({name:task.name,pass:false,fatal:`Worker exited before returning a result (code ${code})`});});
  });
  await worker.terminate();return result;
}

function parseOptions(args) {
  const options={iterations:100,warmup:10,timeoutMs:60000,filter:'',json:null};
  for(const arg of args) {
    if(arg==='--help'){options.help=true;continue;}
    const m=/^--(iterations|warmup|timeout-ms|case|json)=(.+)$/.exec(arg);
    if(!m)throw Error(`Unknown option ${arg}`);
    const key={'timeout-ms':'timeoutMs',case:'filter'}[m[1]]??m[1];
    options[key]=['filter','json'].includes(key)?m[2]:Number(m[2]);
  }
  assert(Number.isInteger(options.iterations)&&options.iterations>=2,'iterations must be an integer >= 2');
  assert(Number.isInteger(options.warmup)&&options.warmup>=1&&options.warmup<options.iterations,'warmup must be in [1, iterations)');
  assert(Number.isInteger(options.timeoutMs)&&options.timeoutMs>=1000,'timeout-ms must be >= 1000');
  return options;
}

async function main() {
  const options=parseOptions(process.argv.slice(2));
  if(options.help){console.log('node tests/pro-w4b-wasm-api-matrix.mjs [--case=substring] [--iterations=100] [--warmup=10] [--timeout-ms=60000] [--json=/absolute/output.json]\nDefault execution writes no files. JSON report is printed to stdout; progress goes to stderr. Any mismatch, missing case, trap or unsupported heap layout returns exit 1.');return;}
  const started=performance.now(),bytes=await readFile(WASM_PATH),module=await WebAssembly.compile(bytes),checks=[];
  const check=(name,pass,details={})=>checks.push({name,pass:!!pass,details});
  const contract=await auditContract({root:ROOT,module,bytes,check});
  const browserWrappers=await auditBrowserWrappers({html:await readFile(path.join(ROOT,'index.html'),'utf8'),bytes,module,api:await loadFrameWasm(module),check});
  const sourceFiles=['AGENTS.md','native/AGENTS.md','index.html','native/wasm/wasm_geometry_api.cpp','native/wasm/wasm_core_io_api.cpp','native/wasm/frame_wasm_abi.hpp','native/wasm/frame_wasm_loader.mjs','native/wasm/CMakeLists.txt','native/src/scene/scene_store.cpp','native/src/io/extra_io.cpp','wasm/frame-core.wasm','tests/pro-w4b-wasm-api-matrix.mjs'];
  const sourceSHA256=Object.fromEntries(await Promise.all(sourceFiles.map(async p=>[p,sha256(await readFile(path.join(ROOT,p)))])));
  let baseCommit='unavailable';try{baseCommit=execFileSync('git',['rev-parse','HEAD'],{cwd:ROOT,encoding:'utf8'}).trim();}catch{}
  const rows=[];
  for(const group of ['repeat-geometry','repeat-io','edge-geometry','edge-io']) {
    const descriptors=await caseDescriptors(module,group);
    assert.equal(new Set(descriptors.map(x=>x.name)).size,descriptors.length,`Unique ${group} case names`);
    for(const descriptor of descriptors) {
      if(options.filter&&!descriptor.name.toLowerCase().includes(options.filter.toLowerCase()))continue;
      process.stderr.write(`[RUN] ${group}: ${descriptor.name}\n`);
      const row=await isolatedCase({name:descriptor.name,group,options},module,options.timeoutMs);rows.push(row);
      const detail=row.instances?.[0]?.memory?` live ${row.instances[0].memory.warmup.liveBytes} -> ${row.instances[0].memory.final.liveBytes} B; pages ${row.instances[0].memory.warmup.linearBytes/65536} -> ${row.instances[0].memory.final.linearBytes/65536}`:'';
      process.stderr.write(`[${row.pass?'PASS':'FAIL'}] ${descriptor.name}${detail}${row.fatal?`: ${row.fatal}`:''}\n`);
    }
  }
  assert(rows.length>0,'The selected case filter must match at least one test');
  const report={schema:'frame.pro-w4b-wasm-api-matrix.v1',timestampUtc:new Date().toISOString(),baseCommit,
    node:process.version,platform:process.platform,arch:process.arch,sourceSHA256,options,
    pass:checks.every(x=>x.pass)&&rows.every(x=>x.pass),elapsedMs:performance.now()-started,
    scope:'Exact committed standalone WebAssembly binary on Node; C++/binary signatures, HTML call sites, CPU geometry, actual file codecs and observed allocator. No DX12/WebGPU rendering or rebuilt-source parity claim.',
    memoryMethod:'Linear pages plus calibrated read-only wasm32 dlmalloc chunk-chain observer; the current allocator layout is checked, not assumed. Per-instance samples are taken after wrappers release results/inputs. Warmup is included in the 100 calls. Observation anchor: 32 user bytes / 40 allocator bytes.',
    determinismMethod:'Exact typed-array and binary-format bytes with scalar IEEE754 bits; calls 1 and 100 plus every intermediate result and aligned calls from two separate instances. No GUID/clock/pointer normalization; output ownership addresses are not semantic payload.',
    checks,contract,browserWrappers,rows,summary:{contract:{passed:checks.filter(x=>x.pass).length,total:checks.length},
      repeat:{passed:rows.filter(x=>x.kind==='repeat'&&x.pass).length,total:rows.filter(x=>x.kind==='repeat').length},
      edges:{passed:rows.filter(x=>x.kind==='edge'&&x.pass).length,total:rows.filter(x=>x.kind==='edge').length},
      failures:rows.filter(x=>!x.pass).map(x=>x.name)}};
  const json=JSON.stringify(report,null,2);
  if(options.json)await writeFile(path.resolve(options.json),json+'\n');
  console.log(json);process.exitCode=report.pass?0:1;
}

// Static contract inspection: parse the actual binary, not a copied export table.
// JS has no C ABI types; its checks below cover symbol resolution and argument
// count. Argument expressions and C++ parameter names remain in the report.
class AbiReader {
  constructor(bytes) { this.bytes = bytes; this.at = 0; }
  u8() { if (this.at >= this.bytes.length) throw Error('Truncated WASM section'); return this.bytes[this.at++]; }
  u32() {
    let out = 0, shift = 0;
    for (let k = 0; k < 5; k++, shift += 7) {
      const b = this.u8();
      if (k === 4 && (b & 0xf0)) throw Error('Invalid WASM u32 LEB128');
      out |= (b & 127) << shift;
      if (!(b & 128)) return out >>> 0;
    }
    throw Error('Invalid WASM LEB128');
  }
  take(n) { if (this.at + n > this.bytes.length) throw Error('Truncated WASM data'); const out = this.bytes.subarray(this.at, this.at + n); this.at += n; return out; }
  name() { return new TextDecoder().decode(this.take(this.u32())); }
}

function parseWasmAbi(bytes) {
  const r = new AbiReader(bytes);
  if (Buffer.from(r.take(8)).toString('hex') !== '0061736d01000000') throw Error('Invalid WASM version/header');
  const types = [], functionTypes = [], exports = [], imports = [];
  const valueTypes = {127:'i32',126:'i64',125:'f32',124:'f64',123:'v128',112:'funcref',111:'externref'};
  const vt = s => { const b = s.u8(); if (!valueTypes[b]) throw Error(`Unclassified WASM value type ${b}`); return valueTypes[b]; };
  const vector = (s, read) => Array.from({length: s.u32()}, () => read(s));
  const limits = s => { const f = s.u32(); if (f & ~3) throw Error(`Unsupported WASM limits ${f}`); s.u32(); if (f & 1) s.u32(); };
  while (r.at < bytes.length) {
    const id = r.u8(), s = new AbiReader(r.take(r.u32()));
    if (id === 1) {
      for (let n = s.u32(); n; n--) {
        if (s.u8() !== 0x60) throw Error('Unsupported non-function WASM type');
        types.push({params:vector(s, vt), results:vector(s, vt)});
      }
    } else if (id === 2) {
      for (let n = s.u32(); n; n--) {
        const module = s.name(), name = s.name(), kind = s.u8();
        let typeIndex;
        if (kind === 0) { typeIndex = s.u32(); functionTypes.push(typeIndex); }
        else if (kind === 1) { vt(s); limits(s); }
        else if (kind === 2) limits(s);
        else if (kind === 3) { vt(s); s.u8(); }
        else if (kind === 4) { s.u8(); s.u32(); }
        else throw Error(`Unclassified WASM import kind ${kind}`);
        imports.push({module, name, kind, typeIndex});
      }
    } else if (id === 3) functionTypes.push(...vector(s, s => s.u32()));
    else if (id === 7) {
      for (let n = s.u32(); n; n--) exports.push({name:s.name(), kind:s.u8(), index:s.u32()});
    } else s.at = s.bytes.length;
    if (s.at !== s.bytes.length) throw Error(`Trailing bytes in WASM section ${id}`);
  }
  for (const e of exports) if (e.kind === 0) {
    e.signature = types[functionTypes[e.index]];
    if (!e.signature) throw Error(`Missing WASM function type for ${e.name}`);
  }
  for (const i of imports) if (i.kind === 0) i.signature = types[i.typeIndex];
  return {exports, imports, types};
}

// Split arguments with balanced delimiters, strings and comments. Every call in
// the current core wrappers uses this subset; an unknown reference fails closed.
function abiArguments(source, open) {
  const args = []; let start = open + 1, depth = 1, quote = '', comment = '';
  for (let i = open + 1; i < source.length; i++) {
    const c = source[i], next = source[i + 1];
    if (comment === '//') { if (c === '\n') comment = ''; continue; }
    if (comment === '/*') { if (c === '*' && next === '/') { comment = ''; i++; } continue; }
    if (quote) { if (c === '\\') i++; else if (c === quote) quote = ''; continue; }
    if (c === '/' && (next === '/' || next === '*')) { comment = c + next; i++; continue; }
    if (c === '"' || c === "'" || c === '`') { quote = c; continue; }
    if ('([{'.includes(c)) depth++;
    if (')]}'.includes(c)) depth--;
    if (depth === 0) { const tail = source.slice(start, i).trim(); if (tail) args.push(tail); return {args, end:i + 1}; }
    if (depth === 1 && c === ',') { args.push(source.slice(start, i).trim()); start = i + 1; }
  }
  throw Error(`Unclosed call at offset ${open}`);
}

function abiCppType(raw, parameter = false) {
  let t = raw.trim().replace(/\bconst\b|\bvolatile\b/g, '').trim();
  if (parameter) t = t.replace(/\s*\b[A-Za-z_]\w*\s*$/, '').trim();
  if (/[*&]/.test(t)) return 'i32';
  const result = {void:null, uint32_t:'i32', int32_t:'i32', uint8_t:'i32', int:'i32', unsigned:'i32', float:'f32', double:'f64', uint64_t:'i64', int64_t:'i64', size_t:'i32'}[t];
  if (result === undefined) throw Error(`Unclassified C++ ABI type: ${raw}`);
  return result;
}

async function auditContract({root, module, bytes, check}) {
  const {readFile, readdir} = await import('node:fs/promises');
  const path = await import('node:path');
  const cppFiles = (await readdir(path.join(root, 'native/wasm'))).filter(p => p.endsWith('.cpp')).sort();
  const [html, cmake, ...cppSources] = await Promise.all([
    readFile(path.join(root, 'index.html'), 'utf8'),
    readFile(path.join(root, 'native/wasm/CMakeLists.txt'), 'utf8'),
    ...cppFiles.map(p => readFile(path.join(root, 'native/wasm', p), 'utf8')),
  ]);
  const lineStarts = [0]; for (let i = 0; i < html.length; i++) if (html[i] === '\n') lineStarts.push(i + 1);
  const lineAt = offset => { let lo = 0, hi = lineStarts.length; while (lo + 1 < hi) { const mid = (lo + hi) >>> 1; if (lineStarts[mid] <= offset) lo = mid; else hi = mid; } return lo + 1; };
  const abi = parseWasmAbi(bytes), functions = abi.exports.filter(e => e.kind === 0), byName = new Map(functions.map(e => [e.name,e]));
  const cpp = new Map(), declarations = [];
  for (let i = 0; i < cppFiles.length; i++) {
    const source = cppSources[i].replace(/\/\*[\s\S]*?\*\/|\/\/[^\n]*/g, match => match.replace(/[^\n]/g, ' '));
    for (const match of source.matchAll(/\bFRAME_WASM_EXPORT\s+([^;{}()]+?)\s+(frame_wasm_\w+)\s*\(([^()]*)\)\s*\{/g)) {
      const [, returnType, name, rawArgs] = match, args = rawArgs.trim() ? rawArgs.split(',').map(p => p.trim()) : [];
      const result = abiCppType(returnType), signature = {params:args.map(p => abiCppType(p,true)), results:result ? [result] : []};
      const row = {name, signature, args, returnType:returnType.trim(), file:`native/wasm/${cppFiles[i]}`, line:source.slice(0,match.index).split('\n').length};
      declarations.push(row); cpp.set(name,row);
    }
  }
  const signatureEqual = (a,b) => JSON.stringify(a) === JSON.stringify(b);
  const namesEqual = (a,b) => JSON.stringify([...a].sort()) === JSON.stringify([...b].sort());
  const kindNames = ['function','table','memory','global','tag'];
  check('ABI parser agrees with WebAssembly.Module.exports', namesEqual(abi.exports.map(e => `${e.name}:${kindNames[e.kind]}`),WebAssembly.Module.exports(module).map(e => `${e.name}:${e.kind}`)), {exports:abi.exports.length});
  check('C++ export declarations are unique and nonempty', cpp.size === declarations.length && cpp.size > 0, {declarations:declarations.length,unique:cpp.size});
  const runtime = {
    _initialize:{params:[],results:[]}, setThrew:{params:['i32','i32'],results:[]},
    _emscripten_stack_restore:{params:['i32'],results:[]}, emscripten_stack_get_current:{params:[],results:['i32']},
  };
  const exportRows = [];
  for (const e of functions) {
    const declaration = cpp.get(e.name), expected = declaration?.signature ?? runtime[e.name];
    const pass = !!expected && signatureEqual(e.signature,expected);
    check(`ABI export ${e.name}`,pass,{actual:e.signature,expected:expected??null,source:declaration?.file??'Emscripten standalone runtime'});
    exportRows.push({...e, source:declaration?.file??'Emscripten runtime',cppLine:declaration?.line??null,cppArgs:declaration?.args??null,pass});
  }
  const actualApi = functions.filter(e => e.name.startsWith('frame_wasm_')).map(e => e.name);
  check('Every native/wasm/*.cpp public entry point is exported',namesEqual(actualApi,cpp.keys()),{missing:[...cpp.keys()].filter(n => !byName.has(n)),undocumented:actualApi.filter(n => !cpp.has(n))});
  const list = cmake.match(/set\(CORE_IO_EXPORTS\s+"([^"\n]+)"\s*\)/)?.[1];
  const cmakeApi = list ? [...list.matchAll(/'_([^']+)'/g)].map(m => m[1]) : [];
  check('CMake CORE_IO_EXPORTS matches the shipped binary',namesEqual(actualApi,cmakeApi),{declared:cmakeApi.length,exported:actualApi.length});

  const coreCalls = [], references = [...html.matchAll(/\bframe_wasm_\w+\b/g)];
  for (const reference of references) {
    let open = reference.index + reference[0].length; while (/\s/.test(html[open]??'')) open++;
    if (html[open] !== '(') { check(`Unclassified core WASM reference at index.html:${lineAt(reference.index)}`,false,{name:reference[0]}); continue; }
    const {args} = abiArguments(html,open), name = reference[0], e = byName.get(name);
    const row = {name,line:lineAt(reference.index),args,expected:cpp.get(name)?.args??null,signature:e?.signature??null};
    const pass = !!e && args.length === e.signature.params.length && !args.some(arg => arg.startsWith('...'));
    check(`Core wrapper index.html:${row.line} ${name}`,pass,{arguments:args.length,expected:e?.signature.params.length??null});
    coreCalls.push({...row,pass});
  }
  check('All frame_wasm references are classified calls',coreCalls.length === references.length && coreCalls.length > 0,{references:references.length,calls:coreCalls.length});
  const browserNames = new Set(coreCalls.map(c => c.name));
  const noBrowserWrapper = actualApi.filter(name => !browserNames.has(name));

  const section = (startMarker,endMarker,label) => {
    const sHit = findCode(html, startMarker), eHit = sHit ? findCode(html, endMarker, sHit.end) : null;
    if (!sHit || !eHit) throw Error(`Cannot locate ${label} boundaries`);
    return {start:sHit.start,end:eHit.start,label,source:html.slice(sHit.start,eHit.start)};
  };
  const regions = [
    section('function FrameAffineSIMD(){','function frameBooleanProgress','embedded affine/STL SIMD'),
    section('<script id="frame-unite-worker"','</script>','embedded frame-unite-wasm worker'),
    section('const FrameWasmCore=(()=>{','// A directional solid field','wasm/frame-core.wasm main wrapper'),
    section('const FrameUnite=(()=>{','function pipelines(device)','embedded frame-unite-wasm compiler'),
    section('function convertBinarySTL(buffer,scalar=false)','const computeCommon =','embedded affine/STL SIMD import worker'),
    section('const hashWorkerSource=`','function wErr()','wasm/frame-core.wasm HASH worker'),
  ];
  const instantiationSites = [];
  for (const m of html.matchAll(/\bWebAssembly\s*\.\s*(\w+)\s*\(/g)) {
    const region = regions.find(r => m.index >= r.start && m.index < r.end);
    check(`WASM lifecycle site index.html:${lineAt(m.index)} ${m[1]}`,!!region,{owner:region?.label??null});
    instantiationSites.push({line:lineAt(m.index),method:m[1],owner:region?.label??null});
  }
  // Embedded modules are independent binaries. Validate their symbol names
  // separately so their API is never mistaken for missing frame-core exports.
  const embedded = [];
  const affineEncoded = regions[0].source.match(/atob\('([A-Za-z0-9+/=]+)'\)/)?.[1];
  const stlEncoded = regions[4].source.match(/atob\('([A-Za-z0-9+/=]+)'\)/)?.[1];
  check('Affine and STL workers embed the same SIMD binary',!!affineEncoded && affineEncoded === stlEncoded,{same:affineEncoded===stlEncoded});
  const uniteEncoded = html.match(/<script id="frame-unite-wasm"[^>]*>([A-Za-z0-9+/=\s]+)<\/script>/)?.[1];
  for (const [label,encoded] of [['affine/STL SIMD',affineEncoded],['frame-unite-wasm',uniteEncoded]]) {
    if (!encoded) { check(`Embedded module ${label} exists`,false,{}); continue; }
    const binary = Buffer.from(encoded,'base64'), parsed = parseWasmAbi(binary);
    check(`Embedded module ${label} validates`,WebAssembly.validate(binary),{bytes:binary.length,exports:parsed.exports.length});
    embedded.push({label,bytes:binary.length,exports:parsed.exports.map(e=>({name:e.name,kind:kindNames[e.kind],signature:e.signature??null}))});
  }
  const runtimeCallSites = [];
  for (const region of [regions[2],regions[5]]) {
    for (const m of region.source.matchAll(/\binst\.exports\.(_\w+)\s*\(/g)) {
      const {args} = abiArguments(region.source,m.index + m[0].length - 1), e = byName.get(m[1]);
      const line = lineAt(region.start + m.index), pass = !!e && args.length === e.signature.params.length;
      check(`Core runtime wrapper index.html:${line} ${m[1]}`,pass,{arguments:args.length,expected:e?.signature.params.length??null});
      runtimeCallSites.push({name:m[1],line,args,pass});
    }
  }
  const companionCallSites = [];
  for (const [region,receiver,label] of [[regions[0],'wasm','affine/STL SIMD'],[regions[1],'api','frame-unite-wasm'],[regions[4],'instance\\.exports','affine/STL SIMD']]) {
    const definitions = new Map((embedded.find(e=>e.label===label)?.exports??[]).filter(e=>e.kind==='function').map(e=>[e.name,e]));
    const pattern = new RegExp(`\\b${receiver}\\.([A-Za-z_]\\w*)(?:\\?\\.)?\\s*\\(`,'g');
    for (const m of region.source.matchAll(pattern)) {
      const {args} = abiArguments(region.source,m.index + m[0].length - 1), e = definitions.get(m[1]);
      // Unite's grid/origin/tile dimensions are three-component protocol arrays.
      // This is a declared dimensional arity, not a proof of runtime JS values.
      let arity = 0; const spreads = [];
      for (const arg of args) {
        if (!arg.startsWith('...')) { arity++; continue; }
        const expression = arg.slice(3).replace(/\s/g,'');
        const width = /^(grid|dims|origin|knots|pos|size|\(origin\|\|\[0,0,0\]\))$/.test(expression) ? 3 : null;
        spreads.push({expression,contractualWidth:width}); arity = width === null ? NaN : arity + width;
      }
      const line = lineAt(region.start + m.index), pass = !!e && arity === e.signature.params.length;
      check(`Companion wrapper index.html:${line} ${label}.${m[1]}`,pass,{arguments:arity,expected:e?.signature.params.length??null,spreads});
      companionCallSites.push({module:label,name:m[1],line,args,expandedArity:Number.isFinite(arity)?arity:null,spreads,signature:e?.signature??null,pass});
    }
  }
  return {
    exportedFunctions:functions.length,publicApiFunctions:actualApi.length,runtimeFunctions:functions.length-actualApi.length,
    cppFiles:cppFiles.map(p=>`native/wasm/${p}`),exports:exportRows,imports:abi.imports,
    browserCallSites:coreCalls,browserReferencedFunctions:browserNames.size,noBrowserWrapper,
    instantiationSites,embedded,runtimeCallSites,companionCallSites,
    scope:'All shipped frame-core function signatures against C++ and CMake; every frame_wasm call site name/arity and standalone runtime initialization. Companion modules are checked against their own binary; Unite spread arguments use declared three-component dimensional arity. JS expressions are not statically typed. No GPU/browser execution.',
  };
}



// Small, self-contained fixtures. The winding and expected volumes are independent
// of the implementation; no generated model or renderer is used as an oracle.
function wasmMatrixBox(scale = 1, x = 0, y = 0, z = 0) {
  return {
    positions: Float32Array.from([x,y,z, x+scale,y,z, x+scale,y+scale,z, x,y+scale,z,
      x,y,z+scale, x+scale,y,z+scale, x+scale,y+scale,z+scale, x,y+scale,z+scale]),
    indices: Uint32Array.from([0,2,1,0,3,2, 4,5,6,4,6,7, 0,1,5,0,5,4,
      3,6,2,3,7,6, 0,4,7,0,7,3, 1,2,6,1,6,5]),
  };
}

function wasmMatrixVolume(mesh) {
  const p = mesh.positions;
  let v = 0;
  for (let t = 0; t < mesh.indices.length; t += 3) {
    const [a,b,c] = Array.from(mesh.indices.subarray(t,t+3), i => i*3);
    v += p[a]*(p[b+1]*p[c+2]-p[b+2]*p[c+1])
       + p[a+1]*(p[b+2]*p[c]-p[b]*p[c+2])
       + p[a+2]*(p[b]*p[c+1]-p[b+1]*p[c]);
  }
  return v / 6;
}

function validateWasmMatrixMesh(m, {allowEmpty = false, volume, relativeTolerance = 3e-5} = {}) {
  assert.equal(m.positions.length, m.vertexCount*3, 'position count');
  assert.equal(m.normals.length, m.vertexCount*3, 'normal count');
  assert.equal(m.indices.length, m.triCount*3, 'index count');
  if (!allowEmpty) assert(m.triCount > 0, 'Expected nonempty geometry');
  for (const [label, values] of [['position',m.positions], ['normal',m.normals], ['uv',m.uvs || []]]) {
    assert(values.every(Number.isFinite), `All ${label} values must be finite`);
  }
  assert(m.indices.every(i => i < m.vertexCount), 'Every index must address a vertex');
  for (const [values, count, label] of [[m.uvs,m.vertexCount*2,'UV'],[m.triEdgeFlags,m.triCount,'edge flags'],
    [m.triCellIds,m.triCount,'cell IDs'],[m.triMatIds,m.triCount,'material IDs']]) {
    if (values) assert.equal(values.length, count, `${label} count`);
  }
  assert(Number.isFinite(m.signedVolume), 'Finite reported volume');
  if (m.vertexCount) {
    assert(m.boundsMin.every(Number.isFinite) && m.boundsMax.every(Number.isFinite), 'Finite nonempty bounds');
    for (let axis = 0; axis < 3; axis++) {
      let lo = Infinity, hi = -Infinity;
      for (let i = axis; i < m.positions.length; i += 3) {lo = Math.min(lo,m.positions[i]);hi = Math.max(hi,m.positions[i]);}
      assert(m.boundsMin[axis]===lo,'Minimum bounds equal actual positions (signed zero is geometrically equal)');
      assert(m.boundsMax[axis]===hi,'Maximum bounds equal actual positions (signed zero is geometrically equal)');
    }
  }
  if (volume !== undefined) {
    const actual = wasmMatrixVolume(m), tolerance = Math.max(Math.abs(volume)*relativeTolerance,1e-14);
    assert(Math.abs(actual-volume) <= tolerance, `Oriented volume ${actual}, expected ${volume} ± ${tolerance}`);
  }
}

function subdivideFixture(mesh, levels = 2) {
  let p = Array.from(mesh.positions), idx = Array.from(mesh.indices);
  for (let level = 0; level < levels; level++) {
    const edges = new Map(), next = [];
    const midpoint = (a,b) => {
      const key = `${Math.min(a,b)}:${Math.max(a,b)}`;
      if (edges.has(key)) return edges.get(key);
      const id = p.length/3;
      p.push((p[a*3]+p[b*3])/2,(p[a*3+1]+p[b*3+1])/2,(p[a*3+2]+p[b*3+2])/2);
      edges.set(key,id); return id;
    };
    for (let i = 0; i < idx.length; i += 3) {
      const [a,b,c] = idx.slice(i,i+3), ab = midpoint(a,b), bc = midpoint(b,c), ca = midpoint(c,a);
      next.push(a,ab,ca,ab,b,bc,ca,bc,c,ab,bc,ca);
    }
    idx = next;
  }
  return {positions:Float32Array.from(p),indices:Uint32Array.from(idx)};
}

// SPL1 is the public authoring byte format, not a copied geometry algorithm.
// Schema: native/src/geometry/spline_patch.cpp::decodeSplineBlob, v4.
function wasmMatrixSpl1(type, parameters = [], cage = null) {
  const out = [], te = new TextEncoder();
  const number = (method,size,value) => {const a=new Uint8Array(size);new DataView(a.buffer)[method](0,value,true);out.push(...a);};
  const u8 = v => out.push(v), u16 = v => number('setUint16',2,v), u32 = v => number('setUint32',4,v), f64 = v => number('setFloat64',8,v);
  const str = text => {const b=te.encode(text);u16(b.length);out.push(...b);};
  const vec = values => values.forEach(f64);
  u32(0x31504c53);u8(type);u16(parameters.length);
  for (const [key,value] of parameters) {
    str(key);
    if (typeof value === 'number') {u8(0);f64(value);}
    else if (typeof value === 'boolean') {u8(2);u8(value?1:0);}
    else {u8(1);str(String(value));}
  }
  u8(cage?1:0);
  if (cage) {
    u16(4);u32(100);f64(10);
    u32(cage.vertices.length);
    cage.vertices.forEach((v,i)=>{str(`v${i}`);vec(v);});
    u32(cage.segments.length);
    cage.segments.forEach((s,i)=>{str(`s${i}`);u32(s.a);u32(s.b);vec(s.ha);vec(s.hb);str('q0');u8(3);});
    u32(1);str('q0');u8(1);u32(0);u32(cage.segments.length);
    cage.segments.forEach((_,i)=>u32(i));
    u32(0); // Free handles.
    u32(1);u32(1);u32(cage.segments.length); // One source cell, one loop.
    cage.segments.forEach((_,i)=>{u32(i);u8(0);});
  }
  return Uint8Array.from(out);
}

function curvedPatchFixture(scale = 1) {
  const vertices = [[0,0,0],[1,0.12,0],[1,0,1],[0,-0.08,1]].map(v=>v.map(x=>x*scale));
  const segments = vertices.map((a,i)=>{
    const b = vertices[(i+1)%4], delta=b.map((x,j)=>(x-a[j])/3);
    return {a:i,b:(i+1)%4,ha:delta.map((v,j)=>v+(j===1?0.12*scale:0)),hb:delta.map((v,j)=>-v+(j===1?0.08*scale:0))};
  });
  return wasmMatrixSpl1(8,[],{vertices,segments});
}

function validateRmfPlan(plan, mode) {
  assert.equal(plan.mode,mode);
  assert(plan.cellCount > 0 && plan.edgeCount > 0 && plan.aliasCount > 0 && plan.triCount > 0,'Nonempty RMF plan');
  assert.equal(plan.cageEdges.length,plan.edgeCount*8);
  assert.equal(plan.cellDefs.length,plan.cellCount*8);
  assert.equal(plan.aliasTasks.length,plan.aliasCount*4);
  assert.equal(plan.aliasUvs.length,plan.aliasCount*2);
  assert.equal(plan.aliasEdgeFlags.length,plan.aliasCount);
  assert.equal(plan.indices.length,plan.triCount*3);
  assert.equal(plan.triCellIds.length,plan.triCount);
  assert.equal(plan.triEdgeFlags.length,plan.triCount);
  assert(plan.indices.every(i=>i<plan.aliasCount),'RMF indices address aliases');
  assert(plan.triCellIds.every(i=>i<plan.cellCount),'RMF triangles address cells');
  for(const a of [plan.cageVerts,plan.cageEdges,plan.aliasUvs])assert(a.every(Number.isFinite),'Finite RMF plan floats');
}

function rawQuadCase(api, mesh) {
  const ex=api.exports, allocations=[], handles=[];
  const alloc = data => {
    const bytes=new Uint8Array(data.buffer,data.byteOffset,data.byteLength),p=ex.frame_wasm_alloc(bytes.length||1);
    assert(p,'WASM allocation');allocations.push(p);new Uint8Array(api.memory.buffer,p,bytes.length).set(bytes);return p;
  };
  const take = handle => {
    assert(handle,'QuadPatch returned a bytes handle');handles.push(handle);
    const size=ex.frame_wasm_bytes_len(handle),ptr=ex.frame_wasm_bytes_ptr(handle);
    assert(size>0&&ptr,'Nonempty QuadPatch bytes');return new Uint8Array(api.memory.buffer,ptr,size).slice();
  };
  let bvh=0;
  try {
    const p=alloc(mesh.positions),i=alloc(mesh.indices);
    bvh=ex.frame_wasm_quad_patch_bvh(p,mesh.positions.length/3,i,mesh.indices.length);
    assert(bvh,'QuadPatch BVH handle');
    const bvhBytes=take(ex.frame_wasm_quad_patch_bvh_bytes(bvh));
    const topoBytes=take(ex.frame_wasm_quad_patch_topo(bvh,p,mesh.positions.length/3,i,mesh.indices.length,24,44));
    return {bvhBytes,topoBytes};
  } finally {
    for(const h of handles)ex.frame_wasm_bytes_free(h);
    if(bvh)ex.frame_wasm_quad_patch_bvh_free(bvh);
    for(const p of allocations)ex.frame_wasm_free(p);
  }
}

const GEOMETRY_OPS = [
  ...[['Union',0],['Subtract',1],['Intersect',2]].map(([label,op])=>({
    name:`Boolean ${label}`, run:(api,mesh,scale)=>api.boolean(mesh,wasmMatrixBox(scale,scale*0.5),op),
    validate:(m,scale,closed)=>validateWasmMatrixMesh(m,{allowEmpty:!closed,...closed?{volume:(op===0?1.5:0.5)*scale**3}:{}}),solidOnly:true,
  })),
  ...[true,false].map(fast=>({name:`Unite ${fast?'fast':'quality'}`,
    run:(api,mesh,scale)=>{
      const b=wasmMatrixBox(scale),c=Math.cos(0.31),s=Math.sin(0.31);
      b.matrix=Float64Array.from([c,s,0,0,-s,c,0,0,0,0,1,0,scale*0.5,0,0,1]);
      return api.unite([mesh,b],{resolution:16,smoothing:0,optimize:0,fast});
    },
    validate:(m)=>validateWasmMatrixMesh(m),solidOnly:true})),
  {name:'QEM',run:(api,mesh)=>api.retopoQem(mesh,{targetRatio:0.5,preserveHardEdges:true,preserveBoundary:true}),validate:validateWasmMatrixMesh},
  {name:'Isotropic Remesh',run:(api,mesh,scale)=>api.isotropicRemesh(mesh,{targetEdgeLength:scale*0.5,iterations:2,preserveHardEdges:true}),validate:validateWasmMatrixMesh},
  {name:'Plane Slice',run:(api,mesh,scale)=>api.planeSlice(mesh,[scale*0.5,0,0],[1,0,0],{discardNegativeHalf:true,capCut:true}),
    validate:(m,scale,closed)=>validateWasmMatrixMesh(m,closed?{volume:scale**3*0.5}:{})},
  ...[false,true].map(smoothLoop=>({name:`Subdivide ${smoothLoop?'Loop':'linear'}`,run:(api,mesh)=>api.subdivide(mesh,{levels:1,smoothLoop}),validate:validateWasmMatrixMesh})),
  {name:'SmartUV',run:(api,mesh)=>api.projectUv(mesh,{kind:0}),validate:m=>{validateWasmMatrixMesh(m);assert(m.hasAuthoredUv&&m.uvs,'Authored SmartUV coordinates');}},
  {name:'Taubin Smooth',run:(api,mesh)=>api.taubinSmooth(mesh,{iterations:2}),validate:validateWasmMatrixMesh},
];

function buildGeometryCases() {
  const cases=GEOMETRY_OPS.map(op=>{
    const mesh=op.name==='QEM'?subdivideFixture(wasmMatrixBox()):wasmMatrixBox();
    return {name:op.name,category:'geometry',run:api=>op.run(api,mesh,1),validate:m=>{
      op.validate(m,1,true);
      if(op.name==='QEM')assert(m.triCount<mesh.indices.length/3,'QEM must actually simplify the subdivided fixture');
      if(op.name.startsWith('Subdivide'))assert.equal(m.triCount,48,'Each input triangle subdivides into four');
    }};
  });
  const patch=curvedPatchFixture();
  for(const mode of ['cad','organic']) {
    cases.push({name:`SplinePatch evaluate ${mode}`,category:'spline',run:api=>api.evalSplinePatch(patch,{mode,subdiv:6}),validate:validateWasmMatrixMesh});
    cases.push({name:`SplinePatch RMF plan ${mode}`,category:'spline',run:api=>api.buildRmfRibbonPlan(patch,{mode,subdiv:6}),validate:p=>validateRmfPlan(p,mode)});
  }
  for(const [name,type,params] of [['Bolt DIN 933 M8x25',20,[['type','DIN 933'],['size','M8'],['length',25]]],
    ['Nut DIN 934 M8',18,[['type','DIN 934'],['size','M8']]],['Washer DIN 125 M8',19,[['type','DIN 125'],['size','M8']]]]) {
    const blob=wasmMatrixSpl1(type,params);
    cases.push({name:`Hardware ${name}`,category:'hardware',run:api=>api.generateParamSolid(blob,0.001),validate:validateWasmMatrixMesh});
  }
  for(const [name,preset] of [['Oak',2],['Fern',8],['Grass',10]])cases.push({name:`Plant ${name}`,category:'plant',
    run:api=>api.generatePlant({preset,seed:0x1234,dayOfYear:172,growth:45,density:20,heightMm:1500}),validate:validateWasmMatrixMesh});
  for(const isFoliage of [false,true])cases.push({name:`Plant PNG ${isFoliage?'foliage':'bark'}`,category:'plant',
    run:api=>api.generatePlantTexturePng(2,isFoliage,172),validate:b=>{
      assert.deepEqual(Array.from(b.subarray(0,8)),[137,80,78,71,13,10,26,10]);
      const d=new DataView(b.buffer,b.byteOffset,b.byteLength),w=d.getUint32(16),h=d.getUint32(20);
      assert(w>0&&h>0&&w<=4096&&h<=4096,'Valid bounded procedural texture dimensions');
    }});
  cases.push({name:'QuadPatch BVH and topology',category:'geometry',run:api=>rawQuadCase(api,wasmMatrixBox()),validate:r=>{
    assert.equal(new DataView(r.bvhBytes.buffer,r.bvhBytes.byteOffset).getUint32(0,true),0x56425246);
    assert.equal(new DataView(r.topoBytes.buffer,r.topoBytes.byteOffset).getUint32(0,true),0x54515246);
  }});
  return cases;
}

function buildGeometryEdgeCases() {
  const empty={positions:new Float32Array(),indices:new Uint32Array()};
  const plane={positions:Float32Array.from([0,0,0,1,0,0,1,0,1,0,0,1]),indices:Uint32Array.from([0,2,1,0,3,2])};
  const triangle={positions:Float32Array.from([0,0,0,1,0,0,0,0,1]),indices:Uint32Array.from([0,2,1])};
  const cases=[];
  for(const op of GEOMETRY_OPS)for(const [label,mesh,scale,closed] of [
    ['empty',empty,1,false],['plane',plane,1,false],['triangle',triangle,1,false],
    ['scale 1e-3',wasmMatrixBox(1e-3),1e-3,true],['scale 1e3',wasmMatrixBox(1e3),1e3,true]]) {
    cases.push({name:`${op.name} / ${label}`,category:'edge',run:api=>op.run(api,mesh,scale),
      expectReject:label==='empty',errorPattern:label==='empty'?/^Invalid input mesh buffers$/:null,
      validate:m=>op.validate(m,scale,closed),recovery:api=>op.run(api,wasmMatrixBox(),1),
      validateRecovery:m=>op.validate(m,1,true),solidOnly:op.solidOnly&&!closed&&label!=='empty'});
  }
  for(const mode of ['cad','organic'])for(const scale of [1e-3,1e3]) {
    const patch=curvedPatchFixture(scale);
    cases.push({name:`SplinePatch ${mode} / scale ${scale}`,category:'edge',run:api=>api.evalSplinePatch(patch,{mode,subdiv:6}),
      expectReject:false,validate:validateWasmMatrixMesh,recovery:api=>api.subdivide(wasmMatrixBox()),validateRecovery:validateWasmMatrixMesh});
  }
  for(const [label,payload,error] of [['empty',new Uint8Array(),/^Empty SPL1 payload$/],
    ['missing cage',wasmMatrixSpl1(8),/^SPL1 blob has no cage data$/]]) {
    for(const method of ['evalSplinePatch','buildRmfRibbonPlan'])cases.push({name:`${method} / ${label}`,category:'edge',
      run:api=>api[method](payload),expectReject:true,errorPattern:error,recovery:api=>api.subdivide(wasmMatrixBox()),validateRecovery:validateWasmMatrixMesh});
  }
  return cases;
}


// In-memory fixture records use the documented HASH v1 wire layout and fixed IDs.
// This does not freeze WASI time or rewrite any output GUID, ZIP header or byte.
const IO_FORMATS = Object.freeze({HASH: 0, STL: 1, OBJ: 2, GLB: 3, STEP: 4, PLY: 5, VTK: 6, '3MF': 7, SVG: 8, DXF: 9, GLTF: 10});
const IO_HASH_KEYS = Object.freeze({
  version: '630553d3ae7e273caf69b0142abbe596', all: 'b8a4755d5309d591a5331571e7ec726f',
  type: '7f520c9eb59d464e8cb97745b94a0082', name: 'a11b9816f756a800d1fcbc6a5f4a7ff1',
  flags: 'e31b5e0613f7442ca57583cd3c2c4231', positions: 'dbc9f1fb6ce11c3a310e012c48d1c08e',
  indices: '7191d6b8934c1d0fe9d738501a1cb3ea'
});
const ioRawBytes = value => new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
const ioByteEqual = (actual, expected) => assert.deepEqual(Buffer.from(actual), Buffer.from(expected));
function ioXorId(a, b) {
  const x = Buffer.from(a, 'hex'), y = Buffer.from(b, 'hex');
  return Buffer.from(x.map((v, i) => v ^ y[i]));
}
function ioHashRecord(type, id, data, flags = 0) {
  const raw = ioRawBytes(data), header = Buffer.alloc(26);
  header.writeUInt16LE(type | flags, 0);
  Buffer.from(id, 'hex').copy(header, 2);
  header.writeBigUInt64LE(BigInt(raw.byteLength), 18);
  return Buffer.concat([header, raw]);
}
function ioCubeHash() {
  const id = '102030405060708090a0b0c0d0e0f001';
  const positions = Float32Array.from([0,0,0, 1000,0,0, 1000,1000,0, 0,1000,0,
    0,0,1000, 1000,0,1000, 1000,1000,1000, 0,1000,1000]);
  const indices = Uint32Array.from([0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,
    3,6,2,3,7,6,0,4,7,0,7,3,1,2,6,1,6,5]);
  return Buffer.concat([
    ioHashRecord(3, IO_HASH_KEYS.version, Uint32Array.of(1)),
    ioHashRecord(4, IO_HASH_KEYS.all, Buffer.from(id, 'hex')),
    ioHashRecord(0, ioXorId(id, IO_HASH_KEYS.type), Uint8Array.of(1)),
    ioHashRecord(7, ioXorId(id, IO_HASH_KEYS.name), Buffer.from('W4b cube / Куб Ω')),
    ioHashRecord(0, ioXorId(id, IO_HASH_KEYS.flags), Uint8Array.of(3)),
    ioHashRecord(5, ioXorId(id, IO_HASH_KEYS.positions), positions),
    ioHashRecord(3, ioXorId(id, IO_HASH_KEYS.indices), indices),
  ]);
}
function ioValidateHash(bytes) {
  assert(bytes.byteLength >= 56, 'A HASH file contains at least version and object-list records');
  const b = Buffer.from(bytes), seen = new Set();
  let at = 0, version = false, objectList = false;
  while (at < b.length) {
    assert(at + 26 <= b.length, 'Complete HASH record header');
    const kind = b.readUInt16LE(at), id = b.subarray(at + 2, at + 18).toString('hex');
    const length = b.readBigUInt64LE(at + 18);
    assert(length <= BigInt(b.length - at - 26), 'Record payload fits the file');
    assert(!seen.has(id), 'Every HASH address is unique'); seen.add(id);
    assert([0, 3, 4, 5, 6, 7, 8].includes(kind & 255), 'Known HASH base type');
    const raw = b.subarray(at + 26, at + 26 + Number(length));
    if (id === IO_HASH_KEYS.version) {
      assert.equal(kind, 3); assert.equal(raw.length, 4); assert.equal(raw.readUInt32LE(), 1); version = true;
    }
    if (id === IO_HASH_KEYS.all) { assert.equal(kind & 255, 4); assert(raw.length > 0); objectList = true; }
    at += 26 + Number(length);
  }
  assert(version && objectList, 'HASH version and owner list are present');
}
function ioIndependentVolume(mesh) {
  const p = mesh.positions, ix = mesh.indices;
  let total = 0;
  for (let t = 0; t < ix.length; t += 3) {
    const a = ix[t] * 3, b = ix[t + 1] * 3, c = ix[t + 2] * 3;
    total += p[a] * (p[b + 1] * p[c + 2] - p[b + 2] * p[c + 1])
      + p[a + 1] * (p[b + 2] * p[c] - p[b] * p[c + 2])
      + p[a + 2] * (p[b] * p[c + 1] - p[b + 1] * p[c]);
  }
  return total / 6;
}
function ioValidateFlat(scene, {surface = true, unitVolume = true} = {}) {
  assert(scene.entityCount > 0, 'At least one imported entity');
  assert.equal(scene.meshes.length, scene.meshCount);
  assert(scene.boundsMin.every(Number.isFinite) && scene.boundsMax.every(Number.isFinite), 'Finite scene bounds');
  assert(scene.boundsMin.every((v, i) => v <= scene.boundsMax[i]), 'Scene bounds minima must not exceed maxima');
  if (surface) assert(scene.meshCount > 0, 'Mesh format must import a surface');
  if (!surface) assert.equal(scene.meshCount, 0, 'SVG imports spline authoring, not a fabricated mesh');
  for (const mesh of scene.meshes) {
    assert.equal(mesh.positions.length, mesh.vertexCount * 3); assert.equal(mesh.indices.length, mesh.triCount * 3);
    assert(mesh.triCount > 0 && mesh.vertexCount > 0);
    assert(mesh.positions.every(Number.isFinite) && mesh.normals.every(Number.isFinite));
    assert(mesh.indices.every(i => i < mesh.vertexCount));
    assert(mesh.boundsMin.every((v, i) => Number.isFinite(v) && v <= mesh.boundsMax[i]));
  }
  if (surface && unitVolume) {
    const volume = scene.meshes.reduce((sum, mesh) => sum + ioIndependentVolume(mesh), 0);
    assert(Math.abs(volume - 1) < 2e-5, `Unit cube signed volume ${volume}, expected 1`);
  }
}
function ioValidateFormat(name, bytes) {
  assert(bytes.byteLength > 32, `${name}: nonempty exported document`);
  const b = Buffer.from(bytes), text = b.toString('utf8');
  switch (name) {
    case 'HASH': ioValidateHash(bytes); break;
    case 'STL': assert.equal(b.length, 84 + 50 * b.readUInt32LE(80)); assert.equal(b.readUInt32LE(80), 12); break;
    case 'OBJ': assert(/^v\s/m.test(text) && /^f\s/m.test(text)); break;
    case 'GLB': assert.equal(b.subarray(0,4).toString(), 'glTF'); assert.equal(b.readUInt32LE(4), 2); assert.equal(b.readUInt32LE(8), b.length); break;
    case 'STEP': assert(text.startsWith('ISO-10303-21;') && text.includes('END-ISO-10303-21;')); break;
    case 'PLY': assert(text.startsWith('ply\n') && text.includes('end_header\n')); break;
    case 'VTK': assert(text.startsWith('# vtk DataFile Version') && text.includes('POLYGONS')); break;
    case '3MF': assert.equal(b.readUInt32LE(), 0x04034b50); assert(b.includes(Buffer.from('[Content_Types].xml'))); break;
    case 'SVG': assert(/<svg\b/.test(text) && /<path\b/.test(text)); break;
    case 'DXF': assert(text.includes('\nSECTION\n') && /\n3DFACE\n|\nSPLINE\n|\nLINE\n/.test(text) && text.endsWith('EOF\n')); break;
    case 'GLTF': { const json = JSON.parse(text); assert.equal(json.asset.version, '2.0'); assert(json.meshes.length > 0); break; }
    default: assert.fail(`Unhandled format ${name}`);
  }
}
async function buildIoCases(setupApi) {
  const cases = [], hash = ioCubeHash();
  // HASH->HASH retains the fixed input identity. Importers create their own IDs;
  // format->HASH cases intentionally compare those complete, unmodified files.
  const canonicalHash = setupApi.convertFormat(IO_FORMATS.HASH, hash, IO_FORMATS.HASH);
  const fixtures = new Map();
  for (const [name, format] of Object.entries(IO_FORMATS)) {
    if (name === 'HASH') continue;
    let encoded, setupError;
    try { encoded = setupApi.convertFormat(0, hash, format); }
    catch (error) { setupError = error.message; }
    fixtures.set(name, {encoded, setupError});
    const requireFixture = () => {
      if (setupError) throw Error(`${name} import fixture unavailable: export failed: ${setupError}`);
      return encoded;
    };
    cases.push({name: `I/O ${name} export`, category: 'io-export',
      run: api => api.convertFormat(0, hash, format), validate: bytes => ioValidateFormat(name, bytes)});
    if (name === 'GLTF') continue; // Format ID 10 is export-only in the public C++ import switch.
    cases.push({name: `I/O ${name} import flat`, category: 'io-import',
      run: api => api.importFlatScene(format, requireFixture()),
      validate: scene => ioValidateFlat(scene, {surface: name !== 'SVG', unitVolume: name !== 'SVG'})});
    cases.push({name: `I/O ${name} import to HASH`, category: 'io-import-hash',
      note: 'Raw HASH includes importer-created entity/material IDs; any variation is reported, not stripped.',
      run: api => api.convertFormat(format, requireFixture(), 0), validate: ioValidateHash});
  }
  cases.push({name: 'HASH scene encode', category: 'hash-scene', run: api => api.convertFormat(0, hash, 0), validate: ioValidateHash});
  for (const [name, bytes] of [['raw', hash], ['compressed', canonicalHash]]) {
    cases.push({name: `HASH scene decode ${name}`, category: 'hash-scene', run: api => api.importFlatScene(0, bytes), validate: ioValidateFlat});
  }
  const svgCurve = Buffer.from('<svg xmlns="http://www.w3.org/2000/svg" width="40mm" height="30mm" viewBox="0 0 40 30"><path d="M 0 0 C 10 0 10 30 20 30 L 40 0 Z"/></svg>');
  cases.push({name: 'I/O SVG cubic contour import', category: 'io-import', run: api => api.importFlatScene(8, svgCurve),
    validate: scene => ioValidateFlat(scene, {surface:false, unitVolume:false})});
  cases.push({name: 'I/O SVG cubic contour export', category: 'io-export', run: api => api.convertFormat(8, svgCurve, 8), validate: b => ioValidateFormat('SVG', b)});
  const share = setupApi.hashToShareUrl(hash);
  cases.push({name: 'HASH Share URL encode', category: 'hash-share', run: api => api.hashToShareUrl(hash), validate: url => assert(/#scene=v1\.[A-Za-z0-9_-]+$/.test(url))});
  cases.push({name: 'HASH Share URL decode', category: 'hash-share', run: api => api.shareUrlToHash(share), validate: ioValidateHash});

  const bytePattern = Uint8Array.from({length: 4096}, (_, i) => ((i * 13) ^ (i >>> 4)) & 255);
  const gzipFixture = gzipSync(bytePattern, {level: 9});
  cases.push({name: 'Gzip compress', category:'hash-gzip', run: api => api.gzipCompress(bytePattern), validate: b => ioByteEqual(gunzipSync(b), bytePattern)});
  cases.push({name: 'Gzip decompress', category:'hash-gzip', run: api => api.gzipDecompress(gzipFixture, bytePattern.length), validate: b => ioByteEqual(b, bytePattern)});
  const blockValues = [
    ['bytes', 0, bytePattern],
    ['uint32', 3, ioRawBytes(Uint32Array.from({length: 3072}, (_, i) => (Math.floor(i / 3) + i % 3) >>> 0))],
    ['ids', 4, Buffer.concat(Array.from({length: 64}, (_, i) => Buffer.from(i.toString(16).padStart(32, '0'), 'hex')))],
    ['float32', 5, ioRawBytes(Float32Array.from({length: 3072}, (_, i) => i % 17 ? Math.fround(i * 0.125) : -0))],
    ['float64', 6, ioRawBytes(Float64Array.from({length: 513}, (_, i) => i % 19 ? Math.PI * i : -0))],
    ['text', 7, Buffer.from('Куб / Ω / 😀 / </script> / " / &\n'.repeat(70))],
    ['value', 8, Uint8Array.of(9,0)], // binary FrameValue: empty array (wire tag 9, varint count 0)
  ];
  for (const [name, type, raw] of blockValues) {
    const encoded = setupApi.hashEncodeBlock(raw, type);
    cases.push({name: `HASH block encode ${name}`, category: 'hash-block',
      run: api => api.hashEncodeBlock(raw, type), validate: result => {
        assert([0,256,768].includes(result.flags)); assert.equal(result.storedBytes, result.bytes.byteLength);
        assert(result.bytes.byteLength <= raw.byteLength);
        if (result.flags === 0) ioByteEqual(result.bytes, raw);
        if (result.flags === 256) ioByteEqual(gunzipSync(result.bytes), raw);
      }});
    for (const [storage, packed, flags] of [['raw', raw, 0], ['gzip', gzipSync(raw), 256], ['chosen', encoded.bytes, encoded.flags]]) {
      cases.push({name: `HASH block decode ${name}/${storage}`, category: 'hash-block',
        run: api => api.hashDecodeBlock(packed, type, flags, raw.byteLength, type === 5 ? {checkFinite:true} : null),
        validate: bytes => ioByteEqual(bytes, raw)});
    }
    if (type !== 3 && type !== 5) continue;
    const prediction = setupApi.hashPreparePredict(raw, type);
    cases.push({name: `HASH predict ${name}`, category:'hash-prediction', run: api => api.hashPreparePredict(raw, type), validate: bytes => {
      assert(bytes.length >= 4); assert.equal(new DataView(bytes.buffer, bytes.byteOffset).getUint32(0, true), raw.length / 4);
    }});
    cases.push({name: `HASH restore ${name}`, category:'hash-prediction', run: api => {
      const options = type === 3 ? {trackMax:true, maxExclusive:1027} : {checkFinite:true};
      return {bytes: api.hashRestorePredict(prediction, type, options), max: options.max ?? null};
    }, validate: result => { ioByteEqual(result.bytes, raw); if (type === 3) assert.equal(result.max, 1025); }});
    for (const [storage, packed, flags] of [['prediction', prediction, 512], ['gzip-prediction', gzipSync(prediction), 768]]) {
      cases.push({name: `HASH block decode ${name}/${storage}`, category:'hash-block', run: api => {
        const options = type === 3 ? {trackMax:true, maxExclusive:1027} : {checkFinite:true};
        return {bytes: api.hashDecodeBlock(packed, type, flags, raw.byteLength, options), max: options.max ?? null};
      }, validate: result => { ioByteEqual(result.bytes, raw); if (type === 3) assert.equal(result.max, 1025); }});
    }
  }
  return cases;
}
function buildIoEdgeCases() {
  const hash = ioCubeHash(), raw = Uint8Array.from({length:4096}, (_,i) => i & 255), gzip = gzipSync(raw);
  const corrupt = Uint8Array.from(gzip); corrupt[corrupt.length - 8] ^= 0x40;
  const recovery = api => api.importFlatScene(0, hash), validate = ioValidateFlat;
  const cases = [];
  for (const [name, format] of Object.entries(IO_FORMATS)) {
    if (name === 'GLTF') continue;
    cases.push({name:`I/O ${name} empty import and cube recovery`, category:'io-edge', expectReject:true,
      errorPattern:/Empty input bytes/, run:api => api.importFlatScene(format, new Uint8Array(0)), recovery, validate});
    cases.push({name:`I/O ${name} empty convert and cube recovery`, category:'io-edge', expectReject:true,
      errorPattern:/Empty input bytes/, run:api => api.convertFormat(format, new Uint8Array(0), 0), recovery, validate});
  }
  const more = [
    ['HASH truncated input', api => api.importFlatScene(0, hash.subarray(0,20)), /truncat|short|invalid|missing/i],
    ['Gzip CRC corruption', api => api.gzipDecompress(corrupt), /crc|checksum|gzip|invalid/i],
    ['Gzip decoded-size limit', api => api.gzipDecompress(gzip,raw.length - 1), /limit|size|exceed/i],
    ['HASH incomplete float32 record', api => api.hashDecodeBlock(Uint8Array.of(1,2,3),5,0), /typed length/i],
    ['HASH nonfinite float32', api => api.hashDecodeBlock(ioRawBytes(Float32Array.of(Infinity)),5,0,4,{checkFinite:true}), /Invalid HASH geometry/],
    ['HASH index cap', api => api.hashDecodeBlock(ioRawBytes(Uint32Array.of(0,7,2)),3,0,12,{trackMax:true,maxExclusive:7}), /Invalid HASH geometry/],
    ['HASH truncated prediction', api => api.hashRestorePredict(Uint8Array.of(1,0,0),3), /Truncated HASH prediction/],
    ['HASH unsupported prediction type', api => api.hashPreparePredict(raw,6), /Unsupported|invalid/i],
    ['I/O unknown format', api => api.convertFormat(999,hash,0), /Unsupported import format/],
    ['I/O unsupported destination', api => api.convertFormat(0,hash,999), /Unsupported export format/],
    ['Share URL malformed input', api => api.shareUrlToHash('#scene=v1.!'), /Share URL decode failed/],
  ];
  for (const [name,run,errorPattern] of more) cases.push({name:`${name} and cube recovery`,category:'io-edge',expectReject:true,errorPattern,run,recovery,validate});
  return cases;
}



async function auditBrowserWrappers({html,bytes,module,api,check}) {
  const startHit=findCode(html,'const FrameWasmCore=(()=>{');
  assert(startHit,'Actual FrameWasmCore IIFE boundary');
  const start=startHit.start;
  const wasmCoreSource=extractStatement(html,'const FrameWasmCore=(()=>{');
  const calls=[],instances=[];
  let hashBridge;
  const wasmFacade={...WebAssembly,compile:WebAssembly.compile,Module:WebAssembly.Module,
    instantiate:async(mod,imports)=>{
      const instance=await WebAssembly.instantiate(mod,imports), exports={};
      for(const [name,value] of Object.entries(instance.exports))exports[name]=typeof value==='function'?((...args)=>{
        calls.push({name,args:[...args]});return value(...args);
      }):value;
      instances.push(instance);return {exports};
    }};
  const context=vm.createContext({WebAssembly:wasmFacade,TextEncoder,TextDecoder,performance,Date,
    fetch:async()=>({ok:true,status:200,headers:{get:()=> 'application/octet-stream'},arrayBuffer:async()=>Uint8Array.from(bytes).buffer}),
    FrameHash:{attachWasm(bridge){hashBridge=bridge;}}});
  vm.runInContext(wasmCoreSource+'\nglobalThis.actualFrameWasmCore=FrameWasmCore;',context,{timeout:5000});
  const browser=context.actualFrameWasmCore;
  assert(await browser.ready,'Actual browser wrapper must initialize real WASM');
  assert(hashBridge,'Actual browser HASH bridge attached');
  assert.equal(instances.length,1);
  assert.equal(browser.diagnostics().abiVersion,api.abiVersion());

  // Compare exact payload bytes and scalar values across realms. Prototype identity
  // is deliberately irrelevant; typed array type and every stored byte are checked.
  function same(a,b,path='result') {
    if(ArrayBuffer.isView(a)||ArrayBuffer.isView(b)) {
      assert(ArrayBuffer.isView(a)&&ArrayBuffer.isView(b),path+' typed array');
      assert.equal(a.constructor.name,b.constructor.name,path+' element type');
      assert.deepEqual(Buffer.from(a.buffer,a.byteOffset,a.byteLength),Buffer.from(b.buffer,b.byteOffset,b.byteLength),path+' bytes');return;
    }
    if(a===null||b===null||typeof a!=='object'||typeof b!=='object') {assert(Object.is(a,b),path+' scalar');return;}
    assert.deepEqual(Object.keys(a).sort(),Object.keys(b).sort(),path+' keys');
    for(const key of Object.keys(a))same(a[key],b[key],path+'.'+key);
  }
  const results=[];
  async function verify(name,run) {
    try {await run();results.push({name,pass:true});check('browser wrapper: '+name,true);}
    catch(e){results.push({name,pass:false,error:e.message});check('browser wrapper: '+name,false,e.message);}
  }
  function forwarded(name,tail) {
    const call=calls.findLast(c=>c.name===name);assert(call,'Actual WASM export called: '+name);
    assert.deepEqual(call.args.slice(-tail.length),tail,'Scalar argument ordering: '+name);
  }
  const cube=wasmMatrixBox(),other=wasmMatrixBox(1,0.5);
  await verify('Boolean defaults',()=>same(browser.boolean(cube,other),api.boolean(cube,other)));
  await verify('Boolean transformed operands and opcode/crease',()=>{
    const a={...cube,matrix:Float64Array.from([1,0,0,0,0,1,0,0,0,0,1,0,0.1,0,0,1])};
    const b={...other,matrix:Float64Array.from([1,0,0,0,0.1,1,0,0,0,0,1,0,0,0.1,0,1])};
    same(browser.boolean(a,b,0,37),api.boolean(a,b,0,{creaseAngleDeg:37}));forwarded('frame_wasm_boolean',[0,37]);
    const c=calls.findLast(c=>c.name==='frame_wasm_boolean');assert(c.args[4]&&c.args[9],'Both matrices forwarded');
  });
  await verify('QEM default options',()=>same(browser.retopoQem(cube),api.retopoQem(cube)));
  await verify('QEM selected faces and all options',()=>{
    const o={selectedFaces:[0,1],targetTriangles:10,targetRatio:0.75,curvatureWeight:1.5,maxDeviation:0.01,smoothRadius:0.02,creaseAngleDeg:39,preserveHardEdges:false,preserveBoundary:false,smoothIterations:1};
    same(browser.retopoQem(cube,o),api.retopoQem(cube,o));
    forwarded('frame_wasm_retopo_qem',[2,10,0.75,1.5,0.01,0.02,39,0,1]);
  });
  for(const smooth of [false,true])await verify('Subdivide smooth='+smooth,()=>{
    same(browser.subdivide(cube,2,smooth,51),api.subdivide(cube,{levels:2,smoothLoop:smooth,creaseAngleDeg:51}));
    forwarded('frame_wasm_subdivide',[2,smooth?1:0,51]);
  });
  for(const discard of [false,true])await verify('Plane Slice discard='+discard,()=>{
    const pt=[0.35,0,0],n=[1,0,0];
    same(browser.planeSlice(cube,pt,n,discard,false,33),api.planeSlice(cube,pt,n,{discardNegativeHalf:discard,capCut:false,creaseAngleDeg:33}));
    forwarded('frame_wasm_plane_slice',[...pt,...n,discard?1:0,0,33]);
  });
  for(const mode of ['cad','organic'])await verify('SplinePatch '+mode,()=>{
    const cage=curvedPatchFixture();same(browser.evalSplinePatch(cage,mode,4,0.5),api.evalSplinePatch(cage,{mode,subdiv:4,lodScale:0.5}));
    forwarded('frame_wasm_spline_patch_eval',[mode==='organic'?1:0,4,0.5]);
  });
  for(const kind of [0,1,2,3,4,5,6,7])await verify('UV projection '+kind,()=>{
    same(browser.projectUv(cube,kind,49,0.03,34),api.projectUv(cube,{kind,angleLimitDeg:49,margin:0.03,creaseAngleDeg:34}));
    forwarded('frame_wasm_uv_project',[kind,49,0.03,34]);
  });
  await verify('QuadPatch BVH/topology lifecycle',()=>{
    const baseline=rawQuadCase(api,cube),bvh=browser.quadPatchBvh(cube);
    try {
      same(bvh.bytes,baseline.bvhBytes);
      same(browser.quadPatchTopo(bvh.handle,cube,24,44),baseline.topoBytes);
      forwarded('frame_wasm_quad_patch_topo',[24,44]);
    } finally {browser.quadPatchBvhFree(bvh.handle);}
    const ex=instances[0].exports;assert.equal(ex.frame_wasm_quad_patch_bvh_bytes(bvh.handle),0,'Freed BVH is invalid');
  });
  const obj=new TextEncoder().encode('o wrapper\nv 0 0 0\nv 1000 0 0\nv 0 1000 0\nf 1 2 3\n');
  await verify('I/O converter format and unit scale',()=>{
    same(browser.convertFormat(2,obj,1,0.01),api.convertFormat(2,obj,1,0.01));
    forwarded('frame_wasm_io_convert',[1,0.01]);
  });
  const raw=Uint8Array.from({length:4096},(_,i)=>(i*17)&255);
  await verify('gzip compress/decompress and cap',()=>{
    const gz=browser.gzipCompress(raw);same(gz,api.gzipCompress(raw));same(browser.gzipDecompress(gz,raw.length),raw);
    assert.throws(()=>browser.gzipDecompress(gz,raw.length-1));same(browser.gzipDecompress(gz),raw);
  });
  for(const type of [3,5])await verify('HASH prediction/block codec type='+type,()=>{
    const value=type===3?Uint32Array.from({length:1024},(_,i)=>i%8):Float32Array.from({length:1024},(_,i)=>Math.sin(i));
    const data=new Uint8Array(value.buffer),pred=hashBridge.hashPreparePredict(data,type),p=api.hashPreparePredict(data,type);
    same(pred,p);
    const options=type===3?{trackMax:true,maxExclusive:8}:{checkFinite:true};
    same(hashBridge.hashRestorePredict(pred,type,options),data);
    if(type===3)assert.equal(options.max,7);
    const packed=hashBridge.hashEncodeBlock(data,type);same(packed,api.hashEncodeBlock(data,type));
    const opts=type===3?{trackMax:true,maxExclusive:8}:{checkFinite:true};
    same(hashBridge.hashDecodeBlock(packed.bytes,type,packed.flags,data.length,opts),data);
    if(type===3){assert.equal(opts.max,7);assert.throws(()=>hashBridge.hashRestorePredict(pred,type,{maxExclusive:7}));}
  });
  await verify('Share URL encode/decode',()=>{
    const hash=api.convertFormat(2,obj,0),url=browser.hashToShareUrl(hash);
    same(url,api.hashToShareUrl(hash));same(browser.shareUrlToHash(url),api.shareUrlToHash(url));
  });
  return {checks:results,actualIifeStartLine:html.slice(0,start).split('\n').length,
    instances:instances.length,exportCalls:Object.fromEntries([...new Set(calls.map(c=>c.name))].sort().map(n=>[n,calls.filter(c=>c.name===n).length])),
    method:'Executed unmodified FrameWasmCore IIFE in node:vm, actual committed WASM; decorated exports record argument forwarding; no DOM or GPU.'};
}


if(!isMainThread&&workerData?.matrixTask) {
  try{parentPort.postMessage(await workerCase(workerData.matrixTask,workerData.wasmModule));}
  catch(error){parentPort.postMessage({name:workerData.matrixTask.name,kind:workerData.matrixTask.group.startsWith('repeat-')?'repeat':'edge',pass:false,fatal:errorText(error),stack:error.stack});}
} else if(process.argv[1]&&path.resolve(process.argv[1])===fileURLToPath(import.meta.url)) {
  try{await main();}catch(error){console.error(error.stack??error);process.exitCode=1;}
}
