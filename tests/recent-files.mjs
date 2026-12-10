import assert from 'node:assert/strict';
import vm from 'node:vm';
import {readFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import {extractBetween,extractFunction} from './source-extract.mjs';

export async function recentFileChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
 const code=extractBetween(html,'async function forgetSceneFile(',"FrameViewWindows.onWindow('dragover'");
 const errFn=extractFunction(code,'fileOperationError');
 const checks=[];
 const test=async(name,run)=>{await run();checks.push({name,pass:true});};
 function fixture(){const status={hidden:true},c={File,Blob,Error,DOMException,recentFilesReady:Promise.resolve(),recentFileNames:[],recentSceneFiles:new Map(),recentFileCompanions:new Map(),sceneFileHandle:null,window:{frameEngine:{loadFile:async()=>{}}},$:()=>status,frameNativeFileTask:async f=>f(),frameSetSceneFileName:()=>{},persistRecentFiles:async()=>{c.persisted=c.recentFileNames.slice();},fileOperationError:e=>c.errors.push(e),errors:[]};vm.createContext(c);vm.runInContext(code.replace(errFn,''),c);c.add=(source)=>{c.recentFileNames.unshift(source.name);c.recentSceneFiles.set(source.name,source);c.recentFileCompanions.set(source.name,[new File(['resource'],'buffer.bin')]);return source;};return c;}
 for(const phase of ['read','import','status','permission'])await test('Recent '+phase+' failure removes only its descriptor and companion',async()=>{const c=fixture(),a=c.add({name:'bad.hash',getFile:async()=>{if(phase==='read')throw Error('gone');return new File(['x'],'bad.hash');}});c.add(new File(['keep'],'keep.hash'));if(phase==='permission'){a.queryPermission=async()=>'prompt';a.requestPermission=async()=>'denied';}if(phase==='import')c.window.frameEngine.loadFile=async()=>{throw Error('invalid');};if(phase==='status')c.$=()=>({hidden:false,textContent:'failed'});await c.openScenePlaceholder(a.name);assert.deepEqual(c.recentFileNames,['keep.hash']);assert.deepEqual(c.persisted,['keep.hash']);assert.ok(!c.recentSceneFiles.has(a.name)&&!c.recentFileCompanions.has(a.name));});
 await test('Cancelled permission prompt retains Recent',async()=>{const c=fixture(),a=c.add({name:'cancel.hash',queryPermission:async()=>{throw new DOMException('cancelled','AbortError');}});await c.openScenePlaceholder(a.name);assert.ok(c.recentSceneFiles.has(a.name));});
 await test('Cancelled native import retains Recent',async()=>{const c=fixture(),a=c.add(new File(['x'],'cancel.hash'));c.window.frameEngine.loadFile=async()=>{throw new DOMException('cancelled','AbortError');};await c.openScenePlaceholder(a.name);assert.ok(c.recentSceneFiles.has(a.name));});
 await test('A stale failed read cannot evict a newly remembered source with the same name',async()=>{const c=fixture();let reject;const a=c.add({name:'race.hash',getFile:()=>new Promise((ok,no)=>reject=no)}),opening=c.openScenePlaceholder(a.name);await new Promise(ok=>setImmediate(ok));const replacement=new File(['new'],a.name);c.recentSceneFiles.set(a.name,replacement);reject(Error('old source failed'));await opening;assert.equal(c.recentSceneFiles.get(a.name),replacement);assert.ok(c.recentFileNames.includes(a.name));});
 await test('Missing in-memory source removes its stale name',async()=>{const c=fixture();c.recentFileNames.push('missing.hash');await c.openScenePlaceholder('missing.hash');assert.equal(c.recentFileNames.length,0);});
 return {pass:true,checks};
}
if(process.argv[1]===fileURLToPath(import.meta.url))console.log(JSON.stringify(await recentFileChecks(),null,2));
