import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {mkdir, writeFile, readFile, mkdtemp, rm, rmdir} from "node:fs/promises";
import {tmpdir} from "node:os";
import {join} from "node:path";
import {startFileHost} from "../tools/file-host.mjs";
import {createHash} from "node:crypto";
import {readyWithDiagnostics as ready} from "../tools/browser.mjs";

// Exercise the actual Object drop target and two levels of GPU instances.
export async function instanceBindingChecks(page){
  const checks=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  await call('scene.new');
  const triangle=await call('mesh.create',{vertices:[0,0,0,50,0,0,0,50,0],indices:[0,1,2]});
  const square=await call('mesh.create',{vertices:[0,0,0,30,0,0,30,30,0,0,30,0],indices:[0,1,2,0,2,3]});
  const copy=await call('scene.create',{type:'instance',params:{object:triangle.hash}});
  const outer=await call('scene.create',{type:'instance',params:{object:copy.hash}});
  await call('scene.select',{ids:[copy.hash]});
  await page.locator('#tabAttributes').click();
  await call('edit.history',{action:'clear'});
  const verify=async(name,object,depth)=>{
    const journal=await call('edit.history',{action:'status'});
    const state=await page.evaluate(([id,nested,source])=>{
      const {meshes,records}=frameEngine.scene,mesh=h=>meshes.find(m=>m.hashId===h);
      const data=FrameSpline.decodeShape(records.get(FrameHash.address(id,'spline')).value);
      const rows=[mesh(id),mesh(nested)],origin=mesh(source);
      return {source:frameNodeByHash(id).params.object,record:data.params.object,
        shared:rows.every(m=>source?!!m&&!!origin&&m.positions===origin.positions&&
          m.indices===origin.indices&&m.triangleCount===origin.triangleCount:!m)};
    },[copy.hash,outer.hash,object]);
    assert.deepEqual(state,{source:object,record:object,shared:true},name);
    assert.deepEqual([journal.undoDepth,journal.redoDepth],depth,name);
    if(depth[0]+depth[1])assert.ok(journal.historyBytes<1024,name+' retained an unrelated mesh or UI snapshot');
    checks.push({name,pass:true});
  };
  const field=page.locator('#attrContent .cloner-object-drop[data-field="object"]');
  for(const cancel of [true,false]){
    const box=await field.boundingBox();
    await page.locator('#row-'+square.id+' .ob-name').hover();
    await page.mouse.down();
    await page.mouse.move(box.x+box.width/2,box.y+box.height/2,{steps:8});
    if(cancel)await page.keyboard.press('Escape');
    await page.mouse.up();
    await verify(cancel?'Cancel Instance drop':'Rebind nested instances',cancel?triangle.hash:square.hash,cancel?[0,0]:[1,0]);
  }
  await page.keyboard.press('Control+z');
  await verify('Undo nested binding',triangle.hash,[0,1]);
  await page.keyboard.press('Control+y');
  await verify('Redo nested binding',square.hash,[1,0]);
  await field.press('Delete');
  await verify('Clear Object field','',[2,0]);
  await page.keyboard.press('Control+z');
  await verify('Undo clear',square.hash,[1,1]);
  await call('scene.new');
  return {pass:true,checks};
}

