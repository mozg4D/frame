import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readFile, writeFile, mkdir} from "node:fs/promises";
import {createHash} from "node:crypto";
import {fileURLToPath} from "node:url";

// Scene control native boundaries
const {sceneControlNativeBoundaries} = (() => {
  // Additional native-only gates. Import into scene-control-data-browser.mjs.
// No launcher, mock scene, plugin module, or standalone execution is provided.
// Call only in the harness's isolated owned context, after its existing cases.

const files = ['index.html', 'frame-sw.js', 'tests/scene-control-ai-browser.mjs',
  'tests/scene-control-ai-browser.mjs'];
const sources = async () => Object.fromEntries(await Promise.all(files.map(async name =>
  [name, createHash('sha256').update(await readFile(new URL('../' + name, import.meta.url))).digest('hex')])));
const expected = state => ({epoch:state.epoch, revision:state.data.revision});
const sourceRecord = (id, text) => ({id, revision:0, name:'Native boundary record',
  kind:'source', refs:[], payload:{language:'text', text}});

// The supplied helpers MUST be the native Save/Open and reporting helpers from
// scene-control-data-browser.mjs, not fixture substitutes. They retain the OS
// picker boundary stub while executing the real native streaming HASH codec.
async function sceneControlNativeBoundaries(page, {run, check, equal, timed, nativeSave, nativeOpen}) {
  for (const helper of [run, check, equal, timed, nativeSave, nativeOpen]) assert.equal(typeof helper, 'function');
  const report = {pass:false, sourceBefore:await sources(), completed:[],
    excluded:['OS clipboard permissions (native cross-tab clipboard does not require them)', 'PWA']};
  const call = (name, args = {}) => timed('Boundary ' + name, 6000,
    () => page.evaluate(([name,args]) => frameAI.call(name,args), [name,args]));
  const get = (owner = 'scene') => call('authorData.get', {owner});
  const replace = async (owner, records) => call('authorData.replace', {owner, expected:expected(await get(owner)), records});
  const history = action => call('edit.history', {action});
  const rejectReuse = async (owner, id) => {
    const before = await get(owner);
    const error = await timed('Reject reserved identity after owner restoration', 3000,
      () => page.evaluate(async args => {
        try {await frameAI.call('authorData.replace', args); return null;}
        catch (e) {return {code:e.code, message:e.message};}
      }, {owner, expected:expected(before), records:[...before.data.records, sourceRecord(id,'Unrelated replacement')]}));
    check('Restored owner rejects fresh-CAS reuse of its prior record identity',
      error?.code === 'CONFLICT' && /retired|reserv|fresh|reus/i.test(error.message), error);
    equal('Rejected reuse leaves the exact envelope and epoch intact', await get(owner), before);
  };
  let editor;
  try {
    await run('Native owner disappearance preserves record allocation reservations', async () => {
      for (const mode of ['create', 'duplicate']) {
        await call('scene.new');
        const id = (mode === 'create' ? 'a' : 'b').repeat(32);
        let owner;
        if (mode === 'create') owner = await call('scene.create', {type:'group', name:'Boundary created owner'});
        else {
          const original = await call('scene.create', {type:'cube', name:'Boundary original cube'});
          const copied = await call('scene.duplicate', {ids:[original.hash]});
          equal('Duplicate returns one actual native owner', copied.objects.length, 1);
          owner = copied.objects[0];
        }
        const originalData = await get(owner.hash);
        await replace(owner.hash, [...originalData.data.records, sourceRecord(id,'Original allocated identity Ω')]);
        await history('undo');
        check(mode + ': record creation Undo reserves its ID', (await get(owner.hash)).data.retired?.includes(id));
        await history('undo');
        check(mode + ': owner creation Undo actually removes the owner',
          !(await call('scene.inspect')).objects.some(o => o.hash === owner.hash));
        await history('redo');
        const restored = await get(owner.hash);
        check(mode + ': owner restoration retains absent-owner reservation', restored.data.retired?.includes(id), restored.data);
        equal(mode + ': restoring owner does not resurrect the undone record', restored.data.records, originalData.data.records);
        await rejectReuse(owner.hash, id);
        const saved = await nativeSave();
        await nativeOpen(saved);
        check(mode + ': native HASH roundtrip retains restored-owner reservation', (await get(owner.hash)).data.retired?.includes(id));
        await rejectReuse(owner.hash, id);
      }
    });
    report.completed.push('Owner create/duplicate → record Undo → owner Undo/Redo → native HASH roundtrip');

    await run('Actual Docs popup seals unsent text for Save and rejects dirty replacement', async () => {
      await call('scene.new');
      const opening = page.waitForEvent('popup', {timeout:6000});
      await page.locator('#btnDocs').click(); editor = await opening;
      const childErrors = [];
      editor.on('pageerror', error => childErrors.push(error.message));
      await editor.locator('textarea').waitFor({state:'visible', timeout:6000});
      await editor.waitForFunction(() => {
        const area = document.querySelector('textarea'); return area && !area.disabled && !area.readOnly;
      }, {}, {timeout:6000});
      // Intentionally leave DOM text unsent. This exercises the real editor's
      // capture-on-seal path, rather than relying on a race with autosave.
      const text = 'Dirty actual Docs boundary Ω 😀\n';
      await editor.locator('textarea').evaluate((area,value) => {area.value = value;}, text);
      equal('Unsent Doc edit has not yet reached native scene metadata', (await call('docs.get')).text, '');
      const saved = await nativeSave();
      const savedDoc = await page.evaluate(async base64 => {
        const file = new Blob([Uint8Array.from(atob(base64), c => c.charCodeAt(0))]);
        const records = await FrameHash.index(file), record = records.get(FrameHash.K.parameters);
        return (await FrameHash.read(file, record)).documentation;
      }, saved.base64);
      equal('Native streaming HASH includes text drained from actual Docs port', savedDoc, text);
      equal('Actual Doc seal publishes the exact unsent text', (await call('docs.get')).text, text);
      await editor.waitForFunction(() => !document.querySelector('textarea').readOnly, {}, {timeout:6000});
      const before = await get(), beforeDocs = await call('docs.get');
      const dirty = text + 'Retained replacement-blocking draft';
      await editor.locator('textarea').evaluate((area,value) => {area.value = value;}, dirty);
      const error = await timed('Native New rejects actual dirty Docs draft', 6000,
        () => page.evaluate(async () => {
          try {await frameAI.call('scene.new'); return null;}
          catch (e) {return {code:e.code, message:e.message};}
        }));
      check('Dirty actual editor blocks replacement with DOCS_PENDING', error?.code === 'DOCS_PENDING', error);
      equal('Cancelled replacement retains authoring epoch and exact data', await get(), before);
      equal('Cancelled replacement retains native Docs version and text', await call('docs.get'), beforeDocs);
      equal('Cancelled replacement leaves unsent draft in actual popup', await editor.locator('textarea').inputValue(), dirty);
      await editor.locator('textarea').fill(dirty);
      await page.waitForFunction(value => frameDocumentation.get().text === value, dirty, {timeout:6000});
      await editor.waitForFunction(() => !sessionStorage.getItem('frame-docs-draft-v1'), {}, {timeout:6000});
      const stale = await get();
      const results = await timed('Actual Doc replacement fences queued author mutation', 6000,
        () => page.evaluate(async state => {
          const next = frameAI.call('scene.new');
          const write = frameAI.call('authorData.replace', {owner:'scene', expected:{epoch:state.epoch, revision:state.data.revision},
            records:[{id:'c'.repeat(32), revision:0, name:'Stale write', kind:'source', refs:[], payload:{language:'text',text:'Must not commit'}}]});
          return Promise.all([next,write].map(p => p.then(() => ({ok:true}), e => ({ok:false,code:e.code,message:e.message}))));
        }, stale));
      check('Clean actual Doc window allows New', results[0].ok, results);
      check('Queued pre-replacement write cannot enter the new scene', !results[1].ok && results[1].code === 'CONFLICT', results);
      equal('Replacement scene contains no stale source record', (await get()).data.records, []);
      equal('Actual Docs popup had no uncaught errors', childErrors, []);
      await editor.close(); editor = null;
    });
    report.completed.push('Actual popup dirty Save/rejected New and post-replacement queued CAS');

    await run('Native committed author edits expose direct post-settle receipts', async () => {
      await call('scene.new');
      const transport = 'direct', id = 'd'.repeat(32);
      const before = await get(), record = sourceRecord(id, 'Receipt boundary ' + transport);
      const result = await timed('Committed edit plus one post-settle fault: ' + transport, 6000,
        () => page.evaluate(async ({before,record}) => {
          const original = FramePlugins.flush;
          let injected = 0;
          // Only inject after this exact new record is visible in the real
          // native root. Pre-settlement and all actual commit code are intact.
          FramePlugins.flush = async function(...args) {
            if (!injected && FrameAuthorData.get('scene').data.records.some(r => r.id === record.id)) {
              injected++; throw new Error('SCENE_DATA_EXPECTED_POST_SETTLE_FAULT');
            }
            return original.apply(this,args);
          };
          const undoBefore = frameSessionHistory(2).undoDepth;
          try {
            const args = {owner:'scene', expected:{epoch:before.epoch,revision:before.data.revision}, records:[...before.data.records,record]};
            let outcome;
            try {outcome = {unexpectedSuccess:await frameAI.call('authorData.replace',args)};}
            catch (e) {outcome = {code:e.code,completed:e.completed,receipt:e.receipt,message:e.message};}
            return {outcome,injected,undoBefore,undoAfter:frameSessionHistory(2).undoDepth};
          } finally {FramePlugins.flush = original;}
        }, {before,record}));
      equal(transport + ': fault is injected exactly once after real mutation', result.injected, 1);
      equal(transport + ': committed edit creates exactly one native Undo entry', result.undoAfter, result.undoBefore + 1);
      const outcome = result.outcome;
      const receipt = outcome.receipt;
      check(transport + ': failure reports committed completion',
        outcome.code === 'AUTHORING_POST_SETTLE_FAILED' && outcome.completed === true, outcome);
      const current = await get();
      equal(transport + ': receipt matches reread epoch and native committed data', receipt, current);
      equal(transport + ': exact record appears once, without retry', current.data.records.filter(r => r.id === id), [record]);
      equal(transport + ': envelope revision advanced once', current.data.revision, before.data.revision + 1);
    });
    report.completed.push('Real commit + narrowly injected post-settlement failure, direct receipt');
    await run('Native cross-tab clipboard and failed-install readiness boundaries', async () => {
      await call('scene.new');
      const source = await call('scene.create', {type:'cube', name:'Cross-tab clipboard owner'});
      const dependencyID = '6'.repeat(32), sourceID = '7'.repeat(32), unusedID = '8'.repeat(32);
      const dependency = sourceRecord(dependencyID, 'Captured cross-tab dependency Ω');
      const ownerRecord = {...sourceRecord(sourceID, 'Owner data stays inert'),
        refs:[{kind:'record',owner:'scene',id:dependencyID}]};
      await replace('scene', [dependency, sourceRecord(unusedID, 'Unrelated source record')]);
      await replace(source.hash, [ownerRecord]);
      await call('scene.select', {ids:[source.hash]});
      await call('edit.copy');
      const sourceBefore = {root:await get(), owner:await get(source.hash)};
      const peer = await page.context().newPage(), peerErrors = [], peerConsole = [];
      let gpuScoped = false;
      peer.on('pageerror', error => peerErrors.push(error.message));
      peer.on('console', message => {if (message.type() === 'error') peerConsole.push(message.text());});
      const peerCall = (name,args = {}) => timed('Cross-tab ' + name,6000,
        () => peer.evaluate(([name,args]) => frameAI.call(name,args),[name,args]));
      try {
        await timed('Start second isolated native Frame instance',60000,async () => {
          await peer.goto(page.url());
          await peer.waitForFunction(() => window.frameAI && ['true','error'].includes(document.querySelector('#frame-engine-canvas')?.dataset.ready), {}, {timeout:60000});
          check('Second native instance has a real ready WebGPU scene', await peer.evaluate(() => document.querySelector('#frame-engine-canvas').dataset.ready === 'true'));
        });
        await peer.evaluate(() => {
          const device = frameEngine.renderer.device;
          const state = window.__boundaryGPU = {device,errors:[],lost:null};
          state.listener = e => state.errors.push(e.error.message);
          device.addEventListener('uncapturederror',state.listener);
          device.lost.then(info => state.lost = {reason:info.reason,message:info.message});
          device.pushErrorScope('validation');
          window.__sceneDataExecutionSentinel = 0;
        });
        gpuScoped = true;
        const empty = await peerCall('authorData.get',{owner:'scene'});
        const collision = sourceRecord(dependencyID, 'Destination same ID is unrelated');
        await peerCall('authorData.replace',{owner:'scene',expected:expected(empty),records:[collision]});
        const copied = await peerCall('edit.paste');
        equal('Native BroadcastChannel HASH clipboard imports one owner', copied.objects.length, 1);
        const importedOwner = copied.objects[0].hash;
        check('Cross-tab paste allocates a fresh native owner identity', importedOwner !== source.hash);
        const imported = await peerCall('authorData.get',{owner:importedOwner});
        const root = await peerCall('authorData.get',{owner:'scene'});
        const importedDependency = root.data.records.find(r => r.payload?.text === dependency.payload.text);
        check('Cross-tab import keeps dependency separate from colliding destination ID',
          importedDependency && importedDependency.id !== dependencyID, root.data);
        equal('Cross-tab import preserves unrelated destination record', root.data.records.find(r => r.id === dependencyID),collision);
        equal('Cross-tab import captures only referenced root closure', root.data.records.length,2);
        equal('Cross-tab import does not import unrelated source record',root.data.records.some(r => r.id === unusedID),false);
        equal('Cross-tab imported record retains content and exact typed remapping', imported.data.records,
          [{...ownerRecord,refs:[{kind:'record',owner:'scene',id:importedDependency.id}]}]);
        const inspected = await peerCall('authorData.inspect',{owner:importedOwner});
        equal('Cross-tab imported dependency resolves through native author data',inspected.references[0].status,'available');
        equal('Cross-tab import preserves both source envelopes and epochs',{root:await get(),owner:await get(source.hash)},sourceBefore);
        equal('Cross-tab inert source did not execute',await peer.evaluate(() => __sceneDataExecutionSentinel),0);
        const saved = await peerCall('scene.export',{format:'hash',includeData:true});
        const beforeInvalid = await peerCall('authorData.get',{owner:'scene'});
        const invalid = await peer.evaluate(async () => {
          try {await frameAI.call('scene.open',{name:'invalid-boundary.hash',base64:'AA=='});return {ok:true};}
          catch(e){return {ok:false,code:e.code,message:e.message};}
        });
        check('Malformed native HASH is rejected before replacement',!invalid.ok,invalid);
        equal('Pre-disposal validation failure preserves readable author data and epoch',await peerCall('authorData.get',{owner:'scene'}),beforeInvalid);
        const fault = await timed('Actual installation-listener failure after native disposal',6000,
          () => peer.evaluate(async () => {
            const marker = 'SCENE_DATA_EXPECTED_INSTALL_FAULT', original = FrameMorph.closePose, priorScene = frameEngine.scene;
            let injected = 0, observed = 0;
            const listener = e => {if (e.error?.message === marker || e.message === marker) observed++;};
            window.addEventListener('error',listener);
            FrameMorph.closePose = function(...args) {
              if (!injected && args[0] === false && !FrameAuthorData.ready) {injected++;throw Error(marker);}
              return original.apply(this,args);
            };
            try {
              let outcome;
              try {await frameAI.call('scene.new');outcome={ok:true};}
              catch(e){outcome={ok:false,code:e.code,message:e.message};}
              const rejected = {};
              for (const name of ['authorData.get','fields.list','scene.export']) {
                try {await frameAI.call(name,name === 'authorData.get' ? {owner:'scene'} : name === 'fields.list' ? {owner:'0'.repeat(32)} : {format:'hash'});rejected[name]={ok:true};}
                catch(e){rejected[name]={ok:false,code:e.code,message:e.message};}
              }
              return {injected,observed,outcome,rejected,ready:FrameAuthorData.ready,sceneReplaced:frameEngine.scene !== priorScene};
            } finally {FrameMorph.closePose = original;window.removeEventListener('error',listener);}
          }));
        equal('Listener fault occurs exactly once after document invalidation',fault.injected,1);
        equal('Real browser error event reports the injected listener failure',fault.observed,1);
        check('Native replacement reports incomplete authoring installation',!fault.outcome.ok && /installation failed/i.test(fault.outcome.message),fault);
        check('Failed installation already replaced the actual native scene',fault.sceneReplaced,fault);
        equal('Failed installation leaves author data unavailable',fault.ready,false);
        for(const [name,outcome] of Object.entries(fault.rejected))check(name+' rejects incomplete native document',!outcome.ok && outcome.code==='NOT_READY',outcome);
        await peerCall('scene.new');
        const recovered = await peerCall('authorData.get',{owner:'scene'});
        equal('Explicit New recovers complete authoring readiness',await peer.evaluate(() => FrameAuthorData.ready),true);
        equal('Recovered New is an empty authoring document',recovered.data.records,[]);
        check('Recovered New has a fresh document epoch',recovered.epoch !== beforeInvalid.epoch);
        await peerCall('scene.open',{name:'boundary-recovery.hash',base64:saved.base64});
        equal('Explicit Open restores saved author data after recovery',(await peerCall('authorData.get',{owner:'scene'})).data,beforeInvalid.data);
        report.peerErrors = {expected:peerErrors.filter(e => e.includes('SCENE_DATA_EXPECTED_INSTALL_FAULT')),
          unexpected:peerErrors.filter(e => !e.includes('SCENE_DATA_EXPECTED_INSTALL_FAULT')),console:peerConsole};
        equal('Second native instance has no unexplained page errors',report.peerErrors.unexpected,[]);
        equal('Second native instance has no browser console errors',peerConsole,[]);
      } finally {
        try {
          if(gpuScoped) {
            report.peerGPU = await peer.evaluate(async () => {
              const s = __boundaryGPU;await s.device.queue.onSubmittedWorkDone();
              const validation = (await s.device.popErrorScope())?.message || null;
              s.device.removeEventListener('uncapturederror',s.listener);
              return {validation,uncaptured:s.errors,lost:s.lost,replaced:s.device !== frameEngine.renderer.device};
            });
            check('Second native instance has no GPU error, device loss or replacement',
              !report.peerGPU.validation && !report.peerGPU.uncaptured.length && !report.peerGPU.lost && !report.peerGPU.replaced,report.peerGPU);
          }
        } finally {await peer.close();}
      }
    });
    report.completed.push('Cross-tab native HASH clipboard, failed native installation fencing, explicit New/Open recovery');
    report.pass = true;
  } finally {
    if (editor && !editor.isClosed()) await editor.close();
    report.sourceAfter = await sources();
    equal('Native boundary runtime, Docs modules and test bytes remain frozen', report.sourceAfter, report.sourceBefore);
  }
  return report;
}
  return {sceneControlNativeBoundaries};
})();
export {sceneControlNativeBoundaries};

// AI collaboration
export async function aiCollaborationBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    const browser=await launch({headless:true}),page=browser.page,errors=[],checks=[],started=performance.now();let pass=false;
page.on('pageerror',e=>errors.push(e.message));
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
const near=(a,b)=>a.length===b.length&&a.every((v,i)=>Math.abs(v-b[i])<1e-4);
function check(name,condition,detail){assert.ok(condition,name+': '+JSON.stringify(detail));checks.push(name);console.log('PASS',name);}
const inspect=()=>call('scene.inspect'),object=async id=>(await inspect()).objects.find(o=>o.hash===id);
const run=(session,requestId,name,args,extra={})=>call('collab.run',{session,requestId,name,args,...extra});
try{
 await ready(page);await call('scene.new');const adapter=await page.evaluate(()=>{const i=frameEngine.renderer.device.adapterInfo;return {description:i.description,isFallbackAdapter:i.isFallbackAdapter};});check('Isolated native browser uses hardware WebGPU',adapter.isFallbackAdapter===false&&!/swiftshader|llvmpipe|software/i.test(adapter.description),adapter);
 const tools=await page.evaluate(()=>frameAI.listTools());check('Collaboration commands expose schemas and bypass native settlement',tools.filter(t=>t.name.startsWith('collab.')).length===11&&tools.filter(t=>t.name.startsWith('collab.')).every(t=>t.inputSchema&&t.coordination));
 const group=await call('scene.create',{type:'group',name:'Shared assembly'}),a=await call('scene.create',{type:'cube',parent:group.hash,name:'Part A'}),b=await call('scene.create',{type:'cube',name:'Part B'});
 const alice=(await call('collab.join',{name:'Chat A',task:'Housing'})).participant.id,bob=(await call('collab.join',{name:'Chat B',task:'Fasteners'})).participant.id;
 await call('collab.claim',{session:alice,ids:[group.hash]});const overlap=await call('collab.claim',{session:bob,ids:[a.hash],task:'Mounting holes'});check('Overlapping group/child notes are accepted and reported',overlap.advisory&&overlap.overlapCount===1,overlap);
 const both=await page.evaluate(async({alice,bob,a,b})=>Promise.all([
  frameAI.call('collab.run',{session:alice,requestId:'position-a',name:'transform.apply',args:{ids:[a],position:[250,20,10],rotation:[0,15,0],coordinates:'world'}}),
  frameAI.call('collab.run',{session:bob,requestId:'position-b',name:'transform.apply',args:{ids:[b],position:[-150,40,20],coordinates:'world'}})
 ]),{alice,bob,a:a.hash,b:b.hash});check('Concurrent chats transform their explicit targets',both.every(r=>r.state==='complete')&&near(both[0].result.position,[250,20,10])&&near(both[1].result.position,[-150,40,20]),both);
 const beforeB=(await object(b.hash)).matrix;await call('view.set',{mode:'polygon',pivot:true,coordinates:'object'});const axis=await run(alice,'axis','transform.set',{ids:[a.hash],channel:'position',axis:0,value:300});const s=await inspect();check('Explicit single-axis targets ignore another selection/component/pivot state',axis.state==='complete'&&near((await object(b.hash)).matrix,beforeB)&&s.selection.mode==='object'&&axis.result.position[0]===300,axis);
 const beforeA=(await object(a.hash)).matrix;await run(alice,'combined','transform.apply',{ids:[a.hash],position:[450,25,15],rotation:[10,20,30],size:[140,80,60],coordinates:'object'});await call('edit.history',{action:'undo'});check('Explicit combined transform preserves one native Undo',near((await object(a.hash)).matrix,beforeA));await call('edit.history',{action:'redo'});
 const count=(await inspect()).objects.length,create={type:'group',name:'Created exactly once'};const duplicates=await page.evaluate(async({alice,args})=>Promise.all([frameAI.call('collab.run',{session:alice,requestId:'create-once',name:'scene.create',args}),frameAI.call('collab.run',{session:alice,requestId:'create-once',name:'scene.create',args})]),{alice,args:create});const retry=await run(alice,'create-once','scene.create',create);check('Simultaneous duplicate and later retry create one object',duplicates[0].result.hash===duplicates[1].result.hash&&retry.result.hash===duplicates[0].result.hash&&(await inspect()).objects.length===count+1);
 const observed=(await call('collab.participants')).document;await call('scene.update',{id:b.hash,name:'Manual native change'});const stale=await run(alice,'stale','scene.update',{id:a.hash,name:'Must not overwrite'},{expected:{epoch:observed.epoch,revision:observed.revision}});check('Optional optimistic precondition detects ordinary native edits',stale.state==='failed'&&stale.error.code==='CONFLICT'&&(await object(a.hash)).name==='Part A',stale);
 const batch=await run(bob,'assembly','api.batch',{commands:[{name:'scene.create',args:{type:'cube',name:'Batch part'},as:'part'},{name:'transform.apply',args:{ids:[{$ref:'part.hash'}],position:[600,0,0]}}]});check('Attributed batch resolves explicit object targets',batch.state==='complete'&&batch.result.ok&&batch.result.completed===2&&near(batch.result.results[1].result.position,[600,0,0]),batch);
 await call('collab.message',{session:alice,to:bob,text:'Mounting holes are ready'});const log=await call('collab.events',{session:bob,after:0,limit:1000});check('Chats see messages and attributed native commands',log.events.some(e=>e.type==='message'&&e.text==='Mounting holes are ready')&&log.events.some(e=>e.type==='command.completed'&&e.name==='transform.apply'&&e.session===alice));
 const saved=await call('scene.export',{includeData:true});await call('scene.new');check('New clears notes while keeping participant identities and receipts',(await call('collab.claims')).total===0&&(await call('collab.participants')).total===2&&(await call('collab.request',{session:alice,requestId:'create-once'})).state==='complete');await call('scene.open',{name:'collaboration.hash',base64:saved.base64});check('HASH restores model without persisting coordination state',(await inspect()).objects.length===count+2&&(await call('collab.claims')).total===0);
 await call('collab.leave',{session:alice});await call('collab.leave',{session:bob});check('Participants leave cleanly',(await call('collab.participants')).total===0);check('No browser runtime errors',errors.length===0,errors);check('Completed focused workflows stay under 60 seconds',performance.now()-started<60000,performance.now()-started);pass=true;
}finally{
 await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/ai-collaboration-browser.json',import.meta.url),JSON.stringify({pass,checks,errors,elapsedMs:performance.now()-started,sourceSHA256:createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex')},null,2)+'\n');await browser.close();
}
    return finalizeCapturedScript("aiCollaborationBrowser", _logs);
  })();
}

