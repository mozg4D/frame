import {isMainModule, runCPUSuite, createCapturedConsole, finalizeCapturedScript} from "./test-policy.mjs";
import vm, {runInNewContext} from "node:vm";
import {freshBrowserCore,loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {extractCommandCatalog, extractBetween, hasCode, extractFunction} from "./source-extract.mjs";
import {request as httpRequest, createServer} from "node:http";
import assert from "node:assert/strict";
import {mkdtemp, writeFile, readFile, readdir, rm, symlink} from "node:fs/promises";
import {tmpdir} from "node:os";
import {join} from "node:path";
import {createHash, randomBytes, timingSafeEqual} from "node:crypto";
import {startFileHost} from "../tools/file-host.mjs";
import {connectFrameFileHost} from "../tools/file-host-client.mjs";
import {consumeExpectedHostConsoleErrors} from "./file-io-browser.mjs";
import {createFileBridge, attachFileBridge} from "../tools/file-bridge.mjs";
import {setImmediate as _imp1_setImmediate} from "node:timers/promises";
import {EventEmitter} from "node:events";

// Project file fixture
  // Transport and permission tests stream arbitrary bytes. The browser tests cover actual HASH records.
export async function installProjectFileFixture(context, source) {
  context.frameWasm??=await loadActualBrowserFrameWasmCore();
  vm.runInContext(extractBetween(source,'const frameHistoryBudget =','window.frameUIUndoBytes='),context);
  const index={version:'test document',records:new Map(),owners:[]};
  context.createFrameFileIndex=()=>({read:async()=>index,written:async()=>index,record:async()=>{}});
  context.frameCompareFileIndexes=()=>[];
  context.FrameFileSources={boundFolder:()=>null,findProjectFolder:async()=>null,projectPaths:async()=>[],prepareProject:async()=>{}};
  context.frameClearInstanceNotice??=()=>{};
  context.frameInstanceNotice??=()=>{};
  context.window.addEventListener=()=>{};
  context.document.addEventListener=()=>{};
  context.$??=()=>({hidden:true});
  context.setInterval=()=>1;
  context.clearInterval=()=>{};
  vm.runInContext(extractBetween(source,'const FrameProjectFile=(()=>{','function frameHostFileHandle('),context);
}

// Real document policy, history and project controller with in-memory handles.
export async function projectSyncChecks(){
 const source=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 const test=async(label,fn)=>{await fn();checks.push(label);};
 let loads=0,writes=0,aborts=0,beforeClose,beforeRead;
 function handle(name,version){
  return {name,version,stamp:1,update(v){this.version=v;this.stamp++;},
   async getFile(){
    const pause=beforeRead;beforeRead=null;await pause?.();
    if(!this.version)throw new DOMException('Missing file','NotFoundError');
    return {size:10,lastModified:this.stamp,version:this.version};
   },
   async createWritable({mode}){
    assert.equal(mode,'exclusive');
    return {write:async()=>{},abort:async()=>{aborts++;},close:async()=>{writes++;this.update('saved');}};
   }};
 }
 const engine={canDetachView:()=>true,restoreProjectCamera(){},loadFile:async()=>{loads++;},
  saveHash:async sink=>{await sink.write(new Uint8Array([1]));await beforeClose?.();await sink.close();}};
 const c=vm.createContext({document:{},window:{frameEngine:engine},frameWasm:await freshBrowserCore(),
  clearTimeout(){},setTimeout:()=>1,sceneFileHandle:null,frameSetSceneFileName(){},
  frameUITransaction:null,numericSession:null,treeGesture:null,FrameViewWindows:{},selected:new Set(),nodes:[],
  anchorId:null,focusId:null,frameSelectEngineObjects:async()=>{},refreshSelection(){},FrameAuthorData:{},
  frameLastHistorySerial:0,displayUnitIndex:2,rescaleUnitIndex:2,frameCurves:{},timelineFrame:1,timelineTotal:120,
  cameraNavigationRevisions:new Map()});
 await installProjectFileFixture(c,source);
 c.createFrameFileIndex=()=>({read:async file=>file,written:async()=>({version:'saved'}),record:()=>{}});
 const getter=extractBetween(source,'      get fileEditStamp() {','      restoreProjectCamera(');
 vm.runInContext(extractBetween(source,'function frameSessionHistory(','function frameLastUiLeaseSnapshot(')+
  "Object.defineProperty(window.frameEngine,'fileEditStamp',Object.getOwnPropertyDescriptor({"+getter+"},'fileEditStamp'))",c);
 const project=vm.runInContext('FrameProjectFile',c),f=handle('a.hash','a'),other=handle('b.hash','b');
 const reload=(baseVersion,version)=>project.sync({reload:true,baseVersion,version});
 const busy=e=>e.code==='BUSY',conflict=e=>e.code==='FILE_CONFLICT';
 await project.open(f);
 await test('Clean unchanged files stay open and stale reload tokens cannot discard a draft',async()=>{
  await reload('a','a');assert.equal(loads,1);
  await assert.rejects(()=>reload('old','a'),conflict);assert.equal(project.status().state,'current');
  c.timelineFrame++;await reload('a','a');assert.equal(loads,2);assert(!project.status().dirty);
 });
 await test('Undo and redo keep uncommitted history through conflict and repeated sync',async()=>{
  const h=c.frameSessionHistory;
  const lease=h(3,{kind:1,approxBytes:200,uiBytes:200,flags:2,label:'Name'}).leaseId;
  assert(lease);assert(project.status().dirty);
  f.update('a2');const first=await project.sync();assert.equal(first.state,'conflict');
  for(const isUndo of [true,false]){
   assert.equal(h(12,{isUndo}).lease.leaseId,lease);assert.equal(h(13,{hostOk:true}).kind,1);
   const state=h(2);assert.equal(state.redoDepth,isUndo?1:0);assert.equal(state.undoDepth,isUndo?0:1);
   const change=await project.sync({verify:true});assert.equal(change.cursor,first.cursor);assert(change.dirty);
  }
  await assert.rejects(()=>reload('a','old'),conflict);
  beforeRead=()=>{c.timelineFrame++;};await assert.rejects(()=>reload('a','a2'),busy);
  await reload('a','a2');assert.equal(loads,3);assert(!project.status().dirty);
 });
 await test('An external write while saving aborts the losing stream without replacing the open document',async()=>{
  const started=Promise.withResolvers(),resume=Promise.withResolvers();
  beforeClose=()=>{started.resolve();return resume.promise;};
  const saving=project.save(f);await started.promise;f.update('a3');resume.resolve();
  await assert.rejects(saving,conflict);beforeClose=null;
  assert.equal(writes,0);assert.equal(aborts,1);assert.equal(project.status().diskVersion,'a3');
  assert.equal(project.status().baseVersion,'a2');assert.equal(f.version,'a3');
  await project.sync({verify:true});assert.equal(project.status().baseVersion,'a3');
 });
 await test('Missing or switched handles cannot publish a stale save or reload',async()=>{
  f.update(null);await assert.rejects(()=>project.sync(),{name:'NotFoundError'});
  await assert.rejects(()=>project.save(f),{name:'NotFoundError'});assert.equal(aborts,2);
  f.update('a4');
  beforeRead=()=>project.open(other);
  await project.sync({verify:true});assert.equal(project.status().baseVersion,'b');
  beforeClose=()=>project.open(f);await assert.rejects(()=>project.save(other),busy);
  assert.equal(writes,0);assert.equal(aborts,3);assert.equal(project.status().baseVersion,'a4');
  beforeClose=null;await project.save(f);assert.equal(writes,1);assert.equal(project.status().baseVersion,'saved');
 });
 await test('The file host detects changes between version check and commit and can recover',async()=>{
  const host=handle('host.hash','base'),read=host.getFile;
  host.frameHostPath='/memory/host.hash';
  host.stat=async()=>({version:String(host.stamp)});
  host.getFile=async()=>{const file=await read.call(host);host.lastReceipt=await host.stat();return file;};
  host.createWritable=async expected=>{
   assert.equal(expected,String(host.stamp));
   return {write:async()=>{},abort:async()=>{aborts++;},close:async()=>{
    if(expected!==String(host.stamp))throw Object.assign(Error('Changed'),{code:'FILE_CONFLICT'});
    writes++;host.update('saved');host.lastReceipt=await host.stat();
   }};
  };
  await project.open(host);host.update('base');
  beforeClose=()=>host.update('external');await assert.rejects(()=>project.save(host),conflict);
  assert.equal(host.version,'external');assert.equal(project.status().diskVersion,'external');
  assert.equal(project.status().baseVersion,'base');assert.equal(writes,1);assert.equal(aborts,4);
  beforeClose=null;host.update('base');await project.sync({verify:true});
  assert.equal(project.status().state,'current');
  await project.save(host);assert.equal(host.version,'saved');assert.equal(writes,2);
 });
 return {pass:true,checks};
}

// Run inside the test page. Repeated saves must be able to read the bytes previously written.
export async function installTestSavePicker(){
  const directory=await navigator.storage.getDirectory();
  window.__saves=[];window.__filePickers=[];window.__cancelSave=false;
  window.showSaveFilePicker=async options=>{
    __filePickers.push(options);if(__cancelSave)throw new DOMException('Cancelled','AbortError');
    const handle=await directory.getFileHandle(options.suggestedName,{create:true}),create=handle.createWritable.bind(handle);
    handle.createWritable=async settings=>{
      const stream=await create(settings),close=stream.close.bind(stream),record={name:handle.name,types:options.types};
      __saves.push(record);
      stream.close=async()=>{await close();record.bytes=new Uint8Array(await (await handle.getFile()).arrayBuffer());record.closed=true;};
      return stream;
    };
    return handle;
  };
}

// File host
export async function fileHostChecks(){
 const dir=await mkdtemp(join(tmpdir(),'frame-file-host-')),source=join(dir,'source.hash'),target=join(dir,'target.hash'),denied=join(dir,'denied.hash'),origin='https://mozg4d.github.io',checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 const bytes=Buffer.alloc(20*1024*1024+7);for(let i=0;i<bytes.length;i+=4096)bytes[i]=i%251;await writeFile(source,bytes);const host=await startFileHost({paths:[source,target],origin});
 const request=(route,key,body={},headers={})=>new Promise((resolve,reject)=>{const req=httpRequest(host.url+route,{method:'POST',headers:{Origin:origin,Authorization:'Bearer '+key,'Content-Type':'application/json',...headers}},response=>{const chunks=[];response.on('data',c=>chunks.push(c));response.on('end',()=>{try{resolve({status:response.statusCode,body:JSON.parse(Buffer.concat(chunks).toString('utf8')),origin:response.headers['access-control-allow-origin']||null});}catch(e){reject(e);}});});req.on('error',reject);req.end(JSON.stringify(body));}),connect=async()=>{const r=await request('connect',host.token);assert.equal(r.status,200);return r.body.session;};
 try{
  check('Expected-error accounting preserves extra and unrelated failures',()=>{const allowed={url:'http://127.0.0.1:1/file',text:'intentional 400',count:1},r=consumeExpectedHostConsoleErrors([{url:allowed.url,text:allowed.text},{url:allowed.url,text:allowed.text},{url:allowed.url,text:'unexpected'},{url:'http://127.0.0.1:2/file',text:allowed.text}],[allowed]);assert.equal(r.matched.length,1);assert.equal(r.unexpected.length,3);assert.equal(allowed.count,1);});
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');check('PWA and legacy attachment use the exact same connection implementation',()=>assert.ok(hasCode(html,connectFrameFileHost.toString())));
  let r=await request('connect','f'.repeat(64));check('Wrong credential rejects before session allocation',()=>assert.equal(r.status,403));r=await request('connect',host.token,{}, {Origin:'https://example.org'});check('Different origin rejects without CORS grant',()=>{assert.equal(r.status,403);assert.equal(r.origin,null);});r=await request('connect',host.token,{}, {Host:'attacker.example'});check('DNS rebinding authority rejects',()=>assert.equal(r.status,403));r=await request('connect','é'.repeat(64));check('Non-ASCII malformed credential does not crash the host',()=>assert.equal(r.status,403));
  const session=await connect();r=await request('file',host.token,{op:'beginRead',path:source});check('Bootstrap token cannot access filesystem operations',()=>assert.equal(r.status,403));r=await request('file',session,{op:'beginWrite',path:denied});check('Connected document cannot grant another path',()=>assert.equal(r.status,400));
  const second=await connect(),transfer=(await request('file',session,{op:'beginRead',path:source})).body;assert.ok(transfer.id);r=await request('file',second,{op:'read',id:transfer.id});check('Another document session cannot access a transfer',()=>assert.equal(r.status,400));
  const at=performance.now(),chunks=[];let done=false;while(!done){r=await request('file',session,{op:'read',id:transfer.id});assert.equal(r.status,200);chunks.push(Buffer.from(r.body.base64,'base64'));done=r.body.done;}r=await request('file',session,{op:'finish',id:transfer.id});const digest=createHash('sha256').update(bytes).digest('hex');check('More than16MiB streams with exact bytes and digest',()=>{assert.deepEqual(Buffer.concat(chunks),bytes);assert.equal(r.body.sha256,digest);});
  for(let pass=0;pass<2;pass++){const write=(await request('file',session,{op:'beginWrite',path:target})).body;assert.ok(write.id);if(pass){
   for(const base64 of ['AAA','A===','AA=A','====','AA-_','AA\n='])
    assert.equal((await request('file',session,{op:'write',id:write.id,base64})).status,400);
  }
  // Cover both the usual streaming batches and one authenticated multi-batch request.
  for(const chunk of pass?[bytes]:chunks)assert.equal((await request('file',session,{op:'write',id:write.id,base64:chunk.toString('base64')})).status,200);r=await request('file',session,{op:'finish',id:write.id});check((pass?'Single-request':'Streamed')+' save completes with exact receipt and file',()=>assert.equal(r.body.sha256,digest));assert.deepEqual(await readFile(target),bytes);}
  const ms=performance.now()-at;timings.push({name:'20MiB read and two atomic saves over actual loopback HTTP',ms,budget:15000});check('Completed transfer budget',()=>assert.ok(ms<15000));
  const write=(await request('file',session,{op:'beginWrite',path:target})).body;await request('file',session,{op:'write',id:write.id,base64:'bmV3'});await request('disconnect',session);r=await request('file',session,{op:'finish',id:write.id});check('Disconnect revokes session and aborts incomplete save',()=>assert.equal(r.status,403));assert.deepEqual(await readFile(target),bytes);const files=await readdir(dir);check('No temporary output remains after disconnect',()=>assert.ok(!files.some(n=>n.startsWith('.frame-'))));
  const third=await connect();check('A new document can reconnect with explicit authorization',()=>assert.notEqual(third,session));await request('disconnect',third);await request('disconnect',second);
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}finally{await host.close();await rm(dir,{recursive:true,force:true});}
}

// File host concurrency
const {fileHostConcurrencyChecks} = (() => {
  const pause=ms=>new Promise(resolve=>setTimeout(resolve,ms));
const deferred=()=>{let resolve;const promise=new Promise(r=>resolve=r);return {promise,resolve};};
const bounded=async promise=>{let timer;try{return await Promise.race([promise,new Promise((_,reject)=>{timer=setTimeout(()=>reject(Error('Concurrency test timed out')),5000);})]);}finally{clearTimeout(timer);}};

async function fileHostConcurrencyChecks(){
 const dir=await mkdtemp(join(tmpdir(),'frame-host-concurrency-')),target=join(dir,'project.hash'),other=join(dir,'other.hash'),origin='https://mozg4d.github.io',checks=[],timings=[],hosts=[];
 const check=(name,fn)=>{fn();checks.push({name,pass:true});};
 const create=async(factory=startFileHost,options={})=>{const host=await factory({paths:[target,other],origin,...options});hosts.push(host);return host;};
 const request=async(host,route,key,body={})=>{const response=await fetch(host.url+route,{method:'POST',headers:{Origin:origin,Authorization:'Bearer '+key,'Content-Type':'application/json'},body:JSON.stringify(body),signal:AbortSignal.timeout(5000)});return {status:response.status,body:await response.json()};};
 const connect=async host=>{const r=await request(host,'connect',host.token);assert.equal(r.status,200);return r.body.session;};
 const file=(host,key,body)=>request(host,'file',key,body);
 const begin=async(host,key,path=target,op='beginWrite')=>{const r=await file(host,key,{op,path});assert.equal(r.status,200,JSON.stringify(r.body));assert.equal(typeof r.body.id,'string');return r.body.id;};
 const write=async(host,key,id,text)=>{const r=await file(host,key,{op:'write',id,base64:Buffer.from(text).toString('base64')});assert.equal(r.status,200,JSON.stringify(r.body));};
 const abort=async(host,key,id)=>{const r=await file(host,key,{op:'abort',id});assert.equal(r.status,200,JSON.stringify(r.body));};
 const noTemps=async()=>assert.ok(!(await readdir(dir)).some(name=>name.startsWith('.frame-')));
 let releaseBegin=null;
 const at=performance.now();
 try{
  await writeFile(target,'original');await writeFile(other,'other original');
  const host=await create(),a=await connect(host),b=await connect(host);
  const competing=await Promise.all([a,b].map(key=>file(host,key,{op:'beginWrite',path:target}))),winner=competing[0].status===200?a:b,loser=winner===a?b:a,id=competing.find(r=>r.status===200)?.body.id;
  check('Two document sessions cannot begin writes to the same exact path',()=>{assert.equal(competing.filter(r=>r.status===200).length,1);assert.equal(competing.filter(r=>r.status===400).length,1);assert.match(competing.find(r=>r.status===400).body.error,/Another write/);});
  await write(host,winner,id,'first save');let r=await file(host,winner,{op:'finish',id});let bytes=await readFile(target,'utf8');
  check('The sole winning save commits exact bytes and receipt',()=>{assert.equal(r.status,200);assert.equal(bytes,'first save');assert.equal(r.body.sha256,createHash('sha256').update(bytes).digest('hex'));});
  let next=await begin(host,loser);await write(host,loser,next,'second save');r=await file(host,loser,{op:'finish',id:next});bytes=await readFile(target,'utf8');
  check('Successful finish releases the path lock for another document',()=>{assert.equal(r.status,200);assert.equal(bytes,'second save');});
  let transfer=await begin(host,a);await write(host,a,transfer,'must abort');await abort(host,a,transfer);next=await begin(host,b);await abort(host,b,next);bytes=await readFile(target,'utf8');await noTemps();
  check('Explicit abort releases the shared lock and preserves committed bytes',()=>assert.equal(bytes,'second save'));

  transfer=await begin(host,a);
  for(const op of ['read','write','finish','abort']){r=await file(host,b,{op,id:transfer,base64:'Zm9yZWlnbg=='});check('A foreign document cannot '+op+' an owned transfer',()=>{assert.equal(r.status,400);assert.match(r.body.error,/unauthorized|Unknown/);});}
  await write(host,a,transfer,'owner remains valid');await abort(host,a,transfer);
  const read=await begin(host,a,target,'beginRead');r=await file(host,b,{op:'read',id:read});check('Read transfer IDs also remain document-private',()=>assert.equal(r.status,400));r=await file(host,a,{op:'read',id:read});check('Denied foreign access leaves the owner read usable',()=>{assert.equal(r.status,200);assert.equal(Buffer.from(r.body.base64,'base64').toString(),'second save');});assert.equal((await file(host,a,{op:'finish',id:read})).status,200);

  const ownedA=await begin(host,a),ownedB=await begin(host,b,other);await write(host,a,ownedA,'discarded');await write(host,b,ownedB,'other committed');assert.equal((await request(host,'disconnect',a)).status,200);r=await file(host,b,{op:'finish',id:ownedB});bytes=await readFile(other,'utf8');
  check('Disconnect aborts only the departing document transfers',()=>{assert.equal(r.status,200);assert.equal(bytes,'other committed');});
  next=await begin(host,b);await abort(host,b,next);bytes=await readFile(target,'utf8');await noTemps();r=await file(host,a,{op:'finish',id:ownedA});
  check('Disconnect releases the lock without saving the partial file',()=>{assert.equal(bytes,'second save');assert.equal(r.status,403);});

  const c=await connect(host);transfer=await begin(host,b);await write(host,b,transfer,'stale save');await writeFile(target,'external edit');r=await file(host,b,{op:'finish',id:transfer});check('External modification rejects final rename',()=>{assert.equal(r.status,400);assert.match(r.body.error,/Target changed/);});r=await file(host,c,{op:'beginWrite',path:target});check('Failed finish remains owned and reserved until explicit cleanup',()=>assert.equal(r.status,400));assert.equal((await request(host,'disconnect',b)).status,200);next=await begin(host,c);await abort(host,c,next);bytes=await readFile(target,'utf8');await noTemps();check('Disconnect cleans a failed finish and releases its lock',()=>assert.equal(bytes,'external edit'));
  await host.close();

  const idleHost=await create(startFileHost,{idleMs:120}),expiring=await connect(idleHost),surviving=await connect(idleHost),expiredWrite=await begin(idleHost,expiring),keptWrite=await begin(idleHost,surviving,other);await write(idleHost,expiring,expiredWrite,'expired');await write(idleHost,surviving,keptWrite,'survivor');
  for(let i=0;i<12;i++){await pause(35);r=await request(idleHost,'connect',idleHost.token,{session:surviving});assert.equal(r.status,200);assert.equal(r.body.session,surviving);}
  r=await file(idleHost,expiring,{op:'finish',id:expiredWrite});check('Idle expiry revokes the expired session without committing its write',()=>assert.equal(r.status,403));next=await begin(idleHost,surviving);await abort(idleHost,surviving,next);bytes=await readFile(target,'utf8');check('Idle cleanup releases the same-path lock for a live document',()=>assert.equal(bytes,'external edit'));r=await file(idleHost,surviving,{op:'finish',id:keptWrite});bytes=await readFile(other,'utf8');await noTemps();check('Idle cleanup preserves another document in-progress transfer',()=>{assert.equal(r.status,200);assert.equal(bytes,'survivor');});await idleHost.close();

  // Execute the shipped factory unchanged; only delay a real bridge result in
  // this test context to control the begin/disconnect interleaving reliably.
  const observed=deferred(),held=deferred();releaseBegin=held.resolve;let hold=true,created=0,closed=0;
  const factory=runInNewContext('('+startFileHost.toString()+')',{URL,Buffer,Date,createServer,randomBytes,timingSafeEqual,setInterval,clearInterval,createFileBridge:async paths=>{created++;const real=await createFileBridge(paths);return {call:async args=>{const result=await real.call(args);if(hold&&args.op==='beginWrite'){hold=false;observed.resolve();await held.promise;}return result;},close:async()=>{closed++;await real.close();}};}});
  const controlled=await create(factory),departing=await connect(controlled),remaining=await connect(controlled),pending=file(controlled,departing,{op:'beginWrite',path:target});await bounded(observed.promise);r=await request(controlled,'disconnect',departing);assert.equal(r.status,200);releaseBegin();r=await pending;releaseBegin=null;
  check('Disconnect during awaited begin rejects the late transfer result',()=>{assert.equal(r.status,400);assert.match(r.body.error,/closed/);});await noTemps();next=await begin(controlled,remaining);await abort(controlled,remaining,next);bytes=await readFile(target,'utf8');
  check('Late begin is aborted without leaving a temporary file or path lock',()=>assert.equal(bytes,'external edit'));await controlled.close();check('The host creates and closes its shared bridge exactly once',()=>{assert.equal(created,1);assert.equal(closed,1);});
  const ms=performance.now()-at;timings.push({name:'Actual HTTP shared ownership, lock lifecycle and controlled disconnect races',ms,budget:10000});check('Completed concurrency and cleanup budget',()=>assert.ok(ms<10000));
  return {pass:true,checks,timings,scope:'Actual loopback HTTP and disk. Only delayed-begin scheduling uses an injected wrapper around the real bridge and unchanged host factory.'};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}finally{releaseBegin?.();await Promise.all(hosts.map(host=>host.close()));await rm(dir,{recursive:true,force:true});}
}
  return {fileHostConcurrencyChecks};
})();
export {fileHostConcurrencyChecks};

// File host idle
const {fileHostIdleChecks} = (() => {
  const pause=ms=>new Promise(resolve=>setTimeout(resolve,ms));
async function fileHostIdleChecks(){
 const dir=await mkdtemp(join(tmpdir(),'frame-host-idle-')),target=join(dir,'project.hash'),origin='https://mozg4d.github.io',checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};await writeFile(target,'original');
 let server=await startFileHost({paths:[target],origin,idleMs:120}),freezeClock=false,frozen=Date.now(),finishLoss=false,holdConnect=null,connectObserved=null;const requests=[],win={addEventListener(){},removeEventListener(){}};win.top=win;
 const transport=async(url,init)=>{const body=JSON.parse(init.body),route=new URL(url).pathname.split('/').pop();const response=await fetch(url,{...init,headers:{...init.headers,Origin:origin}});requests.push({route,op:body.op,status:response.status});if(route==='connect'&&holdConnect){connectObserved?.();await holdConnect;}if(finishLoss&&body.op==='finish'){finishLoss=false;throw Error('Injected lost response after actual rename');}return response;};
 const connect=runInNewContext('('+connectFrameFileHost.toString()+')',{window:win,fetch:transport,URL,Date:{now:()=>freezeClock?frozen:Date.now()}});
 const save=async text=>{const begin=await win.__frameFileHost({op:'beginWrite',path:target});await win.__frameFileHost({op:'write',id:begin.id,base64:Buffer.from(text).toString('base64')});return win.__frameFileHost({op:'finish',id:begin.id});};
 try{
  await connect({url:server.url,token:server.token});let offset=requests.length;await pause(370);const at=performance.now();await save('after idle');timings.push({name:'Save after actual expired host session',ms:performance.now()-at,budget:1000});let bytes=''+await readFile(target);check('Expired idle session renews automatically before Save',()=>{assert.equal(requests.slice(offset).filter(r=>r.route==='connect').length,1);assert.equal(requests.filter(r=>r.status===403).length,0);});check('Renewed Save writes exact bytes under original grant',()=>assert.equal(bytes,'after idle'));check('Idle renewal completed-operation budget',()=>assert.ok(timings[0].ms<1000));
  frozen=Date.now();freezeClock=true;offset=requests.length;await pause(370);await save('clock recovery');bytes=''+await readFile(target);const recovered=requests.slice(offset);check('Confirmed pre-mutation403 retries only a new transfer once',()=>{assert.equal(recovered.filter(r=>r.op==='beginWrite').length,2);assert.equal(recovered.filter(r=>r.status===403).length,1);assert.equal(recovered.filter(r=>r.route==='connect').length,1);assert.equal(bytes,'clock recovery');});freezeClock=false;
  await pause(370);offset=requests.length;await assert.rejects(win.__frameFileHost({op:'beginWrite',path:join(dir,'not-granted.hash')}),e=>e.code==='FILE_HOST_REJECTED');bytes=''+await readFile(target);check('Automatic renewal cannot expand exact path grants',()=>{assert.equal(bytes,'clock recovery');assert.equal(requests.slice(offset).filter(r=>r.op==='beginWrite').length,1);});
  const partial=await win.__frameFileHost({op:'beginWrite',path:target});await win.__frameFileHost({op:'write',id:partial.id,base64:'cGFydGlhbA=='});offset=requests.length;await pause(370);await assert.rejects(win.__frameFileHost({op:'finish',id:partial.id}),e=>e.code==='FILE_HOST_DENIED');bytes=''+await readFile(target);let files=await readdir(dir);check('Expired in-progress transfer is never restarted or finalized implicitly',()=>{assert.equal(requests.slice(offset).filter(r=>r.route==='connect').length,0);assert.equal(requests.slice(offset).filter(r=>r.op==='finish').length,1);assert.equal(bytes,'clock recovery');assert.ok(!files.some(f=>f.startsWith('.frame-')));});
  await win.__frameFileHostConnection.close().catch(()=>{});await connect({url:server.url,token:server.token});offset=requests.length;finishLoss=true;await assert.rejects(save('uncertain but committed'),e=>e.code==='FILE_HOST_CONNECTION_FAILED');bytes=''+await readFile(target);check('Lost final-rename response is not retried',()=>{assert.equal(bytes,'uncertain but committed');assert.equal(requests.slice(offset).filter(r=>r.op==='finish').length,1);assert.equal(requests.slice(offset).filter(r=>r.route==='connect').length,0);});
  const port=Number(new URL(server.url).port);await server.close();server=await startFileHost({paths:[target],origin,port,idleMs:120});offset=requests.length;await assert.rejects(save('must not write'),e=>e.code==='FILE_HOST_DENIED');bytes=''+await readFile(target);check('Host restart revokes old credential rather than silently gaining new access',()=>{assert.equal(bytes,'uncertain but committed');assert.equal(requests.slice(offset).filter(r=>r.route==='connect').length,1);assert.ok(requests.slice(offset).every(r=>r.status===403));});
  await win.__frameFileHostConnection.close().catch(()=>{});await connect({url:server.url,token:server.token});await save('explicitly reconnected');bytes=''+await readFile(target);check('Explicit new-host pairing restores permitted Save',()=>assert.equal(bytes,'explicitly reconnected'));
  const detached=win.__frameFileHost;await win.__frameFileHostConnection.close();offset=requests.length;await assert.rejects(detached({op:'beginWrite',path:target}),e=>e.code==='FILE_HOST_DISCONNECTED');check('Explicit disconnect cannot renew or mutate through a retained callback',()=>{assert.equal(requests.length,offset);assert.equal(typeof win.__frameFileHost,'undefined');});
  await connect({url:server.url,token:server.token});await pause(370);let release;holdConnect=new Promise(r=>release=r);const observed=new Promise(r=>connectObserved=r);offset=requests.length;const pending=win.__frameFileHost({op:'beginWrite',path:target}).then(()=>null,e=>e);await observed;const closing=win.__frameFileHostConnection.close();release();const failed=await pending;await closing;holdConnect=null;check('Disconnect during renewal revokes the new session before any file operation',()=>{assert.equal(failed?.code,'FILE_HOST_DISCONNECTED');assert.equal(requests.slice(offset).filter(r=>r.route==='file').length,0);assert.equal(requests.slice(offset).filter(r=>r.route==='disconnect'&&r.status===200).length,1);});
  return {pass:true,checks,timings,scope:'Actual loopback HTTP with accelerated120ms session expiry; native20-minute policy uses identical expiry code'};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}finally{await win.__frameFileHostConnection?.close().catch(()=>{});await server.close();await rm(dir,{recursive:true,force:true});}
}
  return {fileHostIdleChecks};
})();
export {fileHostIdleChecks};

