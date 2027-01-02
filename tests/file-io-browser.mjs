import {checkPluginTab} from './dock-icon.mjs';
import {zooFixture} from './scenes/zoo-fixture.mjs';
import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import {readFile, writeFile, mkdir, mkdtemp, rm, copyFile} from "node:fs/promises";
import {createHash} from "node:crypto";
import {fileURLToPath} from "node:url";
import {H, codecSource} from "./hash-codec-fixture.mjs";
import assert from "node:assert/strict";
import {chromium} from "playwright";
import {serve, readyWithDiagnostics as ready, root} from "../tools/browser.mjs";
import {tmpdir} from "node:os";
import {join} from "node:path";
import {attachFileBridge} from "../tools/file-bridge.mjs";
import {startFileHost} from "../tools/file-host.mjs";
import {connectFrameFileHost} from "../tools/file-host-client.mjs";
import {installTestSavePicker} from "./file-io-cpu.mjs";
import {once} from "node:events";
import {spawnSync} from "node:child_process";
import {gunzipSync} from "node:zlib";
import {isDeepStrictEqual} from "node:util";
import {engineeringFixtures} from "./boolean-unite-browser.mjs";

// Native file completion
export async function installNativeFileCompletion(page,name){
 await page.evaluate(name=>{
  if(window.__testNativeFileCompletion)throw Error('Native file completion observer already installed');
  const state={name,seen:false,listener:event=>{if(event.detail.name===name)state.seen=true;}};
  window.__testNativeFileCompletion=state;
  window.addEventListener('frame-engine-scene',state.listener);
 },name);
}
export async function waitNativeFileCompletion(page,name,timeout=5000){
 await page.waitForFunction(name=>window.__testNativeFileCompletion?.name===name&&window.__testNativeFileCompletion.seen&&frameEngine.idle&&!document.getElementById('app').inert&&!document.getElementById('frame-file-progress'),name,{timeout});
}
export async function restoreNativeFileCompletion(page){
 await page.evaluate(()=>{
  const state=window.__testNativeFileCompletion;
  if(state)window.removeEventListener('frame-engine-scene',state.listener);
  delete window.__testNativeFileCompletion;
 });
}

// Current release fixture
const {currentReleaseFixture} = (() => {
  // Upgrade only the test corpus copy; the user's original fixture is read-only.

const folder=new URL('./results/',import.meta.url),target=new URL('release-1000-current.hash',folder),receipt=new URL('release-1000-current-source.json',folder),sha=x=>createHash('sha256').update(x).digest('hex');
function currentLibraryReference(library){
  if(library?.type==='tree'&&library.params.detail!=='procedural'){
    library.params.detail='procedural';return true;
  }
  if(library?.type==='car'&&library.asset!=='car-hatchback-2'){
    library.asset='car-hatchback-2';return true;
  }
  return false;
}
let pending;
async function currentReleaseFixture({path=false}={}){
 pending??=(async()=>{
  const source=await readFile(new URL('./scenes/release-1000-10m.hash',import.meta.url)),sourceSHA256=sha(source),codecSHA256=sha(codecSource),libraryAdapterSHA256=sha(currentLibraryReference.toString());
  try{const prior=JSON.parse(await readFile(receipt,'utf8')),bytes=await readFile(target);if(prior.sourceSHA256===sourceSHA256&&prior.codecSHA256===codecSHA256&&prior.libraryAdapterSHA256===libraryAdapterSHA256&&prior.outputSHA256===sha(bytes))return;}catch{}
  const file=new Blob([source]),index=await H.index(file),owners=await H.read(file,index.get(H.K.all)),parameters=new Set([H.K.parameters,...owners.map(id=>H.address(id,'parameters'))]),chunks=[];let converted=0;
  for(const [id,row]of index){
    if(parameters.has(id)&&(row.type===H.T.text||row.type===H.T.value)){
      const stored=await H.read(file,row),value=row.type===H.T.text?JSON.parse(stored):stored;
      if(currentLibraryReference(value.library)||row.type===H.T.text){
        chunks.push((await H.pack({id,type:H.T.value,value})).blob);converted++;continue;
      }
    }
    chunks.push(file.slice(row.offset-26,row.offset+row.length));
  }
  const bytes=new Uint8Array(await new Blob(chunks).arrayBuffer());await mkdir(folder,{recursive:true});await writeFile(target,bytes);await writeFile(receipt,JSON.stringify({sourceSHA256,codecSHA256,libraryAdapterSHA256,outputSHA256:sha(bytes),converted,owners:owners.length},null,2));
 })();await pending;return path?fileURLToPath(target):'tests/results/release-1000-current.hash';
}
  return {currentReleaseFixture};
})();
export {currentReleaseFixture};

// Browser scroll
export async function browserScrollChecks(page){
 const checks=[],timings=[],check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},box=page.locator('#obScroll');await box.evaluate(e=>e.scrollTop=0);for(let i=0;i<20&&await page.locator('.ob-row').count()<80;i++){const folded=page.locator('.ob-row[aria-expanded="false"] [data-action="fold"]').first();if(!await folded.count())break;await folded.click();}
 const bounds=await box.boundingBox(),row=page.locator('.ob-row .ob-name').first(),r=await row.boundingBox(),started=performance.now(),x=bounds.x+bounds.width*.5,cy=bounds.y+bounds.height*.5,sample=()=>box.evaluate(e=>e.scrollTop),scrolls=async(name,direction)=>{const before=await sample();let after=before;if(direction){for(let i=0;i<10;i++){await page.waitForTimeout(35);after=await sample();if(direction*(after-before)>10)break;}}else{await page.waitForTimeout(120);after=await sample();}check(name,direction?direction*(after-before)>10:after===before,{before,after});};
 try{await page.mouse.move(r.x+Math.min(20,r.width*.5),r.y+8);await page.mouse.down();await page.mouse.move(x,cy,{steps:3});await page.mouse.move(x,bounds.y+bounds.height-5);await scrolls('Browser drag scroll runs in the inner edge band',1);
  await page.mouse.move(x,bounds.y+bounds.height+5);await scrolls('Direct bottom exit continues scrolling below the browser',1);
  await page.mouse.move(x,bounds.y+bounds.height+150);await scrolls('Direct bottom exit continues scrolling far below the browser',1);
  await page.mouse.move(x,cy);await page.mouse.move(x,bounds.y-5);await scrolls('Direct top exit continues scrolling above the browser',-1);
  for(const [side,sx]of [['left',bounds.x-60],['right',bounds.x+bounds.width+30]]){await page.mouse.move(x,cy);await page.mouse.move(sx,cy);await page.mouse.move(sx,bounds.y+bounds.height+80);await page.waitForTimeout(20);await scrolls('Side '+side+' exit suppresses later outside-bottom scrolling',0);await page.mouse.move(x,bounds.y+bounds.height+80);await scrolls('Side '+side+' exit remains suppressed below the browser after horizontal alignment',0);await page.mouse.move(sx,bounds.y-5);await scrolls('Side '+side+' exit suppresses later outside-top scrolling',0);}
  await page.mouse.move(x,cy);await page.mouse.move(x,bounds.y+bounds.height+5);await scrolls('Reentering the list rearms vertical-exit auto scroll',1);
  await page.mouse.move(x,cy);await page.mouse.up();const end=await sample();await page.waitForTimeout(80);check('Auto scroll stops on pointer release',(await sample())===end);await box.evaluate(e=>e.scrollTop=0);await page.locator('.ob-row .ob-name').first().dblclick();check('Object name double-click still opens Rename after drag capture',await page.locator('.ob-rename').isVisible());await page.keyboard.press('Escape');const ms=performance.now()-started;timings.push({name:'Object browser exit-path auto scroll gestures',ms,limit:3000});check('Browser auto scroll gesture latency budget',ms<3000,{ms});return {checks,timings};
 }finally{await page.mouse.up();}
}

// File permission activation
export async function filePermissionActivationChecks({executablePath}={}){
 const start=performance.now(),server=await serve(),browser=await chromium.launch({headless:true,executablePath}),report={pass:false,browser:browser.version(),scope:'Fresh isolated browser profiles, untouched native file-picker API; no native chooser input or file writes',results:[],checks:[]};
 const check=(name,pass)=>{assert.ok(pass,name);report.checks.push(name);};
 try{
  for(const mode of ['none','synthetic','trusted','evaluate']){
   const context=await browser.newContext(),page=await context.newPage();
   try{
    await page.route(server.url+'/activation-probe',route=>route.fulfill({contentType:'text/html',body:'<!doctype html><title>Native activation probe</title><button id="pick">Save</button><script>window.result={};window.attempt=event=>{result.before={active:navigator.userActivation.isActive,ever:navigator.userActivation.hasBeenActive,trusted:event?.isTrusted??null,native:String(showSaveFilePicker)};try{const promise=showSaveFilePicker({suggestedName:"activation-probe.hash"});result.state="pending";promise.then(()=>result.state="resolved",e=>{result.state="rejected";result.error={name:e.name,message:e.message};});}catch(e){result.state="thrown";result.error={name:e.name,message:e.message};}};document.querySelector("button").onclick=attempt;<\/script>'}));await page.goto(server.url+'/activation-probe');const cdp=await context.newCDPSession(page);
    if(mode==='none')await cdp.send('Runtime.evaluate',{expression:'attempt()',userGesture:false});
    if(mode==='synthetic')await cdp.send('Runtime.evaluate',{expression:'document.querySelector("button").click()',userGesture:false});
    if(mode==='trusted')await page.locator('#pick').click();
    if(mode==='evaluate')await page.evaluate(()=>attempt());
    await new Promise(r=>setTimeout(r,250));const value=await cdp.send('Runtime.evaluate',{expression:'JSON.stringify(result)',returnByValue:true,userGesture:false});const result={mode,...JSON.parse(value.result.value)};report.results.push(result);
    check(mode+' leaves native picker API unchanged',result.before.native.includes('[native code]'));
    if(mode==='none'||mode==='synthetic')check(mode+' cannot manufacture user activation',!result.before.active&&result.error?.name==='SecurityError');
    else check(mode+' passes native browser activation gate',result.before.active&&['pending','rejected'].includes(result.state)&&result.error?.name!=='SecurityError');
    if(mode==='synthetic')check('Synthetic event remains untrusted',result.before.trusted===false);
    if(mode==='trusted')check('Browser input dispatches a trusted event',result.before.trusted===true);
   }finally{await context.close();}
  }
  report.elapsedMs=performance.now()-start;report.budgetMs=20000;check('Completed four native activation cases stay under 20 seconds',report.elapsedMs<report.budgetMs);report.pass=true;return report;
 }finally{await browser.close();await server.close();}
}

// File bridge
export async function fileBridgeBrowserChecks(page){
 const dir=await mkdtemp(join(tmpdir(),'frame-native-files-')),path=join(dir,'original.hash'),copy=join(dir,'copy.hash'),bridge=await attachFileBridge(page,[path,copy]),checks=[],timings=[];
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass)=>{checks.push({name,pass:!!pass});if(!pass)throw Error(name);};
 try{
  await call('scene.new');await call('scene.create',{type:'cube',name:'File bridge fixture'});
  let start=performance.now(),saved=await call('scene.saveAs',{path});timings.push({name:'native save',ms:performance.now()-start});const bytes=await readFile(path);check('Save As binds path and SHA receipt',saved.bound&&saved.path===path&&saved.bytes===bytes.length&&saved.sha256===createHash('sha256').update(bytes).digest('hex'));
  check('Save As updates the document title',await page.title()==='Frame - original.hash');
  await call('scene.save');check('Repeat save retains bound target',(await call('scene.file')).path===path);
  await call('scene.new');check('New clears binding',!(await call('scene.file')).bound);
  check('New resets the title to the empty document name',await page.title()==='Frame - scene.hash');
  start=performance.now();const opened=await call('scene.open',{path});timings.push({name:'native open',ms:performance.now()-start});check('Open restores native scene and binds path',opened.file.path===path&&opened.objects.some(n=>n.name==='File bridge fixture'));
  check('Open updates the document title',await page.title()==='Frame - original.hash');
  await call('scene.saveAs',{path:copy});await page.evaluate(()=>{const save=saveSceneFile;window.__bridgeNativeSaveDone=false;saveSceneFile=async(...args)=>{try{return await save(...args);}finally{saveSceneFile=save;window.__bridgeNativeSaveDone=true;}};});start=performance.now();await page.locator('#btnSave').click();await page.waitForFunction(()=>window.__bridgeNativeSaveDone);timings.push({name:'native button save completed',ms:performance.now()-start});await call('scene.inspect');check('Native Save shares bridge handle',(await call('scene.file')).path===copy);
  let denied=false;try{await call('scene.saveAs',{path:join(dir,'denied.hash')});}catch{denied=true;}check('Unauthorized Save As rejected without replacing binding',denied&&(await call('scene.file')).path===copy);
  check('Successful Save As and rejected save preserve the actual title',await page.title()==='Frame - copy.hash');
  check('Recents contain host descriptor',await page.evaluate(()=>recentSceneFiles.get('copy.hash')?.frameHostPath.endsWith('copy.hash')));
  await writeFile(path,'invalid HASH');let failed=false;try{await call('scene.open',{path});}catch{failed=true;}check('Failed replacement import leaves no stale Save binding',failed&&!(await call('scene.file')).bound);
  check('Native operations finish within 10 seconds',timings.every(t=>t.ms<10000));return {pass:true,checks,timings};
 }finally{await bridge.close();await rm(dir,{recursive:true,force:true});}
}

// File host
export function consumeExpectedHostConsoleErrors(messages,expected=[]){
 const remaining=expected.map(e=>({...e})),unexpected=[],matched=[];for(const m of messages){const e=remaining.find(e=>e.count>0&&e.text===m.text&&e.url===m.url);if(e){e.count--;matched.push(m);}else unexpected.push(m);}return {unexpected,matched,missing:remaining.filter(e=>e.count>0)};
}
export async function fileHostBrowserChecks(page,{localNetworkGranted=false}={}){
 const dir=await mkdtemp(join(tmpdir(),'frame-pwa-host-')),target=join(dir,'project.hash'),denied=join(dir,'denied.hash'),host=await startFileHost({paths:[target],origin:new URL(page.url()).origin,idleMs:500}),checks=[],timings=[],expectedConsoleErrors=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},timed=async(name,fn,limit=5000)=>{const at=performance.now(),r=await fn(),ms=performance.now()-at;timings.push({name,ms,limit});check(name+' completed-operation budget',ms<limit,{ms,limit});return r;},digest=b=>createHash('sha256').update(b).digest('hex');let pickers=0,handshakes=0;const onPicker=()=>pickers++,onResponse=r=>{if(r.url()===host.url+'connect'&&r.status()===200)handshakes++;};page.on('filechooser',onPicker);page.on('response',onResponse);
 try{
  await call('scene.new');check('File diagnostics distinguish unbound document from disconnected host',!(await call('scene.file')).host);
  const before=await call('scene.inspect');await timed('Connect normal PWA without CDP or reload',()=>call('scene.host.connect',{url:host.url,token:host.token}));const info=await call('scene.file');check('Connected host is reported before any file binding',info.host&&!info.bound&&info.hostURL===host.url,info);check('Connecting does not replace or edit the scene',(await call('scene.inspect')).objects.length===before.objects.length);
  const cube=await call('scene.create',{type:'cube',params:{'size x':20,'size y':30,'size z':40}}),first=await timed('Native PWA Save As through local host',()=>call('scene.saveAs',{path:target})),bytes=await readFile(target);check('Save As returns matching actual file digest and binds target',first.path===target&&first.sha256===digest(bytes)&&first.bytes===bytes.length&&first.hostBound,first);
  const again=await timed('Repeat native Save without dialog',()=>call('scene.save'));check('Repeated Save retains exact file and binding',again.path===target&&again.sha256===first.sha256&&digest(await readFile(target))===first.sha256,{first,again});
  const stableScene=async()=>{const state=await call('scene.inspect');delete state.stats.frame;return JSON.stringify(state);},idleScene=await stableScene(),handshakesBefore=handshakes;await new Promise(resolve=>setTimeout(resolve,1600));const idleSaved=await timed('Native Save after host session expiry without manual reconnection',()=>call('scene.save'));check('Idle Save renews only the authorized host session',handshakes===handshakesBefore+1&&idleSaved.path===target&&idleSaved.sha256===first.sha256,{handshakesBefore,handshakes,path:idleSaved.path});check('Idle reconnection preserves scene and bound target',await stableScene()===idleScene&&(await call('scene.file')).path===target);
  const rejectedResponsePromise=page.waitForResponse(r=>r.url()===host.url+'file'&&r.status()===400&&r.request().postDataJSON()?.op==='beginWrite'&&r.request().postDataJSON()?.path===denied);const rejected=await page.evaluate(async path=>{try{await frameAI.call('scene.saveAs',{path});return null;}catch(e){return {code:e.code,message:e.message};}},denied);const rejectedResponse=await rejectedResponsePromise;const rejectionBody=await rejectedResponse.json();check('Expected HTTP rejection belongs to the denied path',rejectionBody.code==='FILE_HOST_REJECTED'&&rejectionBody.error.includes(denied),rejectionBody);expectedConsoleErrors.push({url:rejectedResponse.url(),text:'Failed to load resource: the server responded with a status of 400 (Bad Request)',count:1});check('PWA cannot expand exact path grants',!!rejected&&/not authorized/.test(rejected.message),rejected);check('Denied Save As preserves current file binding',(await call('scene.file')).path===target&&digest(await readFile(target))===first.sha256);
  await timed('Native PWA Open from authorized local path',()=>call('scene.open',{path:target}));check('Open retains native object identity',(await call('scene.inspect')).objects.some(n=>n.hash===cube.hash));
  await call('scene.host.disconnect');const disconnected=await call('scene.file');check('Disconnect keeps target but reports no host',disconnected.bound&&!disconnected.host&&disconnected.path===target,disconnected);
  const error=await page.evaluate(async()=>{try{await frameAI.call('scene.save');return null;}catch(e){return e.code;}});check('Disconnected Save rejects before touching disk',error==='FILE_BRIDGE_REQUIRED'&&digest(await readFile(target))===first.sha256,error);
  // Same canonical adapter can attach to the already-published runtime's existing hook.
  await page.evaluate(async({source,url,token})=>{const connect=(0,eval)('('+source+')');return connect({url,token});},{source:connectFrameFileHost.toString(),url:host.url,token:host.token});await timed('Reconnect legacy hook and repeat Save without reload',()=>call('scene.save'));check('Reconnect keeps document and target',(await call('scene.file')).path===target&&(await call('scene.inspect')).objects.some(n=>n.hash===cube.hash));check('Host workflows open no file pickers',pickers===0,pickers);
  await call('scene.host.disconnect');await call('scene.new');return {pass:true,checks,timings,expectedConsoleErrors,scope:'Isolated '+new URL(page.url()).origin+' candidate fixture; not the user working PWA',browserPermissions:localNetworkGranted?'Local-network access granted for this test origin in its isolated browser profile':'Default browser permissions'};
 }catch(error){return {pass:false,checks,timings,expectedConsoleErrors,error:error.stack};}finally{page.off('filechooser',onPicker);page.off('response',onResponse);await host.close();}
}

// File host large
export async function fileHostLargeBrowserChecks(page,fixture){
 if(typeof fixture!=='string'&&!(fixture instanceof URL)&&!Buffer.isBuffer(fixture))fixture=await currentReleaseFixture({path:true});
 const dir=await mkdtemp(join(tmpdir(),'frame-host-large-')),input=join(dir,'input.hash'),output=join(dir,'copy.hash'),source=await readFile(fixture),digest=b=>createHash('sha256').update(b).digest('hex');if(source.length<=16*1024*1024)throw Error('Large native HASH fixture must exceed16MiB');await copyFile(fixture,input);
 const host=await startFileHost({paths:[input,output],origin:new URL(page.url()).origin}),checks=[],timings=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},timed=async(name,fn,budget=45000)=>{const at=performance.now(),r=await fn(),ms=performance.now()-at;timings.push({name,ms,budget});check(name+' completed-operation budget',ms<budget,{ms,budget});return r;};let pickers=0;const picker=()=>pickers++;page.on('filechooser',picker);
 try{await call('scene.new');await call('scene.host.connect',{url:host.url,token:host.token});const opened=await timed('Native Open >16MiB through HTTP host',()=>call('scene.open',{path:input}));check('Large project opens through granted local path',opened.file?.path===input&&opened.objects.length>0,{objects:opened.objects.length,file:opened.file});const originalState=await call('scene.inspect'),saved=await timed('Native Save As >16MiB through HTTP host',()=>call('scene.saveAs',{path:output})),bytes=await readFile(output);check('Large native Save As writes actual matching bytes',bytes.length>16*1024*1024&&saved.bytes===bytes.length&&saved.sha256===digest(bytes),{bytes:bytes.length,receipt:saved});const again=await timed('Repeated native Save >16MiB without dialog',()=>call('scene.save'));check('Repeated large save keeps exact file and native scene',again.path===output&&again.sha256===digest(await readFile(output))&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(originalState.objects));check('Original large fixture and copy input remain unchanged',digest(await readFile(fixture))===digest(source)&&digest(await readFile(input))===digest(source));check('Large native workflow opens no file picker',pickers===0,pickers);await call('scene.host.disconnect');await call('scene.new');return {pass:true,checks,timings,fixture:{bytes:source.length,sha256:digest(source)},scope:'Actual native HASH read/serialization via isolated '+new URL(page.url()).origin+' and real loopback host; no working PWA'};}catch(error){return {pass:false,checks,timings,error:error.stack,fixture:{bytes:source.length,sha256:digest(source)}};}finally{page.off('filechooser',picker);await host.close();}
}

