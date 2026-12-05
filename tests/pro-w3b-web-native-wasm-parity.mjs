#!/usr/bin/env node
/**
 * Web FrameHash / Native C++ / committed WASM parity gate. Node >= 20.
 *
 *   node tests/pro-w3b-web-native-wasm-parity.mjs
 *   FRAME_NATIVE_CORE_BRIDGE=/path/frame_core_bridge node tests/pro-w3b-web-native-wasm-parity.mjs
 *   node tests/pro-w3b-web-native-wasm-parity.mjs --section=hash --json=/tmp/parity.json
 *
 * No production file is changed. The optional JSON is written only on request;
 * the native kernel adapter is compiled in an automatically removed temp dir.
 * Missing prerequisites and discovered differences are failures, never passes.
 */
import assert from 'node:assert/strict';
import {existsSync} from 'node:fs';
import {readFile, writeFile, readdir, stat, mkdtemp, mkdir, rm} from 'node:fs/promises';
import {spawn, execFileSync} from 'node:child_process';
import {dirname, join, resolve, delimiter} from 'node:path';
import {fileURLToPath} from 'node:url';
import {createHash} from 'node:crypto';
import {tmpdir} from 'node:os';
import {H} from './hash-codec-fixture.mjs';
import {connectNativeBridge} from './native-bridge.mjs';

const W3B_ROOT = fileURLToPath(new URL('../', import.meta.url));
const W3B_MODES = ['solid','solid-wire','solid-isoparms','wire','isoparms','off','render','render-wire','render-isoparms'];
const W3B_I12 = [1,0,0,0,1,0,0,0,1,0,0,0];
const w3bSha = bytes => createHash('sha256').update(bytes).digest('hex');
const w3bValues = value => ArrayBuffer.isView(value) ? Array.from(value) : value;

/** An explicit bad override must not silently select a different build. */
export async function findNativeCoreBridge(root = W3B_ROOT, override = process.env.FRAME_NATIVE_CORE_BRIDGE) {
  if (override) {
    const candidate = resolve(override);
    assert(existsSync(candidate) && (await stat(candidate)).isFile(), `FRAME_NATIVE_CORE_BRIDGE does not name a file: ${candidate}`);
    return candidate;
  }
  const names = process.platform === 'win32' ? ['frame_core_bridge.exe','frame_core_bridge'] : ['frame_core_bridge','frame_core_bridge.exe'];
  const roots = [join(root,'native/build/cpu'), join(root,'native/build'), join(root,'build')];
  async function search(dir, depth) {
    let entries; try { entries = await readdir(dir, {withFileTypes:true}); } catch { return null; }
    for (const name of names) if (entries.some(e => e.isFile() && e.name === name)) return join(dir,name);
    if (depth) for (const e of entries.filter(e => e.isDirectory() && !['CMakeFiles','_deps','Testing','node_modules'].includes(e.name)).sort((a,b)=>a.name.localeCompare(b.name))) {
      const found = await search(join(dir,e.name),depth-1); if (found) return found;
    }
    return null;
  }
  for (const dir of roots) { const found = await search(dir,5); if (found) return found; }
  for (const dir of (process.env.PATH || '').split(delimiter).filter(Boolean)) for (const name of names) {
    const candidate=join(dir,name); if (existsSync(candidate) && (await stat(candidate)).isFile()) return candidate;
  }
  throw Object.assign(Error('CPU frame_core_bridge is unavailable. Build with cmake -S native -B native/build/cpu -DFRAME_CPU_TESTS_ONLY=ON, then cmake --build native/build/cpu --target frame_core_bridge; or set FRAME_NATIVE_CORE_BRIDGE.'), {blocked:true});
}

async function w3bBuildDirectory(executable) {
  let dir=dirname(executable);
  for (let i=0;i<5;i++,dir=dirname(dir)) if (existsSync(join(dir,'CMakeCache.txt'))) return dir;
  return dirname(executable);
}

export async function decodeParityHash(bytes) {
  const input=H.reader(new Blob([bytes])), index=await input.index(), records=new Map();
  for (const [id,rec] of index) records.set(id,{id,type:rec.type,value:await input.read(rec),encoding:rec.encoding ?? rec.flags ?? 0});
  assert.equal(records.get(H.K.version)?.value[0],1,'HASH version must be 1');
  assert(Array.isArray(records.get(H.K.all)?.value),'HASH has an owner list');
  assert.equal(new Set(records.get(H.K.all).value).size,records.get(H.K.all).value.length,'Owner identities are unique');
  return records;
}

function w3bRawValue({type,value}) {
  if (type===H.T.value) return H.values.encode(value);
  if (type===H.T.text) return new TextEncoder().encode(value);
  if (type===H.T.ids) return Buffer.concat(value.map(id=>Buffer.from(id,'hex')));
  assert(ArrayBuffer.isView(value),'Typed HASH record needs typed data');
  return new Uint8Array(value.buffer,value.byteOffset,value.byteLength);
}

export async function packParityHash(rows, encoding='auto') {
  const records = rows instanceof Map ? [...rows.values()] : rows.map(r=>Array.isArray(r)?{id:r[0],type:r[1],value:r[2]}:r);
  const parts=[];
  for (const record of records) {
    if (encoding==='auto') parts.push((await H.pack(record)).blob);
    else {
      assert.equal(encoding,'raw');
      const raw=w3bRawValue(record), header=Buffer.alloc(26);
      header.writeUInt16LE(record.type,0); Buffer.from(record.id,'hex').copy(header,2); header.writeBigUInt64LE(BigInt(raw.byteLength),18);
      parts.push(header,raw);
    }
  }
  return new Uint8Array(await new Blob(parts).arrayBuffer());
}

// Reads only the public SPL1 scalar header. Geometry remains in the shipped
// Web codec / C++ kernels. Unlike the UI decoder, this does not discard unknown
// parameter keys, so a native-only FOV cannot disappear unnoticed in a test.
function w3bSplineHeader(bytes) {
  const view=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength); let at=0;
  const need=n=>assert(at+n<=bytes.byteLength,'Truncated SPL1');
  const u8=()=>{need(1);return view.getUint8(at++);};
  const u16=()=>{need(2);const v=view.getUint16(at,true);at+=2;return v;};
  const str=()=>{const n=u16();need(n);const s=new TextDecoder('utf-8',{fatal:true}).decode(bytes.subarray(at,at+n));at+=n;return s;};
  need(4);assert.equal(view.getUint32(0,true),0x31504c53,'SPL1 magic');at=4;
  const type=u8(),count=u16(),params={};
  for (let i=0;i<count;i++) {
    const key=str(),kind=u8();assert(!Object.hasOwn(params,key),'Duplicate SPL1 parameter');
    if (kind===0) {need(8);params[key]=view.getFloat64(at,true);at+=8;}
    else if (kind===1) params[key]=str();
    else {assert.equal(kind,2);const v=u8();assert(v<=1);params[key]=!!v;}
  }
  const data=bytes.slice(at);
  return {type,params,data};
}

function w3bBrief(value) {
  if (value===undefined) return {missing:true};
  if (ArrayBuffer.isView(value)) return {type:value.constructor.name,length:value.length,sha256:w3bSha(new Uint8Array(value.buffer,value.byteOffset,value.byteLength)),sample:Array.from(value.slice(0,12))};
  if (Array.isArray(value) && value.length>16) return {length:value.length,sample:value.slice(0,8)};
  if (typeof value==='string' && value.length>256) return {length:value.length,sha256:w3bSha(value),sample:value.slice(0,160)};
  return value;
}

/** Collect all differing paths. Object defaults may expand; explicit values,
 * array membership/order, counts and indices may not be silently erased. */
function w3bCompare(expected,actual,path,diffs,{atol=1e-6,rtol=0,subset=true}={}) {
  // An absent tombstone list has the same documented meaning as an empty one.
  if(path.endsWith('.authorData.retired')&&Array.isArray(expected)&&expected.length===0&&actual===undefined)return;
  if (typeof expected==='number' && typeof actual==='number') {
    if (!Number.isFinite(expected) || !Number.isFinite(actual) || Math.abs(expected-actual)>atol+rtol*Math.max(Math.abs(expected),Math.abs(actual)))
      diffs.push({path,expected,actual,absoluteError:Math.abs(expected-actual),atol,rtol});
    return;
  }
  if (ArrayBuffer.isView(expected) || Array.isArray(expected)) {
    if (!(ArrayBuffer.isView(actual)||Array.isArray(actual))) {diffs.push({path,expected:w3bBrief(expected),actual:w3bBrief(actual)});return;}
    if(ArrayBuffer.isView(expected)!==ArrayBuffer.isView(actual)||(ArrayBuffer.isView(expected)&&expected.constructor.name!==actual.constructor.name))
      diffs.push({path:path+'.valueType',expected:expected.constructor.name,actual:actual.constructor.name});
    // These are keyed stores, not authored ordered lists. Tag/pose/face order is
    // deliberately NOT sorted. Empty plant slots request generated defaults.
    if(path.endsWith('.library.slots')&&expected.length===0)return;
    const identity=path.endsWith('.fields')?x=>(x.owner||H.K.zero)+'/'+x.name:
      path.endsWith('.authorData.records')||path.endsWith('.programs')?x=>x.id:null;
    if(identity){
      const byId=new Map(actual.map(v=>[identity(v),v]));
      if(byId.size!==actual.length)diffs.push({path,reason:'duplicate keyed record identities'});
      for(const row of expected)w3bCompare(row,byId.get(identity(row)),`${path}[${identity(row)}]`,diffs,{atol,rtol,subset});
      const extra=actual.map(identity).filter(id=>!expected.some(e=>identity(e)===id));
      if(extra.length)diffs.push({path,extraIdentities:extra,priority:'P2'});
      return;
    }
    if (expected.length!==actual.length) diffs.push({path:path+'.length',expected:expected.length,actual:actual.length});
    if (expected.length && Array.from(expected).every(x=>typeof x==='number')) {
      let n=0,maxAbsoluteError=0; const samples=[];
      for (let i=0;i<Math.min(expected.length,actual.length);i++) {
        const e=expected[i],a=actual[i],error=Math.abs(e-a);maxAbsoluteError=Math.max(maxAbsoluteError,error);
        if (typeof a!=='number'||!Number.isFinite(e)||!Number.isFinite(a)||error>atol+rtol*Math.max(Math.abs(e),Math.abs(a))) {n++;if(samples.length<8)samples.push({index:i,expected:e,actual:a});}
      }
      if(n)diffs.push({path,mismatchedElements:n,maxAbsoluteError,atol,rtol,samples});
    } else for(let i=0;i<Math.min(expected.length,actual.length);i++)w3bCompare(expected[i],actual[i],`${path}[${i}]`,diffs,{atol,rtol,subset});
    return;
  }
  if (expected && typeof expected==='object' && actual && typeof actual==='object') {
    if(Array.isArray(actual)||ArrayBuffer.isView(actual)){diffs.push({path,expectedType:'object',actualType:actual.constructor.name});return;}
    for (const key of Object.keys(expected)) w3bCompare(expected[key],actual[key],path+'.'+key,diffs,{atol,rtol,subset});
    if(!subset)for(const key of Object.keys(actual))if(!Object.hasOwn(expected,key))diffs.push({path:path+'.'+key,expected:{missing:true},actual:w3bBrief(actual[key])});
    return;
  }
  if(expected!==actual)diffs.push({path,expected:w3bBrief(expected),actual:w3bBrief(actual)});
}

function w3bLabels(records) {
  const labels=new Map(Object.entries(H.K).map(([k,id])=>[id,'root.'+k]));
  const owners=records.get(H.K.all)?.value||[], mats=records.get(H.K.materials)?.value||[], assets=records.get(H.K.assets)?.value||[];
  for(const [kind,ids] of [['object',owners],['material',mats],['asset',assets]])for(const id of ids){
    const name=records.get(H.address(id,'name'))?.value||id;
    for(const key of Object.keys(H.K))labels.set(H.address(id,key),`${kind}[${name}].${key}`);
    for(const tid of records.get(H.address(id,'tags'))?.value||[])for(const key of Object.keys(H.K))labels.set(H.address(tid,key),`${kind}[${name}].tag[${tid}].${key}`);
  }
  return labels;
}

function w3bDefaultOmission(record,path) {
  const v=record.value;
  if(path.endsWith('.maps'))return Array.isArray(v)&&v.length===8&&v.every(id=>id===H.K.zero);
  if(/\.(matrix|pivot)$/.test(path))return v.length===12&&Array.from(v).every((x,i)=>x===W3B_I12[i]);
  if(path.endsWith('.type'))return v.length===1&&v[0]===1;
  if(path.endsWith('.flags'))return v.length===1&&v[0]===3;
  if(path.endsWith('.parameters')&&record.type===H.T.value){
    const defaults={version:1,tags:[],animation:[],creaseAngle:44};
    return Object.entries(v).every(([k,x])=>Object.hasOwn(defaults,k)&&JSON.stringify(x)===JSON.stringify(defaults[k]));
  }
  return false;
}

function w3bHashDiff(expected,actual,ctx,{exactCodec=false}={}) {
  const diffs=[], labels=w3bLabels(expected),handled=new Set(),aliases=new Map();
  if(!exactCodec)for(const owner of expected.get(H.K.all).value){
    const get=(r,key)=>r.get(H.address(owner,key))?.value;
    const label='object['+(get(expected,'name')||owner)+']';
    const ep=get(expected,'positions'),ei=get(expected,'indices'),ap=get(actual,'positions'),ai=get(actual,'indices');
    if(ep&&ei&&ap&&ai){
      handled.add(H.address(owner,'positions'));handled.add(H.address(owner,'indices'));
      if(ep.length!==ap.length)diffs.push({path:label+'.storageVertexCount',expected:ep.length/3,actual:ap.length/3,priority:'P2'});
      w3bCompare(ei.length/3,ai.length/3,label+'.triangleCount',diffs,{atol:0});
      const corners=(p,ix)=>Array.from(ix).flatMap(i=>{assert(i<p.length/3,'HASH geometry index in range');return Array.from(p.subarray(i*3,i*3+3));});
      // Canonical import may permute vertex indices. Compare each actual face's
      // oriented corner positions, preserving face order used by UVs and masks.
      w3bCompare(corners(ep,ei),corners(ap,ai),label+'.triangleCornersMm',diffs,{atol:1e-6,rtol:2**-21});
      w3bCompare(w3bBounds(ep),w3bBounds(ap),label+'.bboxMm',diffs,{atol:1e-6,rtol:2**-21});
    }
    const tags=get(expected,'tags');
    if(tags){
      const tagList=r=>(get(r,'tags')||[]).map(uid=>({uid,
        material:r.get(H.address(uid,'material'))?.value,
        faces:r.get(H.address(uid,'faces'))?.value,
        uv:r.get(H.address(uid,'uv'))?.value}));
      const a=tagList(expected),b=tagList(actual);
      handled.add(H.address(owner,'tags'));
      for(const t of a)for(const key of ['material','faces','uv'])handled.add(H.address(t.uid,key));
      const kind=t=>t.uv!==undefined?'uv':t.material!==undefined?'material':t.faces!==undefined?'mask':'unknown';
      // UV tags and material tags are independent channels. Native may insert
      // an implicit base material before UV; compare order within each channel
      // so this does not become a fictitious loss of the authored UV array.
      for(const type of new Set([...a,...b].map(kind))){
        const aa=a.filter(t=>kind(t)===type),bb=b.filter(t=>kind(t)===type);
        if(aa.length!==bb.length)diffs.push({path:`${label}.${type}TagCount`,expected:aa.length,actual:bb.length,
          ...(type==='material'&&aa.length===0&&bb.length===1&&bb[0].faces===undefined?{priority:'P2',reason:'implicit base material binding'}:{})});
        for(let i=0;i<Math.min(aa.length,bb.length);i++){
          if(aa[i].uid!==bb[i].uid)diffs.push({path:`${label}.${type}Tags[${i}].uid`,expected:aa[i].uid,actual:bb[i].uid,priority:'P2'});
          for(const key of ['material','faces','uv'])w3bCompare(aa[i][key],bb[i][key],`${label}.${type}Tags[${i}].${key}`,diffs,{atol:key==='uv'?1e-6:0});
        }
      }
    }
    const epm=get(expected,'parameters'),apm=get(actual,'parameters');
    if(epm?.tags&&apm?.tags){
      const normalized=structuredClone(apm);
      for(let i=0;i<Math.min(epm.tags.length,apm.tags.length);i++){
        const et=epm.tags[i],at=apm.tags[i];
        if(et.kind!==at.kind||typeof et.uid!=='string'||typeof at.uid!=='string')continue;
        if(et.uid!==at.uid){
          diffs.push({path:`${label}.parameters.tags[${i}].uid`,expected:et.uid,actual:at.uid,priority:'P2'});
          normalized.tags[i].uid=et.uid;
          if(et.mask===et.uid&&at.mask===at.uid)normalized.tags[i].mask=et.mask;
          // Compare remapped mask contents; an absent or altered mask is still
          // a P1. Only the identity spelling itself is representation drift.
          const mask=actual.get(H.address(at.uid,'faces'));
          if(mask)aliases.set(H.address(et.uid,'faces'),mask);
        }
      }
      aliases.set(H.address(owner,'parameters'),{...actual.get(H.address(owner,'parameters')),value:normalized});
    }
  }
  for(const [id,rec] of expected){
    if(handled.has(id))continue;
    const other=aliases.get(id)||actual.get(id),path=labels.get(id)||`record[${id}]`;
    if(!other){if(!exactCodec&&w3bDefaultOmission(rec,path))continue;diffs.push({path,expected:w3bBrief(rec.value),actual:{missing:true}});continue;}
    if(rec.type!==other.type){diffs.push({path:path+'.type',expected:rec.type,actual:other.type});continue;}
    if(exactCodec){
      if(!Buffer.from(w3bRawValue(rec)).equals(Buffer.from(w3bRawValue(other))))diffs.push({path,expected:w3bBrief(rec.value),actual:w3bBrief(other.value)});
    } else if(path.endsWith('.spline')){
      const a=w3bSplineHeader(rec.value),b=w3bSplineHeader(other.value);
      w3bCompare(a.type,b.type,path+'.shapeType',diffs,{atol:0});
      // SPL1 permits omission of defaults; resolve only actual shipped Web defaults.
      const type=ctx.splineTypes?.[a.type],def=ctx.webDefinitions?.[type]?.[2]||{};
      const defaults=Object.fromEntries(Object.entries(def).map(([k,v])=>[k,Array.isArray(v)?v[0]:v]));
      let pa={...defaults,...a.params},pb={...defaults,...b.params};
      if(ctx.splineCodec){
        try{
          const sa=ctx.splineCodec.decode(Uint8Array.from(rec.value)),sb=ctx.splineCodec.decode(Uint8Array.from(other.value));
          if(ctx.webRestoreShape){
            // Resolve shipped defaults, retaining every explicitly serialized
            // Native scalar (including invalid Web enums and Native-only FOV).
            // Plain spline is the documented exception: Web restore reads its
            // effective approximation from the cage instead of the scalar.
            const ra=ctx.webRestoreShape(sa),rb=ctx.webRestoreShape(sb);
            pa={...ra.params,...a.params};pb={...rb.params,...b.params};
            if(type==='spline'){
              pa['angle approximation']=ra.params['angle approximation'];
              pb['angle approximation']=rb.params['angle approximation'];
            }
          }
          w3bCompare(sa.data,sb.data,path+'.cage',diffs);
        }catch{
          if(!Buffer.from(a.data).equals(Buffer.from(b.data)))diffs.push({path:path+'.cageBytes',expected:w3bBrief(a.data),actual:w3bBrief(b.data)});
        }
      }else if(!Buffer.from(a.data).equals(Buffer.from(b.data)))diffs.push({path:path+'.cageBytes',expected:w3bBrief(a.data),actual:w3bBrief(b.data)});
      w3bCompare(pa,pb,path+'.params',diffs);
    } else if(id===H.K.all){
      if(rec.value.length===other.value.length&&rec.value.every(x=>other.value.includes(x))){
        if(rec.value.some((x,i)=>x!==other.value[i]))diffs.push({path:'root.all.order',expected:rec.value,actual:other.value,priority:'P2'});
      }else w3bCompare(rec.value,other.value,path,diffs,{atol:0});
    } else if(id===H.K.materials||id===H.K.assets){
      for(const wanted of rec.value)if(!other.value.includes(wanted))diffs.push({path,missingIdentity:wanted});
    } else {
      const isFloat32=rec.type===H.T.float32, exactInteger=[H.T.uint32,H.T.bytes].includes(rec.type);
      w3bCompare(rec.value,other.value,path,diffs,{atol:exactInteger?0:1e-6,rtol:(isFloat32&&!path.endsWith('.uv'))||path.endsWith('.light')?2**-21:0});
    }
  }
  if(exactCodec)for(const id of actual.keys())if(!expected.has(id))diffs.push({path:labels.get(id)||`record[${id}]`,expected:{missing:true},actual:w3bBrief(actual.get(id).value)});
  return diffs;
}

function w3bMul12(a,b){
  const out=Array(12).fill(0);
  for(let c=0;c<3;c++)for(let r=0;r<3;r++)for(let k=0;k<3;k++)out[c*3+r]+=a[k*3+r]*b[c*3+k];
  for(let r=0;r<3;r++)out[9+r]=a[9+r]+a[r]*b[9]+a[3+r]*b[10]+a[6+r]*b[11];
  return out;
}
function w3bPoint12(m,p){return [0,1,2].map(r=>m[9+r]+m[r]*p[0]+m[3+r]*p[1]+m[6+r]*p[2]);}
function w3bWorlds(records){
  const result=new Map(),active=new Set();
  function get(id){
    if(result.has(id))return result.get(id);assert(!active.has(id),'Hierarchy cycle');active.add(id);
    const parent=records.get(H.address(id,'parent'))?.value[0],local=Array.from(records.get(H.address(id,'matrix'))?.value||W3B_I12);
    const world=parent?w3bMul12(get(parent),local):local;active.delete(id);result.set(id,world);return world;
  }
  for(const id of records.get(H.K.all).value)get(id);
  return result;
}
function w3bBounds(positions,matrix=W3B_I12){
  if(!positions.length)return null;
  const min=[Infinity,Infinity,Infinity],max=[-Infinity,-Infinity,-Infinity];
  for(let i=0;i<positions.length;i+=3){const p=w3bPoint12(matrix,positions.slice(i,i+3));for(let k=0;k<3;k++){assert(Number.isFinite(p[k]),'Finite positions');min[k]=Math.min(min[k],p[k]);max[k]=Math.max(max[k],p[k]);}}
  return {min,max};
}