// AI workflows
export async function aiWorkflowsBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    const session=await launch({headless:true}),page=session.page,errors=[],checks=[],started=performance.now();let completed=false;
page.on('pageerror',e=>errors.push(e.message));
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
const state=()=>call('scene.inspect'),get=async hash=>(await state()).objects.find(o=>o.hash===hash);
const near=(a,b)=>a.length===b.length&&a.every((v,k)=>Math.abs(v-b[k])<1e-4);
function check(name,pass,detail){assert.ok(pass,name+': '+JSON.stringify(detail));checks.push(name);console.log('PASS',name);}
async function transferFile(result,keep=true){const chunks=[],digest=createHash('sha256');let offset=0;do{const chunk=await call('scene.export.read',{id:result.transfer.id,offset}),bytes=Buffer.from(chunk.base64,'base64');assert.equal(chunk.offset,offset);assert.equal(chunk.nextOffset,offset+bytes.length);digest.update(bytes);if(keep)chunks.push(bytes);offset=chunk.nextOffset;if(chunk.eof)break;}while(true);check('Transferred file matches byte length and SHA-256',offset===result.bytes&&digest.digest('hex')===result.sha256);await call('scene.export.release',{id:result.transfer.id});await assert.rejects(call('scene.export.read',{id:result.transfer.id}),/not found/);return keep?Buffer.concat(chunks,offset):null;}
try{
 await ready(page);await call('scene.new');await call('view.set',{index:2,single:true,pivot:false});
 const adapter=await page.evaluate(()=>{const a=frameEngine.renderer.device.adapterInfo;return {description:a.description,isFallbackAdapter:a.isFallbackAdapter};});check('Tests use a hardware GPU',adapter.isFallbackAdapter===false&&!/swiftshader|llvmpipe|software/i.test(adapter.description),adapter);
 const batch=await call('api.batch',{commands:[{name:'scene.create',args:{type:'group',name:'Parent'},as:'parent'},{name:'scene.create',args:{type:'cube',name:'Child',parent:{$ref:'parent.hash'}},as:'child'},{name:'transform.apply',args:{position:[200,30,40],rotation:[0,0,0],size:[80,60,40],coordinates:'object'}}]});
 check('Batch resolves created parents and runs the combined transform',batch.ok&&batch.completed===3,batch);
 const parent=batch.results[0].result.hash,child=batch.results[1].result.hash,pivot=(await get(parent)).pivot;
 await call('scene.update',{id:child,params:{'size x':200}});check('Child parameter resize preserves group pivot',near((await get(parent)).pivot,pivot));
 const before=(await get(child)).matrix;await call('scene.select',{ids:[child]});const transformed=await call('transform.apply',{position:[120,70,50],rotation:[15,25,35],size:[120,50,30],coordinates:'object'});
 check('Combined transform sets all vectors',near(transformed.position,[120,70,50])&&near(transformed.rotation,[15,25,35])&&near(transformed.size,[120,50,30]),transformed);
 check('Child affine resize preserves parent pivot',near((await get(parent)).pivot,pivot));await call('edit.history',{action:'undo'});check('One Undo restores the entire transform',near((await get(child)).matrix,before));await call('edit.history',{action:'redo'});check('One Redo restores the entire transform',near((await call('transform.apply',{coordinates:'object',position:[120,70,50]})).position,[120,70,50]));
 const unchanged=(await get(child)).matrix;await assert.rejects(call('transform.apply',{size:[-1,2,3]}),/Invalid size/);check('Invalid combined transform leaves geometry unchanged',near((await get(child)).matrix,unchanged));
 const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'pivots.hash',base64:saved.base64});check('Parent pivot survives HASH',near((await get(parent)).pivot,pivot));
 const profile=await call('scene.create',{type:'square'}),extrude=await call('scene.create',{type:'extrude',inputs:[profile.hash]});await call('scene.select',{ids:[profile.hash]});await call('transform.apply',{position:[40,30,0],coordinates:'world'});check('Transforming a generator child preserves its parent pivot',near((await get(extrude.hash)).pivot,extrude.pivot));
 const mesh=await call('mesh.create',{vertices:[0,0,0,10,0,0,0,10,0],indices:[0,1,2],storage:'texture'}),meshChild=await call('scene.create',{type:'cube',parent:mesh.hash}),meshPivot=(await get(mesh.hash)).pivot;await call('scene.update',{id:meshChild.hash,params:{'size x':300}});check('Resizing a child preserves a polygon parent pivot',near((await get(mesh.hash)).pivot,meshPivot));
 const count=(await state()).objects.length;await assert.rejects(call('api.batch',{commands:[{name:'scene.create',args:{type:'group'}},{name:'transform.set',args:{channel:'size',axis:5,value:20}}]}),/out of range/);check('Batch schema preflight rejects before the first mutation',(await state()).objects.length===count);
 const stopped=await call('api.batch',{commands:[{name:'scene.update',args:{id:child,name:'Completed'}},{name:'scene.update',args:{id:'missing',name:'Fail'}},{name:'scene.update',args:{id:child,name:'Skipped'}}]});check('Batch returns completed receipts and stops on runtime failure',!stopped.ok&&stopped.completed===1&&stopped.results.length===2&&(await get(child)).name==='Completed',stopped);
 const concurrent=await page.evaluate(async hash=>{const batch=frameAI.batch([{name:'scene.update',args:{id:hash,name:'FIFO one'}},{name:'scene.update',args:{id:hash,name:'FIFO two'}}]);const inspection=frameAI.call('scene.inspect');return {batch:await batch,state:await inspection};},child);check('Other FIFO calls cannot interleave batch commands',concurrent.batch.ok&&concurrent.state.objects.find(o=>o.hash===child).name==='FIFO two');
 await call('scene.new');const a=await call('scene.create',{type:'cube',params:{'size x':100,'size y':100,'size z':100}}),b=await call('scene.create',{type:'cube'});await call('transform.apply',{position:[125,0,0],coordinates:'world'});const selection=(await state()).selection.objects;
 const gap=await call('measure.gap',{from:a.hash,to:b.hash,direction:[5,0,0]});check('Directional GPU gap measures exact part projections',Math.abs(gap.gap-25)<1e-4&&!gap.from.conservative&&!gap.to.conservative,gap);check('Gap inspection preserves selection',JSON.stringify((await state()).selection.objects)===JSON.stringify(selection));
 const reverse=await call('measure.gap',{from:b.hash,to:a.hash,direction:[-1,0,0]});check('Reversing direction and owners preserves gap',Math.abs(reverse.gap-25)<1e-4);await assert.rejects(call('measure.gap',{from:a.hash,to:b.hash,direction:[0,0,0]}),/nonzero/);
 const texture=await call('mesh.create',{vertices:[200,0,0,210,0,0,200,10,0],indices:[0,1,2],storage:'texture'}),textureGap=await call('measure.gap',{from:a.hash,to:texture.hash,direction:[1,1,0]});check('Directional measurement supports texture-backed triangles',Math.abs(textureGap.to.max-210/Math.sqrt(2))<1e-4&&!textureGap.to.conservative,textureGap);
 await call('scene.select',{ids:[b.hash]});
 await call('transform.apply',{position:[80,0,0],coordinates:'world'});const overlap=await call('measure.gap',{from:a.hash,to:b.hash,direction:[1,0,0]});check('Projection overlap returns a signed negative gap',Math.abs(overlap.gap+20)<1e-4,overlap);
 const group=await call('scene.group',{ids:[a.hash]});await call('scene.select',{ids:[group.hash]});await call('transform.apply',{position:[300,20,10],rotation:[0,20,0],coordinates:'world'});const original=await get(a.hash),outside=await get(b.hash);
 const part=await call('scene.saveAs',{ids:[a.hash],name:'single-part.hash'}),partBytes=await transferFile(part);await call('scene.open',{name:part.name,base64:partBytes.toString('base64')});const opened=await state();check('Part HASH excludes its parent and unrelated geometry',opened.objects.length===1&&opened.objects[0].hash===a.hash&&!opened.objects.some(o=>o.hash===outside.hash));check('Part HASH preserves world placement',near(opened.objects[0].worldMatrix,original.worldMatrix));
 await call('scene.new');const source=await call('scene.create',{type:'cube'}),instance=await call('scene.create',{type:'instance',params:{object:source.hash}});const instanceFile=await call('scene.export',{ids:[instance.hash],includeData:true});await call('scene.open',{name:'instance.hash',base64:instanceFile.base64});check('Part HASH includes a native Instance source dependency',(await state()).objects.length===2&&(await get(instance.hash)).params.object===source.hash);
 for(const format of ['hash','stl','ply','vtk','3mf','glb']){
  const artifact=await call('scene.export',{format,name:'format-probe.'+format,transfer:true});
  check('Export receipt only for '+format,artifact.format===format&&artifact.bytes>0&&artifact.transfer.chunkBytes===1024*1024&&!Object.hasOwn(artifact,'base64'));
  await transferFile(artifact,false);
 }
 // A tiny PNG with incompressible ancillary bytes exercises real large-file codec/transport without a large mesh.
 const material=await call('material.create',{name:'Large file fixture'}),asset=await page.evaluate(async()=>{const canvas=document.createElement('canvas');canvas.width=canvas.height=1;const png=new Uint8Array(await (await new Promise(r=>canvas.toBlob(r,'image/png'))).arrayBuffer()),bytes=new Uint8Array(17*1024*1024+png.length);bytes.set(png);for(let i=png.length;i<bytes.length;i+=65536)crypto.getRandomValues(bytes.subarray(i,Math.min(i+65536,bytes.length)));return frameMaterialAsset(URL.createObjectURL(new Blob([bytes],{type:'image/png'})),bytes);});
 await call('material.texture',{material:material.uid,slot:'baseColor',asset});await call('material.assign',{id:source.hash,material:material.uid});
 const observed=await page.evaluate(async()=>{
  const nativeRead=Blob.prototype.arrayBuffer,nativeSlice=Blob.prototype.slice,MiB=1024*1024,largeHash=b=>b.type==='application/x-frame-hash'&&b.size>16*MiB;
  let slices=0,largest=0,denied=0;
  Blob.prototype.arrayBuffer=function(){
   if(largeHash(this)){denied++;throw Error('Whole HASH Blob read prohibited by test');}
   return nativeRead.call(this);
  };
  Blob.prototype.slice=function(start,end,type){
   if(largeHash(this)){slices++;largest=Math.max(largest,end-start);if(end-start>MiB)throw Error('Oversized HASH slice');}
   return nativeSlice.call(this,start,end,type);
  };
  try{return {result:await frameAI.call('scene.export',{transfer:true,name:'large.hash'}),slices,largest,denied};}
  finally{Blob.prototype.arrayBuffer=nativeRead;Blob.prototype.slice=nativeSlice;}
 });
 const large=observed.result;
 check('HASH export exceeds the former 16 MiB cap',large.bytes>16*1024*1024,large.bytes);
 check('Large export digests bounded slices without a whole Blob read',observed.denied===0&&observed.slices===Math.ceil(large.bytes/(1024*1024))&&observed.largest===1024*1024,{slices:observed.slices,largest:observed.largest});
 const bytes=await transferFile(large);await call('scene.open',{name:'large.hash',base64:bytes.toString('base64')});check('Inline HASH import accepts a file above 16 MiB',(await state()).objects.length===2);
 const inline=await page.evaluate(async()=>{const r=await frameAI.call('scene.export',{includeData:true});return {bytes:r.bytes,decodedBytes:atob(r.base64).length};});check('Inline export accepts a file above 16 MiB',inline.bytes>16*1024*1024&&inline.decodedBytes===inline.bytes,inline);
 check('No browser runtime errors',errors.length===0,errors);check('Focused completed workflows stay under 90 seconds',performance.now()-started<90000,performance.now()-started);
 completed=true;
}finally{
 const dir=new URL('./results/',import.meta.url);await mkdir(dir,{recursive:true});await writeFile(new URL('ai-workflows-acceptance.json',dir),JSON.stringify({pass:completed&&errors.length===0,checks,errors,elapsedMs:performance.now()-started,sourceSHA256:createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex')},null,2));await session.close();
}
    return finalizeCapturedScript("aiWorkflowsBrowser", _logs);
  })();
}

// Creation sanity
export async function creationSanityBrowserChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const near=(a,b)=>a?.length===b.length&&a.every((v,k)=>Number.isFinite(v)&&Math.abs(v-b[k])<1e-7);
 const observe=()=>page.evaluate(()=>({native:frameEngine.transformState&&{position:frameEngine.transformState.position,rotation:frameEngine.transformState.rotation,size:frameEngine.transformState.size},position:['px','py','pz'].map(id=>Number(document.getElementById(id).value)),rotation:['rx','ry','rz'].map(id=>Number(document.getElementById(id).value)),size:['sx','sy','sz'].map(id=>Number(document.getElementById(id).value))}));
 const measure=async(name,fn,budget=2500)=>{const at=performance.now(),v=await fn(),ms=performance.now()-at;timings.push({name,ms,budget});check(name+' bounded latency',ms<budget);return v;};
 const anchored=['square','cube','cylinder','tube'];
 const mounting=async(n,label)=>{
  if(!anchored.includes(n.type))return;
  const geometry=await page.evaluate(id=>{const n=nodes.find(n=>n.id===id),data=FrameSpline.states.get(n.id)?.data,p=Object.values(data?.vertices||{});return {min:[0,1,2].map(k=>Math.min(...p.map(v=>v[k]))),max:[0,1,2].map(k=>Math.max(...p.map(v=>v[k])))};},n.id),p=n.params;
  const min=n.type==='square'||n.type==='cube'?[0,0,0]:[-(p.diameter??p['outer diameter'])/2,0,-(p.diameter??p['outer diameter'])/2],max=n.type==='square'?[p['side 1'],p['side 2'],0]:n.type==='cube'?[p['size x'],p['size y'],p['size z']]:[-min[0],p.height,-min[2]];
  check(label+' native cage has the requested corner/bottom mounting',near(geometry.min,min)&&near(geometry.max,max),{geometry,min,max});
  const m=n.worldMatrix,point=p=>[0,1,2].map(k=>m[k]*p[0]+m[4+k]*p[1]+m[8+k]*p[2]+m[12+k]),corners=[];
  for(const x of [min[0],max[0]])for(const y of [min[1],max[1]])for(const z of [min[2],max[2]])corners.push(point([x,y,z]));
  const bounds={min:[0,1,2].map(k=>Math.min(...corners.map(p=>p[k]))),max:[0,1,2].map(k=>Math.max(...corners.map(p=>p[k])))};
  check(label+' visible native bounds agree with the anchored cage',near(n.bounds.min,bounds.min)&&near(n.bounds.max,bounds.max),{actual:n.bounds,expected:bounds});
  check(label+' native pivot remains at the authored origin',near(n.pivot.slice(9,12),[0,0,0]),n.pivot);
 };
 const splines=['spline','square','circle','polyhedron','text','helix','gear','pulley'],solids=['cube','cylinder','tube','sphere','capsule','nut','washer','bolt'];
 try{
  await call('scene.new');await call('view.set',{single:true,mode:'object',coordinates:'world',pivot:false});
  for(const view of [0,1,2,3])for(const type of [...splines,...solids]){
   await call('scene.new');await call('view.set',{index:view,single:true,mode:'object'});
   const n=await measure('API '+type+' in view '+view,()=>call('scene.create',{type,params:type==='polyhedron'?{faces:5}:type==='text'?{text:'Hg\nH'}:{}}));
   await mounting(n,'API '+type+' view '+view);
   const o=await observe(),rotation=splines.includes(type)&&view===1?[90,0,0]:splines.includes(type)&&view===3?[0,90,0]:[0,0,0];
   check(type+' view '+view+' native and displayed Position start at zero',near(o.position,[0,0,0])&&(!o.native||near(o.native.position,[0,0,0])),o);
   check(type+' view '+view+' keeps expected initial rotation',near(o.rotation,rotation)&&(!o.native||near(o.native.rotation,rotation)),o);
   check(type+' view '+view+' has finite nonnegative displayed Size',o.size.every(v=>Number.isFinite(v)&&v>=0),o);
   if(splines.includes(type)&&type!=='spline'){
    const p=[17,29,0],world=view===2?p:view===3?[0,29,-17]:[17,0,29];
    check(type+' view '+view+' keeps visible authored plane',near((await call('view.project',{id:n.hash,point:p})).screen,(await call('view.project',{point:world})).screen));
   }
  }
  // Exercise native library clicks as well as the API path, on each creation view.
  for(const view of [0,1,2,3])for(const type of ['text','polyhedron',...anchored]){
   await call('scene.new');await call('view.set',{index:view,single:true,mode:'object'});await page.locator('#tabObjects').click();
   await measure('UI '+type+' in view '+view,async()=>{await page.locator('#objectsPanel [data-type="'+type+'"]').click();await call('scene.inspect');});
   await mounting((await call('scene.inspect')).objects.find(n=>n.selected),'UI '+type+' view '+view);
   const o=await observe();check('UI '+type+' view '+view+' displays zero Position',near(o.position,[0,0,0]),o);if(view===0)check('UI '+type+' Perspective displays zero Rotation',near(o.rotation,[0,0,0]),o);
  }
  for(const [type,params]of [['polyhedron',{faces:3}],['polyhedron',{faces:7}],['text',{text:'Wide\nglyphs'}],['helix',{'start diameter':24,'end diameter':40,pitch:12,turns:2.5}],['square',{'side 1':37.25,'side 2':12.5}],['cube',{'size x':37.25,'size y':12.5,'size z':19}],['tube',{'outer diameter':42.5,'inner diameter':17.5,'angle approximation':17,height:137}],['cylinder',{diameter:42.5,'angle approximation':17,height:137}]]){
   await call('scene.new');await call('view.set',{index:0,single:true,mode:'object'});const n=await call('scene.create',{type});await call('scene.update',{id:n.hash,params});await mounting((await call('scene.inspect')).objects.find(q=>q.hash===n.hash),type+' after parameter edits');const o=await observe();check(type+' parameter edits retain zero origin and axis',near(o.position,[0,0,0])&&near(o.rotation,[0,0,0]),o);
  }
  for(const view of [0,1,2,3]){
   await call('scene.new');await call('view.set',{index:view,single:true,mode:'object'});await page.locator('#btnSpline').click();const r=await page.locator('#frame-engine-canvas').boundingBox();await page.mouse.click(r.x+r.width*.4,r.y+r.height*.4);await page.mouse.click(r.x+r.width*.6,r.y+r.height*.6);await page.keyboard.press('Escape');const s=await call('scene.inspect'),n=s.objects.find(n=>n.type==='spline');check('Freehand view '+view+' creates a native source',!!n);await call('scene.select',{ids:[n.hash],mode:'object'});const o=await observe();check('Freehand view '+view+' retains zero object origin',near(o.position,[0,0,0]),o);if(view===0)check('Freehand Perspective uses neutral rotation',near(o.rotation,[0,0,0]),o);
  }
  for(const type of ['text','polyhedron','helix',...anchored]){
   await call('scene.new');await call('view.set',{index:0,single:true,mode:'object',coordinates:'world'});const n=await call('scene.create',{type});
   const original=n.bounds,savedParametric=await call('scene.export',{includeData:true});await call('scene.open',{name:'anchored-parametric.hash',base64:savedParametric.base64});await call('scene.select',{ids:[n.hash],mode:'object'});
   const reopened=(await call('scene.inspect')).objects.find(q=>q.hash===n.hash);await mounting(reopened,type+' after parametric HASH');check(type+' parametric HASH preserves bounds without a second offset',near(reopened.bounds.min,original.min)&&near(reopened.bounds.max,original.max),{original,reopened:reopened.bounds});
   await measure(type+' native numeric move',()=>call('transform.set',{channel:'position',axis:0,value:17}));
   await measure(type+' native numeric rotation',()=>call('transform.set',{channel:'rotation',axis:0,value:23}));
   let o=await observe();check(type+' numeric transform uses the visible axis',near(o.position,[17,0,0])&&near(o.rotation,[23,0,0]),o);
   await call('edit.history',{action:'undo'});await call('edit.history',{action:'undo'});o=await observe();check(type+' Undo restores neutral creation',near(o.position,[0,0,0])&&near(o.rotation,[0,0,0]),o);
   await call('edit.history',{action:'redo'});await call('edit.history',{action:'redo'});o=await observe();check(type+' Redo restores axis transform',near(o.position,[17,0,0])&&near(o.rotation,[23,0,0]),o);
   const beforeEditable=(await call('scene.inspect')).objects.find(q=>q.hash===n.hash).bounds;
   await measure(type+' Make Editable retains axis',()=>call('scene.convert',{id:n.hash}));o=await observe();check(type+' editable retains visible transform',near(o.position,[17,0,0])&&near(o.rotation,[23,0,0]),o);
   const editable=(await call('scene.inspect')).objects.find(q=>q.hash===n.hash).bounds;check(type+' Make Editable preserves anchored world geometry',near(editable.min,beforeEditable.min)&&near(editable.max,beforeEditable.max),{beforeEditable,editable});
   const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'creation-origin.hash',base64:saved.base64});await call('scene.select',{ids:[n.hash],mode:'object'});o=await observe();check(type+' HASH retains visible transform',near(o.position,[17,0,0])&&near(o.rotation,[23,0,0]),o);
   const roundtrip=(await call('scene.inspect')).objects.find(q=>q.hash===n.hash).bounds;check(type+' editable HASH preserves anchored world geometry',near(roundtrip.min,beforeEditable.min)&&near(roundtrip.max,beforeEditable.max),{beforeEditable,roundtrip});
  }
  const frames=await call('diagnostics.frame',{frames:8});timings.push({name:'Creation changes CPU/GPU frames',...frames});check('Frame timings are finite and bounded',frames.frames.every(f=>Number.isFinite(f.cpuMs)&&Number.isFinite(f.gpuMs)&&f.cpuMs<100&&f.gpuMs<100),frames);
  await call('scene.new');return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Scene create name
export async function sceneCreateNameBrowserChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const measure=async(name,fn,budget=2500)=>{const at=performance.now(),value=await fn(),ms=performance.now()-at;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});return value;};
 const inspect=()=>call('scene.inspect'),object=async hash=>(await inspect()).objects.find(n=>n.hash===hash);
 const unchangedState=()=>page.evaluate(async()=>{const s=await frameAI.call('scene.inspect');const uRows=frameSessionHistory(22,{branchKind:1}).rows,rRows=frameSessionHistory(22,{branchKind:0}).rows;return {objects:s.objects,selection:s.selection,snapshot:snapshot(),history:{undo:uRows.map(r=>frameHostLeases.get(r.leaseId)?.uiSnapshot||null),redo:rRows.map(r=>frameHostLeases.get(r.leaseId)?.uiSnapshot||null),undoSequence:uRows.map(r=>r.leaseId),redoSequence:rRows.map(r=>r.leaseId)},document:{token:FrameAuthorData.documentToken,epoch:FrameAuthorData.epoch,generation:FrameAuthorData.generation,ready:FrameAuthorData.ready}};});
 const displayedName=(id,name)=>page.locator('#row-'+id+' .ob-name').evaluate((label,expected)=>{
   if(label.ariaLabel!==expected)return false;
   const tree=document.getElementById('obCanvas'),bounds=tree.getBoundingClientRect();
   const copy=document.createElement('canvas');copy.width=tree.width;copy.height=tree.height;
   const ctx=copy.getContext('2d',{willReadFrequently:true});
   frameDrawBrowser();
   ctx.drawImage(tree,0,0);
   const scale=tree.width/bounds.width,r=label.getBoundingClientRect();
   const px=ctx.getImageData((r.left-bounds.left)*scale,(r.top-bounds.top+2)*scale,
     Math.min(r.width,expected.length*8)*scale,12*scale).data;
   return new Set(new Uint32Array(px.buffer)).size>2;
 },name);
 const validHash=hash=>typeof hash==='string'&&/^[a-f0-9]{32}$/.test(hash);
 try{
  await call('render.stop');await call('scene.new');await call('view.set',{single:true,mode:'object'});
  const cases=[
   {type:'nut',params:{type:'high',size:'M10'},name:'Nut',auto:'high M10'},
   {type:'washer',params:{type:'DIN 9021',size:'M10'},name:'Washer',auto:'DIN 9021 M10'},
   {type:'bolt',params:{type:'DIN 912',size:'M10',length:40},name:'Bolt',auto:'DIN 912 M10*40'},
   {type:'tree',params:{type:'oak'},name:'Tree',auto:'Oak'}
  ];
  for(const c of cases){
   await call('scene.new');
   const n=await measure(c.type+' explicit label complete creation',()=>call('scene.create',{type:c.type,name:c.name,params:c.params}));
   check(c.type+' returns requested name and final parameters',n.name===c.name&&Object.entries(c.params).every(([k,v])=>n.params[k]===v),n);
   check(c.type+' has a completed native surface',!n.buildError&&n.mesh?.triangles>0,{buildError:n.buildError,mesh:n.mesh});
   check(c.type+' Object Browser displays the requested name',await displayedName(n.id,c.name));
   await measure(c.type+' creation Undo',()=>call('edit.history',{action:'undo'}));check(c.type+' creation is one Undo',(await inspect()).objects.length===0);
   await measure(c.type+' creation Redo',()=>call('edit.history',{action:'redo'}));const redone=await object(n.hash);check(c.type+' Redo restores exact name and parameters',redone?.name===c.name&&Object.entries(c.params).every(([k,v])=>redone.params[k]===v));
   const saved=await measure(c.type+' named HASH save',()=>call('scene.export',{includeData:true}));await measure(c.type+' named HASH open',()=>call('scene.open',{name:'explicit-create-name.hash',base64:saved.base64}));
   const reopened=await object(n.hash);check(c.type+' HASH preserves exact name and parameters',reopened?.name===c.name&&Object.entries(c.params).every(([k,v])=>reopened.params[k]===v));
   const automatic=await measure(c.type+' omitted name complete creation',()=>call('scene.create',{type:c.type,params:c.params}));check(c.type+' omitted name follows final parameters',automatic.name===c.auto,automatic.name);
  }
  await call('scene.new');
  const nuts=[];for(let i=0;i<3;i++)nuts.push(await measure('Repeated named Nut '+i,()=>call('scene.create',{type:'nut',name:'Nut',params:{type:'high',size:'M10'}})));
  check('Repeated names remain exact and identify distinct native objects',nuts.every(n=>n.name==='Nut'&&validHash(n.hash))&&new Set(nuts.map(n=>n.hash)).size===3,nuts.map(({name,hash})=>({name,hash})));
  await measure('Named Nut parameter update',()=>call('scene.update',{id:nuts[0].hash,params:{size:'M12'}}));const updated=await object(nuts[0].hash);check('Parameter update reaches high M12 and retains explicit Nut name',updated.name==='Nut'&&updated.params.type==='high'&&updated.params.size==='M12',updated);
  await call('scene.select',{ids:[nuts[0].hash]});await page.locator('#tabAttributes').click();
  const size=page.locator('#attrContent [data-field="size"][data-cycle]');check('Native size control starts at M12',await size.innerText()==='M12');const historyBeforeSize=await page.evaluate(()=>frameSessionHistory(2).undoDepth);
  await measure('Named Nut native size edit',async()=>{await size.press('ArrowUp');await inspect();});const edited=await object(nuts[0].hash);check('Native ArrowUp reaches high M16 and retains explicit Nut name',edited.name==='Nut'&&edited.params.type==='high'&&edited.params.size==='M16'&&await size.innerText()==='M16',edited);
  check('Native size edit adds exactly one Undo record',await page.evaluate(()=>frameSessionHistory(2).undoDepth)===historyBeforeSize+1);
  await measure('Named Nut native size Undo',()=>call('edit.history',{action:'undo'}));const sizeUndone=await object(nuts[0].hash);check('One Undo restores high M12 and its exact explicit name',sizeUndone.name==='Nut'&&sizeUndone.params.type==='high'&&sizeUndone.params.size==='M12'&&await size.innerText()==='M12',sizeUndone);
  await measure('Named Nut native size Redo',()=>call('edit.history',{action:'redo'}));const sizeRedone=await object(nuts[0].hash);check('One Redo restores high M16 and its exact explicit name',sizeRedone.name==='Nut'&&sizeRedone.params.type==='high'&&sizeRedone.params.size==='M16'&&await size.innerText()==='M16',sizeRedone);
  const auto=await call('scene.create',{type:'nut',params:{type:'high',size:'M10'}});await call('scene.update',{id:auto.hash,params:{size:'M12'}});check('Automatic hardware name continues to follow size edits',(await object(auto.hash)).name==='high M12');
  for(const name of ['Custom Nut','', 'гайка 🔩']){
   const count=(await inspect()).objects.length,n=await measure('Exact custom name '+JSON.stringify(name),()=>call('scene.create',{type:'nut',name,params:{type:'high',size:'M10'}}));check('Exact custom name preserved '+JSON.stringify(name),n.name===name&&validHash(n.hash));
   await measure('Custom name creation Undo '+JSON.stringify(name),()=>call('edit.history',{action:'undo'}));const undone=await inspect();check('One Undo removes only the custom-named creation '+JSON.stringify(name),undone.objects.length===count&&!undone.objects.some(o=>o.hash===n.hash));
   await measure('Custom name creation Redo '+JSON.stringify(name),()=>call('edit.history',{action:'redo'}));const redone=await object(n.hash);check('Redo restores exact custom name and parameters '+JSON.stringify(name),redone?.name===name&&redone.params.type==='high'&&redone.params.size==='M10'&&(await inspect()).objects.length===count+1,redone);
   const saved=await measure('Custom name HASH save '+JSON.stringify(name),()=>call('scene.export',{includeData:true}));await measure('Custom name HASH open '+JSON.stringify(name),()=>call('scene.open',{name:'custom-create-name.hash',base64:saved.base64}));const reopened=await object(n.hash);check('HASH preserves exact custom name and parameters '+JSON.stringify(name),reopened?.name===name&&reopened.params.type==='high'&&reopened.params.size==='M10',reopened);
  }
  for(const args of [{type:'nut',name:7},{type:'nut',name:null},{type:'nut',name:'Nut',params:{type:'high',size:'M999'}}]){
   const before=await unchangedState(),result=await page.evaluate(async args=>{try{return {ok:true,result:await frameAI.call('scene.create',args)};}catch(e){return {ok:false,code:e.code,message:e.message,completed:e.completed};}},args),after=await unchangedState();
   check('Invalid name or parameters return exact rejection '+JSON.stringify(args),!result.ok&&result.code==='INVALID_ARGUMENT'&&!result.completed,result);
   check('Invalid name or parameters leave semantic objects, selection, history and document unchanged '+JSON.stringify(args),JSON.stringify(after)===JSON.stringify(before));
  }
  await call('scene.new');await page.locator('#tabObjects').click();check('Native Nut menu starts with an empty scene',(await inspect()).objects.length===0);await measure('Native Nut menu creation',async()=>{await page.locator('#objectsPanel [data-type="nut"]').click();await inspect();});const menuState=await inspect(),menuNut=menuState.objects[0];check('Native menu creates one completed default Nut',menuState.objects.length===1&&validHash(menuNut?.hash)&&menuNut.type==='nut'&&menuNut.name==='regular M6'&&menuNut.params.type==='regular'&&menuNut.params.size==='M6'&&!menuNut.buildError&&menuNut.mesh?.triangles>0,menuNut);
  await call('scene.new');
  const source=await measure('Named instance source creation',()=>call('scene.create',{type:'cube',name:'Part 42 🔩'}));await page.locator('#btnInstance').click();
  const instance=(await inspect()).objects.find(n=>n.type==='instance');check('Instance toolbar copies the exact source name and reference',instance?.name===source.name&&instance.params.object===source.hash,instance);
  check('Instance name appears in the Object Browser',await displayedName(instance.id,source.name));
  await measure('Named instance Undo',()=>call('edit.history',{action:'undo'}));check('One Undo removes the named instance only',(await inspect()).objects.length===1&&!!await object(source.hash));
  await measure('Named instance Redo',()=>call('edit.history',{action:'redo'}));check('Redo restores the instance name and source',(await object(instance.hash))?.name===source.name&&(await object(instance.hash)).params.object===source.hash);
  const savedInstance=await measure('Named instance HASH export',()=>call('scene.export',{includeData:true}));await measure('Named instance HASH open',()=>call('scene.open',{name:'named-instance.hash',base64:savedInstance.base64}));check('HASH preserves the instance name and source',(await object(instance.hash))?.name===source.name&&(await object(instance.hash)).params.object===source.hash);
  for(const reference of [source.hash,(await object(source.hash)).id]){
   const n=await measure('API instance creation by '+reference,()=>call('scene.create',{type:'instance',params:{object:reference}}));check('API instance inherits exact source name and canonical hash by '+reference,n.name===source.name&&n.params.object===source.hash,n);
  }
  const aliasSource=await call('scene.create',{type:'group',name:'Unique source alias'}),aliasInstance=await call('scene.create',{type:'instance',params:{object:aliasSource.name}});check('API instance resolves a source name before inheriting it',aliasInstance.name===aliasSource.name&&aliasInstance.params.object===aliasSource.hash,aliasInstance);
  for(const name of ['Custom instance','']){const n=await call('scene.create',{type:'instance',name,params:{object:source.hash}});check('Explicit instance name is preserved '+JSON.stringify(name),n.name===name&&n.params.object===source.hash,n);}
  await call('scene.update',{id:source.hash,name:''});await call('scene.select',{ids:[source.hash]});await page.locator('#btnInstance').click();const empty=(await inspect()).objects.filter(n=>n.type==='instance'&&n.name==='');check('Toolbar inherits an empty source name exactly',empty.length===2,empty.map(n=>n.name));
  const emptyAPI=await call('scene.create',{type:'instance',params:{object:source.hash}});check('API inherits an empty source name exactly',emptyAPI.name==='');
  const labelSource=await call('scene.create',{type:'group',name:'Instance'}),labelInstance=await call('scene.create',{type:'instance',params:{object:'Instance'}});check('Source named Instance resolves before creating its namesake',labelInstance.name==='Instance'&&labelInstance.params.object===labelSource.hash,labelInstance);
  await call('scene.new');const unbound=await call('scene.create',{type:'instance'});check('An unbound instance retains the default name',unbound.name==='Instance');
  await call('scene.new');return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}

// Scene insertion
export async function sceneInsertionChecks(page){
  const checks=[],timings=[];
  const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const check=(name,value,detail)=>{assert.ok(value,name+(detail?' '+JSON.stringify(detail):''));checks.push({name,pass:true});};
  const add=async type=>{await page.locator('#tabObjects').click();await page.locator('#objectsPanel [data-type="'+type+'"]').click();};
  const project=async(hash,point)=>(await call('view.project',{id:hash,point})).screen;
  const marker=page.locator('#frame-spline-insert');
  await call('scene.new');await call('view.set',{index:0,single:true,mode:'object',shading:'solid'});
  // Observe the material bind group on the recorded native draw, including bundle draws.
  await page.evaluate(()=>{
    window.insertFrames=[];window.restoreInsertProbes=[];const recordings=new WeakMap(),bundles=new WeakMap();
    const record=(m,pipeline)=>insertFrames.push({hash:m.hashId,posed:m.posed,materials:m.materialTags.length,pipeline,cards:document.querySelectorAll('#matList .mat-card').length});
    for(const proto of [GPURenderPassEncoder.prototype,GPURenderBundleEncoder.prototype]){
      const set=proto.setBindGroup,pipe=proto.setPipeline,pipelines=new WeakMap();
      proto.setPipeline=function(p){pipelines.set(this,p);return pipe.call(this,p);};
      proto.setBindGroup=function(i,group,...args){
        if(i===1){const m=frameEngine.scene?.meshes.find(m=>m.materialBindings?.groups.get(m)?.group===group||m.shadingBindGroup===group);
          const p=pipelines.get(this),r=frameEngine.renderer;
          if(m&&p&&(p.label.startsWith('native material')||[r.pipeline,r.ortho?.pipeline,r.posed?.pipeline,r.posedOrtho?.pipeline].includes(p))){
            if(proto===GPURenderPassEncoder.prototype)record(m,p.label);
            else{if(!recordings.has(this))recordings.set(this,[]);recordings.get(this).push([m,p.label]);}}
        }
        return set.call(this,i,group,...args);
      };
      restoreInsertProbes.push(()=>{proto.setBindGroup=set;proto.setPipeline=pipe;});
    }
    const bundle=GPURenderBundleEncoder.prototype,pass=GPURenderPassEncoder.prototype,finish=bundle.finish,execute=pass.executeBundles;
    bundle.finish=function(...args){const result=finish.apply(this,args);bundles.set(result,recordings.get(this)||[]);return result;};
    pass.executeBundles=function(items){for(const b of items)for(const [m,pipeline] of bundles.get(b)||[])record(m,pipeline);return execute.call(this,items);};
    restoreInsertProbes.push(()=>{bundle.finish=finish;pass.executeBundles=execute;});
  });
  try{
    const start=performance.now();await add('car');await page.locator('#tabMaterials').click();
    await page.waitForFunction(()=>document.querySelectorAll('#matList .mat-card').length===10&&frameEngine.gizmoState?.handles.length);
    const car=await page.evaluate(()=>current().nativeHash);
    const first=await page.evaluate(hash=>insertFrames.find(f=>f.hash===hash),car);
    check('First stock car material draw precedes all ten shelf cards',first?.materials===10&&first.pipeline.startsWith('native material')&&first.cards===0,first||{frames:await page.evaluate(()=>insertFrames.slice(0,3))});
    await call('view.set',{focus:car});const handle=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move0').suggested);
    await page.mouse.move(...handle);await page.mouse.down();await page.mouse.move(handle[0]+36,handle[1],{steps:4});await page.mouse.up();
    const moved=(await call('scene.inspect')).objects.find(n=>n.hash===car);
    await page.waitForFunction(hash=>insertFrames.some(f=>f.hash===hash&&f.posed),car,{timeout:3000});
    const draws=await page.evaluate(hash=>insertFrames.filter(f=>f.hash===hash&&f.posed),car);
    check('First gizmo move changes the car frame with its original material pipeline',Math.abs(moved.worldMatrix[12])>0.001&&draws.length&&draws.every(f=>f.pipeline===first.pipeline),{matrix:moved.worldMatrix,handle,first,draws:draws.slice(-5),recent:await page.evaluate(()=>insertFrames.slice(-3))});
    const ms=performance.now()-start;timings.push({name:'Cold car insertion, shelf and first pointer move',ms,budgetMs:5000});check('Cold insertion and first move latency',ms<5000);
  }finally{await page.evaluate(()=>restoreInsertProbes.forEach(restore=>restore()));}

  await call('scene.new');await call('scene.create',{type:'render',params:{realtime:'off'}});
  await page.evaluate(()=>{
    const fetchModel=window.fetch,gate=new Promise(r=>window.releaseStock=r);window.restoreFetch=()=>{window.fetch=fetchModel;};
    window.fetch=async function(input,...args){if(String(input).includes('models/human-')){window.stockRequested=true;await gate;}return fetchModel.call(this,input,...args);};
  });
  try{
    await add('human');await page.waitForFunction(()=>window.stockRequested,null,{timeout:5000});
    await page.evaluate(()=>{window.insertView=frameEngine.renderExport('image',{download:false});releaseStock();});
    const film=await page.evaluate(()=>insertView);
    check('Camera View started during stock loading includes the completed Human',film.bytes>0&&await page.evaluate(()=>frameEngine.scene.meshes.some(m=>m.triangleCount>0)));
  }finally{await page.evaluate(()=>{releaseStock();restoreFetch();});}
  await add('tree');await add('cube');
  const updated=await call('render.export',{kind:'image',download:false});
  check('Camera exports newly evaluated objects',updated.bytes>0&&await page.evaluate(()=>frameEngine.scene.meshes.length>=3));

  await call('scene.new');const mesh=await call('mesh.create',{vertices:[-60,-40,0,60,-40,0,60,40,0,-60,40,0],indices:[0,1,2,0,2,3]});
  await call('view.set',{index:2,single:true,mode:'vertex',shading:'solid-wire',focus:mesh.hash});
  await call('scene.select',{ids:[mesh.hash],mode:'vertex',components:[]});
  for(const [name,point,bias] of [['face',[25,0,0],0],['edge',[-17,-40,0],0.7],['near-outside edge',[-17,-40,0],5],['near-inside edge',[-17,-40,0],-5]]){
    const xy=await project(mesh.hash,point);await page.mouse.move(xy[0],xy[1]+bias);await page.keyboard.down('Control');
    await marker.waitFor({state:'visible',timeout:3000});const box=await marker.boundingBox(),at=[box.x+box.width/2,box.y+box.height/2];
    check('Ctrl hover marks the actual polygon '+name,Math.hypot(at[0]-xy[0],at[1]-xy[1])<1.2);
    await page.mouse.click(xy[0],xy[1]+bias);await page.keyboard.up('Control');await marker.waitFor({state:'hidden'});
    const v=(await call('scene.inspect')).objects.find(n=>n.id===mesh.id);check('Click inserts exactly one vertex on the '+name,v.mesh.vertices===5);
    const pivot=await page.evaluate(()=>frameEngine.gizmoState?.pivot);const actual=await project(v.hash,pivot);
    check('New '+name+' vertex projects onto the preview',Math.hypot(actual[0]-at[0],actual[1]-at[1])<1.2);
    await call('edit.history',{action:'undo'});
  }
  await call('view.set',{shading:'wireframe'});
  const wfFace=await project(mesh.hash,[25,0,0]),wfEdge=await project(mesh.hash,[-17,-40,0]);
  await page.mouse.move(wfEdge[0],wfEdge[1]+5);await page.keyboard.down('Control');await marker.waitFor({state:'visible',timeout:3000});
  const wfBox=await marker.boundingBox();
  check('Wireframe Ctrl hover snaps onto the edge',Math.hypot(wfBox.x+wfBox.width/2-wfEdge[0],wfBox.y+wfBox.height/2-wfEdge[1])<1.2);
  await page.mouse.move(...wfFace);await marker.waitFor({state:'hidden',timeout:3000});
  check('Wireframe Ctrl hover hides marker inside empty face interior',true);
  await page.keyboard.up('Control');await call('view.set',{shading:'solid-wire'});
  await call('view.set',{single:false,index:2,focus:mesh.hash});const passive=await project(mesh.hash,[25,0,0]);
  await call('view.set',{index:0});await page.mouse.move(...passive);await page.keyboard.down('Control');await marker.waitFor({state:'visible'});
  const box=await marker.boundingBox();
  check('Ctrl previews the point in the passive viewport without activating it',Math.hypot(box.x+box.width/2-passive[0],box.y+box.height/2-passive[1])<1.2&&await page.evaluate(()=>frameEngine.pluginView().index===0));
  await page.keyboard.up('Control');await marker.waitFor({state:'hidden'});
  await add('cube');const added=await call('scene.inspect'),primitive=added.objects.find(n=>n.type==='cube');
  const selection=await page.evaluate(()=>({hash:current()?.nativeHash,mode:document.getElementById('frame-engine-canvas').dataset.elementMode,handles:frameEngine.gizmoState?.handles.length}));
  check('Adding a primitive from Vertex mode gives it the Object gizmo',added.selection.nativeObjects.length===1&&added.selection.nativeObjects[0]===primitive.hash&&selection.hash===primitive.hash&&selection.mode==='object'&&selection.handles>0,selection);
  await call('scene.new');const source=await call('scene.create',{type:'spline'});
  const data=await page.evaluate(()=>{
    const K=FrameSpline.K(),d=K.createSplineData(),ring=K.addSplineSequence(d,true),tail=K.addSplineSequence(d);
    const v=[[-40,-30,0],[10,-30,0],[10,30,0],[-40,30,0],[65,45,0]].map(p=>K.addSplineVertex(d,p));
    for(let i=0;i<4;i++)K.addSplineSegment(d,ring,v[i],v[(i+1)%4]);K.addSplineSegment(d,tail,v[2],v[4]);return d;
  });
  await call('spline.replace',{id:source.hash,data});
  const patch=await call('scene.create',{type:'spline_patch',inputs:[source.hash]});await call('view.set',{index:2,single:true,mode:'object',focus:source.hash});await call('scene.select',{ids:[]});
  const [x,y]=await project(source.hash,[37.5,37.5,0]);
  const pixel=await page.evaluate(()=>document.getElementById('frame-engine-canvas').clientWidth/frameEngine.renderer.width);
  const points=[-1,0,1].flatMap(dx=>[-1,0,1].map(dy=>[x+dx*pixel,y+dy*pixel]));
  for(const shading of ['solid','solid-wire','solid-isoparms','wireframe','isoparms']){
    await call('view.set',{shading});const {colors}=await call('diagnostics.pixels',{points,presentation:true});
    check('Loose patch span remains visible in '+shading,colors.some(c=>c[1]>c[0]+20&&c[2]>c[0]+30),colors);
    await page.mouse.click(x,y);const chosen=(await call('scene.inspect')).objects.filter(n=>n.selected);
    check('Click on loose span selects its patch in '+shading,chosen.length===1&&chosen[0].hash===patch.hash);await call('scene.select',{ids:[]});
  }
  const copy=await call('scene.create',{type:'instance',params:{object:patch.hash}});
  await call('transform.set',{ids:[copy.hash],channel:'position',axis:0,value:140,coordinates:'world'});
  await call('view.set',{shading:'solid',focus:copy.hash});await call('scene.select',{ids:[]});
  const copyPoint=await page.evaluate(([source,copy])=>{
    const m=frameEngine.splineOccurrenceFrame(source,copy,[frameNodeByHash(copy)]);
    return [0,1,2].map(k=>m[k]*37.5+m[k+4]*37.5+m[k+12]);
  },[source.hash,copy.hash]);
  const [cx,cy]=await project(copy.hash,copyPoint),copyPixels=await call('diagnostics.pixels',{points:points.map(([px,py])=>[cx+px-x,cy+py-y]),presentation:true});
  check('An instanced loose span is visible at its transformed position',copyPixels.colors.some(c=>c[1]>c[0]+20&&c[2]>c[0]+30),{copyPoint,cx,cy,colors:copyPixels.colors});
  await page.mouse.click(cx,cy);const picked=(await call('scene.inspect')).selection.nativeObjects;
  check('Picking an instanced loose span selects that occurrence',picked.length===1&&picked[0]===copy.hash,picked);
  return {pass:true,checks,timings};
}