// File permission
export async function filePermissionBrowserChecks(page){
 const checks=[],timings=[],cdp=await page.context().newCDPSession(page),call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),raw=async expression=>{const r=await cdp.send('Runtime.evaluate',{expression,returnByValue:true,awaitPromise:true,userGesture:false});if(r.exceptionDetails)throw Error(JSON.stringify(r.exceptionDetails));return r.result.value;},inactive=async()=>{const until=Date.now()+6000;while(await raw('navigator.userActivation.isActive')){if(Date.now()>until)throw Error('Transient activation did not expire');await new Promise(r=>setTimeout(r,50));}},requestInactive=async args=>{await inactive();return raw('frameAI.call("scene.file.request",'+JSON.stringify(args)+')');},check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},timed=async(name,fn,budget=4000)=>{const began=performance.now(),result=await fn(),ms=performance.now()-began;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});return result;},complete=()=>page.waitForFunction(()=>['completed','cancelled','failed'].includes(frameFileInfo().request?.state));
 let installed=false;
 try{
  await call('scene.new');const cube=await call('scene.create',{type:'cube',name:'Permission current scene'});
  await page.evaluate(async()=>{
   const root=await navigator.storage.getDirectory();window.__permissionFixture={savePicker:window.showSaveFilePicker,openPicker:window.showOpenFilePicker,target:await root.getFileHandle('consent-target.hash',{create:true}),other:await root.getFileHandle('consent-copy.hash',{create:true}),pickers:[],mode:'ok',trusted:false};
   const f=__permissionFixture;f.click=e=>{if(e.target.closest('#btnOpen,#btnSave'))f.trusted=e.isTrusted;};document.addEventListener('click',f.click,true);
   const invocation=kind=>{f.pickers.push({kind,trusted:f.trusted,activation:navigator.userActivation.isActive});if(!navigator.userActivation.isActive)throw new DOMException('Must be handling a user gesture','SecurityError');if(f.mode==='cancel')throw new DOMException('User cancelled','AbortError');if(f.mode==='deny')throw new DOMException('User denied','NotAllowedError');};
   window.showSaveFilePicker=async options=>{invocation('saveAs');f.options=options;return f.next||f.target;};window.showOpenFilePicker=async options=>{invocation('open');f.options=options;return [f.target];};
  });installed=true;
  const initial=await page.evaluate(()=>({epoch:FrameAuthorData.epoch,history:frameSessionHistory(2).undoDepth}));
  await inactive();let pending=await timed('Inactive request returns without user input',()=>raw('frameAI.call("scene.file.request",{action:"saveAs",name:"reviewed.hash"})'),1000);
  check('No activation returns pending with existing Save button and no app dialog',pending.state==='pending'&&pending.activationRequired&&pending.button==='btnSave'&&await page.locator('#frameFilePermissionDialog').count()===0&&await raw('__permissionFixture.pickers.length===0'));
  const busy=await raw('frameAI.call("scene.file.request",{action:"open"}).catch(e=>e.code)');check('Concurrent request rejects as BUSY',busy==='BUSY');
  await inactive();await raw('document.querySelector("#btnSave").click()');const synthetic=await raw('frameAI.call("scene.file")');check('Synthetic click without activation obeys browser rejection',await raw('__permissionFixture.pickers.length===1&&!__permissionFixture.pickers[0].activation')&&synthetic.request.state==='pending'&&synthetic.request.activationRequired,synthetic);
  await timed('Trusted toolbar click completes native Save As',async()=>{await page.locator('#btnSave').click();await complete();});
  let info=await call('scene.file');const first=await page.evaluate(async()=>({size:(await __permissionFixture.target.getFile()).size,epoch:FrameAuthorData.epoch,history:frameSessionHistory(2).undoDepth,picker:__permissionFixture.pickers.at(-1),options:__permissionFixture.options}));
  check('Save As retains scene/history and binds native file after close',info.request.state==='completed'&&info.bound&&!info.hostBound&&info.path===null&&first.size>0&&first.epoch===initial.epoch&&first.history===initial.history&&(await call('scene.inspect')).objects.some(n=>n.hash===cube.hash),{info,first});
  check('Existing Save click supplies real browser activation',first.picker.trusted&&first.picker.activation&&first.options.suggestedName==='reviewed.hash',first);
  async function toolbarSave(){
   await page.evaluate(()=>{
    window.__permissionSaveResult=null;
    const originalSave=saveSceneFile,originalBound=frameSaveBoundFile;
    let result={ok:false,error:'Toolbar Save did not reach the bound native HASH writer'};
    frameSaveBoundFile=async(...args)=>{
     try{const value=await originalBound(...args);result={ok:true};return value;}
     catch(error){result={ok:false,error:String(error?.message||error)};throw error;}
    };
    saveSceneFile=async(...args)=>{
     try{return await originalSave(...args);}
     catch(error){result={ok:false,error:String(error?.message||error)};throw error;}
     finally{saveSceneFile=originalSave;frameSaveBoundFile=originalBound;window.__permissionSaveResult=result;}
    };
   });
   await page.locator('#btnSave').click();
   await page.waitForFunction(()=>window.__permissionSaveResult!==null);
   const result=await page.evaluate(()=>window.__permissionSaveResult);
   if(!result?.ok)throw Error('Toolbar Save failed: '+result?.error);
  }
  let count=await page.evaluate(()=>__permissionFixture.pickers.length);await timed('Repeated AI Save completes without picker',()=>call('scene.save'));await timed('Repeated toolbar Save completes without picker',toolbarSave);check('Normal AI and native Save retain prior no-picker behavior',await page.evaluate(n=>__permissionFixture.pickers.length===n,count));
  await page.evaluate(()=>{__permissionFixture.next=__permissionFixture.other;__permissionFixture.trusted=false;});const direct=await timed('Active API request returns directly',()=>call('scene.file.request',{action:'saveAs',name:'direct.hash'}),1000);await complete();info=await call('scene.file');check('Actual evaluation activation starts picker directly without button',direct.state==='selecting'&&info.request.state==='completed'&&info.name==='consent-copy.hash'&&await page.evaluate(()=>__permissionFixture.pickers.at(-1).activation&&!__permissionFixture.pickers.at(-1).trusted),{direct,info});
  await timed('Native write-permission renewal and save completes',async()=>{await call('scene.file.request',{action:'save'});await complete();});check('Renewal completes through current native handle',(await call('scene.file')).request.state==='completed');
  pending=await requestInactive({action:'open'});check('Pending Open identifies existing Open button',pending.state==='pending'&&pending.button==='btnOpen');count=await raw('__permissionFixture.pickers.length');await toolbarSave();await call('scene.inspect');check('Pending Open does not redirect normal Save',await page.evaluate(n=>__permissionFixture.pickers.length===n,count)&&(await call('scene.file')).request.state==='pending');await timed('Cancel pending request completes',()=>call('scene.file.cancel'),1000);check('API cancellation preserves scene and target',(await call('scene.file')).request.state==='cancelled'&&(await call('scene.file')).name==='consent-copy.hash'&&(await call('scene.inspect')).objects.some(n=>n.hash===cube.hash));
  await page.evaluate(()=>__permissionFixture.mode='cancel');await call('scene.file.request',{action:'saveAs'});await complete();info=await call('scene.file');check('Native picker cancellation preserves current target',info.request.state==='cancelled'&&info.name==='consent-copy.hash');
  await page.evaluate(()=>__permissionFixture.mode='deny');await call('scene.file.request',{action:'saveAs'});await complete();info=await call('scene.file');check('Denied picker reports API failure without extra app UI',info.request.state==='failed'&&info.name==='consent-copy.hash'&&await page.locator('#frameFilePermissionDialog').count()===0);
  await page.evaluate(()=>__permissionFixture.mode='ok');await requestInactive({action:'saveAs'});await call('scene.new');check('New document automatically cancels pending request',(await call('scene.file')).request.state==='cancelled'&&!(await call('scene.file')).bound);
  pending=await requestInactive({action:'open'});await timed('Existing Open button completes native selected HASH import',async()=>{await page.locator('#btnOpen').click();await complete();});info=await call('scene.file');check('Native Open retains file handle and actual scene identity',info.request.state==='completed'&&info.bound&&info.name==='consent-target.hash'&&(await call('scene.inspect')).objects.some(n=>n.hash===cube.hash));
  const invalid=await page.evaluate(async()=>{try{await frameAI.call('scene.file.request',{action:'saveAs',name:'../escape.hash'});}catch(e){return e.code;}});check('Filename path rejected before picker',invalid==='INVALID_ARGUMENT');
  await page.evaluate(async()=>{const writer=await __permissionFixture.target.createWritable();await writer.write('invalid HASH fixture');await writer.close();});await timed('Invalid native HASH replacement settles safely',async()=>{await call('scene.file.request',{action:'open'});await complete();});info=await call('scene.file');check('Failed native importer clears prior Save target',info.request.state==='failed'&&!info.bound);
  check('Toolbar keeps eight buttons with Scene Control',await page.locator('#filebar>button').evaluateAll(es=>es.map(e=>e.id).join()==='btnNew,btnOpen,btnSave,btnDownload,btnShare,btnControl,btnDocs,btnBrowser'));
  return {pass:true,checks,timings,scope:'Isolated Chromium; existing toolbar trusted clicks and real OPFS/native serializer/importer. Picker adapters instrumented; untouched native activation proof is separate.'};
 }catch(error){return {pass:false,checks,timings,error:error.stack,diagnostic:await page.evaluate(()=>({file:frameFileInfo(),pickers:window.__permissionFixture?.pickers})).catch(()=>null)};}finally{await cdp.detach();if(installed)await page.evaluate(()=>{const f=__permissionFixture;window.showSaveFilePicker=f.savePicker;window.showOpenFilePicker=f.openPicker;document.removeEventListener('click',f.click,true);});}
}