// File permission
const {filePermissionChecks} = await (async (setImmediate) => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function filePermissionChecks(){
 const source=await readFile(new URL('../index.html',import.meta.url),'utf8'),start=performance.now(),checks=[],listeners=new Map(),status={hidden:true,textContent:''},activation={isActive:false};
 const check=(name,pass)=>{assert.ok(pass,name);checks.push(name);};
 const c=vm.createContext({document:{title:"Frame"},Blob,File,DOMException,console,Error,crypto,sceneFileName:'current.hash',sceneFileHandle:null,lastSavedFormat:'hash',FrameAuthorData:{epoch:'one'},FrameViewWindows:{onWindow:(type,fn)=>listeners.set(type,fn)},window:{navigator:{userActivation:activation}},$:()=>status,rememberSceneFile:async()=>{},fileOperationError:()=>{},frameNativeFileTask:async(run,{prepare}={})=>{await prepare?.();return run();}});
 await installProjectFileFixture(c,source);
 vm.runInContext(extractBetween(source,'function frameFileInfo(','let frameNativeFileTask=')+'\n'+extractBetween(source,'let frameFilePermissionRequest=','const recentFilesDB='),c);
 const evalc=s=>vm.runInContext(s,c),request=a=>{c.args=a;return evalc('frameRequestFileAccess(args)');},info=()=>evalc('frameFileInfo()'),resume=()=>evalc('frameFilePermissionStart()'),cancel=()=>evalc('frameCancelFileRequest()');
 for(const name of ['scenes/current.hash','C:\\projects\\current.hash']){c.filename=name;evalc('frameSetSceneFileName(filename)');check('Document title uses only the filename from '+name,c.document.title==='Frame - current.hash'&&info().name==='current.hash');}
 const bytes=new Uint8Array(17*1024*1024+1);let pickers=0,writes=0,aborts=0,loads=0,committed=0,permission='granted';
 const handle=name=>({name,async getFile(){return new File([bytes],name);},async requestPermission(){return permission;},async createWritable(){writes++;return {async write(data){assert.ok(data.byteLength||data.size);},async close(){committed++;},async abort(){aborts++;}};}}),first=handle('native.hash'),second=handle('copy.hash');
 const picker=value=>async()=>{pickers++;if(!activation.isActive)throw new DOMException('Must be handling a user gesture','SecurityError');return value;};
 c.window.showSaveFilePicker=picker(first);c.window.showOpenFilePicker=picker([second]);c.window.frameEngine={async saveHash(w){await w.write(bytes);await w.close();},async loadFile(){loads++;}};
 assert.throws(()=>request({action:'saveAs',name:'C:\\secret.hash'}),e=>e.code==='INVALID_ARGUMENT');check('Invalid filename does not create a request or invoke a picker',info().request===null&&pickers===0);
 let r=request({action:'saveAs',name:'copy.hash'});check('Without activation request returns existing toolbar target without new UI',r.state==='pending'&&r.activationRequired&&r.button==='btnSave'&&pickers===0&&writes===0);assert.throws(()=>request({action:'open'}),e=>e.code==='BUSY');check('Unrelated toolbar action is not intercepted',!evalc("frameContinueFileRequest('btnOpen')"));
 check('Matching toolbar delegates to the browser',evalc("frameContinueFileRequest('btnSave')"));await setImmediate();check('Browser SecurityError retains pending activation requirement',pickers===1&&info().request.state==='pending'&&info().request.activationRequired);cancel();check('API cancellation preserves the scene and binding',info().request.state==='cancelled'&&!info().bound&&loads===0);
 activation.isActive=true;r=request({action:'saveAs'});await setImmediate();check('Active direct API immediately uses native Save As and streams over 16 MiB',r.state==='selecting'&&info().bound&&info().name==='native.hash'&&info().request.state==='completed'&&committed===1&&loads===0);
 await evalc('frameSaveBoundFile()');check('Repeated Save uses native binding without picker',committed===2&&pickers===2);
 c.window.showSaveFilePicker=async()=>{throw new DOMException('Cancelled','AbortError');};request({action:'saveAs'});await setImmediate();check('Cancelled native picker keeps binding and bytes',info().name==='native.hash'&&info().request.state==='cancelled'&&committed===2);
 c.window.showSaveFilePicker=picker(second);c.window.frameEngine.saveHash=async w=>{await w.write(bytes);throw Error('Disk write failed');};request({action:'saveAs'});await setImmediate();check('Save failure aborts writable and preserves binding',aborts===1&&info().name==='native.hash'&&info().request.state==='failed'&&committed===2);
 c.window.frameEngine.saveHash=async w=>{await w.write(bytes);await w.close();};permission='denied';request({action:'save'});await setImmediate();check('Denied permission performs no write',info().request.error.code==='FILE_PERMISSION_DENIED'&&committed===2);permission='granted';request({action:'save'});await setImmediate();check('Renewed native permission saves current handle',committed===3&&info().request.state==='completed');
 activation.isActive=false;request({action:'open'});listeners.get('frame-engine-scene')();check('Document replacement automatically cancels pending request',info().request.state==='cancelled'&&!evalc("frameContinueFileRequest('btnOpen')"));
 request({action:'open'});c.FrameAuthorData.epoch='two';activation.isActive=true;await resume();check('Stale request rejects before picker or import',info().request.error.code==='FILE_REQUEST_STALE'&&loads===0);
 request({action:'open'});await setImmediate();check('Native Open retains selected handle after importer success',loads===1&&info().name==='copy.hash'&&info().request.state==='completed');
 c.window.frameEngine.loadFile=async()=>{throw Error('Invalid HASH');};request({action:'open'});await setImmediate();check('Failed replacement importer clears stale Save binding',!info().bound&&info().request.state==='failed');
 c.window.showOpenFilePicker=undefined;assert.throws(()=>request({action:'open'}),e=>e.code==='UNSUPPORTED');check('Unsupported browser fails without a pending request',info().request.state==='failed');
 let release;c.window.showSaveFilePicker=()=>new Promise(r=>release=r);request({action:'saveAs'});assert.throws(cancel,e=>e.code==='BUSY');release(second);await setImmediate();check('Open browser picker is cancelled in native UI rather than silently bypassed',info().request.state==='completed');
 const helper=extractBetween(source,'let frameFilePermissionRequest=','const recentFilesDB=');check('No app dialog or event trust filter is present',!helper.includes('createElement')&&!helper.includes('isTrusted')&&!source.includes('frameFilePermissionDialog'));
 check('Only explicit pending requests redirect existing Open/Save handlers',hasCode(source,"if(frameContinueFileRequest('btnOpen'))return;")&&hasCode(source,"if(!frameContinueFileRequest('btnSave'))saveSceneFile()"));
 const elapsedMs=performance.now()-start;check('Completed permission and 17 MiB cases remain under 1000 ms',elapsedMs<1000);return {pass:true,checks,elapsedMs,budgetMs:1000};
}
  return {filePermissionChecks};
})(_imp1_setImmediate);
export {filePermissionChecks};