// Scene control data
const {sceneControlDataBrowserChecks, sceneDataStartupDiagnostics, sceneDataStartupStatus} = (() => {
  // Focused DATA-ONLY integration gate. Uses only the actual Frame scene/API,
// native UI transactions and HASH codec. Stored source is never executed.
// No dependency install, alternate browser, software GPU, CDP/user scene,
// large fixture, publication or upload is part of this test.


const digest = data => createHash('sha256').update(data).digest('hex');
const indexHash = async () => digest(await readFile(new URL('../index.html', import.meta.url)));
const canonical = value => JSON.stringify(value, (_, v) => v && typeof v === 'object' && !Array.isArray(v) ? Object.fromEntries(Object.keys(v).sort().map(k => [k,v[k]])) : v);
const clone = value => structuredClone(value);
const id = digit => digit.repeat(32);
const R = {source:id('1'), schema:id('2'), unused:id('3'), binding:id('4')};
const O = {source:id('1'), binding:id('2'), schema:id('3'), opaque:id('4')};
const missing = id('0');
const missingRoot = id('e');
const expected = snapshot => ({epoch:snapshot.epoch, revision:snapshot.data.revision});
const byName = (data, name) => data.records.find(r => r.name === name);
const record = (key, name, kind, payload, refs = []) => ({id:key, revision:0, name, kind, refs, payload});
const sourceText = (owner, label) => `// ${label}: Ω 😀 e\u0301\r\n\t exact trailing spaces  \n` +
  `globalThis.__sceneDataExecutionSentinel += 1;\nthrow new Error("STORED SOURCE EXECUTED");\n` +
  `// import "./never-load-scene-control-module.js";\nconst literal = "${owner}";\n`;

async function decodeHash(base64) {
  const file = new Blob([Uint8Array.from(atob(base64), c => c.charCodeAt(0))]);
  const records = await FrameHash.index(file);
  const value = async key => { const r = records.get(key); return r ? FrameHash.read(file, r) : undefined; };
  const parameters = (await value(FrameHash.K.parameters) || {});
  const hashes = Array.from(await value(FrameHash.K.all) || []), objects = [];
  for (const hash of hashes) {
    const authoring = (await value(FrameHash.address(hash, 'parameters')) || {});
    objects.push({hash, authorData:authoring.authorData ?? null});
  }
  return {root:parameters.authorData ?? null, objects};
}

function openComplete({bytes, previous}) {
  const canvas = document.querySelector('#frame-engine-canvas');
  if (!canvas || document.querySelector('#app').inert || !frameEngine.idle || canvas.dataset.ready !== 'true' || canvas.dataset.operationError || !canvas.dataset.hashLoad || canvas.dataset.hashLoad === previous) return false;
  const done = JSON.parse(canvas.dataset.hashLoad);
  return done.fileBytes === bytes && Number.isFinite(done.elapsedMs);
}

async function sceneControlDataBrowserChecks(page) {
  const report = {pass:false, status:'running', startedAt:new Date().toISOString(), sourceBefore:await indexHash(), browserAssertions:0,
    checks:[], cases:[], timings:[], pageErrors:[], consoleErrors:[], pluginModuleRequests:[], authorModuleRequests:[], diagnostics:{}, cleanup:{}};
  const {checks, cases, timings, diagnostics} = report;
  const check = (name, pass, detail) => {
    checks.push({name, pass:!!pass, ...(detail === undefined ? {} : {detail})});
    report.browserAssertions++;
    assert.ok(pass, name + (detail === undefined ? '' : ': ' + canonical(detail)));
  };
  const equal = (name, actual, wanted) => check(name, canonical(actual) === canonical(wanted), canonical(actual) === canonical(wanted) ? undefined : {actual, expected:wanted});
  const restored = (label,actual,previous,additionallyReserved = []) => {
    equal(label+' restores exact live records and content revision',{version:actual.version,revision:actual.revision,records:actual.records},{version:previous.version,revision:previous.revision,records:previous.records});
    const live = new Set(actual.records.map(r => r.id));
    const wanted = [...new Set([...(previous.retired || []),...additionallyReserved])].filter(key => !live.has(key)).sort();
    equal(label+' retains the exact inactive ID reservation union',[...(actual.retired || [])].sort(),wanted);
    check(label+' reservations are unique and disjoint from live IDs',new Set(actual.retired || []).size === (actual.retired || []).length && !(actual.retired || []).some(key => live.has(key)));
  };
  const timed = async (name, budgetMs, operation) => {
    const start = performance.now();
    let completed = false;
    try { const result = await operation(); completed = true; return result; }
    finally { const ms = performance.now() - start; timings.push({name, ms, budgetMs, completed}); if (completed) check(name + ' completed-operation latency', ms < budgetMs, {ms,budgetMs}); }
  };
  const call = (name, args = {}) => timed(name, /^(scene\.(open|merge|export|duplicate)|edit\.(copy|paste|history))$/.test(name) ? 6000 : 3000,
    () => page.evaluate(([n,a]) => frameAI.call(n,a), [name,args]));
  const get = (owner = 'scene') => call('authorData.get', {owner});
  const inspect = (owner = 'scene') => call('authorData.inspect', {owner});
  const read = (owner, field) => call('fields.read', {owner,field});
  const replace = async (owner, records, version) => call('authorData.replace', {owner, records, expected:version || expected(await get(owner))});
  const state = () => call('scene.inspect');
  const history = () => page.evaluate(async () => {
    const hash = async value => Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',new TextEncoder().encode(JSON.stringify(value)))),v => v.toString(16).padStart(2,'0')).join('');
    const uRows=frameSessionHistory(22,{branchKind:1}).rows,rRows=frameSessionHistory(22,{branchKind:0}).rows;
  const uSnaps=uRows.map(r=>frameHostLeases.get(r.leaseId)?.uiSnapshot).filter(Boolean);
  const rSnaps=rRows.map(r=>frameHostLeases.get(r.leaseId)?.uiSnapshot).filter(Boolean);
  return {undo:uRows.length,redo:rRows.length,undoSHA256:await hash(uSnaps),redoSHA256:await hash(rSnaps),undoSequence:uRows.map(r=>r.leaseId),redoSequence:rRows.map(r=>r.leaseId)};
  });
  const allData = async () => { const objects = (await state()).objects; return {scene:await get(), objects:await Promise.all(objects.map(async o => ({hash:o.hash,name:o.name,visible:o.visible,authorData:await get(o.hash)}))),history:await history()}; };
  const reject = async (label, command, args, errorPattern) => {
    assert.ok(errorPattern instanceof RegExp, 'Each rejection must name its actual expected error');
    const before = await allData();
    // Catch in the actual page. A Playwright transport failure is never a
    // successful application-level rejection.
    const error = await timed(label, 3000, () => page.evaluate(async ([n,a]) => {
      try { await frameAI.call(n,a); return null; } catch (e) { return {message:e.message,code:e.code}; }
    }, [command,args]));
    check(label + ' rejects for the specified reason', !!error && typeof error.code === 'string' && errorPattern.test(error.message), {error,expected:String(errorPattern)});
    equal(label + ' preserves all native metadata, author data, epochs and Undo/Redo', await allData(), before);
  };
  const run = async (name, operation) => { const entry = {name, pass:false}; cases.push(entry); await operation(); entry.pass = true; };
  const nativeOpen = data => timed('Native file-input Open', 6000, async () => {
    const previous = await page.locator('#frame-engine-canvas').getAttribute('data-hash-load');
    await page.locator('#frameSceneFile').setInputFiles({name:'scene-control-data-fixture.hash',mimeType:'application/x-frame-hash',buffer:Buffer.from(data.base64,'base64')});
    await page.waitForFunction(openComplete, {bytes:data.bytes,previous}, {timeout:6000}); await state();
  });
  const nativeSave = () => timed('Native Save As HASH', 6000, async () => {
    // Stub only the OS file-picker/writable boundary. The native menu, command,
    // streaming HASH serializer and completion all run unchanged.
    await page.evaluate(() => {
      window.__sceneDataSave = {parts:[], closed:false, original:window.showSaveFilePicker};
      window.showSaveFilePicker = async options => ({name:options.suggestedName,createWritable:async () => ({write:async part => __sceneDataSave.parts.push(new Blob([part])),close:async () => {__sceneDataSave.closed = true;},abort:async () => {throw Error('Unexpected native HASH save abort');}})});
    });
    try {
      await page.mouse.move(400,500); await page.locator('#btnSave').hover();
      await page.getByRole('menuitem',{name:'Frame scene (.hash)',exact:true}).click();
      await page.waitForFunction(() => __sceneDataSave.closed && !document.querySelector('#app').inert, {}, {timeout:6000});
      const bytes = Buffer.from(await page.evaluate(async () => Array.from(new Uint8Array(await new Blob(__sceneDataSave.parts).arrayBuffer()))));
      check('Native Save produced bounded nonempty HASH', bytes.length > 0 && bytes.length < 2 * 1048576, {bytes:bytes.length});
      return {base64:bytes.toString('base64'),bytes:bytes.length,sha256:digest(bytes)};
    } finally { await page.evaluate(() => {window.showSaveFilePicker = __sceneDataSave.original; delete window.__sceneDataSave;}); }
  });
  let scoped = false, fixture, ownerA, ownerB, external, baseline;
  const onError = e => report.pageErrors.push(e.stack || e.message);
  const onConsole = message => {if (message.type() === 'error') report.consoleErrors.push(message.text());};
  const onRequest = request => {if (/\/plugins\/.*\.m?js(?:\?|$)/.test(request.url())) report.pluginModuleRequests.push(request.url());if(request.url().includes('never-load-scene-control-module')) report.authorModuleRequests.push(request.url());};
  page.on('pageerror',onError); page.on('console',onConsole); page.on('request',onRequest);
  try {
    diagnostics.hardware = await page.evaluate(() => {
      window.__sceneDataExecutionSentinel = 0;
      const device = frameEngine.renderer.device;
      const observed = window.__sceneDataGPU = {device,uncaptured:[],lost:null};
      observed.listener = event => observed.uncaptured.push(event.error.message);
      device.addEventListener('uncapturederror',observed.listener);
      device.lost.then(info => {observed.lost = {reason:info.reason,message:info.message};});
      device.pushErrorScope('validation');
      return device.adapterInfo ? Object.fromEntries(['vendor','architecture','device','description','isFallbackAdapter'].map(k => [k,device.adapterInfo[k]])) : null;
    }); scoped = true;
    check('Identifiable hardware WebGPU without software fallback', diagnostics.hardware && Object.values(diagnostics.hardware).some(v => typeof v === 'string' && v) && !diagnostics.hardware.isFallbackAdapter && !/swiftshader|llvmpipe|lavapipe|software/i.test(canonical(diagnostics.hardware)), diagnostics.hardware);

    await run('Blank native scene is inert and shared API is discoverable', async () => {
      await call('scene.new'); const blank = await get();
      equal('Blank scene has no author records', blank.data.records, []);
      equal('Managed runtime is available but sources require explicit descriptors', blank.runtime, 'managed');
      check('Control button is always available', await page.locator('#btnControl').count() === 1);
      const tools = await page.evaluate(() => frameAI.listTools());
      for (const name of ['authorData.get','authorData.inspect','authorData.replace','fields.list','fields.read','fields.write']) {
        const tool = tools.find(t => t.name === name); check(name + ' has one shared discoverable input schema', !!tool && tool.inputSchema?.type === 'object' && tools.filter(t => t.name === name).length === 1);
      }
      const encoded = await call('scene.export',{includeData:true});
      equal('Blank native HASH omits optional root authorData', (await page.evaluate(decodeHash,encoded.base64)).root, null);
      equal('Blank scene never evaluates stored source', await page.evaluate(() => __sceneDataExecutionSentinel), 0);
    });

    await run('Independent root/object records preserve exact source, schema and CAS', async () => {
      ownerA = await call('scene.create',{type:'group',name:'Equal label'});
      ownerB = await call('scene.create',{type:'group',name:'Equal label'});
      external = await call('scene.create',{type:'group',name:'External owner'});
      const rootRecords = [
        record(R.source,'Shared dependency','source',{language:'javascript',text:sourceText(ownerA.hash,'root')},[{kind:'record',owner:'scene',id:R.schema}]),
        record(R.schema,'Shared schema','schema',{format:'json-schema',definition:{type:'object',properties:{label:{type:'string',description:'Ω 😀 e\u0301'}},additionalProperties:false}}),
        record(R.unused,'Unrelated source','source',{language:'html',text:'<script>globalThis.__sceneDataExecutionSentinel += 100;</script>\n'}),
        record(R.binding,'Persistent owner binding','binding',{target:0},[{kind:'field',owner:ownerA.hash,field:'name'}])
      ];
      const objectRecords = [
        record(O.source,'Object source','source',{language:'javascript',text:sourceText(ownerB.hash,'object')},[{kind:'record',owner:'scene',id:R.source},{kind:'object',owner:ownerB.hash},{kind:'field',owner:ownerB.hash,field:'name'},{kind:'object',owner:external.hash}]),
        record(O.binding,'Object binding','binding',{target:0},[{kind:'field',owner:ownerB.hash,field:'visible'}]),
        record(O.schema,'Object schema','schema',{format:'json-schema',definition:{type:'boolean',description:'visible'}},[{kind:'record',owner:'scene',id:R.schema}]),
        record(O.opaque,'Retained future data','opaque',{format:'scene-control-future-fixture',version:7,data:{literal:ownerB.hash,nested:['Ω 😀',17,true,null]}},[{kind:'field',owner:ownerB.hash,field:'position'},{kind:'record',owner:'scene',id:R.unused,unresolved:true},{kind:'record',owner:'scene',id:missingRoot}])
      ];
      const rootBefore = await get();
      await replace('scene',rootRecords); await replace(ownerA.hash,objectRecords);
      await replace(ownerB.hash,[record(O.source,'Independent source','source',{language:'text',text:'Independent B Ω\n'},[{kind:'record',owner:'scene',id:R.source}])]);
      equal('Scene and object may use the same owner-scoped record ID', (await get()).data.records[0].id,(await get(ownerA.hash)).data.records[0].id);
      equal('Source text and Unicode survive creation exactly', (await get(ownerA.hash)).data.records[0].payload.text,sourceText(ownerB.hash,'object'));
      equal('Schema is declarative exact data', (await get()).data.records[1].payload,rootRecords[1].payload);
      equal('Independent B source is not aliased to A or root', (await get(ownerB.hash)).data.records[0].payload.text,'Independent B Ω\n');
      await reject('Old envelope CAS','authorData.replace',{owner:'scene',expected:expected(rootBefore),records:rootRecords},/changed|stale|revision|epoch/i);
      const current = await get(ownerA.hash), revised = clone(current.data.records); revised[0].payload.text += '// edit Ω\n'; revised[0].revision++;
      const contenders = await timed('Two queued source CAS writers',3000,() => page.evaluate(async args => Promise.all(args.map(a => frameAI.call('authorData.replace',a).then(value => ({ok:true,value}),e => ({ok:false,message:e.message,code:e.code})))),[
        {owner:ownerA.hash,expected:expected(current),records:revised},
        {owner:ownerA.hash,expected:expected(current),records:revised}
      ]));
      equal('Exactly one same-version writer wins',contenders.map(r => r.ok),[true,false]);
      check('CAS loser reports the actual version conflict',/changed|stale|revision|epoch/i.test(contenders[1].message),contenders[1]);
      equal('Winning source is retained exactly',(await get(ownerA.hash)).data.records,revised);
      await call('edit.history',{action:'undo'});
      equal('Source edit Undo restores exact records',(await get(ownerA.hash)).data.records,objectRecords);
      check('Undo creates a fresh runtime epoch',(await get(ownerA.hash)).epoch !== current.epoch);
      await reject('Pre-Undo CAS cannot write restored identical authoring','authorData.replace',{owner:ownerA.hash,expected:expected(current),records:revised},/changed|stale|revision|epoch/i);
      await reject('Malformed source payload','authorData.replace',{owner:ownerA.hash,expected:expected(await get(ownerA.hash)),records:[{...objectRecords[0],payload:{language:'javascript',text:12}}]},/text|string|source/i);
      await reject('Name-based binding owner is not canonical','authorData.replace',{owner:ownerA.hash,expected:expected(await get(ownerA.hash)),records:[record(id('5'),'Invalid field','binding',{target:0},[{kind:'field',owner:'Equal label',field:'name'}])]},/reference owner|owner/i);
      await reject('Duplicate record ID cannot partially replace envelope','authorData.replace',{owner:ownerA.hash,expected:expected(await get(ownerA.hash)),records:[objectRecords[0],objectRecords[0]]},/Duplicate author record ID/i);
      await reject('Binding must select an actual typed field target','authorData.replace',{owner:ownerA.hash,expected:expected(await get(ownerA.hash)),records:[record(id('5'),'Invalid binding','binding',{target:9},[{kind:'object',owner:ownerB.hash}])]},/typed field target/i);
      const unavailable = (await inspect(ownerA.hash)).references.find(r => r.record === O.opaque);
      equal('Unsupported future field remains explicitly unsupported',unavailable.status,'unsupported-field');
      equal('Declared opaque payload remains exact and inactive',(await get(ownerA.hash)).data.records.find(r => r.id === O.opaque).payload,objectRecords.find(r => r.id === O.opaque).payload);
      check('Stored scripts and HTML do not alter Control availability',await page.locator('#btnControl').count() === 1);
    });

    await run('DATA-ONLY read instrumentation',async () => {
      diagnostics.readObservation = await timed('Bounded source/schema/binding/field reads',3000,() => page.evaluate(async owner => {
        const observation = {pluginsBefore:framePlugins.list(),pluginsAfter:null,loadUsedCalls:0,flushCalls:0,gpuReadMaps:0,spies:[],limitations:[]};
        const restores = [];
        const wrap = (object,key,hit) => {
          try {
            const original = object?.[key]; if (typeof original !== 'function') throw Error('method not exposed');
            const replacement = function(...args){hit(args);return Reflect.apply(original,this,args);};
            object[key] = replacement; if(object[key] !== replacement) throw Error('method not replaceable');
            restores.push(() => {object[key] = original;}); observation.spies.push(key);
          } catch(error) {observation.limitations.push(key+': '+error.message);}
        };
        wrap(FramePlugins,'loadUsed',() => observation.loadUsedCalls++);
        wrap(FramePlugins,'flush',() => observation.flushCalls++);
        wrap(globalThis.GPUBuffer?.prototype,'mapAsync',args => {if(args[0] & GPUMapMode.READ) observation.gpuReadMaps++;});
        try {
          await frameAI.call('authorData.get',{owner:'scene'});
          await frameAI.call('authorData.inspect',{owner});
          await frameAI.call('fields.list',{owner});
          await frameAI.call('fields.read',{owner,field:'name'});
          observation.pluginsAfter = framePlugins.list();
          observation.sentinel = __sceneDataExecutionSentinel;
        } finally {for(const restore of restores.reverse()) restore();observation.spiesRestored = true;}
        return observation;
      },ownerA.hash));
      const observed = diagnostics.readObservation;
      equal('Data-only reads preserve loaded plugin inventory',observed.pluginsAfter,observed.pluginsBefore);
      equal('No stored source execution during reads',observed.sentinel,0);
      if(observed.spies.includes('loadUsed')) equal('Observed data-only reads do not enter plugin activation settlement',observed.loadUsedCalls,0);
      if(observed.spies.includes('flush')) equal('Observed data-only reads do not enter plugin flush',observed.flushCalls,0);
      if(observed.spies.includes('mapAsync')) equal('Observed data-only reads perform no GPU read mapping',observed.gpuReadMaps,0);
      // Missing/unreplaceable spies are reported as limits, never claimed proof.
      check('All installed observational wrappers restored',observed.spiesRestored === true);
    });

    await run('Shared fields use canonical identity, native API/UI revisions and atomic validation',async () => {
      const discovered = await call('fields.list',{owner:ownerA.hash});
      const fields = {fields:discovered.fields.filter(f => !f.field.startsWith('param:'))};
      check('Discovered parameters are read-only current observations',discovered.fields.filter(f => f.field.startsWith('param:')).every(f => f.access === 'read-only' && f.phase === 'current' && f.revision === null));
      equal('Initial shared coverage is exactly name and visible',fields.fields.map(f => f.field).sort(),['name','visible']);
      equal('Name is a string field',fields.fields.find(f => f.field === 'name').type,'string');
      equal('Visibility is a boolean field',fields.fields.find(f => f.field === 'visible').type,'boolean');
      check('Every discovered field has authoring metadata and current version',fields.fields.every(f => f.owner === ownerA.hash && f.phase === 'authoring' && f.access === 'read-write' && f.availability === 'available' && typeof f.epoch === 'string' && Number.isSafeInteger(f.revision)));
      await call('scene.select',{ids:[ownerB.hash]}); const selectionBefore = (await state()).selection;
      const a = await read(ownerA.hash,'name'), b = await read(ownerB.hash,'visible');
      const written = await call('fields.write',{writes:[{owner:ownerA.hash,field:'name',value:'Shared API name',epoch:a.epoch,revision:a.revision},{owner:ownerB.hash,field:'visible',value:false,epoch:b.epoch,revision:b.revision}]});
      equal('One native field batch returns both committed values',written.map(f => f.value),['Shared API name',false]);
      equal('Explicit field edit never changes current selection',(await state()).selection,selectionBefore);
      equal('Same-name B was not renamed',(await read(ownerB.hash,'name')).value,'Equal label');
      equal('Binding still points to exact owner after rename',(await get()).data.records.find(r => r.id === R.binding).refs[0],{kind:'field',owner:ownerA.hash,field:'name'});
      await call('edit.history',{action:'undo'});
      equal('One Undo restores the complete field batch',[(await read(ownerA.hash,'name')).value,(await read(ownerB.hash,'visible')).value],['Equal label',true]);
      const ar = await read(ownerA.hash,'name'), br = await read(ownerB.hash,'visible');
      await reject('Invalid second batch write is atomic','fields.write',{writes:[{owner:ownerA.hash,field:'name',value:'MUST NOT COMMIT',epoch:ar.epoch,revision:ar.revision},{owner:ownerB.hash,field:'visible',value:'false',epoch:br.epoch,revision:br.revision}]},/visible|boolean|type/i);
      await reject('Old field version after Undo is fenced','fields.write',{writes:[{owner:ownerA.hash,field:'name',value:'MUST NOT COMMIT',epoch:a.epoch,revision:a.revision}]},/changed|revision|epoch/i);
      await reject('Unsupported transform is truthful','fields.read',{owner:ownerA.hash,field:'position'},/Unsupported native field/i);
      await reject('Name is not an owner identity','fields.read',{owner:'Equal label',field:'name'},/canonical|owner|hash/i);
      await reject('Missing owner is truthful','fields.read',{owner:missing,field:'visible'},/owner is missing/i);
      await reject('Native scene.update uses shared name validation','scene.update',{id:ownerA.hash,name:'invalid\0name'},/native name|name/i);
      const beforeUpdate = await read(ownerA.hash,'name');
      await call('scene.update',{id:ownerA.hash,name:'Updated through scene.update',visible:false});
      const afterUpdate = await read(ownerA.hash,'name');
      equal('scene.update reaches the same native field',afterUpdate.value,'Updated through scene.update');
      check('scene.update advances the shared revision',afterUpdate.revision > beforeUpdate.revision);
      const object = (await state()).objects.find(o => o.hash === ownerA.hash);
      const beforeInvalidUIHistory = await history(),beforeInvalidUIErrors = report.pageErrors.length;
      await timed('Rejected native inline rename Enter and blur',3000,async () => {
        await page.locator('#row-'+object.id+' .ob-name').dblclick();
        const input = page.getByRole('textbox',{name:'Object name',exact:true});
        await input.evaluate(e=>{e.value='x\0y';e.dispatchEvent(new Event('input',{bubbles:true}));});await input.press('Enter');
        check('Invalid rename draft remains visible for correction',await input.isVisible());
        check('Invalid rename reports actual browser-native custom validity',await input.evaluate(element => element.validity.customError && /Invalid native name/.test(element.validationMessage)));
        diagnostics.expectedRenameRejection=await input.evaluate(element=>element.validationMessage);
        equal('Inline editor shows the exact rejection',diagnostics.expectedRenameRejection,'Invalid native name');
        equal('Rejected input leaves the engine healthy',await page.locator('#frame-engine-canvas').getAttribute('data-operation-error'),null);
        equal('Invalid Enter leaves the native name unchanged',(await read(ownerA.hash,'name')).value,afterUpdate.value);
        equal('Invalid Enter does not alter Undo/Redo',await history(),beforeInvalidUIHistory);
        await page.locator('#tabAttributes').click();
        check('Invalid blur keeps the draft available',await input.isVisible());
        equal('Invalid blur leaves the native name unchanged',(await read(ownerA.hash,'name')).value,afterUpdate.value);
        equal('Invalid blur does not alter Undo/Redo',await history(),beforeInvalidUIHistory);
        equal('Native validation events produce no uncaught page error',report.pageErrors.length,beforeInvalidUIErrors);
      });
      await timed('Native tree inline name edit',3000,async () => {
        await page.getByRole('textbox',{name:'Object name',exact:true}).fill('Native UI Ω');
        await page.getByRole('textbox',{name:'Object name',exact:true}).press('Enter');
        await page.locator('.ob-rename').waitFor({state:'detached'}); await state();
      });
      const afterUI = await read(ownerA.hash,'name');
      equal('Native inline edit reaches the same field',afterUI.value,'Native UI Ω');
      check('Native inline edit advances the same shared revision',afterUI.revision > afterUpdate.revision);
      equal('Correcting a rejected draft creates exactly one Undo entry',(await history()).undo,beforeInvalidUIHistory.undo + 1);
      equal('Corrected input leaves the engine healthy',await page.locator('#frame-engine-canvas').getAttribute('data-operation-error'),null);
      const beforeEscapeHistory = await history();
      await timed('Native inline rename Escape and later blur',3000,async () => {
        await page.locator('#row-'+object.id+' .ob-name').dblclick();
        const input=page.getByRole('textbox',{name:'Object name',exact:true});await input.fill('Cancelled rename draft');await input.press('Escape');
        await page.locator('.ob-rename').waitFor({state:'detached'});await page.locator('#tabAttributes').click();await state();
      });
      equal('Escape preserves committed native name',(await read(ownerA.hash,'name')).value,'Native UI Ω');
      equal('Escape and subsequent blur create no Undo entry',await history(),beforeEscapeHistory);
      const visibility = await read(ownerA.hash,'visible');
      await timed('Native tree visibility edit',3000,async () => {await page.locator('#row-'+object.id+' .ob-show').click();await state();});
      const visibleAfter = await read(ownerA.hash,'visible');
      equal('Native visibility UI reaches the same field',visibleAfter.value,!visibility.value);
      check('Native visibility advances shared revision',visibleAfter.revision > visibility.revision);
      equal('Renaming never rewrites source hash literals',(await get(ownerA.hash)).data.records.find(r => r.id === O.source).payload.text,sourceText(ownerB.hash,'object'));
      const longName='x'.repeat(4097)+'\u03a9',beforeLong=await read(ownerA.hash,'name');
      await call('fields.write',{writes:[{owner:ownerA.hash,field:'name',value:longName,epoch:beforeLong.epoch,revision:beforeLong.revision}]});
      equal('Long field names survive the command and session boundaries',(await read(ownerA.hash,'name')).value,longName);
      equal('The document retains the full Unicode name',(await call('scene.inspect')).objects.find(n=>n.hash===ownerA.hash).name,longName);
      await call('edit.history',{action:'undo'});
      equal('Undo restores the original name',(await read(ownerA.hash,'name')).value,beforeLong.value);
    });

    await run('Actual native Save/Open preserves all envelopes and fences identical reopen',async () => {
      baseline = {scene:(await get()).data,a:(await get(ownerA.hash)).data,b:(await get(ownerB.hash)).data};
      const oldAuthor = await get(ownerA.hash), oldField = await read(ownerA.hash,'name');
      fixture = await nativeSave(); diagnostics.fixture = {bytes:fixture.bytes,sha256:fixture.sha256};
      const decoded = await page.evaluate(decodeHash,fixture.base64);
      equal('Native HASH root stores exact source/schema/binding/revisions',decoded.root,baseline.scene);
      equal('Native HASH object stores exact source/schema/binding/opaque/revisions',decoded.objects.find(o => o.hash === ownerA.hash).authorData,baseline.a);
      equal('Native HASH independent owner stores separate data',decoded.objects.find(o => o.hash === ownerB.hash).authorData,baseline.b);
      await nativeOpen(fixture);
      equal('Reopening identical HASH preserves root data',(await get()).data,baseline.scene);
      equal('Reopening identical HASH preserves object data',(await get(ownerA.hash)).data,baseline.a);
      equal('Reopening identical HASH preserves independent object data',(await get(ownerB.hash)).data,baseline.b);
      check('Identical reopen changes document epoch',(await get(ownerA.hash)).epoch !== oldAuthor.epoch);
      await reject('Pre-Open author request cannot write identical reopened data','authorData.replace',{owner:ownerA.hash,expected:expected(oldAuthor),records:oldAuthor.data.records},/changed|revision|epoch/i);
      await reject('Pre-Open field request cannot write identical reopened data','fields.write',{writes:[{owner:ownerA.hash,field:'name',value:'STALE',epoch:oldField.epoch,revision:oldField.revision}]},/changed|revision|epoch/i);
      equal('Save/Open never executes stored source',await page.evaluate(() => __sceneDataExecutionSentinel),0);
    });

    const verifyCopy = async (label,result,rootBefore,mode,externalHash = external.hash) => {
      const candidates = await Promise.all(result.objects.map(async object => ({object,data:(await get(object.hash)).data})));
      const copiedA = candidates.find(x => byName(x.data,'Object source'));
      const copiedB = candidates.find(x => byName(x.data,'Independent source'));
      check(label+' copies both native owners',!!copiedA && !!copiedB && candidates.length === 2,candidates.map(x => x.object.hash));
      check(label+' has fresh owner namespaces',copiedA.object.hash !== ownerA.hash && copiedB.object.hash !== ownerB.hash && copiedA.object.hash !== copiedB.object.hash);
      const rootAfter = (await get()).data, priorIDs = new Set(rootBefore.records.map(r => r.id));
      const imported = rootAfter.records.filter(r => !priorIDs.has(r.id));
      const dependency = mode === 'share' ? rootAfter.records.find(r => r.id === R.source) : imported.find(r => r.name === 'Shared dependency');
      const schema = mode === 'share' ? rootAfter.records.find(r => r.id === R.schema) : imported.find(r => r.name === 'Shared schema');
      equal(label+' imports only the declared root dependency closure',imported.length,mode === 'share' ? 0 : 2);
      check(label+' resolves transitive root dependencies',!!dependency && !!schema && dependency.refs[0].id === schema.id);
      if(mode === 'import') {
        check(label+' creates fresh root resource IDs',dependency.id !== R.source && schema.id !== R.schema);
        equal(label+' imports Copy-time source exactly',dependency.payload.text,baseline.scene.records.find(r => r.id === R.source).payload.text);
      }
      const aSource = byName(copiedA.data,'Object source'), bSource = byName(copiedB.data,'Independent source');
      equal(label+' preserves owner-scoped record IDs',aSource.id,O.source);
      equal(label+' preserves exact source including old hash literal',aSource.payload.text,sourceText(ownerB.hash,'object'));
      equal(label+' maps the typed object and field references only',aSource.refs,[{kind:'record',owner:'scene',id:dependency.id},{kind:'object',owner:copiedB.object.hash},{kind:'field',owner:copiedB.object.hash,field:'name'},{kind:'object',owner:externalHash}]);
      equal(label+' keeps shared module identity shared across both copied owners',bSource.refs[0].id,dependency.id);
      equal(label+' remaps binding exact target',byName(copiedA.data,'Object binding').refs[0],{kind:'field',owner:copiedB.object.hash,field:'visible'});
      equal(label+' opaque text/hash remains unchanged',byName(copiedA.data,'Retained future data').payload,baseline.a.records.find(r => r.id === O.opaque).payload);
      const unresolved = byName(copiedA.data,'Retained future data').refs[1];
      check(label+' cannot resolve an explicitly unresolved coincident root ID',unresolved.unresolved === true && (await inspect(copiedA.object.hash)).references.find(r => r.record === O.opaque && r.index === 1).status === 'unresolved-reference');
      if(mode === 'import') {
        const formerlyMissing = byName(copiedA.data,'Retained future data').refs[2];
        check(label+' fences a formerly missing root ID from destination coincidence',formerlyMissing.id === missingRoot && formerlyMissing.unresolved === true && (await inspect(copiedA.object.hash)).references.find(r => r.record === O.opaque && r.index === 2).status === 'unresolved-reference');
      }
      return {a:copiedA.object.hash,b:copiedB.object.hash,root:rootAfter,dependency,schema};
    };

    await run('Native Duplicate shares roots; local Copy/Paste imports captured dependencies',async () => {
      const originalRoot = (await get()).data, originalA = (await get(ownerA.hash)).data, originalB = (await get(ownerB.hash)).data;
      const duplicated = await call('scene.duplicate',{ids:[ownerA.hash,ownerB.hash]});
      const copy = await verifyCopy('Duplicate',duplicated,originalRoot,'share');
      equal('Duplicate leaves root resources unchanged',(await get()).data,originalRoot);
      equal('Duplicate leaves source A unchanged',(await get(ownerA.hash)).data,originalA);
      equal('Duplicate leaves source B unchanged',(await get(ownerB.hash)).data,originalB);
      await call('edit.history',{action:'undo'});
      check('Duplicate Undo removes only new owners',!(await state()).objects.some(o => o.hash === copy.a || o.hash === copy.b));
      await call('edit.history',{action:'redo'});
      check('Duplicate Redo restores the same copied owner identity',(await state()).objects.some(o => o.hash === copy.a));
      await call('edit.history',{action:'undo'});
      await call('scene.select',{ids:[ownerA.hash,ownerB.hash]}); await call('edit.copy');
      const rootState = await get(), edited = clone(rootState.data.records); edited.find(r => r.id === R.source).payload.text += '// changed after Copy\n'; edited.find(r => r.id === R.source).revision++;
      await replace('scene',edited);
      const beforePaste = (await get()).data, local = await call('edit.paste');
      const pasted = await verifyCopy('Same-document Paste',local,beforePaste,'import');
      check('Same-document Paste uses Copy-time text rather than later live edits',pasted.dependency.payload.text !== edited.find(r => r.id === R.source).payload.text);
      equal('Same-document Paste imports only two shared root dependencies',(await get()).data.records.length,baseline.scene.records.length + 2);
    });

    await run('Copy-time dependency closure survives same-window New/Open/Paste',async () => {
      // Clipboard still owns its snapshot from before the root edit above.
      const preNew = await get(); await call('scene.new');
      check('New starts a new document epoch',(await get()).epoch !== preNew.epoch);
      equal('New clears author data',(await get()).data.records,[]);
      await reject('Pre-New request cannot mutate empty scene','authorData.replace',{owner:'scene',expected:expected(preNew),records:preNew.data.records},/changed|revision|epoch/i);
      const collision = record(R.unused,'Destination coincident resource','source',{language:'text',text:'Unrelated destination resource, never imported through unresolved refs'});
      const missingCollision = record(missingRoot,'Destination formerly-missing coincidence','source',{language:'text',text:'Different destination record with a formerly missing source ID'});
      await replace('scene',[collision,missingCollision]); const destinationRoot = (await get()).data;
      const pasted = await call('edit.paste'); const imported = await verifyCopy('Copy → New → Paste',pasted,destinationRoot,'import');
      equal('Unresolved coincident destination resource stays untouched',(await get()).data.records.find(r => r.id === R.unused),collision);
      equal('Formerly missing coincident destination resource stays untouched',(await get()).data.records.find(r => r.id === missingRoot),missingCollision);
      check('External owner absent after New stays unavailable',(await inspect(imported.a)).references.some(r => r.ref.kind === 'object' && r.ref.owner === external.hash && r.status === 'missing-owner'));
      equal('Unrelated source root resource was not imported',imported.root.records.filter(r => r.name === 'Unrelated source').length,0);
      await nativeOpen(fixture); const beforeOpenPaste = (await get()).data;
      const afterOpenPaste = await call('edit.paste');
      await verifyCopy('Copy → Open identical HASH → Paste',afterOpenPaste,beforeOpenPaste,'import');
      equal('Open/Paste retains original root source unchanged',(await get()).data.records.find(r => r.id === R.source),baseline.scene.records.find(r => r.id === R.source));
    });

    await run('Merge the same actual HASH twice creates distinct record namespaces',async () => {
      await call('scene.new');
      await page.context().route('**/scene-control-data-merge.hash',route => route.fulfill({contentType:'application/x-frame-hash',body:Buffer.from(fixture.base64,'base64')}));
      try {
        const namespaces = [];
        for(let iteration = 0;iteration < 2;iteration++) {
          const before = (await get()).data, beforeIDs = new Set(before.records.map(r => r.id));
          const result = await call('scene.merge',{url:'scene-control-data-merge.hash'});
          equal('Merge '+iteration+' imports all native roots',result.objects.length,3);
          const all = await Promise.all(result.objects.map(async object => ({object,data:(await get(object.hash)).data})));
          const a = all.find(x => byName(x.data,'Object source')), b = all.find(x => byName(x.data,'Independent source')), e = all.find(x => x.object.name === 'External owner');
          check('Merge '+iteration+' keeps independent native owners',!!a && !!b && !!e);
          const records = (await get()).data.records.filter(r => !beforeIDs.has(r.id));
          equal('Merge '+iteration+' imports every incoming root record exactly once',records.length,baseline.scene.records.length);
          const dependency = records.find(r => r.name === 'Shared dependency'), schema = records.find(r => r.name === 'Shared schema'), binding = records.find(r => r.name === 'Persistent owner binding');
          check('Merge '+iteration+' remaps root record dependency',dependency.refs[0].id === schema.id);
          equal('Merge '+iteration+' remaps root binding to its imported owner',binding.refs[0],{kind:'field',owner:a.object.hash,field:'name'});
          equal('Merge '+iteration+' remaps object targets while preserving source literal',byName(a.data,'Object source').refs,[{kind:'record',owner:'scene',id:dependency.id},{kind:'object',owner:b.object.hash},{kind:'field',owner:b.object.hash,field:'name'},{kind:'object',owner:e.object.hash}]);
          equal('Merge '+iteration+' exact object source remains untouched',byName(a.data,'Object source').payload.text,sourceText(ownerB.hash,'object'));
          equal('Merge '+iteration+' exact root source remains untouched',dependency.payload.text,baseline.scene.records.find(r => r.id === R.source).payload.text);
          namespaces.push({owners:all.map(x => x.object.hash),records:records.map(r => r.id)});
        }
        check('Repeated Merge creates disjoint object namespaces',namespaces[1].owners.every(h => !namespaces[0].owners.includes(h)));
        check('Repeated Merge creates disjoint root record namespaces',namespaces[1].records.every(h => !namespaces[0].records.includes(h)));
      } finally {await page.context().unroute('**/scene-control-data-merge.hash');report.cleanup.mergeRouteRemoved = true;}
    });

    await run('Owner and record deletion retain bindings; native Undo restores exact identity',async () => {
      await nativeOpen(fixture); const beforeDelete = await get(), fieldBefore = await read(ownerA.hash,'name');
      const shadow = await call('scene.create',{type:'group',name:fieldBefore.value});
      await call('scene.delete',{ids:[ownerA.hash]});
      equal('Owner deletion retains scene binding and all root records',(await get()).data,beforeDelete.data);
      equal('Deleted owner binding reports unavailable without name fallback',(await inspect()).references.find(r => r.record === R.binding).status,'missing-owner');
      equal('Same-name shadow remains independent',(await read(shadow.hash,'name')).value,fieldBefore.value);
      await reject('Deleted owner cannot be read as another same-name owner','fields.read',{owner:ownerA.hash,field:'name'},/owner is missing/i);
      await call('edit.history',{action:'undo'});
      equal('Owner Delete Undo restores exact native hash',(await read(ownerA.hash,'name')).owner,ownerA.hash);
      equal('Owner Delete Undo restores binding resolution',(await inspect()).references.find(r => r.record === R.binding).status,'available');
      restored('Owner Delete Undo',(await get(ownerA.hash)).data,baseline.a);
      await reject('Old pre-delete field request is fenced after Undo','fields.write',{writes:[{owner:ownerA.hash,field:'name',value:'STALE',epoch:fieldBefore.epoch,revision:fieldBefore.revision}]},/changed|revision|epoch/i);
      const beforeRecordDelete = await get(), objectBefore = (await get(ownerA.hash)).data;
      await replace('scene',beforeRecordDelete.data.records.filter(r => r.id !== R.source));
      equal('Record deletion leaves dependent object record untouched',(await get(ownerA.hash)).data,objectBefore);
      equal('Deleted root resource reports missing-record',(await inspect(ownerA.hash)).references.find(r => r.record === O.source && r.index === 0).status,'missing-record');
      await call('edit.history',{action:'undo'});
      restored('Record Delete Undo',(await get()).data,beforeRecordDelete.data,[R.source]);
      equal('Record Delete Undo restores dependent reference',(await inspect(ownerA.hash)).references.find(r => r.record === O.source && r.index === 0).status,'available');
      check('Record Delete Undo rotates runtime epoch',(await get()).epoch !== beforeRecordDelete.epoch);
      await reject('Pre-record-delete request is stale after identical Undo','authorData.replace',{owner:'scene',expected:expected(beforeRecordDelete),records:beforeRecordDelete.data.records},/changed|revision|epoch/i);
      equal('Native lifecycle never executed authored code',await page.evaluate(() => __sceneDataExecutionSentinel),0);
      equal('No author-program import request was made',report.authorModuleRequests,[]);
      check('Control remains available without source execution',await page.locator('#btnControl').count() === 1);
    });

    await run('Undo creation reserves root/object IDs across branch edits and native HASH',async () => {
      await nativeOpen(fixture);
      for(const [label,targetOwner,temporaryID,dependencyID] of [
        ['Scene root','scene',id('a'),id('c')],
        ['Object owner',ownerA.hash,id('b'),id('d')]
      ]) {
        const observer = await get(ownerB.hash);
        const dependency = record(dependencyID,label+' reservation observer','opaque',{format:'reservation-fixture',version:1,data:{text:'Retain this dependency when its source disappears'}},[{kind:'record',owner:targetOwner,id:temporaryID}]);
        await replace(ownerB.hash,[...observer.data.records,dependency]);
        equal(label+' observer is initially unavailable',(await inspect(ownerB.hash)).references.find(r => r.record === dependencyID).status,'missing-record');
        const beforeCreation = await get(targetOwner);
        const temporary = record(temporaryID,label+' original identity','source',{language:'text',text:'Original identity Ω 😀\n'});
        await replace(targetOwner,[...beforeCreation.data.records,temporary]);
        const created = await get(targetOwner);
        equal(label+' observer resolves the actual newly created record',(await inspect(ownerB.hash)).references.find(r => r.record === dependencyID).status,'available');
        await call('edit.history',{action:'undo'});
        const undone = await get(targetOwner);
        restored(label+' creation Undo',undone.data,beforeCreation.data,[temporaryID]);
        check(label+' creation Undo changes document epoch',undone.epoch !== created.epoch);
        equal(label+' observer remains retained and unavailable',(await inspect(ownerB.hash)).references.find(r => r.record === dependencyID).status,'missing-record');
        const impostor = {...temporary,name:'Unrelated attempted reuse',payload:{language:'text',text:'Must never capture the retained dependency'}};
        await reject(label+' branch cannot reuse retired identity','authorData.replace',{owner:targetOwner,expected:expected(undone),records:[...undone.data.records,impostor]},/retired|reserved|fresh ID|reus/i);
        await call('edit.history',{action:'redo'});
        const redone = await get(targetOwner);
        restored(label+' creation Redo',redone.data,created.data,[temporaryID]);
        equal(label+' Redo restores exact original record',redone.data.records.find(r => r.id === temporaryID),temporary);
        equal(label+' Redo restores retained dependency resolution',(await inspect(ownerB.hash)).references.find(r => r.record === dependencyID).status,'available');
        await call('edit.history',{action:'undo'});
        const saveState = await get(targetOwner), saved = await nativeSave(), decoded = await page.evaluate(decodeHash,saved.base64);
        equal(label+' post-Undo HASH persists exact live records and reservations',targetOwner === 'scene' ? decoded.root : decoded.objects.find(o => o.hash === targetOwner).authorData,saveState.data);
        await nativeOpen(saved);
        const reopened = await get(targetOwner);
        equal(label+' Open preserves the saved reservation envelope exactly',reopened.data,saveState.data);
        check(label+' Open gives saved reservations a fresh runtime epoch',reopened.epoch !== saveState.epoch);
        await reject(label+' saved retired identity cannot be reused after Open','authorData.replace',{owner:targetOwner,expected:expected(reopened),records:[...reopened.data.records,impostor]},/retired|reserved|fresh ID|reus/i);
        equal(label+' saved unresolved dependency remains unavailable',(await inspect(ownerB.hash)).references.find(r => r.record === dependencyID).status,'missing-record');
      }
      const prior = await get();await call('scene.new');
      check('New is a distinct document lifetime',(await get()).epoch !== prior.epoch);
      equal('New does not carry an old document reservation ledger',(await get()).data.retired || [],[]);
      const fresh = record(id('a'),'New document identity','source',{language:'text',text:'A new document can independently allocate this scene-local ID'});
      await replace('scene',[fresh]);
      equal('Fresh document allocates its independent owner-scoped identity',(await get()).data.records,[fresh]);
    });
    diagnostics.nativeBoundaries = await sceneControlNativeBoundaries(page,{run,check,equal,timed,nativeSave,nativeOpen});
    report.status = 'completed';
    report.qualification = 'Focused DATA-ONLY browser cases only. Docs source/API suites remain separately authoritative. No Atomic, transforms, execution runtime, PWA, stress, live deployment or universal field claim.';
  } catch(error) {
    report.error = {message:error.message,stack:error.stack}; report.status = 'failed';
  } finally {
    if(scoped) {
      try {
        diagnostics.gpu = await page.evaluate(async () => {
          const observed = __sceneDataGPU; await observed.device.queue.onSubmittedWorkDone();
          const validation = (await observed.device.popErrorScope())?.message || null;
          observed.device.removeEventListener('uncapturederror',observed.listener);
          return {validation,uncaptured:observed.uncaptured,lost:observed.lost,changed:observed.device !== frameEngine.renderer.device};
        });
        report.cleanup.gpuScopePopped = true;
      } catch(error) {report.cleanup.gpuFinalizationError = error.message;report.pass = false;}
    }
    try {
      diagnostics.sourceExecutionSentinel = await page.evaluate(() => window.__sceneDataExecutionSentinel);
      checks.push({name:'Stored source execution sentinel remains zero at teardown',pass:diagnostics.sourceExecutionSentinel === 0,detail:diagnostics.sourceExecutionSentinel});report.browserAssertions++;
    } catch(error) {report.cleanup.sentinelReadError = error.message;}
    if(scoped && diagnostics.gpu) {
      const gpuClean = !diagnostics.gpu.validation && !diagnostics.gpu.uncaptured.length && !diagnostics.gpu.lost && !diagnostics.gpu.changed;
      checks.push({name:'No GPU validation/uncaptured error, device loss or replacement',pass:gpuClean,detail:diagnostics.gpu});report.browserAssertions++;
    }
    checks.push({name:'No uncaught page errors',pass:report.pageErrors.length === 0,detail:report.pageErrors});report.browserAssertions++;
    checks.push({name:'No browser console errors',pass:report.consoleErrors.length === 0,detail:report.consoleErrors});report.browserAssertions++;
    report.sourceAfter = await indexHash();
    report.sourceUnchanged = report.sourceAfter === report.sourceBefore;
    if(!report.sourceUnchanged) {report.pass = false;report.status = 'failed';report.sourceError = 'Runtime source changed while this gate was running';}
    page.off('pageerror',onError);page.off('console',onConsole);page.off('request',onRequest);report.cleanup.pageObserversRemoved = true;
    report.finishedAt = new Date().toISOString();
    report.pass = report.status === 'completed' && report.sourceUnchanged && !report.cleanup.gpuFinalizationError && cases.every(c => c.pass) && checks.every(c => c.pass);
    if(!report.pass && report.status === 'completed') report.status = 'failed';
  }
  return report;
}

async function sceneDataStartupDiagnostics(page) {
  if(!page)return null;
  try {return await page.evaluate(() => {const canvas=document.querySelector('#frame-engine-canvas');return {url:location.href,canvasPresent:!!canvas,dataset:canvas?{...canvas.dataset}:null};});}
  catch(error){return {readError:{name:error.name,message:error.message,stack:error.stack}};}
}
function sceneDataStartupStatus({session,diagnostics,startupErrors}) {
  if(startupErrors.length)return 'failed';
  const dataset=diagnostics?.dataset;
  if(dataset?.ready==='error')return ['WebGPU is unavailable in this browser.','No WebGPU adapter found.'].includes(dataset.operationError)?'blocked':'failed';
  return session?'failed':'blocked';
}
  return {sceneControlDataBrowserChecks, sceneDataStartupDiagnostics, sceneDataStartupStatus};
})();
export {sceneControlDataBrowserChecks, sceneDataStartupDiagnostics, sceneDataStartupStatus};