// File controls
export async function upperToolbarChecks(page,check){
 const shifted=await page.locator('#modelbar>button').evaluateAll(es=>{const r=es[0].parentElement.getBoundingClientRect();return es.map(e=>({id:e.id,x:e.getBoundingClientRect().left-r.left,y:e.getBoundingClientRect().top-r.top}));});
 check('Upper toolbar keeps shifted controls and ends with Solo',shifted.map(e=>e.id).join()==='btnInstance,btnBoolean,btnUnite,btnSymmetry,btnCloner,btnRender,btnInfinite,btnSolo'&&shifted.every((e,i)=>e.x===i*32&&e.y===0),shifted);
 const lower=await page.locator('#toolbar>button').evaluateAll(es=>{const r=es[0].parentElement.getBoundingClientRect();return es.map(e=>({id:e.id,x:e.getBoundingClientRect().left-r.left,y:e.getBoundingClientRect().top-r.top}));});
 check('Lower toolbar starts with adjacent Solid and Lines in the slots freed by Solo',lower.map(e=>e.id).join()==='btnSolid,btnShading,btnQuant,btnSnap,coordBtn,btnPivot,btnLocal,btnUV'&&lower.every((e,i)=>e.x===i*32&&e.y===0),lower);
}
export async function fileControlsChecks(page,{reloadPage}={}){
 const checks=[],timings=[],gpuReloads=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},timed=async(name,budget,fn)=>{const start=performance.now(),r=await fn(),ms=performance.now()-start;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});return r;},persist=()=>page.evaluate(async()=>{await recentFilesReady;await recentFileWrites;}),reload=async()=>{if(reloadPage){gpuReloads.push(await reloadPage());await persist();return;}const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:__fixtureGPU}));gpuReloads.push(gpu);if(gpu.validation||gpu.uncaptured.length)throw Error('GPU error before file reload: '+JSON.stringify(gpu));await page.reload();await ready(page);await page.evaluate(()=>{window.__fixtureGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__fixtureGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});await persist();},open=async name=>{await installNativeFileCompletion(page,name);try{await page.mouse.move(20,450);await page.locator('#btnOpen').hover();await page.getByRole('menuitem',{name,exact:true}).click();await page.locator('#obInner .ob-row').first().waitFor();await waitNativeFileCompletion(page,name,3000);await call('scene.inspect');await persist();}finally{await restoreNativeFileCompletion(page);}};
 try{
  await page.evaluate(()=>{if(!window.__fixtureGPU){window.__fixtureGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__fixtureGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');}});
  check('AI button, panel and chat form are removed',await page.locator('#btnAI,#aiPanel,#aiForm').count()===0);
  const tools=await page.evaluate(()=>frameAI.listTools().map(t=>t.name));check('Native automation remains available without chat diagnostics',tools.includes('scene.create')&&tools.includes('plugins.command')&&!tools.includes('ai.inspect'));
  const fileIDs=await page.locator('#filebar>button').evaluateAll(es=>es.map(e=>e.id));check('Scene Control occupies the former Help slot in one toolbar row',fileIDs.join()===['btnNew','btnOpen','btnSave','btnDownload','btnShare','btnControl','btnDocs','btnBrowser'].join()&&await page.locator('#filebar').evaluate(e=>e.getBoundingClientRect().height===32),fileIDs);
  await upperToolbarChecks(page,check);
  const panelPromise=page.waitForEvent('popup');await page.locator('#btnControl').click();const panel=await panelPromise;await panel.waitForLoadState();check('Scene Control opens its empty-panel instruction',await panel.locator('#frame-control-empty').isVisible());await panel.close();await page.bringToFront();
  await timed('Native F1 Help dialog activation',800,()=>page.keyboard.press('F1'));check('F1 opens the existing help dialog',await page.locator('#helpDialog').isVisible());await page.keyboard.press('Escape');check('Native Help dismisses normally',await page.locator('#helpDialog').isHidden());
  await persist();await page.locator('#btnOpen').hover();await page.waitForTimeout(220);check('Empty recent list shows no popup or placeholder',await page.locator('#menu').isHidden()&&!(await page.locator('body').textContent()).includes('(no recent files)'));
  await page.locator('#btnOpen').focus();await page.keyboard.press('ArrowDown');check('Empty recent keyboard action shows no menu',await page.locator('#menu').isHidden());
  await call('scene.create',{type:'cube',name:'Persistent recent cube'});
  const exported=await call('scene.export',{includeData:true}), payload=Buffer.from(exported.base64,'base64');
  // Exercise the File fallback and its recents in a browser without native pickers.
  // The project-files suite covers the normal picker, directory grants and live handle.
  await page.evaluate(()=>{window.showOpenFilePicker=undefined;});
  const chooserPromise=page.waitForEvent('filechooser');await page.locator('#btnOpen').click();const chooser=await chooserPromise;await timed('Open and persist a native selected HASH file',2000,async()=>{await chooser.setFiles({name:'persistent-recent.hash',mimeType:'application/octet-stream',buffer:payload});await page.waitForFunction(()=>recentFileNames[0]==='persistent-recent.hash');await call('scene.inspect');await persist();});
  check('Successful Open registers its actual filename',await page.evaluate(()=>recentFileNames[0]==='persistent-recent.hash'));
  await page.mouse.move(20,450);await page.locator('#tlCur').focus();await page.locator('#btnOpen').hover();await page.locator('#menu').waitFor({state:'visible'});check('Open hover shows the saved name without stealing input focus',await page.evaluate(()=>document.activeElement.id==='tlCur'&&document.querySelector('#menu').dataset.owner==='recents'));
  await page.mouse.move(20,450);await page.locator('#menu').waitFor({state:'hidden'});await page.locator('#btnOpen').focus();await page.keyboard.press('ArrowDown');await page.getByRole('menuitem',{name:'persistent-recent.hash',exact:true}).waitFor();check('Recent keyboard navigation focuses a usable file',await page.evaluate(()=>document.querySelector('#menu').contains(document.activeElement)));await page.keyboard.press('Escape');
  await timed('Recent file reload and reopening',3000,async()=>{await reload();check('Reload restores the durable File record',await page.evaluate(()=>recentFileNames[0]==='persistent-recent.hash'&&recentSceneFiles.get(recentFileNames[0]) instanceof File));await open('persistent-recent.hash');});check('Reloaded recent opens actual native geometry',(await call('scene.inspect')).objects.some(n=>n.name==='Persistent recent cube'));
  await page.evaluate(async base64=>{const bytes=Uint8Array.from(atob(base64),c=>c.charCodeAt(0)),dir=await navigator.storage.getDirectory(),handle=await dir.getFileHandle('persistent-handle.hash',{create:true}),w=await handle.createWritable();await w.write(bytes);await w.close();await rememberSceneFile(handle);},exported.base64);await reload();check('Reload retains a real structured-cloned file handle',await page.evaluate(()=>recentSceneFiles.get('persistent-handle.hash') instanceof FileSystemFileHandle));await open('persistent-handle.hash');check('Recent handle restores the native HASH Save target',await page.evaluate(()=>sceneFileHandle===recentSceneFiles.get('persistent-handle.hash')&&sceneFileName==='persistent-handle.hash'));
  const vertices=new Float32Array([0,0,0,10,0,0,0,10,0]),gltf={asset:{version:'2.0'},scene:0,scenes:[{nodes:[0]}],nodes:[{name:'Recent companion triangle',mesh:0}],meshes:[{primitives:[{attributes:{POSITION:0}}]}],buffers:[{uri:'recent-companion.bin',byteLength:vertices.byteLength}],bufferViews:[{buffer:0,byteOffset:0,byteLength:vertices.byteLength}],accessors:[{bufferView:0,componentType:5126,count:3,type:'VEC3',min:[0,0,0],max:[10,10,0]}]};
  await page.locator('#frameSceneFile').setInputFiles([{name:'recent-companion.gltf',mimeType:'model/gltf+json',buffer:Buffer.from(JSON.stringify(gltf))},{name:'recent-companion.bin',mimeType:'application/octet-stream',buffer:Buffer.from(vertices.buffer)}]);await page.waitForFunction(()=>recentFileNames[0]==='recent-companion.gltf');await call('scene.inspect');await persist();check('Multi-file Open registers imported geometry',(await call('scene.inspect')).stats.triangles===1);await reload();await open('recent-companion.gltf');check('Recent glTF retains companion BIN data across reload',(await call('scene.inspect')).stats.triangles===1&&await page.evaluate(()=>recentFileCompanions.get('recent-companion.gltf').some(f=>f.name==='recent-companion.bin')));
  await page.evaluate(async base64=>{const bytes=Uint8Array.from(atob(base64),c=>c.charCodeAt(0));for(let i=0;i<12;i++)await rememberSceneFile(new File([bytes],'recent-'+i+'.hash'));await rememberSceneFile(new File([bytes],'recent-5.hash'));},exported.base64);await reload();const names=await page.evaluate(()=>[...recentFileNames]);check('Recent storage remains limited to ten unique names in MRU order',names.length===10&&new Set(names).size===10&&names[0]==='recent-5.hash'&&names[1]==='recent-11.hash'&&!names.includes('recent-0.hash'),names);
  const atomic=await call('plugins.create',{plugin:'atomic'});await call('plugins.command',{id:atomic.hash,operation:'create-crystal',args:{species:29,lattice:3.6,cells:[1,1,1],structure:'fcc'}});await page.locator('#tabAttributes').click();const labels=await page.locator('#attrContent .attr-lab').allTextContents();check('Scalar units remain beside row labels',labels.includes('Time scale (fs/s)')&&labels.includes('Temperature (°C)'),labels);check('Units stay outside numeric controls',await page.locator('#attrContent .attr-ctrl').evaluateAll(es=>es.every(e=>!e.textContent.includes('fs')&&!e.textContent.includes('°C'))));
  const velocity=await call('plugins.command',{id:atomic.hash,operation:'create-selection',args:{ids:[1],tag:'Velocity',name:'Velocity units'}});await call('scene.select',{ids:[velocity.hash]});let vectorLabels=await page.locator('#attrContent .attr-lab').allTextContents();check('Velocity units remain in the vector row label',vectorLabels.includes('Velocity (Å/fs)')&&await page.locator('#attrContent .attr-ctrl input').count()===3,vectorLabels);
  const force=await call('plugins.command',{id:atomic.hash,operation:'create-selection',args:{ids:[2],tag:'Force',name:'Force units'}});await call('scene.select',{ids:[force.hash]});vectorLabels=await page.locator('#attrContent .attr-lab').allTextContents();check('Force and speed limit units remain in row labels',vectorLabels.includes('Force (eV/Å)')&&vectorLabels.includes('Speed limit (Å/fs)'),vectorLabels);
  return {pass:true,checks,timings,gpuReloads};
 }catch(e){return {pass:false,checks,timings,gpuReloads,error:e.stack};}
}

// File playback feedback
export async function filePlaybackChecks(page){
 const checks=[],timings=[],check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),timed=async(name,budget,fn)=>{const start=performance.now();await fn();const ms=performance.now()-start;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});},menu=async()=>{await page.mouse.move(400,500);await page.locator('#btnSave').hover();};
 try{
  await call('scene.new');
  check('Incremental toolbar icon is removed',await page.locator('#btnSaveInc').count()===0);
  await menu();const labels=await page.locator('#menu button').allTextContents();
  check('Save menu lists HASH, HTML player and Incremental before the mesh formats',labels.length===8&&labels[0]==='Frame scene (.hash)'&&labels[1]==='HTML player (.html)'&&labels[2]==='Save incremental (+1)',labels);
  const current=page.locator('#menu button[aria-current=true]');
  const menuPng=await page.locator('#menu').screenshot({scale:'css'});
  const highlight=await page.locator('#menu').evaluate(async(el,image)=>{
    const bitmap=await createImageBitmap(new Blob([Uint8Array.from(image)],{type:'image/png'}));
    const {width,height}=bitmap,ctx=new OffscreenCanvas(width,height).getContext('2d');
    ctx.drawImage(bitmap,0,0);bitmap.close();
    const bytes=ctx.getImageData(0,0,width,height).data;
    const pixel=(x,y)=>Array.from(bytes.slice((y*width+x)*4,(y*width+x+1)*4));
    const box=el.getBoundingClientRect(),rows=[...el.querySelectorAll('button')].slice(0,2).map(b=>{
      const r=b.getBoundingClientRect(),y=Math.floor(r.top-box.top+r.height/2);
      return pixel(4,y);
    });
    return {current:rows[0],other:rows[1]};
  },Array.from(menuPng));
  check('Save hover highlights its actual HASH format',await current.count()===1&&await current.textContent()==='Frame scene (.hash)'&&highlight.current.slice(0,3).join(',')==='58,58,58'&&highlight.other.slice(0,3).join(',')==='38,38,38',highlight);
  await page.keyboard.press('Escape');await page.locator('#btnSave').focus();for(let i=0;i<=labels.indexOf('Save incremental (+1)');i++)await page.keyboard.press('ArrowDown');
  check('Incremental menu remains keyboard accessible',await page.evaluate(()=>document.activeElement.textContent==='Save incremental (+1)'));await page.keyboard.press('Escape');
  await page.evaluate(installTestSavePicker);
  await timed('First HASH Save to completed write',1500,async()=>{await page.locator('#btnSave').click();await page.waitForFunction(()=>__saves.length===1&&__saves[0].closed);});
  for(let i=0;i<2;i++)await timed('Explicit HASH Save As '+(i+1),1500,async()=>{await menu();await page.getByRole('menuitem',{name:'Frame scene (.hash)',exact:true}).click();await page.waitForFunction(n=>__saves.length===n&&__saves.at(-1).closed,i+2);});
  check('Every explicit HASH selection opens a fresh chooser',await page.evaluate(()=>__filePickers.length===3));
  await timed('Plain Save reuses HASH handle',1000,async()=>{await page.locator('#btnSave').click();await page.waitForFunction(()=>__saves.length===4&&__saves.at(-1).closed);});check('Plain Save does not reopen the chooser',await page.evaluate(()=>__filePickers.length===3));
  await timed('Dropdown incremental HASH Save',1500,async()=>{await menu();await page.getByRole('menuitem',{name:'Save incremental (+1)',exact:true}).click();await page.waitForFunction(()=>__saves.length===5&&__saves.at(-1).closed);});
  check('Incremental dropdown advances native filename',await page.evaluate(()=>sceneFileName==='scene_001.hash'&&__filePickers.length===4));
  await call('mesh.create',{vertices:[0,0,0,10,0,0,0,10,0],indices:[0,1,2]});await menu();await page.getByRole('menuitem',{name:'STL mesh (.stl)',exact:true}).click();await page.waitForFunction(()=>__saves.length===6&&__saves.at(-1).closed);await menu();
  check('Save still highlights HASH after an STL export',await page.locator('#menu button[aria-current=true]').textContent()==='Frame scene (.hash)');
  await timed('Dropdown incremental STL Save',1500,async()=>{await page.getByRole('menuitem',{name:'Save incremental (+1)',exact:true}).click();await page.waitForFunction(()=>__saves.length===7&&__saves.at(-1).closed);});
  check('Incremental retains the last completed export format',await page.evaluate(()=>sceneFileName==='scene_002.stl'&&lastSavedFormat==='stl'));
  await page.evaluate(()=>__cancelSave=true);await menu();await page.getByRole('menuitem',{name:'Frame scene (.hash)',exact:true}).click();await page.waitForFunction(()=>__filePickers.length===7);
  check('Cancelled Save As retains the target and format',await page.evaluate(()=>sceneFileName==='scene_002.stl'&&lastSavedFormat==='stl'&&__saves.length===7));
  await call('scene.new');
  for(const populated of [false,true]){
   if(populated)await call('scene.create',{type:'group'});
   await page.locator('#tlTotal').fill('2');await page.locator('#tlTotal').press('Enter');await call('animation.seek',{frame:0});await call('animation.loop',{enabled:false});
   await timed((populated?'Object scene':'Empty scene')+' stops with Loop off',1000,async()=>{await page.locator('#tlPlay').click();await page.waitForFunction(()=>document.querySelector('#tlPlay').getAttribute('aria-pressed')==='false');});
   let status=await call('animation.inspect');check('Loop off holds the final frame '+populated,!status.playing&&status.frame===2&&await page.locator('#tlSpeed').textContent()==='frame',status);
   await call('animation.seek',{frame:0});await call('animation.loop',{enabled:true});await page.locator('#tlPlay').click();await page.waitForTimeout(180);status=await call('animation.inspect');check('Loop on keeps playing '+populated,status.playing&&status.loop,status);await call('animation.pause');
  }
  await call('scene.new');return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Project files
export async function projectFilesBrowserChecks(pool) {
  return (async () => {
    const {serve, ready, chromium} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const directory=await mkdtemp(join(tmpdir(),'frame-project-team-'));
const names=['printer.hash','head.hash','gantry.hash','draft.hash'];
const [assembly,head,gantry,draft]=names.map(name=>join(directory,name));
const server=await serve(),host=await startFileHost({paths:[assembly,head,gantry,draft],origin:server.url});
const browser=await chromium.launch({channel:'chrome',executablePath:process.env.FRAME_BROWSER||undefined,headless:true,
  args:['--enable-unsafe-webgpu','--enable-features=WebMCPTesting','--enable-blink-features=WebMCP,WebMCPTesting','--disable-background-timer-throttling','--disable-renderer-backgrounding']});
const errors=[];
const call=(page,name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
const files=page=>call(page,'scene.file');
const objects=async page=>(await call(page,'scene.inspect')).objects;
const find=async(page,id)=>(await objects(page)).find(n=>n.hash===id);
function pass(name){console.log('PASS',name);}
async function editor(){
  const context=await browser.newContext({viewport:{width:1280,height:850},deviceScaleFactor:1}),page=await context.newPage();
  page.on('pageerror',e=>errors.push(e.message));
  await page.goto(server.url);await ready(page);
  await call(page,'scene.host.connect',{url:host.url,token:host.token});return page;
}
try{
  const writer=await editor(),observer=await editor(),headEditor=await editor(),gantryEditor=await editor();
  assert.equal(await observer.evaluate(()=>frameEngine.renderer.device.adapterInfo.isFallbackAdapter),false);
  pass('Four independent Frame documents use hardware WebGPU at DPR 1');
  const cdp=await writer.context().newCDPSession(writer),tools=new Map();
  cdp.on('WebMCP.toolsAdded',({tools:items})=>items.forEach(t=>tools.set(t.name,t)));
  await cdp.send('WebMCP.enable');await writer.waitForFunction(()=>typeof document.modelContext?.registerTool==='function');
  assert.ok(tools.has('scene_file_wait')&&tools.has('app_describe')&&tools.has('scene_create'),[...tools.keys()].join());
  async function siteTool(name,input={}){
    const reply=once(cdp,'WebMCP.toolResponded',{signal:AbortSignal.timeout(15000)});
    const id=await cdp.send('WebMCP.invokeTool',{frameId:tools.get(name).frameId,toolName:name,input});
    const [event]=await reply;
    assert.equal(event.invocationId,id.invocationId);assert.equal(event.status,'Completed',JSON.stringify(event));
    return event;
  }
  const help=await call(writer,'app.describe');
  await siteTool('scene_create',{type:'group',name:'WebMCP proof'});
  assert.ok((await objects(writer)).some(n=>n.name==='WebMCP proof'));
  await call(writer,'scene.new');
  const describe=await siteTool('app_describe');
  assert.ok(JSON.stringify(describe).includes('phone stand'));
  await writer.keyboard.press('F1');assert.equal(await writer.locator('#frame-help-people').innerText(),help.help.people);
  assert.equal(await writer.locator('#frame-help-ai').innerText(),help.help.assistants);await writer.keyboard.press('Escape');
  pass('Real Chrome WebMCP invocation and F1 share the same instructions');
  const pin=await call(headEditor,'scene.create',{type:'cube',name:'Head',params:{'size x':20}});
  await call(headEditor,'scene.saveAs',{path:head,createOnly:true});
  const partBytes=await readFile(head);
  await assert.rejects(call(gantryEditor,'scene.saveAs',{path:head,createOnly:true}),/changed since it was opened/);
  assert.deepEqual(await readFile(head),partBytes);
  const rail=await call(gantryEditor,'scene.create',{type:'cube',name:'Rail'});
  await call(gantryEditor,'scene.saveAs',{path:gantry});
  const holder=await call(writer,'scene.create',{type:'group',name:'Printer'});
  await call(writer,'scene.saveAs',{path:assembly});
  const link=await call(writer,'scene.create',{type:'instance',parent:holder.hash,params:{file:'head.hash'}});
  await call(writer,'scene.create',{type:'instance',parent:holder.hash,params:{file:'gantry.hash'}});
  await call(writer,'scene.save');
  await call(observer,'scene.open',{path:assembly});
  assert.equal((await find(observer,link.hash)).file.status,'ready');
  const stale=await siteTool('scene_file_reload',{baseVersion:'previous',version:'stale'});
  assert.ok(JSON.stringify(stale).includes('FILE_CONFLICT'));
  await call(observer,'scene.select',{ids:[holder.hash]});
  const view=await observer.evaluate(()=>Array.from(frameEngine.viewState));
  const beforeParts=(await files(observer)).sync.cursor;
  await Promise.all([call(headEditor,'scene.update',{id:pin.hash,name:'Long head',params:{'size x':45}}),
    call(gantryEditor,'scene.update',{id:rail.hash,name:'Long rail'})]);
  await Promise.all([call(headEditor,'scene.save'),call(gantryEditor,'scene.save')]);
  await observer.waitForFunction(id=>frameFiles.source(frameNodeByHash(id))&&frameEngine.scene.meshes.some(m=>m.hashId===id&&m.localBoundsMax[0]===45),link.hash,{timeout:15000});
  pass('Independent part saves refresh assembly placements across browser profiles');
  const partEvents=[];
  let cursor=beforeParts;
  for(let i=0;i<2;i++){
    const result=await call(observer,'scene.file.wait',{after:cursor,timeoutMs:5000});
    assert.ok(!result.timedOut&&!result.missed);cursor=result.cursor;
    const event=(await call(observer,'scene.file.changes',{cursor,limit:1})).lastChange;
    assert.equal(event.kind,'linked');partEvents.push(event.file.split(/[\\/]/).pop());
    assert.ok(event.total>=1&&event.changes.length===1);
  }
  assert.deepEqual(partEvents.sort(),['gantry.hash','head.hash']);
  const current=await files(observer);assert.equal(current.sync.dirty,false);
  pass('Both linked saves are replayable by cursor, with property and object changes');
  await call(writer,'scene.update',{id:holder.hash,name:'Printer Mk 2'});
  const waiting=call(observer,'scene.file.wait',{after:current.sync.cursor,timeoutMs:15000});
  await writer.locator('#btnSave').click();
  const update=await waiting;
  await observer.waitForFunction(id=>frameNodeByHash(id)?.name==='Printer Mk 2',holder.hash,{timeout:15000});
  const changed=(await files(observer)).sync;
  assert.ok(changed.lastChange.changes.some(item=>item.id===holder.hash&&item.fields.includes('name')),JSON.stringify(changed));
  assert.equal(changed.dirty,false);assert.ok(!update.timedOut);
  assert.deepEqual((await call(observer,'scene.inspect')).selection.objects.map(n=>typeof n==='string'?n:n.hash),[holder.hash]);
  const afterView=await observer.evaluate(()=>Array.from(frameEngine.viewState));assert.ok(afterView.every((n,i)=>Math.abs(n-view[i])<1e-4));
  pass('Toolbar Save wakes the observer, refreshes the root, preserves view and selection, and reports exact changes');
  await Promise.all([call(writer,'scene.update',{id:holder.hash,name:'Writer draft'}),call(observer,'scene.update',{id:holder.hash,name:'Observer draft'})]);
  const outcome=await Promise.allSettled([call(writer,'scene.save'),call(observer,'scene.save')]);
  assert.equal(outcome.filter(x=>x.status==='fulfilled').length,1,JSON.stringify(outcome));
  const [winning,losing]=outcome[0].status==='fulfilled'?[writer,observer]:[observer,writer];
  const winningName=(await find(winning,holder.hash)).name, losingName=(await find(losing,holder.hash)).name;
  const beforeCopy=await readFile(assembly);
  await call(losing,'scene.file.sync');
  const conflict=await files(losing);assert.equal(conflict.sync.state,'conflict');assert.ok(conflict.sync.dirty);
  assert.ok(await losing.locator('#frame-project-reload').isVisible());assert.notEqual(winningName,losingName);
  const conflictNotice=await losing.evaluate(()=>{const el=document.querySelector('#frame-project-notice'),host=document.querySelector('#frame-engine-host'),r=el.getBoundingClientRect(),hr=host.getBoundingClientRect(),css=getComputedStyle(el);return {left:Math.round(r.left-hr.left),top:Math.round(r.top-hr.top),padding:css.padding,border:css.borderWidth,background:css.backgroundColor,dismiss:!!document.querySelector('#frame-project-dismiss'),closeButtons:[...el.querySelectorAll('button')].filter(b=>/dismiss|close|×/i.test((b.getAttribute('aria-label')||'')+b.textContent)).length};});
  assert.ok(conflictNotice.left===8&&conflictNotice.top===8&&conflictNotice.padding==='0px'&&conflictNotice.border==='0px'&&conflictNotice.background==='rgba(0, 0, 0, 0)'&&!conflictNotice.dismiss&&conflictNotice.closeButtons===0,JSON.stringify(conflictNotice));
  await assert.rejects(call(losing,'scene.file.reload',{baseVersion:conflict.sync.baseVersion,version:'stale'}),/review/i);
  assert.equal((await find(losing,holder.hash)).name,losingName);
  await call(losing,'scene.saveAs',{path:draft});assert.deepEqual(await readFile(assembly),beforeCopy);
  await call(losing,'scene.open',{path:draft});assert.equal((await find(losing,holder.hash)).name,losingName);
  pass('Competing saves publish one winner, retain the losing draft, reject stale reload and save a separate copy');
  await call(losing,'scene.open',{path:assembly});
  await call(losing,'scene.update',{id:holder.hash,name:'Local draft'});
  await call(winning,'scene.update',{id:holder.hash,name:'Published frame'});await call(winning,'scene.save');
  const syncSaves=await losing.evaluate(async()=>{
    let saves=0;const orig=frameEngine.saveHash;frameEngine.saveHash=function(...a){saves++;return orig.apply(this,a);};
    try{await frameAI.call('scene.file.sync');return saves;}finally{frameEngine.saveHash=orig;}
  });
  assert.equal(syncSaves,0);
  await losing.locator('#frame-project-reload').click();
  await losing.waitForFunction(id=>FrameProjectFile.status().state==='current'&&frameNodeByHash(id)?.name==='Published frame',holder.hash);
  const stampChecks=await losing.evaluate(async id=>{
    const stamp=()=>frameEngine.fileEditStamp,clean=stamp();
    if(FrameProjectFile.status().dirty)return {ok:false,step:'initial'};
    await frameAI.call('edit.history',{action:'undo'});await frameAI.call('edit.history',{action:'redo'});
    if(stamp()!==clean||FrameProjectFile.status().dirty)return {ok:false,step:'empty-undo-redo'};
    await frameAI.call('scene.select',{ids:[id]});await frameAI.call('scene.select',{ids:[]});
    if(stamp()!==clean||FrameProjectFile.status().dirty)return {ok:false,step:'selection'};
    setTimelineFrame(4);
    const afterFrame=stamp();if(afterFrame===clean||!FrameProjectFile.status().dirty)return {ok:false,step:'timeline-frame'};
    setTimelineFrame(0);
    if(stamp()!==clean||FrameProjectFile.status().dirty)return {ok:false,step:'timeline-frame-restore'};
    document.getElementById('btnBrowser').click();
    const afterFold=stamp();if(afterFold===clean||!FrameProjectFile.status().dirty)return {ok:false,step:'fold-all'};
    document.getElementById('btnBrowser').click();
    const afterUnfold=stamp();if(afterUnfold===afterFold||!FrameProjectFile.status().dirty)return {ok:false,step:'unfold-all'};
    return {ok:true};
  },holder.hash);
  assert.deepEqual(stampChecks,{ok:true});
  await call(losing,'scene.open',{path:assembly});
  pass('Explicit reload resolves the reviewed conflict through the human UI');
  const copy=await readFile(assembly);
  await rm(assembly);
  await losing.waitForFunction(()=>FrameProjectFile.status().state==='error',{},{timeout:6500});
  await assert.rejects(call(losing,'scene.save'));
  assert.equal((await find(losing,holder.hash)).name,'Published frame');
  await writeFile(assembly,copy);
  await losing.waitForFunction(()=>FrameProjectFile.status().state==='current',{},{timeout:6500});
  pass('A removed project retains the open model and recovers after the file returns');

  const participants=await Promise.all(Array.from({length:16},async()=>{
    const response=await fetch(host.url+'connect',{method:'POST',headers:{Origin:server.url,Authorization:'Bearer '+host.token,'Content-Type':'application/json'},body:'{}'});
    assert.equal(response.status,200);return (await response.json()).session;
  }));
  assert.equal(new Set(participants).size,16);pass('A shared project accepts sixteen additional independent sessions');
  await Promise.all([writer,observer,headEditor,gantryEditor].map(p=>p.context().close()));

  const native=await browser.newContext({viewport:{width:1280,height:850},deviceScaleFactor:1});
  const first=await native.newPage(),second=await native.newPage();
  for(const page of [first,second]){page.on('pageerror',e=>errors.push(e.message));await page.goto(server.url);await ready(page);}
  const payload=await Promise.all([assembly,head,gantry].map(async(path,i)=>[names[i],(await readFile(path)).toString('base64')]));
  await first.evaluate(async payload=>{
    const root=await navigator.storage.getDirectory(),folder=await root.getDirectoryHandle('project',{create:true});
    for(const [name,base64] of payload){const h=await folder.getFileHandle(name,{create:true}),out=await h.createWritable();await out.write(Uint8Array.from(atob(base64),c=>c.charCodeAt(0)));await out.close();}
  },payload);
  for(const p of [first,second]){
    await p.evaluate(async()=>{
      const folder=await (await navigator.storage.getDirectory()).getDirectoryHandle('project');
      window.showOpenFilePicker=async()=>[await folder.getFileHandle('printer.hash')];
      window.showDirectoryPicker=async()=>folder;
      window.showSaveFilePicker=async()=>folder.getFileHandle('local-copy.hash',{create:true});
    });
    await p.bringToFront();await p.locator('#btnOpen').click();
    await p.waitForFunction(()=>FrameProjectFile.status().state==='current');
    if(await p.locator('#frame-project-folder').isVisible())await p.locator('#frame-project-folder').click();
    await p.waitForFunction(id=>!frameFiles.busy&&frameEngine.idle&&frameFiles.state(frameNodeByHash(id)).status==='ready',link.hash,{timeout:20000});
    assert.equal((await files(p)).host,false);
  }
  await call(first,'scene.update',{id:holder.hash,name:'Native folder update'});
  await first.locator('#btnSave').click();
  await second.waitForFunction(id=>FrameProjectFile.status().lastChange?.kind==='updated'&&frameEngine.idle&&frameNodeByHash(id)?.name==='Native folder update',holder.hash,{timeout:20000});
  const updateNotice=await second.evaluate(()=>{const el=document.querySelector('#frame-project-notice'),host=document.querySelector('#frame-engine-host'),r=el.getBoundingClientRect(),hr=host.getBoundingClientRect(),css=getComputedStyle(el);return {hidden:el.hidden,left:Math.round(r.left-hr.left),top:Math.round(r.top-hr.top),padding:css.padding,border:css.borderWidth,background:css.backgroundColor,dismiss:!!document.querySelector('#frame-project-dismiss')};});
  assert.ok(!updateNotice.hidden&&updateNotice.left===8&&updateNotice.top===8&&updateNotice.padding==='0px'&&updateNotice.border==='0px'&&updateNotice.background==='rgba(0, 0, 0, 0)'&&!updateNotice.dismiss,JSON.stringify(updateNotice));
  await second.waitForFunction(()=>document.querySelector('#frame-project-notice')?.hidden===true,{},{timeout:4500});
  await call(first,'scene.update',{id:holder.hash,name:'Native saved'});
  await call(second,'scene.update',{id:holder.hash,name:'Native draft'});
  await call(first,'scene.save');
  await assert.rejects(call(second,'scene.save'),/changed on disk/);
  await second.locator('#frame-project-copy').click();
  await second.waitForFunction(()=>document.title==='Frame - local-copy.hash');
  assert.equal((await find(second,holder.hash)).name,'Native draft');
  assert.equal((await find(first,holder.hash)).name,'Native saved');
  pass('Ordinary Open and Save bind real browser handles, resolve a granted folder and keep a conflict copy');
  await zooFixture('engineering');
  const scale=await first.evaluate(async()=>{
    const file=await (await fetch('/tests/results/engineering-zoo-10k.hash')).blob();
    const start=performance.now(),before=await createFrameFileIndex().read(file);
    const [id]=before.names.keys(),key=FrameHash.address(id,'name'),reader=FrameHash.reader(file),row=(await reader.index()).get(key);
    const rename=await FrameHash.pack({id:key,type:FrameHash.T.text,value:'Revised part'});
    const next=new Blob([file.slice(0,row.offset-26),rename.blob,file.slice(row.offset+row.length)]);
    const after=await createFrameFileIndex().read(next),diff=frameCompareFileIndexes(before,after);
    return {count:before.owners.length,bytes:file.size,changes:diff.length,field:diff[0]?.fields,name:diff[0]?.name,ms:Math.round(performance.now()-start)};
  });
  assert.ok(scale.count>=10000);assert.equal(scale.changes,1);assert.deepEqual(scale.field,['name']);assert.equal(scale.name,'Revised part');
  pass('Located one renamed object among '+scale.count+' persisted objects ('+scale.bytes+' bytes, '+scale.ms+' ms)');
  await native.close();
  assert.deepEqual(errors,[]);pass('No browser exceptions');
}finally{await browser.close();await host.close();await server.close();await rm(directory,{recursive:true,force:true});}
    return finalizeCapturedScript("projectFilesBrowser", _logs, _exitCode);
  })();
}

// Import performance feedback
const {releaseFixtureExpectation, importPerformanceChecks} = (() => {
  const releaseFixtures={
 'task5-b01ddb1d-10026344':{sha256:'b01ddb1dd9a2bf78241ec689179e2e1a5e99221a9376489be727aeb5b9c4365d',triangles:10026344,finger:548},
 'migrated-74c23020':{sha256:'74c23020d18f86c84ce1d885d5c4c2221d239109ac66578aeb745307c5250fd8',triangles:10005308,finger:308,
  // The migrated file centers the sphere within the corner-origin cube. Counts and digests reflect CAD ruled-cell stitching and revolved surface evaluation (37242552+).
  boolean:{vertices:364,triangles:744,volume:209824.2061741426,positions:'7b7bf6f9ae551fd08534ba48c1031c8c2b5cfb5832b15a327d2fb3c07c27a5a9',indices:'9432569ad4a5f6c73d6b5a378af3381b1b5d47912fd591b617bcb23e9f42fdfc'}},
};
function releaseFixtureExpectation(profile,input,check){
 const expected=releaseFixtures[profile];
 check('Release fixture profile is supported',profile==='legacy-10019216'||!!expected,profile);
 if(!expected)return 10013268;
 const matches=v=>v.sha256===expected.sha256&&v.objects===1000&&v.triangles===expected.triangles&&v.finger===expected.finger;
 check('Frozen release fixture identity and topology',matches(input),input);
 for(const [key,value]of [['sha256','0'],['objects',999],['triangles',10010270],['finger',250]])check('Fixture rejects incorrect '+key,!matches({...input,[key]:value}));
 return expected.triangles;
}
async function importPerformanceChecks(page){
 const checks=[],timings=[],expectedConsoleErrors=[],call=(n,a={})=>page.evaluate(async([n,a])=>{const result=await frameAI.call(n,a);return n==='scene.open'?frameAI.call('scene.inspect'):result;},[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const t=performance.now(),value=await fn(),ms=performance.now()-t;timings.push({name,ms,limit});check(name+' latency budget',ms<limit,{ms,limit});return value;};
 try{
  const vaseMtlUrl=new URL('tests/scenes/%3F%3F%3F%3F%20%3F%3F%3F%3F%3F%3F.mtl',page.url()).href;
  const vaseMtlResponse=page.waitForResponse(r=>r.url()===vaseMtlUrl&&r.request().method()==='GET',{timeout:8000});
  const [vase,vaseMtl]=await Promise.all([measure('vase OBJ import',5000,()=>call('scene.open',{url:'tests/scenes/vase.obj'})),vaseMtlResponse]);
  if(vaseMtl.status()===404)expectedConsoleErrors.push({text:'Failed to load resource: the server responded with a status of 404 (Not Found)',url:vaseMtl.url(),count:1});
  check('User vase opens as one finite 229682 triangle mesh',vase.objects.length===1&&vase.stats.triangles===229682&&!(vase.objects[0].buildError),vase.stats);
  const helmet=await measure('helmet import',3000,()=>call('scene.open',{url:'tests/scenes/DamagedHelmet/DamagedHelmet.gltf'})),n=helmet.objects[0],m=helmet.materials[0],uv=await call('diagnostics.appearance',{id:n.hash,corners:[0,1,2,300]});check('Helmet separates emissive and metal/rough maps from scalar emission',m.emm===0&&m.colorAsset&&m.emissionAsset&&m.metalRoughAsset,m);
  const fresh=await measure('material creation after image import',1000,()=>call('material.create',{name:'Fresh scalar material',params:{h:180,s:50,l:50}})),freshMaterial=(await call('scene.inspect')).materials.find(m=>m.uid===fresh.uid);check('New scalar material does not inherit imported emission or metal/rough images',!freshMaterial.emissionAsset&&!freshMaterial.metalRoughAsset,freshMaterial);
  await page.locator('#tabMaterialMgr').click();const tab=await page.evaluate(()=>activeTab);await measure('UV tag click',500,()=>page.locator(`[data-id="${n.id}"] .ob-tag.uv`).click());check('UV tag leaves current manager tab open',await page.evaluate(()=>activeTab)===tab);
  const glb=await measure('custom GLB export',3000,()=>call('scene.export',{format:'glb',includeData:true}));const bytes=Buffer.from(glb.base64,'base64'),view=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength),jsonSize=view.getUint32(12,true),doc=JSON.parse(bytes.subarray(20,20+jsonSize).toString());check('GLB has aligned chunks, embedded images, opaque PBR and UV accessors',view.getUint32(0,true)===0x46546c67&&view.getUint32(8,true)===bytes.length&&jsonSize%4===0&&doc.images.length===5&&doc.materials.some(m=>m.normalTexture&&m.occlusionTexture)&&doc.materials.every(m=>m.alphaMode==='OPAQUE')&&doc.meshes[0].primitives.every(p=>p.attributes.NORMAL!==undefined&&p.attributes.TEXCOORD_0!==undefined),{bytes:bytes.length,images:doc.images.length});
  const round=await measure('custom GLB import',3000,()=>call('scene.open',{name:'helmet-roundtrip.glb',base64:glb.base64})),roundUV=await call('diagnostics.appearance',{id:round.objects[0].hash,corners:[0,1,2,300]});check('GLB roundtrip preserves UV seams, topology, meter scale and texture channels',round.stats.triangles===helmet.stats.triangles&&uv.uv.sha256===roundUV.uv.sha256&&round.materials.some(m=>m.emissionAsset&&m.metalRoughAsset)&&round.objects[0].bounds.max.every((v,k)=>Math.abs(v-n.bounds.max[k])<.001),{before:uv.uv,after:roundUV.uv});
  const escaped=await measure('GLB escaped resource keys',3000,()=>page.evaluate(async()=>{
    const url=new URL('tests/scenes/DamagedHelmet/DamagedHelmet.gltf',location);
    const source=(await(await fetch(url)).text()).replaceAll('"uri"','"u\\u0072i"');
    const json=new TextEncoder().encode(source),glb=new Uint8Array(20+Math.ceil(json.length/4)*4).fill(32);
    const view=new DataView(glb.buffer);
    [0x46546c67,2,glb.length,glb.length-20,0x4e4f534a].forEach((v,i)=>view.setUint32(i*4,v,true));
    glb.set(json,20);
    await frameEngine.loadFile(new File([glb],'escaped.glb'),{baseURL:url.href});
    return frameAI.call('scene.inspect');
  }));
  check('Escaped GLB URI keys resolve companion BIN and images',escaped.stats.triangles===helmet.stats.triangles&&escaped.materials.some(m=>m.colorAsset&&m.emissionAsset&&m.metalRoughAsset));
  const source=JSON.parse(await readFile(new URL('./scenes/material-selects.gltf',import.meta.url),'utf8'));delete source.materials[0].pbrMetallicRoughness.baseColorTexture;const plain=await measure('unused UV import',1000,()=>call('scene.open',{name:'unused-uv.gltf',base64:Buffer.from(JSON.stringify(source)).toString('base64')}));check('Unused glTF UV accessor creates no UV tag',plain.objects.every(n=>n.tags.every(t=>t.kind!=='uv')));
  // A known constant UV samples red; cube mapping would hit the other colored texels.
  const fixture=await page.evaluate(()=>{const canvas=document.createElement('canvas');canvas.width=canvas.height=2;const ctx=canvas.getContext('2d');ctx.fillStyle='#00ff00';ctx.fillRect(0,0,2,2);ctx.fillStyle='#ff0000';ctx.fillRect(0,0,1,1);const p=new Float32Array([-1,-1,0,1,-1,0,1,1,0,-1,1,0]),uv=new Float32Array(8).fill(.25),ix=new Uint32Array([0,1,2,0,2,3]),bytes=new Uint8Array(p.byteLength+uv.byteLength+ix.byteLength);bytes.set(new Uint8Array(p.buffer));bytes.set(new Uint8Array(uv.buffer),p.byteLength);bytes.set(new Uint8Array(ix.buffer),p.byteLength+uv.byteLength);return {asset:{version:'2.0'},scene:0,scenes:[{nodes:[0]}],nodes:[{mesh:0}],meshes:[{primitives:[{attributes:{POSITION:0,TEXCOORD_0:1},indices:2,material:0}]}],materials:[{emissiveFactor:[1,1,1],emissiveTexture:{index:0},pbrMetallicRoughness:{baseColorFactor:[0,0,0,1],metallicFactor:0,roughnessFactor:1}}],images:[{uri:canvas.toDataURL()}],textures:[{source:0}],buffers:[{byteLength:bytes.length,uri:'data:application/octet-stream;base64,'+btoa(String.fromCharCode(...bytes))}],bufferViews:[{buffer:0,byteLength:p.byteLength},{buffer:0,byteOffset:p.byteLength,byteLength:uv.byteLength},{buffer:0,byteOffset:p.byteLength+uv.byteLength,byteLength:ix.byteLength}],accessors:[{bufferView:0,componentType:5126,count:4,type:'VEC3'},{bufferView:1,componentType:5126,count:4,type:'VEC2'},{bufferView:2,componentType:5125,count:6,type:'SCALAR'}]};});
  const swatch=await call('scene.open',{name:'emissive-uv.gltf',base64:Buffer.from(JSON.stringify(fixture)).toString('base64')});await call('view.set',{index:0,single:true,shading:'solid',mode:'object',focus:swatch.objects[0].hash});await call('scene.create',{type:'render',params:{realtime:'off'}});const render=await measure('UV Camera export',15000,()=>call('render.export',{kind:'image',download:false})),pixels=await call('render.pixels',{points:[[.5,.5],[.48,.5],[.52,.5]]});check('Camera output samples the imported UV and emissive texture',render.bytes>0&&pixels.colors.every(c=>c[0]>c[1]*2&&c[0]>c[2]*2),{render,pixels});await call('render.stop');
  const sha256=createHash('sha256').update(await readFile(new URL('./scenes/release-1000-10m.hash',import.meta.url))).digest('hex');
  const fixtureProfile=process.env.FRAME_RELEASE_FIXTURE_PROFILE??Object.keys(releaseFixtures).find(key=>releaseFixtures[key].sha256===sha256)??'legacy-10019216';
  await call('scene.open',{url:await currentReleaseFixture()});
  let state=await call('scene.inspect');
  const curvedFinger=state.objects.find(n=>n.type==='spline_patch'&&n.name==='Finger - curved spline patch');
  const stock=state.objects.filter(n=>n.type==='tree'||n.type==='car');
  const tree=stock.find(n=>n.type==='tree'),car=stock.find(n=>n.type==='car');
  const stockDetails=stock.map(({hash,type,params,mesh,buildError})=>({hash,type,params,mesh,buildError}));
  const bushTriangles=tree?await page.evaluate(params=>FramePlants.makePlant(FramePlants.settings(params)).indices.length/3,tree.params):0;
  check('Current fixture copy rebuilds both retired stock references',
    stock.length===2&&tree?.params?.type==='bush'&&tree.params.detail==='procedural'&&
    bushTriangles>0&&tree.mesh?.triangles===bushTriangles&&car?.mesh?.triangles===1744&&!tree.buildError&&!car.buildError,stockDetails);
  const stockGeometry=await Promise.all(stock.map(async({hash,type})=>{
    const {finite,indicesValid}=await call('diagnostics.mesh',{id:hash,geometry:true});
    return {type,finite,indicesValid};
  }));
  check('Both rebuilt stock meshes have finite positions and valid indices',
    stockGeometry.every(o=>o.finite&&o.indicesValid),stockGeometry);
  // The original low Bush and sedan contributed 3000 and 754 triangles.
  const triangles=state.stats.triangles-tree.mesh.triangles-car.mesh.triangles+3000+754;
  const expectedTriangles=releaseFixtureExpectation(fixtureProfile,{sha256,objects:state.objects.length,triangles,finger:curvedFinger?.mesh?.triangles},check);
  const expectedFinger=releaseFixtures[fixtureProfile]?.finger??548;
  check('Stress scene retains 1000 objects and rebuilds the curved finger from its cage',
    state.objects.length===1000&&triangles===expectedTriangles&&curvedFinger?.mesh?.triangles===expectedFinger,state.stats);
  const expectedBoolean=releaseFixtures[fixtureProfile]?.boolean??{vertices:64,triangles:124,volume:888781.2351014476};
  const cornerBoolean=state.objects.find(n=>n.type==='boolean'&&n.params.op==='subtract'),cornerCube=state.objects.find(n=>n.type==='cube'&&n.parent===cornerBoolean?.hash),cornerOrigin=cornerCube?.worldMatrix.slice(12,15),booleanReport=cornerBoolean?.evaluation?.report;
  check('Stress Boolean uses the current corner-origin Cube contract',cornerCube?.bounds.min.every((v,k)=>Math.abs(v-cornerOrigin[k])<1e-8)&&cornerCube.bounds.max.every((v,k)=>Math.abs(v-cornerOrigin[k]-100)<1e-8)&&cornerBoolean.mesh.triangles===expectedBoolean.triangles&&booleanReport?.topologyValid&&booleanReport.watertight&&!booleanReport.newDefectCount,{cube:cornerCube?.bounds,triangles:cornerBoolean?.mesh?.triangles,topologyValid:booleanReport?.topologyValid,watertight:booleanReport?.watertight,defects:booleanReport?.newDefectCount});
  const cornerGeometry=await call('diagnostics.mesh',{id:cornerBoolean.hash,geometry:true});check('Stress Boolean matches independently verified fixture geometry',cornerGeometry.finite&&cornerGeometry.indicesValid&&cornerGeometry.vertices===expectedBoolean.vertices&&cornerGeometry.triangles===expectedBoolean.triangles&&Math.abs(cornerGeometry.signedVolume-expectedBoolean.volume)<1,cornerGeometry);
  if(expectedBoolean.positions)check('Migrated Boolean retains exact positions and indices',cornerGeometry.positionsSHA256===expectedBoolean.positions&&cornerGeometry.indicesSHA256===expectedBoolean.indices,cornerGeometry);
  const scrolling=await browserScrollChecks(page);checks.push(...scrolling.checks);timings.push(...scrolling.timings);
  const human=state.objects.find(n=>n.type==='human');if(!human)throw Error('Stress fixture needs the tagged Human');await call('scene.select',{ids:[human.hash]});const tagbox=page.locator(`[data-id="${human.id}"] .ob-tagbox`);await tagbox.scrollIntoViewIfNeeded();const tagRect=await tagbox.boundingBox();const treeCost=await page.evaluate(()=>{const start=performance.now();renderTree();return performance.now()-start;});check('1000 row browser rebuild stays within 120 ms',treeCost<120,{ms:treeCost});await page.evaluate(()=>{window.__panMutations=0;window.__panObserver=new MutationObserver(rows=>__panMutations+=rows.filter(r=>r.type==='childList').length);__panObserver.observe(document.getElementById('obInner'),{childList:true,subtree:true});});const panBefore=await tagbox.locator('.ob-tags').getAttribute('style'),panAt=[tagRect.x+tagRect.width/2,tagRect.y+8],panStarted=performance.now();await page.mouse.move(...panAt);await page.mouse.down({button:'middle'});for(let i=1;i<=12;i++)await page.mouse.move(panAt[0]+i*4,panAt[1]);await page.mouse.up({button:'middle'});const panMs=performance.now()-panStarted,panAfter=await tagbox.locator('.ob-tags').getAttribute('style'),mutations=await page.evaluate(()=>{__panObserver.disconnect();return __panMutations;});timings.push({name:'1000 object Human tag pan',ms:panMs,limit:700});check('Heavy tag pan changes existing spans without rebuilding the tree',mutations===0&&panBefore!==panAfter&&panMs<700,{mutations,panMs,panBefore,panAfter});
  const candidates=state.objects.filter(n=>n.type==='mesh'&&n.mesh&&n.visible),target=candidates.at(-10);check('Stress mesh objects are spread across XZ instead of clustered at origin',candidates.filter(n=>Math.abs(n.bounds.center[0])<800&&Math.abs(n.bounds.center[2])<800).length<20&&new Set(candidates.map(n=>Math.floor(n.bounds.center[0]/550))).size>=25,{center:candidates.filter(n=>Math.abs(n.bounds.center[0])<800&&Math.abs(n.bounds.center[2])<800).length});await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:target.hash});await call('scene.select',{ids:[]});await page.evaluate(()=>{for(const n of nodes)n.folded=true;renderTree();document.getElementById('obScroll').scrollTop=0;});const xy=(await call('view.project',{point:target.bounds.center})).screen;
  // Use the native viewport selection event after the GPU pick; folded ancestry must be revealed.
  await measure('viewport selection reveal',1500,async()=>{await call('selection.pick',{x:xy[0],y:xy[1]});await call('scene.inspect');});state=await call('scene.inspect');const picked=state.objects.find(n=>n.selected);check('Viewport selection expands ancestors and reveals object browser row',!!picked&&await page.locator(`[data-id="${picked.id}"]`).evaluate(el=>{const a=el.getBoundingClientRect(),b=document.getElementById('obScroll').getBoundingClientRect();return a.top>=b.top&&a.bottom<=b.bottom;}),{picked:picked?.name});
  await call('scene.select',{ids:[target.hash]});const box=await page.locator('#frame-gizmo [data-part="move0"]').boundingBox(),x=box.x+box.width*.6,y=box.y+box.height*.5;await page.mouse.move(x,y);await page.mouse.down();const steps=[];for(let i=0;i<20;i++){const t=performance.now();await page.mouse.move(x+8+i*2,y);await page.evaluate(()=>frameEngine.draw(false));steps.push(performance.now()-t);}const frames=await call('diagnostics.frame',{frames:4});await page.mouse.up();await call('scene.inspect');check('1000 object continuous movement avoids visible stalls',steps.slice(2).every(ms=>ms<100)&&steps.reduce((s,v)=>s+v,0)<1500,{steps,frames});await call('edit.history',{action:'undo'});
  await call('view.set',{mode:'vertex'});const r=await page.locator('#frame-engine-canvas').boundingBox();await page.mouse.move(r.x+r.width*.25,r.y+r.height*.25);await page.mouse.down({button:'right'});await page.mouse.move(r.x+r.width*.25+40,r.y+r.height*.25+20,{steps:4});await page.waitForTimeout(600);await page.mouse.up({button:'right'});await page.waitForTimeout(30);check('Finishing right-button navigation opens no context menu',await page.locator('#menu:visible').count()===0);
  const camera=await measure('Camera add in 1000 object scene',1800,()=>call('scene.create',{type:'render',params:{'resolution x':640,'resolution y':360}}));check('Camera is available in the heavy scene',camera.type==='render'&&camera.enabled&&!camera.buildError,camera);const rendered=await measure('1000 object render to completed image',60000,()=>call('render.export',{kind:'image',download:false}));check('1000 objects render without GPU or preparation errors',rendered.bytes>0&&rendered.width===640&&rendered.height===360,rendered);await call('render.stop');
  return {pass:true,checks,timings,expectedConsoleErrors};
 }catch(e){return {pass:false,checks,timings,expectedConsoleErrors,error:e.stack};}
}
  return {releaseFixtureExpectation, importPerformanceChecks};
})();
export {releaseFixtureExpectation, importPerformanceChecks};