async function w3bNativeObservation(ctx,records){
  const scene=await ctx.call('scene.inspect',{}),serializedWorlds=w3bWorlds(records),worlds=new Map(),meshes={};
  assert.equal(scene.objects.length,scene.count,'Scene inspection must not truncate the fixture');
  const timeline=await ctx.call('animation.inspect',{});
  if(scene.objects.length){
    const sampled=await ctx.call('animation.sampleTransforms',{ids:scene.objects.map(o=>o.hash),timeSec:timeline.currentFrame/timeline.fps});
    assert.equal(sampled.items.length,scene.objects.length,'Native matrix response must cover every owner');
    for(let i=0;i<scene.objects.length;i++){
      const m=sampled.items[i].matrix;assert.equal(m.length,16,'Native affine matrix');
      worlds.set(scene.objects[i].hash,[0,1,2,4,5,6,8,9,10,12,13,14].map(k=>m[k]));
    }
  }
  for(const object of scene.objects){
    if(object.vertices===undefined)continue;
    const args={id:object.hash,topology:true};
    if(object.vertices>10000||object.triangles>10000){args.vertices=Array.from({length:object.vertices},(_,i)=>i);args.faces=Array.from({length:object.triangles},(_,i)=>i);}
    const m=await ctx.call('mesh.inspect',args);
    assert.equal(m.vertices.length,m.vertexCount,'Complete native positions, not a truncated sample');
    assert.equal(m.faces.length,m.triangleCount,'Complete native indices, not a truncated sample');
    const positions=m.vertices.flatMap(v=>v.position),indices=m.faces.flatMap(f=>f.vertices);
    assert(indices.every(i=>Number.isInteger(i)&&i>=0&&i<m.vertexCount),'Indices in range');
    meshes[object.hash]={name:object.name,vertexCount:m.vertexCount,triangleCount:m.triangleCount,
      logicalVertices:m.logicalVertices,edges:m.edges,boundaryEdges:m.boundaryEdges,nonManifoldEdges:m.nonManifoldEdges,
      creaseAngle:m.creaseAngleDeg,hasAuthoredUv:m.hasAuthoredUv,volume:m.topology?.signedVolume,
      bbox:w3bBounds(positions),worldBBox:w3bBounds(positions,worlds.get(object.hash)),
      positions,indices};
  }
  return {scene:{count:scene.count,stats:scene.stats,shading:scene.view.shading,lights:Object.fromEntries(scene.lights.map(l=>[l.hash,l])),
    objects:Object.fromEntries(scene.objects.map(o=>[o.hash,{name:o.name,parent:o.parent,kind:o.kind,visible:o.visible,enabled:o.enabled}]))},
    worlds:Object.fromEntries(worlds),serializedWorlds:Object.fromEntries(serializedWorlds),timeline,meshes};
}

function w3bObservationDiff(a,b){
  const diffs=[];w3bCompare(a.worlds,b.worlds,'evaluated.worldMatrices',diffs,{atol:1e-6});
  w3bCompare(a.serializedWorlds,b.serializedWorlds,'serialized.worldMatrices',diffs,{atol:1e-6});
  w3bCompare(a.timeline,b.timeline,'native.timeline',diffs,{atol:1e-6});
  w3bCompare(a.scene,b.scene,'native.scene',diffs,{atol:1e-6,rtol:2e-6});
  for(const [id,mesh] of Object.entries(a.meshes)){
    const other=b.meshes[id];if(!other){diffs.push({path:`evaluated[${mesh.name}]`,actual:{missing:true}});continue;}
    for(const key of Object.keys(mesh).filter(k=>k!=='positions'&&k!=='indices'))w3bCompare(mesh[key],other[key],`evaluated[${mesh.name}].${key}`,diffs,
      {atol:['indices','vertexCount','triangleCount','logicalVertices','edges','boundaryEdges','nonManifoldEdges'].includes(key)?0:1e-6,
        rtol:['positions','bbox','worldBBox','volume'].includes(key)?2e-6:0});
    const corners=m=>m.indices.flatMap(i=>m.positions.slice(i*3,i*3+3));
    w3bCompare(corners(mesh),corners(other),`evaluated[${mesh.name}].triangleCornersMm`,diffs,{atol:1e-6,rtol:2e-6});
  }
  return diffs;
}

function w3bAssertDiffs(diffs,detail={}){
  if(!diffs.length)return {...detail,differences:[]};
  const error=new Error(`${diffs.length} parity differences: ${diffs.slice(0,5).map(d=>d.path||d.kind).join(', ')}`);
  error.priority=diffs.every(d=>d.priority==='P2')?'P2':'P1';
  error.detail={...detail,differences:diffs};throw error;
}

async function w3bWebSemanticRepack(records,ctx,encoding){
  if(ctx.webDecodePlan){
    const plan=await ctx.webDecodePlan(new Blob([await packParityHash(records,encoding)]));
    assert(Array.isArray(plan.importReport?.ignoredFeatures)&&Array.isArray(plan.importReport?.ignoredExtensionRecords),'Production Web admission must expose its feature import report');
    assert.equal(plan.importReport.ignoredFeatures.length,0,'Web must admit every built-in feature');
    assert.equal(plan.importReport.ignoredExtensionRecords.length,0,'Web must admit every extension record');
  }
  if(ctx.webValidateAppearance)await ctx.webValidateAppearance([...records.values()].map(r=>({...r,value:structuredClone(r.value)})));
  const next=new Map();
  const owners=new Set((records.get(H.K.all)?.value||[]).map(id=>H.address(id,'spline')));
  const parameters=new Set((records.get(H.K.all)?.value||[]).map(id=>H.address(id,'parameters')));
  for(const [id,record] of records){
    let value=record.value;
    if(owners.has(id)&&ctx.splineCodec){
      const decoded=ctx.splineCodec.decode(Uint8Array.from(value));
      const shape=ctx.webRestoreShape?ctx.webRestoreShape(decoded):decoded;
      // New arrays deliberately bypass the production codec's identity cache.
      value=ctx.splineCodec.encode(structuredClone(shape));
    }
    if(parameters.has(id)&&ctx.webValidateAuthoring)value=ctx.webValidateAuthoring(value);
    next.set(id,{...record,value});
  }
  return packParityHash(next,encoding);
}

async function w3bRunHash(ctx){
  const fixtures=await buildInteropFixtures(ctx);
  assert(fixtures.length>=12,'At least twelve independently authored scenes');
  ctx.report.fixtures=fixtures.map(f=>({name:f.name,facets:f.facets,provenance:f.provenance,notes:f.notes}));
  for(const fixture of fixtures){
    let seed=null,seedRecords=null,seedObservation=null;
    const seeded=await ctx.check(`HASH native seed / ${fixture.name}`,async()=>{
      await ctx.call('scene.new',{});await fixture.nativeSeed();seed=await ctx.exportHash();seedRecords=await ctx.decodeHash(seed);
      seedObservation=await w3bNativeObservation(ctx,seedRecords);
      return {owners:seedRecords.get(H.K.all).value.length,bytes:seed.length,facets:fixture.facets};
    },{area:'hash-setup',priority:'P1'});
    for(const encoding of ['raw','auto']){
      await ctx.check(`HASH Native -> FrameHash -> Native / ${fixture.name} / ${encoding}`,async()=>{
        if(!seeded.pass)return {blocked:'Native scene seed failed; see hash-setup'};
        const webBytes=await packParityHash(seedRecords,encoding),decoded=await ctx.decodeHash(webBytes);
        const codecDiff=w3bHashDiff(seedRecords,decoded,ctx,{exactCodec:true});
        await ctx.openHash(webBytes);const final=await ctx.decodeHash(await ctx.exportHash()),observation=await w3bNativeObservation(ctx,final);
        return w3bAssertDiffs([...codecDiff,...w3bHashDiff(seedRecords,final,ctx),...w3bObservationDiff(seedObservation,observation)],
          {bytes:webBytes.length,owners:final.get(H.K.all).value.length,encoding,direction:'native-web-native'});
      },{area:'hash',priority:'P1'});
      await ctx.check(`HASH Native -> Web authoring codecs -> Native / ${fixture.name} / ${encoding}`,async()=>{
        if(!seeded.pass)return {blocked:'Native scene seed failed; see hash-setup'};
        assert(ctx.splineCodec,'Actual Web spline decoder required');
        const bytes=await w3bWebSemanticRepack(seedRecords,ctx,encoding);await ctx.openHash(bytes);
        const final=await ctx.decodeHash(await ctx.exportHash()),after=await w3bNativeObservation(ctx,final);
        return w3bAssertDiffs([...w3bHashDiff(seedRecords,final,ctx),...w3bObservationDiff(seedObservation,after)],{direction:'native-web-semantic-native',encoding});
      },{area:'hash-web-semantics',priority:'P1'});
      await ctx.check(`HASH Web -> Native -> HASH -> Web / ${fixture.name} / ${encoding}`,async()=>{
        const rows=await fixture.webSeed(),bytes=await packParityHash(rows,encoding),expected=await ctx.decodeHash(bytes);
        await ctx.openHash(bytes);const fromNative=await ctx.exportHash(),actual=await ctx.decodeHash(fromNative);
        const webReload=await ctx.decodeHash(await w3bWebSemanticRepack(actual,ctx,encoding));
        const before=await w3bNativeObservation(ctx,actual),round2=await packParityHash(actual,encoding),worldDiff=[];
        if(!fixture.facets.includes('animation'))w3bCompare(Object.fromEntries(w3bWorlds(expected)),before.worlds,
          'Web.authoredToNative.worldMatricesMm',worldDiff,{atol:1e-6});
        await ctx.openHash(round2);const second=await ctx.decodeHash(await ctx.exportHash()),after=await w3bNativeObservation(ctx,second);
        return w3bAssertDiffs([...worldDiff,...w3bHashDiff(expected,webReload,ctx),...w3bHashDiff(actual,second,ctx),...w3bObservationDiff(before,after)],
          {direction:'web-native-web',encoding,webBytes:bytes.length,nativeBytes:fromNative.length,owners:expected.get(H.K.all).value.length});
      },{area:'hash',priority:'P1'});
    }
  }
  ctx.report.webSeedNormalizations=ctx.webSeedNormalizations;
  for(const mode of W3B_MODES)await ctx.check(`HASH all nine shading modes / ${mode}`,async()=>{
    await ctx.call('scene.new',{});await ctx.call('view.set',{shading:mode});
    const original=await ctx.decodeHash(await ctx.exportHash());
    await ctx.openHash(await packParityHash(original));
    const actual=await ctx.call('scene.inspect',{});
    assert.equal(actual.shadingMode,W3B_MODES.indexOf(mode),'Native -> Web -> Native numeric shading');
    const root=structuredClone(original.get(H.K.parameters)?.value||{version:1,materials:[],frame:0,total:120});
    root.shadingMode=mode;original.set(H.K.parameters,{id:H.K.parameters,type:H.T.value,value:root});
    await ctx.openHash(await packParityHash(original,'raw'));
    const final=await ctx.decodeHash(await ctx.exportHash()),view=await ctx.call('scene.inspect',{});
    assert.equal(view.shadingMode,W3B_MODES.indexOf(mode),'Web -> Native -> Web numeric shading');
    assert.equal(final.get(H.K.parameters)?.value.shadingMode||'solid-isoparms',mode);
    return {mode,nativeIndex:view.shadingMode};
  },{area:'hash-shading',priority:'P1'});
  await ctx.check('API shading name / wireframe remains the canonical Web spelling',async()=>{
    await ctx.call('view.set',{shading:'wireframe'});const state=await ctx.call('scene.inspect',{});
    assert.equal(state.view.shading,'wireframe');
    await ctx.call('view.set',{shading:'wire'});const aliasState=await ctx.call('scene.inspect',{});
    assert.equal(aliasState.view.shading,'wireframe');
  },{area:'api-spelling',priority:'P2'});
}

async function w3bUnitChecks(ctx){
  for(const tool of ['transform.apply','transform.set'])await ctx.check(`Units / ${tool} size is an absolute millimetre extent`,async()=>{
    await ctx.call('scene.new',{});const made=await ctx.call('scene.create',{type:'cube',name:'100 mm cube'}),id=made.hash||made.guid||made.id||made.entity;
    if(tool==='transform.apply')await ctx.call(tool,{ids:[id],size:[250,100,100]});
    else await ctx.call(tool,{ids:[id],channel:'size',axis:0,value:250});
    const records=await ctx.decodeHash(await ctx.exportHash()),obs=await w3bNativeObservation(ctx,records),m=Object.values(obs.meshes)[0];
    const extent=m.worldBBox.max.map((x,i)=>x-m.worldBBox.min[i]);
    const diffs=[];w3bCompare([250,100,100],extent,'worldBBox.extentMm',diffs,{atol:0.0001});
    return w3bAssertDiffs(diffs,{tool,requestedMm:[250,100,100],actualMm:extent});
  },{area:'units',priority:'P1'});
  await ctx.check('Units / physics.configure groundY is millimetres in HASH',async()=>{
    await ctx.call('scene.new',{});const made=await ctx.call('spline.create',{kind:'square'}),id=made.hash||made.guid||made.id||made.entity;
    await ctx.call('physics.configure',{id,enabled:false,gravity:[0,-9810,0],groundY:125});
    const records=await ctx.decodeHash(await ctx.exportHash()),owner=records.get(H.K.all).value[0],physics=records.get(H.address(owner,'parameters'))?.value.physics;
    const diffs=[];w3bCompare(125,physics?.groundY,'physics.groundYMm',diffs);
    return w3bAssertDiffs(diffs,{requestedGroundMm:125,exportedPhysics:physics});
  },{area:'units',priority:'P1'});
  await ctx.check('Units / Native default physics gravity uses Web millimetres per second squared',async()=>{
    await ctx.call('scene.new',{});const made=await ctx.call('spline.create',{kind:'square'}),id=made.hash||made.guid||made.id||made.entity;
    await ctx.call('physics.configure',{id,enabled:false});
    const records=await ctx.decodeHash(await ctx.exportHash()),owner=records.get(H.K.all).value[0],physics=records.get(H.address(owner,'parameters'))?.value.physics;
    assert(ctx.webPhysicsDefaults,'Actual Web physics defaults are required');
    const gravity=ctx.webPhysicsDefaults().gravity,diffs=[];
    w3bCompare(gravity,physics?.gravity,'physics.gravityMmPerSecondSquared',diffs);
    return w3bAssertDiffs(diffs,{webGravity:gravity,exportedGravity:physics?.gravity});
  },{area:'units',priority:'P1'});
}

export async function webNativeWasmParity(options={}){
  const root=options.root||W3B_ROOT,section=options.section||'all',checks=[],started=performance.now();
  assert(['all','hash','wasm','schema'].includes(section),'--section must be all, hash, wasm or schema');
  const report={suite:'pro-w3b-web-native-wasm-parity',section,platform:process.platform,node:process.version,
    scope:'Real Web codecs and schema expressions; portable Native C++; committed WASM. No browser, GPU, DX12 or Windows execution claim.',
    tolerances:{matrixAbsolute:1e-6,uvAbsolute:1e-6,geometryFloat32Relative:2**-21,nativeObservationRelative:2e-6},checks};
  try{report.sourceCommit=execFileSync('git',['rev-parse','HEAD'],{cwd:root,encoding:'utf8'}).trim();}catch{report.sourceCommit=null;}
  report.sources={};
  for(const path of ['index.html','wasm/frame-core.wasm','native/src/io/hash_codec.cpp','native/src/editor/frame_ai_tools.cpp','native/src/editor/command_bus.cpp','native/wasm/wasm_geometry_api.cpp'])
    report.sources[path]=w3bSha(await readFile(join(root,path)));
  const check=async(name,fn,meta={})=>{
    const at=performance.now();let result;
    try{const detail=await fn();const blocked=!!detail?.blocked;result={name,...meta,status:blocked?'blocked':'passed',pass:!blocked,ms:performance.now()-at,...detail===undefined?{}:{detail}};}
    catch(error){result={name,...meta,priority:error.priority??meta.priority,status:error.blocked?'blocked':'failed',pass:false,ms:performance.now()-at,error:error.message,stack:error.stack,...error.detail?{detail:error.detail}:{}};}
    checks.push(result);if(!options.quiet)console.log(`[${result.status.toUpperCase()}] ${name}${result.error?' — '+result.error:''}`);
    return result;
  };
  let native=null;
  const unavailable=()=>{throw Object.assign(Error('Real native bridge prerequisite is unavailable'),{blocked:true});};
  const ctx={root,H,report,check,packRecords:packParityHash,decodeHash:decodeParityHash,call:unavailable,request:unavailable,
    progress:message=>{if(!options.quiet)console.log('[RUNNING] '+message);}};
  await check('Harness / mixed values, typed arrays and strict matrix negative controls',()=>{
    for(const [a,b] of [[{},[]],[new Float32Array([1,2]),[1,2]],[[0,{v:[1,2,3]}],[0,{v:[1,2,3.01]}]],[[0,0,0],[0,0,0.000002]]]){
      const differences=[];w3bCompare(a,b,'negative-control',differences);assert(differences.length,'Corrupted values must fail');
    }
    const same=[];w3bCompare([0,{v:[1,2,3]}],[0,{v:[1,2,3]}],'mixed',same);assert.equal(same.length,0);
    assert(!w3bDefaultOmission({value:[1]},'object.matrix'),'Truncated identity is not a default');
  },{area:'harness',priority:'P1'});
  await check('Harness / Linux and Windows bridge discovery and override precedence',async()=>{
    const dir=await mkdtemp(join(tmpdir(),'frame-w3b-discovery-'));
    try{
      const target=join(dir,'native/build/cpu/tests/Debug');await mkdir(target,{recursive:true});
      for(const name of ['frame_core_bridge','frame_core_bridge.exe']){
        const path=join(target,name);await writeFile(path,'Discovery fixture only; never executed.');
        assert.equal(await findNativeCoreBridge(dir,''),path);await rm(path);
      }
      const path=join(target,'frame_core_bridge');await writeFile(path,'Discovery fixture only.');
      await assert.rejects(()=>findNativeCoreBridge(dir,join(dir,'missing-explicit-bridge')),/does not name a file/);
    }finally{await rm(dir,{recursive:true,force:true});}
  },{area:'harness',priority:'P1'});
  const ready=await check('Prerequisite / real native CPU bridge',async()=>{
    const executable=await findNativeCoreBridge(root,options.binary||process.env.FRAME_NATIVE_CORE_BRIDGE);
    native=await connectNativeBridge({executable,repoRoot:root,timeoutMs:60000,onStderr:s=>{if(!options.quiet)process.stderr.write(s);}});
    ctx.nativeBuildDir=await w3bBuildDirectory(executable);ctx.call=(tool,args={})=>native.call(tool,args);ctx.request=request=>native.request(request);
    ctx.openHash=bytes=>ctx.call('scene.open',{base64:Buffer.from(bytes).toString('base64url'),name:'pro-w3b-scene.hash'});
    ctx.exportHash=async()=>{
      const result=await ctx.call('scene.export',{format:'hash',includeData:true});
      try{assert.equal(typeof result.base64,'string','Native HASH export includes bytes');const bytes=Buffer.from(result.base64,'base64url');assert.equal(bytes.length,result.bytes);assert.equal(w3bSha(bytes),result.sha256);return new Uint8Array(bytes);}
      finally{if(result.id!==undefined||result.handle!==undefined)await ctx.call('scene.export.release',{id:String(result.id??result.handle)});}
    };
    report.native={executable,buildDir:ctx.nativeBuildDir,sha256:w3bSha(await readFile(executable)),tools:native.listTools().length};
    return report.native;
  },{area:'prerequisite',priority:'P1'});
  try{
    if(ready.pass&&(section==='all'||section==='hash')){
      await check('HASH matrix orchestration',async()=>{await w3bRunHash(ctx);},{area:'harness',priority:'P1'});
      ctx.report.focusedHash=await runFocusedHashChecks(ctx);
      await w3bUnitChecks(ctx);
    }
    if(section==='all'||section==='wasm')await check('WASM matrix orchestration',async()=>{report.wasm=await runWasmParity(ctx);},{area:'harness',priority:'P1'});
    if(section==='all'||section==='schema')await check('Schema extraction and diff orchestration',async()=>{report.schema=await runSchemaParity(ctx);},{area:'harness',priority:'P1'});
  }finally{
    if(native)await check('Native bridge clean shutdown',async()=>{const result=await native.close();assert.equal(result.code,0);assert(!result.protocolError,result.protocolError);return result;},{area:'harness',priority:'P1'});
  }
  report.elapsedMs=performance.now()-started;report.pass=checks.every(c=>c.pass);
  report.counts={total:checks.length,passed:checks.filter(c=>c.status==='passed').length,failed:checks.filter(c=>c.status==='failed').length,blocked:checks.filter(c=>c.status==='blocked').length};
  return report;
}

// W3B generated-fixture, native-kernel and source-registry sections follow.

/** Independently authored HASH fixtures. Native seeds use only real CommandBus
 * calls; web seeds use production FrameHash and the extracted SLP1 codec. */