// Scene control panel
export async function sceneControlPanelBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const report={pass:false,checks:[],errors:[]},check=(name,value)=>{assert.ok(value,name);report.checks.push(name);};
const sources=async()=>Object.fromEntries(await Promise.all(['index.html','frame-sw.js','scenes/crystals.hash'].map(async p=>[p,createHash('sha256').update(await readFile(new URL('../'+p,import.meta.url))).digest('hex')])));
const before=await sources();let session;
try{
 session=await launch({headless:true});const {page}=session;await ready(page);page.on('pageerror',e=>report.errors.push(e.message));
 check('Control icon always visible; Help toolbar button removed',await page.locator('#btnControl').isVisible()&&await page.locator('#btnHelp').count()===0);
 await page.waitForFunction(()=>document.title==='Frame - scene.hash');check('Application title identifies the current empty document',await page.title()==='Frame - scene.hash');
 await page.evaluate(async()=>{
  const a=await frameAI.call('authorData.get',{owner:'scene'}),source='d1'.repeat(16),program='d2'.repeat(16);
  await frameAI.call('authorData.replace',{owner:'scene',expected:{epoch:a.epoch,revision:a.data.revision},records:[{id:source,revision:0,name:'Background code',kind:'source',refs:[],payload:{language:'javascript',text:'globalThis.__controlBackground={dom:!!document.body,core:frameCore.engine===frameEngine,internals:typeof definitions==="object"};'}},{id:program,revision:0,name:'Background program',kind:'opaque',refs:[{kind:'record',owner:'scene',id:source}],payload:{format:'frame.scene-control',version:1,data:{source:0,start:'ready',context:'main'}}}]});
 });
 await page.waitForFunction(()=>window.__controlBackground);check('Arbitrary source can directly access DOM and application internals',await page.evaluate(()=>Object.values(__controlBackground).every(Boolean)));
 const popupPromise=page.waitForEvent('popup');await page.locator('#btnControl').click();let popup=await popupPromise;await popup.waitForLoadState();
 check('Blank Control explains Scene Control and AI assistant',await popup.locator('#frame-control-empty').isVisible()&&(await popup.locator('#frame-control-empty').textContent()).includes('Tell your AI assistant'));
 check('Programs without panel content retain the instruction',await page.evaluate(()=>framePrograms.status().instances.some(i=>i.state==='running')&&frameControl.inspect().panels===0));
 await page.evaluate(()=>{window.__unregisterControl=frameControl.register(({root,document})=>{const p=document.createElement('p');p.id='custom-panel';p.textContent='Arbitrary DOM';root.append(p);return ()=>window.__panelCleaned=(window.__panelCleaned||0)+1;});});
 check('Ordinary main JS can register arbitrary DOM',await popup.locator('#custom-panel').textContent()==='Arbitrary DOM');
 check('Registered content hides instructions',await popup.locator('#frame-control-empty').isHidden());
 await page.evaluate(()=>__unregisterControl());
 check('Unregister cleans content and restores instructions',await popup.locator('#custom-panel').count()===0&&await popup.locator('#frame-control-empty').isVisible()&&await page.evaluate(()=>__panelCleaned===1));
 await popup.close();
 check('Window size preferences are saved',await page.evaluate(()=>!!FrameValue.fromStorage(localStorage.getItem('frame-control-window-v1'))?.width));
 // Open actual on-disk HASH through native startup, including scene code autostart.
 await page.goto(session.url+'/index.html?scene=scenes/crystals.hash');await ready(page);
 await page.evaluate(()=>{window.__controlGPU={device:frameEngine.renderer.device,errors:[],lost:null};__controlGPU.device.pushErrorScope('validation');__controlGPU.device.addEventListener('uncapturederror',e=>__controlGPU.errors.push(e.error.message));__controlGPU.device.lost.then(e=>__controlGPU.lost=e.message);});
 await page.waitForFunction(()=>framePrograms.status().instances.some(i=>i.state==='running')&&frameControl.inspect().panels===1);
 check('HASH restores executable program without opening a popup',await page.evaluate(()=>frameControl.inspect().panels===1&&!frameControl.inspect().open));
 const [crystalPopup]=await Promise.all([page.waitForEvent('popup'),page.locator('#btnControl').click()]);popup=crystalPopup;await popup.waitForLoadState();
 check('Crystal panel restored from HASH',await popup.locator('h1').textContent()==='Crystal studio'&&await popup.locator('[data-crystal]').count()===4);
 check('AI API can inspect the actual Control window',await page.evaluate(async()=>{const p=await frameAI.call('programs.panel',{action:'inspect'});return p.open&&p.panels===1;}));
 const initial=await page.evaluate(()=>frameAI.call('scene.inspect'));check('Fixture contains a real Diamond Atomic object',initial.objects.some(o=>o.name==='Diamond'&&o.type==='atomic'));
 await popup.locator('[data-crystal-cells]').fill('2');
 for(const [name,count]of [['Silicon',64],['Copper',32],['Iron',16]]){
  await popup.locator('[data-crystal="'+name+'"]').click();await popup.getByRole('status').filter({hasText:name+' · '+count+' atoms'}).waitFor();
  const objects=await page.evaluate(()=>frameAI.call('scene.inspect')),object=objects.objects.find(o=>o.name===name);check(name+' button creates native Atomic object',!!object);
  const state=await page.evaluate(id=>frameAI.call('plugins.command',{id,operation:'status'}),object.hash);check(name+' has expected lattice atom count',state.atoms===count||state.count===count);
 }
 await popup.reload();await popup.waitForLoadState();await popup.locator('h1').waitFor();check('Control popup Reload remounts saved interface',await popup.locator('[data-crystal]').count()===4);
 await popup.screenshot({path:new URL('../work/scene-control/crystals-panel.png',import.meta.url).pathname.replace(/^\/([A-Z]:)/,'$1')});
 await page.screenshot({path:new URL('../work/scene-control/crystals-scene.png',import.meta.url).pathname.replace(/^\/([A-Z]:)/,'$1')});
 const saved=await page.evaluate(()=>frameAI.call('scene.export',{includeData:true}));await page.evaluate(s=>frameAI.call('scene.open',{name:'crystals-roundtrip.hash',base64:s.base64}),saved);
 await popup.locator('h1').waitFor();check('Save/Open remounts one panel in the same open window',await popup.locator('[data-crystal]').count()===4&&await page.evaluate(()=>frameControl.inspect().panels===1));
 await page.evaluate(()=>{frameControl.register(({root})=>{root.textContent='Unmanaged panel';});});
 await page.evaluate(()=>frameAI.call('scene.new'));await popup.locator('#frame-control-empty').waitFor();check('New scene removes managed and directly registered panels and restores instructions',await popup.locator('[data-crystal]').count()===0&&await page.evaluate(()=>frameControl.inspect().panels===0));
 const gpu=await page.evaluate(async()=>{const d=__controlGPU.device;await d.queue.onSubmittedWorkDone();return {hardware:Object.fromEntries(['vendor','architecture','isFallbackAdapter'].map(k=>[k,d.adapterInfo[k]])),validation:(await d.popErrorScope())?.message||null,uncaptured:__controlGPU.errors,lost:__controlGPU.lost,replaced:d!==frameEngine.renderer.device};});report.gpu=gpu;check('Hardware WebGPU',gpu.hardware.vendor==='nvidia'&&!gpu.hardware.isFallbackAdapter);check('No GPU errors or device replacement',!gpu.validation&&!gpu.uncaptured.length&&!gpu.lost&&!gpu.replaced);check('No uncaught browser errors',report.errors.length===0);
 // The progress page and catalogue were explicitly removed from the shipped app.
 report.retiredChecks=[{name:'Progress scene catalogue links and downloads',reason:'Removed app resources',commits:['a08278b','c596da2']}];
 await page.screenshot({path:new URL('../work/scene-control/control-after-new.png',import.meta.url).pathname.replace(/^\/([A-Z]:)/,'$1')});
 report.pass=true;
}catch(error){report.error=error.stack;}finally{
 await session?.close();report.sources=before;report.sourceUnchanged=JSON.stringify(before)===JSON.stringify(await sources());if(!report.sourceUnchanged)report.pass=false;
 await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/scene-control-panel-browser.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify(report,null,2));if(!report.pass)process.exitCode=1;
}
    return finalizeCapturedScript("sceneControlPanelBrowser", _logs, _exitCode);
  })();
}