// Geometry formats
const {geometryFormatChecks} = (() => {
  const sha=b=>createHash('sha256').update(b).digest('hex');
// Independent fixture reader. Runtime parser/triangulator is never used for the oracle.
function plyReference(bytes){
 const end=bytes.indexOf(Buffer.from('end_header')),start=bytes.indexOf(10,end)+1,header=bytes.subarray(0,start).toString(),format=/format (\S+)/.exec(header)[1],elements=[];let element;
 const types={char:[1,'readInt8'],uchar:[1,'readUInt8'],int8:[1,'readInt8'],uint8:[1,'readUInt8'],short:[2,'readInt16'],ushort:[2,'readUInt16'],int16:[2,'readInt16'],uint16:[2,'readUInt16'],int:[4,'readInt32'],uint:[4,'readUInt32'],int32:[4,'readInt32'],uint32:[4,'readUInt32'],float:[4,'readFloat'],float32:[4,'readFloat'],double:[8,'readDouble'],float64:[8,'readDouble']};
 for(const line of header.split(/\r?\n/)){const p=line.trim().split(/\s+/);if(p[0]==='element'){element={name:p[1],count:+p[2],props:[]};elements.push(element);}if(p[0]==='property')element.props.push(p.slice(1));}
 const tokens=format==='ascii'?bytes.subarray(start).toString().trim().split(/\s+/):null;let at=start,t=0;const read=type=>{if(tokens)return +tokens[t++];const [n,get]=types[type],value=bytes[get+(n>1?(format==='binary_big_endian'?'BE':'LE'):'')](at);at+=n;return value;};
 const vertices=[],faces=[];for(const e of elements)for(let i=0;i<e.count;i++){const record={};for(const prop of e.props)if(prop[0]==='list'){const count=read(prop[1]);record[prop[3]]=Array.from({length:count},()=>read(prop[2]));}else record[prop[1]]=read(prop[0]);if(e.name==='vertex')vertices.push(record.x,record.y,record.z);if(e.name==='face')faces.push(record.vertex_indices||record.vertex_index);}
 const p=Float32Array.from(vertices),bounds={min:[Infinity,Infinity,Infinity],max:[-Infinity,-Infinity,-Infinity]};for(let i=0;i<p.length;i++){const k=i%3;bounds.min[k]=Math.min(bounds.min[k],p[i]);bounds.max[k]=Math.max(bounds.max[k],p[i]);}return {p,faces,triangles:faces.reduce((n,f)=>n+f.length-2,0),bounds,format};
}
async function geometryFormatChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const t=performance.now(),v=await fn(),ms=performance.now()-t;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return v;};
 try{
  const startup=await call('scene.inspect');check('Startup material library contains only Default',startup.materials.length===1&&startup.materials[0].name==='Default',startup.materials);
  check('Open dialog lists supported scenes and their BIN/image companions',await page.locator('#frameSceneFile').getAttribute('accept')==='.hash,.stl,.obj,.gltf,.glb,.ply,.vtk,.3mf,.svg,.step,.stp,.dxf,.bin,image/*');
  await checkPluginTab(page,check);
  await measure('Save dropdown opening',500,()=>page.locator('#btnSave').hover());check('Save hover exposes every Save As format',await page.locator('#menu').isVisible()&&(await page.locator('#menu').innerText()).includes('PLY mesh'));await page.mouse.move(400,500);await page.keyboard.press('Escape');
  await page.evaluate(()=>{window.__pickedFormats=[];window.showSaveFilePicker=async options=>{__pickedFormats.push(options);throw new DOMException('Test cancelled','AbortError');};});
  await page.locator('#btnSave').hover();await page.getByRole('menuitem',{name:'PLY mesh (.ply)',exact:true}).click();await call('scene.inspect');check('Save dropdown chooses PLY once',await page.evaluate(()=>__pickedFormats.length===1&&__pickedFormats[0].suggestedName.endsWith('.ply')));
  const fixtures=JSON.parse(await readFile(new URL('scenes/ply/sources.json',import.meta.url)));
  for(const f of fixtures){
   const bytes=await readFile(new URL('scenes/ply/'+f.name,import.meta.url)),expected=plyReference(bytes);check(f.name+' fixture digest',sha(bytes)===f.sha256);
   const opened=await measure(f.name+' import',8000,()=>call('scene.open',{url:'tests/scenes/ply/'+f.name})),n=opened.objects.find(n=>n.mesh),before=await call('diagnostics.mesh',{id:n.hash,geometry:true});
   check(f.name+' import matches independent source positions/counts/bounds',before.finite&&before.indicesValid&&before.vertices===expected.p.length/3&&before.triangles===expected.triangles&&before.positionsSHA256===sha(Buffer.from(expected.p.buffer))&&['min','max'].every(k=>before.bounds[k].every((v,i)=>Math.abs(v-expected.bounds[k][i])<1e-5)),{actual:before,format:expected.format,triangles:expected.triangles});
   const exported=await measure(f.name+' export',8000,()=>call('scene.export',{format:'ply',includeData:true})),encoded=Buffer.from(exported.base64,'base64'),decoded=plyReference(encoded);check(f.name+' exported binary independently decodes exact vertices/faces',decoded.format==='binary_little_endian'&&sha(Buffer.from(decoded.p.buffer))===before.positionsSHA256&&sha(Buffer.from(Uint32Array.from(decoded.faces.flat()).buffer))===before.indicesSHA256);
   const reopened=await measure(f.name+' reimport',8000,()=>call('scene.open',{name:'roundtrip.ply',base64:exported.base64})),after=await call('diagnostics.mesh',{id:reopened.objects.find(n=>n.mesh).hash,geometry:true});check(f.name+' exact geometry roundtrip',after.positionsSHA256===before.positionsSHA256&&after.indicesSHA256===before.indicesSHA256&&Math.abs(after.signedVolume-before.signedVolume)<1e-5);
  }
  const concave='ply\nformat ascii 1.0\ncomment Reordered double properties, face before vertices, unknown elements\nelement face 1\nproperty list uchar int vertex_indices\nproperty float quality\nelement vertex 5\nproperty double z\nproperty uchar red\nproperty double y\nproperty double x\nelement edge 1\nproperty list uchar int endpoints\nend_header\n5 0 1 2 3 4 0.7\n0 255 0 0\n0 255 0 4\n0 255 4 4\n0 255 2 2\n0 255 4 0\n2 0 1\n';
  const concaveOwner=(await measure('Concave PLY import',1500,()=>call('scene.open',{name:'concave.ply',base64:Buffer.from(concave).toString('base64')}))).objects[0],concaveGeometry=await call('diagnostics.mesh',{id:concaveOwner.hash,geometry:true}),area=await page.evaluate(async id=>{const {vertices:p,indices:ix}=await frameEngine.readGeometry(id);let area=0;for(let i=0;i<ix.length;i+=3){const a=ix[i]*3,b=ix[i+1]*3,c=ix[i+2]*3;const s=((p[b]-p[a])*(p[c+1]-p[a+1])-(p[b+1]-p[a+1])*(p[c]-p[a]))/2;if(s<=0)throw Error('Reversed concave triangle');area+=s;}return area;},concaveOwner.hash);check('PLY triangulates concave polygons with reordered properties/elements',concaveGeometry.vertices===5&&concaveGeometry.triangles===3&&Math.abs(area-12)<1e-6,{concaveGeometry,area});
  // World transforms, reflected winding and visibility are independently checked in exported coordinates.
  const payload=Buffer.alloc(42);[0,0,0,10,0,0,0,10,0].forEach((v,i)=>payload.writeFloatLE(v,i*4));[0,1,2].forEach((v,i)=>payload.writeUInt16LE(v,36+i*2));
  const gltf={asset:{version:'2.0'},scene:0,scenes:[{nodes:[0,1,2]}],nodes:[{name:'Reflected',mesh:0,scale:[-1,1,1],translation:[20,0,0]},{name:'Translated',mesh:0,translation:[0,0,30]},{name:'Hidden',mesh:0,translation:[100,0,0]}],meshes:[{primitives:[{attributes:{POSITION:0},indices:1}]}],buffers:[{byteLength:42,uri:'data:application/octet-stream;base64,'+payload.toString('base64')}],bufferViews:[{buffer:0,byteOffset:0,byteLength:36},{buffer:0,byteOffset:36,byteLength:6}],accessors:[{bufferView:0,componentType:5126,count:3,type:'VEC3'},{bufferView:1,componentType:5123,count:3,type:'SCALAR'}]};
  const objects=(await call('scene.open',{name:'transforms.gltf',base64:Buffer.from(JSON.stringify(gltf)).toString('base64')})).objects;await call('scene.update',{id:objects.find(n=>n.name==='Hidden').hash,visible:false});
  const moved=plyReference(Buffer.from((await measure('Transformed PLY export',1500,()=>call('scene.export',{format:'ply',includeData:true}))).base64,'base64'));check('PLY exports transformed visible owners and reflected winding',JSON.stringify(Array.from(moved.p))===JSON.stringify([20000,0,0,10000,0,0,20000,10000,0,0,0,30000,10000,0,30000,0,10000,30000])&&JSON.stringify(moved.faces)===JSON.stringify([[0,2,1],[3,4,5]]),{positions:Array.from(moved.p),faces:moved.faces});
  // Actual Save As writable file path must use the same codec as API/Download.
  await page.evaluate(()=>{window.__written=[];window.showSaveFilePicker=async options=>({name:options.suggestedName,createWritable:async()=>({write:async b=>__written.push(Array.from(new Uint8Array(b))),close:async()=>{window.__writeClosed=true;}})});});
  await page.locator('#btnSave').hover();await page.locator('#menu button').filter({hasText:'PLY mesh'}).click();await page.waitForFunction(()=>window.__writeClosed===true);const written=Buffer.from(await page.evaluate(()=>__written.flat()));check('Save As streams valid binary PLY to writable file',plyReference(written).triangles===2&&sha(written)===sha(Buffer.from((await call('scene.export',{format:'ply',includeData:true})).base64,'base64')));
  const merge=await measure('PLY Merge',1500,()=>call('scene.merge',{url:'tests/scenes/ply/tet.ply'}));check('PLY Merge adds one mesh without removing existing owners',merge.objects.length===1&&(await call('scene.inspect')).objects.length===4);await call('edit.history',{action:'undo'});check('PLY Merge Undo restores previous scene',(await call('scene.inspect')).objects.length===3);
  // Errors must not replace the current scene, including malformed headers, indices and data truncation.
  for(const [label,text] of [['truncated','ply\nformat binary_little_endian 1.0\nelement vertex 1\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar uint vertex_indices\nend_header\n'],['bad-index','ply\nformat ascii 1.0\nelement vertex 1\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n3 0 1 2\n'],['point-cloud','ply\nformat ascii 1.0\nelement vertex 0\nend_header\n']]){const before=await call('scene.inspect');let rejected=false;try{await call('scene.open',{name:label+'.ply',base64:Buffer.from(text).toString('base64')});}catch{rejected=true;}check('PLY '+label+' rejects without replacing scene',rejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));}
  return {pass:true,checks,timings,models:fixtures.length};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}
  return {geometryFormatChecks};
})();
export {geometryFormatChecks};