async function buildInteropFixtures(ctx) {
  const {readFile} = await import('node:fs/promises');
  const {join} = await import('node:path');
  const {pathToFileURL} = await import('node:url');
  const {H, call} = ctx;
  const html = await readFile(join(ctx.root, 'index.html'), 'utf8');
  const cut = (start, end) => {
    const a = html.indexOf(start), b = html.indexOf(end, a + start.length);
    if (a < 0 || b <= a) throw Error(`Missing production fixture source: ${start}`);
    return html.slice(a, b);
  };
  const labels = html.split('\n').find(line => line.startsWith('const boltLabels ='));
  if (!labels) throw Error('Missing production bolt labels');
  const definitionsAndPlants = Function(labels + '\n' + cut('const approximation = ', '\nconst generatorTypes =') +
    ';return {definitions,FramePlants};')();
  const {definitions, FramePlants} = definitionsAndPlants;
  const {authorRuntime} = await import(pathToFileURL(join(ctx.root, 'tests/scene-data-runtime.mjs')).href);
  const {FrameParameters,FrameAuthorData} = authorRuntime({definitions});
  // Read the canonical ordering from the real FrameSpline registry, including
  // expansion of the actual solids Set; no separately maintained type numbers.
  const registry = cut("lanes=new Map(),solids=new Set(", '\n  const source=');
  const solidText = /solids=new Set\((\[[^\n]+?\])\)/.exec(registry)?.[1];
  const supportedText = /supported=new Set\((\[[^\n]+?\])\)/.exec(registry)?.[1];
  const specialText = /special=new Set\((\[[^\n]+?\])\)/.exec(registry)?.[1];
  if (!solidText || !supportedText || !specialText) throw Error('Cannot extract production SLP1 type registry');
  const solids = Function('return ' + solidText)();
  const types = [...Function('solids', 'return ' + supportedText)(solids), ...Function('return ' + specialText)(), 'unite'];
  const defaults = Function('definitions', cut('const defaults = fields => {', '\n\n// Immutable native record leases') + ';return defaults;')(definitions);
  const codec = Function('definitions', 'defaults', 'FrameParameters',
    cut('function frameCellLoops(', '// The cubic kernel, workers and GPU pipelines are lazy') +
    ';return createFrameSplineCodec;')(definitions, defaults, FrameParameters)(types);
  ctx.splineCodec = codec;
  ctx.splineTypes = types;
  ctx.webDefinitions = definitions;
  ctx.webFrameParameters = FrameParameters;
  ctx.webSeedNormalizations = [];
  const kernelSource=/<script id="frame-spline-kernel"[^>]*>([\s\S]*?)<\/script>/.exec(html)?.[1];
  if(!kernelSource)throw Error('Missing production spline kernel');
  const splineKernel=Function('return ('+kernelSource+')')()();
  const authoringLine=html.split('\n').find(line=>line.startsWith('function frameValidateAuthoring('));
  const validateCreaseLine=html.split('\n').find(line=>line.startsWith('const validFrameCreaseAngle='));
  const creaseConstants=html.split('\n').find(line=>line.startsWith('const frameDefaultCreaseAngle='));
  const coreTagSource=cut('const curvatureModes=', 'const materials =');
  const validators=cut('function frameValidatePatchUV(', 'function frameAuthoring(');
  if(!authoringLine||!validateCreaseLine)throw Error('Missing production authoring validator');
  ctx.webValidateAuthoring=Function('definitions','FrameParameters','FrameAuthorData','FrameSpline',
    creaseConstants+'\n'+validateCreaseLine+'\n'+coreTagSource+'\n'+validators+'\n'+authoringLine+';return frameValidateAuthoring;')(
      definitions,FrameParameters,FrameAuthorData,{encodeShape:codec.encode,decodeShape:codec.decode,K:()=>splineKernel});

  // Import the real Web appearance admission path, including optics bounds,
  // unique material/asset/tag identities, UV ownership, and polygon masks.
  const materialKeysLine=html.split('\n').find(line=>line.startsWith('const frameMaterialKeys='));
  const materialDefaultsLine=html.split('\n').find(line=>line.startsWith('const frameMaterialDefaults='));
  if(!materialKeysLine||!materialDefaultsLine)throw Error('Missing production material schema');
  const webMaterials=Function(materialKeysLine+'\n'+materialDefaultsLine+';return {keys:frameMaterialKeys,defaults:frameMaterialDefaults};')();
  const materialOptions=Function(cut('function materialNumericOptions(', "\n$('tabAddMaterial').onclick")+';return materialNumericOptions;')();
  const appearanceIdLine=html.split('\n').find(line=>line.trimStart().startsWith('function appearanceId('));
  const nativeRecordLine=html.split('\n').find(line=>line.trimStart().startsWith('function nativeRecord('));
  const appearance=Function('FrameHash','materialKeys','materialNumericOptions',appearanceIdLine+'\n'+nativeRecordLine+'\n'+
    cut('    async function decodeAppearancePlan(', '    function appearanceUVTag(')+';return {decodeAppearancePlan,validatePolygonSets};')(H,webMaterials.keys,materialOptions);
  ctx.webMaterialKeys=webMaterials.keys;
  ctx.webValidateAppearance=async rawRecords=>{
    const map=new Map(rawRecords.map(r=>[r.id,r])),records=new Map(),{K,T}=H;
    const read=async(id,type)=>{const r=map.get(id);if(!r)return undefined;if(r.type!==type)throw Error('Wrong HASH property type');records.set(id,r);return r.value;};
    const ids=await read(K.all,T.ids),objects=[];
    for(const hash of ids??[])objects.push({hash,type:(await read(H.address(hash,'type'),T.bytes))?.[0]??1,
      authoring:ctx.webValidateAuthoring(await read(H.address(hash,'parameters'),T.value))});
    const plan={appearance:await appearance.decodeAppearancePlan(read,map,objects,records)};
    for(const object of objects){
      const indices=await read(H.address(object.hash,'indices'),T.uint32),uv=object.uv?await read(H.address(object.uv.uid,'uv'),T.float32):undefined;
      if(indices)appearance.validatePolygonSets(plan,object,{triangleCount:indices.length/3,uv});
    }
    return {faces:plan.appearance.faces.length,uvs:plan.appearance.uvs.length,materials:(await read(K.materials,T.ids))?.length??0,assets:(await read(K.assets,T.ids))?.length??0};
  };

  const webTagDefinitions=Function(coreTagSource+';return tagDefinitions;')();
  const forbidExternalPlugin=()=>{throw Error('Fixtures must use built-in authoring without external plugins');};
  const preparePlugins=Function('tagDefinitions','frameValidateAuthoring','tagOwners','owner','discover','catalogue','icon','errors',
    cut('  async function prepareAuthoring(objects){', '  async function exportResources(')+';return prepareAuthoring;')(
      webTagDefinitions,ctx.webValidateAuthoring,new Map(),()=>null,forbidExternalPlugin,forbidExternalPlugin,forbidExternalPlugin,new Map());
  const frameAffine=Function(cut('    const FM=(()=>{', '    const CAMERA_RELATIVE_WGSL=')+';return FM;')();
  const frameDocumentation=Function(cut('const FrameDocumentation=(()=>{', 'const FrameUVWindow=')+';return FrameDocumentation;')();
  const cameraValidatorLine=html.split('\n').find(line=>line.trimStart().startsWith('function validNativeCamera('));
  const viewShadingsLine=html.split('\n').find(line=>line.trimStart().startsWith('const viewShadingNames='));
  const cameraValidator=Function(viewShadingsLine+'\n'+cameraValidatorLine+';return validNativeCamera;')();
  // The actual Web metadata preflight runs without a renderer; the empty plugin
  // registry is deliberate because these fixtures contain only built-in kinds.
  ctx.webDecodePlan=Function('FrameHash','frameValidateAuthoring','nativeRecord','FrameSpline','FM','decodeAppearancePlan','FramePlugins',
    'tagDefinitions','FrameAuthorData','FrameDocumentation','validNativeCamera',
    cut('    function nativePlanningYield(){', '    async function nativeDecodeMesh(file,o){')+';return nativeDecodePlan;')(
      H,ctx.webValidateAuthoring,(id,type,value)=>({id,type,value}),{decodeShape:codec.decode},frameAffine,appearance.decodeAppearancePlan,
      {owner:()=>null,prepareAuthoring:preparePlugins},webTagDefinitions,FrameAuthorData,frameDocumentation,cameraValidator);

  const restoreShape=Function('definitions','defaults','bakedHashes',
    cut('  function restore(n,s){', '  const isEditing=')+';return restore;')(definitions,defaults,new Set());
  ctx.webRestoreShape=shape=>{
    const node={nativeHash:H.K.zero};restoreShape(node,structuredClone(shape));
    return {type:node.type,params:node.params,...node.splineData?{data:node.splineData}:{},
      ...node.uniteLegacySmoothing?{legacyUnitePercent:node.uniteLegacySmoothing}:{}};
  };
  const physicsPrefix=cut('window.FrameSplinePhysics=(()=>{', '  function cageOf(n){');
  const physicsDefaultStart=physicsPrefix.indexOf('  function defaults(){');
  if(physicsDefaultStart<0)throw Error('Missing production spline physics defaults');
  ctx.webPhysicsDefaults=Function(physicsPrefix.slice(physicsDefaultStart)+';return defaults;')();
  const unpackTrackLine=html.split('\n').find(line=>line.startsWith('function frameUnpackTrack('));
  if(!unpackTrackLine)throw Error('Missing production animation track unpacker');
  const animationEvaluator=Function(cut('function frameAutoSlope(', 'function frameAxisHandle(')+
    cut('function frameKeySlope(', '// A menu owns a compact snapshot')+'\n'+unpackTrackLine+
    ';return {sample:frameSampleRaw,unpack:frameUnpackTrack};')();
  ctx.webSampleTrack=(packed,frame)=>animationEvaluator.sample(animationEvaluator.unpack(packed),frame);
  const temperatureLine=html.split('\n').find(line=>line.trimStart().startsWith('function temperatureRGB('));
  if(!temperatureLine)throw Error('Missing production Kelvin color conversion');
  const temperatureRGB=Function(temperatureLine+';return temperatureRGB;')();

  const {K, T} = H;
  const surfacedTypes=new Set([...solids,'spline_patch','extrude','lathe','sweep','boolean','unite']);
  const gid = n => BigInt(n).toString(16).padStart(32, '0');
  const affine = (x=0, y=0, z=0) => [1,0,0,0,1,0,0,0,1,x,y,z];
  const matrix16m = m => [m[0],m[1],m[2],0,m[3],m[4],m[5],0,m[6],m[7],m[8],0,m[9]/1000,m[10]/1000,m[11]/1000,1];
  const baseAuthor = extra => ({version:1,tags:[],animation:[],...extra});
  const resultId = result => {
    const id = result?.id ?? result?.entity ?? result?.guid ?? result?.hash;
    if (id === undefined) throw Error('Creation response has no identity: ' + JSON.stringify(result));
    return id;
  };
  const resultGuid = result => result?.hash ?? result?.guid ?? (typeof result?.id === 'string' && /^[a-f0-9]{32}$/.test(result.id) ? result.id : undefined);
  const create = async (type, name, params={}, extra={}) => {
    const r = await call('scene.create', {type, name, ...(Object.keys(params).length ? {params} : {}), ...extra});
    return {...r, id:resultId(r), hash:resultGuid(r)};
  };
  const nativeMatrix = (object, m) => call('transform.setLocal', {entity:resultId(object), matrix:matrix16m(m)});
  const nativePivot = (object, m) => call('transform.setPivot', {entity:resultId(object), pivot:matrix16m(m)});
  const select = ids => call('scene.select', {ids:ids.map(x => typeof x === 'object' ? resultId(x) : x)});
  const polygonPositions = [0,0,0,120,0,0,120,0,80,0,0,80];
  const polygonIndices = [0,2,1,0,3,2];
  const cornerUv = [0,0,1,1,1,0, 0.125,0.25,0,1,0.875,0.75];
  const nativeMesh = async (name='Polygon', vertices=polygonPositions, indices=polygonIndices, creaseAngle=37.25) => {
    const r = await call('mesh.create', {name, vertices, indices, creaseAngle});
    return {...r,id:resultId(r),hash:resultGuid(r)};
  };
  const makeCage = ({points=[[0,0,0],[90,0,0],[90,0,70],[0,0,70]],closed=true,curved=false,cells=false}={}) => {
    const vertices=Object.fromEntries(points.map((p,i)=>['v'+i,[...p]]));
    const segments={}, ids=[];
    for(let i=0;i<points.length-(closed?0:1);i++) {
      const j=(i+1)%points.length, d=points[j].map((x,k)=>(x-points[i][k])/3), id='e'+i;
      ids.push(id);
      segments[id]={id,a:'v'+i,b:'v'+j,ha:d.map((x,k)=>x+(curved&&k===1?7:0)),hb:d.map((x,k)=>-x+(curved&&k===1?5:0)),sequence:'q0',soft:true,boundary:!curved};
    }
    return {version:cells?4:2,next:points.length+ids.length+10,approximation:{angle:12},vertices,segments,
      sequences:[{id:'q0',first:'v0',closed,segments:ids}],freeHandles:{},...(cells?{sourceCells:[{loops:[ids.map(edge=>({edge,reversed:false}))]}]}:{})};
  };
  const nativeSpline = async (name, data) => {
    const r=await create('spline',name);
    await call('spline.replace',{id:r.id,data});
    return r;
  };
  async function webScene(objects,{global={},materials=[],assets=[],extra=[],units=2,camera}={}) {
    const records=[];
    const put=(id,type,value)=>records.push({id,type,value});
    const field=(id,key,type,value)=>put(H.address(id,key),type,value);
    put(K.version,T.uint32,new Uint32Array([1]));
    put(K.all,T.ids,objects.map(o=>o.id));
    put(K.units,T.bytes,new Uint8Array([units,units]));
    if(global.authorData)FrameAuthorData.envelope(global.authorData);
    if(Object.keys(global).length)put(K.parameters,T.value,{version:1,frame:0,total:120,materials:[],...global});
    if(camera)put(K.camera,T.float64,new Float64Array(camera));
    for(const o of objects) {
      const type=o.light?2:o.mesh||surfacedTypes.has(o.shape?.type)?1:0;
      field(o.id,'type',T.bytes,new Uint8Array([type]));
      field(o.id,'name',T.text,o.name);
      field(o.id,'flags',T.bytes,new Uint8Array([o.flags??3]));
      if(o.parent)field(o.id,'parent',T.ids,[o.parent]);
      field(o.id,'matrix',T.float64,new Float64Array(o.matrix??affine()));
      if(o.pivot)field(o.id,'pivot',T.float64,new Float64Array(o.pivot));
      if(o.shape) {
        // Web-authored input has passed the real Web decoder's field admission.
        // Native-only parameters are tested in the opposite direction instead.
        // Execute actual Web restore() after fresh decode: editable splines
        // derive angle approximation from their cage; other defaults are real.
        const canonical=ctx.webRestoreShape(codec.decode(new Uint8Array(codec.encode(o.shape))));
        for(const [key,value]of Object.entries(o.shape.params))if(!Object.hasOwn(definitions[o.shape.type][2],key)&&!Object.hasOwn(canonical.params,key))
          ctx.webSeedNormalizations.push({object:o.name,type:o.shape.type,parameter:key,value,reason:'not admitted by production Web SLP1 decoder'});
        field(o.id,'spline',T.bytes,codec.encode(canonical));
      }
      if(o.light)field(o.id,'light',T.float64,new Float64Array(o.light));
      if(o.mesh) {
        field(o.id,'positions',T.float32,new Float32Array(o.mesh.positions));
        field(o.id,'indices',T.uint32,new Uint32Array(o.mesh.indices));
        if(o.mesh.projection)field(o.id,'projection',T.float64,new Float64Array(o.mesh.projection));
      }
      if(o.author)field(o.id,'parameters',T.value,ctx.webValidateAuthoring(baseAuthor(o.author)));
      const tags=[...(o.tags??[])];
      if(o.mesh?.uv)tags.push({id:gid(BigInt('0x'+o.id)^(1n<<120n)),uv:o.mesh.uv});
      if(tags.length)field(o.id,'tags',T.ids,tags.map(t=>t.id));
      for(const tag of tags) {
        if(tag.material)field(tag.id,'material',T.ids,[tag.material]);
        if(tag.faces)field(tag.id,'faces',T.bytes,new Uint8Array(tag.faces));
        if(tag.uv)field(tag.id,'uv',T.float32,new Float32Array(tag.uv));
      }
    }
    if(materials.length)put(K.materials,T.ids,materials.map(m=>m.id));
    for(const m of materials) {
      field(m.id,'name',T.text,m.name);
      field(m.id,'parameters',T.float64,new Float64Array(m.values));
      if(m.maps)field(m.id,'maps',T.ids,m.maps);
    }
    if(assets.length)put(K.assets,T.ids,assets.map(a=>a.id));
    for(const a of assets) {
      if(a.bytes)field(a.id,'image',T.bytes,new Uint8Array(a.bytes));
      else if(a.path)field(a.id,'path',T.text,a.path);
    }
    records.push(...extra);
    await ctx.webValidateAppearance(records);
    const admitted=await ctx.webDecodePlan(new Blob((await Promise.all(records.map(record=>H.pack(record)))).map(result=>result.blob)));
    if(admitted.importReport.ignoredFeatures.length||admitted.importReport.ignoredExtensionRecords.length)
      throw Error('Non-canonical Web fixture: '+JSON.stringify(admitted.importReport));
    return records;
  }
  const webMesh=(id,name,extra={})=>({id,name,mesh:{positions:polygonPositions,indices:polygonIndices},author:{creaseAngle:37.25},...extra});
  const webShape=(id,name,type,params={},extra={})=>({id,name,shape:{type,params},...extra});
  const fixtures=[];
  const add=(name,facets,nativeSeed,webSeed,notes=[])=>fixtures.push({name,facets,notes,
    provenance:{native:'authored through production CommandBus; no HASH import in seed',web:'independently authored records encoded by production FrameHash/SLP1'},
    nativeSeed:async()=>{await call('scene.new');return nativeSeed();},webSeed:async()=>webSeed()});

  const hierarchyMatrices=[
    [1,0.125,0,0.25,1.1,0.0625,0,0.2,0.9,1234.125,-678.5,91.25],
    [0.8,0.1,0,0,1.3,-0.2,0.1,0,1.05,29.25,43.5,-17.125],
    [1.2,0,0.15,-0.125,0.95,0,0.05,0.2,1,3.125,-5.75,7.625],
    [-1,0.125,0,0,1,0.2,0.1,0,1,11.25,22.5,33.75]
  ];
  add('affine-hierarchy-four-levels',['hierarchy','matrix','shear','pivot','reflection'],async()=>{
    let parent;
    for(let i=0;i<4;i++) {
      const obj=i===3?await nativeMesh('Affine leaf'):await create('group','Affine level '+i,{},parent?{parent:parent.id}:{});
      if(i===3)await call('scene.reparent',{entity:obj.id,parent:parent.id,preserveWorld:false});
      await nativeMatrix(obj,hierarchyMatrices[i]);
      await nativePivot(obj,affine(1.25+i,2.5-i,-3.75+i));
      parent=obj;
    }
  },()=>webScene(hierarchyMatrices.map((matrix,i)=>({...(i===3?webMesh(gid(104),'Web affine leaf'):{id:gid(101+i),name:'Web affine level '+i}),matrix,
    ...(i?{parent:gid(100+i)}:{}),pivot:affine(1.125+i,3.25-i,-5.5+i)}))));

  add('polygon-corner-uv-crease',['vertices','triangles','uv','creaseAngle','projection'],async()=>{
    const m=await nativeMesh('UV crease sheet');
    await call('uv.set',{id:m.id,triangles:cornerUv});
    await nativeMatrix(m,affine(101.25,-22.5,33.75));
  },()=>webScene([webMesh(gid(201),'Web UV crease sheet',{mesh:{positions:polygonPositions,indices:polygonIndices,uv:cornerUv,projection:affine(0.125,0.25,0.375)},
    author:{creaseAngle:37.25},matrix:affine(101.25,-22.5,33.75)})]));

  const primitives=[['cube',{'size x':61.25,'size y':72.5,'size z':83.75}],['cylinder',{diameter:37.5,height:62.5,'angle approximation':20}],
    ['tube',{'outer diameter':42,'inner diameter':18,height:57,'angle approximation':18}],['sphere',{diameter:55,'angle approximation':20}],
    ['capsule',{diameter:28,'cylinder height':43,'total height':71,'angle approximation':18}]];
  add('parametric-five-solids',['primitives','parameters','bbox','units-mm-m'],async()=>{
    for(const [i,[type,params]] of primitives.entries()) {const o=await create(type,'Native '+type,params);await nativeMatrix(o,affine(i*140.25,0,0));}
  },()=>webScene(primitives.map(([type,params],i)=>webShape(gid(301+i),'Web '+type,type,params,{matrix:affine(i*140.25,0,0)}))));

  const hardware=[['bolt',{type:'DIN 912',size:'M6',length:23,'angle approximation':20}],['nut',{type:'regular',size:'M8','angle approximation':20}],
    ['washer',{type:'DIN 125',size:'M4','angle approximation':20}],['text',{text:'Frame 23 + CAD','angle approximation':15}]];
  add('din-fasteners-and-text',['bolt','nut','washer','text','parameters'],async()=>{
    for(const [i,[type,params]] of hardware.entries()) {const o=await create(type,'Native '+type,params);await nativeMatrix(o,affine(i*80,0,17));}
  },()=>webScene(hardware.map(([type,params],i)=>webShape(gid(401+i),'Web '+type,type,params,{matrix:affine(i*80,0,17)}))));

  const plantTypes=[...definitions.tree[2].type];
  if(plantTypes.length!==16)throw Error('Expected 16 canonical plant presets; update explicit fixture coverage');
  const plantParams=(type,i)=>({...defaults(definitions.tree[2]),...FramePlants.presets[type],type,height:1100+i*43,trunks:1,
    branching:23,spread:37,growth:61,'leaf density':31,'day of year':31+i*20,seed:170+i});
  add('plants-all-sixteen-presets',['plants-16','season','seed','library','bbox','uv','materials'],async()=>{
    for(const [i,type] of plantTypes.entries()) {
      const params=plantParams(type,i);delete params['crease angle'];
      const o=await create('tree','Native '+type,params);await nativeMatrix(o,affine((i%4)*1600,0,Math.floor(i/4)*1600));
    }
  },()=>webScene(plantTypes.map((type,i)=>{
    const params=plantParams(type,i);delete params['crease angle'];
    return {id:gid(501+i),name:'Web '+type,matrix:affine((i%4)*1600,0,Math.floor(i/4)*1600),author:{library:{type:'tree',params,slots:[]}}};
  })));

  add('editable-bezier-spline',['spline','control-points','handles','boundary'],async()=>{
    await nativeSpline('Native bent Bezier loop',makeCage({curved:true}));
  },()=>webScene([webShape(gid(601),'Web bent Bezier loop','spline',{'angle approximation':12},{shape:{type:'spline',params:{'angle approximation':12},data:makeCage({curved:true})}})]),
    ['Web spline approximation is 12 degrees in both the scalar parameters and the cage. A Native export omitting the scalar is a header encoding difference; Web restore() recovers the effective angle from the preserved cage.']);

  for(const [mode,index] of [['cad',7],['organic',8]])add('spline-patch-'+mode,['SplinePatch',mode,'sourceCells','subdivision','bbox'],async()=>{
    await select([]);
    const o=await create('spline_patch','Native patch '+mode,{mode,subdivision:4,'auto lod':false});
    await nativeMatrix(o,affine(15.125,8.75,3.25));
  },()=>webScene([webShape(gid(index*100+1),'Web patch '+mode,'spline_patch',{mode,subdivision:4,'auto lod':false},
    {shape:{type:'spline_patch',params:{mode,subdivision:4,'auto lod':false},data:makeCage({points:[[0,0,0],[90,10,0],[90,0,70],[0,-8,70]],curved:true,cells:true})},matrix:affine(15.125,8.75,3.25)})]));

  add('extrude-independent-bevels',['Extrude','caps','bevel','fillet','units-mm-m'],async()=>{
    const p=await create('square','Native extrusion profile',{'side 1':73,'side 2':47});
    await create('extrude','Native asymmetric Extrude',{offset:31,'start cap':true,'end cap':true,'start fillet':1.5,'end fillet':2.5,'start fillet type':'round','end fillet type':'flat'},{inputs:[p.id]});
  },()=>webScene([webShape(gid(901),'Web asymmetric Extrude','extrude',{offset:31,'start cap':true,'end cap':true,'start fillet':1.5,'end fillet':2.5,'start fillet type':'round','end fillet type':'flat'},
    {author:{fillet:{offset:31,'start cap':true,'end cap':true,'start fillet':1.5,'end fillet':2.5,'start fillet type':'round','end fillet type':'flat'}}}),
    webShape(gid(902),'Web extrusion profile','square',{'side 1':73,'side 2':47},{parent:gid(901)})]));

  const latheData=()=>makeCage({points:[[16,0,0],[23,28,0],[12,61,0],[0,67,0]],closed:false,curved:false});
  add('lathe-partial-angle',['Lathe','partial-caps','axis','profile','bbox'],async()=>{
    const p=await nativeSpline('Native lathe profile',latheData());
    await create('lathe','Native partial Lathe',{angle:245,segments:24,'start cap':true,'end cap':true},{inputs:[p.id]});
  },()=>webScene([webShape(gid(1001),'Web partial Lathe','lathe',{angle:245,segments:24,'start cap':true,'end cap':true}),
    webShape(gid(1002),'Web lathe profile','spline',{}, {parent:gid(1001),shape:{type:'spline',params:{},data:latheData()}})]));

  const sweepPath=()=>makeCage({points:[[0,0,0],[0,55,0],[22,92,15],[37,115,26]],closed:false,curved:true});
  add('sweep-profile-and-path',['Sweep','RMF','profile','path','bbox'],async()=>{
    const p=await create('circle','Native sweep profile',{diameter:13,'angle approximation':20});
    const q=await nativeSpline('Native sweep path',sweepPath());
    // scene.create currently accepts twist/scale end without applying them.
    // Use the real native command so this fixture truly contains both controls.
    await select([p,q]);
    await call('cad.createSweep',{twistDeg:17,scaleEnd:0.75});
  },()=>webScene([webShape(gid(1101),'Web Sweep','sweep',{movement:'tangent',twist:17,'scale end':0.75}),
    webShape(gid(1102),'Web sweep profile','circle',{diameter:13,'angle approximation':20},{parent:gid(1101)}),
    webShape(gid(1103),'Web sweep path','spline',{}, {parent:gid(1101),shape:{type:'spline',params:{},data:sweepPath()}})]),
    ['Native cad.createSweep receives twistDeg=17 and scaleEnd=0.75 with the authored circle/profile and Bezier path selected. scene.create silently ignores its accepted twist/scale end parameters; the legacy command avoids a default-only fixture. Web SLP1 admits movement but has no twist/taper fields.']);

  for(const [type,n] of [['boolean',12],['unite',13]])add(type+'-operands',['generator',type,'transformed-operands','volume','topology'],async()=>{
    const a=await create('cube','Native operand A',{'size x':70,'size y':60,'size z':50});
    const b=await create('cube','Native operand B',{'size x':55,'size y':45,'size z':35});
    await nativeMatrix(b,affine(32,13,11));
    await create(type,'Native '+type,type==='boolean'?{op:'subtract'}:{resolution:16,smoothing:0,optimize:0,fast:false},{inputs:[a.id,b.id]});
  },()=>webScene([webShape(gid(n*100+1),'Web '+type,type,type==='boolean'?{op:'subtract'}:{resolution:16,smoothing:0,optimize:0,fast:false}),
    webShape(gid(n*100+2),'Web operand A','cube',{'size x':70,'size y':60,'size z':50},{parent:gid(n*100+1)}),
    webShape(gid(n*100+3),'Web operand B','cube',{'size x':55,'size y':45,'size z':35},{parent:gid(n*100+1),matrix:affine(32,13,11)})]));

  const pngBase64='iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVQIHWP4z8DwHwAFgAI/ScLbtAAAAABJRU5ErkJggg==';
  const materialParams=[{h:32,s:72,l:47,rough:23,metal:81,ior:1.47,sss:0,sssRadius:1},
    {h:194,s:7,l:88,rough:4,metal:0,opac:83,ior:1.52,sss:0,sssRadius:1},
    {h:14,s:31,l:76,rough:58,metal:0,opac:0,ior:1.4,sss:43,sssRadius:3.25}];
  const materialKeys=webMaterials.keys;
  const materialDefaults={h:0,s:0,l:50,emm:0,rough:50,metal:0,opac:0,bump:0,...webMaterials.defaults};
  add('materials-pbr-glass-sss-texture-masks',['PBR','Glass','SSS','textures','face-masks','uv'],async()=>{
    const m=await nativeMesh('Native masked materials');await call('uv.set',{id:m.id,triangles:cornerUv});
    const mats=[];
    for(const [i,params]of materialParams.entries())mats.push(await call('material.create',{name:['Copper','Glass','Skin'][i],params}));
    const token=r=>String(r.uid??r.hash??r.guid??r.id??r.materialId??r.index);
    await call('material.assign',{id:m.id,material:token(mats[0])});
    await call('material.assign',{id:m.id,material:token(mats[1]),faces:[0]});
    await call('material.assign',{id:m.id,material:token(mats[2]),faces:[1]});
    await call('material.texture',{material:token(mats[0]),slot:'albedo',base64:pngBase64,name:'w3b-red.png'});
    await call('material.texture',{material:token(mats[2]),slot:'normal',base64:pngBase64,name:'w3b-normal.png'});
  },()=>webScene([webMesh(gid(1401),'Web masked materials',{mesh:{positions:polygonPositions,indices:polygonIndices,uv:cornerUv},
    tags:[{id:gid(1411),material:gid(1421)},{id:gid(1412),material:gid(1422),faces:[1]},{id:gid(1413),material:gid(1423),faces:[2]}]})],
    {materials:materialParams.map((p,i)=>({id:gid(1421+i),name:['Web Copper','Web Glass','Web Skin'][i],values:materialKeys.map(k=>({...materialDefaults,...p})[k]),
      maps:Array.from({length:8},(_,slot)=>i===0&&slot===0||i===2&&slot===6?gid(1431):K.zero)})),assets:[{id:gid(1431),path:'w3b-red.png',bytes:Buffer.from(pngBase64,'base64')}]}));

  const cameraRecord=[0.35,-0.2,1,0.0125,-0.025,20,30,40,520,430,740,950,20,40,300,20,30,310,40,30,320,0,1,6,3,4,8];
  add('camera-fov-environment-and-lights',['camera','FOV','environment','viewport-camera','Kelvin','arbitrary-RGB','point-light'],async()=>{
    const camera=await create('camera','Native authored camera',{'resolution x':1280,'resolution y':720,samples:17,renderer:'Path tracer',realtime:'off',environment:'image',fov:57});
    await nativeMatrix(camera,affine(520,430,740));
    const directional=await create('infinite','Native arbitrary RGB light');
    await call('light.configure',{entity:directional.id,r:0.2,g:1,b:0.3,intensity:1.37,radius:12,showHelper:false});
    const p=await create('pointlight','Native point light'),color=temperatureRGB(7800);
    await call('light.configure',{entity:p.id,r:color[0],g:color[1],b:color[2],intensity:2.13,radius:14,showHelper:true});
    await nativeMatrix(p,affine(-250,450,125));
  },()=>webScene([webShape(gid(1501),'Web authored camera','render',{'resolution x':1280,'resolution y':720,samples:17,renderer:'Path tracer',realtime:'off',
    'realtime during navigation':false,environment:'image','environment image':'studio-fixture.hdr',fov:57},{matrix:affine(520,430,740)}),
    {id:gid(1502),name:'Web warm light',light:[137,4300,12]},
    {id:gid(1503),name:'Web point light',light:[213,7800,14],matrix:affine(-250,450,125),author:{lightKind:'point'}}],{camera:cameraRecord}),
    ['Native scene.export currently has no active ViewportCamera argument. An independent Web K.camera record deliberately tests its persistence.',
      'Native FOV is authored through the real camera tool; Web camera uses only canonical SLP1 fields. The Web decoder omits fov, near/far, and projection, reported by the opposite-direction semantic admission check.',
      'Native arbitrary RGB is set explicitly through light.configure (0.2, 1, 0.3); the point light uses the actual Web Kelvin-to-RGB function at 7800 K. HASH Kelvin encoding cannot represent every RGB color.']);

  const webPositionTrack={kind:'number',dimensions:3,base:[10,20,30],keys:[
    [0,{v:[10,20,30],axes:[0,1,2],interp:'soft',modes:['soft','soft','soft'],auto:[false,false,false],tout:[7,7,7],hout:[15,-8,12]}],
    [30,{v:[110,80,-25],axes:[0,1,2],interp:'soft',modes:['soft','soft','soft'],auto:[false,false,false],tin:[5,5,5],hin:[-11,6,-9],tout:[6,6,6],hout:[10,14,-4]}],
    [60,{v:[210,45,95],axes:[0,1,2],interp:'soft',modes:['soft','soft','soft'],auto:[false,false,false],tin:[8,8,8],hin:[-7,3,-12]}]
  ]};
  add('bezier-animation-and-target',['animation','Bezier-tangents','Target','references','timeline'],async()=>{
    const m=await nativeMesh('Native animated mesh');
    for(const [frame,value]of [[0,[10,20,30]],[30,[110,80,-25]],[60,[210,45,95]]])await call('animation.key',{id:m.id,path:'position',frame,value,interpolation:'bezier'});
    await call('animation.tangent',{id:m.id,frame:0,side:'out',vector:[15,-8,12],independent:true});
    await call('animation.tangent',{id:m.id,frame:30,side:'in',vector:[-11,6,-9],independent:true});
    await call('animation.tangent',{id:m.id,frame:30,side:'out',vector:[10,14,-4],independent:true});
    const aim=await create('group','Native aim');await nativeMatrix(aim,affine(350,150,-100));
    await create('target','Native Target',{object:aim.hash},{parent:m.id});
    await call('animation.seek',{frame:12});
  },()=>webScene([webMesh(gid(1601),'Web animated mesh',{matrix:affine(...ctx.webSampleTrack(webPositionTrack,12)),author:{creaseAngle:37.25,animation:[['position',webPositionTrack]]}}),
    {id:gid(1602),name:'Web aim',matrix:affine(350,150,-100)},webShape(gid(1603),'Web Target','target',{object:gid(1602)},{parent:gid(1601)})],{global:{frame:12,total:90}}),
    ['The saved Web matrix is evaluated at frame 12 by the production frameSampleRaw/Bezier helpers. Nonzero independent incoming/outgoing tangents and Target references remain authored.']);

  add('morph-physics-curvature-quad-tags',['Morph','Physics','Curvature','QuadPatch','tag-payloads'],async()=>{
    const m=await nativeMesh('Native tag mesh');
    await call('morph.edit',{id:m.id,action:'create'});
    await call('morph.edit',{id:m.id,action:'capturePose',name:'Raised'});
    await call('morph.edit',{id:m.id,action:'setInterp',pose:'Raised',interpolation:'arc'});
    await call('morph.edit',{id:m.id,action:'values',values:{Raised:23}});
    await call('tag.set',{ids:[m.id],kind:'curvature',enabled:false,params:{mode:'Gaussian',smooth:0.25,angle:17,deviation:0.125}});
    await call('shader.quadPatch',{id:m.id,enabled:true,cells:12});
    const s=await nativeSpline('Native physics spline',makeCage({closed:false,curved:true}));
    await call('physics.configure',{id:s.id,enabled:false,defaultMass:0.7,gravity:[0,-8.25,0.25],damping:0.93,stiffness:0.81,bendStiffness:0.29,followStiffness:0.11,substeps:5,groundY:-27});
    await call('physics.setMasses',{id:s.id,masses:{v0:0,v1:0.75},replace:true});
  },()=>webScene([webMesh(gid(1701),'Web tag mesh',{author:{creaseAngle:37.25,tags:[
    {kind:'morph',uid:gid(1711),domain:'polygon',params:{mode:'Modelling',Raised:23},vertexIds:['0','1','2','3'],poses:[{id:'raised',name:'Raised',weight:23,min:0,max:100,interpolation:'Arc',nativeCurves:false,deltas:[['2',[0,4.125,0]]]}]},
    {kind:'curvature',uid:gid(1712),mask:gid(1712),params:{mode:'Gaussian',smooth:0.25,retopology:false,angle:17,deviation:0.125}},
    {kind:'quad_patch',uid:gid(1713),params:{cells:12}}]}}),
    webShape(gid(1702),'Web physics spline','spline',{}, {shape:{type:'spline',params:{},data:makeCage({closed:false,curved:true})},
      author:{physics:{version:1,enabled:false,defaultMass:0.7,gravity:[0,-8.25,0.25],damping:0.93,stiffness:0.81,bendStiffness:0.29,followStiffness:0.11,substeps:5,groundY:-27,masses:{v0:0,v1:0.75},colliders:[]}}})],
    {extra:[{id:H.address(gid(1712),'faces'),type:T.bytes,value:new Uint8Array([1])}]}));

  const programSource='export function activate(ctx){return {answer:()=>42};}';
  const sourceRecord={id:gid(1811),revision:0,name:'Fixture source',kind:'source',refs:[],payload:{language:'javascript',text:programSource}};
  const controlRecord={id:gid(1812),revision:0,name:'Fixture control',kind:'opaque',refs:[{kind:'record',owner:'scene',id:gid(1811)}],
    payload:{format:'frame.scene-control',version:1,data:{source:0,context:'main',start:'manual'}}};
  const opaqueRecord={id:gid(1813),revision:0,name:'Opaque fixture',kind:'opaque',refs:[],payload:{format:'frame.w3b',version:1,data:{value:12.75,unicode:'Frame Δ 😀',enabled:true}}};
  add('doc-author-data-fields-scene-control',['Doc','AuthorData','Fields','SceneControl','unicode','typed-refs'],async()=>{
    const owner=await create('group','Native metadata owner');
    await call('doc.set',{text:'# W3B native document\n\nFrame Δ 😀\n\n- shear stays affine\n- dimensions are mm\n'});
    const rootAd=await call('authorData.get',{owner:'scene'});
    await call('authorData.replace',{owner:'scene',expected:{epoch:rootAd.epoch,revision:rootAd.data.revision},records:[sourceRecord,controlRecord,opaqueRecord]});
    const ownAd=await call('authorData.get',{owner:owner.hash});
    await call('authorData.replace',{owner:owner.hash,expected:{epoch:ownAd.epoch,revision:ownAd.data.revision},records:[{...opaqueRecord,id:gid(1814)}]});
    await call('fields.write',{name:'w3b-number',kind:'number',numValue:12.75});
    await call('fields.write',{name:'w3b-flag',kind:'boolean',boolValue:true,entity:owner.id});
    await call('fields.write',{name:'w3b-label',kind:'string',value:'Frame field Δ',entity:owner.id});
    await call('programs.set',{id:gid(1816),title:'Fixture controls',source:JSON.stringify({widgets:[{id:'gain',kind:'slider',label:'Gain',min:0,max:100,step:0.5,value:12.5,target:owner.hash,property:'position.x'}]}),enabled:false});
  },()=>webScene([{id:gid(1801),name:'Web metadata owner',author:{authorData:{version:1,revision:4,records:[{...opaqueRecord,id:gid(1814),revision:4}],retired:[]}}}],
    {global:{documentation:'# W3B web document\n\nFrame Δ 😀\n\n- authored independently\n',
      authorData:{version:1,revision:3,records:[sourceRecord,controlRecord,opaqueRecord],retired:[gid(1815)]},
      fields:[{name:'w3b-number',kind:'number',numVal:12.75,boolVal:false,strVal:''},
        {owner:gid(1801),name:'w3b-flag',kind:'boolean',numVal:0,boolVal:true,strVal:''},
        {owner:gid(1801),name:'w3b-label',kind:'string',numVal:0,boolVal:false,strVal:'Frame field Δ'}],
      programs:[{id:gid(1816),title:'Fixture controls',source:JSON.stringify({widgets:[{id:'gain',kind:'slider',label:'Gain',min:0,max:100,step:0.5,value:12.5,target:gid(1801),property:'position.x'}]}),enabled:false,widgets:[]}]}}));

  add('metre-display-millimetre-storage',['display-units','mm-m','matrix','pivot','bbox'],async()=>{
    const m=await nativeMesh('Native 1000 mm reference',[0,0,0,1000,0,0,1000,0,125,0,0,125],polygonIndices,180);
    await nativeMatrix(m,affine(123456.125,-9876.5,0.03125));await nativePivot(m,affine(125.25,0,31.125));
  },()=>webScene([webMesh(gid(1901),'Web 1000 mm reference',{mesh:{positions:[0,0,0,1000,0,0,1000,0,125,0,0,125],indices:polygonIndices},
    author:{creaseAngle:180},matrix:affine(123456.125,-9876.5,0.03125),pivot:affine(125.25,0,31.125)})],{units:5}),
    ['HASH geometry remains millimetres even when both display-unit indices equal 5 (metres). Native legacy matrix commands receive metre translations.']);

  return fixtures;
}