// Instance files
const {instanceFileChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function instanceFileChecks(page){
const report={pass:false,checks:[],errors:[],timings:[],sourceSHA256:createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex')};
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
const check=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,detail});console.log((pass?'PASS ':'FAIL ')+name);assert.ok(pass,name+': '+JSON.stringify(detail));};
const write=async(name,base64)=>page.evaluate(async({name,base64})=>{let dir=__linkedRoot;const parts=name.split('/');for(const p of parts.slice(0,-1))dir=await dir.getDirectoryHandle(p,{create:true});const h=await dir.getFileHandle(parts.at(-1),{create:true}),w=await h.createWritable();await w.write(Uint8Array.from(atob(base64),c=>c.charCodeAt(0)));await w.close();},{name,base64});
const inspect=()=>call('scene.inspect'),object=async hash=>(await inspect()).objects.find(o=>o.hash===hash);
const near=(a,b)=>a?.length===b?.length&&a.every((v,i)=>Math.abs(v-b[i])<1e-5);
let host,hostDirectory;
page.on('pageerror',e=>report.errors.push(e.stack));
try{
 await page.evaluate(()=>{window.__linkedGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__linkedGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});
 await page.evaluate(async()=>{window.__linkedRoot=await navigator.storage.getDirectory();});
 const template=await call('scene.create',{type:'cube',params:{'size x':20,'size y':30,'size z':40}}),red=await call('material.create',{name:'Linked red',params:{h:15,s:80,l:75}});await call('material.assign',{id:template.hash,material:red.uid});const author=await call('authorData.get',{owner:'scene'});await call('authorData.replace',{owner:'scene',expected:{epoch:author.epoch,revision:author.data.revision},records:[{id:'ef'.repeat(16),revision:0,name:'Model source',kind:'source',refs:[],payload:{language:'text',text:'Linked model authoring'}}]});const first=await call('scene.export',{includeData:true});await write('part.hash',first.base64);
 for(const format of ['stl','glb','ply','vtk','3mf']){const exported=await call('scene.export',{format,includeData:true});await write('format.'+format,exported.base64);}
 await call('scene.update',{id:template.hash,params:{'size x':45}});const second=await call('scene.export',{includeData:true});
 await page.evaluate(()=>{
  window.__pickerCalls=[];
  window.showOpenFilePicker=async options=>{
   __pickerCalls.push({type:'file',active:navigator.userActivation.isActive,extensions:Object.values(options.types?.[0]?.accept||{}).flat()});
   if(!__pickerPath)throw new DOMException('Cancelled','AbortError');
   let dir=__linkedRoot;const parts=__pickerPath.split('/');
   for(const part of parts.slice(0,-1))dir=await dir.getDirectoryHandle(part);
   return [await dir.getFileHandle(parts.at(-1))];
  };
  window.showDirectoryPicker=async()=>{
   __pickerCalls.push({type:'directory',active:navigator.userActivation.isActive});
   return __linkedRoot.getDirectoryHandle(window.__pickerDirectory||'gltf-source');
  };
 });
 const choose=async(owner,path)=>{
  await page.evaluate(path=>window.__pickerPath=path,path);
  await call('scene.select',{ids:[owner.hash]});
  await page.locator('#tabAttributes').click();
  await page.locator('[data-instance-file]').click();
  if(path)await page.waitForFunction(({hash,path})=>{
   const n=frameNodeByHash(hash);return n?.params.file.split('/').at(-1)===path.split('/').at(-1)&&
    frameFiles.state(n).status!=='pending'&&!frameFiles.busy&&!document.getElementById('app').inert;
  },{hash:owner.hash,path},{timeout:20000});
 };
 const empty=()=>call('scene.create',{type:'instance'});
 const stateOf=hash=>page.evaluate(hash=>frameFiles.state(frameNodeByHash(hash)),hash);
 const waitBounds=(hash,x)=>page.waitForFunction(({hash,x})=>{
  const n=frameNodeByHash(hash),m=frameEngine.scene.meshes.find(m=>m.hashId===hash);
  return n&&!n.fileError&&m&&Math.abs(m.localBoundsMax[0]-x)<1e-4;
 },{hash,x},{timeout:15000});
 await write('direct-a/part.hash',first.base64);await write('direct-b/part.hash',second.base64);
 await call('scene.new');const direct=await empty();await choose(direct,'direct-a/part.hash');await waitBounds(direct.hash,20);
 const calls=await page.evaluate(()=>__pickerCalls.slice()),modelTypes=['hash','stl','obj','gltf','glb','ply','vtk','3mf','svg','step','stp','dxf'];
 check('First Choose file opens a file picker on the click and offers every model format',calls.length===1&&calls[0].type==='file'&&calls[0].active&&modelTypes.every(ext=>calls[0].extensions.includes('.'+ext)),calls);
 const original=await stateOf(direct.hash);await choose(direct,null);
 check('Cancelling the file picker preserves the assigned source',(await stateOf(direct.hash)).source===original.source&&!await page.locator('[data-instance-folder]').isVisible());
 const duplicateDirect=await empty();await choose(duplicateDirect,'direct-a/part.hash');await waitBounds(duplicateDirect.hash,20);
 const other=await empty();await choose(other,'direct-b/part.hash');await waitBounds(other.hash,45);
 check('Two choices of one file share geometry and equal filenames in different folders stay distinct',(await stateOf(duplicateDirect.hash)).root===original.root&&(await stateOf(other.hash)).root!==original.root);
 const pickedSaved=await call('scene.export',{includeData:true});
 await write('direct-a/part.hash',second.base64);await waitBounds(direct.hash,45);await waitBounds(duplicateDirect.hash,45);
 check('A directly chosen HASH updates all its placements without a folder grant',(await stateOf(direct.hash)).version!==original.version&&!(await call('instance.files')).mounts.length);
 await choose(direct,'direct-b/part.hash');await page.waitForFunction(([a,b])=>frameFiles.state(frameNodeByHash(a)).source===frameFiles.state(frameNodeByHash(b)).source,[direct.hash,other.hash]);
 await call('edit.history',{action:'undo'});check('Undo after choosing a different file restores the exact previous handle',(await stateOf(direct.hash)).source===original.source);
 const binary=new Float32Array([0,0,0,.01,0,0,0,.02,0]),gltf={asset:{version:'2.0'},buffers:[{uri:'triangle.bin',byteLength:36}],bufferViews:[{buffer:0,byteLength:36}],accessors:[{bufferView:0,componentType:5126,count:3,type:'VEC3'}],meshes:[{primitives:[{attributes:{POSITION:0}}]}],nodes:[{mesh:0}],scenes:[{nodes:[0]}],scene:0};
 await write('gltf-source/triangle.bin',Buffer.from(binary.buffer).toString('base64'));await write('gltf-source/triangle.gltf',Buffer.from(JSON.stringify(gltf)).toString('base64'));
 await call('scene.new');const directGLTF=await empty();await choose(directGLTF,'gltf-source/triangle.gltf');
 await page.locator('[data-instance-folder]').waitFor({state:'visible'});
 check('A glTF with ungranted resources asks for its source folder only after the model is chosen',!!(await stateOf(directGLTF.hash)).error&&await page.evaluate(()=>__pickerCalls.every(c=>c.type==='file')));
 const idleImports=await page.evaluate(async()=>{
  const original=frameEngine.loadFileSource;let count=0;
  frameEngine.loadFileSource=(...args)=>{count++;return original(...args);};
  try{await frameAI.call('instance.files');await frameAI.call('scene.inspect');return count;}
  finally{frameEngine.loadFileSource=original;}
 });
 check('A missing folder leaves the importer idle while the rest of the assembly is inspected',idleImports===0,idleImports);
 await page.locator('[data-instance-folder]').click();await waitBounds(directGLTF.hash,10);
 const beforeBin=await stateOf(directGLTF.hash),cursor=(await call('scene.file')).sync.cursor;
 binary[3]=.021;await write('gltf-source/triangle.bin',Buffer.from(binary.buffer).toString('base64'));
 const notification=await call('scene.file.wait',{after:cursor,timeoutMs:12000});await waitBounds(directGLTF.hash,21);
 check('Editing only the external BIN refreshes geometry and notifies the assembly with a new content version',beforeBin.version!==(await stateOf(directGLTF.hash)).version&&notification.lastChange?.kind==='linked'&&!await page.locator('[data-instance-folder]').isVisible(),notification);
 binary[3]=.01;
 await call('scene.new');const fallback=await empty();await page.evaluate(()=>{window.__nativePicker=window.showOpenFilePicker;window.showOpenFilePicker=undefined;});
 await call('scene.select',{ids:[fallback.hash]});await page.locator('#tabAttributes').click();
 const inputEvent=page.waitForEvent('filechooser');await page.locator('[data-instance-file]').click();const chooser=await inputEvent;
 await chooser.setFiles([{name:'fallback.gltf',mimeType:'model/gltf+json',buffer:Buffer.from(JSON.stringify(gltf))},{name:'triangle.bin',mimeType:'application/octet-stream',buffer:Buffer.from(binary.buffer)}]);
 await waitBounds(fallback.hash,10);const fallbackSaved=await call('scene.export',{includeData:true});await page.evaluate(()=>window.showOpenFilePicker=window.__nativePicker);
 check('The standard browser file chooser accepts a glTF and binary companion together',(await stateOf(fallback.hash)).status==='ready');
 await write('gltf-source/inner.hash',first.base64);
 await call('scene.new');await call('scene.create',{type:'instance',params:{file:'inner.hash'}});
 const subfile=await call('scene.export',{includeData:true});
 await write('subassembly/outer.hash',subfile.base64);await write('subassembly/inner.hash',second.base64);
 await call('scene.new');const nested=await empty();await choose(nested,'subassembly/outer.hash');
 await page.evaluate(()=>window.__pickerDirectory='subassembly');
 await page.locator('[data-instance-folder]').click();await waitBounds(nested.hash,45);
 check('Choosing a nested HASH reads its relative parts from the explicitly granted source folder',(await stateOf(nested.hash)).status==='ready');
 await page.evaluate(async()=>{const dir=await __linkedRoot.getDirectoryHandle('subassembly');await dir.removeEntry('inner.hash');});
 await page.waitForFunction(hash=>!!frameNodeByHash(hash)?.fileError,nested.hash,{timeout:12000});
 check('A missing nested part marks the visible assembly and keeps its last geometry',(await object(nested.hash)).bounds?.max[0]===45);
 await write('subassembly/inner.hash',first.base64);await waitBounds(nested.hash,20);
 check('Restoring the nested part clears the assembly error',(await stateOf(nested.hash)).status==='ready');
 await call('scene.new');const emptyProject=await call('scene.export',{includeData:true});
 await write('portable/assembly/root.hash',emptyProject.base64);await write('portable/parts/chassis.hash',first.base64);
 await page.evaluate(()=>{window.__pickerDirectory='portable';window.__pickerPath='portable/assembly/root.hash';});
 await page.locator('#btnOpen').click();await page.waitForFunction(()=>document.title==='Frame - root.hash'&&!document.getElementById('app').inert&&FrameProjectFile.status().state==='current');
 const portable=await empty();await choose(portable,'portable/parts/chassis.hash');await waitBounds(portable.hash,20);
 await page.locator('#frame-project-folder').click();await page.waitForFunction(hash=>frameNodeByHash(hash)?.params.file==='../parts/chassis.hash'&&!frameNodeByHash(hash).fileMount&&frameFiles.state(frameNodeByHash(hash)).status==='ready'&&!frameFiles.busy&&!document.getElementById('app').inert,portable.hash,{timeout:10000});
 await call('scene.save');const assemblyBytes=await page.evaluate(async()=>{
  const project=await __linkedRoot.getDirectoryHandle('portable'),folder=await project.getDirectoryHandle('assembly'),handle=await folder.getFileHandle('root.hash');
  return btoa(String.fromCharCode(...new Uint8Array(await (await handle.getFile()).arrayBuffer())));
 });
 const peer=await page.context().browser().newContext({deviceScaleFactor:1});
 try{
  const viewer=await peer.newPage();await viewer.goto(page.url());await ready(viewer);
  await viewer.evaluate(async({assembly,part})=>{
   const root=await navigator.storage.getDirectory(),project=await root.getDirectoryHandle('other-copy',{create:true});
   for(const [dir,name,base64] of [['assembly','root.hash',assembly],['parts','chassis.hash',part]]){
    const folder=await project.getDirectoryHandle(dir,{create:true}),handle=await folder.getFileHandle(name,{create:true}),out=await handle.createWritable();
    await out.write(Uint8Array.from(atob(base64),c=>c.charCodeAt(0)));await out.close();
   }
   window.showOpenFilePicker=async()=>[await (await project.getDirectoryHandle('assembly')).getFileHandle('root.hash')];
   window.showDirectoryPicker=async()=>project;
  },{assembly:assemblyBytes,part:first.base64});
  await viewer.locator('#btnOpen').click();await viewer.locator('#frame-project-folder').click();
  await viewer.waitForFunction(hash=>frameEngine.scene.meshes.some(m=>m.hashId===hash&&m.localBoundsMax?.[0]===20),portable.hash,{timeout:15000});
  check('An independent browser profile opens the assembly in a different folder using the saved relative part path',await viewer.evaluate(hash=>frameNodeByHash(hash).params.file==='../parts/chassis.hash'&&frameFiles.state(frameNodeByHash(hash)).status==='ready',portable.hash));
 }finally{await peer.close();await page.bringToFront();}
 await call('scene.new');const unsaved=await empty();await choose(unsaved,'portable/parts/chassis.hash');const unsavedLink=await stateOf(unsaved.hash);
 const failedSave=await page.evaluate(async()=>{
  const project=await __linkedRoot.getDirectoryHandle('portable'),folder=await project.getDirectoryHandle('assembly'),target=await folder.getFileHandle('new-assembly.hash',{create:true});
  target.createWritable=async()=>({write:async()=>{},close:async()=>{throw Error('Simulated disk write failure');},abort:async()=>{}});
  try{await FrameProjectFile.save(target);return null;}catch(error){return error.message;}
 });
 check('A failed first save preserves the live instance path and source',/Simulated disk write failure/.test(failedSave)&&(await stateOf(unsaved.hash)).file===unsavedLink.file&&(await stateOf(unsaved.hash)).source===unsavedLink.source,failedSave);
 await page.evaluate(()=>{window.showSaveFilePicker=async()=>{const project=await __linkedRoot.getDirectoryHandle('portable'),folder=await project.getDirectoryHandle('assembly');return folder.getFileHandle('new-assembly.hash',{create:true});};});
 await page.locator('#btnSave').click();await page.waitForFunction(()=>document.title==='Frame - new-assembly.hash'&&!document.getElementById('app').inert);
 await call('scene.new');await page.evaluate(()=>window.__pickerPath='portable/assembly/new-assembly.hash');await page.locator('#btnOpen').click();
 await waitBounds(unsaved.hash,20);
 check('Saving a new assembly writes a portable path relative to its location on disk',await page.evaluate(hash=>frameNodeByHash(hash).params.file==='../parts/chassis.hash'&&!frameNodeByHash(hash).fileMount,unsaved.hash));

 await page.evaluate(()=>frameFiles.attachDirectory(__linkedRoot));
 await call('scene.new');const started=performance.now(),instance=await call('scene.create',{type:'instance',params:{file:'part.hash'}});let linked=await object(instance.hash);report.debug={linked,files:await call('instance.files')};
 check('Native folder source loads an editable HASH through Instance',linked.file?.status==='ready'&&linked.bounds?.max[0]===20,report.debug);check('Object stays empty for a file source',linked.params.object==='');
 check('Source document authoring stays scoped to its native definition',await page.evaluate(hash=>frameFiles.source(frameNodeByHash(hash)).authorData?.records.some(r=>r.payload.text==='Linked model authoring'),instance.hash)&&!(await call('authorData.get',{owner:'scene'})).data.records.length);
 const countBefore=(await inspect()).objects.length,rejected=await page.evaluate(async hash=>{const errors=[];for(const [name,args]of [['scene.create',{type:'instance',params:{file:'part.hash',object:hash}}],['scene.update',{id:hash,name:'Must not change',params:{file:'unsupported.txt'}}]])try{await frameAI.call(name,args);}catch(e){errors.push(e.code);}return errors;},instance.hash);check('Invalid source changes reject before any mutation',rejected.length===2&&rejected.every(e=>e==='INVALID_ARGUMENT')&&(await inspect()).objects.length===countBefore&&(await object(instance.hash)).name===linked.name,rejected);
 check('Only one File control is added',await page.locator('[data-instance-file]').count()===1&&await page.locator('[data-instance-file]').textContent()==='part.hash');
 await call('transform.apply',{ids:[instance.hash],position:[100,20,30],rotation:[0,0,15]});const placement=(await object(instance.hash)).matrix;
 const duplicate=await call('scene.create',{type:'instance',params:{file:'part.hash'}}),sourceA=await page.evaluate(hash=>frameFiles.source(frameNodeByHash(hash)).nativeHash,instance.hash),sourceB=await page.evaluate(hash=>frameFiles.source(frameNodeByHash(hash)).nativeHash,duplicate.hash);check('Repeated files share one native source',sourceA===sourceB);
 const saved=await call('scene.export',{includeData:true});check('Linked HASH does not embed source geometry',saved.bytes<first.bytes+2500,{linked:saved.bytes,source:first.bytes});
 await write('part.hash',second.base64);await page.waitForFunction(hash=>frameFiles.state(frameNodeByHash(hash)).version!==null&&frameFiles.source(frameNodeByHash(hash))&&frameEngine.scene.meshes.some(m=>m.hashId===hash&&m.localBoundsMax?.[0]===45),instance.hash,{timeout:15000});linked=await object(instance.hash);
 check('File changes automatically update all placements',linked.bounds&&near(linked.matrix,placement)&&(await object(duplicate.hash)).bounds.max[0]===45,{linked,duplicate:await object(duplicate.hash)});
 await page.evaluate(()=>__linkedRoot.removeEntry('part.hash'));await page.waitForFunction(hash=>!!frameNodeByHash(hash)?.fileError,instance.hash,{timeout:10000});
 check('Missing file marks Instance red and retains last complete geometry',await page.locator('#row-'+linked.id+' .ob-name').evaluate(el=>el.style.getPropertyValue('--object-color'))==='#ff5555'&&!!(await object(instance.hash)).bounds);
 await write('part.hash',second.base64);await page.waitForFunction(hash=>!frameFiles.state(frameNodeByHash(hash)).error,instance.hash,{timeout:10000});check('Recreated files recover automatically',!(await object(instance.hash)).buildError);
 await call('scene.open',{name:'linked.hash',base64:saved.base64});linked=await object(instance.hash);check('Linked Instance and native folder grant survive HASH reopen',linked.file?.status==='ready'&&near(linked.matrix,placement),linked);
 const conflict=await page.evaluate(async([id,object])=>{
  try{await frameAI.call('scene.update',{id,params:{file:'part.hash',object}});return null;}catch(error){return error.code;}
 },[instance.hash,duplicate.hash]);
 const unchanged=await object(instance.hash);
 check('Object and File together reject without replacing the linked source',conflict==='INVALID_ARGUMENT'&&unchanged.params.file==='part.hash'&&unchanged.params.object==='',conflict);
 for(const params of [{object:duplicate.hash},{file:'',object:duplicate.hash}]){
  await call('scene.update',{id:instance.hash,params});
  const switched=await object(instance.hash);
  check('Assigning Object clears File and keeps the chosen source',switched.params.file===''&&switched.params.object===duplicate.hash,switched.params);
  await call('edit.history',{action:'undo'});check('Undo restores linked source',(await object(instance.hash)).params.file==='part.hash');
 }
 check('Undo retains current linked-source material identities',await page.evaluate(hash=>{const source=frameFiles.source(frameNodeByHash(hash));return nodes.filter(n=>n.fileSource===source.fileSource).some(n=>n.tags.some(t=>t.kind==='material'&&materials[t.material]?.name==='Linked red'));},instance.hash));
 const converted=await call('scene.connect',{ids:[instance.hash]});report.converted=converted;linked=await object(instance.hash);check('Make Editable unpacks to a placed native group',linked.type==='group'&&near(linked.matrix,placement),linked);
 check('Make Editable retains parametric source objects',(await inspect()).objects.some(n=>n.type==='cube'&&n.params['size x']===45&&!n.file));
 await call('edit.history',{action:'undo'});check('Unpack has one Undo',(await object(instance.hash)).type==='instance');await call('edit.history',{action:'redo'});check('Unpack Redo restores local hierarchy',(await object(instance.hash)).type==='group');
 await call('scene.delete',{ids:[duplicate.hash]});const standalone=await call('scene.export',{includeData:true});await page.evaluate(()=>__linkedRoot.removeEntry('part.hash'));await call('scene.open',{base64:standalone.base64,name:'standalone.hash'});check('Unpacked HASH reopens without its external file',(await object(instance.hash)).type==='group'&&!(await call('instance.files')).instances.length);
 await write('cube.hash',first.base64);await write('parts/cube.hash',second.base64);await call('scene.new');const child=await call('scene.create',{type:'instance',params:{file:'cube.hash'}});await call('transform.apply',{ids:[child.hash],position:[5,0,0]});const sub=await call('scene.export',{includeData:true});await write('parts/sub.hash',sub.base64);await call('scene.new');const outer=await call('scene.create',{type:'instance',params:{file:'parts/sub.hash'}});check('Nested files resolve relative to their containing file',(await object(outer.hash)).bounds?.max[0]===50,await object(outer.hash));
 await call('scene.convert',{id:outer.hash});check('API Make Editable recursively removes external dependencies',!(await call('instance.files')).instances.length&&(await inspect()).objects.some(n=>n.type==='cube'&&n.params['size x']===45));await call('edit.history',{action:'undo'});check('API unpack has one Undo',(await object(outer.hash)).type==='instance');await call('edit.history',{action:'redo'});check('API unpack Redo restores editable authoring',(await object(outer.hash)).type==='group');
 await call('scene.new');const cycle=await call('scene.create',{type:'instance',params:{file:'cycle.hash'}}),cycleData=await call('scene.export',{includeData:true});await write('cycle.hash',cycleData.base64);await page.waitForFunction(hash=>!frameFiles.busy&&!document.getElementById('app').inert&&/Cyclic/i.test(frameFiles.state(frameNodeByHash(hash)).error||''),cycle.hash,{timeout:10000});check('Linked-file cycles fail without recursion or partial publication',(await object(cycle.hash)).file.root===null&&/Cyclic/i.test((await object(cycle.hash)).file.error));
 const textFiles={obj:'v 0 0 0\nv 10 0 0\nv 0 20 0\nf 1 2 3\n',svg:'<svg xmlns="http://www.w3.org/2000/svg" width="10mm" height="20mm" viewBox="0 0 10 20"><path d="M0 0 L10 0 L10 20 L0 20 Z"/></svg>'};for(const [ext,text]of Object.entries(textFiles))await write('format.'+ext,Buffer.from(text).toString('base64'));
 for(const [ext,path]of [['step','step/cube-units-cube-mm.step'],['stp','step/cube-10x10mm-Cube-10x10.stp'],['dxf','dxf/3dface.dxf']])await write('format.'+ext,(await readFile(new URL('scenes/'+path,import.meta.url))).toString('base64'));
 for(const ext of ['obj','stl','glb','ply','vtk','3mf','svg','step','stp','dxf']){await call('scene.new');const linked=await empty();await choose(linked,'format.'+ext);const state=await object(linked.hash);check('File source uses the native '+ext.toUpperCase()+' importer',state.file?.status==='ready'&&!!state.bounds&&!state.buildError,state.file);}
 await write('triangle.bin',Buffer.from(binary.buffer).toString('base64'));await write('triangle.gltf',Buffer.from(JSON.stringify(gltf)).toString('base64'));await call('scene.new');const external=await call('scene.create',{type:'instance',params:{file:'triangle.gltf'}});check('glTF resolves external binary resources from the project folder',Math.abs((await object(external.hash)).bounds?.max[0]-10)<1e-5,await object(external.hash));
 binary[3]=.015;await write('triangle.bin',Buffer.from(binary.buffer).toString('base64'));await page.waitForFunction(hash=>{const n=frameNodeByHash(hash),m=frameEngine.scene.meshes.find(m=>m.hashId===hash);return n&&!n.fileError&&m&&Math.abs(m.localBoundsMax[0]-15)<1e-4;},external.hash,{timeout:10000});check('External resource edits also trigger automatic updates',Math.abs((await object(external.hash)).bounds.max[0]-15)<1e-4);
 const persistent=await call('scene.export',{includeData:true});await call('scene.new');hostDirectory=await mkdtemp(join(tmpdir(),'frame-linked-source-'));const hostPath=join(hostDirectory,'source.hash');await writeFile(hostPath,Buffer.from(first.base64,'base64'));host=await startFileHost({paths:[hostPath],origin:new URL(page.url()).origin});await call('scene.host.connect',{url:host.url,token:host.token});const hostInstance=await call('scene.create',{type:'instance',params:{file:hostPath}});check('Authorized local host supports file sources',(await object(hostInstance.hash)).bounds?.max[0]===20);await writeFile(hostPath,Buffer.from(second.base64,'base64'));await page.waitForFunction(hash=>frameEngine.scene.meshes.some(m=>m.hashId===hash&&m.localBoundsMax[0]===45),hostInstance.hash,{timeout:10000});check('Host metadata automatically detects external saves',(await object(hostInstance.hash)).bounds.max[0]===45);await call('scene.new');await call('scene.host.disconnect');await host.close();host=null;
 await call('scene.create',{type:'car'});const stock=await call('scene.export',{includeData:true});await write('stock.hash',stock.base64);await call('scene.new');const stockLink=await call('scene.create',{type:'instance',params:{file:'stock.hash'}}),stockObject=await object(stockLink.hash);check('Linked HASH finishes lazy native stock geometry before publication',stockObject.file.status==='ready'&&stockObject.mesh?.triangles>100&&!stockObject.buildError,stockObject);const stockLinked=await call('scene.export',{includeData:true});check('Linked stock saves only its reference',stockLinked.bytes<stock.bytes+2500,{source:stock.bytes,linked:stockLinked.bytes});
 // Rapidly click a reflected FastPatch cylinder inside a File Instance whose pivot is behind the camera and AABB surrounds the viewport.
 await call('scene.new');const cyl=await call('scene.create',{type:'cylinder',params:{diameter:20,height:600}});await call('transform.apply',{ids:[cyl.hash],position:[0,0,500]});
 await call('scene.create',{type:'symmetry',inputs:[cyl.hash],params:{X:false,Y:false,Z:true}});
 const symFile=await call('scene.export',{includeData:true});await write('sym-cyl.hash',symFile.base64);
 await call('scene.new');const symLink=await call('scene.create',{type:'instance',params:{file:'sym-cyl.hash'}});
 await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:symLink.hash});
 // The eye is at Z=-350. Look towards -Z so the reflected surface is in front and the placement pivot stays behind.
 const camAtCyl=[Math.PI,0,1,0,0,0,300,-500,0,300,-350,150];
 await call('view.set',{index:0,single:true,camera:camAtCyl});
 const hitPt=(await call('view.project',{point:[0,300,-500]})).screen;
 check('Reflected cylinder projects in front of the eye with the placement pivot behind it',hitPt?.every(Number.isFinite)&&(await call('view.project',{id:symLink.hash,point:[0,0,0]})).screen===null,{hitPt});
 for(let k=0;k<5;k++){
  await call('scene.select',{ids:[]});
  await page.mouse.click(hitPt[0],hitPt[1]);
  await page.waitForFunction(h=>[...selected].some(id=>node(id)?.nativeHash===h),symLink.hash,{timeout:3000});
  const hasFlash=await page.evaluate(()=>!!document.querySelector('#frame-gizmo .frame-bounds-flash')?.getAttribute('d'));
  check('Rapid File Instance click '+k+' selects and flashes yellow bounds',hasFlash,{k,hitPt});
 }
 report.gpu=await page.evaluate(async()=>{await frameEngine.renderer.device.queue.onSubmittedWorkDone();return {validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:__linkedGPU};});check('No GPU errors across linked-file workflows',!report.gpu.validation&&!report.gpu.uncaptured.length,report.gpu);await page.reload();await ready(page);await page.evaluate(()=>{window.__linkedReloadGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__linkedReloadGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});await call('scene.open',{name:'persistent.hash',base64:persistent.base64});check('Folder handles and relative links survive a PWA reload',(await object(external.hash)).file?.status==='ready',await object(external.hash));await call('scene.open',{name:'direct-links.hash',base64:pickedSaved.base64});check('Direct file handles survive an application reload and reopen their exact sources',(await stateOf(direct.hash)).source===original.source&&(await object(direct.hash)).bounds?.max[0]===45&&(await stateOf(other.hash)).source!==original.source);
 await call('scene.open',{name:'fallback-links.hash',base64:fallbackSaved.base64});check('Browser-selected model and sidecar snapshots survive a reload',Math.abs((await object(fallback.hash)).bounds?.max[0]-10)<1e-4);
 report.reloadGPU=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:__linkedReloadGPU}));check('Reloaded source has no GPU errors',!report.reloadGPU.validation&&!report.reloadGPU.uncaptured.length,report.reloadGPU);
 report.timings.push({name:'File source workflows',ms:performance.now()-started});check('No browser errors',!report.errors.length,report.errors);report.pass=true;
}catch(error){report.error=error.stack;}finally{await host?.close();if(hostDirectory){await rm(join(hostDirectory,'source.hash'),{force:true});await rmdir(hostDirectory);}}return report;
}
  return {instanceFileChecks};
})();
export {instanceFileChecks};