// OBJ import
const {objImportChecks} = (() => {
  const sha=b=>createHash('sha256').update(b).digest('hex');
// Independent source reader; runtime parser/triangulator is never used as the oracle.
function reference(bytes){
 const original=[],positions=[],used=new Map();let triangles=0,uvCorners=0;
 const lines=bytes.toString().replace(/\\\r?\n/g,' ').replace(/#[^\n]*/g,'').split(/\r?\n/);
 for(const line of lines){const t=line.trim().split(/\s+/);if(t[0]==='v')original.push(t.slice(1,4).map(Number));
  if(t[0]==='f'){triangles+=t.length-3;for(const token of t.slice(1)){const x=Number(token.split('/')[0]),id=x<0?original.length+x:x-1;if(!used.has(id)){used.set(id,positions.length/3);positions.push(...original[id]);}if(token.split('/')[1])uvCorners++;}}
 }return {positions:Float32Array.from(positions),triangles,uvCorners};
}
async function objImportChecks(page){
 const expectedConsoleErrors=[],requestedLibraries=[];
 const noteRequest=request=>{if(new URL(request.url()).pathname.endsWith('.mtl'))requestedLibraries.push(request.url());};
 page.on('request',noteRequest);
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const t=performance.now(),result=await fn(),ms=performance.now()-t;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return result;};
 try{
  const sources=JSON.parse(await readFile(new URL('scenes/obj-import/sources.json',import.meta.url)));
  check('At least ten distinct upstream OBJ files',sources.length>=10&&new Set(sources.map(f=>f.sha256)).size>=10);
  const companions={
   'box.obj':['box.mtl','Material'], 'capsule.obj':['capsule.mtl','material0'],
   'fuze.obj':['fuze.obj.mtl','a-super-duper-material'], 'ico4uv.obj':['ico4uv.mtl','None'], 'rabbit.obj':['rabbit.mtl','default'],
  };
  const missing={'chair_model.obj':'model.mtl','polygonfaces.obj':'surface.mtl','quadknot.obj':'quadknot.obj.mtl'};
  for(const f of sources){
   const bytes=await readFile(new URL('scenes/obj-import/'+f.name,import.meta.url)),expected=reference(bytes);check(f.name+' unmodified upstream digest',sha(bytes)===f.sha256);
   const url=new URL('tests/scenes/obj-import/'+f.name,page.url()),companion=companions[f.name],library=companion?.[0]||missing[f.name];
   const map={'capsule.obj':'capsule0.jpg','fuze.obj':'fuze uv.jpg'}[f.name];
   const texture=map?page.waitForResponse(r=>r.url()===new URL(map,url).href&&r.request().method()==='GET',{timeout:8000}):null;
   const requestStart=requestedLibraries.length;
   const response=library?page.waitForResponse(r=>r.url()===new URL(library,url).href&&r.request().method()==='GET',{timeout:8000}):null;
   const [opened,mtl]=await Promise.all([measure(f.name+' import',8000,()=>call('scene.open',{url:url.href})),response]);
   const n=opened.objects.find(n=>n.mesh),g=await call('diagnostics.mesh',{id:n.hash,geometry:true});
   if(companion){
    const {materials}=await call('scene.inspect'),names=n.tags.filter(t=>t.kind==='material').map(t=>materials[t.material]?.name);
    check(f.name+' imports the assigned upstream materials',mtl.status()===200&&companion.slice(1).every(name=>names.includes(name)),{names,status:mtl.status()});
    if(texture){
     const image=await texture,material=materials.find(m=>m.name===companion[1]);
     check(f.name+' keeps scalar opacity and geometry without its missing color image',
       image.status()===404&&material?.opac===100&&!material.colorAsset,{status:image.status(),material});
     expectedConsoleErrors.push({text:'Failed to load resource: the server responded with a status of 404 (Not Found)',url:image.url(),count:1});
    }
    if(f.name==='box.obj'){
     // The upstream MTL defines two identical PBR records on separate face ranges.
     const {materials:bindings}=await call('diagnostics.appearance',{id:n.hash,faces:[0,7,8,11]});
     check('Equal OBJ materials share one PBR resource and retain both face ranges',names.length===2&&new Set(n.tags.filter(t=>t.kind==='material').map(t=>t.material)).size===1&&bindings.length===2&&bindings.some(b=>b.triangles===8&&b.samples.map(s=>+s.selected).join('')==='1100')&&bindings.some(b=>b.triangles===4&&b.samples.map(s=>+s.selected).join('')==='0011'),{names,bindings});
    }
   }else if(mtl){
    check(f.name+' recovers from its missing upstream material library',mtl.status()===404&&n.tags.every(t=>t.kind!=='material'),{url:mtl.url(),status:mtl.status(),tags:n.tags});
    expectedConsoleErrors.push({text:'Failed to load resource: the server responded with a status of 404 (Not Found)',url:mtl.url(),count:1});
   }else if(f.name==='wallhole.obj'){
    check('An OBJ without assigned faces skips its unused material library',requestedLibraries.length===requestStart&&n.tags.every(t=>t.kind!=='material'),requestedLibraries.slice(requestStart));
   }
   check(f.name+' independent source geometry',g.finite&&g.indicesValid&&g.positionsSHA256===sha(Buffer.from(expected.positions.buffer))&&g.triangles===expected.triangles,{vertices:g.vertices,triangles:g.triangles,expected:expected.triangles});
   const appearance=await call('diagnostics.appearance',{id:n.hash});check(f.name+' corner UV ownership',expected.uvCorners?appearance.uv?.corners===g.triangles*3:!appearance.uv,appearance.uv);
  }
  const project=new URL('tests/scenes/obj-import/typed/',page.url()).href;
  const png=Buffer.from(await page.evaluate(()=>{
   const canvas=document.createElement('canvas');canvas.width=canvas.height=2;
   const ctx=canvas.getContext('2d');ctx.fillStyle='rgba(60,110,170,.75)';ctx.fillRect(0,0,2,2);
   return canvas.toDataURL().split(',')[1];
  }),'base64');
  const files=new Map([
   ['part.obj','mtllib ../unauthorized.mtl\nmtllib mat/名%20α.mtl\nv 0 0 0\nv 100 0 0\nv 0 100 0\nvt 0.2 0.25\nusemtl μ coat\nf 1/1 2/1 3/1\n'],
   ['mat/名 α.mtl','newmtl μ coat\nd .25\nmap_Kd ../tex/色%20%23.png\nmap_Pr ../tex/色%20%23.png\nmap_Pm ../../denied.png\nmap_d file:///outside.png\n'],
   ['tex/色 #.png',png]
  ]),seen=[];
  const pattern=project+'**';
  await page.route(pattern,route=>{
   const path=decodeURIComponent(route.request().url().slice(project.length));seen.push(path);
   return route.fulfill({status:files.has(path)?200:404,contentType:path.endsWith('.png')?'image/png':'text/plain',body:files.get(path)||''});
  });
  try{
   const open=await call('scene.open',{url:project+'part.obj'}),owner=open.objects.find(n=>n.mesh);
   const assigned=async()=>{
    const state=await call('scene.inspect'),item=state.objects.find(n=>n.mesh);
    return state.materials[item.tags.find(t=>t.kind==='material').material];
   };
   const material=await assigned();
   check('OBJ resolves nested MTL, shares one texture and rejects outside paths',
     seen.join('|')===[...files.keys()].join('|')&&material.name==='μ coat'&&material.colorAsset&&
     material.colorAsset===material.roughAsset&&!material.metalAsset&&!material.opacityAsset&&material.opac===75,
     {seen,material});
   check('OBJ image is ready on the GPU with its UV corners',await page.evaluate(async id=>{
     const s=frameEngine.renderer.materialState;await s.assetsReady;return s.layers?.has(id);
   },material.colorAsset)&&(await call('diagnostics.appearance',{id:owner.hash})).uv?.corners===3);
   const saved=await call('scene.export',{includeData:true});
   await call('scene.open',{name:'mapped.hash',base64:saved.base64});
   const reopened=await assigned();
   check('OBJ to HASH keeps shared maps and opacity without rereading external files',
    seen.length===files.size&&reopened.colorAsset===material.colorAsset&&reopened.roughAsset===material.colorAsset&&reopened.opac===75,reopened);
  }finally{await page.unroute(pattern);}
  const mixed='v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\nvt 0.25 0.75\nvt 0.5 0.5\nvt 0.75 0.25\nf 1 2 3\nf 1/1 3/2 4/3\nf 1 4 2\n',n=(await call('scene.open',{name:'mixed.obj',base64:Buffer.from(mixed).toString('base64')})).objects[0],uv=await call('diagnostics.appearance',{id:n.hash,corners:[0,1,2,3,4,5,6,7,8]});
  check('Mixed OBJ retains supplied UV and initializes missing corners',uv.uv?.corners===9&&JSON.stringify(uv.uv.samples.map(s=>s.value))===JSON.stringify([[0,0],[0,0],[0,0],[0.25,0.25],[0.5,0.5],[0.75,0.75],[0,0],[0,0],[0,0]]),uv.uv);
  const hash=await call('scene.export',{includeData:true}),reopened=await call('scene.open',{name:'mixed.hash',base64:hash.base64}),after=await call('diagnostics.appearance',{id:reopened.objects[0].hash});check('Mixed UV persists in native HASH',uv.uv.sha256===after.uv.sha256);
  return {pass:true,checks,timings,models:sources.length,expectedConsoleErrors};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}finally{page.off('request',noteRequest);}
}
  return {objImportChecks};
})();
export {objImportChecks};