export {buildInteropFixtures};


// BEGIN W3B FOCUSED HASH REGRESSIONS
// These isolated probes distinguish a legitimate first evaluation from changes
// introduced by serializing and reloading that already evaluated scene.

function w3bFocusedFail(differences, detail) {
  if (!differences.length) return {...detail, differences};
  const error = Error(`${differences.length} focused HASH differences: ${differences.map(d => d.path).join(', ')}`);
  error.priority = 'P1';
  error.detail = {...detail, differences};
  throw error;
}

function w3bFocusedMesh(records, H, owner) {
  const positions = records.get(H.address(owner, 'positions'))?.value;
  const indices = records.get(H.address(owner, 'indices'))?.value;
  if (!(positions instanceof Float32Array) || !(indices instanceof Uint32Array))
    throw Error('Focused HASH mesh must contain canonical Float32 positions and Uint32 indices');
  if (!positions.length || !indices.length || positions.length % 3 || indices.length % 3 || !positions.every(Number.isFinite) ||
      !indices.every(i => i < positions.length / 3)) throw Error('Focused HASH mesh contains invalid geometry');
  const points = Array.from({length: positions.length / 3}, (_, i) => Array.from(positions.slice(i * 3, i * 3 + 3)));
  return {
    vertexCount: points.length,
    triangleCount: indices.length / 3,
    boundsMm: {min: [0, 1, 2].map(k => Math.min(...points.map(p => p[k]))),
      max: [0, 1, 2].map(k => Math.max(...points.map(p => p[k])))},
    points
  };
}

function w3bFocusedMeshSummary(mesh) {
  return {vertexCount: mesh.vertexCount, triangleCount: mesh.triangleCount, boundsMm: mesh.boundsMm};
}

// Every source vertex has a distinct (x,z) pair. Match by those unchanged
// coordinates so harmless buffer reindexing does not cause a false failure.
function w3bFocusedMorphHeights(mesh, sourcePositions, epsilonMm) {
  return Array.from({length: sourcePositions.length / 3}, (_, index) => {
    const source = sourcePositions.slice(index * 3, index * 3 + 3);
    const matches = mesh.points.filter(p => Math.abs(p[0] - source[0]) <= epsilonMm && Math.abs(p[2] - source[2]) <= epsilonMm);
    const heights = matches.map(p => p[1]);
    return {sourceVertex: String(index), anchorXZMm: [source[0], source[2]], heightsMm: heights};
  });
}

/**
 * ctx: H, call, exportHash, openHash, decodeHash, packRecords, webDecodePlan,
 * check. Native calls are real CommandBus operations; Web admission uses the
 * production nativeDecodePlan extracted by buildInteropFixtures.
 */