// Scene control surfaces
export async function sceneControlSurfacesBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Focused regression: unified Scene Control multi-overlay & multi-window surfaces,
// chromeless opaque placement, resize/anchor stability, live overlay<->window switching,
// shared-realm closures across popups, and programs.surfaces / programs.panel AI API.

const report = {pass: false, checks: [], errors: [], timings: []};
const check = (name, value, detail) => {
  assert.ok(value, name + (detail === undefined ? '' : ': ' + JSON.stringify(detail)));
  report.checks.push({name, pass: true});
};

const indexHash = async () => createHash('sha256').update(await readFile(new URL('../index.html', import.meta.url))).digest('hex');
const beforeHash = await indexHash();
let session;
try {
  session = await launch({headless: true});
  const {page, context} = session;
  context.on('page', p => p.on('pageerror', e => report.errors.push(e.message)));
  page.on('pageerror', e => report.errors.push(e.message));
  await page.setViewportSize({width: 1280, height: 720});
  await ready(page);

  const desc = await page.evaluate(() => frameAI.call('programs.describe'));
  check('programs.describe advertises multi-overlay, multi-window and fullscreen surfaces',
    desc.capabilities?.surfaces === true &&
    desc.capabilities?.multipleOverlays === true &&
    desc.capabilities?.multipleWindows === true &&
    desc.capabilities?.fullscreen === true,
    desc.capabilities);

  // Install a start:ready Scene Control program mounting 2 chromeless opaque overlays
  // with buttons inside the overlay that open multiple external windows sharing one closure.
  const t0 = performance.now();
  await page.evaluate(async () => {
    const a = await frameAI.call('authorData.get', {owner: 'scene'});
    const srcId = 'e1'.repeat(16), progId = 'e2'.repeat(16);
    const code = `
export function activate(ctx) {
  const shared = { count: 0, spawned: [] };
  globalThis.__scSurfaceShared = shared;

  const spawnExternal = (id, title) => {
    const h = ctx.control.register(({ document, root, surface }) => {
      const box = document.createElement('div');
      box.style.cssText = 'padding:12px';
      const heading = document.createElement('h2');
      heading.textContent = title;
      const btn = document.createElement('button');
      btn.dataset.bump = id;
      btn.textContent = 'Bump';
      btn.onclick = async () => {
        shared.count++;
        const out = globalThis.__scHudCounter;
        if (out) out.textContent = 'count:' + shared.count;
        await ctx.call('scene.create', { type: 'cube', name: 'From_' + id });
      };
      box.append(heading, btn);
      root.append(box);
    }, { id, mode: 'window', title, width: 340, height: 260, background: '#1b1d22' });
    shared.spawned.push(h);
    return h;
  };

  ctx.control.register(({ document, root }) => {
    const wrap = document.createElement('div');
    wrap.style.cssText = 'padding:8px';
    const counter = document.createElement('span');
    counter.id = 'hud-counter';
    counter.textContent = 'count:0';
    globalThis.__scHudCounter = counter;
    const b1 = document.createElement('button');
    b1.id = 'btn-open-win-1';
    b1.textContent = 'Open Win 1';
    b1.onclick = () => spawnExternal('ext-1', 'External Tool 1');
    const b2 = document.createElement('button');
    b2.id = 'btn-open-win-2';
    b2.textContent = 'Open Win 2';
    b2.onclick = () => spawnExternal('ext-2', 'External Tool 2');
    wrap.append(counter, b1, b2);
    root.append(wrap);
  }, {
    id: 'hud-tl',
    mode: 'overlay',
    anchor: 'top-left',
    x: 16,
    y: 16,
    width: 240,
    height: 100,
    background: '#181a1f',
    zIndex: 60
  });

  ctx.control.register(({ document, root }) => {
    const badge = document.createElement('div');
    badge.id = 'hud-br-label';
    badge.textContent = 'Bottom Right HUD';
    badge.onpointerdown = async () => {
      try {
        const owner = await ctx.call('scene.create', {type:'group', name:'Overlay input'});
        badge.dataset.result = owner.name;
      } catch (e) { badge.dataset.result = e.message; }
    };
    const range=document.createElement('input');
    range.type='range';
    range.id='release-pose';
    const live=x=>ctx.call('transform.setLiveBatch',{coordinates:'local',items:[{
      id:range.dataset.joint,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,x,0,0,1]}]});
    range.oninput=()=>{range.job=live(38)};
    range.onchange=()=>{
      range.job=(async()=>{
        await live(0);
        await frameEngine.draw(false);
        await ctx.call('transform.apply',{ids:[range.dataset.joint],coordinates:'world',position:[38,0,0]});
      })();
    };
    root.append(badge,range);
  }, {
    id: 'hud-br',
    mode: 'overlay',
    anchor: 'bottom-right',
    right: 20,
    bottom: 20,
    width: 200,
    height: 80,
    background: '#221c28',
    zIndex: 80
  });
}`;
    await frameAI.call('authorData.replace', {
      owner: 'scene',
      expected: {epoch: a.epoch, revision: a.data.revision},
      records: [
        {id: srcId, revision: 0, name: 'Multi surface source', kind: 'source', refs: [], payload: {language: 'javascript', text: code}},
        {id: progId, revision: 0, name: 'Multi surface program', kind: 'opaque', refs: [{kind: 'record', owner: 'scene', id: srcId}], payload: {format: 'frame.scene-control', version: 1, data: {source: 0, start: 'ready', context: 'main'}}},
      ],
    });
  });

  await page.locator('[data-surface-id="hud-tl"] #btn-open-win-1').waitFor();
  await page.locator('[data-surface-id="hud-br"] #hud-br-label').waitFor();
  report.timings.push({name: 'Mount dual Scene Control overlays', ms: performance.now() - t0, budget: 3000});

  // Verify chromeless opaque overlays positioned strictly inside #frame-views
  const layout1 = await page.evaluate(() => {
    const views = document.getElementById('frame-views').getBoundingClientRect();
    const tl = document.querySelector('[data-surface-id="hud-tl"]');
    const br = document.querySelector('[data-surface-id="hud-br"]');
    const tlStyle = getComputedStyle(tl), brStyle = getComputedStyle(br);
    const tlR = tl.getBoundingClientRect(), brR = br.getBoundingClientRect();
    return {
      views: {w: views.width, h: views.height},
      tl: {x: Math.round(tlR.left - views.left), y: Math.round(tlR.top - views.top), w: Math.round(tlR.width), h: Math.round(tlR.height), pad: tlStyle.padding, bg: tlStyle.backgroundColor, z: tlStyle.zIndex},
      br: {x: Math.round(brR.left - views.left), y: Math.round(brR.top - views.top), w: Math.round(brR.width), h: Math.round(brR.height), pad: brStyle.padding, bg: brStyle.backgroundColor, z: brStyle.zIndex},
      defaultButtons: document.querySelectorAll('#frame-control-overlays .frame-control-collapse').length,
    };
  });
  check('Top-left overlay is chromeless, opaque, and positioned at (16, 16, 240x100)',
    layout1.tl.x === 16 && layout1.tl.y === 16 && layout1.tl.w === 240 && layout1.tl.h === 100 &&
    layout1.tl.pad === '0px' && layout1.tl.bg === 'rgb(24, 26, 31)' && layout1.tl.z === '60' && layout1.defaultButtons === 0,
    layout1);
  check('Bottom-right overlay anchors 20px inside viewport bounds (never overlaps sidebar)',
    Math.abs(layout1.br.x - (Math.round(layout1.views.w) - 200 - 20)) <= 1 &&
    Math.abs(layout1.br.y - (Math.round(layout1.views.h) - 80 - 20)) <= 1 &&
    layout1.br.w === 200 && layout1.br.h === 80 && layout1.br.z === '80',
    layout1);

  const release = await page.evaluate(async()=>{
    const range=document.querySelector('#release-pose');
    const {hash}=await frameAI.call('scene.create',{type:'cube',name:'Release joint'});
    range.dataset.joint=hash;
    const fire=type=>range.dispatchEvent(new Event(type,{bubbles:true}));
    const position=()=>frameEngine.pluginLocal(hash)[12];
    await frameAI.call('edit.history',{action:'clear'});
    fire('pointerdown');fire('input');await range.job;
    await frameEngine.draw();
    const before=position(),submitted=[],queue=GPUQueue.prototype,canvas=GPUCanvasContext.prototype;
    const submit=queue.submit,acquire=canvas.getCurrentTexture;
    let active=false;
    try{
      canvas.getCurrentTexture=function(){
        if(this===frameEngine.renderer.context)active=true;
        return acquire.call(this);
      };
      queue.submit=function(buffers){
        const result=submit.call(this,buffers);
        if(active){submitted.push(position());active=false;}
        return result;
      };
      fire('pointerup');fire('change');await range.job;
      // A range settles on a posted task. A pair of animation frames need
      // not straddle that task, so wait for the actual presentation.
      await new Promise((resolve,reject)=>{
        const timer=setTimeout(()=>reject(Error('Range never presented after release')),10000);
        const inspect=()=>{
          if(!submitted.length){requestAnimationFrame(inspect);return;}
          clearTimeout(timer);resolve();
        };
        inspect();
      });
    }finally{
      queue.submit=submit;canvas.getCurrentTexture=acquire;
    }
    const after=position(),{undoDepth}=await frameAI.call('edit.history',{action:'status'});
    await frameAI.call('edit.history',{action:'undo'});const undone=position();
    await frameAI.call('edit.history',{action:'redo'});
    return {before,after,submitted,undoDepth,undone,redone:position()};
  });
  check('No temporary joint pose reaches a canvas between two direct release commands',
    release.before===38&&release.after===38&&release.submitted.length&&release.submitted.every(x=>x===38),release);
  check('Release is one reversible edit',release.undoDepth===1&&release.undone===0&&release.redone===38,release);

  const badge = page.locator('#hud-br-label');
  await badge.hover();
  await page.mouse.down();
  try {
    await page.waitForFunction(() => document.getElementById('hud-br-label')?.dataset.result);
    const result = await badge.getAttribute('data-result');
    check('An overlay can edit the scene while its own pointer is down', result === 'Overlay input', result);
  } finally { await page.mouse.up(); }

  // Resize viewport -> bottom-right overlay re-anchors automatically
  await page.setViewportSize({width: 1440, height: 900});
  await page.waitForFunction(() => {
    const views = document.getElementById('frame-views').getBoundingClientRect();
    const br = document.querySelector('[data-surface-id="hud-br"]').getBoundingClientRect();
    return Math.abs((br.right - views.left) - (views.width - 20)) <= 2 && Math.abs((br.bottom - views.top) - (views.height - 20)) <= 2;
  });
  check('Bottom-right overlay stays anchored after viewport resize', true);

  // Click buttons INSIDE overlay to spawn TWO concurrent external popup windows sharing live closure
  const [win1] = await Promise.all([page.waitForEvent('popup'), page.locator('#btn-open-win-1').click()]);
  await win1.locator('[data-bump="ext-1"]').waitFor();
  check('Overlay button opens external window 1 with custom title and zero default padding',
    (await win1.title()) === 'External Tool 1' &&
    (await win1.evaluate(() => getComputedStyle(document.body).padding)) === '0px');

  const [win2] = await Promise.all([page.waitForEvent('popup'), page.locator('#btn-open-win-2').click()]);
  await win2.locator('[data-bump="ext-2"]').waitFor();
  check('Overlay button opens second concurrent external window', (await win2.title()) === 'External Tool 2');

  // Click inside external window 1 -> mutates shared closure visible in main overlay AND calls ctx.call('scene.create')
  await win1.locator('[data-bump="ext-1"]').click();
  await page.waitForFunction(() => document.getElementById('hud-counter')?.textContent === 'count:1');
  await page.waitForFunction(async () => (await frameAI.call('scene.inspect')).objects.some(o => o.name === 'From_ext-1'));
  check('External window shares live JS closure with inline overlay and drives Frame AI API', true);

  // AI API programs.surfaces: list, reposition, hide/show, mode switch overlay <-> window, validation
  const listed = await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'list'}));
  check('programs.surfaces lists all 4 active surfaces (2 overlays + 2 external windows)',
    listed.surfaces.length === 4 &&
    listed.surfaces.filter(s => s.mode === 'overlay').length === 2 &&
    listed.surfaces.filter(s => s.mode === 'window' && s.open).length === 2,
    listed);

  await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'update', id: 'hud-tl', anchor: 'top-right', right: 14, y: 14, width: 260}));
  const moved = await page.evaluate(() => {
    const views = document.getElementById('frame-views').getBoundingClientRect();
    const tl = document.querySelector('[data-surface-id="hud-tl"]').getBoundingClientRect();
    return {rightGap: Math.round(views.right - tl.right), topGap: Math.round(tl.top - views.top), w: Math.round(tl.width)};
  });
  check('AI API programs.surfaces updates overlay anchor and dimensions live',
    Math.abs(moved.rightGap - 14) <= 1 && Math.abs(moved.topGap - 14) <= 1 && moved.w === 260,
    moved);

  await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'close', id: 'hud-tl'}));
  check('AI API programs.surfaces hides overlay cleanly', await page.locator('[data-surface-id="hud-tl"]').isHidden());
  await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'open', id: 'hud-tl'}));
  check('AI API programs.surfaces reopens overlay cleanly', await page.locator('[data-surface-id="hud-tl"]').isVisible());

  // Switch hud-br from overlay -> external window via AI API, then back to overlay!
  const [detachedBr] = await Promise.all([
    page.waitForEvent('popup'),
    page.evaluate(() => frameAI.call('programs.surfaces', {action: 'update', id: 'hud-br', mode: 'window', title: 'Detached HUD'})),
  ]);
  await detachedBr.locator('#hud-br-label').waitFor();
  check('AI API switches an inline overlay into an external window live',
    (await detachedBr.title()) === 'Detached HUD' && await page.locator('[data-surface-id="hud-br"]').count() === 0);

  await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'update', id: 'hud-br', mode: 'overlay', anchor: 'bottom-left', x: 18, bottom: 18}));
  await page.locator('[data-surface-id="hud-br"] #hud-br-label').waitFor();
  check('AI API switches external window back to inline overlay and closes popup', detachedBr.isClosed());

  // Invalid surface arguments reject before mutation
  const rejected = await page.evaluate(async () => {
    const errs = [];
    for (const args of [{action: 'update', id: 'hud-tl', mode: 'invalid'}, {action: 'update'}, {action: 'open', id: 'missing-id'}]) {
      try { await frameAI.call('programs.surfaces', args); errs.push(null); }
      catch (e) { errs.push(e.message); }
    }
    return errs;
  });
  check('programs.surfaces validates arguments before mutation', rejected.every(Boolean), rejected);

  // Legacy default panel mode switch via programs.panel({ mode: 'overlay' })
  await page.evaluate(() => {
    window.__legacyUnreg = frameControl.register(({document, root}) => {
      const p = document.createElement('p'); p.id = 'legacy-auto-panel'; p.textContent = 'Auto Panel'; root.append(p);
    });
  });
  await page.evaluate(() => frameAI.call('programs.panel', {action: 'open', mode: 'overlay', anchor: 'center', width: 300, height: 200}));
  await page.locator('[data-surface-id="__default__"] #legacy-auto-panel').waitFor();
  check('programs.panel can mount default Scene Control as an inline viewport overlay', true);

  // New scene cleans up ALL overlays and closes ALL external windows
  await page.evaluate(() => frameAI.call('scene.new'));
  await page.waitForFunction(() => frameControl.inspect().panels === 0 && document.querySelectorAll('#frame-control-overlays [data-surface-id]').length === 0);
  check('scene.new disposes all overlays and closes all external windows',
    win1.isClosed() && win2.isClosed() && (await page.evaluate(() => frameControl.list().length === 0)));

  check('No uncaught JavaScript errors across main window and popups', report.errors.length === 0, report.errors);
  report.pass = true;
} catch (error) {
  report.error = error.stack || error.message;
  process.exitCode = 1;
} finally {
  await session?.close();
  report.indexHash = beforeHash;
  report.sourceUnchanged = (await indexHash()) === beforeHash;
  if (!report.sourceUnchanged) { report.pass = false; process.exitCode = 1; }
  await mkdir(new URL('./results/', import.meta.url), {recursive: true});
  await writeFile(new URL('./results/scene-control-surfaces-browser.json', import.meta.url), JSON.stringify(report, null, 2) + '\n');
  console.log(JSON.stringify(report, null, 2));
}
    return finalizeCapturedScript("sceneControlSurfacesBrowser", _logs, _exitCode);
  })();
}