// Print formats
const {printFormatChecks} = (() => {
  const sha=b=>createHash('sha256').update(b).digest('hex'),output=new URL('results/print-formats/',import.meta.url);
function python(args,input){const r=spawnSync('python',[fileURLToPath(new URL('print-reference.py',import.meta.url)),...args],{cwd:root,input:input&&JSON.stringify(input),encoding:'utf8',maxBuffer:32*1024*1024});if(r.status!==0)throw Error(r.stderr||r.stdout);return r.stdout;}
function reference3MF(path){return JSON.parse(python([fileURLToPath(path)]));}
// Independent legacy VTK reader. No runtime code/triangulator is used as the oracle.
function referenceVTK(bytes){
 let at=0;const line=()=>{let end=bytes.indexOf(10,at);if(end<0)end=bytes.length;const s=bytes.subarray(at,end).toString().trim();at=end+1;return s;};
 const version=Number(line().match(/Version ([\d.]+)/)[1]);line();const binary=line()==='BINARY';while(!line().startsWith('DATASET')){}
 const types={float:[4,'readFloatBE'],double:[8,'readDoubleBE'],int:[4,'readInt32BE'],vtktypeint64:[8,'readBigInt64BE'],vtktypeuint64:[8,'readBigUInt64BE']};
 const value=type=>{if(binary){const [n,get]=types[type],v=Number(bytes[get](at));at+=n;return v;}while(bytes[at]<=32)at++;const first=at;while(at<bytes.length&&bytes[at]>32)at++;return Number(bytes.subarray(first,at).toString());};
 const positions=[],faces=[];while(at<bytes.length){const h=line().split(/\s+/),kind=h[0];if(!kind)continue;if(kind==='POINT_DATA'||kind==='CELL_DATA')break;
  if(kind==='POINTS'){for(let i=0;i<Number(h[1])*3;i++)positions.push(value(h[2]));}
  else if(['POLYGONS','TRIANGLE_STRIPS','LINES','VERTICES'].includes(kind)){const n=Number(h[1]),cells=[];
   if(version>=5){let oh;do{oh=line().split(/\s+/);}while(!oh[0]);const offsets=Array.from({length:n},()=>value(oh[1]));let ch;do{ch=line().split(/\s+/);}while(!ch[0]);const connectivity=Array.from({length:Number(h[2])},()=>value(ch[1]));for(let i=1;i<n;i++)cells.push(connectivity.slice(offsets[i-1],offsets[i]));}
   else for(let i=0;i<n;i++)cells.push(Array.from({length:value('int')},()=>value('int')));
   if(kind==='POLYGONS')faces.push(...cells);if(kind==='TRIANGLE_STRIPS')for(const c of cells)for(let i=2;i<c.length;i++){const tri=[c[i-2+i%2],c[i-1-i%2],c[i]];if(new Set(tri).size===3)faces.push(tri);}
  }else if(kind==='FIELD'){for(let i=0;i<Number(h[2]);i++){let f;do{f=line().split(/\s+/);}while(!f[0]);for(let j=0;j<Number(f[1])*Number(f[2]);j++)value(f[3]);}}
  else if(kind==='METADATA'){while(line()){} }
  else throw Error('Reference unsupported VTK '+kind);
 }const p=Float32Array.from(positions);return {binary,p,faces,triangles:faces.reduce((n,f)=>n+f.length-2,0),positionsSHA256:sha(Buffer.from(p.buffer)),indicesSHA256:faces.every(f=>f.length===3)?sha(Buffer.from(Uint32Array.from(faces.flat()).buffer)):null};
}
const core='http://schemas.microsoft.com/3dmanufacturing/core/2015/02', production='http://schemas.microsoft.com/3dmanufacturing/production/2015/06', triangle='<mesh><vertices><vertex x="0" y="0" z="0"/><vertex x="10" y="0" z="0"/><vertex x="0" y="10" z="0"/></vertices><triangles><triangle v1="0" v2="1" v3="2"/></triangles></mesh>', model=(resources,build='<item objectid="1"/>',attributes='')=>'<?xml version="1.0"?><model xmlns="'+core+'" '+attributes+'><resources>'+resources+'</resources><build>'+build+'</build></model>';
async function package3MF(name,text,extras={},stored=false){const path=new URL(name+'.3mf',output),entries={'[Content_Types].xml':'<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/></Types>','_rels/.rels':'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rel0" Target="/3D/root.model" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>','3D/root.model':text,...extras};python(['--pack',fileURLToPath(path),...stored?['--stored']:[]],entries);return path;}
async function printFormatChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const start=performance.now(),value=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return value;};
 try{await mkdir(output,{recursive:true});const sources=JSON.parse(await readFile(new URL('scenes/print-formats/sources.json',import.meta.url)));
  for(const format of ['vtk','3mf'])check(format+' has ten distinct upstream fixtures',sources.filter(f=>f.format===format).length>=10&&new Set(sources.filter(f=>f.format===format).map(f=>f.sha256)).size>=10);
  for(const f of sources){const path=new URL('scenes/print-formats/'+f.name,import.meta.url),bytes=await readFile(path);check(f.name+' unchanged upstream digest',sha(bytes)===f.sha256);const expected=f.format==='vtk'?referenceVTK(bytes):reference3MF(path),opened=await measure(f.name+' import',5000,()=>call('scene.open',{url:'tests/scenes/print-formats/'+f.name})),owners=opened.objects.filter(n=>n.mesh),before=[];
   if(f.format==='3mf')check(f.name+' assembly produces expected mesh occurrences',owners.length===expected.meshes.length,{actual:owners.length,expected:expected.meshes.length});
   for(let i=0;i<owners.length;i++){const n=owners[i],g=await call('diagnostics.mesh',{id:n.hash,geometry:true}),want=f.format==='vtk'?{vertices:expected.p.length/3,triangles:expected.triangles,positionsSHA256:expected.positionsSHA256}:expected.meshes[i];before.push(g);check(f.name+' independent source geometry '+i,g.finite&&g.indicesValid&&g.vertices===want.vertices&&g.triangles===want.triangles&&g.positionsSHA256===want.positionsSHA256&&(!want.indicesSHA256||g.indicesSHA256===want.indicesSHA256),{actual:g,want});
    if(f.format==='3mf'){check(f.name+' names and complete affine placement '+i,n.name===want.name&&n.worldMatrix.every((v,k)=>Math.abs(v-want.worldMatrix[k])<1e-8),{actual:n.name,matrix:n.worldMatrix,want});if(want.colors.length){const appearance=await call('diagnostics.appearance',{id:n.hash,faces:want.colors.slice(0,64).map(c=>c.sample)});for(const color of want.colors)check(f.name+' source material face coverage '+i+' '+color.rgba,appearance.materials.some(m=>m.triangles===color.count&&m.samples.find(s=>s.face===color.sample)?.selected),appearance);}}
   }
   // Decode every emitted ZIP with Python's independent CRC/DEFLATE/OPC/XML implementation.
   const exported=await measure(f.name+' export',5000,()=>call('scene.export',{format:f.format,includeData:true})),data=Buffer.from(exported.base64,'base64'),exportPath=new URL('export.'+f.format,output);await writeFile(exportPath,data);const decoded=f.format==='vtk'?referenceVTK(data):reference3MF(exportPath);
   if(f.format==='vtk')check(f.name+' binary export exactly matches canonical arrays',decoded.binary&&decoded.positionsSHA256===before[0].positionsSHA256&&decoded.indicesSHA256===before[0].indicesSHA256);
   else{check(f.name+' exported assembly retains all printable parts and build groups',decoded.meshes.length===expected.meshes.length&&decoded.buildItems===expected.buildItems,{actual:decoded.buildItems,want:expected.buildItems});for(let i=0;i<decoded.meshes.length;i++){const g=decoded.meshes[i],want=expected.meshes[i];check(f.name+' independent export world geometry '+i,g.positionsSHA256===want.worldPositionsSHA256&&g.indicesSHA256===want.worldIndicesSHA256&&g.name===want.name,{actual:g,want});for(const c of want.colors)check(f.name+' export retains base color '+i+' '+c.rgba,g.colors.some(x=>x.rgba===c.rgba&&x.count===c.count),g.colors);}}
   const reopened=await measure(f.name+' reimport',5000,()=>call('scene.open',{name:'roundtrip.'+f.format,base64:exported.base64}));for(let i=0;i<reopened.objects.filter(n=>n.mesh).length;i++){const n=reopened.objects.filter(n=>n.mesh)[i],g=await call('diagnostics.mesh',{id:n.hash,geometry:true}),want=f.format==='vtk'?before[0]:decoded.meshes[i];check(f.name+' exact exported geometry roundtrip '+i,g.positionsSHA256===want.positionsSHA256&&g.indicesSHA256===want.indicesSHA256);}
  }
  // Stored ZIP + production paths + nested transforms + inches + reflected build item.
  const child=model('<object id="1" name="Child">'+triangle+'</object>','<item objectid="1"/>','unit="inch"'),assembly=model('<object id="1" name="Assembly"><components><component objectid="1" p:path="parts/child.model" transform="1 0 0 0 1 0 0 0 1 2 3 4"/></components></object>','<item objectid="1" transform="-1 0 0 0 1 0 0 0 1 20 30 40"/>','xmlns:p="'+production+'" requiredextensions="p"');
  const assemblyPath=await package3MF('assembly',assembly,{'3D/parts/child.model':child},true),expectedAssembly=reference3MF(assemblyPath),imported=(await call('scene.open',{url:'tests/results/print-formats/assembly.3mf'})).objects;check('Single-part 3MF unwraps its assembly and retains the composed affine frame',imported.length===1&&imported[0].parent===null&&imported[0].type==='mesh');
  for(const format of ['3mf','vtk']){const bytes=Buffer.from((await measure('Assembly '+format+' export',2000,()=>call('scene.export',{format,includeData:true}))).base64,'base64'),path=new URL('assembly-export.'+format,output);await writeFile(path,bytes);const actual=format==='vtk'?referenceVTK(bytes):reference3MF(path);check(format+' export physical size, world matrix and reflected winding',actual.positionsSHA256===expectedAssembly.positionsSHA256&&actual.indicesSHA256===expectedAssembly.indicesSHA256,{actual,want:expectedAssembly});}
  const chain=Array.from({length:600},(_,i)=>'<object id="'+(i+2)+'"><components><component objectid="'+(i+1)+'"/></components></object>').join('');
  const deep=model('<object id="1" name="Leaf">'+triangle+'</object>'+chain,'<item objectid="601"/><item objectid="1"/>');
  const packagePath=await package3MF('deep',deep);
  const nested=(await call('scene.open',{name:'deep.3mf',base64:(await readFile(packagePath)).toString('base64')})).objects;
  check('3MF keeps a deep assembly and its next build item',nested.filter(n=>n.mesh).length===2&&nested.length>=602,{count:nested.length});
  const saved=await call('scene.export',{format:'3mf',includeData:true});
  const again=(await call('scene.open',{name:'deep-reopen.3mf',base64:saved.base64})).objects;
  check('3MF export retains all ancestors',again.filter(n=>n.mesh).length===2&&again.length===nested.length,{count:again.length});
  // Ordinary Merge, native Undo, file chooser write and real drop all use the same codecs.
  for(const format of ['vtk','3mf']){const f=sources.find(f=>f.format===format),before=await call('scene.inspect'),merged=await measure(format+' Merge',2000,()=>call('scene.merge',{url:'tests/scenes/print-formats/'+f.name}));check(format+' Merge appends mesh',merged.objects.length===1&&(await call('scene.inspect')).objects.length===before.objects.length+1);await call('edit.history',{action:'undo'});check(format+' Merge Undo restores existing scene',JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));
   await page.evaluate(()=>{window.__formatWritten=[];window.__formatLocked=[];window.__formatClosed=false;window.showSaveFilePicker=async options=>({name:options.suggestedName,createWritable:async()=>({write:async b=>{__formatLocked.push(document.querySelector('#app').inert);__formatWritten.push(Array.from(new Uint8Array(b)));},close:async()=>{__formatClosed=true;}})});});await page.locator('#btnSave').hover();await page.locator('#menu button').filter({hasText:'.'+format+')'}).click();await page.waitForFunction(()=>__formatClosed);const data=Buffer.from(await page.evaluate(()=>__formatWritten.flat()));check(format+' Save As uses exact API exporter',sha(data)===(await call('scene.export',{format})).sha256);check(format+' streaming Save locks the editor until completion',await page.evaluate(()=>__formatLocked.length>0&&__formatLocked.every(Boolean)&&!document.querySelector('#app').inert));
   const fixture=new URL('scenes/print-formats/'+f.name,import.meta.url),name=f.name.split('/').pop(),dropBytes=(await readFile(fixture)).toString('base64');
   if(format==='vtk'){
     await page.evaluate(()=>{window.showOpenFilePicker=undefined;});
     const chooser=page.waitForEvent('filechooser');await page.locator('#btnOpen').click();await (await chooser).setFiles(fileURLToPath(fixture));
   }else{
     await page.evaluate(async([name,base64])=>{const directory=await navigator.storage.getDirectory(),handle=await directory.getFileHandle(name,{create:true}),writer=await handle.createWritable();await writer.write(Uint8Array.from(atob(base64),c=>c.charCodeAt(0)));await writer.close();window.showOpenFilePicker=async()=>[handle];},[name,dropBytes]);
     await page.locator('#btnOpen').click();
   }
   await page.waitForFunction(name=>!document.querySelector('#app').inert&&JSON.parse(document.querySelector('#frame-engine-canvas').dataset.scene||'{}').name===name,name);check(format+' Open chooser imports the source file',(await call('scene.inspect')).objects.length===1);
   await page.evaluate(([name,base64])=>{const data=new DataTransfer();data.items.add(new File([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))],name));document.querySelector('#frame-engine-canvas').dispatchEvent(new DragEvent('drop',{bubbles:true,cancelable:true,clientX:500,clientY:300,dataTransfer:data}));},[name,dropBytes]);await page.locator('#menu button').filter({hasText:/^Merge$/}).click();await page.waitForFunction(()=>frameEngine.scene.meshes.length===2&&!document.querySelector('#app').inert);check(format+' actual file drop Merge adds the source mesh',(await call('scene.inspect')).objects.length===2);
  }
  for(const format of ['vtk','3mf']){const before=await call('scene.inspect'),result=await measure(format+' failed writable cleanup',2000,()=>page.evaluate(async format=>{let writes=0,aborted=false,closed=false,error=null;try{await frameEngine[format==='vtk'?'saveVTK':'save3MF']({write:async()=>{if(++writes>1)throw Error('Simulated disk failure');},close:async()=>{closed=true;},abort:async()=>{aborted=true;}});}catch(e){error=e.message;}return {error,aborted,closed,locked:document.querySelector('#app').inert};},format));check(format+' failed output aborts file, unlocks editor and preserves scene',result.error==='Simulated disk failure'&&result.aborted&&!result.closed&&!result.locked&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects),result);}
  const badXML=[['bad-index',model('<object id="1">'+triangle.replace('v3="2"','v3="99"')+'</object>')],['missing-reference',model('<object id="1">'+triangle+'</object>','<item objectid="99"/>')],['cycle',model('<object id="1"><components><component objectid="1"/></components></object>')],['nonfinite',model('<object id="1">'+triangle.replace('x="10"','x="NaN"')+'</object>')],['required-extension',model('<object id="1">'+triangle+'</object>',undefined,'xmlns:x="urn:unsupported" requiredextensions="x"')],['singular',model('<object id="1">'+triangle+'</object>','<item objectid="1" transform="0 0 0 0 0 0 0 0 0 0 0 0"/>')],['doctype','<!DOCTYPE model [<!ENTITY x "1">]>'+model('<object id="1">'+triangle+'</object>')]];
  for(const [label,text] of badXML){const path=await package3MF(label,text),before=await call('scene.inspect');let rejected=false;try{await call('scene.open',{name:label+'.3mf',base64:(await readFile(path)).toString('base64')});}catch{rejected=true;}check('3MF '+label+' rejects before scene replacement',rejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));}
  const crc=Buffer.from(await readFile(assemblyPath)),crcAt=crc.indexOf(Buffer.from('name="Assembly"'));if(crcAt<0)throw Error('Stored CRC fixture not found');crc[crcAt+6]^=1;let crcRejected=false;try{await call('scene.open',{name:'crc.3mf',base64:crc.toString('base64')});}catch(error){crcRejected=/CRC/.test(error.message);}check('3MF verifies CRC before XML publication',crcRejected);
  for(const [format,data] of [['3mf',Buffer.from('PK')],['vtk',Buffer.from('# vtk DataFile Version 3.0\nx\nBINARY\nDATASET POLYDATA\nPOINTS 100 float\n')],['vtk',Buffer.from('# vtk DataFile Version 3.0\nx\nASCII\nDATASET POLYDATA\nPOINTS 3 float\n0 0 0 1 0 0 0 1 0\nPOLYGONS 1 4\n3 0 1 99\n')]]){const before=await call('scene.inspect');let rejected=false;try{await call('scene.open',{name:'invalid.'+format,base64:data.toString('base64')});}catch{rejected=true;}check(format+' corrupt input preserves scene',rejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));}
  const frames=await call('diagnostics.frame',{frames:3});check('Imported models produce fresh CPU/GPU frames',frames.frames.every(f=>Number.isFinite(f.cpuMs)&&Number.isFinite(f.gpuMs)),frames);
  return {pass:true,checks,timings,models:sources.length};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}
  return {printFormatChecks};
})();
export {printFormatChecks};

// SVG import
const {svgImportChecks} = (() => {
  const sha=b=>createHash('sha256').update(b).digest('hex');
async function svgImportChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const start=performance.now(),value=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return value;};
 // Browser SVG geometry is the independent W3C implementation used as a numerical oracle.
 const compare=async(text,data)=>page.evaluate(([text,data])=>{
  const holder=document.createElement('div');holder.style.cssText='position:fixed;left:-20000px;top:0;visibility:hidden';const source=new DOMParser().parseFromString(text,'image/svg+xml').documentElement;holder.append(document.importNode(source,true));document.body.append(holder);
  try{const svg=holder.firstElementChild,elements=Array.from(svg.querySelectorAll('path,line,polyline,polygon,rect,circle,ellipse')).filter(e=>!e.closest('defs')&&getComputedStyle(e).display!=='none');if(elements.length!==data.length)return {count:false,expected:elements.length,actual:data.length};
   const dist=(p,a,b)=>{const x=b[0]-a[0],y=b[1]-a[1],t=Math.max(0,Math.min(1,((p[0]-a[0])*x+(p[1]-a[1])*y)/(x*x+y*y||1)));return Math.hypot(p[0]-a[0]-t*x,p[1]-a[1]-t*y);},nearest=(p,lines)=>{let best=Infinity;for(const [a,b]of lines)best=Math.min(best,dist(p,a,b));return best;},area=lines=>lines.reduce((sum,[a,b])=>sum+a[0]*b[1]-a[1]*b[0],0)/2,results=[];
   for(let i=0;i<elements.length;i++){const e=elements[i],length=e.getTotalLength(),matrix=e.getCTM(),reference=[],samples=[],steps=2048,scale=Math.max(Math.hypot(matrix.a,matrix.b),Math.hypot(matrix.c,matrix.d))*25.4/96;let previous;
    for(let j=0;j<=steps;j++){const p=e.getPointAtLength(length*j/steps),q=p.matrixTransform(matrix),point=[q.x*25.4/96,-q.y*25.4/96];samples.push(point);if(previous&&Math.hypot(point[0]-previous[0],point[1]-previous[1])<=length/steps*scale*2+1e-8)reference.push([previous,point]);previous=point;}
    const lines=[],points=[],d=data[i];for(const s of Object.values(d.segments)){const a=d.vertices[s.a],b=d.vertices[s.b],c=a.map((v,k)=>v+s.ha[k]),f=b.map((v,k)=>v+s.hb[k]);let previous=a;points.push(a);for(let j=1;j<=48;j++){const t=j/48,u=1-t,p=a.map((v,k)=>u*u*u*v+3*u*u*t*c[k]+3*u*t*t*f[k]+t*t*t*b[k]);lines.push([previous,p]);points.push(p);previous=p;}}
    const forward=Math.max(...samples.map(p=>nearest(p,lines))),reverse=Math.max(...points.map(p=>nearest(p,reference))),tolerance=Math.max(.0005,length*scale*.0005),rArea=area(reference),cArea=area(lines),closed=d.sequences.length===1&&d.sequences[0].closed;
    results.push({forward,reverse,tolerance,referenceArea:rArea,cageArea:cArea,closed,pass:forward<tolerance&&reverse<tolerance&&(!closed||Math.abs(rArea-cArea)<Math.max(.001,Math.abs(rArea)*.002))});
   }return {count:true,results,pass:results.every(r=>r.pass)};
  }finally{holder.remove();}
 },[text,data]);
 try{const files=JSON.parse(await readFile(new URL('scenes/svg/sources.json',import.meta.url)));check('At least ten distinct downloaded SVG files',files.length>=10&&new Set(files.map(f=>f.sha256)).size>=10);
  for(const f of files){const bytes=await readFile(new URL('scenes/svg/'+f.name,import.meta.url));check(f.name+' original source digest',sha(bytes)===f.sha256);const opened=await measure(f.name+' native spline import',2000,()=>call('scene.open',{url:'tests/scenes/svg/'+f.name})),owners=opened.objects.filter(n=>n.spline),data=[];if(owners.length===1)check(f.name+' single SVG owner has no synthetic wrapper',opened.objects.length===1&&owners[0].parent===null);for(const n of owners){const cage=await call('spline.inspect',{id:n.hash});data.push(cage.data);check(f.name+' editable source cage',n.type==='spline'&&n.editable&&Object.keys(cage.data.segments).length>0,{type:n.type,editable:n.editable,validation:cage.validation});}
   const proof=await compare(bytes.toString(),data);check(f.name+' bidirectional curve coverage and orientation matches browser SVG',proof.pass,proof);
   const saved=await measure(f.name+' HASH save',2000,()=>call('scene.export',{includeData:true})),reopened=(await call('scene.open',{name:'svg.hash',base64:saved.base64})).objects.filter(n=>n.spline);for(let i=0;i<reopened.length;i++){const after=(await call('spline.inspect',{id:reopened[i].hash})).data;check(f.name+' exact authored curve persistence '+i,JSON.stringify(after)===JSON.stringify(data[i]));}
  }
  // Every SVG path command, compact arc flags, viewBox units and nested affine transforms.
  const custom='<svg xmlns="http://www.w3.org/2000/svg" width="50mm" height="40mm" viewBox="0 0 100 80" preserveAspectRatio="none"><g transform="translate(3 4) rotate(13 20 20) skewX(7)"><path d="M2 3h10v4l-5 6H4V8z M20 3C25 0 30 0 35 3s10 6 15 0 Q55 -2 60 3t10 0 A10 7 23 0110 30a4 5 12 0 0 9 8"/><ellipse cx="28" cy="40" rx="8" ry="4"/><rect x="50" y="35" width="20" height="15" rx="4" ry="2"/></g></svg>';
  const opened=(await measure('All SVG commands and transforms import',1500,()=>call('scene.open',{name:'all-commands.svg',base64:Buffer.from(custom).toString('base64')}))).objects,customOwners=opened.filter(n=>n.spline),customData=[];for(const n of customOwners)customData.push((await call('spline.inspect',{id:n.hash})).data);const proof=await compare(custom,customData);check('Relative/smooth/quadratic/arc commands and physical units match SVG DOM',proof.pass,proof);
  const use='<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100"><defs><path id="a" d="M1 2L10 2L10 10Z"/></defs><use href="#a" x="5" y="7" transform="scale(2)"/></svg>',used=(await call('scene.open',{name:'references.svg',base64:Buffer.from(use).toString('base64')})).objects.filter(n=>n.spline),cage=(await call('spline.inspect',{id:used[0].hash})).data;check('Internal use references apply translation inside their transform',Math.abs(Object.values(cage.vertices)[0][0]-12*25.4/96)<1e-9&&Math.abs(Object.values(cage.vertices)[0][1]+18*25.4/96)<1e-9);
  const nested='<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">'+'<g>'.repeat(600)+
    '<path id="deep" d="M1 1 L5 5"/>'+'</g>'.repeat(600)+'<path id="last" d="M1 1 L7 7"/></svg>';
  const depth=await call('scene.open',{name:'nested.svg',base64:Buffer.from(nested).toString('base64')});
  check('SVG preserves nested and following contours',depth.objects.length===603&&depth.objects.filter(n=>n.spline).length===2,depth.objects.length);
  // Prove the imported contour is useful as the existing Extrude's editable profile.
  const profile=(await call('scene.open',{url:'tests/scenes/svg/octagon.svg'})).objects.find(n=>n.spline),extrude=await measure('SVG profile Extrude',3000,()=>call('scene.create',{type:'extrude',inputs:[profile.hash]}));check('SVG profile drives a native Extrude surface',extrude.mesh?.triangles>0&&!extrude.buildError,extrude);const geometry=await call('diagnostics.mesh',{id:extrude.hash,geometry:true});check('SVG Extrude geometry is finite and indexed',geometry.finite&&geometry.indicesValid&&Math.abs(geometry.signedVolume)>0,geometry);
  const rootBefore=await call('scene.inspect');let rootRejected=false;try{await call('scene.open',{name:'root-transform.svg',base64:Buffer.from('<svg xmlns="http://www.w3.org/2000/svg" transform="rotate(30)"><path d="M0 0L1 1"/></svg>').toString('base64')});}catch{rootRejected=true;}check('Unsupported root viewport transforms reject without displacement',rootRejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(rootBefore.objects));
  const before=await call('scene.inspect'),merged=await measure('SVG Merge',1500,()=>call('scene.merge',{url:'tests/scenes/svg/heart.svg'}));check('Single-contour SVG Merge adds one spline without a wrapper',merged.objects.length===1&&merged.objects[0].type==='spline'&&(await call('scene.inspect')).objects.length===before.objects.length+1);await call('edit.history',{action:'undo'});check('SVG Merge Undo restores previous scene',JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));
  for(const [name,text] of [['bad-path','<path d="M0 0 C1 2 3"/>'],['bad-arc','<path d="M0 0 A10 10 0 2 1 20 20"/>'],['external-use','<use href="https://example.com/a.svg#a"/>'],['cyclic-use','<g id="a"><use href="#a"/></g>'],['missing-use','<use href="#missing"/>'],['raster','<image href="x.png"/>'],['text','<text x="0" y="0">Text</text>'],['clip','<path clip-path="url(#x)" d="M0 0L1 1"/>']]){const before=await call('scene.inspect');let rejected=false;try{await call('scene.open',{name:name+'.svg',base64:Buffer.from('<svg xmlns="http://www.w3.org/2000/svg">'+text+'</svg>').toString('base64')});}catch{rejected=true;}check('SVG '+name+' rejects without replacing scene',rejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));}
  const frames=await call('diagnostics.frame',{frames:3});check('SVG contour/Extrude renders with CPU and GPU timestamps',frames.frames.every(f=>Number.isFinite(f.cpuMs)&&Number.isFinite(f.gpuMs)),frames);return {pass:true,checks,timings,models:files.length};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}
  return {svgImportChecks};
})();
export {svgImportChecks};

