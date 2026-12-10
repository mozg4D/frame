// CPU-only assembly of the actual native cage shader helper. No Playwright or GPU execution.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {splineCageShaderSource} from './spline-depth.mjs';
import {extractFunction} from './source-extract.mjs';

export async function splineShaderSourceContractChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');
 const checks=[],timings=[],check=async(name,fn)=>{try{await fn();checks.push({name,pass:true});}catch(error){checks.push({name,pass:false,error:error.stack});}};
 let code;
 await check('Actual builder emits complete reviewed shader with no unresolved template expressions',async()=>{code=await splineCageShaderSource(html);assert.ok(code.includes('fn frameCameraRelative('));assert.ok(code.includes('@vertex fn line('));assert.ok(code.includes('@vertex fn point('));assert.ok(!code.includes('${'));});
 await check('Raw template extraction retains unresolved helper and differs from assembled shader',async()=>{const body=extractFunction(html,'ensureSplinePipelines'),raw=body.match(/code\s*:\s*`([\s\S]*?)`/)[1];assert.ok(raw.includes('${CAMERA_RELATIVE_WGSL}'));assert.notEqual(raw,code);});
 await check('Missing and mutated reviewed helper fail before native compilation',async()=>{const missing=html.replace(/const\s+CAMERA_RELATIVE_WGSL\s*=\s*`[\s\S]*?`;/,'');assert.notEqual(missing,html);await assert.rejects(()=>splineCageShaderSource(missing),/Missing reviewed camera helper/);const mutated=html.replace('relative[3].z=rotation[3].z-3.2;','relative[3].z=rotation[3].z-3.1;');assert.notEqual(mutated,html);await assert.rejects(()=>splineCageShaderSource(mutated),/differs from reviewed source/);});
 await check('Escaped unresolved helper interpolation fails instead of reaching a relaxed compile check',async()=>{const body=extractFunction(html,'ensureSplinePipelines'),escaped=body.replace('${CAMERA_RELATIVE_WGSL}','\\${CAMERA_RELATIVE_WGSL}');assert.notEqual(body,escaped);await assert.rejects(()=>splineCageShaderSource(html.replace(body,escaped)),/Unresolved cage shader interpolation/);});
 await check('Current runtime builder body is authoritative, not a hand-copied substitute shader',async()=>{const witness='// SOURCE_ASSEMBLY_WITNESS\n',changed=html.replace('@vertex fn line(',witness+'@vertex fn line(');assert.notEqual(changed,html);assert.ok((await splineCageShaderSource(changed)).includes(witness));assert.ok(!code.includes(witness));});
 await check('Ten completed actual-builder assemblies fit 250ms CPU budget',async()=>{const start=performance.now();for(let i=0;i<10;i++)await splineCageShaderSource(html);const ms=performance.now()-start;timings.push({name:'Ten actual cage shader source assemblies',ms,budgetMs:250});assert.ok(ms<250);});
 return {pass:checks.every(c=>c.pass),checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),assembledShaderSHA256:code&&createHash('sha256').update(code).digest('hex'),native:false};
}
if(process.argv[1]===fileURLToPath(import.meta.url)){const r=await splineShaderSourceContractChecks();console.log(JSON.stringify(r,null,2));process.exitCode=r.pass?0:1;}