// Scene field writes
export async function sceneFieldWritesBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Actual native Cube + Atomic integration. No Unite or physics solver benchmark.

const offline=process.argv.includes('--offline'),paths=['index.html','frame-sw.js','plugins/atomic/plugin.js','plugins/atomic/plugin.json','tests/scene-control-ai-browser.mjs'],sha=b=>createHash('sha256').update(b).digest('hex'),hashes=async()=>Object.fromEntries(await Promise.all(paths.map(async p=>[p,sha(await readFile(new URL('../'+p,import.meta.url)))])));
const report={pass:false,offline,started:new Date().toISOString(),sources:await hashes(),checks:[],timings:[],errors:[],consoleErrors:[]};let session;
const check=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
try{
 await mkdir(new URL('./results/',import.meta.url),{recursive:true});
 session=await launch({headless:process.argv.includes('--headless')});const {page,context}=session;page.on('pageerror',e=>report.errors.push(e.message));page.on('console',m=>{if(m.type()==='error')report.consoleErrors.push(m.text());});await ready(page);
 if(offline){await page.waitForFunction(async()=>{const r=await navigator.serviceWorker.getRegistration();return !!r?.active;},{},{timeout:60000});await page.reload();await ready(page);await page.waitForFunction(()=>!!navigator.serviceWorker.controller);await page.evaluate(async()=>{await frameAI.call('plugins.create',{plugin:'atomic'});await frameAI.call('scene.new');});check('Atomic is used online before testing its lazy offline cache',await page.evaluate(()=>framePlugins.list().some(p=>p.id==='atomic')));await context.setOffline(true);await page.reload();await ready(page);check('Offline launch is controlled by native service worker',await page.evaluate(()=>!!navigator.serviceWorker.controller));}
 report.hardware=await page.evaluate(()=>Object.fromEntries(['vendor','architecture','device','description','isFallbackAdapter'].map(k=>[k,frameEngine.renderer.device.adapterInfo[k]])));check('Hardware WebGPU, no fallback',report.hardware.vendor==='nvidia'&&!report.hardware.isFallbackAdapter,report.hardware);
 await page.evaluate(()=>{window.__fieldDevice=frameEngine.renderer.device;window.__fieldErrors=[];window.__fieldLost=null;__fieldDevice.addEventListener('uncapturederror',e=>__fieldErrors.push(e.error.message));__fieldDevice.lost.then(e=>__fieldLost={reason:e.reason,message:e.message});__fieldDevice.pushErrorScope('validation');});
 const call=async(name,args={})=>{const t=performance.now(),r=await page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),ms=performance.now()-t,budgetMs=/^(plugins.create|scene.open|scene.export|scene.duplicate)$/.test(name)?10000:3000;report.timings.push({name,ms,budgetMs});check(name+' completes within budget',ms<budgetMs,{ms,budgetMs});return r;};
 const read=(owner,field)=>call('fields.read',{owner,field}),write=async rows=>{const states=await call('fields.readBatch',{reads:rows.map(([owner,field])=>({owner,field}))});return call('fields.write',{writes:rows.map(([owner,field,value],i)=>({owner,field,value,epoch:states.items[i].epoch,revision:states.items[i].revision}))});};
 const rejected=async(name,args,code)=>{const r=await page.evaluate(async([n,a])=>{try{return {ok:true,result:await frameAI.call(n,a)};}catch(e){return {ok:false,code:e.code,message:e.message,completed:e.completed};}},[name,args]);check(name+' rejects with '+code,!r.ok&&r.code===code&&!r.completed,r);};
 const hist=()=>page.evaluate(()=>{const s=frameSessionHistory(2);return {undo:s.undoDepth,redo:s.redoDepth,native:s.undoDepth};});
 const cube=await call('scene.create',{type:'cube',name:'Field Cube'}),atomic=await call('plugins.create',{plugin:'atomic'}),C=cube.hash,A=atomic.hash;
 await call('plugins.command',{id:A,operation:'create-molecule',args:{name:'water'}});await call('scene.select',{ids:[C]});const selection=(await call('scene.inspect')).selection.objects;
 const properties=await call('fields.list',{owner:A}),temperature=properties.fields.find(f=>f.field==='param:Temperature');check('Actual Atomic field advertises common Celsius/range/authoring CAS',temperature.unit==='°C'&&temperature.minimum===-273.15&&temperature.access==='read-write'&&temperature.phase==='authoring'&&Number.isSafeInteger(temperature.revision),temperature);
 const desc=await call('plugins.describe',{plugin:'atomic'}),settings=desc.operations.find(o=>o.id==='settings').inputSchema.properties;check('Actual settings operation uses identical declared limits',settings.Temperature.minimum===temperature.minimum&&settings.Damping.minimum===0&&settings['Time scale'].minimum===0,settings);
 const before=await hist();await write([[C,'param:size x',125],[C,'param:size y',130],[C,'param:size z',140],[A,'param:Temperature',35],[A,'param:Damping',2],[A,'param:Time scale',90],[A,'param:Confinement',.25]]);check('Mixed native/Atomic batch has one Undo record',(await hist()).undo===before.undo+1);check('Fields batch preserves user selection',JSON.stringify((await call('scene.inspect')).selection.objects)===JSON.stringify(selection));check('Mixed values published through native scene',(await read(C,'param:size x')).value===125&&(await read(C,'param:size y')).value===130&&(await read(C,'param:size z')).value===140&&(await read(A,'param:Temperature')).value===35);
 await call('edit.history',{action:'undo'});check('One native Undo restores both owners',(await read(C,'param:size x')).value===100&&(await read(A,'param:Temperature')).value===20);await call('edit.history',{action:'redo'});check('Native Redo restores the batch',(await read(C,'param:size x')).value===125&&(await read(A,'param:Damping')).value===2);
 await call('plugins.command',{id:A,operation:'select-atoms',args:{ids:[1]}});const componentSelection=(await call('plugins.command',{id:A,operation:'status'})).selected;const colorHistory=await hist();await write([[A,'param:Color','Force']]);await call('diagnostics.frame',{frames:2});const forceStatus=await call('plugins.command',{id:A,operation:'status'});check('Color field uses actual Force display without advancing simulation',(await read(A,'param:Color')).value==='Force'&&forceStatus.residentBytes>0&&forceStatus.timeFs===0);check('Field edit preserves selected Atomic stable IDs',JSON.stringify(forceStatus.selected)===JSON.stringify(componentSelection));check('Color write creates one native Undo record',(await hist()).undo===colorHistory.undo+1);await call('edit.history',{action:'undo'});check('Native Undo restores Color',(await read(A,'param:Color')).value==='Element');await write([[A,'param:Color','Charge']]);await call('diagnostics.frame',{frames:2});check('Color field uses actual Charge diagnostic',(await call('plugins.command',{id:A,operation:'status'})).charge?.status==='ready');await write([[A,'param:Color','Element']]);await call('scene.select',{ids:[C]});
 const stable=await hist();await write([[C,'param:size x',125],[A,'param:Temperature',35]]);check('No-op creates no history',JSON.stringify(await hist())===JSON.stringify(stable));
 const [cn,at]= (await call('fields.readBatch',{reads:[{owner:C,field:'name'},{owner:A,field:'param:Temperature'}]})).items,invalid=[{owner:C,field:'name',value:'Must not commit',epoch:cn.epoch,revision:cn.revision},{owner:A,field:'param:Temperature',value:-300,epoch:at.epoch,revision:at.revision}];const failedHistory=await hist();await rejected('fields.write',{writes:invalid},'INVALID_ARGUMENT');check('Invalid later item leaves name/value/history unchanged',(await read(C,'name')).value==='Field Cube'&&(await read(A,'param:Temperature')).value===35&&JSON.stringify(await hist())===JSON.stringify(failedHistory));
 await rejected('scene.update',{id:A,params:{Temperature:-300}},'INVALID_ARGUMENT');await rejected('scene.update',{id:A,params:{Damping:-1}},'INVALID_ARGUMENT');await rejected('plugins.command',{id:A,operation:'settings',args:{Temperature:-300}},'INVALID_ARGUMENT');check('All invalid authoring paths preserve actual Atomic temperature',(await read(A,'param:Temperature')).value===35);
 await call('scene.update',{id:A,params:{Temperature:40}});check('Generic API writes the same field',(await read(A,'param:Temperature')).value===40);await call('plugins.command',{id:A,operation:'settings',args:{Temperature:45,Damping:3}});check('Plugin settings writes the same field',(await read(A,'param:Temperature')).value===45&&(await read(A,'param:Damping')).value===3);
 const stale=await read(A,'param:Temperature');await write([[A,'param:Temperature',46]]);await write([[A,'param:Temperature',45]]);await rejected('fields.write',{writes:[{owner:A,field:'param:Temperature',value:47,epoch:stale.epoch,revision:stale.revision}]},'CONFLICT');
 await call('scene.select',{ids:[A]});await page.locator('#tabAttributes').click();const input=page.locator('#attrContent input[data-field="Temperature"]');
 const editingToken=await read(A,'param:Temperature'),editingHistory=await hist(),editingWrite={writes:[{owner:A,field:'param:Temperature',value:130,epoch:editingToken.epoch,revision:editingToken.revision}]};
 await input.focus();await rejected('fields.write',editingWrite,'BUSY');await rejected('fields.read',{owner:A,field:'param:Temperature'},'BUSY');await input.press('Escape');check('Focus-only numeric session cannot admit a write later lost to Escape',(await read(A,'param:Temperature')).value===45&&JSON.stringify(await hist())===JSON.stringify(editingHistory));
 await input.fill('120');await rejected('fields.write',editingWrite,'BUSY');await input.press('Escape');check('Uncommitted numeric typing cannot bypass CAS or erase an accepted write',(await read(A,'param:Temperature')).value===45&&JSON.stringify(await hist())===JSON.stringify(editingHistory));
 await input.fill('50');await input.press('Enter');await call('scene.inspect');check('Native Attributes input reaches the shared field',(await read(A,'param:Temperature')).value===50);await rejected('fields.write',editingWrite,'CONFLICT');check('Native Attributes displays declared Damping unit',(await page.locator('#attrContent .attr-lab').allTextContents()).includes('Damping (ps^-1)'));
 await input.fill('-300');await input.press('Enter');await call('scene.inspect');check('Native numeric UI clamps to the same Celsius lower limit',(await read(A,'param:Temperature')).value===-273.15);await write([[A,'param:Temperature',50]]);
 await call('scene.select',{ids:[C]});await page.locator('#dP').click();check('Native display unit changed to centimetres',(await page.locator('#dV').textContent())==='cm');const size=page.locator('#attrContent input[data-field="size x"]');check('Cube UI converts canonical millimetres to centimetres',Number(await size.inputValue())===12.5);await size.fill('13.5');await size.press('Enter');check('Native centimetre input updates common field in millimetres',(await read(C,'param:size x')).value===135);await call('edit.history',{action:'undo'});check('Undo restores canonical Cube length under changed display units',(await read(C,'param:size x')).value===125);await page.locator('#dM').click();check('Restored millimetre display leaves canonical value unchanged',(await page.locator('#dV').textContent())==='mm'&&(await read(C,'param:size x')).value===125);
 const data=await call('authorData.get',{owner:'scene'}),record={id:'1'.repeat(32),revision:0,name:'Atomic temperature',kind:'binding',refs:[{kind:'field',owner:A,field:'param:Temperature'}],payload:{target:0}};await call('authorData.replace',{owner:'scene',expected:{epoch:data.epoch,revision:data.data.revision},records:[record]});check('Persisted typed binding resolves through common field contract',(await call('authorData.inspect',{owner:'scene'})).references[0].status==='available');
 const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'field-contract.hash',base64:saved.base64});check('HASH round trip preserves parameter values and binding',(await read(C,'param:size x')).value===125&&(await read(A,'param:Temperature')).value===50&&(await call('authorData.inspect',{owner:'scene'})).references[0].status==='available');await rejected('fields.write',{writes:[{owner:A,field:'param:Temperature',value:47,epoch:stale.epoch,revision:stale.revision}]},'CONFLICT');
 const duplicate=await call('scene.duplicate',{ids:[A]}),copy=duplicate.objects.find(n=>n.type==='atomic');check('Native duplicate retains values under independent hash',copy.hash!==A&&(await read(copy.hash,'param:Temperature')).value===50);await write([[copy.hash,'param:Temperature',60]]);check('Duplicate field writes do not retarget original',(await read(A,'param:Temperature')).value===50);
 await call('animation.key',{id:C,path:'param:size x',frame:0,value:125,interpolation:'hard'});await call('animation.key',{id:C,path:'param:size x',frame:10,value:150,interpolation:'hard'});await call('animation.seek',{frame:10});const animated=await read(C,'param:size x');check('Animated field is current read-only with explicit reason',animated.value===150&&animated.access==='read-only'&&animated.revision===null&&animated.writeUnavailable==='animated-field',animated);await rejected('fields.write',{writes:[{owner:C,field:'param:size x',value:200,epoch:animated.epoch,revision:0}]},'UNSUPPORTED');
 await call('diagnostics.frame',{frames:3});report.gpu=await page.evaluate(async()=>{await __fieldDevice.queue.onSubmittedWorkDone();return {validation:(await __fieldDevice.popErrorScope())?.message||null,uncaptured:__fieldErrors,lost:__fieldLost,replaced:__fieldDevice!==frameEngine.renderer.device};});check('No GPU errors/loss/replacement',!report.gpu.validation&&!report.gpu.uncaptured.length&&!report.gpu.lost&&!report.gpu.replaced,report.gpu);check('No page/console errors',!report.errors.length&&!report.consoleErrors.length,{errors:report.errors,consoleErrors:report.consoleErrors});await page.screenshot({path:fileURLToPath(new URL('./results/scene-fields'+(offline?'-offline':'')+'.png',import.meta.url))});report.pass=true;
}catch(e){report.error=e.stack||String(e);}finally{try{await session?.close();report.cleanup={ownedBrowserAndServerClosed:true};}catch(e){report.pass=false;report.cleanup={error:e.message};}report.sourcesAfter=await hashes();if(JSON.stringify(report.sources)!==JSON.stringify(report.sourcesAfter)){report.pass=false;report.sourceDrift=true;}report.finished=new Date().toISOString();await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/scene-field-writes'+(offline?'-offline':'')+'.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify(report,null,2));process.exitCode=report.pass?0:1;}
    return finalizeCapturedScript("sceneFieldWritesBrowser", _logs, _exitCode);
  })();
}

// Scene program
export async function sceneProgramBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Actual native Frame managed-program qualification. No Unite or user scene.