// File bridge
export async function fileBridgeCPUChecks(){
const source=await readFile(new URL('../index.html',import.meta.url),'utf8'),dir=await mkdtemp(join(tmpdir(),'frame-files-')),path=join(dir,'project.hash'),other=join(dir,'copy.hash'),outside=join(dir,'denied.hash'),bridge=await createFileBridge([path,other]);
const started=performance.now();let checks=0;const unavailable=[];
function check(value,message){assert.ok(value,message);checks++;}
try{
 await writeFile(path,'original');
 await assert.rejects(bridge.call({op:'beginWrite',path:outside}),/not authorized/);checks++;
 let transfer=await bridge.call({op:'beginWrite',path});await bridge.call({op:'write',id:transfer.id,base64:Buffer.from('aborted').toString('base64')});await bridge.call({op:'abort',id:transfer.id});check((await readFile(path,'utf8'))==='original','abort preserves previous file');
 const bytes=new Uint8Array(17*1024*1024+123);for(let i=0;i<bytes.length;i++)bytes[i]=(i*31)%251;
 const context=vm.createContext({document:{title:"Frame"},Blob,File,Uint8Array,atob,btoa,Error,window:{__frameFileHost:a=>bridge.call(a)},sceneFileName:'scene.hash',sceneFileHandle:null,lastSavedFormat:'hash',rememberSceneFile:async()=>{}});
 await installProjectFileFixture(context,source);
 vm.runInContext(extractBetween(source,'function frameHostFileHandle(','let frameNativeFileTask='),context);
 context.path=path;context.other=other;context.bytes=bytes;
 // Execute the actual shipped browser handle against the actual disk host.
 await vm.runInContext("(async()=>{const handle=frameHostFileHandle(path),w=await handle.createWritable();await w.write(bytes.subarray(0,23));await w.write(new Blob([bytes.subarray(23)]));await w.close();globalThis.receipt=handle.lastReceipt;globalThis.opened=new Uint8Array(await (await handle.getFile()).arrayBuffer());})()",context);
 check(Buffer.compare(await readFile(path),Buffer.from(bytes))===0,'large streaming write matches');check(Buffer.compare(Buffer.from(context.opened),Buffer.from(bytes))===0,'large chunked read matches');check(context.receipt.bytes===bytes.length,'receipt size');check(context.receipt.sha256===createHash('sha256').update(bytes).digest('hex'),'receipt digest');
 context.window.frameEngine={saveHash:async w=>{await w.write(bytes);await w.close();}};
 await vm.runInContext('frameSaveBoundFile(other)',context);check(context.sceneFileHandle.frameHostPath===other,'Save As binds successful target');await vm.runInContext('frameSaveBoundFile()',context);check((await readFile(other)).length===bytes.length,'repeat Save uses binding');
 context.window.frameEngine.saveHash=async w=>{await w.write(new Uint8Array([1,2]));throw Error('serializer failed');};await assert.rejects(vm.runInContext('frameSaveBoundFile(path)',context),/serializer failed/);checks++;check(context.sceneFileHandle.frameHostPath===other,'failed Save As retains binding');check((await readFile(path)).length===bytes.length,'failed serialization keeps old file');
 transfer=await bridge.call({op:'beginWrite',path});await assert.rejects(bridge.call({op:'beginWrite',path}),/Another write/);checks++;await writeFile(path,'external edit');await assert.rejects(bridge.call({op:'finish',id:transfer.id}),/Target changed/);checks++;await bridge.call({op:'abort',id:transfer.id});check(await readFile(path,'utf8')==='external edit','external edits survive a pending save');
 await rm(path);try{await symlink(other,path);await assert.rejects(bridge.call({op:'beginRead',path}),/symbolic link/);checks++;}catch(error){if(process.platform==='win32'&&['EPERM','EACCES'].includes(error.code))unavailable.push('Symbolic link denial: Windows account lacks symlink privilege');else throw error;}
 await bridge.close();await assert.rejects(bridge.call({op:'beginRead',path}),/closed/);checks++;
 check((await readdir(dir)).every(p=>!p.startsWith('.frame-')),'temporary files cleaned');
 const {catalog,flags}=extractCommandCatalog(source), core=await loadActualBrowserFrameWasmCore();
 const input={'scene.merge':{url:'https://example.invalid/model.hash'},'api.batch':{commands:[{name:'scene.save'}]}};
 const admission=name=>core.commandAdmission(catalog[name][0],catalog[name][2],input[name]||{},false);
 for(const name of ['scene.new','scene.open','scene.merge','scene.share','scene.export','scene.save','scene.saveAs'])
   check(admission(name)&flags.WaitDocument,name+' enters native document settlement');
 for(const name of ['scene.share','scene.export','scene.save','scene.saveAs','api.batch'])
   check(admission(name)&flags.Save,name+' joins the editor flush barrier');
 check(hasCode(source,'if (policy & Admission.WaitDocument) await settleDocument(!!(policy & Admission.Reset));'),'document barrier is awaited');
 check(hasCode(source,"documentation: policy & Admission.Replace ? 'replace' : policy & Admission.Save ? 'save' : null"),'editor flush follows the admission policy');
 const ms=performance.now()-started;check(ms<20000,'completed large roundtrip and failure suite under 20s');return {pass:true,checks,unavailable,bytes:bytes.length,elapsedMs:ms};
}finally{await bridge.close();await rm(dir,{recursive:true,force:true});}

}