export async function runFocusedHashChecks(ctx) {
  const {H} = ctx;
  const meta = {area: 'hash', priority: 'P1'};
  const observations = {};
  const sourcePositions = [0, 0, 0, 120, 0, 0, 120, 0, 80, 0, 0, 80];
  const sourceIndices = [0, 2, 1, 0, 3, 2];
  // This is a millimetre geometry tolerance, not the affine matrix tolerance.
  const epsilonMm = 1e-5;

  await ctx.check('HASH focused / isolated QuadPatch is stable after reopen', async () => {
    await ctx.call('scene.new', {});
    const made = await ctx.call('mesh.create', {name: 'Isolated QuadPatch', vertices: sourcePositions,
      indices: sourceIndices, creaseAngle: 37.25});
    const owner = made.hash ?? made.guid;
    if (typeof owner !== 'string' || !/^[0-9a-f]{32}$/.test(owner)) throw Error('mesh.create must return a HASH owner identity');
    await ctx.call('shader.quadPatch', {id: owner, enabled: true, cells: 12});
    const firstHash = await ctx.exportHash();
    const before = w3bFocusedMesh(await ctx.decodeHash(firstHash), H, owner);
    await ctx.openHash(firstHash);
    const after = w3bFocusedMesh(await ctx.decodeHash(await ctx.exportHash()), H, owner);
    const differences = [];
    for (const key of ['vertexCount', 'triangleCount']) if (before[key] !== after[key])
      differences.push({path: `quadPatch.${key}`, expected: before[key], actual: after[key]});
    for (const side of ['min', 'max']) for (let axis = 0; axis < 3; axis++) {
      const expected = before.boundsMm[side][axis], actual = after.boundsMm[side][axis];
      if (Math.abs(expected - actual) > epsilonMm)
        differences.push({path: `quadPatch.boundsMm.${side}[${axis}]`, expected, actual, atol: epsilonMm});
    }
    observations.quadPatch = {source: {vertices: 4, triangles: 2}, cells: 12,
      beforeReopen: w3bFocusedMeshSummary(before), afterReopen: w3bFocusedMeshSummary(after),
      comparison: 'Already evaluated Native scene versus one HASH reopen; no Morph or Curvature tag', differences};
    return w3bFocusedFail(differences, observations.quadPatch);
  }, meta);

  const morphOwner = '10000000000000000000000000000001';
  const morphUid = '10000000000000000000000000000002';
  let morphFixture = null, morphBaselineHash = null, morphBaseline = null;

  await ctx.check('HASH focused / isolated Morph fixture passes production Web admission', async () => {
    if (typeof ctx.webDecodePlan !== 'function') return {blocked: 'Production Web nativeDecodePlan is unavailable; initialize buildInteropFixtures first'};
    const {K, T} = H;
    const rows = [
      {id: K.version, type: T.uint32, value: new Uint32Array([1])},
      {id: K.all, type: T.ids, value: [morphOwner]},
      {id: K.units, type: T.bytes, value: new Uint8Array([2, 2])},
      {id: H.address(morphOwner, 'type'), type: T.bytes, value: new Uint8Array([1])},
      {id: H.address(morphOwner, 'name'), type: T.text, value: 'Isolated polygon Morph'},
      {id: H.address(morphOwner, 'positions'), type: T.float32, value: new Float32Array(sourcePositions)},
      {id: H.address(morphOwner, 'indices'), type: T.uint32, value: new Uint32Array(sourceIndices)},
      {id: H.address(morphOwner, 'parameters'), type: T.value, value: {
        version: 1, animation: [], tags: [{kind: 'morph', uid: morphUid, domain: 'polygon',
          params: {mode: 'Modelling', Raised: 50}, vertexIds: ['0', '1', '2', '3'],
          poses: [{id: 'raised', name: 'Raised', weight: 50, min: 0, max: 100,
            interpolation: 'Linear', nativeCurves: false, deltas: [['2', [0, 10, 0]]]}]}]
      }}
    ];
    const bytes = await ctx.packRecords(rows, 'raw');
    const admitted = await ctx.webDecodePlan(new Blob([bytes]));
    const report = admitted?.importReport;
    if (!report || !Array.isArray(report.ignoredFeatures) || !Array.isArray(report.ignoredExtensionRecords))
      throw Error('Production Web admission must expose its feature import report');
    if (report.ignoredFeatures.length || report.ignoredExtensionRecords.length)
      throw Object.assign(Error('Isolated Morph fixture is not fully admitted by Web'), {detail: {importReport: report}});
    morphFixture = bytes;
    observations.morphAdmission = {owner: morphOwner, sourceVertexCount: 4, sourceTriangleCount: 2,
      targetSourceVertex: '2', targetAnchorMm: [120, 0, 80], deltaMm: [0, 10, 0], weightPercent: 50,
      expectedFirstDisplacementMm: 5, importReport: report};
    return observations.morphAdmission;
  }, meta);

  await ctx.check('HASH focused / polygon Morph preserves its indexed source target', async () => {
    if (!morphFixture) return {blocked: 'Canonical Morph Web-admission prerequisite failed'};
    await ctx.openHash(morphFixture);
    const evaluated = await ctx.call('mesh.inspect', {id: morphOwner});
    const evalMesh = {points: (evaluated.vertices || []).map(v => v.position), vertexCount: evaluated.vertexCount, triangleCount: evaluated.triangleCount};
    const evalHeights = w3bFocusedMorphHeights(evalMesh, sourcePositions, epsilonMm);
    morphBaselineHash = await ctx.exportHash();
    morphBaseline = w3bFocusedMesh(await ctx.decodeHash(morphBaselineHash), H, morphOwner);
    const restHeights = w3bFocusedMorphHeights(morphBaseline, sourcePositions, epsilonMm);
    const differences = [];
    for (const row of evalHeights) {
      const expected = row.sourceVertex === '2' ? 5 : 0;
      if (!row.heightsMm.length || row.heightsMm.some(y => Math.abs(y - expected) > epsilonMm))
        differences.push({path: `morph.evaluated.sourceVertex[${row.sourceVertex}].heightMm`, anchorXZMm: row.anchorXZMm,
          expected, actual: row.heightsMm, atol: epsilonMm});
    }
    for (const row of restHeights) {
      if (!row.heightsMm.length || row.heightsMm.some(y => Math.abs(y - 0) > epsilonMm))
        differences.push({path: `morph.hashRest.sourceVertex[${row.sourceVertex}].heightMm`, anchorXZMm: row.anchorXZMm,
          expected: 0, actual: row.heightsMm, atol: epsilonMm});
    }
    observations.morphTarget = {firstNativeEvaluation: w3bFocusedMeshSummary(morphBaseline),
      expectedTarget: {sourceVertex: '2', anchorXZMm: [120, 80], evaluatedHeightMm: 5, exportedRestHeightMm: 0},
      actualEvaluatedBySourceVertex: evalHeights, actualRestBySourceVertex: restHeights,
      comparison: 'Live evaluated Morph target via mesh.inspect (5 mm on vertex 2) and unbaked rest K::positions in exported HASH (0 mm)', differences};
    return w3bFocusedFail(differences, observations.morphTarget);
  }, meta);

  await ctx.check('HASH focused / polygon Morph does not accumulate after reopen', async () => {
    if (!morphBaselineHash || !morphBaseline) return {blocked: 'First Native Morph evaluation did not complete'};
    await ctx.openHash(morphBaselineHash);
    const after = w3bFocusedMesh(await ctx.decodeHash(await ctx.exportHash()), H, morphOwner);
    const beforeHeights = w3bFocusedMorphHeights(morphBaseline, sourcePositions, epsilonMm);
    const afterHeights = w3bFocusedMorphHeights(after, sourcePositions, epsilonMm);
    const differences = [];
    for (const key of ['vertexCount', 'triangleCount']) if (morphBaseline[key] !== after[key])
      differences.push({path: `morph.${key}`, expected: morphBaseline[key], actual: after[key]});
    for (let i = 0; i < beforeHeights.length; i++) {
      const a = beforeHeights[i].heightsMm.slice().sort((x, y) => x - y);
      const b = afterHeights[i].heightsMm.slice().sort((x, y) => x - y);
      if (!a.length || a.length !== b.length || a.some((y, j) => Math.abs(y - b[j]) > epsilonMm))
        differences.push({path: `morph.sourceVertex[${i}].heightMm`, anchorXZMm: beforeHeights[i].anchorXZMm,
          expected: a, actual: b, atol: epsilonMm});
    }
    observations.morphDrift = {beforeReopen: w3bFocusedMeshSummary(morphBaseline), afterReopen: w3bFocusedMeshSummary(after),
      beforeBySourceVertex: beforeHeights, afterBySourceVertex: afterHeights,
      comparison: 'Already evaluated Native Morph versus one HASH reopen; the initial 5 mm evaluation is not counted as drift', differences};
    return w3bFocusedFail(differences, observations.morphDrift);
  }, meta);

  return observations;
}
// END W3B FOCUSED HASH REGRESSIONS


// Native kernel adapter is generated ONLY in os.tmpdir(). It invokes the real
// portable production functions; no geometry algorithm or expected mesh is copied.
const W3B_KERNEL_CPP = String.raw`
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/retopology.hpp"
#include "geometry/uv_tools.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/procedural_plants.hpp"
#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace frame;
static_assert(std::endian::native == std::endian::little);
template<class T> T get(std::istream& f) { T v{}; f.read(reinterpret_cast<char*>(&v),sizeof(v)); if(!f) throw std::runtime_error("Truncated probe input"); return v; }
template<class T> void put(std::ostream& f, T v) { f.write(reinterpret_cast<const char*>(&v),sizeof(v)); }
template<class T> std::vector<T> getVec(std::istream& f) {
    const u32 n=get<u32>(f); if(n>20000000) throw std::runtime_error("Probe vector too large");
    std::vector<T> v(n); if(n) f.read(reinterpret_cast<char*>(v.data()),sizeof(T)*n);
    if(!f) throw std::runtime_error("Truncated probe vector"); return v;
}
template<class T> void putVec(std::ostream& f, const std::vector<T>& v) {
    put(f,static_cast<u32>(v.size()*sizeof(T))); if(!v.empty()) f.write(reinterpret_cast<const char*>(v.data()),v.size()*sizeof(T));
}
int main(int argc,char** argv) {
  try {
    if(argc!=3) throw std::runtime_error("Usage: frame_parity_kernel input.bin output.bin");
    std::ifstream in(argv[1],std::ios::binary); if(!in) throw std::runtime_error("Cannot open input");
    if(get<u32>(in)!=0x57425031u) throw std::runtime_error("Wrong probe protocol");
    const u32 op=get<u32>(in); const auto p=getVec<double>(in);
    if(p.size()<16) throw std::runtime_error("Missing parameter block");
    const u32 count=get<u32>(in); if(count>8) throw std::runtime_error("Too many input meshes");
    std::vector<CanonicalMesh> meshes(count); std::vector<Mat4d> matrices(count);
    for(u32 n=0;n<count;++n) {
      auto& m=meshes[n]; m.creaseAngleDeg=44.0f;
      m.positions=getVec<Vec3f>(in); m.indices=getVec<u32>(in);
      matrices[n]=get<Mat4d>(in); m.recomputeBounds();
      for(u32 i:m.indices) if(i>=m.positions.size()) throw std::runtime_error("Invalid probe index");
    }
    const auto blobBytes=getVec<u8>(in); CanonicalMesh out{}; bool ok=false; std::string err;
    SplineAuthoringBlob blob{}; RmfRibbonPlan plan{};
    if(op>=8&&op<=10&&!decodeSplineBlob(blobBytes,blob,&err)) throw std::runtime_error(err);
    if(op<=2) {
      if(count!=2) throw std::runtime_error("Boolean needs two meshes");
      cad::BooleanInput q{}; q.meshA=&meshes[0]; q.meshB=&meshes[1]; q.xformA=matrices[0]; q.xformB=matrices[1]; q.op=static_cast<cad::BooleanOp>(op);
      ok=cad::computeMeshBoolean(q,out);
    } else if(op==3) {
      std::vector<cad::UniteOperand> args(count);
      for(u32 n=0;n<count;++n) { args[n].mesh=&meshes[n]; args[n].relativeTransform=matrices[n]; }
      cad::UniteParams q{}; q.resolution=static_cast<u32>(p[0]); q.smoothing=p[1]; q.optimize=static_cast<u32>(p[2]); q.fast=p[3]!=0;
      ok=cad::computeMeshUnite(args,q,out);
    } else if(op==4) {
      cad::RetopoParams q{}; q.targetRatio=static_cast<f32>(p[0]); q.curvatureWeight=static_cast<f32>(p[1]);
      q.maxDeviation=p[2]; q.smoothRadius=p[3]; q.preserveHardEdges=p[4]!=0; q.preserveBoundary=p[5]!=0; q.smoothIterations=static_cast<u32>(p[6]);
      ok=cad::retopologizeQem(meshes.at(0),q,out);
    } else if(op==5) {
      ok=cad::isotropicRemesh(meshes.at(0),static_cast<f32>(p[0]),static_cast<u32>(p[1]),p[2]!=0,out);
    } else if(op==6) {
      ok=cad::sliceMeshWithPlane(meshes.at(0),{static_cast<f32>(p[0]),static_cast<f32>(p[1]),static_cast<f32>(p[2])},
        {static_cast<f32>(p[3]),static_cast<f32>(p[4]),static_cast<f32>(p[5])},p[6]!=0,p[7]!=0,out);
    } else if(op==7) {
      out=meshes.at(0); uv_tools::UvUnwrapParams q{}; q.angleLimitDeg=static_cast<f32>(p[0]); q.islandMargin=static_cast<f32>(p[1]);
      ok=uv_tools::applyUvProjection(out,uv_tools::UvProjectionKind::SmartUnwrap,q);
    } else if(op==8||op==9) {
      if(!blob.data) throw std::runtime_error("No spline cage");
      SplinePatchOptions q{}; q.mode=p[0]!=0?SplinePatchMode::Organic:SplinePatchMode::Cad; q.subdiv=static_cast<u32>(p[1]); q.lodScale=static_cast<f32>(p[2]);
      ok=op==8?evaluateSplinePatch(*blob.data,q,out,&err):buildRmfRibbonPlan(*blob.data,q,plan,&err);
    } else if(op==10) {
      ok=parametric::generateParamSolid(parametric::paramSolidFromSplineBlob(blob,p[0]),out);
    } else if(op==11) {
      auto q=plants::defaultPlantParams(static_cast<plants::PlantPreset>(static_cast<u32>(p[0])),p[6]);
      q.seed=static_cast<u32>(p[1]); q.dayOfYear=p[2]; q.growth=p[3]; q.density=p[4]; q.heightMm=p[5];
      ok=plants::generateProceduralPlant(q,out,0u,1u);
    } else throw std::runtime_error("Unknown probe operation");
    if(!ok) throw std::runtime_error(err.empty()?"Native kernel failed":err);
    std::ofstream f(argv[2],std::ios::binary); if(!f) throw std::runtime_error("Cannot open output");
    put(f,0x57424f31u); put(f,op==9?1u:0u);
    if(op==9) {
      put(f,static_cast<u32>(plan.mode)); put(f,plan.effectiveSubdiv); put(f,plan.edgeCount); put(f,plan.cellCount); put(f,plan.aliasCount); put(f,plan.triCount); put(f,plan.lodScale);
      putVec(f,plan.cageVerts); putVec(f,plan.cageEdges); putVec(f,plan.cellDefs); putVec(f,plan.aliasTasks); putVec(f,plan.aliasUvs); putVec(f,plan.aliasEdgeFlags); putVec(f,plan.indices); putVec(f,plan.triCellIds); putVec(f,plan.triEdgeFlags);
    } else {
      // Match the shipped ABI's published CanonicalMesh representation, including
      // crease aliases. The geometric algorithms above operate on identical inputs.
      if(out.normals.size()!=out.positions.size()) out.computeCreaseNormals(); out.recomputeBounds();
      put(f,out.creaseAngleDeg); put(f,out.hasAuthoredUv?1u:0u);
      putVec(f,out.positions); putVec(f,out.normals); putVec(f,out.uvs); putVec(f,out.indices); putVec(f,out.triEdgeFlags); putVec(f,out.triCellIds); putVec(f,out.triMaterialIds);
    }
    if(!f) throw std::runtime_error("Cannot write output");
    return 0;
  } catch(const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
}
`;