// Instance extrude
export async function instanceExtrudeChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},timed=async(name,limit,fn)=>{const at=performance.now(),result=await fn(),ms=performance.now()-at;timings.push({name,ms,limit});check(name+' completed-operation budget',ms<limit,{ms,limit});return result;},state=async id=>(await call('scene.inspect')).objects.find(n=>n.hash===id),mesh=id=>call('diagnostics.mesh',{id,geometry:true}),near=(a,b,eps=.02)=>a.length===b.length&&a.every((v,i)=>Math.abs(v-b[i])<eps),expectError=async(name,tool,args)=>{const error=await page.evaluate(async([tool,args])=>{try{await frameAI.call(tool,args);return null;}catch(e){return {code:e.code,message:e.message};}},[tool,args]);check(name,error?.code==='INVALID_ARGUMENT',error);};
 const rectangle=(w,h)=>({version:2,approximation:{angle:10},next:10,vertices:{a:[0,0,0],b:[w,0,0],c:[w,h,0],d:[0,h,0]},segments:{ab:{id:'ab',a:'a',b:'b',ha:[0,0,0],hb:[0,0,0],sequence:'q'},bc:{id:'bc',a:'b',b:'c',ha:[0,0,0],hb:[0,0,0],sequence:'q'},cd:{id:'cd',a:'c',b:'d',ha:[0,0,0],hb:[0,0,0],sequence:'q'},da:{id:'da',a:'d',b:'a',ha:[0,0,0],hb:[0,0,0],sequence:'q'}},sequences:[{id:'q',closed:true,first:'a',segments:['ab','bc','cd','da']}],freeHandles:{}});
 // Affine fixture setup uses native frame publication and normal Undo, not a second geometry model.
 const place=(hash,matrix,pivot)=>page.evaluate(async({hash,matrix,pivot})=>{const n=nodes.find(n=>n.nativeHash===hash);commit(()=>{n.creationFrame=matrix;if(pivot)n.creationPivot=pivot;});await FrameSpline.flush();await frameEngine.replicaQueue;return frameAI.call('scene.inspect');},{hash,matrix,pivot}),identity=(x=0,y=0,z=0)=>[1,0,0,0,1,0,0,0,1,x,y,z];
 try{
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid'});
  const sheet=await call('scene.create',{type:'group',name:'S1'}),source=await call('scene.create',{type:'spline',name:'X0',parent:sheet.hash});await call('spline.replace',{id:source.hash,data:rectangle(1480,1512)});await place(sheet.hash,identity(6000,700,0));await place(source.hash,identity(50,30,0),identity(5,7,0));
  const sourceBefore=await state(source.hash),material=await call('material.create',{name:'Ply',params:{h:40,s:25,l:55}}),panels=[],copies=[];
  await timed('Build six native Instance panels by both construction paths',12000,async()=>{for(let i=0;i<6;i++){
   const copy=await call('scene.create',{type:'instance',name:'i'+i,params:{object:source.hash}});await place(copy.hash,identity(i*1700,0,200));let panel;
   if(i<3)panel=await call('scene.create',{type:'extrude',name:'e'+i,inputs:[copy.hash],params:{offset:21}});
   else{panel=await call('scene.create',{type:'extrude',name:'e'+i,params:{offset:21}});await call('material.assign',{id:panel.hash,material:material.uid});check('Empty Extrude '+i+' owns its material without creating geometry',!(await state(panel.hash)).mesh&&(await state(panel.hash)).tags.some(t=>t.kind==='material'));await call('scene.update',{id:copy.hash,parent:panel.hash});}
   await call('material.assign',{id:panel.hash,material:material.uid});panels.push(panel.hash);copies.push(copy.hash);
  }});
  for(let i=0;i<6;i++){const n=await state(panels[i]),m=await mesh(panels[i]);check('Panel '+i+' is a live 21 mm native extrusion of the one X0 cage',!n.buildError&&n.type==='extrude'&&m.finite&&m.indicesValid&&Math.abs(Math.abs(m.signedVolume)/(1480*1512*21)-1)<1e-6,{n,m});check('Panel '+i+' uses occurrence placement and source pivot',near(m.bounds.min,[i*1700-5,-7,200])&&near(m.bounds.max,[i*1700+1475,1505,221]),m.bounds);check('Panel '+i+' keeps the material on the actual generator',n.tags.some(t=>t.kind==='material')&&(await state(copies[i])).tags.length===0);}
  let scene=await call('scene.inspect');check('Source stays on S1 with no extra editable spline or polygon object',scene.objects.filter(n=>n.type==='spline').length===1&&!scene.objects.some(n=>n.type==='mesh')&&(await state(source.hash)).parent===sheet.hash&&near((await state(source.hash)).matrix,sourceBefore.matrix),scene.objects.map(n=>({name:n.name,type:n.type,parent:n.parent})));
  const visible=await page.evaluate(({source,copies})=>({source:frameEngine.splineDisplays.get(source)?.consumed,copies:frameEngine.scene.curveReplicas.filter(m=>copies.includes(m.hashId)).map(m=>m.frameVisible)}),{source:source.hash,copies});check('Stock outline remains unconsumed while generator input occurrences are hidden',visible.source===false&&visible.copies.length===6&&visible.copies.every(v=>v===false),visible);
  const original=(await mesh(panels[0])).positionsSHA256;
  await timed('Edit X0 and rebuild all six dependent Extrudes',3500,()=>call('spline.replace',{id:source.hash,data:rectangle(1500,1512)}));for(const panel of panels){const m=await mesh(panel);check('Source change reaches '+panel,Math.abs(Math.abs(m.signedVolume)/(1500*1512*21)-1)<1e-6,m.signedVolume);}
  await timed('Undo source change and rebuild six Extrudes',3500,()=>call('edit.history',{action:'undo'}));check('Undo restores exact generated geometry',(await mesh(panels[0])).positionsSHA256===original);await timed('Redo source change and rebuild six Extrudes',3500,()=>call('edit.history',{action:'redo'}));check('Redo restores the new source dimensions',Math.abs(Math.abs((await mesh(panels[0])).signedVolume)/(1500*1512*21)-1)<1e-6);
  // The stock transform is independent of the occurrence placement.
  const beforeMove=await mesh(panels[0]);await timed('Move stock sheet without moving assembled panels',2500,()=>place(sheet.hash,identity(9000,-1200,70)));check('Source world placement cancels in native instance geometry',(await mesh(panels[0])).positionsSHA256===beforeMove.positionsSHA256);
  const native=await call('scene.export',{includeData:true});await timed('HASH reopen restores six live dependencies and materials',6000,()=>call('scene.open',{name:'instance-panels.hash',base64:native.base64}));check('HASH keeps one authored source and six native instances',(await call('scene.inspect')).objects.filter(n=>n.type==='spline').length===1&&(await call('scene.inspect')).objects.filter(n=>n.type==='instance').length===6);await timed('Edit reopened source and rebuild all six panels',3500,()=>call('spline.replace',{id:source.hash,data:rectangle(1520,1512)}));check('Reopened dependency updates geometry',Math.abs(Math.abs((await mesh(panels[5])).signedVolume)/(1520*1512*21)-1)<1e-6);
  // Exact material tag deletion goes through native selection/Delete and history.
  const tag=(await state(panels[0])).tags.find(t=>t.kind==='material').uid;await timed('Remove generator material tag',1500,()=>call('material.remove',{id:panels[0],tag}));check('Only the addressed material tag is removed',!(await state(panels[0])).tags.some(t=>t.uid===tag)&&(await state(panels[1])).tags.some(t=>t.kind==='material'));await call('edit.history',{action:'undo'});check('Undo restores material tag identity',(await state(panels[0])).tags.some(t=>t.uid===tag));await call('edit.history',{action:'redo'});check('Redo removes material tag',(await state(panels[0])).tags.length===0);
  await call('material.assign',{id:sheet.hash,material:material.uid});await call('material.remove',{id:sheet.hash});check('Material tags can also be removed from groups',!(await state(sheet.hash)).tags.some(t=>t.kind==='material'));await call('edit.history',{action:'undo'});check('Group tag removal uses native Undo',(await state(sheet.hash)).tags.some(t=>t.kind==='material'));
  const surface=await call('scene.create',{type:'cube'});await call('scene.convert',{id:surface.hash});await call('scene.convert',{id:surface.hash});const meshCopy=await call('scene.create',{type:'instance',params:{object:surface.hash}});const ignored=await call('scene.create',{type:'extrude',inputs:[meshCopy.hash],params:{offset:21}});check('Polygon-only Instance input leaves a healthy empty Extrude',!ignored.mesh&&!ignored.buildError);await call('scene.update',{id:meshCopy.hash,parent:panels[0]});check('Polygon-only Instance reparent is ignored by spline extrusion',!(await state(panels[0])).buildError);await call('scene.delete',{ids:[ignored.hash]});await call('scene.delete',{ids:[meshCopy.hash,surface.hash]});
  await call('scene.export');await expectError('Reject instance pointing at its consuming Extrude','scene.update',{id:copies[0],params:{object:panels[0]}});await expectError('Reject source group containing its own Instance','scene.update',{id:copies[0],parent:sheet.hash,params:{object:sheet.hash}});const nested=await call('scene.create',{type:'instance',params:{object:copies[1]}});await expectError('Reject chained Instance cycle','scene.update',{id:copies[1],params:{object:nested.hash}});await call('scene.delete',{ids:[nested.hash]});check('Rejected cycle does not change the six original source references',(await state(copies[0])).params.object===source.hash&&(await state(copies[1])).params.object===source.hash);
  // Native affine frame/pivot parity against the renderer's occurrence, including shear/reflection.
  const affine=[-2,0,0,.4,3,0,0,0,.5,120,230,340];await timed('Apply affine occurrence frame and source pivot',2500,()=>place(copies[0],affine));const oracle=await page.evaluate(({copy,panel,source})=>{const occurrence=frameEngine.scene.curveReplicas.find(m=>m.hashId===copy),p=nodes.find(n=>n.nativeHash===panel),s=nodes.find(n=>n.nativeHash===source),generated=FrameSpline.states.get(p.id).data,points=Object.values(generated.vertices),d=s.splineData,M=frameEngine.pluginMath,matrix=M.mul(M.inv(frameEngine.pluginWorld(panel)),M.mul(frameEngine.pluginWorld(copy),occurrence.replicaMatrix)),expected=Object.values(d.vertices).map(p=>M.point(matrix,p));return {expected,points,match:expected.every(p=>points.some(q=>p.every((v,k)=>Math.abs(v-q[k])<.01)))};},{copy:copies[0],panel:panels[0],source:source.hash});
  check('Generator profile matches independently evaluated renderer occurrence corners',oracle.match,oracle);
  check('Affine reflection and shear keep finite positive-size native panel geometry',!(await state(panels[0])).buildError&&(await mesh(panels[0])).finite&&Math.abs(Math.abs((await mesh(panels[0])).signedVolume)/(1520*1512*21*6)-1)<1e-5,oracle);
  await call('scene.select',{ids:panels});await call('view.set',{focusSelection:true});const frames=await timed('Render six live native Instance panels',5000,()=>call('diagnostics.frame',{frames:6}));check('Six panels meet native CPU/GPU frame budgets',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<35&&f.gpuMs>0&&f.gpuMs<80),frames);
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object'});
  const stock=await call('scene.create',{type:'group',name:'Stock'}),outline=await call('scene.create',{type:'spline',parent:stock.hash});await call('spline.replace',{id:outline.hash,data:rectangle(100,80)});await place(stock.hash,identity(1000,2000,3000),identity(10,20,0));await place(outline.hash,identity(40,60,0),identity());
  const groupInstance=await call('scene.create',{type:'instance',params:{object:stock.hash}});await place(groupInstance.hash,identity(200,300,400));const nestedInstance=await call('scene.create',{type:'instance',params:{object:groupInstance.hash}});await place(nestedInstance.hash,identity(500,600,700));const nestedPanel=await timed('Extrude nested group Instance',2500,()=>call('scene.create',{type:'extrude',inputs:[nestedInstance.hash],params:{offset:21}}));check('Nested group Instance is not a direct profile',!(await state(nestedPanel.hash)).mesh);
  await call('scene.update',{id:nestedInstance.hash,params:{object:outline.hash}});
  const ng=await mesh(nestedPanel.hash);check('Direct profile Instance uses the occurrence frame',near(ng.bounds.min,[500,600,700])&&near(ng.bounds.max,[600,680,721]),ng.bounds);
  await call('scene.convert',{id:nestedPanel.hash});const converted=await call('scene.inspect');check('Explicit Make Editable consumes occurrence without deleting external source',converted.objects.some(n=>n.hash===outline.hash&&n.parent===stock.hash)&&!converted.objects.some(n=>n.hash===nestedInstance.hash)&&converted.objects.find(n=>n.hash===nestedPanel.hash).type==='spline_patch');await call('edit.history',{action:'undo'});check('Undo conversion restores live Instance input',(await state(nestedInstance.hash))?.type==='instance'&&(await state(nestedPanel.hash)).type==='extrude');
  await call('scene.new');return {pass:true,checks,timings,frames};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Instance generator children
export async function instanceGeneratorChildrenChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const replicas=id=>call('diagnostics.replicas',{id}),sources=r=>r.copies.map(c=>c.source).sort();
 const expect=async(name,id,hashes)=>{const r=await replicas(id);check(name,r.visible===hashes.length&&r.count===hashes.length&&JSON.stringify(sources(r))===JSON.stringify([...hashes].sort()),r);return r;};
 const timed=async(name,fn)=>{const start=performance.now(),value=await fn(),ms=performance.now()-start;timings.push({name,ms,limit:5000});check(name+' completed-operation budget',ms<5000,{ms});return value;};
 try{
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
  const profile=await call('scene.create',{type:'square'}),extrude=await call('scene.create',{type:'extrude',inputs:[profile.hash],params:{offset:20}});
  const group=await call('scene.create',{type:'group',parent:extrude.hash}),cube=await call('scene.create',{type:'cube',parent:group.hash});
  const mesh=await call('mesh.create',{vertices:[0,0,0,20,0,0,0,20,0],indices:[0,1,2]});await call('scene.update',{id:mesh.hash,parent:extrude.hash});
  const nestedProfile=await call('scene.create',{type:'circle'}),nested=await call('scene.create',{type:'extrude',inputs:[nestedProfile.hash],parent:extrude.hash,params:{offset:7}});
  const copy=await timed('Instance mixed Extrude hierarchy',()=>call('scene.create',{type:'instance',params:{object:extrude.hash}}));
  await expect('Extrude Instance retains independent solid, mesh and nested generator without consumed profiles',copy.hash,[extrude.hash,cube.hash,mesh.hash,nested.hash]);
  const outer=await call('scene.create',{type:'instance',params:{object:copy.hash}});await expect('Nested Instance retains the complete mixed hierarchy',outer.hash,[extrude.hash,cube.hash,mesh.hash,nested.hash]);
  await call('scene.update',{id:group.hash,visible:false});await expect('Hiding an Extrude child Group removes its descendants from Instance',outer.hash,[extrude.hash,mesh.hash,nested.hash]);
  await call('edit.history',{action:'undo'});await expect('Undo restores Extrude child occurrences',outer.hash,[extrude.hash,cube.hash,mesh.hash,nested.hash]);

  await call('scene.new');const patch=await call('scene.create',{type:'cube'});await call('scene.convert',{id:patch.hash});
  const a=await call('scene.create',{type:'cube',params:{'size x':10,'size y':12,'size z':14}}),b=await call('scene.create',{type:'cube',params:{'size x':10,'size y':12,'size z':14}});
  await call('scene.select',{ids:[b.hash]});await call('transform.set',{channel:'position',axis:0,value:30});
  const boolean=await call('scene.create',{type:'boolean',inputs:[a.hash,b.hash],parent:patch.hash,params:{op:'union'}});
  check('Boolean child publishes a healthy surface',!boolean.buildError&&boolean.mesh?.triangles>0,boolean);
  const patchCopy=await timed('Instance Patch with Boolean child',()=>call('scene.create',{type:'instance',params:{object:patch.hash}}));
  await expect('Patch Instance retains independent Boolean output without its operands or patch cage',patchCopy.hash,[patch.hash,boolean.hash]);
  const booleanCopy=await call('scene.create',{type:'instance',parent:patch.hash,params:{object:boolean.hash}});
  await expect('Patch leaves an independent Boolean Instance child visible',booleanCopy.hash,[boolean.hash]);
  await expect('Instance of Patch includes its independent Boolean Instance child',patchCopy.hash,[patch.hash,boolean.hash,boolean.hash]);
  await call('scene.delete',{ids:[booleanCopy.hash]});
  const hidden=await call('scene.create',{type:'group',parent:patch.hash}),hiddenChild=await call('scene.create',{type:'group',parent:hidden.hash});
  const hiddenMesh=await call('mesh.create',{vertices:[0,0,0,10,0,0,0,10,0],indices:[0,1,2],storage:'texture'});await call('scene.update',{id:hiddenMesh.hash,parent:hiddenChild.hash});
  await expect('Visible nested Group contributes its polygon child',patchCopy.hash,[patch.hash,boolean.hash,hiddenMesh.hash]);
  await timed('Hide Patch child Group',()=>call('scene.update',{id:hidden.hash,visible:false}));
  await expect('Hidden Patch Group excludes its entire descendant hierarchy',patchCopy.hash,[patch.hash,boolean.hash]);
  await call('edit.history',{action:'undo'});await expect('Undo restores hidden Group contents',patchCopy.hash,[patch.hash,boolean.hash,hiddenMesh.hash]);
  await call('edit.history',{action:'redo'});await expect('Redo hides Group contents again',patchCopy.hash,[patch.hash,boolean.hash]);
  await call('scene.update',{id:patch.hash,visible:false});await expect('Hiding the referenced root preserves the independent Instance and descendant visibility',patchCopy.hash,[patch.hash,boolean.hash]);
  const saved=await call('scene.export',{includeData:true});await timed('Reopen Instance descendant visibility',()=>call('scene.open',{name:'instance-generator-children.hash',base64:saved.base64}));
  await expect('HASH restores Boolean child and hidden Group policy',patchCopy.hash,[patch.hash,boolean.hash]);
  const frames=await call('diagnostics.frame',{frames:4});check('Native CPU and GPU frames remain within budget',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<35&&f.gpuMs>0&&f.gpuMs<80),frames);
  await call('scene.new');return {pass:true,checks,timings,frames};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// A placed solid must inherit actual visibility even on the compact
// transfer path. An Instance ignores its source root's own eye flag.
export async function placedSolidCopyChecks(page){
  const checks=[];
  try{
    const states=await page.evaluate(async()=>{
      const api=(name,args={})=>frameAI.call(name,args),edit=action=>api('edit.history',{action});
      const create=(type,args)=>api('scene.create',{type,...args});
      await api('scene.new');
      const part=await create('bolt'),group=await create('group');
      const instance=await create('instance',{params:{object:group.hash}});
      await api('scene.update',{id:group.hash,visible:false});
      await api('scene.select',{ids:[part.hash]});
      await edit('clear');
      const read=async()=>{
        const {objects}=await api('scene.inspect');
        const copy=objects.find(o=>o.hash!==part.hash&&o.type==='bolt');
        const m=copy&&frameEngine.scene.meshes.find(m=>!m.replicaMatrix&&m.hashId===copy.hash);
        const r=await api('diagnostics.replicas',{id:instance.hash});
        const status=await edit('status');
        return {order:objects.map(o=>o.hash),copy:copy?.hash,child:!!copy&&copy.parent===group.hash,
          visible:m?.frameVisible,instances:r.visible,source:r.copies[0]?.source,
          depth:[status.undoDepth,status.redoDepth]};
      };
      const before=await read();
      await frameEngine.duplicateRows([part.id],group.id,'child');
      const placed=await read();
      await edit('undo');const undo=await read();
      await edit('redo');const redo=await read();
      await api('scene.update',{id:group.hash,visible:true});const shown=await read();
      await edit('undo');const hidden=await read();
      await edit('undo');const removed=await read();
      await api('scene.new');
      return {before,placed,undo,redo,shown,hidden,removed};
    });
    const {before,placed,undo,redo,shown,hidden,removed}=states;
    assert.ok(placed.copy&&placed.child);
    assert.equal(placed.visible,false);
    assert.equal(placed.instances,1);
    assert.equal(placed.source,placed.copy);
    assert.deepEqual(placed.depth,[1,0]);
    assert.deepEqual(undo,{...before,depth:[0,1]});
    assert.deepEqual(redo,placed);
    assert.deepEqual(shown,{...placed,visible:true,depth:[2,0]});
    assert.deepEqual(hidden,{...placed,depth:[1,1]});
    assert.deepEqual(removed,{...before,depth:[0,2]});
    checks.push({name:'Placed solid, hidden parent, live Instance and both history branches',pass:true});
    return {pass:true,checks,states};
  }catch(error){return {pass:false,checks,error:error.stack};}
}

// Instance symmetry copy
const {instanceSymmetryCopyChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function instanceSymmetryCopyChecks(page){
const report={pass:false,checks:[],errors:[]};
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
const check=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,detail});console.log((pass?'PASS ':'FAIL ')+name);assert.ok(pass,name+': '+JSON.stringify(detail));};
page.on('pageerror',e=>report.errors.push(e.message));
try{
 for(const storage of ['auto','texture']){
  await call('scene.new');const source=await call('mesh.create',{vertices:[-12,-10,0,12,-10,0,12,10,0,-12,10,0],indices:[0,1,2,0,2,3],storage});
  await call('scene.update',{id:source.hash,visible:false});const instance=await call('scene.create',{type:'instance',params:{object:source.hash}});
  await call('transform.apply',{ids:[instance.hash],position:[70,0,0]});const symmetry=await call('scene.create',{type:'symmetry',inputs:[instance.hash],params:{X:true,Y:false,Z:false}});
  await call('view.set',{index:2,single:true,mode:'object',shading:'solid',focus:symmetry.hash});await call('scene.select',{ids:[]});
  const point=(await call('view.project',{point:[-73,-5,0]})).screen;await page.mouse.click(...point);await call('scene.inspect');
  const handle=await page.evaluate(async()=>{await frameEngine.draw(false);return frameEngine.gizmoState.handles.find(h=>h.part==='move0').suggested;});
  const started=performance.now();await page.keyboard.down('Control');await page.mouse.move(...handle);await page.mouse.down();await page.mouse.move(handle[0]+35,handle[1],{steps:5});await page.mouse.up();await page.keyboard.up('Control');const state=await call('scene.inspect');
  const copy=state.objects.find(n=>n.type==='instance'&&n.hash!==instance.hash),replicas=await call('diagnostics.replicas',{id:symmetry.hash});
  report.snapshot={state,replicas};check(storage+' Ctrl+drag creates an Instance',!!copy,copy);check(storage+' copied Instance retains source',copy.params.object===source.hash,copy.params);
  const displayed=await page.evaluate(({copy,symmetry})=>frameEngine.scene.meshes.filter(m=>{if(m.hashId!==symmetry||m.frameVisible===false)return false;for(let s=m.replicaSource;s;s=s.replicaSource)if(s.hashId===copy)return true;return false;}).map(m=>({x:m.frameWorld[12],visible:m.frameVisible})),{copy:copy.hash,symmetry:symmetry.hash});
  check(storage+' copied Instance is visible at its moved position under Symmetry',displayed.length===2&&displayed.every(m=>Math.abs(Math.abs(m.x)-Math.abs(copy.worldMatrix[12]))<1e-7),{copy,displayed});
  check(storage+' copy completes within 3000 ms',performance.now()-started<3000);
  await call('edit.history',{action:'undo'});check(storage+' copy and motion share one Undo',!(await call('scene.inspect')).objects.some(n=>n.hash===copy.hash));
  // Let the copy publish into the gesture before cancelling. The previous
  // Redo must still own its archived resources and exact committed pose.
  await call('scene.select',{ids:[instance.hash]});
  const checkpoint=async()=>{
    const {objects,selection}=await call('scene.inspect');
    const {undoDepth,redoDepth,historyBytes}=await call('edit.history',{action:'status'});
    return {rows:objects.map(o=>[o.hash,o.parent,o.matrix,o.pivot]),selected:selection.objects,
      primary:selection.primary,undoDepth,redoDepth,historyBytes};
  };
  const before=await checkpoint();
  const second=await page.evaluate(async()=>{await frameEngine.draw(false);return frameEngine.gizmoState.handles.find(h=>h.part==='move0').suggested;});
  try{
    await page.keyboard.down('Control');
    await page.mouse.move(...second);await page.mouse.down();
    await page.mouse.move(second[0]+26,second[1],{steps:4});
    await page.waitForFunction(()=>nodes.filter(n=>n.type==='instance').length===2,undefined,{timeout:5000});
    await page.keyboard.press('Escape');
  }finally{await page.mouse.up();await page.keyboard.up('Control');}
  await page.waitForFunction(()=>nodes.filter(n=>n.type==='instance').length===1,undefined,{timeout:5000});
  const cancelled=await checkpoint();
  check(storage+' Escape restores the branch and preserves armed Redo',JSON.stringify(cancelled)===JSON.stringify(before),{before,cancelled});
  await call('edit.history',{action:'redo'});const redone=(await call('scene.inspect')).objects.find(n=>n.hash===copy.hash),afterRedo=await call('diagnostics.replicas',{id:symmetry.hash});check(storage+' Redo restores visible copy',!!redone&&JSON.stringify(redone.matrix)===JSON.stringify(copy.matrix)&&afterRedo.visible===4&&afterRedo.copies.some(m=>Math.abs(Math.abs(m.worldMatrix[12])-Math.abs(redone.worldMatrix[12]))<1e-7),{redone,afterRedo});
 }
 check('No browser errors',!report.errors.length,report.errors);report.pass=true;
}catch(e){report.error=e.stack;}return report;
}
  return {instanceSymmetryCopyChecks};
})();
export {instanceSymmetryCopyChecks};