// DXF import
const {dxfImportChecks} = (() => {
  const sha=b=>createHash('sha256').update(b).digest('hex'),folder=new URL('scenes/dxf/',import.meta.url);
const sub=(a,b)=>a.map((v,i)=>v-b[i]),dot=(a,b)=>a.reduce((s,v,i)=>s+v*b[i],0),cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]],norm=a=>Math.hypot(...a);
const distance=(p,a,b)=>{const ab=sub(b,a),t=Math.max(0,Math.min(1,dot(sub(p,a),ab)/(dot(ab,ab)||1)));return norm(p.map((v,i)=>v-a[i]-ab[i]*t));};
// Independent nearest-segment BVH: both directions catch misplaced and missing curves.
function tree(lines){const min=[Infinity,Infinity,Infinity],max=[-Infinity,-Infinity,-Infinity];for(const l of lines)for(const p of l)for(let k=0;k<3;k++){min[k]=Math.min(min[k],p[k]);max[k]=Math.max(max[k],p[k]);}if(lines.length<12)return {min,max,lines};const k=[0,1,2].sort((a,b)=>max[b]-min[b]-(max[a]-min[a]))[0];lines.sort((a,b)=>a[0][k]+a[1][k]-b[0][k]-b[1][k]);const mid=lines.length>>1;return {min,max,left:tree(lines.slice(0,mid)),right:tree(lines.slice(mid))};}
function nearest(p,node,best=Infinity){const box=Math.hypot(...p.map((v,k)=>Math.max(0,node.min[k]-v,v-node.max[k])));if(box>=best)return best;if(node.lines){for(const [a,b] of node.lines)best=Math.min(best,distance(p,a,b));return best;}const children=[node.left,node.right].sort((a,b)=>dot(sub(p,a.min),sub(p,a.min))-dot(sub(p,b.min),sub(p,b.min)));best=nearest(p,children[0],best);return nearest(p,children[1],best);}
function curveLines(data){const lines=[];for(const d of data)for(const s of Object.values(d.segments)){const a=d.vertices[s.a],b=d.vertices[s.b],c=a.map((v,i)=>v+s.ha[i]),f=b.map((v,i)=>v+s.hb[i]);const straight=norm(c.map((v,i)=>v-(a[i]*2+b[i])/3))<1e-8&&norm(f.map((v,i)=>v-(a[i]+b[i]*2)/3))<1e-8,n=straight?1:128;let previous=a;for(let i=1;i<=n;i++){const t=i/n,u=1-t,p=a.map((v,k)=>u*u*u*v+3*u*u*t*c[k]+3*u*t*t*f[k]+t*t*t*b[k]);lines.push([previous,p]);previous=p;}}return lines;}
function coverage(a,b){if(!a.length||!b.length)return {pass:a.length===b.length,a:a.length,b:b.length};const ta=tree(a.slice()),tb=tree(b.slice()),extent=norm(ta.max.map((v,i)=>v-ta.min[i])),tolerance=Math.max(.002,extent*3e-6),probe=(lines,t)=>{let worst=0;const step=Math.max(1,Math.floor(lines.length/12000));for(let i=0;i<lines.length;i+=step)for(const p of [lines[i][0],lines[i][0].map((v,k)=>(v+lines[i][1][k])/2)])worst=Math.max(worst,nearest(p,t));return worst;},forward=probe(a,tb),reverse=probe(b,ta);return {pass:forward<tolerance&&reverse<tolerance,forward,reverse,tolerance,actual:a.length,reference:b.length};}
const area=faces=>faces.reduce((sum,f)=>sum+norm(cross(sub(f[1],f[0]),sub(f[2],f[0])))/2,0);
async function dxfImportChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const start=performance.now(),value=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return value;},open=(text,name='test.dxf')=>call('scene.open',{name,base64:Buffer.from(text).toString('base64')});
 const snapshot=async objects=>{const data=[];for(const n of objects.filter(n=>n.spline))data.push((await call('spline.inspect',{id:n.hash})).data);const meshes=await page.evaluate(async ids=>{const out=[];for(const id of ids){const r=await frameEngine.readGeometry(id);out.push({p:Array.from(r.vertices),ix:Array.from(r.indices)});}return out;},objects.filter(n=>n.mesh).map(n=>n.hash));return {data,meshes};};
 const faces=meshes=>meshes.flatMap(({p,ix})=>Array.from({length:ix.length/3},(_,i)=>[0,1,2].map(k=>p.slice(ix[i*3+k]*3,ix[i*3+k]*3+3))));
 try{
  const sources=JSON.parse(await readFile(new URL('sources.json',folder))),success=sources.filter(f=>!f.expectedReject);check('At least ten distinct upstream DXF inputs successfully imported',success.length>=10&&new Set(success.map(f=>f.sha256)).size===success.length);
  check('DXF chooser and API discovery', (await page.locator('#frameSceneFile').getAttribute('accept')).split(',').includes('.dxf')&&(await page.evaluate(()=>frameAI.listTools())).some(t=>t.name==='diagnostics.import'));
  const generated=['curves-generated.dxf','blocks-generated.dxf','meshes-generated.dxf','fit-generated.dxf','modern-binary-generated.dxf','unicode-R2000.dxf','unicode-R2013.dxf'];
  for(const f of [...sources,...generated.map(name=>({name}))]){
   const bytes=await readFile(new URL(f.name,folder));if(f.sha256)check(f.name+' upstream SHA256',sha(bytes)===f.sha256);
   if(f.expectedReject){const before=await call('scene.inspect');let rejected=false;try{await call('scene.open',{url:'tests/scenes/dxf/'+f.name});}catch{rejected=true;}check(f.name+' unsupported-only/empty input rejects atomically',rejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));continue;}
   const ref=JSON.parse(gunzipSync(await readFile(new URL(f.name+'.reference.json.gz',folder))));check(f.name+' independent oracle bound to source',ref.sourceSHA256===sha(bytes)&&ref.errors.length===0,ref.errors);
   const opened=await measure(f.name+' completed Open',4000,()=>call('scene.open',{url:'tests/scenes/dxf/'+f.name})),s=await snapshot(opened.objects),proof=coverage(curveLines(s.data),ref.lines);check(f.name+' bidirectional independent curve coverage',proof.pass,proof);
   const ownerCount=opened.objects.filter(o=>o.mesh||o.spline).length;if(ownerCount===1)check(f.name+' single DXF owner has no synthetic wrapper',opened.objects.length===1&&opened.objects[0].parent===null);
   const actualFaces=faces(s.meshes),actualArea=area(actualFaces),referenceArea=area(ref.faces.map(f=>f.map(p=>p.map(Math.fround))));check(f.name+' independent polygon surface area',Math.abs(actualArea-referenceArea)<Math.max(.001,referenceArea*1e-4),{actualArea,referenceArea,actual:actualFaces.length,reference:ref.faces.length});
   for(const mesh of opened.objects.filter(n=>n.mesh)){const diag=await call('diagnostics.mesh',{id:mesh.hash,geometry:true});check(f.name+' finite valid canonical polygon geometry',diag.finite&&diag.indicesValid,diag);}
   const report=await call('diagnostics.import');check(f.name+' units and omissions available in API',report.format==='DXF'&&Math.abs(report.scale-ref.scale)<1e-9&&report.name===f.name,report);
   if(f.name==='uncommon.dxf')check('Unsupported ACIS/proxy data reports partial import',report.partial&&report.skipped['3DSOLID']===1,report);
   if(f.name==='blocks-generated.dxf')check('Off layer and invisible entity remain hidden native owners',opened.objects.filter(n=>n.visible===false).length===2,opened.objects.map(n=>({name:n.name,visible:n.visible})));
   if(f.name.startsWith('unicode-'))check('Cyrillic codepage/UTF8 and DXF unicode escapes preserve layer names',opened.objects.some(n=>n.name==='Контур_Ω'),opened.objects.map(n=>n.name));
   const saved=await measure(f.name+' HASH export',3000,()=>call('scene.export',{includeData:true})),reopened=(await call('scene.open',{name:'dxf-roundtrip.hash',base64:saved.base64})).objects,after=await snapshot(reopened);check(f.name+' exact native HASH persistence',JSON.stringify(s)===JSON.stringify(after));
  }
  const shape='0\nSECTION\n2\nENTITIES\n0\nLWPOLYLINE\n90\n4\n70\n1\n10\n0\n20\n0\n10\n10\n20\n0\n10\n10\n20\n10\n10\n0\n20\n10\n0\nENDSEC\n0\nEOF\n';
  const profile=(await open(shape)).objects.find(n=>n.spline),extrude=await measure('DXF editable profile Extrude',3000,()=>call('scene.create',{type:'extrude',inputs:[profile.hash]}));check('DXF profile works as native Extrude input',extrude.mesh?.triangles>0&&!extrude.buildError);const changed=(await call('spline.inspect',{id:profile.hash})).data;changed.vertices[Object.keys(changed.vertices)[0]][0]=-2;const before=(await call('diagnostics.mesh',{id:extrude.hash,geometry:true})).positionsSHA256;await call('spline.replace',{id:profile.hash,data:changed});const after=(await call('diagnostics.mesh',{id:extrude.hash,geometry:true})).positionsSHA256;check('DXF cage controls edit the native surface',after!==before);await call('edit.history',{action:'undo'});check('DXF cage edit Undo restores exact surface',(await call('diagnostics.mesh',{id:extrude.hash,geometry:true})).positionsSHA256===before);
  const sceneBefore=await call('scene.inspect');await measure('DXF completed Merge',2000,()=>call('scene.merge',{url:'tests/scenes/dxf/curves-generated.dxf'}));const merged=await call('scene.inspect');check('Merge adds native layer owners',merged.objects.length>sceneBefore.objects.length);await call('edit.history',{action:'undo'});check('Merge one Undo restores previous scene',JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(sceneBefore.objects));await call('edit.history',{action:'redo'});check('Merge one Redo restores imported geometry',JSON.stringify((await call('scene.inspect')).objects.map(({id,...n})=>n))===JSON.stringify(merged.objects.map(({id,...n})=>n)));
  const malformed=[shape.replace('90\n4','90\n5'),shape.replace('20\n10','20\nNaN'),shape.slice(0,-8),shape.replace('LWPOLYLINE','POLYLINE'),shape.replace('0\nENDSEC','0\nINSERT\n2\nmissing\n0\nENDSEC').replace(/LWPOLYLINE[\s\S]*?0\nINSERT/,'INSERT')];
  const cycle='0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\nA\n0\nINSERT\n2\nA\n0\nENDBLK\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n0\nINSERT\n2\nA\n0\nENDSEC\n0\nEOF\n';malformed.push(cycle);
  const binary=await readFile(new URL('bin_dxf_r12.dxf',folder));malformed.push(binary.subarray(0,binary.length-9));
  for(let i=0;i<malformed.length;i++){const before=await call('scene.inspect'),report=await call('diagnostics.import');let rejected=false;try{await open(malformed[i]);}catch{rejected=true;}check('Malformed DXF '+i+' preserves scene and prior report',rejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects)&&JSON.stringify(await call('diagnostics.import'))===JSON.stringify(report));}
  for(const [name,bytes] of [['CR',Buffer.from(shape.replaceAll('\n','\r'))],['CRLF+BOM',Buffer.from('\uFEFF'+shape.replaceAll('\n','\r\n'))],['UTF16',Buffer.concat([Buffer.from([255,254]),Buffer.from(shape,'utf16le')])]]){const owners=(await open(bytes,name+'.dxf')).objects;check(name+' DXF preserves contour',Object.keys((await call('spline.inspect',{id:owners.find(n=>n.spline).hash})).data.segments).length===4);}
  const entity=(type,tags)=>'0\n'+type+'\n'+tags.flat().join('\n')+'\n',file=(body,header=[])=>'0\nSECTION\n2\nHEADER\n'+header.flat().join('\n')+'\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n'+body+'0\nENDSEC\n0\nEOF\n',line=entity('LINE',[[10,1],[20,2],[30,3],[11,4],[21,5],[31,6]]);
  for(const [code,scale] of [[1,25.4],[2,304.8],[4,1],[5,10],[6,1000],[8,.0000254],[12,.000001],[13,.001],[21,1200000/3937]]){const n=(await open(file(line,[[9,'$INSUNITS'],[70,code]]))).objects.find(n=>n.spline),p=Object.values((await call('spline.inspect',{id:n.hash})).data.vertices)[0];check('DXF physical unit '+code+' and Z-up conversion',p.every((v,i)=>Math.abs(v-[scale,3*scale,-2*scale][i])<Math.max(1e-12,scale*1e-12)),p);}
  const periodic=entity('SPLINE',[[70,3],[71,2],...Array.from({length:8},(_,i)=>[40,i]),...[[0,0],[5,0],[5,5],[0,0],[5,0]].flatMap(p=>[[10,p[0]],[20,p[1]],[30,0]])]),pn=(await open(file(periodic))).objects.find(n=>n.spline),pd=(await call('spline.inspect',{id:pn.hash})).data;check('Periodic unclamped NURBS becomes an ordinary closed cage',pd.sequences.length===1&&pd.sequences[0].closed&&Object.keys(pd.segments).length>1);
  const brokenSpan=entity('SPLINE',[[70,0],[71,3],...[0,0,0,0,1,1,1,1,2,2,2,2].map(v=>[40,v]),...[0,1,2,3,10,11,12,13].flatMap(x=>[[10,x],[20,0],[30,0]])]),sn=(await open(file(brokenSpan))).objects.find(n=>n.spline),sd=(await call('spline.inspect',{id:sn.hash})).data;check('Discontinuous NURBS knot spans stay separate without invented bridges',sd.sequences.length===2&&sd.sequences.every(q=>!q.closed)&&(await call('diagnostics.import')).features.disconnectedCurveSequences===1);
  const fitPolyline=entity('POLYLINE',[[70,4]])+[...[[100,100,16],[0,0,8],[2,1,8],[4,0,8],[200,200,16]].map(([x,y,flags])=>entity('VERTEX',[[10,x],[20,y],[30,0],[70,flags]])),entity('SEQEND',[])].join(''),fn=(await open(file(fitPolyline))).objects.find(n=>n.spline),fd=(await call('spline.inspect',{id:fn.hash})).data;check('Legacy fitted POLYLINE prefers generated samples over control frames',Object.keys(fd.segments).length===2&&Object.values(fd.vertices).every(p=>p[0]<=4));
  const meta=entity('LINE',[[102,'{REACTOR'],[10,999],[20,999],[30,999],[102,'}'],[10,1],[20,2],[30,3],[11,4],[21,5],[31,6],[1001,'APP'],[1010,888],[1020,888],[1030,888]])+entity('ACAD_PROXY_ENTITY',[[310,'0001']]);const mn=(await open(file(meta))).objects.find(n=>n.spline),md=(await call('spline.inspect',{id:mn.hash})).data;check('Reactors, XDATA and unknown entities do not contaminate geometry',Object.values(md.vertices).every(p=>p[0]<=4)&&(await call('diagnostics.import')).skipped.ACAD_PROXY_ENTITY===1);
  const dos=file(entity('LINE',[[8,'Caf\x82'],[10,0],[20,0],[11,1],[21,1]]),[[9,'$DWGCODEPAGE'],[3,'DOS437']]);check('DOS437 layer names decode without a runtime dependency',(await open(Buffer.from(dos,'latin1'))).objects.some(n=>n.name==='Café'));
  const noEOF=file(line).replace('0\nEOF\n','');await open(noEOF);check('Missing optional EOF marker is diagnosed after complete sections',(await call('diagnostics.import')).features.missingEOF===1);
  const nonplanar=entity('3DFACE',[[10,0],[20,0],[30,0],[11,5],[21,0],[31,0],[12,5],[22,5],[32,2],[13,0],[23,5],[33,0]]),np=await snapshot((await open(file(nonplanar))).objects),expected=[[0,0,0],[5,0,0],[5,2,-5],[0,0,-5]];check('Nonplanar DXF face retains original vertices without projection',faces(np.meshes).flat().every(p=>expected.some(v=>norm(sub(v,p))<1e-8))&&faces(np.meshes).length===2);
  const cubePoints=[[0,0,0],[1,0,0],[1,1,0],[0,1,0],[0,0,1],[1,0,1],[1,1,1],[0,1,1]],cubeFaces=[[0,3,2,1],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]],cubeSource=cubeFaces.map(f=>entity('3DFACE',f.flatMap((v,k)=>cubePoints[v].map((x,j)=>[10+k+j*10,x])))).join(''),cubeOwner=(await open(file(cubeSource))).objects.find(n=>n.mesh),cube=(await snapshot([cubeOwner])).meshes[0],edges=new Map();for(let i=0;i<cube.ix.length;i+=3)for(let k=0;k<3;k++){const a=cube.ix[i+k],b=cube.ix[i+(k+1)%3],key=[Math.min(a,b),Math.max(a,b)].join(':');edges.set(key,(edges.get(key)||0)+1);}const cubeDiag=await call('diagnostics.mesh',{id:cubeOwner.hash,geometry:true});check('3DFACE soup shares logical vertices and forms a closed editable surface',cube.p.length===24&&cube.ix.length===36&&edges.size===18&&[...edges.values()].every(n=>n===2)&&Math.abs(cubeDiag.signedVolume-1)<1e-8,{vertices:cube.p.length/3,triangles:cube.ix.length/3,edges:edges.size,volume:cubeDiag.signedVolume});
  let invalidArgs=false;try{await call('diagnostics.import',{unknown:true});}catch{invalidArgs=true;}check('Import diagnostics reject unknown arguments before mutation',invalidArgs);
  for(const body of [entity('SPLINE',[[71,3],[10,0],[20,0]]),entity('INSERT',[[2,'A'],[70,100001]]),entity('MESH',[[92,1],[10,0],[20,0],[30,0],[93,4],[90,3],[90,0],[90,1],[90,2]])]){const before=await call('scene.inspect');let rejected=false;try{await open(file(body));}catch{rejected=true;}check('Invalid geometry/counts cannot replace the scene',rejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));}
  await page.locator('#frameSceneFile').setInputFiles(fileURLToPath(new URL('curves-generated.dxf',folder)));await page.waitForFunction(()=>!document.querySelector('#app').inert&&JSON.parse(document.querySelector('#frame-engine-canvas').dataset.scene||'{}').name==='curves-generated.dxf');await call('scene.inspect');check('Real file chooser opens DXF', (await call('diagnostics.import')).name==='curves-generated.dxf');

  await page.evaluate(()=>{window.__dxfSaveNames=[];window.__dxfSaveParts=[];window.__dxfSaveClosed=false;window.showSaveFilePicker=async options=>{__dxfSaveNames.push(options.suggestedName);return {name:options.suggestedName,createWritable:async()=>{__dxfSaveParts=[];__dxfSaveClosed=false;return {write:async bytes=>__dxfSaveParts.push(Array.from(new Uint8Array(await new Blob([bytes]).arrayBuffer()))),close:async()=>{__dxfSaveClosed=true;}};}};};});
  for(const button of ['#btnSave','incremental'])await measure('DXF native '+button+' completed write',2500,async()=>{await page.evaluate(()=>{__dxfSaveClosed=false;});if(button==='incremental'){await page.mouse.move(400,500);await page.locator('#btnSave').hover();await page.getByRole('menuitem',{name:'Save incremental (+1)',exact:true}).click();}else await page.locator(button).click();await page.waitForFunction(()=>__dxfSaveClosed&&frameEngine.idle);});check('DXF Save and Incremental propose native HASH names',JSON.stringify(await page.evaluate(()=>__dxfSaveNames))===JSON.stringify(['curves-generated.hash','curves-generated_001.hash']));const savedUI=Buffer.from(await page.evaluate(()=>__dxfSaveParts.flat()));check('UI HASH save retains editable DXF curves',(await call('scene.open',{name:'saved.hash',base64:savedUI.toString('base64')})).objects.some(n=>n.type==='spline'&&n.editable));
  const input=Buffer.from(shape).toString('base64');await page.evaluate(async base64=>{const transfer=new DataTransfer();transfer.items.add(new File([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))],'drop.dxf'));document.querySelector('#vp').dispatchEvent(new DragEvent('drop',{bubbles:true,cancelable:true,dataTransfer:transfer}));},input);check('Real drop offers Open and Merge for DXF',(await page.locator('#menu').innerText()).includes('Merge'));await page.locator('#menu button').filter({hasText:/^Open$/}).click();await page.waitForFunction(()=>!document.querySelector('#app').inert&&JSON.parse(document.querySelector('#frame-engine-canvas').dataset.scene||'{}').name==='drop.dxf');await call('scene.inspect');check('Real drop Open uses DXF decoder',(await call('diagnostics.import')).name==='drop.dxf');
  await measure('12000-line DXF completed import',6000,()=>call('scene.open',{url:'tests/scenes/dxf/large-generated.dxf'}));const large=await call('scene.inspect');check('Large line drawings batch by layer with no polygon mirror',large.objects.filter(n=>n.spline).length===1&&large.stats.triangles===0&&(await call('diagnostics.import')).curves===12000,large.stats);const frames=await call('diagnostics.frame',{frames:3});check('DXF renders with measured CPU/GPU frame timestamps',frames.frames.every(f=>Number.isFinite(f.cpuMs)&&Number.isFinite(f.gpuMs)),frames);
  return {pass:true,checks,timings,upstream:success.length};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}
  return {dxfImportChecks};
})();
export {dxfImportChecks};