// File bridge boundary
export async function fileBridgeBoundaryChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Execute the real attachment lifecycle against a controllable Playwright-shaped page.
const page=new EventEmitter(),bindings=new Map(),context=vm.createContext({window:{}});let url='https://example.test/frame/';const main={url:()=>url};
page.url=()=>url;page.mainFrame=()=>main;page.evaluate=(fn,arg)=>{context.arg=arg;return Promise.resolve(vm.runInContext(`(${fn})(arg)`,context));};page.exposeBinding=async(name,fn)=>{assert.ok(!bindings.has(name));bindings.set(name,fn);context.window[name]=a=>fn({page,frame:main},a);};
let bridge=await attachFileBridge(page,[]),first=bindings.values().next().value;
await assert.rejects(first({page,frame:{url:()=>url}},{op:'beginRead',path:'/ungranted'}),/selected Frame document/);
await assert.rejects(first({page:{},frame:main},{op:'beginRead',path:'/ungranted'}),/selected Frame document/);
await bridge.close();await assert.rejects(first({page,frame:main},{}),/selected Frame document/);
bridge=await attachFileBridge(page,[]);assert.equal(bindings.size,2);assert.equal(typeof context.window.__frameFileHost,'function');
url='https://example.test/unrelated/';const second=[...bindings.values()][1];await assert.rejects(second({page,frame:main},{}),/selected Frame document/);
page.emit('framenavigated',main);await bridge.close();await assert.rejects(second({page,frame:main},{}),/selected Frame document/);
url='https://example.test/frame/';await assert.rejects(second({page,frame:main},{}),/selected Frame document/);
console.log(JSON.stringify({pass:true,checks:8,scope:'host attachment lifecycle, wrong page/frame, same-origin navigation, reconnect and revocation'}));
    return finalizeCapturedScript("fileBridgeBoundary", _logs);
  })();
}

// Recent files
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

export const fileIoCpuStages = [
  {id: "fileHostCPU", run: fileHostChecks},
  {id: "fileHostConcurrency", run: fileHostConcurrencyChecks},
  {id: "fileHostIdle", run: fileHostIdleChecks},
  {id: "filePermissionCPU", run: filePermissionChecks},
  {id: "projectSyncCPU", run: projectSyncChecks},
  {id: "fileBridgeCPU", run: fileBridgeCPUChecks},
  {id: "fileBridgeBoundary", run: fileBridgeBoundaryChecks},
  {id: "recentFilesCPU", run: recentFileChecks},
];

export const fileIoCpuChecks = (options = {}) => runCPUSuite("file-io-cpu", fileIoCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("file-io-cpu", fileIoCpuStages, {cli: true, reportFile: "file-io-cpu.json"}));
}