// Symmetry selection
const {symmetrySelectionChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function symmetrySelectionChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));console.log('PASS '+name);};
 const measure=async(name,fn)=>{const at=performance.now(),result=await fn(),ms=performance.now()-at;timings.push({name,ms,budgetMs:1500});check(name+' completes within 1500 ms',ms<1500,{ms});return result;};
 const inspect=()=>call('scene.inspect'),project=async point=>(await call('view.project',{point})).screen,gizmo=()=>page.evaluate(async()=>{await frameEngine.draw(false);return frameEngine.gizmoState;});
 const pick=async(point,hash,name,{clear=true,pivot=null}={})=>{if(clear)await call('scene.select',{ids:[]});await measure(name,async()=>{await page.mouse.click(...await project(point));await inspect();});const s=(await inspect()).selection;check(name+' selects authored owner',s.objects.length===(hash?1:0)&&(!hash||s.objects[0]===hash&&s.nativeObjects[0]===hash),s);if(pivot){const g=await gizmo();check(name+' places gizmo on clicked occurrence',g?.pivot.every((v,k)=>Math.abs(v-pivot[k])<1e-8),g?.pivot);}};
 const mesh=async(storage='auto',z=0)=>call('mesh.create',{vertices:[-12,-10,z,12,-10,z,12,10,z,-12,10,z],indices:[0,1,2,0,2,3],storage});
 const place=(id,position)=>call('transform.apply',{ids:[id],position});
 const sym=inputs=>call('scene.create',{type:'symmetry',inputs,params:{X:true,Y:false,Z:false}});
 const view=hash=>call('view.set',{index:2,single:true,mode:'object',shading:'solid',focus:hash});
 const world=(s,hash)=>s.objects.find(n=>n.hash===hash).worldMatrix;
 try{
  const adapter=await page.evaluate(()=>{const a=frameEngine.renderer.device.adapterInfo;return {vendor:a.vendor,architecture:a.architecture,isFallbackAdapter:a.isFallbackAdapter,dpr:devicePixelRatio};});
  check('Hardware WebGPU at requested DPR',adapter.isFallbackAdapter===false&&!/software|swiftshader|llvmpipe/i.test(JSON.stringify(adapter))&&adapter.dpr===Number(process.env.FRAME_DPR||1),adapter);
  for(const storage of ['auto','texture']){
   await call('scene.new');const source=await mesh(storage),sibling=await mesh(storage);await place(source.hash,[70,0,0]);await place(sibling.hash,[70,40,0]);const group=await call('scene.group',{ids:[source.hash,sibling.hash]}),owner=await sym([group.hash]);await view(owner.hash);
   await pick([73,-5,0],source.hash,storage+' original mesh');await pick([-73,-5,0],source.hash,storage+' reflected mesh');
   const selectedPivot=(await gizmo())?.pivot;check(storage+' reflected pick places gizmo on the occurrence',selectedPivot?.every((v,k)=>Math.abs(v-[-70,0,0][k])<1e-9),selectedPivot);
   const before=await inspect(),copiesBefore=await call('diagnostics.replicas',{id:owner.hash}),startScreen=await project([-70,0,0]);
   await page.evaluate(hash=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===hash&&!m.replicaMatrix);window.__symmetrySource={hash,positions:m.positions,indices:m.indices};},source.hash);
   const handle=(await gizmo())?.handles.find(h=>h.part==='move0')?.suggested;check(storage+' source gizmo available after viewport pick',!!handle,handle);
   await measure(storage+' native source drag',async()=>{await page.mouse.move(...handle);await page.mouse.down();await page.mouse.move(handle[0]+30,handle[1],{steps:4});await page.mouse.up();await inspect();});
   const after=await inspect(),copiesAfter=await call('diagnostics.replicas',{id:owner.hash}),x=world(after,source.hash)[12];
   check(storage+' reflected drag moves source in the mirrored direction only',x<world(before,source.hash)[12]&&JSON.stringify(world(before,sibling.hash))===JSON.stringify(world(after,sibling.hash))&&JSON.stringify(world(before,owner.hash))===JSON.stringify(world(after,owner.hash)),{before:world(before,source.hash),after:world(after,source.hash)});
   const draggedPivot=await gizmo(),resultScreen=await project([-x,0,0]);check(storage+' reflected result follows the pointer',Math.abs(draggedPivot.pivot[0]+x)<1e-9&&Math.abs(draggedPivot.at[0]-startScreen[0]-30)<1&&Math.abs(resultScreen[0]-startScreen[0]-30)<1,{pivot:draggedPivot.pivot,at:draggedPivot.at,startScreen,resultScreen});
   check(storage+' original and reflection follow source motion',copiesAfter.copies.filter(c=>c.source===source.hash).every(c=>Math.abs(c.worldMatrix[12]-(c.worldMatrix[0]<0?-x:x))<1e-9)&&copiesAfter.count===copiesBefore.count,copiesAfter);
   check(storage+' drag preserves shared canonical GPU geometry',await page.evaluate(()=>{const s=__symmetrySource,m=frameEngine.scene.meshes.find(m=>m.hashId===s.hash&&!m.replicaMatrix);delete window.__symmetrySource;return m.positions===s.positions&&m.indices===s.indices&&frameEngine.scene.meshes.filter(c=>c.replicaSource===m).every(c=>c.positions===m.positions&&c.indices===m.indices);}));
   await call('edit.history',{action:'undo'});check(storage+' source drag Undo',JSON.stringify(world(await inspect(),source.hash))===JSON.stringify(world(before,source.hash)));
   await call('edit.history',{action:'redo'});check(storage+' source drag Redo',JSON.stringify(world(await inspect(),source.hash))===JSON.stringify(world(after,source.hash)));
   const moved=await call('transform.set',{channel:'position',axis:0,value:-x+5,coordinates:'world'});check(storage+' numeric position edits the picked reflection',Math.abs(moved.position[0]+x-5)<1e-8&&Math.abs(world(await inspect(),source.hash)[12]-x+5)<1e-8,moved.position);await call('edit.history',{action:'undo'});
   const rotated=await call('transform.set',{channel:'rotation',axis:2,value:30}),rotatedSource=world(await inspect(),source.hash);check(storage+' reflected rotation reverses source rotation',Math.abs(rotated.rotation[2]-30)<1e-7&&Math.abs(Math.atan2(rotatedSource[1],rotatedSource[0])*180/Math.PI+30)<1e-7&&Math.abs(rotatedSource[12]-x)<1e-8,rotatedSource);
   const size=rotated.size[0]*1.25,scaled=await call('transform.set',{channel:'size',axis:0,value:size});check(storage+' reflected size uses occurrence axes and retains pivot',Math.abs(scaled.size[0]-size)<1e-5&&Math.abs(scaled.position[0]+x)<1e-8,scaled);await call('edit.history',{action:'undo'});await call('edit.history',{action:'undo'});
   const cancelHandle=(await gizmo()).handles.find(h=>h.part==='move0').suggested;await measure(storage+' reflected drag cancellation',async()=>{await page.mouse.move(...cancelHandle);await page.mouse.down();await page.mouse.move(cancelHandle[0]+20,cancelHandle[1],{steps:3});await page.keyboard.press('Escape');await page.mouse.up();await inspect();});check(storage+' cancelled drag restores source and occurrence',JSON.stringify(world(await inspect(),source.hash))===JSON.stringify(world(after,source.hash))&&Math.abs((await gizmo()).pivot[0]+x)<1e-8);
   const saved=await call('scene.export',{includeData:true});await measure(storage+' Symmetry HASH reopen',()=>call('scene.open',{base64:saved.base64,name:'symmetry-selection.hash'}));await view(owner.hash);await pick([-x-3,-5,0],source.hash,storage+' reflected mesh after HASH');
   const sourceRow=(await inspect()).objects.find(n=>n.hash===source.hash).id;await page.locator('#row-'+sourceRow+' .ob-name').click();const sourceSelection=(await inspect()).selection;check(storage+' explicit source row restores authored gizmo',sourceSelection.objects[0]===source.hash&&!sourceSelection.occurrence&&Math.abs((await gizmo()).pivot[0]-x)<1e-8,sourceSelection);
   const row=(await inspect()).objects.find(n=>n.hash===owner.hash).id;await page.locator('#row-'+row+' .ob-name').click();await inspect();check(storage+' tree still selects whole Symmetry',(await inspect()).selection.objects[0]===owner.hash);
   await call('scene.update',{id:owner.hash,enabled:false});await pick([x+3,-5,0],source.hash,storage+' disabled Symmetry exposes source');await pick([-x-3,-5,0],null,storage+' disabled Symmetry removes reflection');
  }
  await call('scene.new');const cube=await call('scene.create',{type:'cube',params:{'size x':30,'size y':25,'size z':20}});await place(cube.hash,[70,0,0]);const cubeSym=await sym([cube.hash]);await view(cubeSym.hash);
  for(const shading of ['solid','solid-wire','solid-isoparms','wireframe','isoparms']){await call('view.set',{shading});const x=['wireframe','isoparms'].includes(shading)?100:82;for(const sign of [1,-1])await pick([sign*x,10,20],cube.hash,shading+' primitive '+(sign>0?'original':'reflection'),{pivot:[sign*70,0,0]});}
  const frames=await call('diagnostics.frame',{frames:5});check('Symmetry CPU/GPU frame budgets',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<50&&f.gpuMs<50),frames.frames);
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object'});const curve=await call('scene.create',{type:'spline'}),data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d),a=K.addSplineVertex(d,[-15,0,0]),b=K.addSplineVertex(d,[20,0,0]);K.addSplineSegment(d,q,a,b);return d;});await call('spline.replace',{id:curve.hash,data});await place(curve.hash,[70,-20,0]);const curveSym=await sym([curve.hash]);await view(curveSym.hash);
  for(const shading of ['solid','wireframe','isoparms']){await call('view.set',{shading});for(const sign of [1,-1])await pick([sign*75,-20,0],curve.hash,shading+' spline '+(sign>0?'original':'reflection'),{pivot:[sign*70,-20,0]});}
  await call('scene.new');const nestedSource=await mesh();await place(nestedSource.hash,[70,35,0]);const inner=await call('scene.create',{type:'symmetry',inputs:[nestedSource.hash],params:{X:false,Y:true,Z:false}}),outer=await sym([inner.hash]);await view(outer.hash);await pick([-73,-40,0],nestedSource.hash,'Nested XY reflection',{pivot:[-70,-35,0]});
  await call('transform.apply',{ids:[outer.hash],position:[20,-10,0],rotation:[0,0,25]});await view(outer.hash);await call('view.set',{coordinates:'world'});const nestedCopies=await call('diagnostics.replicas',{id:outer.hash}),nestedCopy=nestedCopies.copies.find(c=>c.matrix[12]<-60&&c.matrix[13]>30),nestedPivot=nestedCopy.worldMatrix.slice(12,15),nestedPoint=[0,1,2].map(k=>nestedCopy.worldMatrix[k]*3-nestedCopy.worldMatrix[4+k]*5+nestedCopy.worldMatrix[12+k]);await pick(nestedPoint,nestedSource.hash,'Rotated nested reflection',{pivot:nestedPivot});const nestedBefore=await inspect(),nestedGizmo=await gizmo(),nestedHandle=nestedGizmo.handles.find(h=>h.part==='move0').suggested;await measure('Rotated nested reflection drag',async()=>{await page.mouse.move(...nestedHandle);await page.mouse.down();await page.mouse.move(nestedHandle[0]+24,nestedHandle[1],{steps:4});await page.mouse.up();await inspect();});const nestedAfter=await inspect(),nestedResult=await gizmo(),nestedDelta=world(nestedAfter,nestedSource.hash).map((v,k)=>v-world(nestedBefore,nestedSource.hash)[k]);check('Rotated reflection follows world X while source moves across both axes',Math.abs(nestedResult.pivot[0]-nestedPivot[0]-24*nestedGizmo.unit)<1e-7&&Math.abs(nestedResult.pivot[1]-nestedPivot[1])<1e-7&&nestedDelta[12]<0&&nestedDelta[13]<0,{before:nestedPivot,after:nestedResult.pivot,sourceDelta:nestedDelta.slice(12,15)});
  await call('scene.new');const reference=await mesh();await call('scene.update',{id:reference.hash,visible:false});const instance=await call('scene.create',{type:'instance',params:{object:reference.hash}});await place(instance.hash,[70,0,0]);const instanceSym=await sym([instance.hash]);await view(instanceSym.hash);await pick([-73,-5,0],instance.hash,'Symmetry preserves Instance owner',{pivot:[-70,0,0]});
  await call('scene.new');const cloned=await mesh(),cloner=await call('scene.create',{type:'cloner',inputs:[cloned.hash],params:{type:'matrix','count x':1,'count y':1,'count z':1}});await place(cloner.hash,[70,0,0]);const clonerSym=await sym([cloner.hash]);await view(clonerSym.hash);await pick([-73,-5,0],cloner.hash,'Symmetry preserves Cloner owner',{pivot:[-70,0,0]});
  await call('scene.new');const back=await mesh(),front=await mesh();await place(back.hash,[70,0,0]);await place(front.hash,[70,0,20]);const glass=await call('material.create',{name:'Glass',params:{opac:70}});await call('material.assign',{id:front.hash,material:glass.uid});const transparentSym=await sym([back.hash,front.hash]);await view(transparentSym.hash);
  await pick([-73,-5,20],front.hash,'Reflected transparent front');await pick([-73,-5,20],back.hash,'Repeat reaches separate child behind glass',{clear:false});await pick([-73,-5,20],front.hash,'Reflected transparent stack wraps',{clear:false});
  await call('scene.new');return {pass:true,checks,timings,frames,adapter};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}
  return {symmetrySelectionChecks};
})();
export {symmetrySelectionChecks};

