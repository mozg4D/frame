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
import {ready} from '../tools/browser.mjs';
import {H} from './hash-codec-fixture.mjs';
import {repoRoot,option,decodeNativeEnvelope} from './native-test-harness.mjs';
import {documentHierarchy,parentAssignment,absolutePosition,objectSelection,groupInspection,groupReplies,groupLifetime,nestedCreation,targetCreation,targetLinks,targetReplies,targetDependencies,targetDeletion,cameraHorizon,targetOrigin,pointProjection,hierarchyReplay,transientPosition,
  hierarchyPrecision,historyReplies,positionRedo,emptySelectionScope,parentTransaction} from './document-hierarchy.mjs';
import {instrumentShell,documentBrowser} from './ungroup-trace-web.mjs';
import {documentInput,browserInput,numericPositionRedo,multiRowDrop,branchDrop,liveDropNeighbor} from './document-input.mjs';

const trace=process.argv.includes('--trace-input');
const isolated=process.argv.includes('--isolated');
const release=join(repoRoot,trace?'native/build/trace/desktop':'native/build/ReleaseStandalone');
const profile=await mkdtemp(join(release,'test-hub-'));
const env={...process.env,LOCALAPPDATA:profile,APPDATA:profile,HOME:profile,USERPROFILE:profile};
const tracePath=join(profile,'gestures.txt');
if(trace)env.FRAME_TRACE_INPUT=tracePath;
const run=(path,stdio)=>spawn(path,isolated?['--port=0']:[],{env,cwd:release,windowsHide:true,stdio});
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
    if(reply.result.isError){
      // Preserve the receipt on an expected rejection. Tests also check
      // the unchanged scene and pending Redo after a one-command batch.
      if(name==='frame_call'&&args.tool==='api.batch'){
        const receipt=JSON.parse(text);
        if(args.args?.atomic){
          if(receipt.ok===false&&receipt.atomic===true&&receipt.rolledBack===true)return receipt;
        }else if(args.args?.commands?.length===1&&receipt.ok===false&&receipt.completed===0&&
          receipt.results?.length===1&&receipt.results[0].ok===false&&
          receipt.results[0].name===args.args.commands[0].name)return receipt;
      }
      throw Error(name+' failed: '+text.slice(0,300));
    }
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
  const port=isolated?inventory.hubPort:undefined;
  const exe=join(release,'frame-hub.exe');
  if(isolated){
    assert.equal(role,'leader');
    assert.ok(Number.isInteger(port)&&port>=1024&&port<=65535);
    const discovery=JSON.parse(await readFile(join(profile,'Frame','hub.json'),'utf8'));
    assert.equal(discovery.pid,hub.pid);
    assert.equal(discovery.port,port);
    assert.equal(inventory.targets.length,0);
    for(const bad of [['--port='],['--port=1'],['--port=65536'],['--port=38450x'],['--port=0','--port=0']]){
      const run=spawnSync(exe,bad,{cwd:profile,env,windowsHide:true,encoding:'utf8',timeout:5000,input:''});
      assert.equal(run.status,2,'Rejected '+bad.join(' '));
    }
  }else assert.equal(inventory.hubPort,38450,'Browser and stdio proxy must share the default Frame port');
  const probe=spawnSync(exe,isolated?['--port='+port]:[],{cwd:profile,env,windowsHide:true,encoding:'utf8',timeout:15000,
    input:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'frame_targets',arguments:{}}})+'\n'});
  assert.equal(probe.status,0,probe.stderr);
  assert.match(probe.stderr,/Ready \(proxy\)/);
  assert.equal(JSON.parse(JSON.parse(probe.stdout).result.content[0].text).hubPort,inventory.hubPort);
  const initial=new Set(inventory.targets.map(t=>t.id));
  if(trace){
    const wasm=await readFile(join(release,'../wasm/frame_core_io_wasm.wasm'));
    const shell=instrumentShell(await readFile(join(repoRoot,'index.html')),wasm);
    session=await documentBrowser({port,shell,wasm});
  }else session=await documentBrowser({port});
  const {page}=session;
  await ready(page);
  const marker=randomUUID().slice(0,16)+'.hash';
  const core=await page.evaluate(async name=>{
    if(devicePixelRatio!==1 || frameEngine.renderer.device.adapterInfo.isFallbackAdapter)throw Error('Hardware DPR 1 required');
    frameSetSceneFileName(name);
    return (await frameAI.call('diagnostics.frame')).coreSourceId;
  },marker);
  // The private browser intercepts its shell and WASM in Playwright.
  // Observe that page directly. The release test requires both Hub clients.
  const webId=trace?null:await attached(t=>t.kind==='pwa'&&!initial.has(t.id)&&t.name===marker);
  console.log(trace?'Instrumented PWA ready':'PWA attached');
  const binary=trace?join(release,'frame_native.exe'):resolve(repoRoot,option('binary','Frame.exe'));
  desktop=spawn('python',['-u',join(repoRoot,'tests/document-window.py'),binary],
    {env,cwd:release,windowsHide:true,stdio:['pipe','pipe','inherit']});
  const replies=createInterface({input:desktop.stdout})[Symbol.asyncIterator]();
  async function reply(){
    let timer;
    try{
      const {value,done}=await Promise.race([replies.next(),new Promise((_,reject)=>{
        timer=setTimeout(()=>reject(Error('Win32 input timeout')),30000);
      })]);
      assert.ok(!done,'Isolated editor closed');
      return JSON.parse(value);
    }finally{clearTimeout(timer);}
  }
  const window=await reply();
  console.log('Isolated Win32 client',window);
  const nativeId=await attached(t=>t.kind==='native'&&!initial.has(t.id)&&t.pid===window.pid);
  const act=async(...args)=>{
    desktop.stdin.write(JSON.stringify(args)+'\n');
    assert.equal(await reply(),true);
  };
  // The test driver verifies the client size and DPI before accepting input.
  const row=({name})=>[1205,{B:41,Gap:58,A:75,Group:41}[name]];
  const dropPoint=(target,zone)=>{const [x,y]=row(target);return [x,y+6*zone];};
  const winInput={
    click:(object,modifier)=>act(modifier==='shift'?'shift':modifier?'ctrl':'click',...row(object)),
    async number(cancel=false,value=42.25){await act('click',1258,814);await act(cancel?'cancel-number':'number',String(value));},
    drag:(from,to,zone=0)=>act('drag',...row(from),...dropPoint(to,zone)),
    release:(to={name:'B'},zone=0)=>act('release',...dropPoint(to,zone)),
    key:name=>act(name),
    async menu(object,name){
      await act('right',...row(object));
      await act('click',1240,{Group:53,Ungroup:73}[name]);
    }
  };
  assert.notEqual(nativeId,webId);
  const digest=async path=>createHash('sha256').update(await readFile(path)).digest('hex');
  const embeddedHub=await digest(join(profile,'Frame','frame-hub.exe'));
  assert.equal(embeddedHub,await digest(join(release,'frame-hub.exe')),'Wrong Hub payload in the shipped EXE');
  const report={role,second:'proxy',isolated,embeddedHub,coreSourceId:core,input:{},parent:{},position:{},selection:{},inspection:{},replay:{},precision:{}};
  for(const [kind,target] of [['pwa',webId],['native',nativeId]]){
    const call=async(tool,args={})=>{
      assert.equal(desktop.exitCode,null);
      assert.ok(!page.isClosed());
      if(trace && kind==='pwa')return session.call(tool,args);
      const current=await targets();
      const exact=current.filter(t=>t.id===target||t.name.toLowerCase()===target||t.file.toLowerCase()===target);
      assert.equal(exact.length,1);
      assert.equal(exact[0].id,target);
      assert.equal(exact[0].kind,kind);
      if(kind==='native')assert.equal(exact[0].pid,window.pid);
      const r=await rpc('frame_call',{target,tool,args});
      // The batch receipt is already the top-level response on both targets.
      return kind==='native'&&tool!=='api.batch'?decodeNativeEnvelope(tool,r):r;
    };
    assert.equal((await call('diagnostics.frame')).coreSourceId,core);
    report[kind]=await documentHierarchy((trace?'Trace ':'Hub ')+kind,call);
    // Count actual C++ entries and successful CommandService steps. The
    // first counter detects moves outside an Update ticket.
    const counters=async()=>{
      if(kind==='pwa')return page.evaluate(()=>Array.from({length:63},(_,i)=>window.testGestureCount(i)));
      const data=await readFile(tracePath,'utf8');
      return Array.from({length:63},(_,i)=>data.split(String.fromCharCode(48+i)).length-1);
    };
    function parentWrites(label,delta,forward,inverse){
      const observed={forward:delta[25],inverse:delta[26],unowned:delta[27]};
      console.log(kind,label,'portable parent writes',observed);
      assert.deepEqual(observed,{forward,inverse,unowned:0});
      (report.parentWrites??={})[kind]??={};
      report.parentWrites[kind][label]=observed;
    }
    function groupRows(label,delta,insert,remove){
      const observed={insert:delta[34],remove:delta[35],unowned:delta[36]};
      console.log(kind,label,'group rows',observed);
      assert.deepEqual(observed,{insert,remove,unowned:0});
      (report.groupRows??={})[kind]??={};
      report.groupRows[kind][label]=observed;
    }
    function selectionWrites(label,delta,expected,drops=0){
      const observed={resolved:delta[28],published:delta[29],unowned:delta[30],drops:delta[31]};
      console.log(kind,label,'selection replay',observed);
      assert.equal(observed.unowned,0);
      assert.equal(observed.published,expected);
      assert.equal(observed.drops,drops);
      // Desktop validates the stable primary in ReplayProjection as well
      // as when resolving handles. The browser consumes prepared records.
      assert.ok(observed.resolved>=expected);
      (report.selectionWrites??={})[kind]??={};
      report.selectionWrites[kind][label]=observed;
    }
    function replayOrder(label,delta,expected){
      const counts=delta.slice(48,52);
      console.log(kind,label,'portable replay order, Undo, Redo, rollback, unowned',counts);
      assert.deepEqual(counts,expected);
      (report.replayOrder??={})[kind]??={};
      report.replayOrder[kind][label]=counts;
    }
    const transientStart=trace?await counters():null;
    (report.transientPosition??={})[kind]=await transientPosition((trace?'Trace ':'Hub ')+kind,call);
    const lifetimeStart=trace?await counters():null;
    if(trace){
      const delta=lifetimeStart.map((v,i)=>v-transientStart[i]);
      const writes={changes:delta[6],forward:delta[7],inverse:delta[8],direct:delta[9],
        batch:delta[44],batchWrites:delta[45],historyWrites:delta[46],unowned:delta[47]};
      console.log(kind,'transient position',writes);
      assert.deepEqual(writes,{changes:1,forward:3,inverse:2,direct:0,batch:1,batchWrites:1,historyWrites:4,unowned:0});
      (report.transientWrites??={})[kind]=writes;
      replayOrder('transient',delta,[2,2,0,0]);
    }
    (report.lifetime??={})[kind]=await groupLifetime((trace?'Trace ':'Hub ')+kind,call);
    const nestedStart=trace?await counters():null;
    if(trace)groupRows('lifetime',nestedStart.map((n,i)=>n-lifetimeStart[i]),18,14);
    (report.nestedCreation??={})[kind]=await nestedCreation((trace?'Trace ':'Hub ')+kind,call);
    const targetStart=trace?await counters():null;
    if(trace){
      const delta=targetStart.map((n,i)=>n-nestedStart[i]);
      groupRows('nested',delta,13,9);
      // Three created rows exchange membership on two Undo/Redo pairs
      // and one private rollback. The position has its own history item.
      selectionWrites('nested',delta,15);
      // One browser plan spans four journal records. The desktop also
      // plans each of the four private entries inside the rollback.
      replayOrder('nested',delta,[2,2,kind==='native'?5:1,0]);
    }
    (report.targetCreation??={})[kind]=await targetCreation((trace?'Trace ':'Hub ')+kind,call);
    assert.equal(report.targetCreation[kind],20);
    const atomicStart=trace?await counters():null;
    if(trace){
      const delta=atomicStart.map((n,i)=>n-targetStart[i]);
      // Thirteen groups and seven Targets, including one private rollback.
      groupRows('creation',delta,20,0);
      const payload=delta.slice(40,44);
      assert.deepEqual(payload,[20,0,0,0]);
      (report.creationPayload??={})[kind]=payload;
    }
    (report.parentTransaction??={})[kind]=await parentTransaction((trace?'Trace ':'Hub ')+kind,call,call);
    const start=trace?await counters():null;
    if(trace){
      const delta=start.map((n,i)=>n-atomicStart[i]);
      parentWrites('atomic',delta,16,12);
      groupRows('atomic',delta,6,4);
      selectionWrites('atomic',delta,20);
    }
    report.parent[kind]=await parentAssignment((trace?'Trace ':'Hub ')+kind,call);
    const before=trace?await counters():null;
    if(trace){
      const observed={assignments:before[4]-start[4],selections:before[5]-start[5]};
      console.log(kind,'parent trace',observed);
      assert.deepEqual(observed,{assignments:3,selections:2});
      (report.parentTrace??={})[kind]=observed;
      parentWrites('assignment',before.map((n,i)=>n-start[i]),6,3);
    }
    report.position[kind]=await absolutePosition((trace?'Trace ':'Hub ')+kind,call);
    const end=trace?await counters():null;
    if(trace){
      const delta=end.map((n,i)=>n-before[i]);
      const observed={steps:delta[3],changes:delta[6],forward:delta[7],inverse:delta[8],owned:delta[9]};
      console.log(kind,'position trace',observed);
      assert.deepEqual(observed,{steps:8,changes:6,forward:12,inverse:6,owned:6});
      (report.positionTrace??={})[kind]=observed;
    }
    report.selection[kind]=await objectSelection((trace?'Trace ':'Hub ')+kind,call);
    const inspectStart=trace?await counters():null;
    if(trace){
      const delta=inspectStart.map((n,i)=>n-end[i]);
      const observed={selections:delta[5],steps:delta[11],unowned:delta[12]};
      console.log(kind,'selection trace',observed);
      assert.deepEqual(observed,{selections:8,steps:8,unowned:0});
      (report.selectionTrace??={})[kind]=observed;
    }
    report.inspection[kind]=await groupInspection((trace?'Trace ':'Hub ')+kind,call);
    const replyStart=trace?await counters():null;
    if(trace){
      const delta=replyStart.map((n,i)=>n-inspectStart[i]);
      const observed={projections:delta[13],steps:delta[14],unowned:delta[15]};
      console.log(kind,'inspection trace',observed);
      assert.deepEqual(observed,{projections:10,steps:10,unowned:0});
      (report.inspectionTrace??={})[kind]=observed;
    }
    (report.groupReplies??={})[kind]=await groupReplies((trace?'Trace ':'Hub ')+kind,call);
    const replayStart=trace?await counters():null;
    if(trace){
      const delta=replayStart.map((n,i)=>n-replyStart[i]);
      const observed={edits:delta[32],batch:delta[33],inspections:delta[13],steps:delta[14],unowned:delta[15]};
      console.log(kind,'group reply trace',observed);
      assert.deepEqual(observed,{edits:14,batch:1,inspections:16,steps:16,unowned:0});
      (report.groupReplyTrace??={})[kind]=observed;
      groupRows('replies',delta,7,2);
    }
    report.replay[kind]=await hierarchyReplay((trace?'Trace ':'Hub ')+kind,call);
    const precisionStart=trace?await counters():null;
    if(trace){
      const api=precisionStart.slice(16,20).map((n,i)=>n-replayStart[i+16]);
      console.log(kind,'API history steps, Undo, Redo, unowned',api);
      assert.deepEqual(api,[30,15,15,0]);
      (report.historySteps??={})[kind]={api};
      replayOrder('api',precisionStart.map((n,i)=>n-replayStart[i]),[15,15,0,0]);
      parentWrites('replay',precisionStart.map((n,i)=>n-replayStart[i]),17,12);
      groupRows('replay',precisionStart.map((n,i)=>n-replayStart[i]),26,10);
      selectionWrites('replay',precisionStart.map((n,i)=>n-replayStart[i]),24);
      const order=precisionStart.slice(37,40).map((n,i)=>n-replayStart[i+37]);
      console.log(kind,'group order capture, replay, unowned',order);
      assert.deepEqual(order,[1,18,0]);
      (report.groupOrder??={})[kind]=order;
      const payload=precisionStart.slice(40,44).map((n,i)=>n-replayStart[i+40]);
      console.log(kind,'group properties create, capture, restore, unowned',payload);
      assert.deepEqual(payload,[17,10,9,0]);
      (report.groupPayload??={})[kind]=payload;
    }
    report.precision[kind]=await hierarchyPrecision((trace?'Trace ':'Hub ')+kind,call);
    const inputStart=trace?await counters():null;
    if(trace){
      const api=inputStart.slice(20,25).map((n,i)=>n-precisionStart[i+20]);
      console.log(kind,'API group and ungroup frames, unowned, successful steps',api);
      assert.deepEqual(api,[3,3,0,3,3]);
      (report.placementTrace??={})[kind]={api};
    }
    report.input[kind]=await documentInput(kind,call,kind==='native'?winInput:browserInput(page));
    if(trace){
      const delta=(await counters()).map((n,i)=>n-inputStart[i]);
      const selections={selections:delta[5],toggles:delta[10],steps:delta[11],unowned:delta[12]};
      console.log(kind,'Browser selection trace',selections);
      assert.deepEqual(selections,{selections:20,toggles:7,steps:20,unowned:0});
      parentWrites('input',delta,14,10);
      selectionWrites('input',delta,10,1);
      const input=delta.slice(20,25);
      console.log(kind,'UI group and ungroup frames, unowned, successful steps',input);
      assert.deepEqual(input,[2,1,0,2,1]);
      report.placementTrace[kind].input=input;
      const keyboard=delta.slice(16,20);
      console.log(kind,'keyboard history steps, Undo, Redo, unowned',keyboard);
      assert.deepEqual(keyboard,[12,7,5,0]);
      report.historySteps[kind].keyboard=keyboard;
      replayOrder('keyboard',delta,[7,5,0,0]);
      (report.browserSelectionTrace??={})[kind]=selections;
      const observed={unowned:delta[0],moves:delta[1],updates:delta[2],transforms:delta[3],parents:delta[4],positions:delta[6],forward:delta[7],inverse:delta[8]};
      console.log(kind,'input trace',observed);
      assert.deepEqual(observed,{unowned:0,moves:1,updates:1,transforms:1,parents:1,positions:1,forward:2,inverse:1});
      (report.gestures??={})[kind]=observed;
    }
    const multiStart=trace?await counters():null;
    (report.multiDrop??={})[kind]=await multiRowDrop(kind,call,kind==='native'?winInput:browserInput(page));
    if(trace){
      const delta=(await counters()).map((n,i)=>n-multiStart[i]);
      assert.deepEqual([delta[0],delta[1]],[0,5]);
      parentWrites('multiDrop',delta,4,4);
      selectionWrites('multiDrop',delta,9,3);
    }
    const branchStart=trace?await counters():null;
    const branch=await branchDrop(kind,call,kind==='native'?winInput:browserInput(page),
      kind==='native'?null:liveDropNeighbor(page));
    (report.branchDrop??={})[kind]=branch.states;
    (report.branchHistory??={})[kind==='native'?'desktop':'web']=branch.rows;
    if(trace){
      const delta=(await counters()).map((n,i)=>n-branchStart[i]);
      assert.deepEqual([delta[0],delta[1]],[0,4]);
      parentWrites('branchDrop',delta,6,4);
      selectionWrites('branchDrop',delta,16,4);
      const order={capture:delta[37],replay:delta[38],unowned:delta[39]};
      console.log(kind,'portable row order',order);
      assert.deepEqual(order,{capture:4,replay:16,unowned:0});
      (report.rowOrder??={})[kind]=order;
    }
    (report.positionRedo??={})[kind]=await positionRedo((trace?'Trace ':'Hub ')+kind,call);
    (report.replies??={})[kind]=await historyReplies((trace?'Trace ':'Hub ')+kind,call);
    (report.scope??={})[kind]=await emptySelectionScope((trace?'Trace ':'Hub ')+kind,call);
    (report.numericRedo??={})[kind]=await numericPositionRedo(kind,call,kind==='native'?winInput:browserInput(page));
    {
      const input=kind==='native'?winInput:browserInput(page);
      await call('scene.new');
      const create=async(name,parent)=>call('scene.create',{type:'group',name,...parent&&{parent}});
      const other=await create('Other'),p=await create('B'),a=await create('A',p.hash);
      await input.click({...p,name:'B'});
      const wait=async(x,depth)=>{
        const start=performance.now();
        for(;;){
          const s=await call('scene.inspect'),h=await call('edit.history',{action:'status'});
          try{
            assert.equal(s.selection.primary,p.hash);
            assert.equal(s.objects.find(o=>o.hash===p.hash).matrix[9],x);
            if(depth)assert.deepEqual([h.undoDepth,h.redoDepth],depth);
            return;
          }catch(error){
            if(performance.now()-start>3000)throw error;
            await delay(30);
          }
        }
      };
      await wait(0);
      await call('edit.history',{action:'clear'});
      const stages=[];
      async function check(label,x,depth){
        await wait(x,depth);
        const {transfer:{id},bytes}=await call('scene.export',{format:'hash',transfer:true});
        try{
          const r=await call('scene.export.read',{id,offset:0,length:bytes});
          assert.ok(r.eof);
          const blob=new Blob([Buffer.from(r.base64,'base64')]),headers=await H.index(blob);
          for(const owner of [p,a,other]){
            const pivot=headers.get(H.address(owner.hash,'pivot'));
            assert.equal(!!pivot,!!x&&owner!==other,kind+' '+label+' pivot');
            if(pivot)assert.deepEqual(Array.from(await H.read(blob,pivot)),[1,0,0,0,1,0,0,0,1,0,0,0]);
          }
          stages.push({label,x,depth,pivots:x?2:0});
        }finally{await call('scene.export.release',{id});}
      }
      await check('initial',0,[0,0]);
      await input.number();
      await check('Enter',42.25,[1,0]);
      await input.key('undo');
      await check('Undo',0,[0,1]);
      await input.number(true);
      await input.click({...p,name:'B'});
      await check('Escape',0,[0,1]);
      await input.key('redo');
      await check('Redo',42.25,[1,0]);
      (report.numericPivots??={})[kind]=stages;
      console.log('PASS',kind,'numeric Enter, Undo, Escape, Redo and saved pivot records');
    }
    if(kind==='native'){
      // A folded Branch moves Neighbor into the second Browser row.
      await call('scene.new');
      const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
      const neighbor=await create('Neighbor'),branch=await create('Branch'),leaf=await create('Leaf',branch);
      const clickRow=async(index,expected)=>{
        await act('click',1205,41+17*index);
        for(let i=0;i<40;i++){
          const value=(await call('scene.inspect')).selection.primary;
          if(value===expected)return;
          if(i===39)assert.equal(value,expected,'Native fold row '+index);
          await delay(30);
        }
      };
      const save=async expected=>{
        const r=await call('scene.export',{format:'hash',includeData:true});
        if(r.transfer?.id)await call('scene.export.release',{id:r.transfer.id});
        const blob=new Blob([Buffer.from(r.base64,'base64')]),index=await H.index(blob);
        const flags=index.get(H.address(branch,'flags'));
        assert.equal(flags?(await H.read(blob,flags))[0]:3,expected);
        return r.base64;
      };
      await clickRow(0,branch);
      await act('collapse');
      await clickRow(1,neighbor);
      const bytes=await save(7);
      await call('scene.open',{name:'fold.hash',base64:bytes});
      await clickRow(1,neighbor);
      await clickRow(0,branch);
      await act('expand');
      await clickRow(1,leaf);
      await save(3);
      assert.equal((await call('edit.history',{action:'status'})).undoDepth,0);
      report.nativeFold={saved:7,reopened:'Neighbor',expanded:'Leaf',afterExpand:3};
      console.log('PASS Win32 Left, folded HASH, reopened row, Right, expanded HASH and history');
    }
    const linkStart=trace?await counters():null;
    (report.targetLinks??={})[kind]=await targetLinks((trace?'Trace ':'Hub ')+kind,call);
    if(trace){
      const events=(await counters()).map((n,i)=>n-linkStart[i]).slice(52,57);
      console.log(kind,'constraint checks on create, update, batch, history, unowned',events);
      const [create,update,batch,history,unowned]=events;
      assert.equal(unowned,0);
      assert.ok(create>=3&&update>=7&&batch>=10);
      (report.linkChecks??={})[kind]={create,update,batch,history,unowned};
    }
    const targetReplyStart=trace?await counters():null;
    (report.targetReplies??={})[kind]=await targetReplies((trace?'Trace ':'Hub ')+kind,call);
    if(trace){
      const delta=(await counters()).map((n,i)=>n-targetReplyStart[i]);
      const observed={edits:delta[32],batch:delta[33],inspections:delta[13],steps:delta[14],unowned:delta[15]};
      console.log(kind,'Target reply trace',observed);
      assert.deepEqual(observed,{edits:11,batch:1,inspections:11,steps:11,unowned:0});
      (report.targetReplyTrace??={})[kind]=observed;
    }
    const orderStart=trace?await counters():null;
    (report.targetDependencies??={})[kind]=await targetDependencies((trace?'Trace ':'Hub ')+kind,call);
    if(trace){
      const calls=(await counters())[57]-orderStart[57];
      assert.ok(calls>0,kind+' must order Target dependencies in the shared core');
      (report.targetOrder??={})[kind]=calls;
      console.log(kind,'Target evaluation plans',calls);
    }
    const freezeStart=trace?await counters():null;
    (report.targetDeletion??={})[kind]=await targetDeletion((trace?'Trace ':'Hub ')+kind,call);
    if(trace){
      const calls=(await counters())[58]-freezeStart[58];
      assert.ok(calls>=8,kind+' must freeze every removed active Target through the shared core');
      (report.targetFreezes??={})[kind]=calls;
      console.log(kind,'Target freezes',calls);
    }
    const originStart=trace?await counters():null;
    (report.targetOrigin??={})[kind]=await targetOrigin((trace?'Trace ':'Hub ')+kind,call);
    if(trace){
      const counts=(await counters()).map((n,i)=>n-originStart[i]);
      assert.ok(counts[61]>0,kind+' must keep the pivot fixed during orientation');
      (report.originCalls??={})[kind]=counts[61];
    }
    const projectStart=trace?await counters():null;
    (report.pointProjection??={})[kind]=await pointProjection((trace?'Trace ':'Hub ')+kind,call);
    if(trace){
      const counts=(await counters()).map((n,i)=>n-projectStart[i]);
      assert.ok(counts[62]>=40,kind+' must project points through the shared core');
      (report.projectCalls??={})[kind]=counts[62];
      console.log(kind,'Point projections',counts[62]);
    }
    const horizonStart=trace?await counters():null;
    (report.cameraHorizon??={})[kind]=await cameraHorizon((trace?'Trace ':'Hub ')+kind,call);
    if(trace){
      const counts=(await counters()).map((n,i)=>n-horizonStart[i]);
      const calls={bound:counts[59],free:counts[60]};
      assert.ok(calls.bound>0&&calls.free>0,kind+' must level cameras with and without a Target');
      (report.horizonCalls??={})[kind]=calls;
      console.log(kind,'Camera leveling',calls);
    }
  }
  await mkdir(join(repoRoot,'tests/results/unified-core'),{recursive:true});
  await writeFile(join(repoRoot,trace?'native/build/trace/input.json':'tests/results/unified-core/document-hub.json'),JSON.stringify(report,null,2)+'\n');
  console.log(trace?'PASS instrumented input':'PASS routed frame_call',report);
}finally{
  if(desktop && desktop.exitCode===null){
    const exit=once(desktop,'exit');
    desktop.stdin.end();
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