const offline=process.argv.includes('--offline'), sha=b=>createHash('sha256').update(b).digest('hex');
const paths=['index.html','frame-sw.js','tests/scene-control-ai-browser.mjs'], hashes=async()=>Object.fromEntries(await Promise.all(paths.map(async p=>[p,sha(await readFile(new URL('../'+p,import.meta.url)))])));
const report={pass:false,offline,started:new Date().toISOString(),sources:await hashes(),checks:[],timings:[],errors:[],consoleErrors:[]};let session;
const check=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
const id=n=>n.toString(16).padStart(32,'0'),S=id(1),D=id(2),L=id(3),B=id(4),W=id(5),P=id(6),Q=id(7);
const source=(key,text,name='Source')=>({id:key,revision:0,name,kind:'source',refs:[],payload:{language:'javascript',text}});
const descriptor=(key,owner,sourceID,patch={},extra=[])=>({id:key,revision:0,name:'Program '+key.slice(-1),kind:'opaque',refs:[{kind:'record',owner,id:sourceID},...extra],payload:{format:'frame.scene-control',version:1,data:{source:0,context:'main',start:'manual',...patch}}});
try{
 await mkdir(new URL('./results/',import.meta.url),{recursive:true});session=await launch({headless:process.argv.includes('--headless')});const {page,context}=session;page.setDefaultTimeout(7000);page.on('pageerror',e=>report.errors.push(e.message));page.on('console',m=>{if(m.type()==='error')report.consoleErrors.push(m.text());});await ready(page);
 if(offline){await page.waitForFunction(async()=>!!(await navigator.serviceWorker.getRegistration())?.active,{},{timeout:60000});await page.reload();await ready(page);await page.waitForFunction(()=>!!navigator.serviceWorker.controller);await context.setOffline(true);await page.reload();await ready(page);check('Offline reload is service-worker controlled',await page.evaluate(()=>!!navigator.serviceWorker.controller));}
 report.hardware=await page.evaluate(()=>Object.fromEntries(['vendor','architecture','device','description','isFallbackAdapter'].map(k=>[k,frameEngine.renderer.device.adapterInfo[k]])));check('Native hardware WebGPU without fallback',report.hardware.vendor==='nvidia'&&!report.hardware.isFallbackAdapter,report.hardware);
 await page.evaluate(()=>{window.__programGPU={device:frameEngine.renderer.device,errors:[],lost:null};__programGPU.device.addEventListener('uncapturederror',e=>__programGPU.errors.push(e.error.message));__programGPU.device.lost.then(e=>__programGPU.lost={reason:e.reason,message:e.message});__programGPU.device.pushErrorScope('validation');window.__programProbe={starts:0,stops:0,ticks:0,events:0};});
 const timed=async(name,budget,fn)=>{const t=performance.now(),result=await fn(),ms=performance.now()-t;report.timings.push({name,ms,budget});check(name+' completes within budget',ms<budget,{ms,budget});return result;};
 const call=(name,args={})=>timed(name,/scene\.(open|export|duplicate)/.test(name)?10000:3000,()=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]));
 const get=(owner='scene')=>call('authorData.get',{owner});
 const replace=async(owner,records)=>{const a=await get(owner);return call('authorData.replace',{owner,expected:{epoch:a.epoch,revision:a.data.revision},records});};
 const edit=async(owner,fn)=>{const data=await get(owner),r=structuredClone(data.data.records);fn(r);return replace(owner,r);};
 const target=(owner,key=D)=>({owner,id:key});
 const status=(owner,key=D)=>call('programs.status',target(owner,key));
 const waitState=async(owner,key,state)=>{await page.waitForFunction(([o,i,s])=>framePrograms.status({owner:o,id:i})?.state===s,[owner,key,state],{timeout:7000});return status(owner,key);};
 const finish=async receipt=>timed(receipt.operation+' job',7000,async()=>{check('Receipt is immediate and names bounded job',receipt.state==='queued'&&receipt.jobId.length<=64,receipt);await page.waitForFunction(id=>!['queued','running'].includes(framePrograms.poll({jobId:id}).state),receipt.jobId,{timeout:7000});const result=await call('programs.job',{jobId:receipt.jobId});check(receipt.operation+' job completed',result.state==='completed',result);return result.result;});
 const invoke=async(owner,method,args=[],key=D)=>finish(await call('programs.invoke',{...target(owner,key),method,args}));
 const desc=await call('programs.describe');check('Capabilities disclose implemented and absent stages',desc.capabilities.arbitraryJavaScript&&desc.capabilities.mainDOM&&desc.capabilities.jobExecution&&desc.capabilities.panel&&desc.capabilities.fieldSubscriptions&&desc.capabilities.frameLifecycle&&!desc.capabilities.sandboxed&&!desc.capabilities.testCopies,desc.capabilities);
 check('Blank runtime has no workers or activations',(await call('programs.status')).instances.length===0&&(await call('programs.status')).contexts.length===0);
 const cube=await call('scene.create',{type:'cube',name:'Program Cube'}),C=cube.hash;
 const code=`let moduleIdentity=crypto.randomUUID();
 export async function activate(ctx){
  const state=await ctx.call('scene.inspect');const lib=await ctx.import('math');let value=ctx.params.initial||0;
  __programProbe.starts++;const button=ctx.resources.dom(document.createElement('button'));button.dataset.sceneProgram=ctx.id;button.textContent='Program action';button.style.cssText='position:fixed;z-index:999999;left:20px;top:100px';document.body.append(button);
  ctx.resources.listen(button,'click',()=>{__programProbe.events++;});ctx.resources.interval(()=>__programProbe.ticks++,10);ctx.cleanup(()=>__programProbe.stops++);
  window.__retiredProgramContext=ctx;
  return {exports:{info:()=>({owner:ctx.owner,value,moduleIdentity,objects:state.objects.length,core:ctx.core.engine===frameEngine,nativeOwner:ctx.core.resolveOwner(ctx.owner).nativeHash,math:lib.double(7)}),add:n=>value+=n,write:async n=>{const ref=ctx.bindings.size,t={owner:ref.owner,field:ref.field},f=await ctx.call('fields.read',t);await ctx.call('fields.write',{writes:[{owner:t.owner,field:t.field,value:n,epoch:f.epoch,revision:f.revision}]});return (await ctx.call('fields.read',t)).value;},late:async()=>{await new Promise(r=>setTimeout(r,120));return ctx.call('scene.create',{type:'cube',name:'Forbidden stale cube'});}}};
 }`;
 await replace('scene',[source(L,'export const double=x=>x*2;'),source(id(8),'globalThis.__plainSourceExecuted=true;')]);
 await replace(C,[source(S,code),descriptor(D,C,S,{imports:{math:1},bindings:{size:2},params:{initial:10}},[{kind:'record',owner:'scene',id:L},{kind:'field',owner:C,field:'param:size x'}])]);
 check('Persisted manual sources are inspectable but inert',(await status(C)).state==='idle'&&await page.evaluate(()=>!window.__plainSourceExecuted&&__programProbe.starts===0));
 await finish(await call('programs.start',target(C)));const info=await invoke(C,'info');check('Real main ESM has DOM/native core/imports/API after awaiting FIFO',info.core&&info.nativeOwner===C&&info.math===14&&info.objects===1&&info.value===10,info);check('Managed DOM created once',await page.locator('[data-scene-program]').count()===1);await page.locator('[data-scene-program]').click();check('Managed event listener invokes author code',await page.evaluate(()=>__programProbe.events===1));
 const first=await status(C);await finish(await call('programs.start',target(C)));check('Repeated start keeps activation generation',(await status(C)).generation===first.generation);
 check('Invoke can await common writable field API without FIFO deadlock',await invoke(C,'write',[123])===123);await call('edit.history',{action:'undo'});check('Native Undo restores field and keeps unchanged program',(await call('fields.read',{owner:C,field:'param:size x'})).value===100&&(await status(C)).generation===first.generation);await call('edit.history',{action:'redo'});check('Native Redo keeps unchanged activation',(await status(C)).generation===first.generation);
 await call('scene.update',{id:C,visible:false});check('Hiding an owner does not stop its program',(await status(C)).state==='running'&&(await status(C)).generation===first.generation);await call('scene.update',{id:C,visible:true});
 await call('scene.update',{id:C,enabled:false});await waitState(C,D,'stopped');check('Disable retires managed DOM',await page.locator('[data-scene-program]').count()===0);await call('scene.update',{id:C,enabled:true});await waitState(C,D,'running');check('Re-enable restarts desired activation',(await status(C)).generation>first.generation);
 const pre=await status(C);await edit('scene',records=>{const lib=records.find(r=>r.id===L);lib.revision++;lib.payload.text='export const double=x=>x*3;';});await page.waitForFunction(([o,i,g])=>framePrograms.status({owner:o,id:i})?.generation>g&&framePrograms.status({owner:o,id:i})?.state==='running',[C,D,pre.generation]);check('Imported source edit live-restarts dependent program',(await invoke(C,'info')).math===21);check('Live source edit leaves one managed DOM object',await page.locator('[data-scene-program]').count()===1);
 await finish(await call('programs.stop',target(C)));check('Explicit stop cleans DOM',await page.locator('[data-scene-program]').count()===0);const ticks=await page.evaluate(()=>__programProbe.ticks);await page.waitForTimeout(45);check('Explicit stop cleans timers',await page.evaluate(()=>__programProbe.ticks)===ticks);await call('scene.update',{id:C,name:'Unrelated rename'});check('Explicit stop remains stopped after unrelated edit',(await status(C)).state==='stopped');
 await finish(await call('programs.start',target(C)));const resumed=await invoke(C,'info');check('Restart reuses native module namespace but resets activation state',resumed.moduleIdentity===info.moduleIdentity&&resumed.value===10);
 // Real named Workers share a realm, but independent names execute CPU work concurrently.
 const workerCode=`let realm=crypto.randomUUID();export async function activate(ctx){const state=await ctx.call('scene.inspect');let value=ctx.params.initial||0;return {exports:{info:()=>({realm,value,dom:typeof document,core:'core' in ctx,objects:state.objects.length}),add:n=>value+=n,burn:ms=>{const start=performance.timeOrigin+performance.now();while(performance.timeOrigin+performance.now()-start<ms){}return {start,end:performance.timeOrigin+performance.now()};},typed:a=>{a[0]+=2;return ctx.transfer(a,[a.buffer]);}},onMessage:data=>{data.samples[0]+=3;return ctx.transfer(data,[data.samples.buffer]);}};}`;
 await edit('scene',records=>records.push(source(W,workerCode),descriptor(P,'scene',W,{context:'worker:left',params:{initial:5}}),descriptor(Q,'scene',W,{context:'worker:right'}),descriptor(B,'scene',W,{context:'worker:left'})));
 for(const key of [P,Q,B])await finish(await call('programs.start',target('scene',key)));
 const wi=await invoke('scene','info',[],P),wj=await invoke('scene','info',[],Q),wk=await invoke('scene','info',[],B);check('Named Workers have no DOM/core and can await native API',wi.dom==='undefined'&&!wi.core&&wi.objects===1);check('Same named Worker shares realm, separate name isolates realm',wi.realm===wk.realm&&wi.realm!==wj.realm);await invoke('scene','add',[7],P);check('Shared realm activations keep independent state',(await invoke('scene','info',[],P)).value===12&&(await invoke('scene','info',[],B)).value===0);
 const overlap=await page.evaluate(async([p,q])=>Promise.all([p,q].map(id=>framePrograms.invokeDirect({owner:'scene',id,method:'burn',args:[160]}))),[P,Q]);const overlapMs=Math.min(overlap[0].end,overlap[1].end)-Math.max(overlap[0].start,overlap[1].start);check('Actual CPU intervals overlap in independent native Workers',overlapMs>50,{overlap,overlapMs});
 const transfer=await page.evaluate(async id=>{const a=new Float64Array([2,4]);const request=framePrograms.invokeDirect({owner:'scene',id,method:'typed',args:[a],transfer:[a.buffer]});const detached=a.byteLength===0,result=await request;const b=new Float64Array([10]);const reply=framePrograms.postMessage({owner:'scene',id,data:{samples:b},transfer:[b.buffer]});const detachedMessage=b.byteLength===0,out=await reply;return {detached,typed:result instanceof Float64Array,values:[...result],detachedMessage,messageTyped:out.samples instanceof Float64Array,message:[...out.samples]};},P);check('Bidirectional ArrayBuffer transfer and typed messages',transfer.detached&&transfer.typed&&transfer.values[0]===4&&transfer.detachedMessage&&transfer.messageTyped&&transfer.message[0]===13,transfer);
 await finish(await call('programs.stop',target('scene',P)));check('Stopping one shared Worker leaves peer running',(await status('scene',B)).state==='running'&&(await invoke('scene','info',[],B)).realm===wk.realm);const termination=await finish(await call('programs.terminateContext',{context:'worker:left'}));check('Force context termination reports affected live peer',termination.affected.some(i=>i.id===B)&&(await status('scene',B)).state==='stopped',termination);check('Other Worker context survives',(await status('scene',Q)).state==='running');
 // Descriptor ready opt-in survives native HASH and document identity changes.
 await edit(C,records=>{const d=records.find(r=>r.id===D);d.payload.data.start='ready';d.revision++;});await waitState(C,D,'running');const saved=await call('scene.export',{includeData:true});const beforeDoc=await call('programs.describe');await call('scene.open',{name:'managed-scene-control.hash',base64:saved.base64});await waitState(C,D,'running');check('HASH Open rotates document identity and ready-autostarts explicit descriptor',(await call('programs.describe')).document.token!==beforeDoc.document.token);check('HASH preserves inspectable source bytes',(await get(C)).data.records.find(r=>r.id===S).payload.text===code);check('Manual Worker descriptors do not auto-run after HASH Open',(await status('scene',Q)).state==='idle');
 const hostBefore=(await call('programs.describe')).document.token;await page.evaluate(()=>window.dispatchEvent(new PageTransitionEvent('pagehide',{persisted:true})));await page.waitForFunction(()=>document.querySelectorAll('[data-scene-program]').length===0);check('Retained-page retirement cleans program instances',(await call('programs.status')).instances.length===0);await page.evaluate(()=>window.dispatchEvent(new PageTransitionEvent('pageshow',{persisted:true})));await waitState(C,D,'running');check('Retained-page restore recreates only ready programs',(await call('programs.describe')).document.token!==hostBefore&&(await status('scene',Q)).state==='idle');
 const busyBefore=await status(C);await page.evaluate(()=>{window.__finishProgramBusy=frameCore.authorData.begin();framePrograms.reconcile({reason:'test-native-busy'});});const notReady=await page.evaluate(async a=>{try{await frameAI.call('programs.invoke',{...a,method:'info',args:[]});return null;}catch(e){return e.code;}},target(C));check('Open native authoring transaction fences managed admission',notReady==='NOT_READY',notReady);await page.evaluate(()=>{__finishProgramBusy();delete window.__finishProgramBusy;});await waitState(C,D,'running');check('Completed authoring transaction preserves unchanged activation',(await status(C)).generation===busyBefore.generation);
 const copy=await call('scene.duplicate',{ids:[C]}),C2=copy.objects.find(o=>o.hash!==C).hash,copyData=await get(C2),copied=copyData.data.records.find(r=>r.kind==='opaque');await waitState(C2,copied.id,'running');check('Duplicate remaps typed source/binding references to copied owner',copied.refs[0].owner===C2&&copied.refs[2].owner===C2);check('Duplicate activation is independent',(await invoke(C2,'info',[],copied.id)).owner===C2);await invoke(C2,'write',[222],copied.id);check('Duplicate field write does not retarget original',(await call('fields.read',{owner:C,field:'param:size x'})).value===123&&(await call('fields.read',{owner:C2,field:'param:size x'})).value===222);
 const late=await call('programs.invoke',{...target(C),method:'late',args:[]});await call('scene.new');await page.waitForTimeout(180);const cancelled=await call('programs.job',{jobId:late.jobId});check('Old document invocation cannot publish into replacement',cancelled.state==='cancelled'||cancelled.state==='error',cancelled);check('Replacement is empty and cleans every managed context/DOM',(await call('scene.inspect')).objects.length===0&&(await call('programs.status')).contexts.length===0&&await page.locator('[data-scene-program]').count()===0);
 const stale=await page.evaluate(async()=>{try{await __retiredProgramContext.call('scene.create',{type:'cube'});return null;}catch(e){return e.code;}});check('Captured obsolete ctx rejects native mutations',stale==='STALE_INSTANCE',stale);
 // Atomic api.batch, ctx.subscribe / ctx.lifecycle, measure.gap 3D/swept, belt.route, stock.audit, persistent patch surfaces & strictMaterials
 {
  const b1=await call('scene.create',{type:'cube',name:'AtomA'}),b2=await call('scene.create',{type:'cube',name:'AtomB'});
  await call('transform.apply',{ids:[b2.hash],position:[200,0,0]});
  const initIns=await call('scene.inspect'),b1InitX=initIns.objects.find(o=>o.hash===b1.hash).worldMatrix[12],b2InitX=initIns.objects.find(o=>o.hash===b2.hash).worldMatrix[12];
  // Lifecycle & field subscription test via live scene program
  const lifeCode=`export async function activate(ctx){
   const events={subs:0,history:[],beforeSave:0};
   ctx.subscribe({types:['transform','fields']},e=>{events.subs++;});
   ctx.lifecycle.onHistory(e=>{events.history.push(e.action||e.history||'?');});
   ctx.lifecycle.onBeforeSave(()=>{events.beforeSave++;});
   return {exports:{getEvents:()=>events}};
  }`;
  await replace(b1.hash,[source(S,lifeCode,'Lifecycle'),descriptor(D,b1.hash,S,{start:'ready'})]);
  await waitState(b1.hash,D,'running');
  const ab=await call('api.batch',{atomic:true,commands:[
   {name:'transform.apply',args:{ids:[b1.hash],position:[50,0,0]}},
   {name:'transform.apply',args:{ids:[b2.hash],position:[250,0,0]}}
  ]});
  check('Atomic api.batch commits multiple transforms in one step',ab.ok&&ab.atomic&&!ab.rolledBack&&ab.completed===2,ab);
  await call('edit.history',{action:'undo'});
  const afterU=await call('scene.inspect'),pA=afterU.objects.find(o=>o.hash===b1.hash),pB=afterU.objects.find(o=>o.hash===b2.hash);
  check('Single Undo reverts entire atomic batch',Math.abs(pA.worldMatrix[12]-b1InitX)<1e-3&&Math.abs(pB.worldMatrix[12]-b2InitX)<1e-3,{pA:pA.worldMatrix[12],pB:pB.worldMatrix[12],b1InitX,b2InitX});
  await call('edit.history',{action:'redo'});
  const failAb=await call('api.batch',{atomic:true,commands:[
   {name:'transform.apply',args:{ids:[b1.hash],position:[999,0,0]}},
   {name:'transform.apply',args:{ids:['00000000000000000000000000000000'],position:[0,0,0]}}
  ]});
  check('Failing atomic batch rolls back cleanly',!failAb.ok&&failAb.atomic&&failAb.rolledBack,failAb);
  await call('scene.export',{includeData:false});
  const ev=await invoke(b1.hash,'getEvents');
  check('ctx.subscribe and ctx.lifecycle fire on transform, history, and beforeSave',ev.subs>0&&ev.history.includes('undo')&&ev.history.includes('redo')&&ev.beforeSave>=1,ev);

  // measure.gap 3D closest + swept
  const mg=await call('measure.gap',{from:b1.hash,to:b2.hash,direction:[1,0,0],mode:'all',sweep:{min:0,max:300,clearance:5}});
  check('measure.gap computes exact 3D closest and swept first contact',mg.closest&&Math.abs(mg.closest.distance-100)<1e-2&&mg.sweep&&!mg.sweep.clear&&Math.abs(mg.sweep.firstContact.travel-95)<0.1,{closest:mg.closest,sweep:mg.sweep});

  // belt.route pitch-line routing + spline creation
  const belt=await call('belt.route',{
   closed:false,startAttachment:[60,0,90],endAttachment:[100,0,90],
   rollers:[
    {id:'GL',center:[0,0,100],axis:[0,1,0],pitchRadius:10,wrapSign:1},
    {id:'MA',center:[0,0,0],axis:[0,1,0],pitchRadius:10,wrapSign:1},
    {id:'BR',center:[400,0,0],axis:[0,1,0],pitchRadius:10,wrapSign:1},
    {id:'FR',center:[400,0,400],axis:[0,1,0],pitchRadius:10,wrapSign:1},
    {id:'GR',center:[400,0,100],axis:[0,1,0],pitchRadius:10,wrapSign:1}
   ],create:{mode:'spline',name:'TestBelt'}
  });
  check('belt.route solves pitch length and creates spline',belt.ok&&belt.pitchLengthMm>1700&&belt.created?.type==='spline',belt);

  // stock.audit installed vs spare + clearance violation
  const sheet=await call('scene.create',{type:'square',name:'AuditSheet',params:{'side 1':1000,'side 2':1000}});
  const c1=await call('scene.create',{type:'square',name:'PartA',parent:sheet.hash,params:{'side 1':400,'side 2':400}});
  const c2=await call('scene.create',{type:'square',name:'SpareB',parent:sheet.hash,params:{'side 1':200,'side 2':400}});
  await call('transform.setLiveBatch',{coordinates:'local',items:[
   {id:c1.hash,matrix:[1,0,0,0, 0,1,0,0, 0,0,1,0, 10,10,0,1]},
   {id:c2.hash,matrix:[1,0,0,0, 0,1,0,0, 0,0,1,0, 412,10,0,1]}
  ]});
  const ext=await call('scene.create',{type:'extrude',name:'InstalledExt'});
  await call('scene.create',{type:'instance',name:'InstA',parent:ext.hash,params:{object:c1.hash}});
  const st=await call('stock.audit',{sheets:sheet.hash,cutterAllowance:3.175});
  check('stock.audit separates installed vs spare yield and flags cutter gap violation',st.ok&&st.summary.installedCount===1&&st.summary.spareCount===1&&Math.abs(st.summary.installedYieldPct-16)<0.1&&Math.abs(st.summary.spareYieldPct-8)<0.1&&st.summary.violationCount>=1,st.summary);

  // Persistent named patch surface + strictMaterials save gate
  await call('scene.new');
  const spCube=await call('scene.create',{type:'cube',name:'PatchHost'});
  await call('scene.convert',{id:spCube.hash});
  const patch=(await call('scene.inspect')).objects.find(o=>o.type==='spline_patch');
  const pm=await call('material.create',{name:'SurfaceMat'});
  await call('material.surfaces',{id:patch.hash,action:'set',name:'top_cap',cells:[0]});
  await call('material.assign',{id:patch.hash,material:pm.uid,surface:'top_cap'});
  await timed('patch rebuild',10000,()=>page.evaluate(([id])=>frameAI.call('scene.update',{id,params:{mode:'organic',subdivision:8}}),[patch.hash]));
  const md=await call('diagnostics.materials',{id:patch.hash});
  check('Persistent named surface survives patch rebuild with 0 warnings',md.valid&&md.warningCount===0,md);
  const expClean=await call('scene.export',{includeData:true,strictMaterials:true});
  check('strictMaterials export succeeds when valid',expClean.materialWarnings.length===0);
  await call('material.surfaces',{id:patch.hash,action:'delete',name:'top_cap'});
  const mdBad=await call('diagnostics.materials',{id:patch.hash});
  const strictFail=await page.evaluate(async()=>{try{await frameAI.call('scene.export',{strictMaterials:true});return false;}catch{return true;}});
  check('Missing surface triggers warning and strictMaterials rejection',!mdBad.valid&&strictFail,{mdBad,strictFail});
  await call('scene.open',{name:'surface-rt.hash',base64:expClean.base64});
  const rtSurfs=await call('material.surfaces',{id:patch.hash,action:'list'});
  check('Named surface survives HASH reopen cleanly',rtSurfs.surfaces.some(s=>s.name==='top_cap'&&s.valid),rtSurfs);
  await call('scene.new');
 }
 await call('diagnostics.frame',{frames:3});report.gpu=await page.evaluate(async()=>{await __programGPU.device.queue.onSubmittedWorkDone();return {validation:(await __programGPU.device.popErrorScope())?.message||null,uncaptured:__programGPU.errors,lost:__programGPU.lost,replaced:__programGPU.device!==frameEngine.renderer.device};});check('No WebGPU validation/loss/replacement',!report.gpu.validation&&!report.gpu.uncaptured.length&&!report.gpu.lost&&!report.gpu.replaced,report.gpu);check('No page/console errors',!report.errors.length&&!report.consoleErrors.length,{errors:report.errors,consoleErrors:report.consoleErrors});report.pass=true;
}catch(error){report.error=error.stack||String(error);}finally{try{await session?.close();report.cleanup={ownedBrowserAndServerClosed:true};}catch(error){report.pass=false;report.cleanup={error:error.message};}report.sourcesAfter=await hashes();if(JSON.stringify(report.sources)!==JSON.stringify(report.sourcesAfter)){report.pass=false;report.sourceDrift=true;}report.finished=new Date().toISOString();await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/scene-program-browser'+(offline?'-offline':'')+'.json',import.meta.url),JSON.stringify(report,null,2)+'\n');console.log(JSON.stringify({pass:report.pass,checks:report.checks.length,error:report.error,hardware:report.hardware,gpu:report.gpu,cleanup:report.cleanup}));process.exitCode=report.pass?0:1;}
    return finalizeCapturedScript("sceneProgramBrowser", _logs, _exitCode);
  })();
}

export const sceneControlAiBrowserStages = [
  {id: "aiCollaborationBrowser", run: aiCollaborationBrowserChecks, script: true},
  {id: "aiWorkflowsBrowser", run: aiWorkflowsBrowserChecks, script: true},
  {id: "creationSanityBrowser", run: creationSanityBrowserChecks},
  {id: "sceneCreateNameBrowser", run: sceneCreateNameBrowserChecks},
  {id: "sceneInsertion", run: sceneInsertionChecks, isolated: true},
  {id: "sceneControlDataBrowser", run: sceneControlDataBrowserChecks, isolated: true},
  {id: "sceneControlPanelBrowser", run: sceneControlPanelBrowserChecks, script: true, isolated: true},
  {id: "sceneControlSurfacesBrowser", run: sceneControlSurfacesBrowserChecks, script: true, isolated: true},
  {id: "sceneFieldWritesBrowser", run: sceneFieldWritesBrowserChecks, script: true, isolated: true},
  {id: "sceneProgramBrowser", run: sceneProgramBrowserChecks, script: true, isolated: true},
];

export const sceneControlAiBrowserChecks = (options = {}) => runBrowserSuite("scene-control-ai-browser", sceneControlAiBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("scene-control-ai-browser", sceneControlAiBrowserStages, {cli: true, reportFile: "scene-control-ai-browser.json"}));
}