// Replica feedback
export async function replicaFeedbackChecks(page){
 const checks=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},clear=async()=>{const s=await call('scene.inspect');if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});};
 try{
  await clear();const mesh=await call('mesh.create',{vertices:[0,0,0,40,0,0,0,40,0,0,0,40],indices:[0,2,1,0,1,3,0,3,2,1,2,3]});
  await call('scene.select',{ids:[mesh.hash]});await call('view.set',{single:true,index:2,mode:'object',focus:mesh.hash});await page.mouse.move(400,350);await page.locator('#frame-engine-canvas').focus();const before=(await call('scene.inspect')).objects[0].matrix;await page.keyboard.press('ArrowRight');let s=await call('scene.inspect');check('Arrow key moves selected object',s.objects[0].matrix.some((v,i)=>v!==before[i]),s.objects[0].matrix);await page.keyboard.press('Control+z');s=await call('scene.inspect');check('Arrow movement uses normal Undo',s.objects[0].matrix.every((v,i)=>v===before[i]));
  const symmetry=await call('scene.create',{type:'symmetry',inputs:[mesh.hash]});await page.locator('#tabAttributes').click();const pivot=await page.evaluate(()=>frameEngine.transformState.position);await page.locator('#attrContent [data-field="Y"]').click();await page.waitForTimeout(80);let copies=await call('diagnostics.replicas',{id:symmetry.hash});check('Symmetry axis UI updates imported mesh immediately',copies.count===4,copies);const pivotAfter=await page.evaluate(()=>frameEngine.transformState.position);check('Symmetry axes preserve pivot',pivot.every((v,i)=>v===pivotAfter[i]),{pivot,pivotAfter});
  const cloner=await call('scene.create',{type:'cloner',inputs:[symmetry.hash],params:{'count x':2,'count y':1,'count z':1}});await page.locator('#tabAttributes').click();const field=page.locator('#attrContent [data-field="count x"]');await field.fill('3');await field.press('Enter');await page.waitForTimeout(100);copies=await call('diagnostics.replicas',{id:cloner.hash});check('Cloner attribute edits rebuild occurrences',copies.count===12,copies);check('Cloner of Symmetry shares canonical geometry and selection mask',copies.resources.positions===1&&copies.resources.indices===1&&copies.resources.normals===1&&copies.resources.selectionMasks===1,copies.resources);
  const instance=await call('scene.create',{type:'instance',params:{object:cloner.hash}}),duplicate=await call('scene.duplicate',{ids:[instance.hash]}),copy=duplicate.objects[0];copies=await call('diagnostics.replicas',{id:copy.hash});check('Duplicated Instance renders referenced hierarchy',copies.count===12&&copies.visible===12&&!copy.buildError,{copy,copies});
  await page.locator('#tabAttributes').click();check('Instance attributes contain only source reference',!(await page.locator('#attrContent').innerText()).match(/vertices|triangles|buffers|diagnostic|resident|shared/i),await page.locator('#attrContent').innerText());
  await call('scene.delete',{ids:[copy.hash,instance.hash,cloner.hash]});check('Deletion hides all gizmos',!await page.locator('svg[id^="frame-gizmo"]:visible').count());
  for(const order of [['symmetry','instance','cloner'],['symmetry','cloner','instance'],['cloner','symmetry','instance'],['cloner','instance','symmetry'],['instance','cloner','symmetry'],['instance','symmetry','cloner']]){
   await clear();let item=await call('mesh.create',{vertices:[0,0,0,30,0,0,0,30,0],indices:[0,1,2]});for(const type of order)item=await call('scene.create',{type,...type==='instance'?{params:{object:item.hash}}:{inputs:[item.hash],...type==='cloner'?{params:{'count x':3,'count y':1,'count z':1}}:{}}});copies=await call('diagnostics.replicas',{id:item.hash});check('Shared buffers for '+order.join(' → '),copies.count===6&&copies.resources.positions===1&&copies.resources.indices===1&&copies.resources.selectionMasks===1,copies.resources);
  }
  await clear();const round=await call('scene.create',{type:'circle'}),extrude=await call('scene.create',{type:'extrude',inputs:[round.hash]}),mirror=await call('scene.create',{type:'symmetry',inputs:[extrude.hash]});await call('view.set',{index:0,single:true,shading:'solid-isoparms',focus:mirror.hash});await call('diagnostics.frame',{frames:3});const pattern=await call('scene.create',{type:'cloner',inputs:[mirror.hash],params:{'count x':3,'count y':1,'count z':1}});await call('view.set',{focus:pattern.hash});await call('diagnostics.frame',{frames:3});const curveFrames=await page.evaluate(hash=>{const meshes=frameEngine.scene.meshes.filter(m=>m.hashId===hash);return {count:meshes.length,uniforms:new Set(meshes.map(m=>m.objectFrame)).size,owned:meshes.every(m=>m.objectFrame?.size===128&&m.buffers.includes(m.objectFrame))};},pattern.hash);check('Nested spline replicas own independent 128-byte affine uniforms',curveFrames.count===6&&curveFrames.uniforms===6&&curveFrames.owned,curveFrames);await call('scene.update',{id:mirror.hash,params:{Y:true}});await call('diagnostics.frame',{frames:3});check('Nested spline axis change retains all source cages',(await call('diagnostics.replicas',{id:pattern.hash,limit:0})).count===12);
  await clear();const cube=await call('scene.create',{type:'cube'});await page.locator('#tabAttributes').click();const input=page.locator('#attrContent [data-field="size x"]'),r=await input.boundingBox();await page.mouse.click(r.x+4,r.y+r.height/2);check('Whole numeric input accepts caret',await input.evaluate(e=>document.activeElement===e));
  // Finish the numeric session before the next editor command takes ownership.
  await input.press('Enter');
  const thousand=await call('scene.create',{type:'cloner',inputs:[cube.hash],params:{'count x':10,'count y':10,'count z':10}});
  await call('view.set',{index:0,single:true,shading:'solid',mode:'object',focus:thousand.hash});
  await call('scene.select',{ids:[]});
  const draws=async frames=>{
    await call('diagnostics.frame',{frames});
    copies=await call('diagnostics.replicas',{id:thousand.hash,limit:0});
    return copies.resources.batchedDraws;
  };
  const packed=d=>d?.instances===1000&&d.calls===1&&d.previewInstances===0&&d.packed===1000;
  let d=await draws(5);
  check('1000 exact copies use one ordered Object draw',copies.count===1000&&packed(d),copies.resources);
  await call('view.set',{mode:'vertex'});
  d=await draws(3);
  check('1000 exact copies retain one instanced draw in component mode',d?.instances===1000&&d.calls===1&&!d.packed,copies.resources);
  await call('view.set',{mode:'object'});
  d=await draws(3);
  check('Object mode restores all packed rows after a component draw',packed(d),copies.resources);
  check('Replica selection storage does not grow with copy count',copies.resources.selectionMasks===1&&copies.resources.ownedBytes<=1000*512,copies.resources);
  const material=await call('material.create',{name:'shared mask check',params:{h:190}});await call('material.assign',{id:thousand.hash,material:material.uid});await call('diagnostics.frame',{frames:3});copies=await call('diagnostics.replicas',{id:thousand.hash,limit:0});check('All occurrences share one compiled material table',copies.resources.materialTables===1,copies.resources);
  // 255 occurrences and one source reach the 256-mesh bundle threshold
  // without reaching the 256-occurrence ordered draw threshold.
  await call('scene.update',{id:thousand.hash,params:{'count x':17,'count y':15,'count z':1}});
  d=await draws(5);
  const bundleState=await page.evaluate(()=>({executions:frameEngine.renderer.geometryBundles?.executions||0,
    scene:frameEngine.renderer.geometryBundles?.scene===frameEngine.scene}));
  check('Shorter run uses scene bundles and clears packed counters',copies.count===255&&
    bundleState.scene&&bundleState.executions>0&&d?.instances===0&&d.calls===0&&!d.packed,{resources:copies.resources,bundleState});
  await clear();const triangle=await call('mesh.create',{vertices:[-40,-40,0,40,-40,0,0,40,0],indices:[0,1,2]});await call('view.set',{single:true,index:2,mode:'polygon',focus:triangle.hash});await call('scene.select',{ids:[triangle.hash],mode:'polygon'});await page.waitForTimeout(500);await page.evaluate(()=>{window._flashes=0;window._flashWatch=new MutationObserver(ms=>{for(const m of ms)for(const n of m.addedNodes)if(n.nodeType===1&&(n.matches?.('.frame-bounds-flash')||n.querySelector?.('.frame-bounds-flash')))_flashes++;});_flashWatch.observe(document.body,{childList:true,subtree:true});});const p=(await call('view.project',{point:[0,0,0]})).screen;await call('mesh.edit',{id:triangle.hash,op:'addPoint',face:0,barycentric:[.3,.3,.4]});await page.waitForTimeout(100);check('Add Point avoids selection bounding flash',await page.evaluate(()=>{_flashWatch.disconnect();return _flashes===0;}));
  await clear();const offscreen=await call('mesh.create',{vertices:[-40,-40,0,40,-40,0,0,40,0],indices:[0,1,2]});
  await call('scene.create',{type:'cloner',inputs:[offscreen.hash],params:{'count x':1000,'count y':1,'count z':1,'spacing x':100}});await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms',focus:offscreen.hash});await call('scene.select',{ids:[]});await call('diagnostics.frame',{frames:3});await page.evaluate(()=>{window._replicaIndexed=[];window._replicaDrawIndexed=GPURenderPassEncoder.prototype.draw;GPURenderPassEncoder.prototype.draw=function(...args){_replicaIndexed.push(args);return _replicaDrawIndexed.apply(this,args);};});let indexed;try{await call('diagnostics.frame',{frames:3});}finally{indexed=await page.evaluate(()=>{GPURenderPassEncoder.prototype.draw=_replicaDrawIndexed;return _replicaIndexed;});}check('Solid Isoparms culls offscreen polygon wire draws',indexed.some(a=>a[0]===3)&&indexed.filter(a=>a[0]===3).length<100,indexed.length);
  await clear();const dense=await page.evaluate(async()=>{const vertices=[],indices=[],n=96;for(let axis=0;axis<3;axis++)for(const sign of [-1,1]){const start=vertices.length/3,u=(axis+1)%3,v=(axis+2)%3;for(let y=0;y<=n;y++)for(let x=0;x<=n;x++){const p=[0,0,0];p[axis]=sign*100;p[u]=(x/n-.5)*200;p[v]=(y/n-.5)*200;vertices.push(...p);}for(let y=0;y<n;y++)for(let x=0;x<n;x++){const a=start+y*(n+1)+x,b=a+1,c=a+n+1,d=c+1;indices.push(...(sign>0?[a,b,c,b,d,c]:[a,c,b,b,c,d]));}}return frameAI.call('mesh.create',{vertices,indices});});
  const cutter=await call('scene.create',{type:'cube',params:{'size x':120,'size y':120,'size z':280}});await call('scene.select',{ids:[cutter.hash]});for(const [axis,value]of [[0,10],[1,-60],[2,-140]])await call('transform.set',{channel:'position',axis,value});const boolean=await call('scene.create',{type:'boolean',inputs:[dense.hash,cutter.hash],params:{op:'subtract'}});check('Dense operand and sparse cutter produce validated closed Boolean',!boolean.buildError&&boolean.evaluation?.report.trusted&&boolean.evaluation.report.watertight,{error:boolean.buildError,report:boolean.evaluation?.report});
  await clear();return {pass:true,checks};
 }catch(e){return {pass:false,checks,error:e.stack};}
}

const HIGH_DETAIL_TORUS_U=256,HIGH_DETAIL_TORUS_V=128,HIGH_DETAIL_TRIANGLES=2*HIGH_DETAIL_TORUS_U*HIGH_DETAIL_TORUS_V;
async function createHighDetailClosedMesh(page,name='High-detail closed torus'){
  return page.evaluate(async({U,V,name})=>{
    const vertices=new Array(U*V*3),indices=new Array(U*V*6),twoPi=Math.PI*2;
    let vi=0;
    for(let i=0;i<U;i++){
      const u=(twoPi*i)/U,cu=Math.cos(u),su=Math.sin(u);
      for(let j=0;j<V;j++){
        const v=(twoPi*j)/V,cv=Math.cos(v),sv=Math.sin(v);
        const r=26+3.5*Math.sin(3*u)*Math.cos(2*v)+2*Math.cos(5*u-3*v),rho=60+r*cv;
        vertices[vi++]=rho*cu;vertices[vi++]=r*sv;vertices[vi++]=rho*su;
      }
    }
    let ii=0;
    for(let i=0;i<U;i++){
      const i1=(i+1)%U,row0=i*V,row1=i1*V;
      for(let j=0;j<V;j++){
        const j1=(j+1)%V,a=row0+j,b=row1+j,c=row0+j1,d=row1+j1;
        indices[ii++]=a;indices[ii++]=c;indices[ii++]=b;
        indices[ii++]=b;indices[ii++]=c;indices[ii++]=d;
      }
    }
    const topo=FrameWasmCore.meshTopology(new Float32Array(vertices),new Uint32Array(indices),44,null);
    const created=await frameAI.call('mesh.create',{name,vertices,indices});
    return {
      created,
      watertight:topo.boundary.length===0&&topo.nonmanifold.length===0&&topo.orientationWarnings===0&&topo.degenerate.length===0&&topo.signedVolume>0,
      topology:{boundary:topo.boundary.length,nonmanifold:topo.nonmanifold.length,orientationWarnings:topo.orientationWarnings,degenerate:topo.degenerate.length,signedVolume:topo.signedVolume},
    };
  },{U:HIGH_DETAIL_TORUS_U,V:HIGH_DETAIL_TORUS_V,name});
}

