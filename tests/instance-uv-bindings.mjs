// Native-owner resolution and exact GPU copy commands; no hardware GPU executed.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {extractBetween} from './source-extract.mjs';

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