export async function runWasmParity(ctx) {
  const {root} = ctx;
  const counts={total:0,passed:0,failed:0,blocked:0};
  const check=(name,fn,meta)=>ctx.check(name,async()=>{
    counts.total++;
    try {const detail=await fn();counts[detail?.blocked?'blocked':'passed']++;return detail;}
    catch(error){counts.failed++;throw error;}
  },meta);
  const assert = (await import('node:assert/strict')).default;
  const fs = await import('node:fs/promises');
  const {existsSync} = await import('node:fs');
  const {join, dirname, resolve} = await import('node:path');
  const {tmpdir, availableParallelism} = await import('node:os');
  const {pathToFileURL} = await import('node:url');
  const {spawn} = await import('node:child_process');
  const {createHash} = await import('node:crypto');
  const {loadFrameWasm} = await import(pathToFileURL(join(root,'native/wasm/frame_wasm_loader.mjs')).href);
  const sha = v => createHash('sha256').update(v).digest('hex');
  const asBytes = v => Buffer.from(v.buffer,v.byteOffset,v.byteLength);
  const meta = {priority:'P1',area:'wasm'};
  const work = await fs.mkdtemp(join(tmpdir(),'frame-w3b-kernels-'));
  const p32 = v => {const b=Buffer.alloc(4);b.writeUInt32LE(v);return b;};
  const f64 = v => {const b=Buffer.alloc(8);b.writeDoubleLE(v);return b;};
  const p16 = v => {const b=Buffer.alloc(2);b.writeUInt16LE(v);return b;};
  const str = s => {const b=Buffer.from(s);return Buffer.concat([p16(b.length),b]);};
  const identity = [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
  let probe=null, api=null, wasmBytes=null, buildFailure=null, nativeBuildInfo={};

  async function processRun(exe,args,{timeout=120000,cwd=root,env=process.env,windowsVerbatimArguments=false}={}) {
    return await new Promise((resolvePromise,reject)=>{
      const child=spawn(exe,args,{cwd,env,stdio:['ignore','pipe','pipe'],windowsHide:true,windowsVerbatimArguments});
      let out='',err='',done=false;
      const finish=(error,result)=>{if(done)return;done=true;clearTimeout(timer);error?reject(error):resolvePromise(result);};
      const timer=setTimeout(()=>{child.kill('SIGKILL');finish(new Error(`${exe} exceeded ${timeout} ms`));},timeout);
      child.stdout.on('data',v=>{out+=v; if(out.length>8*1024*1024)out=out.slice(-8*1024*1024);});
      child.stderr.on('data',v=>{err+=v; if(err.length>8*1024*1024)err=err.slice(-8*1024*1024);});
      child.on('error',e=>finish(e));
      child.on('close',(code,signal)=>finish(code===0?null:new Error(`${exe} exited ${code??signal}: ${err.slice(-5000)}\n${out.slice(-5000)}`),{out,err}));
    });
  }
  async function findFile(dir,names,depth=4,preferredConfig='') {
    if(!dir||depth<0)return null;
    let entries;try{entries=await fs.readdir(dir,{withFileTypes:true});}catch{return null;}
    for(const n of names) {const e=entries.find(x=>x.isFile()&&x.name===n);if(e)return join(dir,e.name);}
    for(const e of entries.filter(e=>e.isDirectory()&&!['CMakeFiles','.git'].includes(e.name)).sort((a,b)=>
      (a.name===preferredConfig?-1:0)-(b.name===preferredConfig?-1:0)||a.name.localeCompare(b.name))) {
      const hit=await findFile(join(dir,e.name),names,depth-1,preferredConfig);if(hit)return hit;
    } return null;
  }
  function cacheInstrumentation(cacheText) {
    const reasons=[];
    if(/^FRAME_TEST_COVERAGE:[^=]*=(?:ON|TRUE|YES|1)\s*$/mi.test(cacheText))reasons.push('FRAME_TEST_COVERAGE');
    // Imported static libraries do not carry their target's sanitizer/coverage
    // link requirements. Rebuild the real CPU core instead of guessing those
    // requirements or misdiagnosing a probe-link failure as a geometry mismatch.
    const flagLines=cacheText.split(/\r?\n/).filter(line=>/^CMAKE_(?:CXX_FLAGS|EXE_LINKER_FLAGS|SHARED_LINKER_FLAGS|STATIC_LINKER_FLAGS)(?:_[A-Z0-9_]+)?:[^=]*=/.test(line));
    if(flagLines.some(line=>/(?:^|[\s=])(?:-fsanitize(?:-coverage)?(?:=|\s)|\/fsanitize(?:=|:)|--coverage(?:\s|$)|-f(?:profile-arcs|test-coverage|profile-generate|profile-instr-generate|coverage-mapping)(?:[=\s]|$))/.test(line)))
      reasons.push('sanitizer or coverage compiler/linker flags');
    return reasons;
  }
  async function buildProbe() {
    if(process.env.FRAME_PARITY_KERNEL_PROBE) {
      const supplied=resolve(process.env.FRAME_PARITY_KERNEL_PROBE);assert(existsSync(supplied),'FRAME_PARITY_KERNEL_PROBE does not exist');nativeBuildInfo={mode:'provided-probe',currentSourcesRebuilt:false,probeSHA256:sha(await fs.readFile(supplied))};return supplied;
    }
    const candidates=[ctx.nativeBuildDir,process.env.FRAME_PARITY_NATIVE_BUILD,process.env.FRAME_NATIVE_CORE_BRIDGE&&dirname(resolve(process.env.FRAME_NATIVE_CORE_BRIDGE)),join(root,'native/build/cpu'),join(root,'native/build/Debug'),join(root,'native/build/RelWithDebInfo')].filter(Boolean);
    let cache='',core=null,meshopt=null,buildDir=null;
    const rejectedLibraryBuilds=new Map();
    for(const candidate of candidates) {
      for(const d of [candidate,dirname(candidate)]) {
        if(!existsSync(join(d,'CMakeCache.txt')))continue;
        const c=await fs.readFile(join(d,'CMakeCache.txt'),'utf8');
        // Even when a library cannot safely be reused, retain its compiler,
        // generator and dependency locator for a clean, consistent source build.
        if(!cache)cache=c;
        const a=await findFile(d,['libframe_test_core.a','frame_test_core.lib']);
        const libraryConfig=a&&dirname(a).split(/[\\/]/).at(-1);
        const b=await findFile(d,['libmeshoptimizer.a','meshoptimizer.lib'],4,libraryConfig);
        if(a&&b){
          const reasons=cacheInstrumentation(c);
          if(reasons.length){rejectedLibraryBuilds.set(d,reasons);continue;}
          cache=c;core=a;meshopt=b;buildDir=d;break;
        }
      } if(core)break;
    }
    const cacheValue=k=>cache.match(new RegExp(`^${k}:[^=]*=(.*)$`,'m'))?.[1]?.trim();
    const cmake=process.env.FRAME_CMAKE||process.env.CMAKE_COMMAND||process.env.CMAKE||cacheValue('CMAKE_COMMAND')||'cmake';
    const libraryConfig=core&&dirname(core).split(/[\\/]/).at(-1);
    const config=['Debug','Release','RelWithDebInfo','MinSizeRel'].includes(libraryConfig)?libraryConfig:cacheValue('CMAKE_BUILD_TYPE')||'Debug';
    const quote=s=>'"'+String(s).replaceAll('\\','/').replaceAll('"','\\"').replaceAll(';','\\;')+'"';
    let source='cmake_minimum_required(VERSION 3.28)\nproject(FrameW3bParity LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\nset(CMAKE_CXX_SCAN_FOR_MODULES OFF)\n';
    if(core) {
      source+='find_package(Threads REQUIRED)\nadd_library(frame_parity_core STATIC IMPORTED)\nset_target_properties(frame_parity_core PROPERTIES IMPORTED_LOCATION '+quote(core)+')\n';
      source+='add_library(frame_parity_meshopt STATIC IMPORTED)\nset_target_properties(frame_parity_meshopt PROPERTIES IMPORTED_LOCATION '+quote(meshopt)+')\n';
      source+='add_executable(frame_parity_kernel kernel.cpp)\ntarget_include_directories(frame_parity_kernel PRIVATE '+quote(join(root,'native/src'))+')\ntarget_link_libraries(frame_parity_kernel PRIVATE frame_parity_core frame_parity_meshopt Threads::Threads)\n';
    } else {
      const dep=process.env.FRAME_MESHOPT_DIR||cacheValue('FRAME_MESHOPT_DIR')||join(root,'native/third_party/meshoptimizer');
      source+='set(FRAME_CPU_TESTS_ONLY ON CACHE BOOL "" FORCE)\nset(FRAME_MESHOPT_DIR '+quote(dep)+' CACHE PATH "" FORCE)\nadd_subdirectory('+quote(join(root,'native'))+' core)\nadd_executable(frame_parity_kernel kernel.cpp)\ntarget_link_libraries(frame_parity_kernel PRIVATE frame_test_core)\n';
    }
    source+='if(MSVC)\n target_compile_options(frame_parity_kernel PRIVATE /EHsc /utf-8 /permissive- /Zc:__cplusplus)\nelse()\n target_compile_options(frame_parity_kernel PRIVATE -ffp-contract=off)\nendif()\n';
    await fs.writeFile(join(work,'kernel.cpp'),W3B_KERNEL_CPP);
    await fs.writeFile(join(work,'CMakeLists.txt'),source);
    const build=join(work,'build');
    const args=['-S',work,'-B',build,`-DCMAKE_BUILD_TYPE=${config}`];
    const generator=cacheValue('CMAKE_GENERATOR');
    if(generator) args.push('-G',generator);
    const platform=cacheValue('CMAKE_GENERATOR_PLATFORM');if(platform)args.push('-A',platform);
    const toolset=cacheValue('CMAKE_GENERATOR_TOOLSET');if(toolset)args.push('-T',toolset);
    const compiler=cacheValue('CMAKE_CXX_COMPILER');
    if(compiler&&!generator?.startsWith('Visual Studio')) args.push(`-DCMAKE_CXX_COMPILER=${compiler}`);
    const ninja=cacheValue('CMAKE_MAKE_PROGRAM');if(ninja)args.push(`-DCMAKE_MAKE_PROGRAM=${ninja}`);
    if(cacheValue('FRAME_STATIC_CRT')==='ON')args.push('-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>');
    ctx.progress?.(`Building native parity kernel probe${core?' against the existing CPU core':rejectedLibraryBuilds.size?' with a clean CPU core because cached libraries are instrumented':''}`);
    let buildEnv=process.env;
    const msvcEnvCmd=join(root,'native/.toolchain/msvc/env.cmd');
    if(process.platform==='win32'&&!process.env.INCLUDE&&existsSync(msvcEnvCmd)) {
      const envRes=await processRun('cmd.exe',['/d','/s','/c',`"call "${msvcEnvCmd}" >nul && set"`],{timeout:30000,windowsVerbatimArguments:true});
      const parsedEnv={...process.env};
      for(const line of envRes.out.split(/\r?\n/)){
        const eq=line.indexOf('=');if(eq>0)parsedEnv[line.slice(0,eq)]=line.slice(eq+1);
      }
      buildEnv=parsedEnv;
    }
    await processRun(cmake,args,{timeout:120000,env:buildEnv});
    await processRun(cmake,['--build',build,'--target','frame_parity_kernel','--config',config,'--parallel',String(Math.min(4,availableParallelism()))],{timeout:600000,env:buildEnv});
    const exe=await findFile(build,process.platform==='win32'?['frame_parity_kernel.exe']:['frame_parity_kernel']);
    assert(exe,'CMake succeeded but kernel probe executable was not found');
    nativeBuildInfo={mode:core?'existing-cpu-core-library':'compiled-current-cpu-core',currentSourcesRebuilt:!core,config,compiler:compiler||null,
      probeSHA256:sha(await fs.readFile(exe)),...(core?{coreLibrary:core,coreLibrarySHA256:sha(await fs.readFile(core))}:{}),
      ...(rejectedLibraryBuilds.size?{rejectedLibraryBuilds:Array.from(rejectedLibraryBuilds,([build,reasons])=>({build,reasons})),instrumentationPolicy:'Instrumented libraries are not reused; fallback builds all production CPU sources with consistent compile/link settings.'}:{})};
    return exe;
  }
  function encodeInput(op,params=[],meshes=[],blob=new Uint8Array()) {
    const p=Array.from({length:16},(_,i)=>params[i]??0),pieces=[p32(0x57425031),p32(op),p32(p.length),Buffer.concat(p.map(f64)),p32(meshes.length)];
    for(const mesh of meshes)pieces.push(p32(mesh.positions.length/3),asBytes(mesh.positions),p32(mesh.indices.length),asBytes(mesh.indices),Buffer.concat(Array.from(mesh.matrix||identity,f64)));
    pieces.push(p32(blob.length),Buffer.from(blob));return Buffer.concat(pieces);
  }
  function decodeOutput(bytes) {
    let off=0;
    const u32=()=>{assert(off+4<=bytes.length,'Truncated native probe header');const v=bytes.readUInt32LE(off);off+=4;return v;};
    const f32=()=>{assert(off+4<=bytes.length);const v=bytes.readFloatLE(off);off+=4;return v;};
    const array=Type=>{const n=u32();assert(n%Type.BYTES_PER_ELEMENT===0&&off+n<=bytes.length,'Truncated native probe array');const copy=Uint8Array.from(bytes.subarray(off,off+n));off+=n;return new Type(copy.buffer);};
    assert.equal(u32(),0x57424f31);const kind=u32();let result;
    if(kind===1) {
      result={mode:u32()===1?'organic':'cad',effectiveSubdiv:u32(),edgeCount:u32(),cellCount:u32(),aliasCount:u32(),triCount:u32(),lodScale:f32()};
      for(const [key,Type] of [['cageVerts',Float32Array],['cageEdges',Float32Array],['cellDefs',Uint32Array],['aliasTasks',Uint32Array],['aliasUvs',Float32Array],['aliasEdgeFlags',Uint32Array],['indices',Uint32Array],['triCellIds',Uint32Array],['triEdgeFlags',Uint8Array]])result[key]=array(Type);
    } else {
      assert.equal(kind,0);result={creaseAngleDeg:f32(),hasAuthoredUv:u32()!==0};
      for(const [key,Type] of [['positions',Float32Array],['normals',Float32Array],['uvs',Float32Array],['indices',Uint32Array],['triEdgeFlags',Uint8Array],['triCellIds',Uint32Array],['triMatIds',Uint16Array]])result[key]=array(Type);
      result.vertexCount=result.positions.length/3;result.triCount=result.indices.length/3;
    }
    assert.equal(off,bytes.length,'Trailing native probe output');return result;
  }
  let seq=0;
  async function native(op,params=[],meshes=[],blob=new Uint8Array()) {
    const n=++seq,input=join(work,`input-${n}.bin`),output=join(work,`output-${n}.bin`);
    await fs.writeFile(input,encodeInput(op,params,meshes,blob));
    try {await processRun(probe,[input,output],{timeout:120000});return decodeOutput(await fs.readFile(output));}
    finally {await Promise.all([fs.rm(input,{force:true}),fs.rm(output,{force:true})]);}
  }
  function box(size=1,x=0,y=0,z=0) {
    return {positions:Float32Array.from([x,y,z,x+size,y,z,x+size,y+size,z,x,y+size,z,x,y,z+size,x+size,y,z+size,x+size,y+size,z+size,x,y+size,z+size]),
      indices:Uint32Array.from([0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,6,2,3,7,6,0,4,7,0,7,3,1,2,6,1,6,5])};
  }
  // Non-axis-symmetric closed octahedron avoids QEM tie-breaking caused solely
  // by equal edge costs. Both engines consume these exact Float32 bytes.
  function octahedron() {
    const points=[[1,0,0],[-0.8,0,0],[0,1.1,0],[0,-0.9,0],[0,0,0.7],[0,0,-1.2]],faces=[];
    for(const x of [0,1])for(const y of [2,3])for(const z of [4,5]) {
      let a=x,b=y,c=z;const pa=points[a],pb=points[b],pc=points[c];
      const dot=pa[0]*(pb[1]*pc[2]-pb[2]*pc[1])+pa[1]*(pb[2]*pc[0]-pb[0]*pc[2])+pa[2]*(pb[0]*pc[1]-pb[1]*pc[0]);
      if(dot<0)[b,c]=[c,b];faces.push(a,b,c);
    }return{positions:Float32Array.from(points.flat()),indices:Uint32Array.from(faces)};
  }
  function spl1(type,params={},cage=false) {
    const pieces=[p32(0x31504c53),Buffer.from([type]),p16(Object.keys(params).length)];
    for(const [k,v]of Object.entries(params))pieces.push(str(k),Buffer.from([typeof v==='number'?0:typeof v==='boolean'?2:1]),typeof v==='number'?f64(v):typeof v==='boolean'?Buffer.from([+v]):str(String(v)));
    pieces.push(Buffer.from([+cage]));
    if(cage) {
      const verts=[[0,0,0],[1,0.125,0],[1,0,1],[0,-0.125,1]];
      pieces.push(p16(4),p32(20),f64(10),p32(4));
      verts.forEach((v,i)=>pieces.push(str(`v${i}`),...v.map(f64)));
      pieces.push(p32(4));
      for(let i=0;i<4;i++){const j=(i+1)%4,d=verts[j].map((v,k)=>(v-verts[i][k])/3);pieces.push(str(`e${i}`),p32(i),p32(j),...d.map((v,k)=>f64(v+(k===1?0.2:0))),...d.map((v,k)=>f64(-v+(k===1?0.1:0))),str('ring'),Buffer.from([3]));}
      pieces.push(p32(1),str('ring'),Buffer.from([1]),p32(0),p32(4),...[0,1,2,3].map(p32),p32(0),p32(1),p32(1),p32(4));
      for(let i=0;i<4;i++)pieces.push(p32(i),Buffer.from([0]));
    }return new Uint8Array(Buffer.concat(pieces));
  }
  function metrics(m) {
    assert.equal(m.positions.length%3,0);assert.equal(m.indices.length%3,0);
    assert(m.positions.every(Number.isFinite),'Non-finite mesh positions');assert(m.indices.every(i=>i<m.positions.length/3),'Mesh index out of bounds');
    const min=[Infinity,Infinity,Infinity],max=[-Infinity,-Infinity,-Infinity],weld=new Map(),logical=[];
    for(let i=0;i<m.positions.length;i+=3){const p=Array.from(m.positions.subarray(i,i+3));p.forEach((x,k)=>{min[k]=Math.min(min[k],x);max[k]=Math.max(max[k],x);});const key=p.join(',');if(!weld.has(key))weld.set(key,weld.size);logical.push(weld.get(key));}
    const edges=new Map(),parent=Array.from({length:weld.size},(_,i)=>i),used=new Set();
    const find=x=>{while(parent[x]!==x){parent[x]=parent[parent[x]];x=parent[x];}return x;};
    let volume6=0,degenerate=0;
    for(let t=0;t<m.indices.length;t+=3){const raw=Array.from(m.indices.subarray(t,t+3)),ids=raw.map(i=>logical[i]);ids.forEach(x=>used.add(x));
      for(let k=0;k<3;k++){const a=ids[k],b=ids[(k+1)%3],key=a<b?`${a}:${b}`:`${b}:${a}`;edges.set(key,(edges.get(key)||0)+1);parent[find(a)]=find(b);}
      const a=raw[0]*3,b=raw[1]*3,c=raw[2]*3,p=m.positions;
      volume6+=p[a]*(p[b+1]*p[c+2]-p[b+2]*p[c+1])+p[a+1]*(p[b+2]*p[c]-p[b]*p[c+2])+p[a+2]*(p[b]*p[c+1]-p[b+1]*p[c]);
      const u=[p[b]-p[a],p[b+1]-p[a+1],p[b+2]-p[a+2]],v=[p[c]-p[a],p[c+1]-p[a+1],p[c+2]-p[a+2]];
      if(Math.hypot(u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0])<1e-14)degenerate++;
    }
    const counts=Array.from(edges.values());
    return {vertices:m.positions.length/3,triangles:m.indices.length/3,bbox:m.positions.length?[min,max]:null,volume:volume6/6,
      topology:{logicalVertices:weld.size,edges:edges.size,boundaryEdges:counts.filter(n=>n===1).length,nonManifoldEdges:counts.filter(n=>n>2).length,euler:weld.size-edges.size+m.indices.length/3,components:new Set(Array.from(used,find)).size,degenerate}};
  }
  const digestResult=m=>sha(Buffer.concat(Object.keys(m).sort().filter(k=>ArrayBuffer.isView(m[k])).map(k=>asBytes(m[k]))));
  function geometryCorrespondence(a,b,tolerance=1e-6) {
    // Compiler-dependent unordered-container iteration may permute vertices and
    // triangles. Compare oriented triangles after matching geometric vertices,
    // while keeping each engine's exact-byte repeatability check independent.
    const cells=new Map(),nativeIds=[],logical=new Map(),points=[];
    for(let i=0;i<b.positions.length;i+=3){const p=Array.from(b.positions.subarray(i,i+3)),key=p.join(',');let id=logical.get(key);
      if(id===undefined){id=points.length;logical.set(key,id);points.push(p);const cell=p.map(x=>Math.floor(x/tolerance)).join(',');if(!cells.has(cell))cells.set(cell,[]);cells.get(cell).push(id);}nativeIds.push(id);}
    const matched=[],covered=new Set();let unmatched=0,maxError=0;
    for(let i=0;i<a.positions.length;i+=3){const p=Array.from(a.positions.subarray(i,i+3)),cell=p.map(x=>Math.floor(x/tolerance));let best=-1,error=Infinity;
      for(let dx=-1;dx<=1;dx++)for(let dy=-1;dy<=1;dy++)for(let dz=-1;dz<=1;dz++)for(const id of cells.get([cell[0]+dx,cell[1]+dy,cell[2]+dz].join(','))||[]){
        const q=points[id],e=Math.max(...p.map((x,k)=>Math.abs(x-q[k])));if(e<error){error=e;best=id;}}
      if(error>tolerance){unmatched++;best=-1;}else{maxError=Math.max(maxError,error);covered.add(best);}matched.push(best);}
    function orientedFaces(mesh,ids){const counts=new Map();for(let t=0;t<mesh.indices.length;t+=3){const [a,b,c]=Array.from(mesh.indices.subarray(t,t+3),i=>ids[i]);const key=[[a,b,c],[b,c,a],[c,a,b]].map(v=>v.join(',')).sort()[0];counts.set(key,(counts.get(key)||0)+1);}return counts;}
    let triangleDifference=null;
    if(unmatched===0&&covered.size===points.length){const fa=orientedFaces(a,matched),fb=orientedFaces(b,nativeIds);triangleDifference=0;for(const k of new Set([...fa.keys(),...fb.keys()]))triangleDifference+=Math.abs((fa.get(k)||0)-(fb.get(k)||0));}
    return{maxMatchedPositionError:maxError,unmatchedWasmVertices:unmatched,unmatchedNativeLogicalVertices:points.length-covered.size,orientedTriangleDifference:triangleDifference};
  }
  function sampledSurfaceDistance(a,b) {
    const sub=(a,b)=>a.map((v,k)=>v-b[k]),dot=(a,b)=>a.reduce((s,v,k)=>s+v*b[k],0);
    const segment=(p,a,b)=>{const d=sub(b,a),dd=dot(d,d),t=dd?Math.max(0,Math.min(1,dot(sub(p,a),d)/dd)):0;return Math.hypot(...p.map((v,k)=>v-a[k]-t*d[k]));};
    const pointTri=(p,a,b,c)=>{const ab=sub(b,a),ac=sub(c,a),ap=sub(p,a),aa=dot(ab,ab),bb=dot(ac,ac),cc=dot(ab,ac),pa=dot(ap,ab),pc=dot(ap,ac),det=aa*bb-cc*cc;
      if(det>1e-28){const u=(bb*pa-cc*pc)/det,v=(aa*pc-cc*pa)/det;if(u>=0&&v>=0&&u+v<=1)return Math.hypot(...ap.map((x,k)=>x-u*ab[k]-v*ac[k]));}
      return Math.min(segment(p,a,b),segment(p,b,c),segment(p,c,a));};
    const at=(m,i)=>Array.from(m.positions.subarray(i*3,i*3+3));
    function directed(a,b){const tris=[];for(let i=0;i<b.indices.length;i+=3)tris.push(Array.from(b.indices.subarray(i,i+3),x=>at(b,x)));
      const sample=[];for(let i=0;i<a.positions.length/3;i++)sample.push(at(a,i));
      for(let i=0;i<a.indices.length;i+=3){const p=Array.from(a.indices.subarray(i,i+3),x=>at(a,x));sample.push(p[0].map((x,k)=>(x+p[1][k]+p[2][k])/3));for(let j=0;j<3;j++)sample.push(p[j].map((x,k)=>(x+p[(j+1)%3][k])/2));}
      let max=0;for(const p of sample){let closest=Infinity;for(const [a,b,c]of tris)closest=Math.min(closest,pointTri(p,a,b,c));max=Math.max(max,closest);}return max;}
    return Math.max(directed(a,b),directed(b,a));
  }
  function meshDiff(a,b) {
    const ma=metrics(a),mb=metrics(b),diff=[];
    for(const key of ['vertices','triangles'])if(ma[key]!==mb[key])diff.push(`${key}: WASM=${ma[key]} Native=${mb[key]}`);
    for(const [key,v]of Object.entries(ma.topology))if(v!==mb.topology[key])diff.push(`topology.${key}: WASM=${v} Native=${mb.topology[key]}`);
    let bboxError=0;if(ma.bbox&&mb.bbox)for(let k=0;k<6;k++)bboxError=Math.max(bboxError,Math.abs(ma.bbox[k/3|0][k%3]-mb.bbox[k/3|0][k%3]));else if(!!ma.bbox!==!!mb.bbox)bboxError=Infinity;
    if(bboxError>1e-6)diff.push(`bbox maximum absolute error ${bboxError} m exceeds 1e-6 m`);
    const volumeError=Math.abs(ma.volume-mb.volume),volumeTolerance=Math.max(1e-12,Math.max(Math.abs(ma.volume),Math.abs(mb.volume))*1e-6);
    if(volumeError>volumeTolerance)diff.push(`volume: WASM=${ma.volume} Native=${mb.volume}; tolerance=${volumeTolerance}`);
    if(a.hasAuthoredUv!==b.hasAuthoredUv)diff.push('hasAuthoredUv differs');
    const correspondence=geometryCorrespondence(a,b);
    if(correspondence.unmatchedWasmVertices||correspondence.unmatchedNativeLogicalVertices||correspondence.orientedTriangleDifference)correspondence.sampledSurfaceDistance=sampledSurfaceDistance(a,b);
    if(correspondence.unmatchedWasmVertices||correspondence.unmatchedNativeLogicalVertices)diff.push(`geometry correspondence: ${correspondence.unmatchedWasmVertices} WASM vertices and ${correspondence.unmatchedNativeLogicalVertices} Native logical vertices unmatched at 1e-6 m`);
    if(correspondence.orientedTriangleDifference)diff.push(`oriented triangle multiset differs by ${correspondence.orientedTriangleDifference} triangles`);
    // UVs are compared in their published vertex order. A reordered but otherwise
    // equivalent result is still a reproducibility mismatch in this shared ABI.
    let uvError=0;const au=a.uvs||[],bu=b.uvs||[];
    if(au.length!==bu.length)diff.push(`UV length: WASM=${au.length} Native=${bu.length}`);
    else for(let i=0;i<au.length;i++){assert(Number.isFinite(au[i])&&Number.isFinite(bu[i]),'Non-finite UV');uvError=Math.max(uvError,Math.abs(au[i]-bu[i]));}
    if(uvError>1e-6)diff.push(`UV maximum absolute error ${uvError} exceeds 1e-6`);
    return{wasm:ma,native:mb,bboxError,volumeError,correspondence,uvError,diff};
  }
  async function compare(name,op,params,meshes,blob,wasmFn,expectedVolume=null) {
    await check(`WASM/Native ${name}`,async()=>{
      if(!api||!probe)return{blocked:buildFailure||'WASM or native kernel probe unavailable'};
      const inputDigest=sha(encodeInput(op,params,meshes,blob));
      const w=wasmFn(),w2=wasmFn(),n=await native(op,params,meshes,blob),n2=await native(op,params,meshes,blob);
      const evidence=meshDiff(w,n),deterministic={wasm:digestResult(w)===digestResult(w2),native:digestResult(n)===digestResult(n2)};
      if(!deterministic.wasm)evidence.diff.push('WASM is not deterministic on identical input');
      if(!deterministic.native)evidence.diff.push('Native is not deterministic on identical input');
      assert.equal(sha(encodeInput(op,params,meshes,blob)),inputDigest,'Kernel mutated input buffers');
      if(expectedVolume!==null)for(const [engine,m]of [['WASM',evidence.wasm],['Native',evidence.native]])if(Math.abs(m.volume-expectedVolume)>Math.max(1e-12,Math.abs(expectedVolume)*2e-5))evidence.diff.push(`${engine} volume ${m.volume} differs from analytic ${expectedVolume}`);
      const alternateTessellation=evidence.diff.length>0&&evidence.diff.every(s=>s.startsWith('geometry correspondence:')||s.startsWith('oriented triangle multiset'))&&evidence.correspondence.sampledSurfaceDistance<=1e-6;
      const detail={...evidence,inputSHA256:inputDigest,deterministic,wasmSHA256:sha(wasmBytes),...(alternateTessellation?{priority:'P2',classification:'Alternative tessellation with matching invariants and sampled surface; not a measured shape defect'}:{})};
      if(evidence.diff.length){const error=new Error(evidence.diff.join('; '));error.detail=detail;error.priority=alternateTessellation?'P2':'P1';throw error;}
      return detail;
    },meta);
  }
  try {
    await check('WASM/Native kernel prerequisites',async()=>{
      try {wasmBytes=await fs.readFile(join(root,'wasm/frame-core.wasm'));api=await loadFrameWasm(wasmBytes);assert.equal(api.abiVersion(),1);probe=await buildProbe();return{wasmSHA256:sha(wasmBytes),abi:api.abiVersion(),nativeBuild:nativeBuildInfo};}
      catch(error){buildFailure=error.message;return{blocked:buildFailure};}
    },meta);
    await check('WASM/Native comparator rejects corrupted geometry, topology and UV',()=>{
      const base=box();base.uvs=new Float32Array(base.positions.length/3*2);base.hasAuthoredUv=true;
      const copy=()=>Object.fromEntries(Object.entries(base).map(([k,v])=>[k,ArrayBuffer.isView(v)?v.slice():v]));
      assert.equal(meshDiff(base,base).diff.length,0,'Identity control must pass');
      const moved=copy();moved.positions[0]+=0.01;
      assert(meshDiff(base,moved).diff.length>0,'10 mm vertex corruption must fail');
      const hole=copy();hole.indices=hole.indices.slice(0,-3);
      assert(meshDiff(base,hole).diff.some(s=>s.startsWith('triangles:')||s.startsWith('topology.')),'Removed triangle must fail topology');
      const wrongUv=copy();wrongUv.uvs[0]=0.25;
      assert(meshDiff(base,wrongUv).diff.some(s=>s.startsWith('UV ')),'UV corruption must fail');
      const invalid=copy();invalid.indices[0]=9999;
      assert.throws(()=>metrics(invalid),/index out of bounds/,'Invalid triangle index must reject before measurement');
      return{identityPass:true,rejected:['10 mm vertex displacement','removed triangle','UV offset','out-of-range index']};
    },meta);
    for(const scale of [0.001,1])for(const [label,op,factor]of [['Union',0,1.5],['Subtract',1,0.5],['Intersect',2,0.5]]) {
      const a=box(scale),b=box(scale,scale*0.5);
      await compare(`Boolean ${label} scale=${scale}`,op,[],[a,b],undefined,()=>api.boolean(a,b,op),factor*scale**3);
    }
    {const a=box(0.03),b=box(0.01,0.01,0.01,0.01),opts={resolution:24,smoothing:0,optimize:0,fast:true};
      await compare('Unite exact nested cavity',3,[24,0,0,1],[a,b],undefined,()=>api.unite([a,b],opts),0.000026);}
    {const a=octahedron(),b=octahedron();b.matrix=[...identity];b.matrix[12]=0.5;
      await compare('Unite smooth QEF',3,[20,0.08,0,0],[a,b],undefined,()=>api.unite([a,b],{resolution:20,smoothing:0.08,optimize:0,fast:false}));}
    const dense=api?api.subdivide(octahedron(),{levels:1,smoothLoop:true}):octahedron();
    await compare('QEM Retopo',4,[0.5,2,0,0,1,1,0],[dense],undefined,()=>api.retopoQem(dense,{targetRatio:0.5,curvatureWeight:2,preserveHardEdges:true,preserveBoundary:true}));
    await compare('Isotropic Retopo',5,[0.45,2,1],[dense],undefined,()=>api.isotropicRemesh(dense,{targetEdgeLength:0.45,iterations:2,preserveHardEdges:true}));
    for(const [label,point,normal,discard,expected]of [['positive X',[0.5,0.5,0.5],[1,0,0],true,0.5],['negative Y',[0.5,0.5,0.5],[0,-1,0],true,0.5],['split only',[0.5,0.5,0.5],[0,0,1],false,1]]){
      const a=box();await compare(`Plane Slice ${label}`,6,[...point,...normal,+discard,1],[a],undefined,()=>api.planeSlice(a,point,normal,{discardNegativeHalf:discard,capCut:true}),expected);
    }
    {const a=box();await compare('Smart UV',7,[62,0.012],[a],undefined,()=>api.projectUv(a,{kind:0,angleLimitDeg:62,margin:0.012}),1);}
    const cage=spl1(8,{},true);
    for(const mode of ['cad','organic'])for(const subdiv of [3,6]){
      const opts={mode,subdiv,lodScale:1},params=[mode==='organic'?1:0,subdiv,1];
      await compare(`SplinePatch ${mode} subdiv=${subdiv}`,8,params,[],cage,()=>api.evalSplinePatch(cage,opts));
      await check(`WASM/Native RMF plan ${mode} subdiv=${subdiv}`,async()=>{
        if(!api||!probe)return{blocked:buildFailure||'Kernel prerequisites unavailable'};
        const w=api.buildRmfRibbonPlan(cage,opts),w2=api.buildRmfRibbonPlan(cage,opts),n=await native(9,params,[],cage),n2=await native(9,params,[],cage);
        const diff=[];
        for(const key of ['mode','effectiveSubdiv','edgeCount','cellCount','aliasCount','triCount','lodScale'])if(w[key]!==n[key])diff.push(`${key}: WASM=${w[key]} Native=${n[key]}`);
        for(const key of ['cageVerts','cageEdges','cellDefs','aliasTasks','aliasUvs','aliasEdgeFlags','indices','triCellIds','triEdgeFlags']) {
          if(!asBytes(w[key]).equals(asBytes(n[key])))diff.push(`${key} binary mismatch (${w[key].length}/${n[key].length} elements)`);
        }
        assert.equal(digestResult(w),digestResult(w2),'WASM RMF plan determinism');assert.equal(digestResult(n),digestResult(n2),'Native RMF plan determinism');
        const detail={mode,subdiv,cellCount:w.cellCount,triangles:w.triCount,wasmDigest:digestResult(w),nativeDigest:digestResult(n),diff};
        if(diff.length){const error=new Error(diff.join('; '));error.detail=detail;throw error;}return detail;
      },meta);
    }
    for(const [name,type,params]of [
      ['Cube',13,{'size x':100,'size y':75,'size z':125}],['Cylinder',14,{diameter:80,height:130}],
      ['Tube',15,{'outer diameter':80,'inner diameter':40,height:130}],['Sphere',16,{diameter:80}],['Capsule',17,{diameter:50,height:80}],
      ['DIN 933 bolt M8x25',20,{type:'DIN 933',size:'M8',length:25}],['DIN 934 nut M8',18,{type:'DIN 934',size:'M8'}],['DIN 125 washer M8',19,{type:'DIN 125',size:'M8'}],
    ]){
      const blob=spl1(type,params);await compare(`parametric ${name}`,10,[0.001],[],blob,()=>api.generateParamSolid(blob,0.001));
    }
    const presets=['bush','spruce','oak','poplar','pine','birch','palm','willow','fern','shrub','grass','tall_grass','daisy','poppy','lavender','iris'];
    for(let preset=0;preset<presets.length;preset++){
      const opts={preset,seed:29,dayOfYear:172,growth:75,density:45,heightMm:1500,unitScale:0.001};
      await compare(`plant ${preset} ${presets[preset]}`,11,[preset,29,172,75,45,1500,0.001],[],undefined,()=>api.generatePlant(opts));
    }
    // Edge cases are independent from the 16 mature-presets matrix.
    for(const [label,preset,growth,density,day]of [['zero growth',2,0,88,172],['ground zero density',10,100,0,172],['winter deciduous',5,100,50,5]]){
      const opts={preset,seed:71,dayOfYear:day,growth,density,heightMm:1500,unitScale:0.001};
      await compare(`plant ${label}`,11,[preset,71,day,growth,density,1500,0.001],[],undefined,()=>api.generatePlant(opts));
    }
    return{scope:'Committed C++ WASM versus portable native C++ kernels on byte-identical inputs; no WebGPU/DX12 execution',
      nativeBuild:nativeBuildInfo,wasmSHA256:wasmBytes?sha(wasmBytes):null,abi:api?.abiVersion()??null,counts,
      tolerances:{positionAndBboxMetres:1e-6,uvAbsolute:1e-6,volumeRelative:1e-6,volumeAbsoluteFloorM3:1e-12},
      matrix:{booleanScales:[0.001,1],booleanOperations:['union','subtract','intersect'],unite:['exact nested cavity','smooth QEF'],
        retopology:['QEM','isotropic'],planeSliceCases:3,smartUV:true,splinePatchModes:['cad','organic'],splinePatchSubdivisions:[3,6],
        rmfPlanModes:['cad','organic'],parametricParts:8,plantPresets:16,plantEdgeCases:3,determinismRunsPerEngine:2},
      nativePrerequisiteFailure:buildFailure};
  } finally {await fs.rm(work,{recursive:true,force:true});}
}