// High-detail watertight mesh (Boolean + 1000-copy Cloner)
export async function witchChecks(pool) {
  return (async () => {
    const {launch, ready, root} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const report={started:new Date().toISOString(),indexSHA256:createHash('sha256').update(await readFile(join(root,'index.html'))).digest('hex'),checks:[],errors:[]},session=await launch({headless:process.argv.includes('--headless')}),{page}=session;
const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]),check=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name);};
page.on('pageerror',e=>report.errors.push(e.message));page.on('console',m=>{if(m.type()==='error')report.errors.push(m.text());});
try{
 await ready(page);await page.evaluate(()=>{window._witchGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>_witchGPU.push(e.error.message));});
 await call('scene.new');
 const {watertight,topology}=await createHighDetailClosedMesh(page);
 const witch=(await call('scene.inspect')).objects.find(n=>n.mesh),original=await call('diagnostics.mesh',{id:witch.hash,geometry:true});
 check('High-detail mesh created at full resolution and watertight',witch.mesh.triangles===HIGH_DETAIL_TRIANGLES&&watertight&&original.finite&&original.indicesValid&&original.signedVolume>0,{mesh:witch.mesh,topology,original});console.log('High-detail mesh created');
 const size=Math.max(...witch.bounds.max.map((v,i)=>v-witch.bounds.min[i]))*.45,cube=await call('scene.create',{type:'cube',params:{'size x':size,'size y':size,'size z':size}});await call('scene.select',{ids:[cube.hash]});for(let axis=0;axis<3;axis++)await call('transform.set',{channel:'position',axis,value:witch.bounds.center[axis]-size*.5+(axis===0?(witch.bounds.max[0]-witch.bounds.min[0])*.3:0)});
 const boolean=await call('scene.create',{type:'boolean',inputs:[witch.hash,cube.hash],params:{op:'subtract'}});
 report.booleans=[];for(const op of ['subtract','union','intersect']){const start=performance.now(),result=op==='subtract'?boolean:await call('scene.update',{id:boolean.hash,params:{op}});check('High-detail mesh / cube '+op+' is a closed validated surface',!result.buildError&&result.mesh?.triangles>0&&result.evaluation?.report.trusted&&result.evaluation.report.watertight,{error:result.buildError,report:result.evaluation?.report});report.booleans.push({op,ms:performance.now()-start,triangles:result.mesh.triangles,workerMs:result.evaluation.report.workerTotalMilliseconds});console.log(op,JSON.stringify(report.booleans.at(-1)));}
 const after=await call('diagnostics.mesh',{id:witch.hash,geometry:true});check('Boolean preserves original high-detail mesh buffers',original.positionsSHA256===after.positionsSHA256&&original.indicesSHA256===after.indicesSHA256);
 await call('scene.update',{id:witch.hash,parent:''});await call('scene.delete',{ids:[boolean.hash]});const cloner=await call('scene.create',{type:'cloner',inputs:[witch.hash],params:{'count x':10,'count y':10,'count z':10,'spacing x':300,'spacing y':300,'spacing z':300}});await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:cloner.hash});await call('scene.select',{ids:[]});report.frames=await call('diagnostics.frame',{frames:16});const resources=await call('diagnostics.replicas',{id:cloner.hash,limit:0});check('1000 high-detail mesh copies share one geometry and mask',resources.count===1000&&resources.resources.positions===1&&resources.resources.indices===1&&resources.resources.normals===1&&resources.resources.selectionMasks===1,resources.resources);check('1000 high-detail meshes draw in one instanced call',resources.resources.batchedDraws?.instances===1000&&resources.resources.batchedDraws.calls===1,resources.resources);
 report.gpu=await page.evaluate(()=>_witchGPU);check('No WebGPU errors on high-detail mesh',!report.gpu.length,report.gpu);report.pass=!report.errors.length;
}catch(e){report.error=e.stack;report.pass=false;}finally{await session.close();report.indexSHA256After=createHash('sha256').update(await readFile(join(root,'index.html'))).digest('hex');if(report.indexSHA256After!==report.indexSHA256){report.pass=false;report.errors.push('index.html changed during verification');}await mkdir(join(root,'tests/results'),{recursive:true});await writeFile(join(root,'tests/results/witch-final.json'),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));process.exitCode=report.pass?0:1;}
    return finalizeCapturedScript("witch", _logs, _exitCode);
  })();
}

// Object cloner high-detail mesh
export async function objectClonerWitchChecks(pool) {
  return (async () => {
    const {launch, ready, root} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const sha=async()=>createHash('sha256').update(await readFile(join(root,'index.html'))).digest('hex');
const report={started:new Date().toISOString(),indexSHA256:await sha(),checks:[],errors:[],counts:[]},session=await launch({headless:process.argv.includes('--headless')}),{page}=session;
const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]),check=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name);},same=(a,b)=>a.length===b.length&&a.every((v,i)=>Math.abs(v-b[i])<1e-5);
page.on('pageerror',e=>report.errors.push(e.message));page.on('console',m=>{if(m.type()==='error')report.errors.push(m.text());});
try{
 await ready(page);await page.evaluate(()=>{window._clonerGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>_clonerGPU.push(e.error.message));});
 await call('scene.new');
 const {watertight,topology}=await createHighDetailClosedMesh(page);
 const witch=(await call('scene.inspect')).objects.find(n=>n.mesh);
 check('High-detail mesh created at full resolution and watertight',witch.mesh.triangles===HIGH_DETAIL_TRIANGLES&&watertight,{mesh:witch.mesh,topology});
 const sphere=await call('scene.create',{type:'sphere',params:{diameter:10}}),start=performance.now(),cloner=await call('scene.create',{type:'cloner',inputs:[sphere.hash],params:{type:'object',object:witch.hash,count:100}});let copies=await call('diagnostics.replicas',{id:cloner.hash,limit:1000});report.prepareMs=performance.now()-start;check('100 spheres placed on high-detail mesh',copies.count===100&&copies.distribution.preparations===1,{count:copies.count,distribution:copies.distribution});
 for(const count of [200,1000,50]){const previous=copies.copies.map(c=>c.matrix),started=performance.now();await call('scene.update',{id:cloner.hash,params:{count}});const updateMs=performance.now()-started;copies=await call('diagnostics.replicas',{id:cloner.hash,limit:1000});check('Count '+count+' updates copies and preserves sample prefix',copies.count===count&&copies.copies.slice(0,Math.min(previous.length,count)).every((c,i)=>same(c.matrix,previous[i])),{count,updateMs,distribution:copies.distribution});report.counts.push({count,updateMs,distribution:copies.distribution});}
 check('All count changes reuse one surface preparation',copies.distribution.preparations===1&&copies.distribution.requests===4,copies.distribution);
 const before=copies.copies.map(c=>c.matrix);await call('scene.select',{ids:[sphere.hash]});await call('transform.set',{channel:'position',axis:0,value:200});copies=await call('diagnostics.replicas',{id:cloner.hash,limit:1000});check('Moving sphere leaves high-detail mesh distribution unchanged',copies.copies.every((c,i)=>same(c.matrix,before[i])));
 const pivot=await page.evaluate(()=>frameEngine.transformState.position);await call('view.set',{pivot:true});await call('transform.set',{channel:'position',axis:0,value:pivot[0]+20});copies=await call('diagnostics.replicas',{id:cloner.hash,limit:1000});check('Sphere pivot shifts geometry inside every clone',copies.copies.every((c,i)=>Math.abs(Math.hypot(...c.matrix.slice(12,15).map((v,k)=>v-before[i][k+12]))-20)<1e-4));
 await call('scene.new');
 const cylinder=await call('scene.create',{type:'cylinder',params:{diameter:100,height:100}});
 const grass=await call('scene.create',{type:'tree',params:{type:'grass'}});
 const scatter=await call('scene.create',{type:'cloner',inputs:[grass.hash],params:{type:'object',object:cylinder.hash,count:640}});
 const sample=()=>call('diagnostics.replicas',{id:scatter.hash,limit:640});
 const upright=matrix=>Math.abs(matrix[5])>.999999;
 const basis=matrix=>[0,4,8].map(k=>matrix.slice(k,k+3));
 const orthonormal=m=>basis(m).every((v,i,a)=>Math.abs(Math.hypot(...v)-1)<1e-8&&a.slice(i+1).every(w=>Math.abs(v.reduce((s,x,k)=>s+x*w[k],0))<1e-8));
 const initial=await sample();
 check('Ordinary cylinder samples side walls and end caps',initial.copies.some(c=>upright(c.matrix))&&initial.copies.some(c=>!upright(c.matrix)));
 const thinStart=performance.now();
 await call('transform.apply',{ids:[cylinder.hash],size:[47521.7357,.02266,47521.7357]});
 const thin=await sample();
 check('Flattening the target updates completed placements within two seconds',performance.now()-thinStart<2000);
 check('Grass keeps rigid frames on the flattened cylinder',thin.copies.length===640&&thin.copies.every(c=>orthonormal(c.matrix)));
 check('Sampling measures the transformed cylinder caps',thin.copies.every(c=>upright(c.matrix))&&thin.copies.some(c=>c.matrix[5]>0)&&thin.copies.some(c=>c.matrix[5]<0));
 check('Anisotropy reweights areas without a new geometry readback',thin.distribution.requests===initial.distribution.requests+1&&thin.distribution.readbackBytes===initial.distribution.readbackBytes);
 await call('transform.apply',{ids:[cylinder.hash],rotation:[23,0,12],position:[375,150,82]});
 const tilted=await sample();
 const edited=(await call('scene.inspect')).objects.find(o=>o.hash===cylinder.hash).worldMatrix;
 const up=edited.slice(4,7),length=Math.hypot(...up);
 check('Rigid motion carries the same samples with transformed face normals',tilted.distribution.requests===thin.distribution.requests&&tilted.copies.every(c=>orthonormal(c.matrix)&&Math.abs(Math.abs(up.reduce((s,v,k)=>s+v*c.matrix[4+k],0)/length)-1)<1e-6));
 const raw=await page.evaluate(async h=>{const g=await frameEngine.readGeometry(h);return {vertices:Array.from(g.vertices),indices:Array.from(g.indices)};},cylinder.hash);
 for(let i=0;i<raw.vertices.length;i+=3){
   const [x,y,z]=raw.vertices.slice(i,i+3);
   for(let k=0;k<3;k++)raw.vertices[i+k]=edited[k]*x+edited[4+k]*y+edited[8+k]*z+edited[12+k];
 }
 const baked=await call('mesh.create',{...raw,storage:'texture'});
 await call('scene.update',{id:scatter.hash,params:{object:baked.hash}});
 const equivalent=await sample();
 check('A baked paged cylinder yields the same seeded positions as an affine target',equivalent.copies.every((c,i)=>Math.hypot(...c.matrix.slice(12,15).map((v,k)=>v-tilted.copies[i].matrix[12+k]))<.02));
 report.gpu=await page.evaluate(()=>_clonerGPU);check('No uncaptured WebGPU errors',report.gpu.length===0,report.gpu);report.pass=!report.errors.length;
}catch(e){report.error=e.stack;report.pass=false;}finally{await session.close();report.indexSHA256After=await sha();if(report.indexSHA256After!==report.indexSHA256){report.pass=false;report.errors.push('index.html changed during verification');}await mkdir(join(root,'tests/results'),{recursive:true});await writeFile(join(root,'tests/results/object-cloner-witch.json'),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));process.exitCode=report.pass?0:1;}
    return finalizeCapturedScript("objectClonerWitch", _logs, _exitCode);
  })();
}