// STEP import
const {stepImportChecks} = (() => {
  const sha=b=>createHash('sha256').update(b).digest('hex');
async function stepImportChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const start=performance.now(),r=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return r;};
 const menuConvert=async mesh=>{
  await page.evaluate(id=>{FrameGeometry.toPatch(node(id)).catch(()=>{});},mesh.id);
  await page.waitForFunction(id=>node(id)?.type==='spline_patch',mesh.id,{timeout:6000});
  return (await call('scene.inspect')).objects.find(n=>n.id===mesh.id);
 };
 await page.evaluate(()=>{window.stepRecognitionCalls=0;window.stepPostMessage=Worker.prototype.postMessage;Worker.prototype.postMessage=function(data,...args){if(data?.op==='recognize')window.stepRecognitionCalls++;return stepPostMessage.call(this,data,...args);};});
 try{
  const files=JSON.parse(await readFile(new URL('scenes/step/sources.json',import.meta.url))),reference=JSON.parse(await readFile(new URL('scenes/step/reference.json',import.meta.url)));const supported=files.filter(f=>f.expected!=='reject');check('At least ten successful distinct original downloaded STEP files',supported.length>=10&&new Set(supported.map(f=>f.sha256)).size>=10);
  for(const f of files){
   const bytes=await readFile(new URL('scenes/step/'+f.name,import.meta.url));
   check(f.name+' source digest',sha(bytes)===f.sha256);
   if(f.expected==='reject'){const before=await call('scene.inspect');let reason='';try{await call('scene.open',{url:'tests/scenes/step/'+f.name});}catch(e){reason=e.message;}check(f.name+' unsupported STEP example rejects atomically',/STEP:.*(?:compact|mapped assemblies|transformed assemblies)/.test(reason)&&isDeepStrictEqual((await call('scene.inspect')).objects,before.objects),reason);continue;}
   const startCount=await page.evaluate(()=>window.stepRecognitionCalls);
   const opened=await measure(f.name+' native STEP Open',6000,()=>call('scene.open',{url:'tests/scenes/step/'+f.name}));
   const meshes=opened.objects.filter(n=>n.type==='mesh'),ref=reference.find(r=>r.name===f.name);
   check(f.name+' opens directly as polygon geometry',meshes.length>0&&opened.objects.length===meshes.length&&startCount===await page.evaluate(()=>window.stepRecognitionCalls),opened.objects.map(n=>n.type));
   check(f.name+' independent reference matches source digest',ref.sourceSHA256===f.sha256);
   async function verifySurface(label,surfaces){
    const geometry=[],bounds={min:[Infinity,Infinity,Infinity],max:[-Infinity,-Infinity,-Infinity]};let volume=0;
    for(const n of surfaces){geometry.push(await page.evaluate(id=>frameEngine.readGeometry(id).then(r=>({p:Array.from(r.vertices),ix:Array.from(r.indices)})),n.hash));const d=await call('diagnostics.mesh',{id:n.hash,geometry:true});check(label+' finite indexed native surface',d.finite&&d.indicesValid,d);volume+=d.signedVolume;for(let k=0;k<3;k++){bounds.min[k]=Math.min(bounds.min[k],d.bounds.min[k]);bounds.max[k]=Math.max(bounds.max[k],d.bounds.max[k]);}}
    check(label+' independent CAD bounds',['min','max'].every(end=>bounds[end].every((v,k)=>Math.abs(v-ref.bounds[end][k])<.04)),bounds);
   const proof=await page.evaluate(([meshes,ref])=>{const sub=(a,b)=>a.map((v,k)=>v-b[k]),dot=(a,b)=>a.reduce((s,v,k)=>s+v*b[k],0),cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]],dist2=(p,a,b)=>{const ab=sub(b,a),t=Math.max(0,Math.min(1,dot(sub(p,a),ab)/(dot(ab,ab)||1)));return dot(sub(p,a.map((v,k)=>v+t*ab[k])),sub(p,a.map((v,k)=>v+t*ab[k])));},triangles=[],edges=new Map();let boundary=0,winding=0,nonManifold=0,degenerate=0;
    for(const {p,ix}of meshes){const point=i=>p.slice(i*3,i*3+3),key=i=>point(i).map(v=>Math.round(v*1e5)).join(',');for(let i=0;i<ix.length;i+=3){const ids=ix.slice(i,i+3),[a,b,c]=ids.map(point),u=sub(b,a),v=sub(c,a),normal=cross(u,v),nn=dot(normal,normal);triangles.push({min:[0,1,2].map(k=>Math.min(a[k],b[k],c[k])),max:[0,1,2].map(k=>Math.max(a[k],b[k],c[k])),a,b,c,u,v,normal,nn,uu:dot(u,u),uv:dot(u,v),vv:dot(v,v)});if(nn<1e-24)degenerate++;for(let j=0;j<3;j++){const a=key(ids[j]),b=key(ids[(j+1)%3]),k=a<b?a+'|'+b:b+'|'+a,r=edges.get(k)||[];r.push(a<b);edges.set(k,r);}}}
    for(const a of edges.values()){if(a.length===1)boundary++;if(a.length>2)nonManifold++;if(a.length===2&&a[0]===a[1])winding++;}
    let maximum=0;for(const P of ref.samples){let best=Infinity;for(const t of triangles){let lower=0;for(let k=0;k<3;k++){const d=P[k]<t.min[k]?t.min[k]-P[k]:P[k]>t.max[k]?P[k]-t.max[k]:0;lower+=d*d;}if(lower>=best)continue;const w=sub(P,t.a),wu=dot(w,t.u),wv=dot(w,t.v),den=t.uu*t.vv-t.uv*t.uv;if(den>0){const s=(wu*t.vv-wv*t.uv)/den,v=(wv*t.uu-wu*t.uv)/den;if(s>=0&&v>=0&&s+v<=1){const d=dot(w,t.normal);best=Math.min(best,d*d/t.nn);continue;}}best=Math.min(best,dist2(P,t.a,t.b),dist2(P,t.b,t.c),dist2(P,t.c,t.a));}maximum=Math.max(maximum,Math.sqrt(best));}
    return {maximum,boundary,winding,nonManifold,degenerate,triangles:triangles.length};
   },[geometry,ref]);check(label+' closed consistently oriented manifold',!proof.boundary&&!proof.winding&&!proof.nonManifold&&!proof.degenerate,proof);check(label+' independent CAD surface coverage on the displayed surface',proof.maximum<.04,proof);check(label+' independent CAD volume',Math.abs(Math.abs(volume)-Math.abs(ref.volume))<Math.max(.01,Math.abs(ref.volume)*.003),{volume,reference:ref.volume});
   }
   await verifySurface(f.name+' polygon',meshes);
   const meshDigests=await Promise.all(meshes.map(n=>call('diagnostics.mesh',{id:n.hash,geometry:true})));
   const saved=await measure(f.name+' polygon HASH save',3000,()=>call('scene.export',{includeData:true})),reopened=await measure(f.name+' polygon HASH Open',4000,()=>call('scene.open',{name:'step.hash',base64:saved.base64}));
   check(f.name+' HASH preserves original polygon owners',isDeepStrictEqual(reopened.objects.map(n=>[n.hash,n.type]),meshes.map(n=>[n.hash,n.type])));
   for(const [i,n] of reopened.objects.entries()){const d=await call('diagnostics.mesh',{id:n.hash,geometry:true});check(f.name+' exact polygon HASH persistence',d.positionsSHA256===meshDigests[i].positionsSHA256&&d.indicesSHA256===meshDigests[i].indicesSHA256);}
   const converted=[];
   for(const mesh of reopened.objects){
    const patch=await measure(f.name+' manual To Spline Patch',6000,()=>menuConvert(mesh));converted.push(patch);
    const cage=(await call('spline.inspect',{id:patch.sources[0],cells:true})).data;
    check(f.name+' creates a plain editable cubic cage',patch.type==='spline_patch'&&!patch.buildError&&cage.version===2&&!cage.sourceCells&&!cage.patchCells&&Object.keys(cage.segments).length>0,patch.spline);
    if(f.name==='rounded-cube-rounded-cube.step')check('One rounded edge needs only two cubic arcs and seven cells',patch.spline.cells===7&&Object.keys(cage.segments).length===15&&Object.values(cage.segments).filter(s=>Math.hypot(...s.ha,...s.hb)>1e-6).length===2,patch.spline);
    if(f.name==='cax-if-io1-cm-214.stp'){const d=(await call('spline.inspect',{id:patch.hash,cells:true})).report.diagnostics;check('Flange retains all seven through holes and a compact cage',d.genus===7&&patch.spline.cells<=60,d.genus);}
   }
   await verifySurface(f.name+' manual patch',converted);
   const cages=await Promise.all(converted.map(n=>call('spline.inspect',{id:n.sources[0]}))),save=await call('scene.export',{includeData:true});await call('scene.open',{name:'patch.hash',base64:save.base64});
   for(const [i,n] of converted.entries())check(f.name+' exact editable cage after HASH',isDeepStrictEqual((await call('spline.inspect',{id:n.sources[0]})).data,cages[i].data));
  }
  // This washer is generated by independent Open CASCADE, and is not counted among downloaded inputs.
  const importedWasher=(await measure('STEP washer Open',3000,()=>call('scene.open',{url:'tests/scenes/step/washer.step'}))).objects.find(n=>n.type==='mesh'),washer=await menuConvert(importedWasher);check('STEP washer has exactly ten ordinary patch cells',washer.spline.cells===10&&washer.sources.length===1,washer);const washerGeometry=await call('diagnostics.mesh',{id:washer.hash,geometry:true});check('STEP washer preserves its hole and volume',Math.abs(Math.abs(washerGeometry.signedVolume)/(Math.PI*(30*30-10*10)*6)-1)<.003,washerGeometry);
  await measure('STEP real file chooser import',3500,async()=>{await page.locator('#frameSceneFile').setInputFiles(fileURLToPath(new URL('scenes/step/washer.step',import.meta.url)));await page.waitForFunction(async previous=>{try{const s=await frameAI.call('scene.inspect');return s.objects.some(n=>n.hash!==previous&&n.type==='mesh'&&n.mesh?.triangles>0);}catch{return false;}},washer.hash,{timeout:3000});await page.waitForFunction(()=>frameEngine.idle,null,{timeout:3000});});
  await menuConvert((await call('scene.inspect')).objects.find(n=>n.type==='mesh'));
  await page.evaluate(()=>{window.__stepSaveNames=[];window.__stepSaveParts=[];window.__stepSaveClosed=false;window.showSaveFilePicker=async options=>{__stepSaveNames.push(options.suggestedName);return {name:options.suggestedName,createWritable:async()=>{__stepSaveParts=[];__stepSaveClosed=false;return {write:async bytes=>__stepSaveParts.push(Array.from(new Uint8Array(await new Blob([bytes]).arrayBuffer()))),close:async()=>{__stepSaveClosed=true;}};}};};});
  for(const button of ['#btnSave','incremental'])await measure('STEP native '+button+' write',3500,async()=>{await page.evaluate(()=>{__stepSaveClosed=false;});if(button==='incremental'){await page.mouse.move(400,500);await page.locator('#btnSave').hover();await page.getByRole('menuitem',{name:'Save incremental (+1)',exact:true}).click();}else await page.locator(button).click();await page.waitForFunction(()=>__stepSaveClosed&&frameEngine.idle,null,{timeout:3000});});check('STEP Save and Save Incremental propose HASH filenames',isDeepStrictEqual(await page.evaluate(()=>__stepSaveNames),['washer.hash','washer_001.hash']));const savedWasher=Buffer.from(await page.evaluate(()=>__stepSaveParts.flat())),restored=(await call('scene.open',{name:'washer_001.hash',base64:savedWasher.toString('base64')})).objects.find(n=>n.type==='spline_patch');check('UI-saved STEP HASH retains the ten-cell editable cage',restored.spline.cells===10&&restored.sources.length===1);
  const exports=[];for(const format of ['stl','glb'])exports.push([format,await measure('STEP patch '+format+' export',3000,()=>call('scene.export',{format,includeData:true}))]);for(const [format,file]of exports){const reopened=await call('scene.open',{name:'washer.'+format,base64:file.base64}),mesh=reopened.objects.find(n=>n.mesh),d=await call('diagnostics.mesh',{id:mesh.hash,geometry:true});check('STEP patch '+format+' export preserves printable surface volume',mesh.type==='mesh'&&d.finite&&d.indicesValid&&Math.abs(Math.abs(d.signedVolume)/Math.abs(washerGeometry.signedVolume)-1)<.001,d.signedVolume);}
  const polygonWasher=engineeringFixtures().find(f=>f.name==='washer'),mesh=await call('mesh.create',{vertices:polygonWasher.vertices,indices:polygonWasher.indices}),converted=await measure('Ordinary polygon washer To Spline Patch',3000,()=>call('mesh.toSplinePatch',{id:mesh.hash}));check('Existing polygon conversion also gives exactly ten cells',converted.spline.cells===10&&converted.sources.length===1,converted);
  const sector=degrees=>{const n=32,start=.19,end=start+degrees*Math.PI/180,contour=[[0,0],...Array.from({length:n+1},(_,i)=>[30*Math.cos(start+(end-start)*i/n),30*Math.sin(start+(end-start)*i/n)])],count=contour.length,vertices=[-3,3].flatMap(y=>contour.flatMap(([x,z])=>[x,y,z])),indices=[];for(let i=1;i+1<count;i++)indices.push(0,i,i+1,count,count+i+1,count+i);for(let i=0;i<count;i++){const j=(i+1)%count;indices.push(i,count+i,count+j,i,count+j,j);}return {vertices,indices};};
  for(const degrees of [3,10,35,110]){const mesh=await call('mesh.create',sector(degrees)),patch=await measure(degrees+' degree sector To Spline Patch',3000,()=>call('mesh.toSplinePatch',{id:mesh.hash}));check(degrees+' degree sector keeps a compact circular boundary',!patch.buildError&&patch.spline.cells<=8,patch);const data=(await call('spline.inspect',{id:patch.sources[0]})).data,curves=Object.values(data.segments).filter(s=>Math.hypot(...s.ha,...s.hb)>1e-8);let error=0;for(const s of curves){const a=data.vertices[s.a],b=data.vertices[s.b],c=a.map((v,k)=>v+s.ha[k]),d=b.map((v,k)=>v+s.hb[k]);for(let i=0;i<=64;i++){const t=i/64,u=1-t,p=a.map((v,k)=>u*u*u*v+3*u*u*t*c[k]+3*u*t*t*d[k]+t*t*t*b[k]);error=Math.max(error,Math.abs(Math.hypot(p[0],p[2])-30));}}check(degrees+' degree arc is circular rather than flattened',curves.length>=2&&error<.015,{curves:curves.length,error});const d=await call('diagnostics.mesh',{id:patch.hash,geometry:true});check(degrees+' degree sector preserves volume',Math.abs(Math.abs(d.signedVolume)/(Math.PI*30*30*6*degrees/360)-1)<.02,d.signedVolume);}
  const opened=await call('scene.open',{url:'tests/scenes/step/cube-fcstd-cube.step'}),patch=await menuConvert(opened.objects.find(n=>n.type==='mesh')),source={hash:patch.sources[0]},original=(await call('spline.inspect',{id:source.hash})).data,changed=structuredClone(original),key=Object.keys(changed.vertices)[0];changed.vertices[key][0]+=1;const before=await call('diagnostics.mesh',{id:patch.hash,geometry:true});await measure('Imported STEP cage control edit',3000,()=>call('spline.replace',{id:source.hash,data:changed}));const after=await call('diagnostics.mesh',{id:patch.hash,geometry:true});check('STEP source control changes generated surface',before.positionsSHA256!==after.positionsSHA256);await call('edit.history',{action:'undo'});check('STEP cage edit exact Undo',(await call('diagnostics.mesh',{id:patch.hash,geometry:true})).positionsSHA256===before.positionsSHA256);await call('edit.history',{action:'redo'});check('STEP cage edit exact Redo',(await call('diagnostics.mesh',{id:patch.hash,geometry:true})).positionsSHA256===after.positionsSHA256);
  const snapshot=await call('scene.inspect'),merged=await measure('STEP native Merge',3000,()=>call('scene.merge',{url:'tests/scenes/step/rounded-cube-rounded-cube.step'}));check('STEP Merge adds one polygon part',merged.objects.length===1&&merged.objects[0].type==='mesh'&&(await call('scene.inspect')).objects.length===snapshot.objects.length+1);await call('edit.history',{action:'undo'});check('STEP Merge has one exact Undo',JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(snapshot.objects));
  const mixed=await measure('Mixed STEP Open',6000,()=>call('scene.open',{url:'tests/scenes/step/mixed.step'})),mixedMesh=mixed.objects.filter(n=>n.type==='mesh');check('Mixed STEP opens both independent polygon parts',mixedMesh.length===2&&mixed.objects.length===2,mixed.objects);
  const box=mixedMesh.find(n=>n.mesh.triangles===12);await menuConvert(box);const torusOwner=mixedMesh.find(n=>n!==box),mixedTypes=(await call('scene.inspect')).objects.map(n=>n.type);
  const torus=await call('diagnostics.mesh',{id:torusOwner.hash,geometry:true});check('Unrecognized torus retains its finite polygon surface and volume',torus.finite&&torus.indicesValid&&Math.abs(Math.abs(torus.signedVolume)/(2*Math.PI*Math.PI*30*8*8)-1)<.003,torus);const mixedSave=await call('scene.export',{includeData:true}),mixedReload=await call('scene.open',{name:'mixed.hash',base64:mixedSave.base64});check('Mixed STEP HASH preserves patch, cage and polygon types',isDeepStrictEqual(mixedReload.objects.map(n=>n.type),mixedTypes));
  const mixedBefore=await call('scene.inspect'),mixedMerge=await measure('Mixed STEP Merge',6000,()=>call('scene.merge',{url:'tests/scenes/step/mixed.step'}));check('Mixed STEP Merge publishes both surfaces in one transaction',mixedMerge.objects.length===2&&(await call('scene.inspect')).objects.length===mixedBefore.objects.length+2);await call('edit.history',{action:'undo'});check('Mixed STEP Merge Undo preserves the previous mixed scene',isDeepStrictEqual((await call('scene.inspect')).objects,mixedBefore.objects));await call('edit.history',{action:'redo'});const mixedRedo=await call('scene.inspect');check('Mixed STEP Merge Redo restores both representations',mixedRedo.objects.filter(n=>n.type==='mesh').length===3&&mixedRedo.objects.filter(n=>n.type==='spline_patch').length===1);
  const bulge=await measure('Trimmed B-spline STEP Open',6000,()=>call('scene.open',{url:'tests/scenes/step/interior-bulge.step'}));
  const sheet=bulge.objects.find(o=>o.type==='mesh'),geometry=await call('diagnostics.mesh',{id:sheet.hash,geometry:true});
  const height=await page.evaluate(async id=>{
    const {vertices}=await frameEngine.readGeometry(id);
    let peak=-Infinity;
    for(let i=1;i<vertices.length;i+=3)peak=Math.max(peak,vertices[i]);
    return peak;
  },sheet.hash);
  check('Planar boundaries preserve the exact NURBS interior height',geometry.finite&&geometry.indicesValid&&height===5.625,{height});
  const valid=await readFile(new URL('scenes/step/cube-fcstd-cube.step',import.meta.url),'utf8');for(const [name,text]of [['truncated',valid.slice(0,-100)],['missing-ref',valid.replace(/#\d+ = CARTESIAN_POINT\('[^']*',\([^;]+;/,'')],['bad-coordinate',valid.replace(/CARTESIAN_POINT\('[^']*',\(/,"CARTESIAN_POINT('',(1.E999,")],['unsupported-surface',valid.replaceAll('PLANE(', 'OFFSET_SURFACE(')],['duplicate-id',valid.replace('ENDSEC;\nEND-ISO',"#1=PLANE('',#1);\nENDSEC;\nEND-ISO")]]){const before=await call('scene.inspect');let rejected=false;try{await call('scene.open',{name:name+'.step',base64:Buffer.from(text).toString('base64')});}catch{rejected=true;}check('STEP '+name+' rejects before scene replacement',rejected&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(before.objects));}
  const frame=await call('diagnostics.frame',{frames:3});check('Imported STEP renders with real CPU/GPU timestamps',frame.frames.every(f=>Number.isFinite(f.cpuMs)&&Number.isFinite(f.gpuMs)),frame);return {pass:true,checks,timings,models:files.filter(f=>f.expected!=='reject').length};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}finally{await page.evaluate(()=>{Worker.prototype.postMessage=stepPostMessage;delete window.stepPostMessage;delete window.stepRecognitionCalls;});}
}
  return {stepImportChecks};
})();
export {stepImportChecks};

async function stlExportChecks(page){
  return page.evaluate(async()=>{
    const checks=[],timings=[],call=(name,args={})=>frameAI.call(name,args);
    const check=(name,pass,detail)=>checks.push({name,pass,detail});
    let reference;
    for(const paged of [false,true]){
      await call('scene.new');
      const name=paged?'Paged STL':'Buffer STL';
      const base=await call('mesh.create',{vertices:[4,0,0,5,0,0,4,2,0,4,0,3],indices:[0,2,1,0,1,3,0,3,2,1,2,3],...paged?{storage:'texture'}:{}});
      const mirror=await call('scene.create',{type:'symmetry',inputs:[base.hash],params:{X:true,Y:false,Z:false}});
      await call('scene.create',{type:'cloner',inputs:[mirror.hash],params:{'count x':512,'count y':1,'count z':1,'spacing x':13}});
      await call('diagnostics.frame',{frames:2});
      check(name+' source backend',!!frameEngine.scene.meshes.find(m=>m.hashId===base.hash).paged===paged);
      const chunks=[],map=GPUBuffer.prototype.mapAsync;
      let reads=0,closed=false,output;
      const writable={write:part=>chunks.push(part),close:()=>{closed=true;}};
      GPUBuffer.prototype.mapAsync=function(...args){
        if(this.label==='paired geometry readback'||this.label==='bounded HASH slice readback')reads++;
        return map.apply(this,args);
      };
      const start=performance.now();
      try{output=await frameEngine.saveSTL(paged?writable:null);}
      finally{GPUBuffer.prototype.mapAsync=map;}
      const ms=performance.now()-start,limit=1500;
      timings.push({name,ms,limit});
      check(name+' export latency',ms<limit,{ms,limit});
      check(name+' reuses one source for 1024 occurrences',reads===(paged?2:1),{reads});
      const bytes=new Uint8Array(await (paged?new Blob(chunks):output).arrayBuffer());
      check(name+' records',bytes.length===84+4096*50&&new DataView(bytes.buffer).getUint32(80,true)===4096);
      if(paged)check('Streamed STL matches the Blob byte for byte',closed&&output.bytes===reference.length&&reference.every((v,i)=>bytes[i]===v));
      else reference=bytes;
    }
    return {pass:checks.every(c=>c.pass),checks,timings};
  });
}

export const fileIoBrowserStages = [
  {id: "filePermissionActivation", run: () => filePermissionActivationChecks({executablePath: process.env.FRAME_BROWSER}), browserOnly: true},
  {id: "fileBridgeBrowser", run: fileBridgeBrowserChecks, isolated: true},
  {id: "fileHostBrowser", run: fileHostBrowserChecks, isolated: true},
  {id: "fileHostLargeBrowser", run: fileHostLargeBrowserChecks, isolated: true},
  {id: "filePermissionBrowser", run: filePermissionBrowserChecks, isolated: true},
  {id: "fileControls", run: fileControlsChecks, delegateReload: true},
  {id: "filePlayback", run: filePlaybackChecks, isolated: true},
  {id: "projectFilesBrowser", run: projectFilesBrowserChecks, script: true, isolated: true},
  {id: "importPerformance", run: importPerformanceChecks},
  {id: "geometryFormats", run: geometryFormatChecks, isolated: true},
  {id: "stlExport", run: stlExportChecks, isolated: true},
  {id: "objImport", run: objImportChecks},
  {id: "printFormats", run: printFormatChecks, isolated: true},
  {id: "svgImport", run: svgImportChecks},
  {id: "dxfImport", run: dxfImportChecks, isolated: true},
  {id: "stepImport", run: stepImportChecks, isolated: true},
];

export const fileIoBrowserChecks = (options = {}) => runBrowserSuite("file-io-browser", fileIoBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("file-io-browser", fileIoBrowserStages, {cli: true, reportFile: "file-io-browser.json"}));
}
