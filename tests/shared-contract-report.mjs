import {readFile,readdir,mkdir,writeFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {resolve,relative} from 'node:path';
import {fileURLToPath} from 'node:url';

export const repoRoot=resolve(fileURLToPath(new URL('../',import.meta.url)));
export const option=(name,fallback)=>process.argv.find(a=>a.startsWith('--'+name+'='))?.slice(name.length+3)??fallback;
export const errorInfo=error=>({message:error?.message||String(error),code:error?.code,stack:error?.stack});
// Only an identified missing environment is BLOCKED. Application startup,
// source reads, imports and adapter-introspection bugs remain real failures.
export function webFailureStatus(error,{suiteStarted=false}={}){
  if(suiteStarted)return 'FAIL';
  const missingBrowser=/^(?:browserType\.launch: )?Executable doesn't exist at [^\r\n]+/.test(error?.message||'');
  return error?.code==='HARDWARE_UNAVAILABLE'||missingBrowser?'BLOCKED':'FAIL';
}
export function nativeFailureStatus(error,{phase}={}){
  return phase==='binary-check'&&error?.code==='ENOENT'||phase==='environment-check'&&error?.code==='HARDWARE_UNAVAILABLE'?'BLOCKED':'FAIL';
}
async function sourceFiles(directory){
  const entries=await readdir(directory,{withFileTypes:true}),out=[];
  for(const entry of entries){
    const path=resolve(directory,entry.name);
    if(entry.isDirectory())out.push(...await sourceFiles(path));
    else if(/\.(cpp|hpp|h)$/.test(entry.name))out.push(path);
  }
  return out.sort();
}
export async function sourceIdentity({native=false,executable}={}){
  const files=['index.html','wasm/frame-core.wasm','tests/shared-contract-suite.mjs','tests/shared-contract-report.mjs','tests/native-bridge.mjs','tests/native-shared.mjs','tests/web-shared.mjs','tests/suite.js','tests/features-suite.js','tests/view-suite.js'];
  if(native)files.push('native/tests/frame_core_bridge.cpp',...(await sourceFiles(resolve(repoRoot,'native/src'))).map(p=>relative(repoRoot,p)));
  else files.push('tools/browser.mjs');
  if(executable)files.push(resolve(executable));
  const result={};
  for(const path of files)result[path]=createHash('sha256').update(await readFile(resolve(repoRoot,path))).digest('hex');
  return result;
}
export async function saveReport(report,defaultName){
  const destination=resolve(repoRoot,option('report','tests/results/'+defaultName));
  await mkdir(resolve(destination,'..'),{recursive:true});
  await writeFile(destination,JSON.stringify(report,null,2)+'\n');
  console.log(JSON.stringify({report:relative(repoRoot,destination),status:report.status,passed:report.shared?.passed,failed:report.shared?.failed,assertions:report.shared?.assertions,legacy:report.legacy?.status,blocked:report.error?.message},null,2));
}
