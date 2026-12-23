// Exercise the real Frame Hub and both WebSocket adapters. Keep a private
// application profile. Never edit the focused target or a pre-existing tab.
import assert from 'node:assert/strict';
import {spawn,spawnSync} from 'node:child_process';
import {randomUUID,createHash} from 'node:crypto';
import {mkdtemp,rm,writeFile,readFile,mkdir} from 'node:fs/promises';
import {createInterface} from 'node:readline';
import {join,resolve,dirname} from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';
import {once} from 'node:events';
import {launch,ready} from '../tools/browser.mjs';
import {repoRoot,option,decodeNativeEnvelope} from './native-test-harness.mjs';
import {documentHierarchy} from './document-hierarchy.mjs';

const release=join(repoRoot,'native/build/ReleaseStandalone');
const profile=await mkdtemp(join(release,'test-hub-'));
const env={...process.env,LOCALAPPDATA:profile,APPDATA:profile,HOME:profile,USERPROFILE:profile};
const run=(path,stdio)=>spawn(path,[],{env,cwd:release,windowsHide:true,stdio});
const hub=run(join(release,'frame-hub.exe'),['pipe','pipe','pipe']);
const lines=createInterface({input:hub.stdout})[Symbol.asyncIterator]();
let session,desktop,serial=0,role;
hub.stderr.on('data',data=>{role??=/Ready \((leader|proxy)\)/.exec(String(data))?.[1];});
async function rpc(name,args={}){
  const id=++serial;
  hub.stdin.write(JSON.stringify({jsonrpc:'2.0',id,method:'tools/call',params:{name,arguments:args}})+'\n');
  let timer;
  const timeout=new Promise((_,reject)=>{timer=setTimeout(()=>reject(Error('Hub timed out on '+name)),30000);});
  try{
    const {value}=await Promise.race([lines.next(),timeout]);
    const reply=JSON.parse(value);
    assert.equal(reply.id,id);
    assert.ok(!reply.error,JSON.stringify(reply.error));
    const text=reply.result.content[0].text;
    if(reply.result.isError)throw Error(name+' failed: '+text.slice(0,300));
    return JSON.parse(text);
  }finally{clearTimeout(timer);}
}
const targets=async()=>(await rpc('frame_targets')).targets;
async function attached(match){
  for(let i=0;i<180;i++){
    const found=(await targets()).filter(match);
    if(found.length){
      assert.equal(found.length,1);
      return found[0].id;
    }
    await delay(250);
  }
  throw Error('Isolated Frame target did not attach');
}
try{
  const inventory=await rpc('frame_targets');
  console.log('Hub',role,inventory.hubPort);
  assert.equal(inventory.hubPort,38450,'Browser and stdio proxy must share the default Frame port');
  const probe=spawnSync(join(release,'frame-hub.exe'),[],{cwd:profile,env,windowsHide:true,encoding:'utf8',timeout:15000,
    input:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'frame_targets',arguments:{}}})+'\n'});
  assert.equal(probe.status,0,probe.stderr);
  assert.match(probe.stderr,/Ready \(proxy\)/);
  assert.equal(JSON.parse(JSON.parse(probe.stdout).result.content[0].text).hubPort,inventory.hubPort);
  const initial=new Set(inventory.targets.map(t=>t.id));
  session=await launch({headless:true});
  const {page}=session;
  await ready(page);
  const marker=randomUUID().slice(0,16)+'.hash';
  const core=await page.evaluate(async name=>{
    if(devicePixelRatio!==1 || frameEngine.renderer.device.adapterInfo.isFallbackAdapter)throw Error('Hardware DPR 1 required');
    frameSetSceneFileName(name);
    return (await frameAI.call('diagnostics.frame')).coreSourceId;
  },marker);
  const webId=await attached(t=>t.kind==='pwa'&&!initial.has(t.id)&&t.name===marker);
  console.log('PWA attached');
  desktop=run(resolve(repoRoot,option('binary','Frame.exe')),['ignore','ignore','ignore']);
  const nativeId=await attached(t=>t.kind==='native'&&!initial.has(t.id)&&t.pid===desktop.pid);
  assert.notEqual(nativeId,webId);
  const digest=async path=>createHash('sha256').update(await readFile(path)).digest('hex');
  const embeddedHub=await digest(join(profile,'Frame','frame-hub.exe'));
  assert.equal(embeddedHub,await digest(join(release,'frame-hub.exe')),'Wrong Hub payload in the shipped EXE');
  const report={role,second:'proxy',embeddedHub,coreSourceId:core};
  for(const [kind,target] of [['pwa',webId],['native',nativeId]]){
    const call=async(tool,args={})=>{
      assert.equal(desktop.exitCode,null);
      assert.ok(!page.isClosed());
      const current=await targets();
      const exact=current.filter(t=>t.id===target||t.name.toLowerCase()===target||t.file.toLowerCase()===target);
      assert.equal(exact.length,1);
      assert.equal(exact[0].id,target);
      assert.equal(exact[0].kind,kind);
      if(kind==='native')assert.equal(exact[0].pid,desktop.pid);
      const r=await rpc('frame_call',{target,tool,args});
      return kind==='native'?decodeNativeEnvelope(tool,r):r;
    };
    assert.equal((await call('diagnostics.frame')).coreSourceId,core);
    report[kind]=await documentHierarchy('Hub '+kind,call);
  }
  await mkdir(join(repoRoot,'tests/results/unified-core'),{recursive:true});
  await writeFile(join(repoRoot,'tests/results/unified-core/document-hub.json'),JSON.stringify(report,null,2)+'\n');
  console.log('PASS routed frame_call',report);
}finally{
  if(desktop && desktop.exitCode===null){
    const exit=once(desktop,'exit');
    desktop.kill();
    await exit;
  }
  await session?.close();
  if(hub.exitCode===null){
    const exit=once(hub,'exit');
    hub.stdin.end();
    const timer=setTimeout(()=>hub.kill(),3000);
    try{await exit;}finally{clearTimeout(timer);}
  }
  assert.equal(dirname(profile),release);
  await rm(profile,{recursive:true,force:true,maxRetries:10,retryDelay:300});
}