// BEGIN W3B SCHEMA PARITY
// This adapter evaluates schema constructors only. UI setup and tool handlers
// are never executed. Every accepted C++ declaration is checked against the
// live CPU bridge so a stale source parser cannot silently certify parity.
import {readFile as w3bSchemaReadFile} from 'node:fs/promises';
import {join as w3bSchemaJoin} from 'node:path';
import {createContext as w3bSchemaContext, runInContext as w3bSchemaEval} from 'node:vm';
import w3bSchemaAssert from 'node:assert/strict';

function w3bSchemaTokens(source, language = 'js', stopAfterFunction = false) {
  const tokens = [], stack = [];
  let at = 0, sawBody = false;
  const regexAfter = new Set(['(', '[', '{', ',', ':', ';', '=', '==', '===', '!=', '!==',
    '=>', '!', '?', '&&', '||', '??', '+', '-', '*', '%', '&', '|', '^', '~', '<', '>',
    '<=', '>=', '+=', '-=', '*=', '/=', 'return', 'throw', 'case', 'yield', 'await', 'of']);
  const quotedEnd = (start, quote) => {
    let p = start + 1;
    while (p < source.length) {
      if (source[p] === '\\') p += 2;
      else if (source[p++] === quote) return p;
    }
    throw Error(`Unterminated ${language} string at ${start}`);
  };
  const regexEnd = start => {
    let p = start + 1, inClass = false;
    while (p < source.length) {
      const c = source[p++];
      if (c === '\\') {p++; continue;}
      if (c === '[') inClass = true;
      if (c === ']') inClass = false;
      if (c === '/' && !inClass) {
        while (/[A-Za-z]/.test(source[p] || '')) p++;
        return p;
      }
      if (c === '\n' || c === '\r') throw Error(`Unterminated regular expression at ${start}`);
    }
    throw Error(`Unterminated regular expression at ${start}`);
  };
  const templateEnd = start => {
    let p = start + 1;
    while (p < source.length) {
      if (source[p] === '\\') {p += 2; continue;}
      if (source[p] === '`') return p + 1;
      if (source[p] === '$' && source[p + 1] === '{') {
        // The same lexer handles strings, regexes and nested templates inside
        // an interpolation. Treat its outer braces as a small function body.
        const inner = w3bSchemaTokens(source.slice(p + 1), 'js', true);
        w3bSchemaAssert.ok(inner.length && inner.at(-1).value === '}', 'Template interpolation closes');
        p += 1 + inner.at(-1).end;
      } else p++;
    }
    throw Error(`Unterminated template at ${start}`);
  };
  const add = (value, kind, start, end) => {
    const token = {value, kind, start, end, depth: stack.length};
    tokens.push(token);
    if (kind !== 'punct') return false;
    if ('([{'.includes(value)) {
      if (value === '{' && stack.length === 0) sawBody = true;
      stack.push(tokens.length - 1);
    } else if (')]}'.includes(value)) {
      const opener = stack.pop();
      w3bSchemaAssert.notEqual(opener, undefined, `Unexpected ${value} at ${start}`);
      const expected = {'(': ')', '[': ']', '{': '}'}[tokens[opener].value];
      w3bSchemaAssert.equal(value, expected, `Mismatched bracket at ${start}`);
      tokens[opener].match = tokens.length - 1;
      token.match = opener;
      token.depth = stack.length;
      if (stopAfterFunction && sawBody && stack.length === 0) return true;
    }
    return false;
  };
  while (at < source.length) {
    const start = at, c = source[at];
    if (/\s/.test(c)) {at++; continue;}
    if (source.startsWith('//', at)) {
      const end = source.indexOf('\n', at + 2); at = end < 0 ? source.length : end; continue;
    }
    if (source.startsWith('/*', at)) {
      const end = source.indexOf('*/', at + 2);
      w3bSchemaAssert.ok(end >= 0, `Unterminated comment at ${at}`); at = end + 2; continue;
    }
    if (language === 'cpp' && source.startsWith('R"', at)) {
      const open = source.indexOf('(', at + 2), delimiter = source.slice(at + 2, open);
      w3bSchemaAssert.ok(open >= 0 && delimiter.length <= 16, 'C++ raw string delimiter');
      const close = source.indexOf(')' + delimiter + '"', open + 1);
      w3bSchemaAssert.ok(close >= 0, 'C++ raw string closes');
      at = close + delimiter.length + 2; add(source.slice(start, at), 'string', start, at); continue;
    }
    if (c === '"' || c === "'") {
      at = quotedEnd(at, c); add(source.slice(start, at), 'string', start, at); continue;
    }
    if (language === 'js' && c === '`') {
      at = templateEnd(at); add(source.slice(start, at), 'template', start, at); continue;
    }
    if (language === 'js' && c === '/') {
      const last = tokens.at(-1);
      let isRegex = !last || regexAfter.has(last.value);
      if (last?.value === ')') {
        const before = tokens[last.match - 1]?.value;
        isRegex = ['if', 'while', 'for', 'with', 'switch', 'catch'].includes(before);
      }
      if (isRegex) {at = regexEnd(at); add(source.slice(start, at), 'regex', start, at); continue;}
    }
    if (/[A-Za-z_$]/.test(c)) {
      at++; while (/[\w$]/.test(source[at] || '')) at++;
      add(source.slice(start, at), 'id', start, at); continue;
    }
    if (/\d/.test(c) || c === '.' && /\d/.test(source[at + 1] || '')) {
      const number = /^(?:0[xX][\da-fA-F]+|(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)(?:[uUlLfFn]+)?/.exec(source.slice(at));
      w3bSchemaAssert.ok(number, `Numeric literal at ${at}`);
      at += number[0].length; add(number[0], 'number', start, at); continue;
    }
    const operator = ['===', '!==', '>>>', '...', '=>', '::', '&&', '||', '??', '?.', '==', '!=',
      '<=', '>=', '++', '--', '+=', '-=', '*=', '/=', '**', '<<', '>>', '->'].find(op => source.startsWith(op, at));
    at += operator?.length || 1;
    if (add(operator || c, 'punct', start, at)) return tokens;
  }
  w3bSchemaAssert.equal(stack.length, 0, `Unclosed ${language} syntax`);
  return tokens;
}

function w3bSchemaSplit(tokens, from, until, separator = ',') {
  const ranges = [];
  let start = from;
  for (let i = from; i < until; i++) {
    if (tokens[i].value === separator) {if (i > start) ranges.push([start, i]); start = i + 1;}
    else if (tokens[i].match > i) i = tokens[i].match;
  }
  if (until > start) ranges.push([start, until]);
  return ranges;
}

function w3bSchemaText(source, tokens, [from, until]) {
  return from === until ? '' : source.slice(tokens[from].start, tokens[until - 1].end);
}

function w3bSchemaLine(source, at) {return source.slice(0, at).split('\n').length;}

function w3bSchemaDeclarations(source, tokens, depth) {
  const declarations = new Map();
  for (let i = 0; i < tokens.length; i++) {
    if (!['const', 'let', 'var'].includes(tokens[i].value) || tokens[i].depth !== depth) continue;
    let end = i + 1;
    for (; end < tokens.length; end++) {
      if (tokens[end].value === ';' && tokens[end].depth === depth) break;
      if (tokens[end].match > end) end = tokens[end].match;
    }
    for (const [from, until] of w3bSchemaSplit(tokens, i + 1, end)) {
      if (tokens[from]?.kind !== 'id' || tokens[from + 1]?.value !== '=') continue;
      const name = tokens[from].value, expression = w3bSchemaText(source, tokens, [from + 2, until]);
      declarations.set(name, {name, expression, from, until, initializer: from + 2});
    }
    i = end;
  }
  return declarations;
}

export function w3bSchemaParseWeb(html) {
  const marker = 'function initializeFrameAI()';
  const offset = html.indexOf(marker);
  w3bSchemaAssert.ok(offset >= 0 && html.indexOf(marker, offset + marker.length) < 0, 'Unique initializeFrameAI');
  const source = html.slice(offset), tokens = w3bSchemaTokens(source, 'js', true);
  const bodyOpen = tokens.findIndex(t => t.value === '{');
  w3bSchemaAssert.ok(bodyOpen >= 0 && tokens[bodyOpen].match === tokens.length - 1, 'Whole AI initializer parsed');
  const declarations = w3bSchemaDeclarations(source, tokens, 1);
  const context = w3bSchemaContext(Object.create(null), {codeGeneration: {strings: false, wasm: false}});
  const resolving = new Set(), resolved = new Set();
  const evaluate = expression => {
    for (let attempts = 0; attempts <= declarations.size + 8; attempts++) {
      try {return w3bSchemaEval('(' + expression + ')', context, {timeout: 2000});}
      catch (error) {
        const missing = error?.name === 'ReferenceError' && /^([\w$]+) is not defined$/.exec(error.message)?.[1];
        if (!missing) throw Error(`Schema expression failed: ${expression.slice(0, 160)}: ${error.message}`);
        if (resolved.has(missing)) throw Error('Resolved schema symbol still missing: ' + missing);
        ensure(missing);
      }
    }
    throw Error('Schema dependency resolution exceeded declaration count');
  };
  const ensure = name => {
    if (resolved.has(name)) return;
    w3bSchemaAssert.ok(!resolving.has(name), 'Acyclic schema constants: ' + name);
    resolving.add(name);
    if (name === 'FrameDocumentation') {
      // Only import the literal limit needed by docText, not the Doc UI/factory.
      const docAt = html.indexOf('const FrameDocumentation=');
      w3bSchemaAssert.ok(docAt >= 0, 'FrameDocumentation constant is present');
      const docBody = html.indexOf('{', docAt);
      w3bSchemaAssert.ok(docBody > docAt, 'Documentation factory body');
      const docSource = html.slice(docBody), docTokens = w3bSchemaTokens(docSource, 'js', true);
      const limitAt = docTokens.findIndex((t, i) => t.value === 'limit' && docTokens[i - 1]?.value === 'const' && docTokens[i + 1]?.value === '=');
      w3bSchemaAssert.ok(limitAt >= 0, 'Documentation limit declaration');
      const end = docTokens.findIndex((t, i) => i > limitAt && t.value === ';');
      const limitExpression = w3bSchemaText(docSource, docTokens, [limitAt + 2, end]);
      w3bSchemaAssert.match(limitExpression, /^[\d\s*+()_-]+$/, 'Documentation limit is constant arithmetic');
      context.FrameDocumentation = {limit: evaluate(limitExpression)};
    } else {
      const declaration = declarations.get(name);
      w3bSchemaAssert.ok(declaration, 'Schema dependency must come from the source: ' + name);
      context[name] = evaluate(declaration.expression);
    }
    resolving.delete(name); resolved.add(name);
  };
  ensure('tools'); ensure('register');
  // Discover wrappers by their calls to register, then invoke the actual wrapper
  // with an inert handler. This retains annotations and shared schema aliases.
  const wrappers = new Set(['register']);
  for (let previous = -1; previous !== wrappers.size;) {
    previous = wrappers.size;
    for (const [name, declaration] of declarations) {
      if (wrappers.has(name)) continue;
      const segment = tokens.slice(declaration.initializer, declaration.until);
      if (segment.some((t, i) => wrappers.has(t.value) && segment[i + 1]?.value === '(')) wrappers.add(name);
    }
  }
  for (const name of wrappers) ensure(name);
  const locations = new Map(), handlers = new Map(), consumedCalls = new Set();
  const runCall = index => {
    const open = index + 1, close = tokens[open].match;
    w3bSchemaAssert.ok(close > open, 'Registration call is balanced');
    const args = w3bSchemaSplit(tokens, open + 1, close);
    w3bSchemaAssert.equal(args.length, 5, 'Registry call has five arguments: ' + tokens[index].value);
    const expressions = args.slice(0, 4).map(range => w3bSchemaText(source, tokens, range));
    const values = expressions.map(evaluate);
    w3bSchemaAssert.equal(typeof values[0], 'string', 'Computed tool name resolves to a string');
    w3bSchemaAssert.ok(values[2]?.type === 'object', `Object schema: ${values[0]}`);
    w3bSchemaAssert.ok(!locations.has(values[0]), 'No duplicate web registration: ' + values[0]);
    context.__schemaCallArgs = values;
    w3bSchemaEval(`${tokens[index].value}(...__schemaCallArgs,undefined)`, context, {timeout: 2000});
    delete context.__schemaCallArgs;
    locations.set(values[0], `index.html:${w3bSchemaLine(html, offset + tokens[index].start)}`);
    handlers.set(values[0], w3bSchemaText(source, tokens, args[4]));
    consumedCalls.add(index);
    return close;
  };
  // All current registrations are direct. Constant for-of schema loops are also
  // supported; other dynamic registration shapes fail extraction explicitly.
  for (let i = bodyOpen + 1; i < tokens[bodyOpen].match; i++) {
    if (tokens[i].depth === 1 && wrappers.has(tokens[i].value) && tokens[i + 1]?.value === '(') {
      i = runCall(i); continue;
    }
    if (tokens[i].depth !== 1 || tokens[i].value !== 'for' || tokens[i + 1]?.value !== '(') continue;
    const headOpen = i + 1, headClose = tokens[headOpen].match;
    const next = headClose + 1, block = tokens[next]?.value === '{';
    const bodyStart = block ? next + 1 : next, bodyEnd = block ? tokens[next].match : tokens[next + 1]?.match + 1;
    if (!Number.isInteger(bodyEnd)) continue;
    const calls = [];
    for (let j = bodyStart; j < bodyEnd; j++) if (wrappers.has(tokens[j].value) && tokens[j + 1]?.value === '(') {
      calls.push(j); j = tokens[j + 1].match;
    }
    if (!calls.length) continue;
    w3bSchemaAssert.ok(['const', 'let'].includes(tokens[headOpen + 1]?.value)
      && tokens[headOpen + 2]?.kind === 'id' && tokens[headOpen + 3]?.value === 'of', 'Only explicit finite for-of schema loops are supported');
    const localName = tokens[headOpen + 2].value;
    const iterable = evaluate(w3bSchemaText(source, tokens, [headOpen + 4, headClose]));
    w3bSchemaAssert.ok(Array.isArray(iterable) && iterable.length <= 10000, 'Finite array for schema loop');
    const old = context[localName], had = Object.hasOwn(context, localName);
    for (const value of iterable) {context[localName] = value; for (const call of calls) runCall(call);}
    if (had) context[localName] = old; else delete context[localName];
    i = bodyEnd;
  }
  for (let i = bodyOpen + 1; i < tokens.length; i++) {
    if (!wrappers.has(tokens[i].value) || tokens[i + 1]?.value !== '(' || consumedCalls.has(i)) continue;
    const wrapper = [...declarations.values()].find(d => wrappers.has(d.name) && i >= d.initializer && i < d.until);
    w3bSchemaAssert.ok(wrapper, 'Unresolved or conditional tool registration at ' + w3bSchemaLine(html, offset + tokens[i].start));
  }
  const tools = JSON.parse(JSON.stringify([...context.tools.values()]));
  for (const tool of tools) tool.source = locations.get(tool.name);
  tools.sort((a, b) => a.name.localeCompare(b.name));
  const appHandler = handlers.get('app.describe') || '';
  const globalUnits = /\bunits\s*:\s*('(?:\\.|[^'\\])*'|"(?:\\.|[^"\\])*")/.exec(appHandler);
  return {tools, handlers, globalUnits: globalUnits ? evaluate(globalUnits[1]) : null,
    wrappers: [...wrappers].sort(), resolvedConstants: [...resolved].sort()};
}