async function rescaleClonerChecks(page){
  const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const cube={
    vertices:[-100,-100,-100,100,-100,-100,100,100,-100,-100,100,-100,-100,-100,100,100,-100,100,100,100,100,-100,100,100],
    indices:[0,2,1,0,3,2,4,5,6,4,6,7,1,2,6,1,6,5,0,4,7,0,7,3,3,7,6,3,6,2,0,1,5,0,5,4],
  };
  const btnUp=page.locator('[aria-label="Rescale selected objects ×10"]');
  const btnDown=page.locator('[aria-label="Rescale selected objects ÷10"]');
  const matrixCases=[
    {ids:[],g:[10,0],c:[10,0],d:[10,500]},
    {ids:['G'],g:[10,0],c:[10,0],d:[1,50]},
    {ids:['C'],g:[1,0],c:[10,0],d:[1,50]},
    {ids:['D'],g:[1,0],c:[1,0],d:[10,50]},
    {ids:['G','C'],g:[10,0],c:[10,0],d:[1,50]},
    {ids:['C','D'],g:[1,0],c:[10,0],d:[10,50]},
    {ids:['G','D'],g:[10,0],c:[10,0],d:[10,50]},
    {ids:['G','C','D'],g:[10,0],c:[10,0],d:[10,50]},
  ];
  for(const tc of matrixCases){
    await call('scene.new');
    const G=(await call('scene.create',{type:'group',name:'G'})).hash;
    const D=(await call('mesh.create',{name:'D',...cube})).hash;
    const C=(await call('scene.create',{type:'cloner',name:'C',inputs:[D],parent:G,params:{type:'radial',count:3}})).hash;
    await call('transform.setLiveBatch',{coordinates:'world',items:[{id:D,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,50,0,0,1]}]});
    await call('animation.seek',{frame:17});
    const byName={G,C,D};
    await call('scene.select',{mode:'object',ids:tc.ids.map(k=>byName[k])});
    const read=async()=>{
      const {objects,selection}=await call('scene.inspect');
      const row=h=>objects.find(o=>o.hash===h);
      return {
        sel:selection.objects.slice().sort(),
        g:[row(G).worldMatrix[0],row(G).worldMatrix[12]],
        c:[row(C).worldMatrix[0],row(C).worldMatrix[12]],
        d:[row(D).worldMatrix[0],row(D).worldMatrix[12]],
        frame:(await call('animation.inspect')).frame,
      };
    };
    const wantSel=tc.ids.map(k=>byName[k]).sort();
    await btnUp.click();
    const after=await read();
    check(`R ${tc.ids.join(',')||'empty'} ×10`,JSON.stringify(after.sel)===JSON.stringify(wantSel)&&
      after.frame===17&&after.g[0]===tc.g[0]&&after.c[0]===tc.c[0]&&after.d[0]===tc.d[0]&&after.d[1]===tc.d[1],after);
    await call('edit.history',{action:'undo'});
    const undo=await read();
    check(`R ${tc.ids.join(',')||'empty'} undo`,undo.g[0]===1&&undo.c[0]===1&&undo.d[0]===1&&undo.d[1]===50&&undo.frame===17,undo);
    await call('edit.history',{action:'redo'});
    const redo=await read();
    check(`R ${tc.ids.join(',')||'empty'} redo`,redo.g[0]===tc.g[0]&&redo.c[0]===tc.c[0]&&redo.d[0]===tc.d[0]&&redo.d[1]===tc.d[1]&&redo.frame===17,redo);
    await btnDown.click();
    const back=await read();
    check(`R ${tc.ids.join(',')||'empty'} ÷10`,Math.abs(back.g[0]-1)<1e-12&&Math.abs(back.c[0]-1)<1e-12&&Math.abs(back.d[0]-1)<1e-12&&Math.abs(back.d[1]-50)<1e-9,back);
  }
  // Mirrored/sheared G + nonzero pivot on D + W32-02 Cloner under translated G + HASH round-trip
  await call('scene.new');
  const G=(await call('scene.create',{type:'group',name:'G'})).hash;
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:G,matrix:[-2,0,0,0,1,3,0,0,0,0,1,0,100,200,0,1]}]});
  const D=(await call('mesh.create',{name:'D',...cube})).hash;
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:D,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,50,0,0,1]}]});
  const C=(await call('scene.create',{type:'cloner',name:'C',inputs:[D],parent:G,params:{type:'radial',count:3}})).hash;
  const dAfterCreate=(await call('scene.inspect')).objects.find(o=>o.hash===D);
  check('W32-02 Cloner creation under translated G preserves D world X=50',dAfterCreate.worldMatrix[12]===50,dAfterCreate.worldMatrix);
  await call('scene.select',{mode:'object',ids:[D]});
  await call('view.set',{pivot:true});
  await call('transform.set',{channel:'position',axis:0,value:60});
  await call('view.set',{pivot:false});
  await call('scene.select',{mode:'object',ids:[C,D]});
  await btnUp.click();
  const sAfter=(await call('scene.inspect')).objects;
  const dObj=sAfter.find(o=>o.hash===D),cObj=sAfter.find(o=>o.hash===C);
  check('R12 mirrored/sheared + nonzero pivot ×10',dObj.worldMatrix[0]===10&&Math.abs(dObj.worldMatrix[12]-(-40))<1e-9&&Math.abs(cObj.worldMatrix[0]-(-20))<1e-9,{d:dObj.worldMatrix,c:cObj.worldMatrix});
  const saved=await call('scene.export',{includeData:true});
  await call('scene.open',{name:'rescale-cloner.hash',base64:saved.base64});
  const rObjs=(await call('scene.inspect')).objects;
  check('R12 HASH reopen preserves rescaled Cloner child',Math.abs(rObjs.find(o=>o.hash===D).worldMatrix[12]-(-40))<1e-9&&rObjs.find(o=>o.hash===D).worldMatrix[0]===10,rObjs);
  // R15a: invalid descendant world overflow rejects cleanly and preserves Redo
  await call('scene.new');
  const P=(await call('scene.create',{type:'group',name:'P'})).hash;
  const K=(await call('scene.create',{type:'group',name:'K'})).hash;
  await call('scene.update',{id:K,parent:P});
  await call('transform.setLiveBatch',{coordinates:'local',items:[
    {id:P,matrix:[1e155,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]},
    {id:K,matrix:[1e153,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]},
  ]});
  const S=(await call('scene.create',{type:'group',name:'S'})).hash;
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:S,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,12,0,0,1]}]});
  await call('edit.history',{action:'undo'});
  await call('scene.select',{mode:'object',ids:[P]});
  await btnUp.click();
  const pAfter=(await call('scene.inspect')).objects.find(o=>o.hash===P);
  check('R15a invalid descendant leaves P unchanged',pAfter.worldMatrix[0]===1e155,pAfter.worldMatrix);
  await call('edit.history',{action:'redo'});
  const sRedone=(await call('scene.inspect')).objects.find(o=>o.hash===S);
  check('R15a preserves pending Redo',sRedone.worldMatrix[12]===12,sRedone.worldMatrix);
  // R15b: valid child world (5e307) under overflowing rescaled root (1e308 * 10) rejects cleanly and preserves Redo
  await call('scene.new');
  const P2=(await call('scene.create',{type:'group',name:'P2'})).hash;
  const K2=(await call('scene.create',{type:'group',name:'K2'})).hash;
  await call('scene.update',{id:K2,parent:P2});
  await call('transform.setLiveBatch',{coordinates:'local',items:[
    {id:P2,matrix:[1e308,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]},
    {id:K2,matrix:[0.5,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]},
  ]});
  const S2=(await call('scene.create',{type:'group',name:'S2'})).hash;
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:S2,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,12,0,0,1]}]});
  await call('edit.history',{action:'undo'});
  await call('scene.select',{mode:'object',ids:[P2]});
  await btnUp.click();
  const p2After=(await call('scene.inspect')).objects.find(o=>o.hash===P2);
  check('R15b overflowing root leaves P2 unchanged',p2After.worldMatrix[0]===1e308,p2After.worldMatrix);
  await call('edit.history',{action:'redo'});
  const s2Redone=(await call('scene.inspect')).objects.find(o=>o.hash===S2);
  check('R15b preserves pending Redo',s2Redone.worldMatrix[12]===12,s2Redone.worldMatrix);
  // R15c: unselected intermediate X between selected A and B must still expand unselected sibling Y (1e153)
  await call('scene.new');
  const A3=(await call('scene.create',{type:'group',name:'A3'})).hash;
  const X3=(await call('scene.create',{type:'group',name:'X3',parent:A3})).hash;
  const B3=(await call('scene.create',{type:'group',name:'B3',parent:X3})).hash;
  const Y3=(await call('scene.create',{type:'group',name:'Y3',parent:X3})).hash;
  await call('transform.setLiveBatch',{coordinates:'local',items:[
    {id:A3,matrix:[1e155,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]},
    {id:Y3,matrix:[1e153,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]},
  ]});
  const S3=(await call('scene.create',{type:'group',name:'S3'})).hash;
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:S3,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,12,0,0,1]}]});
  await call('edit.history',{action:'undo'});
  await call('scene.select',{mode:'object',ids:[A3,B3]});
  await btnUp.click();
  const a3After=(await call('scene.inspect')).objects.find(o=>o.hash===A3);
  check('R15c unselected sibling Y beneath intermediate X leaves A3 unchanged',a3After.worldMatrix[0]===1e155,a3After.worldMatrix);
  await call('edit.history',{action:'redo'});
  const s3Redone=(await call('scene.inspect')).objects.find(o=>o.hash===S3);
  check('R15c preserves pending Redo',s3Redone.worldMatrix[12]===12,s3Redone.worldMatrix);
  return {pass:true,checks,timings};
}

async function navigationLodChecks(page){
  const checks=[],timings=[];
  const check=(name,pass,detail)=>{checks.push({name,pass,detail});assert.ok(pass,name+' '+JSON.stringify(detail));};
  const result=await page.evaluate(async()=>{
    const call=(name,args={})=>frameAI.call(name,args);
    await call('scene.new');
    const cube=await call('scene.create',{type:'cube',params:{'size x':100,'size y':100,'size z':100}});
    const patch=await call('scene.convert',{id:cube.hash});
    await call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:8}});
    const copies=await call('scene.create',{type:'cloner',inputs:[patch.hash],params:{type:'radial',count:132}});
    const nested=await call('scene.create',{type:'instance',params:{object:copies.hash}});
    await call('scene.select',{mode:'object',ids:[nested.hash]});
    await call('view.set',{index:0,single:true,shading:'solid-isoparms'});
    frameEngine.focusSpline(patch.hash);
    const near=(await call('view.set',{index:0})).camera;
    const far=near.slice();
    for(let axis=8;axis<=10;axis++)far[axis]*=100;
    const scene=frameEngine.scene,source=scene.meshes.find(m=>m.hashId===patch.hash&&!m.replicaMatrix);
    const waitFor=async(camera,coarse)=>{
      await call('view.set',{index:0,camera});
      const until=performance.now()+3000;
      while((source.fastPatch.activeLod<source.fastPatch.fullLod)!==coarse&&performance.now()<until)
        await new Promise(requestAnimationFrame);
    };
    await waitFor(near,false);
    const rows=scene.meshes.filter(m=>m.replicaMatrix).map(m=>({m,pose:m.objectFrame,range:m.connected.range}));
    let transforms=0;
    const onTransform=()=>transforms++;
    window.addEventListener('frame-engine-transform',onTransform);
    try{
      const phases=[],tiers=new Map();
      for(const coarse of [true,false,true,false]){
        const start=performance.now();
        await waitFor(coarse?far:near,coarse);
        await frameEngine.renderer.device.queue.onSubmittedWorkDone();
        let faces=0,ranges=true;
        for(const m of scene.meshes){ranges&&=m.faceBase===faces;faces+=m.triangleCount;}
        // Each packed draw binds the first occurrence's geometry and line
        // group. Verify every member against that exact binding at both tiers.
        const leaders=new Map(),plan=frameEngine.renderer.orderedReplicas;
        if(plan?.buffer)for(const run of plan.runs)if(run.source)for(let i=run.from;i<run.to;i++)leaders.set(scene.meshes[i],run.first);
        const bindings=rows.map(({m})=>{
          const draw=leaders.get(m)??m,line=draw.nativeSurfaceLines;
          ranges&&=line?.resources[0]===m.positions&&line.resources[1]===m.lines&&
            line.resources[5]===m.renderIndices&&line.resources[6]===m.normals;
          return [draw.shadingBindGroup,draw.edgeBindGroup,line?.group,line?.counts];
        });
        const last=tiers.get(coarse),other=tiers.get(!coarse);
        const matches=(prior,k)=>bindings.every((b,i)=>b[k]&&b[k]===prior[i][k]);
        const distinct=(prior,k)=>bindings.every((b,i)=>b[k]&&prior[i][k]&&b[k]!==prior[i][k]);
        tiers.set(coarse,bindings);
        phases.push({coarse,level:source.fastPatch.activeLod,triangles:source.triangleCount,
          reused:!!last&&[0,1,2,3].every(k=>matches(last,k)),
          rebound:!!other&&[0,1,2].every(k=>distinct(other,k))&&matches(other,3),
          ms:performance.now()-start,ranges:ranges&&faces===scene.triangleCount,
          stable:rows.every(({m,pose,range})=>scene.meshes.includes(m)&&m.objectFrame===pose&&m.connected.range===range),
          bound:rows.every(({m})=>m.positions===source.positions&&m.indices===source.indices&&m.normals===source.normals&&
            m.triangleCount===source.triangleCount&&m.connected.flags===source.replicaFlags&&m.connected.flags!==source.connected.flags)});
      }
      return {count:rows.length,nested:rows.filter(({m})=>m.replicaSource?.replicaSource===source).length,
        traversalRanges:rows.filter(({m})=>m.connected.range).length,phases,transforms};
    }finally{window.removeEventListener('frame-engine-transform',onTransform);}
  });
  const {count,nested,phases,transforms}=result;
  check('Dense source has direct and nested occurrences',count===264&&nested===132,result);
  check('Repeated camera transitions reduce triangles then restore full detail',
    phases.every(p=>p.coarse?p.level<8&&p.triangles<phases[1].triangles:p.level===8&&p.triangles===phases[1].triangles),phases);
  check('Camera LOD keeps occurrence identity, pose, ranges and shared geometry',
    phases.every(p=>p.stable&&p.ranges&&p.bound),phases);
  check('Changed tiers rebind geometry and preserve line uniforms across batches',phases.slice(1).every(p=>p.rebound),phases);
  check('Both cached tiers recover the exact shading, edge and line bindings',phases.slice(2).every(p=>p.reused),phases);
  check('Camera LOD does not publish transform edits',transforms===0,result);
  check('Camera-only occurrences do not allocate connected selection ranges',result.traversalRanges===0,result);
  const ms=Math.max(...phases.slice(1).map(p=>p.ms));
  timings.push({name:'Cached assembly LOD transition',ms,budgetMs:500});
  check('Cached camera LOD settles within budget',ms<500,phases);
  const box=await page.locator('#frame-engine-canvas').boundingBox();
  await page.mouse.move(box.x+box.width*.6,box.y+box.height*.45);
  // The warm coarse tier must remain unbound throughout a continuous zoom,
  // including frames that invalidate retained draw state at a 128 m rebase.
  await page.evaluate(()=>{
    const canvas=document.querySelector('#frame-engine-canvas'),s=frameEngine.scene;
    const fp=s.meshes.find(m=>m.fastPatch&&!m.replicaMatrix).fastPatch;
    const rebases=()=>JSON.parse(canvas.dataset.floatingOrigin).rebases;
    const initial=rebases(),rows=[];
    const observer=new MutationObserver(()=>{
      if(rebases()!==initial&&performance.now()<s.lodMotionUntil)rows.push([rebases(),fp.activeLod]);
    });
    observer.observe(canvas,{attributes:true,attributeFilter:['data-floating-origin']});
    window.readZoomTiers=()=>{observer.disconnect();return {initial,rows,full:fp.fullLod};};
  });
  const start=performance.now();
  for(let i=0;i<6;i++)await page.mouse.wheel(0,1000);
  // No draw or diagnostic calls here. A quiet wheel must publish the last view by itself.
  await page.waitForFunction(()=>{
    const m=frameEngine.scene.meshes.find(m=>m.fastPatch&&!m.replicaMatrix);
    return m.fastPatch.activeLod<m.fastPatch.fullLod;
  },null,{timeout:3000});
  const zoomTiers=await page.evaluate(()=>{const result=readZoomTiers();delete window.readZoomTiers;return result;});
  check('Floating origin keeps the current tier during wheel input',zoomTiers.rows.length>0&&
    zoomTiers.rows.every(([,active])=>active===zoomTiers.full),zoomTiers);
  const settled=performance.now()-start;
  timings.push({name:'Wheel to settled assembly LOD',ms:settled,budgetMs:2000});
  check('Real wheel input converges without another redraw request',settled<2000,settled);

  // A held pointer is not another motion sample. A settlement draw must not
  // renew its own deadline forever. Keep the pointer down until after the check.
  const x=box.x+box.width*.68,y=box.y+box.height*.4;
  const state=()=>page.evaluate(()=>{
    const s=frameEngine.scene,c=document.querySelector('#frame-engine-canvas');
    return {deadline:s.lodMotionUntil,now:performance.now(),timer:!!s.lodFrameTimer,
      frames:frameEngine.renderer.geometryFrames,held:JSON.parse(c.dataset.gpuPasses).heldPointers};
  });
  await page.mouse.move(x,y);
  const before=await state();
  await page.mouse.down({button:'right'});
  try{
    await page.mouse.move(x-50,y+20,{steps:4});
    const last=await state();
    await page.waitForFunction(d=>performance.now()>d+320,last.deadline,{timeout:2000});
    const held=await state();
    check('Stationary zoom stops scheduling LOD frames while still pressed',
      held.held===1&&last.deadline>before.deadline&&held.deadline===last.deadline&&!held.timer,{before,last,held});
    await page.mouse.move(x-90,y+30,{steps:3});
    const moved=await state();
    check('Continuing a held zoom starts a fresh motion interval',moved.deadline>held.now,{moved,held});
  }finally{await page.mouse.up({button:'right'});}
  return {pass:true,checks,timings};
}

export const replicasInstancesBrowserStages = [
  {id: "navigationLod", run: navigationLodChecks, isolated: true},
  {id: "instanceBinding", run: instanceBindingChecks},
  {id: "instanceFiles", run: instanceFileChecks, isolated: true},
  {id: "instanceExtrude", run: instanceExtrudeChecks},
  {id: "instanceGeneratorChildren", run: instanceGeneratorChildrenChecks},
  {id: "placedSolidCopy", run: placedSolidCopyChecks},
  {id: "instanceSymmetryCopy", run: instanceSymmetryCopyChecks},
  {id: "symmetrySelection", run: symmetrySelectionChecks},
  {id: "replicaFeedback", run: replicaFeedbackChecks},
  {id: "rescaleCloner", run: rescaleClonerChecks, isolated: true},
  {id: "witch", run: witchChecks, script: true},
  {id: "objectClonerWitch", run: objectClonerWitchChecks, script: true},
];

export const replicasInstancesBrowserChecks = (options = {}) => runBrowserSuite("replicas-instances-browser", replicasInstancesBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("replicas-instances-browser", replicasInstancesBrowserStages, {cli: true, reportFile: "replicas-instances-browser.json"}));
}
