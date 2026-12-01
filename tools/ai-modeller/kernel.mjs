import {readFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {resolve} from 'node:path';
import {createSplineNormalBuilder} from './normals.mjs';

export const DEFAULT_FRAME_SOURCE=fileURLToPath(new URL('../../index.html',import.meta.url));

// Execute the application's own isolated numeric kernel. Never launch its DOM,
// workers or WebGPU runtime, and never maintain a second spline implementation.
export async function loadKernel(frameSource=DEFAULT_FRAME_SOURCE){
  const path=resolve(frameSource),html=await readFile(path,'utf8');
  const match=html.match(/<script id="frame-spline-kernel"[^>]*>([\s\S]*?)<\/script>/);
  if(!match)throw Error('The selected Frame source has no frame-spline-kernel block.');
  const K=Function('"use strict";return ('+match[1]+');')()();
  for(const name of ['createSplineData','addSplineVertex','addSplineSegment','buildSplineSurface','validateSpline'])
    if(typeof K[name]!=='function')throw Error('Incompatible Frame kernel: missing '+name);
  const approximation=html.match(/^const approximation = (.+);$/m)?.[1];
  if(!approximation)throw Error('Frame primitive defaults declaration changed.');
  const defaults={};
  for(const type of ['cube','cylinder','tube','sphere','capsule','square','circle','polyhedron','helix']){
    const row=html.split('\n').find(line=>line.startsWith('  '+type+':['));
    if(!row)throw Error('Missing native defaults for '+type);
    defaults[type]=Function('const approximation='+approximation+';return ('+row.trim().slice(type.length+1).replace(/,$/,'')+')[2];')();
  }
  Object.defineProperty(K,'modellerPrimitiveDefaults',{value:defaults});
  Object.defineProperty(K,'modellerBuildSplineSurface',{value:createSplineNormalBuilder(K,html)});
  return {K,html,frameSource:path,sourceSHA256:createHash('sha256').update(html).digest('hex')};
}

export function canonicalCage(cage){
  const data=structuredClone(cage);
  // Frame saves source geometry, not transient generator/filled-cell plans.
  // Preview must use the same geometric resolver that a reopened HASH uses.
  delete data.sourceCells;
  data.version=2;
  return data;
}

export function triples(values){
  const out=[];for(let i=0;i<values.length;i+=3)out.push([values[i],values[i+1],values[i+2]]);
  return out;
}

export function sha256(value){
  return createHash('sha256').update(typeof value==='string'?value:stringifyExact(value)).digest('hex');
}

export function stringifyExact(value,space){
  if(typeof JSON.rawJSON!=='function')throw Error('Use Node.js 22 or newer (exact signed-zero JSON is required).');
  return JSON.stringify(value,(_key,v)=>{
    if(typeof v==='number'&&!Number.isFinite(v))throw Error('Cannot save a nonfinite numeric value.');
    return Object.is(v,-0)?JSON.rawJSON('-0'):v;
  },space);
}