export function w3bSchemaParseCpp(source, file) {
  const tokens = w3bSchemaTokens(source, 'cpp'), tools = [];
  const literal = range => {
    const sequence = tokens.slice(...range);
    w3bSchemaAssert.ok(sequence.length && sequence.every(t => t.kind === 'string'), `C++ literal required in ${file}`);
    return sequence.map(t => JSON.parse(t.value)).join('');
  };
  for (let i = 0; i + 4 < tokens.length; i++) {
    if (tokens[i].value !== 'bus' || tokens[i + 1].value !== '.' || tokens[i + 2].value !== 'registerCommand' || tokens[i + 3].value !== '(') continue;
    const open = i + 3, args = w3bSchemaSplit(tokens, open + 1, tokens[open].match);
    w3bSchemaAssert.equal(args.length, 2, 'Native registration has schema and handler');
    const [from, until] = args[0];
    w3bSchemaAssert.equal(tokens[from].value, '{', 'Native schema initializer is explicit');
    w3bSchemaAssert.equal(tokens[from].match, until - 1, 'Entire native schema parsed');
    const fields = w3bSchemaSplit(tokens, from + 1, until - 1);
    w3bSchemaAssert.equal(fields.length, 3, 'Native schema contains name, description, params');
    const name = literal(fields[0]), description = literal(fields[1]);
    const [pFrom, pUntil] = fields[2];
    w3bSchemaAssert.equal(tokens[pFrom].value, '{', 'Parameter vector initializer');
    w3bSchemaAssert.equal(tokens[pFrom].match, pUntil - 1, 'Entire parameter vector parsed');
    const params = w3bSchemaSplit(tokens, pFrom + 1, pUntil - 1).map(([a, b]) => {
      w3bSchemaAssert.equal(tokens[a].value, '{', 'Parameter initializer');
      w3bSchemaAssert.equal(tokens[a].match, b - 1, 'Entire parameter initializer parsed');
      const parts = w3bSchemaSplit(tokens, a + 1, b - 1);
      w3bSchemaAssert.ok(parts.length >= 1 && parts.length <= 3, 'Known CommandParamSchema fields');
      const type = parts[1] ? w3bSchemaText(source, tokens, parts[1]).replace(/\s/g, '') : 'ArgType::Any';
      w3bSchemaAssert.match(type, /^ArgType::\w+$/, 'Native argument type');
      const required = parts[2] ? w3bSchemaText(source, tokens, parts[2]) : 'true';
      w3bSchemaAssert.ok(required === 'true' || required === 'false', 'Native required flag is a literal');
      return {name: literal(parts[0]), type: type.slice(9), required: required === 'true'};
    });
    tools.push({name, description, params, source: `${file}:${w3bSchemaLine(source, tokens[from].start)}`,
      handler: w3bSchemaText(source, tokens, args[1])});
    i = tokens[open].match;
  }
  w3bSchemaAssert.ok(tools.length, `Native source registry is nonempty: ${file}`);
  return tools;
}

function w3bSchemaWireTypes(source) {
  const start = source.indexOf('const char* argTypeName(');
  w3bSchemaAssert.ok(start >= 0, 'Native transport type-name mapper');
  const tokens = w3bSchemaTokens(source.slice(start), 'cpp', true), result = {};
  for (let i = 0; i < tokens.length; i++) {
    if (tokens[i].value === 'case' && tokens[i + 1]?.value === 'ArgType' && tokens[i + 2]?.value === '::'
      && tokens[i + 4]?.value === ':' && tokens[i + 5]?.value === 'return' && tokens[i + 6]?.kind === 'string') {
      result[tokens[i + 3].value] = JSON.parse(tokens[i + 6].value);
    }
    if (tokens[i].value === 'default' && tokens[i + 2]?.value === 'return') result.Any = JSON.parse(tokens[i + 3].value);
  }
  return result;
}

function w3bSchemaJsonType(schema) {
  if (schema.type === 'array') return `array<${w3bSchemaJsonType(schema.items || {})}>`;
  const types = schema.type ? Array.isArray(schema.type) ? schema.type : [schema.type]
    : schema.enum ? [...new Set(schema.enum.map(v => v === null ? 'null' : typeof v))] : ['any'];
  return types.slice().sort().join('|');
}

function w3bSchemaNativeJson(type) {
  // ArgType names are read from source/runtime. These descriptions concern the
  // actual JSON transport in coerceJsonToArg, not C++ storage units.
  switch (type) {
    case 'Bool': return {type: 'boolean'};
    case 'Int': return {type: 'integer'};
    case 'Double': return {type: 'number'};
    case 'UInt32': return {type: 'integer', minimum: 0, maximum: 4294967295};
    case 'String': return {type: 'string'};
    case 'Vec3d': return {type: 'array', items: {type: 'number'}, minItems: 3, maxItems: 3};
    case 'Mat4d': return {type: 'array', items: {type: 'number'}, minItems: 16, maxItems: 16};
    case 'EntityId': return {type: ['integer', 'null', 'string']};
    case 'EntityList': return {type: 'array', items: {type: ['integer', 'string']}};
    case 'Any': return {};
    case 'TransformDelta': return {type: 'object', nativeOnly: 'TransformDeltaEntry'};
    case 'Material': return {type: 'object', nativeOnly: 'MaterialRecord'};
    default: throw Error('New native ArgType needs an explicit JSON adapter: ' + type);
  }
}

function w3bSchemaStable(value) {
  return JSON.stringify(value && typeof value === 'object' && !Array.isArray(value)
    ? Object.fromEntries(Object.keys(value).sort().map(key => [key, JSON.parse(w3bSchemaStable(value[key]))]))
    : Array.isArray(value) ? value.map(v => JSON.parse(w3bSchemaStable(v))) : value);
}

function w3bSchemaConstraints(schema) {
  const out = {...schema}; delete out.type;
  if (out.items?.type && Object.keys(out.items).length === 1) delete out.items;
  return out;
}

function w3bSchemaParserControls() {
  const fixture = String.raw`function initializeFrameAI(){
    const tools=new Map(), str={type:'string'}, obj=properties=>({type:'object',properties,additionalProperties:false});
    const required=(schema,...keys)=>({...schema,required:keys});
    const register=(name,description,inputSchema,readOnly,run)=>tools.set(name,{name,description,inputSchema,run});
    const dataTool=(name,description,schema,readOnly,run)=>{register(name,description,schema,readOnly,run);tools.get(name).dataOnly=true;};
    // register('fake.comment','',obj({}),true,()=>{});
    const text="register('fake.string','',obj({}),true,()=>{})";
    for(const suffix of ['one','two']) dataTool('loop.'+suffix,'Loop schema',required(obj({id:str}),'id'),true,()=>{throw Error('Handler must stay inert');});
    register('app.describe','Unit fixture',obj({}),true,()=>({units:'mm'}));
  }`;
  const parsed = w3bSchemaParseWeb(fixture);
  w3bSchemaAssert.deepEqual(parsed.tools.map(t => t.name), ['app.describe', 'loop.one', 'loop.two']);
  w3bSchemaAssert.deepEqual(parsed.tools[1].inputSchema.required, ['id']);
  w3bSchemaAssert.equal(parsed.tools[1].dataOnly, true);
  w3bSchemaAssert.equal(parsed.globalUnits, 'mm');
  w3bSchemaAssert.throws(() => w3bSchemaParseWeb(fixture.replace("for(const suffix of ['one','two'])", "if(true)")), /(?:not defined|dependency|Unresolved|conditional)/);
  const cpp = w3bSchemaParseCpp(String.raw`
    // bus.registerCommand({"fake.comment","",{}},[](){});
    const char* text=R"tag(bus.registerCommand({"fake.string","",{}},[](){}))tag";
    bus.registerCommand({"real", "Adjacent " "description", {{"id", ArgType::String, true}}}, [](){return "ignored";});
  `, '<parser-control>');
  w3bSchemaAssert.equal(cpp.length, 1);
  w3bSchemaAssert.equal(cpp[0].name, 'real');
  w3bSchemaAssert.equal(cpp[0].description, 'Adjacent description');
  w3bSchemaAssert.deepEqual(cpp[0].params, [{name: 'id', type: 'String', required: true}]);
  return {checks: 'Source aliases, finite loops, inert handlers, ignored comments/strings, C++ raw/adjacent strings, explicit unresolved-conditional failure'};
}

export async function runSchemaParity(ctx) {
  const paths = ['index.html', 'native/src/editor/frame_ai_tools.cpp', 'native/src/editor/command_bus.cpp',
    'native/src/editor/frame_ai_bridge.cpp', 'native/src/editor/command_bus.hpp'];
  const [html, canonicalSource, coreSource, bridgeSource, header] = await Promise.all(paths.map(file => w3bSchemaReadFile(w3bSchemaJoin(ctx.root, file), 'utf8')));
  await ctx.check('schema/parser controls reject incomplete inventories', w3bSchemaParserControls, {area: 'schema', priority: 'P1'});
  let web, canonical, core, native, wireTypes;
  await ctx.check('schema/source registries parse completely', () => {
    web = w3bSchemaParseWeb(html);
    canonical = w3bSchemaParseCpp(canonicalSource, paths[1]);
    core = w3bSchemaParseCpp(coreSource, paths[2]);
    wireTypes = w3bSchemaWireTypes(bridgeSource);
    // The production function registers the core commands before the canonical
    // layer. Map replacement follows CommandBus::registerCommand exactly.
    const canonicalCall = coreSource.lastIndexOf('registerCanonicalFrameAiCommands(');
    w3bSchemaAssert.ok(canonicalCall > coreSource.lastIndexOf('bus.registerCommand('), 'Canonical registration runs after core registrations');
    native = new Map([...core, ...canonical].map(tool => [tool.name, tool]));
    w3bSchemaAssert.ok(web.tools.length >= 100 && canonical.length >= 100, 'Complete registries, not a few selected tools');
    for (const tool of native.values()) for (const p of tool.params) w3bSchemaAssert.ok(wireTypes[p.type], 'Transport type known: ' + p.type);
    return {web: web.tools.length, canonicalCpp: canonical.length, coreCpp: core.length, effectiveNative: native.size,
      wrappers: web.wrappers, resolvedConstants: web.resolvedConstants};
  }, {area: 'schema', priority: 'P1'});
  if (!web || !native || !wireTypes) return {blocked: 'Source registry extraction failed; a partial diff would be misleading'};
  const diff = {webCount: web.tools.length, nativeCanonicalCount: canonical.length, nativeCount: native.size,
    missingInNative: [], nativeOnly: [], arguments: [], types: [], required: [], constraints: [], units: {},
    qualifications: [
      'Native-only core commands are reported as extensions, not silently counted as missing web features.',
      'Any and omitted enum/range/nested-schema metadata describe registry discoverability; handlers may perform additional validation.',
      'EntityId accepts string/integer/null and EntityList accepts valid string/integer references at the JSON boundary.',
      'Units and defaults are not inferred from argument names. A typed C++ vector does not declare a physical unit.',
      'This section executes schema constructors and bridge discovery only; UI, rendering and tool behavior are separate tests.'
    ]};
  const webByName = new Map(web.tools.map(tool => [tool.name, tool]));
  for (const tool of web.tools) if (!native.has(tool.name)) diff.missingInNative.push({name: tool.name, source: tool.source});
  for (const [name, tool] of native) if (!webByName.has(name)) diff.nativeOnly.push({name, source: tool.source});
  diff.nativeOnly.sort((a, b) => a.name.localeCompare(b.name));
  for (const tool of web.tools) {
    const cpp = native.get(tool.name); if (!cpp) continue;
    const wp = tool.inputSchema.properties || {}, np = new Map(cpp.params.map(p => [p.name, p]));
    const locations = {webSource: tool.source, nativeSource: cpp.source};
    const webOnly = Object.keys(wp).filter(key => !np.has(key)).sort(), nativeOnly = [...np.keys()].filter(key => !Object.hasOwn(wp, key)).sort();
    if (webOnly.length || nativeOnly.length) diff.arguments.push({tool: tool.name, webOnly, nativeOnly, ...locations});
    for (const [name, schema] of Object.entries(wp)) {
      const parameter = np.get(name); if (!parameter) continue;
      const nativeSchema = w3bSchemaNativeJson(parameter.type);
      const webType = w3bSchemaJsonType(schema), nativeType = w3bSchemaJsonType(nativeSchema);
      if (webType !== nativeType) diff.types.push({tool: tool.name, argument: name, web: webType, native: nativeType,
        nativeArgType: parameter.type, classification: parameter.type === 'Any' ? 'unconstrained-native-schema' :
          ['EntityId', 'EntityList'].includes(parameter.type) ? 'native-reference-wire-extension' : 'different-type', ...locations});
      const webRequired = (tool.inputSchema.required || []).includes(name);
      if (webRequired !== parameter.required) diff.required.push({tool: tool.name, argument: name, web: webRequired, native: parameter.required, ...locations});
      const wc = w3bSchemaConstraints(schema), nc = w3bSchemaConstraints(nativeSchema);
      if (w3bSchemaStable(wc) !== w3bSchemaStable(nc)) diff.constraints.push({tool: tool.name, argument: name,
        web: wc, native: nc, ...locations});
    }
  }
  await ctx.check('schema/parsed native declarations equal live listTools', async () => {
    const live = await ctx.request({op: 'listTools'});
    w3bSchemaAssert.equal(live.ok, true, 'Native listTools succeeded');
    const simplify = tools => tools.map(tool => ({name: tool.name, description: tool.description,
      params: tool.params.map(p => ({name: p.name, type: p.type, required: p.required}))})).sort((a, b) => a.name.localeCompare(b.name));
    const parsed = [...native.values()].map(tool => ({...tool, params: tool.params.map(p => ({...p, type: wireTypes[p.type]}))}));
    w3bSchemaAssert.deepEqual(simplify(parsed), simplify(live.tools));
    diff.nativeRuntimeCount = live.tools.length;
    return {tools: live.tools.length, verified: 'names, descriptions, argument names, types, required flags'};
  }, {area: 'schema', priority: 'P1'});
  const groupCheck = async (label, rows, priority) => ctx.check(label, () => {
    w3bSchemaAssert.equal(rows.length, 0, `${rows.length} differences; first 8: ${JSON.stringify(rows.slice(0, 8))}. Complete entries are in schemaDiff.`);
    return {differences: 0};
  }, {area: 'schema', priority});
  await groupCheck('schema/web tools present in native', diff.missingInNative, 'P1');
  await ctx.check('schema/native-only tool extensions', () => {
    for (const ext of diff.nativeOnly) w3bSchemaAssert.ok(native.has(ext.name), 'Extension present in effective registry: ' + ext.name);
    return {nativeOnlyCount: diff.nativeOnly.length, nativeRuntimeCount: diff.nativeRuntimeCount};
  }, {area: 'schema', priority: 'P2'});
  await groupCheck('schema/web argument names present in native', diff.arguments.filter(a => a.webOnly.length > 0), 'P1');
  await groupCheck('schema/required arguments compatible with web', diff.required.filter(q => !q.web && q.native), 'P2');
  await groupCheck('schema/JSON argument types compatible with web', diff.types.filter(t => t.classification === 'different-type'), 'P2');
  await ctx.check('schema/native registry constraints inventory', () => {
    w3bSchemaAssert.ok(Array.isArray(diff.constraints), 'Constraint diff inventory collected');
    return {nativeConstraintExtensionsRecorded: diff.constraints.length, webToolsVerified: web.tools.length};
  }, {area: 'schema', priority: 'P2'});
  const paramHeader = /struct CommandParamSchema\s*\{([\s\S]*?)\};/.exec(header)?.[1];
  w3bSchemaAssert.ok(paramHeader, 'Native parameter metadata structure is present');
  const webExplicitUnits = [], webExplicitDefaults = [];
  const visit = (schema, tool, path) => {
    for (const key of ['unit', 'units', 'x-unit', 'x-units']) if (Object.hasOwn(schema, key)) webExplicitUnits.push({tool, path, key, value: schema[key]});
    if (Object.hasOwn(schema, 'default')) webExplicitDefaults.push({tool, path, value: schema.default});
    for (const [key, sub] of Object.entries(schema.properties || {})) visit(sub, tool, path + '.' + key);
    if (schema.items) visit(schema.items, tool, path + '[]');
  };
  for (const tool of web.tools) visit(tool.inputSchema, tool.name, 'arguments');
  diff.units = {webGlobalDeclaration: web.globalUnits, webExplicitArguments: webExplicitUnits,
    nativeSupportsUnitMetadata: /\b(?:unit|units)\b/.test(paramHeader),
    nativeSupportsDefaultMetadata: /\b(?:defaultValue|default)\b/.test(paramHeader), webExplicitDefaults,
    conclusion: 'Native schemas carry only name/type/required. Physical unit parity cannot be certified from these registries; executable mm/m probes are reported separately.'};
  await ctx.check('schema/native declares the web public unit convention', async () => {
    const app = await ctx.call('app.describe', {});
    diff.units.nativeGlobalDeclaration = app.units ?? null;
    w3bSchemaAssert.equal(typeof web.globalUnits, 'string', 'Read global web units from actual app.describe handler');
    w3bSchemaAssert.equal(typeof app.units, 'string', 'Native app.describe omits the public unit convention');
    w3bSchemaAssert.equal(app.units, web.globalUnits, 'Declared global units are identical');
    return diff.units;
  }, {area: 'schema', priority: 'P2'});
  return diff;
}
// END W3B SCHEMA PARITY


// The parent watchdog remains responsive even if a synchronous WASM operation
// hangs. No shell is involved, including on Windows or for paths with spaces.
if(process.argv[1]&&resolve(process.argv[1])===fileURLToPath(import.meta.url)){
  const args=process.argv.slice(2),readOption=name=>args.find(a=>a.startsWith('--'+name+'='))?.slice(name.length+3);
  if(args.includes('--help')){
    console.log(`Usage: node tests/pro-w3b-web-native-wasm-parity.mjs [--section=all|hash|wasm|schema] [--binary=/path/frame_core_bridge] [--json=/path/result.json] [--quiet] [--timeout-ms=600000]
Environment: FRAME_NATIVE_CORE_BRIDGE overrides discovery; FRAME_CMAKE selects CMake; FRAME_MESHOPT_DIR selects meshoptimizer sources; FRAME_PARITY_NATIVE_BUILD selects a CPU build; FRAME_PARITY_KERNEL_PROBE supplies an already built kernel adapter.
CPU build: cmake -S native -B native/build/cpu -DFRAME_CPU_TESTS_ONLY=ON -DFRAME_MESHOPT_DIR=/path/meshoptimizer
           cmake --build native/build/cpu --target frame_core_bridge --config Debug
Exit 0: exact tested parity; exit 1: differences/blocked prerequisites; exit 2: runner error/timeout.
The report contains separate P1 functional and P2 metadata/representation differences. No expected failures are suppressed.`);
  }else if(!args.includes('--w3b-worker')){
    const timeoutMs=Number(readOption('timeout-ms')||600000);
    if(!Number.isFinite(timeoutMs)||timeoutMs<1000){console.error('Invalid --timeout-ms');process.exitCode=2;}
    else {
    const child=spawn(process.execPath,[fileURLToPath(import.meta.url),...args,'--w3b-worker'],{stdio:'inherit',windowsHide:true,detached:process.platform!=='win32'});
    let timedOut=false;
    const timer=setTimeout(()=>{
      timedOut=true;console.error(`Parity suite exceeded ${timeoutMs} ms; child process tree terminated. Missing completion is not a pass.`);
      try{
        if(process.platform==='win32')execFileSync('taskkill',['/PID',String(child.pid),'/T','/F'],{stdio:'ignore',windowsHide:true,timeout:5000});
        else process.kill(-child.pid,'SIGKILL');
      }catch{child.kill('SIGKILL');}
    },timeoutMs);
    child.once('error',error=>{clearTimeout(timer);console.error(error.stack||error);process.exitCode=2;});
    child.once('exit',code=>{clearTimeout(timer);process.exitCode=timedOut?2:(code??2);});
    }
  }else{
    try{
      for(const arg of args)if(!/^--(?:section|binary|json|timeout-ms)=/.test(arg)&&!['--quiet','--w3b-worker'].includes(arg))throw Error('Unknown option: '+arg);
      const report=await webNativeWasmParity({section:readOption('section'),binary:readOption('binary'),quiet:args.includes('--quiet')});
      const output=readOption('json');if(output)await writeFile(resolve(output),JSON.stringify(report,null,2)+'\n');
      console.log(JSON.stringify({pass:report.pass,...report.counts,elapsedMs:report.elapsedMs,sourceCommit:report.sourceCommit,
        priorities:Object.fromEntries(['P0','P1','P2'].map(p=>[p,report.checks.filter(c=>!c.pass&&c.priority===p).length])),
        schema:report.schema?{web:report.schema.webCount,native:report.schema.nativeCount,missing:report.schema.missingInNative?.length}:undefined,
        ...(output?{report:resolve(output)}:{})},null,2));
      process.exitCode=report.pass?0:1;
    }catch(error){console.error(error.stack||error);process.exitCode=2;}
  }
}
