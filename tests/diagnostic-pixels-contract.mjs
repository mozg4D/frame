import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import {resolve} from 'node:path';
import {createHash} from 'node:crypto';
import {DIAGNOSTIC_PIXEL_LIMIT,readDiagnosticPixels} from './diagnostic-pixels.mjs';
import {extractStatement} from './source-extract.mjs';

const sha=b=>createHash('sha256').update(b).digest('hex');
export async function diagnosticPixelsContractChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');
 const checks=[],timings=[];
 const check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 const registration=extractStatement(html,"register('diagnostics.pixels'");
 const match=registration.match(/points\s*:\s*array\s*\(\s*\{\s*\.\.\.\s*array\s*\(\s*num\s*,\s*2\s*\)\s*,\s*minItems\s*:\s*2\s*\}\s*,\s*(\d+)\s*\)/);
 assert.ok(match,'diagnostics.pixels points limit missing');
 const apiLimit=Number(match[1]);
 const bind=limit=>assert.equal(limit,apiLimit,'Test helper must match the actual shipped diagnostics.pixels maximum');
 await check('Batch maximum is bound to unchanged native schema maximum 64',()=>{bind(DIAGNOSTIC_PIXEL_LIMIT);assert.equal(apiLimit,64);for(const limit of [65,128,153])assert.throws(()=>bind(limit));});
 const mock=(limit=apiLimit)=>{const calls=[];let active=0,peak=0;return {calls,peak:()=>peak,async call(name,args){assert.equal(name,'diagnostics.pixels');assert.ok(args.points.length<=limit,'Request exceeds actual native pixel schema');active++;peak=Math.max(peak,active);calls.push(args);await Promise.resolve();active--;return {colors:args.points.map(p=>[p[0],p[1],17,255])};}};};
 await check('Empty, boundary, 153-point and large reads preserve exact order/options without mutating input',async()=>{for(const count of [0,1,25,48,64,65,128,153,257,4096]){const m=mock(),points=Array.from({length:count},(_,i)=>[i,-i]),before=JSON.stringify(points),r=await readDiagnosticPixels(m.call.bind(m),points,{presentation:true});assert.deepEqual(r.colors,points.map(p=>[p[0],p[1],17,255]));assert.equal(JSON.stringify(points),before);assert.ok(m.calls.every(c=>c.points.length>0&&c.points.length<=64&&c.presentation===true));assert.equal(m.calls.length,Math.ceil(count/64));assert.ok(m.peak()<=1);if(count===153)assert.deepEqual(m.calls.map(c=>c.points.length),[64,64,25]);}});
 await check('Direct oversized >64 request is rejected by the native schema mock',async()=>{const m=mock(),points=Array.from({length:153},(_,i)=>[i,0]);await assert.rejects(m.call('diagnostics.pixels',{points}),/exceeds actual native pixel schema/);});
 await check('Incomplete/missing response rejects instead of silently shortening a mask',async()=>{for(const result of [{colors:[]},{colors:null},{}])await assert.rejects(readDiagnosticPixels(async()=>result,[[1,2]]),/incomplete batch/);});
 await check('A failed second batch prevents a partial success and stops later requests',async()=>{let calls=0;await assert.rejects(readDiagnosticPixels(async(_,{points})=>{if(++calls===2)throw Error('deliberate second-batch failure');return {colors:points.map(()=>[0,0,0,255])};},Array.from({length:153},(_,i)=>[i,0])),/deliberate/);assert.equal(calls,2);});
 await check('1000 complete 153-point mock reads stay within 500 ms CPU budget',async()=>{const points=Array.from({length:153},(_,i)=>[i,0]),call=async(_,{points})=>({colors:points.map(p=>[p[0],0,0,255])}),start=performance.now();for(let i=0;i<1000;i++)assert.equal((await readDiagnosticPixels(call,points)).colors.length,153);const ms=performance.now()-start;timings.push({name:'1000 complete 153-point mock reads',ms,budgetMs:500});assert.ok(ms<500);});
 return {pass:true,checks,timings,apiLimit,indexSHA256:sha(html),native:false};
}
if(process.argv[1]&&resolve(process.argv[1])===fileURLToPath(import.meta.url)){const i=process.argv.indexOf('--runtime'),html=i<0?undefined:await readFile(process.argv[i+1],'utf8');console.log(JSON.stringify(await diagnosticPixelsContractChecks(html),null,2));}
