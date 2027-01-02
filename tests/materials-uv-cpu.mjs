import {uiHistorySource} from './command-session-fixture.mjs';
import {keySource} from './hash-codec-fixture.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {isMainModule, runCPUSuite, createCapturedConsole} from "./test-policy.mjs";
import assert from "node:assert/strict";
import vm from "node:vm";
import {webcrypto, createHash} from "node:crypto";
import {extractCommandCatalog, extractBetween, extractStatement, extractFunction, replaceCode} from "./source-extract.mjs";
import {readFile, readdir} from "node:fs/promises";

// Texture history fixture
const {textureHistoryFixture} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // CPU-only DOM/render adapters; codec, transactions, material records and Undo are extracted from the tested main-based runtime.

const id=i=>i.toString(16).padStart(32,'0');
const line=(html,start)=>extractStatement(html,start);
const range=(html,a,b)=>extractBetween(html,a,b);
function textureHistoryFixture(html){
 const no=()=>{};
 const wasm=globalThis.frameWasm;
 const sess=wasm?wasm.editorSession():0;
 if(wasm)wasm.editorSessionHistory(sess,8);if(wasm)wasm.editorSessionHistory(sess,0,{totalLimit:1024*1024*1024,uiLimit:256*1024*1024,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
 const frameHostLeases=new Map();
 const frameSessionHistory=(op,opts)=>{
  if(!wasm)return {ok:true,evicted:[],undoDepth:0,redoDepth:0,rows:[]};
  const r=wasm.editorSessionHistory(sess,op,opts);
  if(r?.ok){
   if(op===2)c.frameLastHistorySerial=r.lastSerial;
   else if(op===3&&r.leaseId)c.frameLastHistorySerial=r.leaseId;
   else if(op===9&&r.value)c.frameLastHistorySerial=Math.max(c.frameLastHistorySerial,(opts?.firstLeaseId||0)+1);
  }
  for(const id of r.evicted||[])frameHostLeases.delete(id);
  return r;
 };
 const c={crypto:webcrypto,structuredClone,console,performance,TextEncoder,TextDecoder,Blob,Response,CompressionStream,DecompressionStream,Uint8Array,Uint32Array,Float32Array,Float64Array,Map,Set,
  frameLastHistorySerial:0,
  materials:[{uid:id(1),name:'Default',h:0,s:0,l:50,emm:0,rough:50,metal:0,opac:100,bump:0}],frameDefaultMaterials:[{uid:id(1),name:'Default',h:0,s:0,l:50,emm:0,rough:50,metal:0,opac:100,bump:0}],nodes:[],selectionArea:'materials',selected:new Set(),selectedTags:new Set(),selectedTag:null,focusId:null,anchorId:null,anchorTag:null,activeMaterial:0,materialAnchor:0,selectedMaterials:new Set([0]),materialSerial:0,materialThumbnails:new Map(),textureImages:new Map(),timelineFrame:0,timelineTotal:120,frameChannels:new Map(),frameAnimationRevision:0,frameChannelSelection:[],frameCurves:{context:[],selection:[],editing:false},
  frameHostLeases,frameBatchContext:null,frameHistoryPins:new Set(),frameSessionHistory,frameRetainedSnapshots:()=>[...frameHostLeases.values()].filter(l=>l.uiSnapshot).map(l=>l.uiSnapshot),frameRetainedUiBytes:()=>{let n=0;for(const l of frameHostLeases.values())if(l.kind===1)n+=l.uiBytes||0;return n;},frameTrimHistory:no,
  frameUITransaction:0,frameBatchDepth:0,root:null,
  FrameAuthorData:{root:()=>c.root,changed:no,reset:no,history:x=>x,restoreNodes:x=>x,reserveNodes:()=>no,setRoot:x=>{c.root=x;},preflightHistory:no},FrameMorph:{sceneChannels:()=>c.frameChannels,historyState:()=>null,restoreEditor:no,request:no},FramePluginRecords:{bytes:()=>0,replacer:undefined,reviver:undefined},FramePlugins:{dispatch:no},
  framePackTrack:x=>x,frameUnpackTrack:x=>x,frameHistoryBudget:{bytes:1024*1024*1024,uiBytes:256*1024*1024,uiSlot:192},framePruneTextureCards:no,frameSyncMaterials:no,render:no,renderTree:no,renderMaterials:no,syncMaterial:no,frameIsPLAPath:()=>false,frameTarget:()=>true,frameEvaluateAnimation:no,frameRefreshAnimationUI:no,frameSelectEngineObjects:no,frameGetTrack:()=>null,$:()=>({dataset:{elementMode:'object'}}),window:{frameEngine:{requestLibrary:no,draw:no}},tagKey:(a,b)=>a+':'+b,
  scene:{records:new Map(),meshes:[]},nativeIOBusy:false,appearanceSignature:'',appearanceRevision:0,polygonResources:new Map(),uvResources:new Map(),refreshMaterialOwners:no,renderer:{},draw:no,shadingMode:'solid',
  undoDepth:()=>frameSessionHistory(2).undoDepth,
  redoDepth:()=>frameSessionHistory(2).redoDepth,
  clearHistory:()=>{frameSessionHistory(8);frameHostLeases.clear();},
  popLastUndo:()=>{let st=frameSessionHistory(12,{isUndo:true});while(st?.kind===2)st=frameSessionHistory(13,{hostOk:true});frameSessionHistory(7);}
 };
 c.node=n=>c.nodes.find(q=>q.id===n);c.children=n=>c.nodes.filter(q=>q.parent===n);c.own=h=>c.nodes.find(n=>n.nativeHash===h);
 c.rememberAppearance=(hash,type,value)=>{c.scene.records.set(hash,{id:hash,type,value});(c.scene.appearanceIds??=new Set()).add(hash);};c.putAppearance=(h,f,t,v)=>{const k=c.FrameHash.address(h,f);c.rememberAppearance(k,t,v);return k;};c.appearanceId=(h,f)=>c.FrameHash.address(h,f);c.appearanceValue=(h,f)=>c.scene.records.get(c.appearanceId(h,f))?.value;c.nativeValue=c.appearanceValue;
 c.window.frameMaterialState=()=>({library:c.materials,owners:c.nodes.map(n=>({hash:n.nativeHash,parent:null,tags:n.tags.filter(t=>t.kind==='material').map(t=>({uid:t.uid,kind:t.kind,materialUID:c.materials[t.material||0].uid}))})),assets:[],dirty:true});
 vm.createContext(c);vm.runInContext(range(html,'// generated material bindings','// end material bindings')+range(html,'    let renderMaterialCache=null,','    function appearanceId(')+range(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();')+'\nconst FrameHash=createFrameHashCodec(),FrameValue=FrameHash.values;this.FrameHash=FrameHash;\n'+keySource+range(html,'function framePruneRemovedMaterials(','function remove(){')+range(html,'function frameMaterialTracks(','function materialCleanupPlan(')+range(html,'function replaceMaterials(','function deleteSelectedMaterials()')+range(html,'    function appearanceLibrary(','    function refreshMaterialOwners(')+range(html,'    async function decodeAppearancePlan(','    function appearanceUVTag(')+[
 'function snapshot(){','function frameLastUiLeaseSnapshot(){','function checkpoint(before)','function commit(action, refresh=true)','function restore(value,heldAnimation=null){','const frameTextureRemovalHistory=','const frameHierarchySnapshots=','async function frameApplyUiLease(','function remove(){','function frameWithdrawChannels(','function frameSerializeChannels(','function frameRestoreChannels('
 ].map(x=>line(html,x)).join('\n')+'\n'+uiHistorySource(html)+range(html,'function createFrameNodeLookup(','const current =')+'\n'+range(html,'function descendants(id){','function treeOrder('),c);
 c.frameUndoUI=back=>c.replayUiFixture(back);
 c.run=s=>vm.runInContext(s,c);c.add=uid=>{const m={...c.frameDefaultMaterials[0],uid:id(uid),name:'Material '+uid};c.materials.push(m);return m;};
 c.object=(n,material,type='mesh',parent=null)=>{const m=c.materials[material],o={id:'n'+n,nativeHash:id(1000+n),parent,type,params:{},tags:m?[{uid:id(2000+n),kind:'material',material,materialUID:m.uid,params:{}}]:[]};c.nodes.push(o);return o;};c.del=ids=>{c.selected=new Set(ids);c.remove();};
 return c;
}
  return {textureHistoryFixture};
})();
export {textureHistoryFixture};

// Texture dnd source contract
const {textureDndSourceContractChecks} = (() => {
  // Structural verification of save/history/material entry points and shipped texture inputs.

const root=new URL('../',import.meta.url),sha=value=>createHash('sha256').update(value).digest('hex');
const REQUIRED_FUNCTIONS=[
 'createFrameHashCodec','snapshot','checkpoint','commit','restore','frameApplyUiLease','transferHistory',
 'replaceMaterials','copySelectedMaterials','appearanceLibrary','syncMaterials',
 'undoObjectCopy','redoObjectCopy','decodeAppearancePlan','saveHash',
 'saveSceneFile','frameSaveBoundFile'
];

async function textureDndSourceContractChecks(){
 const html=await readFile(new URL('index.html',root),'utf8'),checks=[];
 for(const fn of REQUIRED_FUNCTIONS){
  const body=extractFunction(html,fn);
  assert.ok(body.length>32,fn+' body');
  checks.push({name:'Owning runtime symbol '+fn,pass:true});
 }
 const files=(await readdir(new URL('textures/',root))).filter(f=>/^tex-\d+\.[0-9a-f]+\.webp$/.test(f)).sort();
 assert.equal(files.length,32,'Expected 32 built-in runtime WebP textures');
 for(const file of files){
  const bytes=await readFile(new URL('textures/'+file,root));
  assert.ok(bytes.length>64&&bytes.subarray(0,4).toString()==='RIFF'&&bytes.subarray(8,12).toString()==='WEBP',file);
  checks.push({name:'Valid WebP input textures/'+file,pass:true});
 }
 assert.ok(!html.includes('function framePruneGeneratedMaterials('));
 assert.ok(!html.includes('materialArchive'));
 checks.push({name:'No unpublished generated-material lifecycle dependency',pass:true});
 return {pass:true,indexSHA256:sha(html),checks,sourceBindingOnly:true,browserVerified:false,gpuVerified:false};
}
  return {textureDndSourceContractChecks};
})();
export {textureDndSourceContractChecks};

// Texture slot drag
const {textureSlotDragChecks} = (() => {
  const line=(s,a)=>extractStatement(s,a);
const range=(s,a,b)=>extractBetween(s,a,b);
const plain=v=>JSON.parse(JSON.stringify(v)),slots={map:'colorAsset',opacityMap:'opacityAsset',emissionAsset:'emissionAsset',roughAsset:'roughAsset',metalAsset:'metalAsset',normalAsset:'normalAsset',aoAsset:'aoAsset'};
let frameWasm;
function fixture(html){
 const c=textureHistoryFixture(html),noop=()=>{},events=new Map(),buttons=new Map(),elements=new Map();
 const element=(id='',slot)=>{const classes=new Set();const e={id,dataset:slot?{slot,map:slot==='map'?undefined:slot}:{},style:{setProperty:noop},classList:{add:k=>classes.add(k),remove:k=>classes.delete(k),contains:k=>classes.has(k)},setPointerCapture:id=>{c.capture=id;},releasePointerCapture:id=>{c.capture=null;},matches:()=>false,closest:s=>s.includes('.me-tex-btn')&&slot?e:null,remove:()=>{elements.delete(e.id);if(e.parent){e.parent.children.splice(e.parent.children.indexOf(e),1);e.parent=null;}},children:[],replaceChildren:child=>{e.children=[child];child.parent=e;},append:child=>{e.children.push(child);child.parent=e;},insertBefore:(child,before)=>{if(child.parent)child.parent.children.splice(child.parent.children.indexOf(child),1);const i=before?e.children.indexOf(before):e.children.length;assert.ok(i>=0);e.children.splice(i,0,child);child.parent=e;},get firstChild(){return e.children[0]||null;},get nextSibling(){return e.parent?.children[e.parent.children.indexOf(e)+1]||null;},querySelector:()=>e.children[0],focus:noop,getContext:()=>({drawImage:noop})};return e;};
 for(const slot of Object.keys(slots))buttons.set(slot,element(slot,slot));
 c.$=id=>elements.get(id)||null;const append=e=>elements.set(e.id,e);c.document={activeElement:{blur:noop},body:{append,classList:element().classList,style:{setProperty:noop}},createElement:()=>element(),elementFromPoint:()=>c.hit,querySelector:()=>null,querySelectorAll:()=>[...buttons.values()].filter(b=>b.classList.contains('material-drop'))};
 c.all=()=>[...buttons.values()];c.FrameViewWindows={onDocument:(name,fn)=>{const a=events.get(name)||[];a.push(fn);events.set(name,a);},onWindow:(name,fn)=>{const a=events.get(name)||[];a.push(fn);events.set(name,a);}};
 c.Image=class{constructor(){c.imageCreates++;this.complete=true;this.naturalWidth=this.naturalHeight=2;this.dataset={};}async decode(){c.decodes++;if(c.decodeWait)await c.decodeWait;this.complete=true;this.naturalWidth=2;}};c.imageCreates=c.decodes=0;
 c.URL={createObjectURL:()=>`blob:restored-${++c.urlSerial}`,revokeObjectURL:url=>c.revoked.push(url)};c.urlSerial=0;c.revoked=[];
 Object.assign(c,{FrameUI:{queue:noop},frameDrawBrowser:noop,frameViewSections:new Map(),materialClipboard:[],materialGesture:null,suppressMaterialClick:false,frameMaterialUV:()=>c.uv,uv:true,frameHasAlpha:()=>c.alpha,alpha:false,frameTextureRefresh:noop,frameViewportAt:()=>null,refreshMaterialSelection:noop,fileOperationError:e=>{c.error=e;},chooseTexture:()=>{c.picker++;},picker:0,clearMaterialDrop:noop,FrameSpline:{isEditing:()=>false},gizmoSession:null,frameHistoryPins:new Set(),stagedGpuRecord:null,activeGpuLeaseId:0,appearanceRestorePin:null,renderer:{},materialFields:{},matPreview:element('preview'),textureInput:element('input'),numericSession:null});
 for(const id of ['matList','texGrid','texScroll','frame-engine-canvas','tlCur','tlTotal'])elements.set(id,element(id));elements.get('frame-engine-canvas').dataset.elementMode='object';
 c.run(line(html,'function frameResourceURL(')+'\n'+line(html,'const frameModelExtensions=')+'\n'+line(html,'function frameIsModelFile('));
 c.FrameWasmCore=frameWasm;c.frameWasm=frameWasm;c.run(extractFunction(html,'frameUIMaterialSlots'));
 c.run('this.frameMaterialDefaults=frameMaterialDefaults;this.materialKeys=frameMaterialKeys;');
 c.run(range(html,'const frameMaterialAssets=new Map(),','function frameAuthoring('));c.run('this.frameMaterialAssets=frameMaterialAssets;this.frameAssetURLs=frameAssetURLs;this.frameTextureSources=frameTextureSources;');
 c.run(line(html,'function frameMaterialOwner(')+'\n'+range(html,'function frameMaterialEditTarget(','function frameSyncMaterialUV(')+'\n'+range(html,'async function instanceMaterialTexture(','async function assignTexture(')+range(html,'async function assignTexture(','const textureInput='));c.run(line(html,'    function materialHistoryReferences('));c.window.frameEngine.materialHistoryReferences=c.materialHistoryReferences;c.window.frameEngine.capturePolygonSelection=async()=>null;c.frameSetMaterialTag=(n,i)=>{n.tags=[{uid:'assigned',kind:'material',material:i,params:{}}];};
 c.run(range(html,"for(const button of all('.me-tex-btn')){const slot=button.dataset.map||'map',[field]",'\n\nfor(const area of'));
 c.run(range(html,'function captureMaterialGesture(','// BEGIN native-materials-ui'));c.activeTab='tabMaterialMgr';c.texturesLoaded=false;c.textureFiles=['one.png','two.png'];c.activateTab=id=>{c.activeTab=id;if(id==='tabTextures')c.renderTextures();};c.run(range(html,'function textureCard(','async function instanceMaterialTexture('));c.closeMenu=()=>{};c.run(line(html,"FrameViewWindows.onWindow('dragover',")+'\n'+line(html,"FrameViewWindows.onWindow('drop',"));
 c.dispatch=(name,event={})=>Promise.all((events.get(name)||[]).map(fn=>fn({preventDefault:noop,stopImmediatePropagation:noop,...event})));c.events=events;
 c.press=(slot,extra={})=>{const b=buttons.get(slot),e={button:0,pointerId:1,clientX:10,clientY:10,target:b,currentTarget:b,preventDefault:noop,...extra};b.onpointerdown(e);return e;};c.buttons=buttons;c.hit=buttons.get('metalAsset');
 c.addMaterial=()=>{const m=c.add(c.materials.length+1);Object.assign(m,c.frameMaterialDefaults,{roughChannel:1,metalChannel:2,opacityChannel:4,bump:37,normalY:-1,heightBump:23,alphaMode:1});return m;};
 c.activeMaterial=1;c.addMaterial();
 // Register the real public command with inert completion/draw, never a second mutation model.
 const {catalog}=extractCommandCatalog(html);
 c.commands=new Map();c.register=(name,run)=>{const [,description,schema]=catalog[name];c.commands.set(name,{description,schema,run});};
 c.fail=(code,message)=>{throw Object.assign(Error(message),{code});};c.settle=async()=>{};c.materialLibraryGPU=()=>({assetsReady:Promise.resolve()});c.draw=async()=>{};c.frameMaterialUV=()=>c.uv;c.run(line(html,'const runMaterialTexture =')+";this.runMaterialTexture=runMaterialTexture;");
 c.register('material.texture',async args=>{
   const h=frameWasm.editorSession(),fv=c.FrameHash.values;
   let step=frameWasm.editorSessionExec(h,0,{name:'material.texture',args},fv);
   while(step.status===1){
     const replies=[];
     for(const req of step.requests||[]){
       try{const data=await c.runMaterialTexture(req.params,null,false,req.blob);replies.push({slot:req.slot,kind:req.kind,ok:true,data});}
       catch(e){replies.push({slot:req.slot,kind:req.kind,ok:false,code:e.code||'INTERNAL',message:e.message||String(e)});}
     }
     step=frameWasm.editorSessionExec(h,1,{execId:step.execId,replies},fv);
   }
   if(!step.ok)c.fail(step.code||'INVALID_ARGUMENT',step.message||'material.texture failed');
   return step.data;
 });
 return c;
}
async function textureSlotDragChecks(){
 frameWasm=await loadActualBrowserFrameWasmCore();
 globalThis.frameWasm=frameWasm;
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];
 const test=async(name,fn)=>{try{await fn();checks.push({name,pass:true});}catch(e){checks.push({name,pass:false,error:e.stack});}};
  await test('Large material libraries keep identity and imported Default rows remain editable',async()=>{
   const c=fixture(html),library=c.materials,system=library[0],neutral={...system,uid:'f'.repeat(32)},colored={...neutral,h:68,s:95};
   const shown=c.run('('+line(html,'function frameMaterialInLibrary(')+')');
   assert.equal(shown(system,0),false);
   for(const first of [neutral,colored]){
     c.frameInstallMaterialState({assets:[],library:[first]});
     assert.equal(c.materials,library);assert.equal(shown(c.materials[0],0),true);
   }
   const rows=Array(131072).fill(neutral);rows[rows.length-1]=colored;
   c.setMaterialRows(rows);
   assert.equal(c.materials,library);assert.equal(library.length,rows.length);assert.equal(library.at(-1),colored);
   c.setMaterialRows([system]);assert.equal(library.length,1);assert.equal(library[0],system);
 });
 await test('HASH material images appear before built-ins, share decoded images and deduplicate every map slot',async()=>{
  const c=fixture(html),m=c.materials[1];
  for(const slot of ['map','opacityMap','emissionAsset','roughAsset','metalAsset','normalAsset','aoAsset'])await c.loadMaterialTexture('blob:'+slot,slot,m);
  c.removeMaterialTexture('map');c.removeMaterialTexture('metalAsset');m.metalAsset=m.roughAsset;
  c.renderTextures();const grid=c.$('texGrid'),urls=grid.children.map(card=>card.dataset.texture);
  assert.equal(urls.length,7);assert.deepEqual(urls.slice(-2),['textures/one.png','textures/two.png']);
  for(const field of ['opacityAsset','emissionAsset','roughAsset','normalAsset','aoAsset']){const a=c.frameMaterialAssets.get(m[field]),cards=grid.children.filter(card=>card.dataset.texture===a.url);assert.equal(cards.length,1);assert.equal(cards[0].querySelector('img'),c.textureImages.get(a.url));}
  c.renderTextures();assert.deepEqual(grid.children.map(card=>card.dataset.texture),urls);
  c.activeTab='tabTextures';c.frameInstallMaterialState({assets:[{uid:'a'.repeat(32),path:'',bytes:new Uint8Array([9,8,7])}],library:[{...m,name:'Loaded texture',normalAsset:'a'.repeat(32)}]});
  assert.ok(grid.children.some(card=>card.title==='Loaded texture — Normal'));
 });
 await test('All seven by seven slot transfers share the existing image and preserve source and target parameters',async()=>{
  for(const sourceSlot of Object.keys(slots))for(const targetSlot of Object.keys(slots)){
   const c=fixture(html),a=c.materials[1],b=c.addMaterial();await c.loadMaterialTexture('blob:one',sourceSlot,a);const asset=a[slots[sourceSlot]],image=c.textureImages.get('blob:one'),before={...a},settings=Object.fromEntries(c.materialKeys.map(k=>[k,b[k]])),history=c.undoDepth();
   await c.instanceMaterialTexture(asset,targetSlot,b);assert.equal(b[slots[targetSlot]],asset);assert.deepEqual(a,before);assert.deepEqual(Object.fromEntries(c.materialKeys.map(k=>[k,b[k]])),settings);assert.equal(c.frameMaterialAssets.size,1);assert.equal(c.imageCreates,1);assert.equal(c.textureImages.get('blob:one'),image);assert.equal(c.undoDepth(),history+1);if(targetSlot==='map')assert.equal(b.map,image);if(targetSlot==='opacityMap')assert.equal(b.opacityMap,image);
  }
 });
 await test('Instance replacement touches only the destination map, preserving packed sibling and independent alpha',async()=>{
  const c=fixture(html),m=c.materials[1];c.alpha=true;await c.loadMaterialTexture('blob:alpha','map',m);const old=m.colorAsset;await c.loadMaterialTexture('blob:orm','roughAsset',m,null,true);const shared=m.roughAsset;await c.instanceMaterialTexture(shared,'map',m);assert.equal(m.opacityAsset,old);assert.equal(m.opacityChannel,3);assert.equal(m.roughAsset,shared);assert.equal(m.metalAsset,shared);assert.equal(m.aoAsset,shared);assert.equal(m.map,c.textureImages.get('blob:orm'));
 });
 await test('Deleting one source or target slot leaves other shared references and native assets live',async()=>{
  const c=fixture(html),a=c.materials[1],b=c.addMaterial();await c.loadMaterialTexture('blob:one','roughAsset',a);const asset=a.roughAsset;await c.instanceMaterialTexture(asset,'metalAsset',a);await c.instanceMaterialTexture(asset,'emissionAsset',b);c.removeMaterialTexture('roughAsset');c.syncMaterials();assert.equal(a.metalAsset,asset);assert.equal(b.emissionAsset,asset);assert.deepEqual([...c.scene.records.get(c.FrameHash.K.assets).value],[asset]);c.materials.splice(1,1);c.syncMaterials();assert.deepEqual([...c.scene.records.get(c.FrameHash.K.assets).value],[asset]);c.activeMaterial=1;c.removeMaterialTexture('emissionAsset');c.syncMaterials();assert.equal(c.scene.records.has(c.FrameHash.K.assets),false);assert.equal(c.frameMaterialAssets.has(asset),true,'Frontend cache retains Undo resources');
 });
 await test('Actual native Undo/Redo restores exact shared asset identities and cached image objects',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','map');const asset=c.materials[1].colorAsset,img=c.materials[1].map;await c.instanceMaterialTexture(asset,'opacityMap');await c.frameUndoUI(true);assert.equal(c.materials[1].opacityAsset,undefined);assert.equal(c.materials[1].map,img);await c.frameUndoUI(false);assert.equal(c.materials[1].opacityAsset,asset);assert.equal(c.materials[1].opacityMap,img);assert.equal(c.frameMaterialAssets.size,1);
 });
 await test('Undo removes a new map binding and retains its image on the Textures shelf',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:newly-assigned','map');const asset=c.materials[1].colorAsset,img=c.materials[1].map;
  await c.frameUndoUI(true);assert.equal(c.materials[1].colorAsset,undefined);
  assert.ok(c.$('texGrid').children.some(card=>card.dataset.texture==='blob:newly-assigned'&&card.querySelector('img')===img));
  await c.frameUndoUI(false);assert.equal(c.materials[1].colorAsset,asset);assert.equal(c.materials[1].map,img);
 });
 await test('Removing the last reference in every slot removes only its shelf card, with exact Undo/Redo',async()=>{
  for(const slot of Object.keys(slots))for(const visible of [false,true]){
   const c=fixture(html);await c.loadMaterialTexture('blob:removed',slot);const asset=c.materials[1][slots[slot]],img=c.textureImages.get('blob:removed');c.frameAddTexture('blob:unassigned','Unassigned');c.renderTextures();if(visible)c.activeTab='tabTextures';
   const present=()=>c.$('texGrid').children.some(card=>card.dataset.texture==='blob:removed');assert.ok(present());c.removeMaterialTexture(slot);assert.equal(present(),false);c.renderTextures();assert.equal(present(),false);assert.ok(c.$('texGrid').children.some(card=>card.dataset.texture==='blob:unassigned'));assert.equal(c.frameMaterialAssets.has(asset),true);assert.equal(c.textureImages.get('blob:removed'),img);assert.equal(c.revoked.length,0);
   await c.frameUndoUI(true);c.renderTextures();assert.ok(present());assert.equal(c.materials[1][slots[slot]],asset);assert.equal(c.textureImages.get('blob:removed'),img);await c.frameUndoUI(false);assert.equal(present(),false);
  }
 });
 await test('Deleting owners prunes only their last images and keeps the built-in shelf across history',async()=>{
  for(const tab of ['tabTextures','tabMaterialMgr']){
   const c=fixture(html),a=c.materials[1],b=c.addMaterial(),first=c.object(1,1),second=c.object(2,2);
   await c.loadMaterialTexture('blob:leaves','map',a);await c.instanceMaterialTexture(a.colorAsset,'roughAsset',b);
   await c.loadMaterialTexture('textures/one.png','normalAsset',b);
   const camera=c.object(3,0,'render');camera.params['environment image']=a.colorAsset;
   c.frameAddTexture('blob:unassigned','Unassigned');c.renderTextures();c.activeTab=tab;
   const shelf=()=>Array.from(c.$('texGrid').children,card=>card.dataset.texture);
   const original=shelf();c.del([first.id]);c.del([second.id]);
   assert.deepEqual(shelf(),original,'The environment still owns the shared image');
   c.del([camera.id]);const pruned=original.filter(url=>url!=='blob:leaves');
   assert.deepEqual(shelf(),pruned);
   await c.frameUndoUI(true);assert.deepEqual(shelf(),original);
   await c.frameUndoUI(false);assert.deepEqual(shelf(),pruned);
  }
 });
 await test('Shared slots, materials, source URLs and environment references preserve the shelf card',async()=>{
  for(const kind of ['slot','material','url','environment-id','environment-url']){
   const c=fixture(html),m=c.materials[1];await c.loadMaterialTexture('blob:shared','roughAsset');const asset=m.roughAsset;
   if(kind==='slot')await c.instanceMaterialTexture(asset,'metalAsset',m);
   if(kind==='material')await c.instanceMaterialTexture(asset,'normalAsset',c.addMaterial());
   if(kind==='url'){const other=c.addMaterial(),alias='a'.repeat(32);c.frameMaterialAssets.set(alias,{uid:alias,url:'blob:shared'});other.emissionAsset=alias;}
   if(kind.startsWith('environment'))c.nodes.push({id:'env',type:'render',params:{'environment image':kind==='environment-id'?asset:'blob:shared'},tags:[]});
   c.renderTextures();c.removeMaterialTexture('roughAsset');assert.ok(c.$('texGrid').children.some(card=>card.dataset.texture==='blob:shared'),kind);
  }
 });
 await test('Replacing color removes linked alpha but preserves a separate luminance mask',async()=>{
  const c=fixture(html),m=c.materials[1];
  c.alpha=true;await c.loadMaterialTexture('blob:linked','map');
  assert.equal(m.opacityAsset,m.colorAsset);assert.equal(m.opacityChannel,3);
  c.alpha=false;await c.loadMaterialTexture('blob:opaque','map');
  assert.equal(m.opacityAsset,undefined);assert.equal(m.opacityMap,null);assert.equal(m.opacityTexture,null);
  await c.loadMaterialTexture('blob:mask','opacityMap');
  const mask=m.opacityAsset,img=m.opacityMap;
  c.alpha=true;await c.loadMaterialTexture('blob:new','map');
  assert.equal(m.opacityAsset,mask);assert.equal(m.opacityMap,img);assert.equal(m.opacityChannel,4);
 });
 await test('Both single-map edits retain the other channel of a combined image',async()=>{
  for(const [field,other,key,ch] of [['roughAsset','metalAsset','metalChannel',2],['metalAsset','roughAsset','roughChannel',1]]){
   const c=fixture(html),m=c.materials[1],asset=c.frameMaterialAsset('blob:legacy');
   m.metalRoughAsset=asset;
   await c.loadMaterialTexture('blob:single',field);
   assert.equal(m.metalRoughAsset,undefined);assert.equal(m[other],asset);assert.equal(m[key],ch);
  }
 });
 await test('Linked base alpha removes its last shelf reference together, while packed ORM survives until its last slot',async()=>{
  const c=fixture(html),m=c.materials[1];c.alpha=true;await c.loadMaterialTexture('blob:alpha','map');c.renderTextures();c.removeMaterialTexture('map');assert.equal(m.opacityAsset,undefined);assert.ok(!c.$('texGrid').children.some(card=>card.dataset.texture==='blob:alpha'));
  await c.loadMaterialTexture('blob:orm','roughAsset',m,null,true);c.renderTextures();for(const slot of ['roughAsset','metalAsset']){c.removeMaterialTexture(slot);assert.ok(c.$('texGrid').children.some(card=>card.dataset.texture==='blob:orm'));}c.removeMaterialTexture('aoAsset');assert.ok(!c.$('texGrid').children.some(card=>card.dataset.texture==='blob:orm'));
 });
 await test('HASH keeps valid modern optics in ambiguous rows and upgrades only a distinct former layout',async()=>{
  const c=fixture(html),{K,T,address,newId,pack,index,read}=c.FrameHash;
  const load=async rows=>{
   const ids=rows.map(()=>newId()),items=[{id:K.materials,type:T.ids,value:ids}];
   rows.forEach((value,i)=>items.push({id:address(ids[i],'parameters'),type:T.float64,value}));
   const file=new Blob(await Promise.all(items.map(async r=>(await pack(r)).blob)));
   const map=await index(file),decoded=new Map();
   await c.decodeAppearancePlan(async(id,type)=>{
    const meta=map.get(id);if(!meta)return;
    assert.equal(meta.type,type);
    const value=await read(file,meta);decoded.set(id,{id,type,value});return value;
   },map,[],decoded);
   return ids.map(id=>[...decoded.get(address(id,'parameters')).value]);
  };
  const base=[120,90,35,200,40,10,7,15,4,3,2,1,3,55,90,-0,-1];
  const tails=[[2,1.5,2,4],[1,4,100,3],[20,1.7,20,4],[65,1.2,2,1],[2,3,4,5,6]];
  assert.deepEqual(await load(tails.map(t=>Float64Array.from([...base,...t]))),
   [[2,1.5,2],[1,4,100],[1.7,40,4],[1.2,100,1],[2,3,4]].map(t=>[...base,...t]));
  assert.deepEqual(await load([Float64Array.from(base.slice(0,8))]),[base.slice(0,8)]);
  for(const bad of [base.slice(0,7),[...base,15,0,0,0],[...base,20,1.7,20,4,2]])
   await assert.rejects(load([Float64Array.from(bad)]),/Invalid HASH material parameters/);
 });
 await test('Native HASH stores one payload for all instances and reloads one decoded image object',async()=>{
  const c=fixture(html),a=c.materials[1],b=c.addMaterial(),bytes=new Uint8Array([137,80,78,71,1,2,3]);c.frameMaterialAsset('blob:one',bytes);await c.loadMaterialTexture('blob:one','map',a);const asset=a.colorAsset;await c.instanceMaterialTexture(asset,'opacityMap',a);await c.instanceMaterialTexture(asset,'map',b);await c.instanceMaterialTexture(asset,'normalAsset',b);c.syncMaterials();const {K,T}=c.FrameHash;assert.deepEqual([...c.scene.records.get(K.assets).value],[asset]);assert.equal([...c.scene.records.values()].filter(r=>r.type===T.bytes&&r.value===bytes).length,1);
  const parts=[];for(const record of c.scene.records.values())parts.push((await c.FrameHash.pack(record)).blob);const file=new Blob(parts),map=await c.FrameHash.index(file),decoded=new Map();await c.decodeAppearancePlan(async(key,type)=>{const meta=map.get(key);if(!meta)return undefined;assert.equal(meta.type,type);const value=await c.FrameHash.read(file,meta);decoded.set(key,{id:key,type,value});return value;},map,[],decoded);c.scene.records=decoded;const loaded=c.appearanceLibrary();assert.equal(loaded.assets.length,1);assert.deepEqual([...loaded.assets[0].bytes],[...bytes]);c.frameInstallMaterialState(loaded);const aa=c.materials.find(m=>m.uid===a.uid),bb=c.materials.find(m=>m.uid===b.uid);assert.equal(aa.colorAsset,asset);assert.equal(aa.opacityAsset,asset);assert.equal(bb.colorAsset,asset);assert.equal(bb.normalAsset,asset);assert.equal(aa.map,aa.opacityMap);assert.equal(aa.map,bb.map);assert.equal(c.imageCreates,1,'Unchanged UID and payload reuse the original decoded image');assert.equal(c.revoked.length,0);
 });
 await test('A second pointer cannot take an occupied slot; a chorded release cancels its drop',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:primary','roughAsset');
  const history=c.undoDepth();
  c.press('roughAsset',{pointerId:2,pointerType:'touch',isPrimary:false});
  assert.equal(c.materialGesture,null);
  c.press('roughAsset');
  c.press('roughAsset',{pointerId:2});
  assert.equal(c.materialGesture.pointerId,1);
  c.dispatch('pointermove',{pointerId:1,clientX:25,clientY:25});
  c.dispatch('pointerup',{pointerId:1,button:2,clientX:25,clientY:25});
  assert.equal(c.materialGesture,null);
  assert.equal(c.undoDepth(),history);
  assert.equal(c.materials[1].metalAsset,undefined);
 });
 await test('Occupied slot native pointer path creates a linked copy and suppresses release click',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');const a=c.materials[1],asset=a.roughAsset,history=c.undoDepth();c.press('roughAsset');assert.equal(c.materialGesture.asset,asset);assert.equal(c.capture,1);c.dispatch('pointermove',{pointerId:1,clientX:25,clientY:25});assert.equal(c.hit.classList.contains('material-drop'),true);c.dispatch('pointerup',{pointerId:1,clientX:25,clientY:25});await Promise.resolve();c.buttons.get('roughAsset').onclick({detail:1});assert.equal(a.roughAsset,asset);assert.equal(a.metalAsset,asset);assert.equal(a.metalChannel,2);assert.equal(c.undoDepth(),history+1);assert.equal(c.picker,0);assert.equal(c.capture,null);assert.equal(c.materialGesture,null);assert.equal(c.hit.classList.contains('material-drop'),false);
 });
 await test('No movement preserves click-to-remove and empty click-to-load',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');c.press('roughAsset');c.dispatch('pointerup',{pointerId:1,clientX:10,clientY:10});c.buttons.get('roughAsset').onclick({detail:1});assert.equal(c.materials[1].roughAsset,undefined);c.press('roughAsset');c.buttons.get('roughAsset').onclick({detail:1});assert.equal(c.picker,1);
 });
 await test('Self-drop, identical-target drop and invalid-target drop are no-ops',async()=>{
  for(const kind of ['self','identical','outside']){const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');if(kind==='identical')await c.instanceMaterialTexture(c.materials[1].roughAsset,'metalAsset');const before=c.snapshot(),history=c.undoDepth();c.hit=kind==='self'?c.buttons.get('roughAsset'):kind==='outside'?null:c.buttons.get('metalAsset');c.press('roughAsset');c.dispatch('pointermove',{pointerId:1,clientX:25,clientY:25});c.dispatch('pointerup',{pointerId:1,clientX:25,clientY:25});await Promise.resolve();assert.deepEqual(c.snapshot(),before);assert.equal(c.undoDepth(),history);}
 });
 await test('Escape, blur, pointercancel and lost capture cancel without mutation or click removal',async()=>{
  for(const event of ['keydown','blur','pointercancel','lostpointercapture']){const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');const before=c.snapshot(),history=c.undoDepth();c.press('roughAsset');c.dispatch('pointermove',{pointerId:1,clientX:25,clientY:25});c.dispatch(event,{pointerId:1,key:'Escape'});c.buttons.get('roughAsset').onclick({detail:1});assert.deepEqual(c.snapshot(),before);assert.equal(c.undoDepth(),history);assert.equal(c.materialGesture,null);assert.equal(c.capture,null);}
 });
 await test('Stale removed source/material cancels drop and pointer IDs do not complete another gesture',async()=>{
  for(const kind of ['removed','changed']){const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');c.press('roughAsset');c.dispatch('pointermove',{pointerId:2,clientX:25,clientY:25});assert.equal(c.materialGesture.moved,false);c.dispatch('pointermove',{pointerId:1,clientX:25,clientY:25});if(kind==='removed')c.materials.splice(1,1);else c.materials[1].roughAsset='replacement';const before=c.snapshot();c.dispatch('pointerup',{pointerId:2,clientX:25,clientY:25});assert.ok(c.materialGesture);c.dispatch('pointerup',{pointerId:1,clientX:25,clientY:25});assert.deepEqual(c.snapshot(),before);}
 });
 await test('Pending image decode cannot assign into a removed material',async()=>{
  const c=fixture(html),m=c.materials[1];c.frameMaterialAsset('blob:slow');const img=c.frameMaterialImage('blob:slow');img.complete=false;let resolve;c.decodeWait=new Promise(r=>resolve=r);const task=c.instanceMaterialTexture(c.frameAssetURLs.get('blob:slow'),'roughAsset',m);c.materials.splice(1,1);resolve();await task;assert.equal(m.roughAsset,undefined);assert.equal(c.undoDepth(),0);
 });
 await test('Immutable Default creates one editable material sharing the source asset',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');const asset=c.materials[1].roughAsset,original=plain(c.materials[0]);await c.instanceMaterialTexture(asset,'roughAsset',c.materials[0]);assert.equal(c.materials.length,3);assert.deepEqual(plain(c.materials[0]),original);assert.equal(c.materials[2].roughAsset,asset);assert.equal(c.frameMaterialAssets.size,1);
 });
 await test('AO requires a UV owner, and unknown asset/slot fail before mutation',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');const before=c.snapshot(),asset=c.materials[1].roughAsset;c.uv=false;await assert.rejects(c.instanceMaterialTexture(asset,'aoAsset'),/AO requires/);await assert.rejects(c.instanceMaterialTexture('unknown','roughAsset'),/Missing material/);await assert.rejects(c.instanceMaterialTexture(asset,'invalid'),/Unknown texture/);assert.deepEqual(c.snapshot(),before);
 });
 await test('Public asset API reuses UID across materials, accepts explicit channels and validates sources atomically',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');const source=c.materials[1],target=c.addMaterial(),command=c.commands.get('material.texture'),asset=source.roughAsset;assert.equal(command.schema.properties.asset.type,'string');await command.run({material:target.uid,slot:'metalness',asset,channel:'a'});assert.equal(target.metalAsset,asset);assert.equal(target.metalChannel,3);assert.equal(c.frameMaterialAssets.size,1);const before=c.snapshot();for(const args of [{asset:'missing'},{asset,url:'x'},{asset,base64:'x'},{asset,remove:true},{asset,slot:'normal',channel:'g'},{}])await assert.rejects(command.run({material:target.uid,slot:'roughness',...args}),e=>['NOT_FOUND','INVALID_ARGUMENT'].includes(e.code));assert.deepEqual(c.snapshot(),before);
 });
 await test('Repeated cached assignments allocate neither new decoded images nor new asset payloads',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');const asset=c.materials[1].roughAsset;const at=performance.now();for(let i=0;i<1000;i++){await c.instanceMaterialTexture(asset,'metalAsset');c.removeMaterialTexture('metalAsset');}const ms=performance.now()-at;assert.equal(c.frameMaterialAssets.size,1);assert.equal(c.imageCreates,1);assert.equal(c.decodes,0);timings.push({name:'1000 completed shared assignments plus removals, CPU native metadata/history with rendering inert',ms,budgetMs:2000});assert.ok(ms<2000);
 });
 await test('First Normal instance initializes strength, while replacing a zero-strength normal preserves zero',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');const m=c.materials[1],asset=m.roughAsset;m.bump=0;await c.instanceMaterialTexture(asset,'normalAsset');assert.equal(m.bump,100);m.bump=0;await c.loadMaterialTexture('blob:other','emissionAsset');await c.instanceMaterialTexture(m.emissionAsset,'normalAsset');assert.equal(m.bump,0);
 });
 await test('Imported cards always precede lazy built-ins; moving an existing image to the front creates no duplicate',async()=>{
  const c=fixture(html),grid=c.$('texGrid'),file=name=>({name,type:'image/png',arrayBuffer:async()=>new Uint8Array([1,2]).buffer});await c.frameImportTexture(file('First.png'));c.renderTextures();await c.frameImportTexture(file('Second.png'));assert.deepEqual(grid.children.map(e=>e.title),['Second.png','First.png','Built-in texture 1','Built-in texture 2']);c.frameAddTexture('textures/two.png','ignored');assert.deepEqual(grid.children.map(e=>e.title),['Built-in texture 2','Second.png','First.png','Built-in texture 1']);assert.equal(grid.children.filter(e=>e.dataset.texture==='textures/two.png').length,1);assert.equal(c.undoDepth(),0);assert.equal(c.$('texScroll').scrollTop,0);
  const d=fixture(html);d.frameAddTexture('textures/one.png','Already used');d.renderTextures();assert.equal(d.$('texGrid').children.filter(e=>e.dataset.texture==='textures/one.png').length,1);
 });
 await test('Native image hover switches both tabs, and a drop on Textures adds only a shared library card',async()=>{
  const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');const m=c.materials[1],before=c.snapshot(),history=c.undoDepth(),tab=id=>{const el={id,closest:s=>s.includes('#'+id)?el:null};return el;};c.press('roughAsset');c.hit=tab('tabTextures');c.dispatch('pointermove',{pointerId:1,clientX:25,clientY:25});assert.equal(c.activeTab,'tabTextures');assert.equal(c.capture,1);c.dispatch('pointerup',{pointerId:1,clientX:25,clientY:25});assert.equal(c.$('texGrid').children[0].dataset.texture,'blob:one');assert.deepEqual(c.snapshot(),before);assert.equal(c.undoDepth(),history);
  const card=c.$('texGrid').children[0];card.closest=s=>s==='.tex-card'?card:null;c.$('texGrid').onpointerdown({button:0,pointerId:2,clientX:10,clientY:10,target:card,currentTarget:c.$('texGrid'),preventDefault:()=>{}});c.hit=tab('tabMaterialMgr');c.dispatch('pointermove',{pointerId:2,clientX:25,clientY:25});assert.equal(c.activeTab,'tabMaterialMgr');c.hit=c.buttons.get('metalAsset');c.dispatch('pointerup',{pointerId:2,clientX:26,clientY:26});assert.equal(m.metalAsset,m.roughAsset);assert.equal(c.frameMaterialAssets.size,1);
 });
 await test('OS image dragover opens Material Editor and Textures; document-only drags leave the tab unchanged',()=>{
  const c=fixture(html),tab=id=>{const el={id,closest:s=>s.includes('#'+id)?el:null};return el;};for(const id of ['tabTextures','tabMaterialMgr']){c.dispatch('dragover',{target:tab(id),dataTransfer:{types:['Files'],items:[{kind:'file',type:'image/png'}]}});assert.equal(c.activeTab,id);}c.dispatch('dragover',{target:tab('tabTextures'),dataTransfer:{types:['Files'],items:[{kind:'file',type:'application/pdf'}]}});assert.equal(c.activeTab,'tabMaterialMgr');
 });
 await test('Async OS multi-file imports keep drop order at the front, newest batch first, without scene Undo in the library',async()=>{
  const c=fixture(html);c.renderTextures();let releaseA,releaseB;const delayed=(name,set)=>({name,type:'image/png',arrayBuffer:()=>new Promise(r=>set(()=>r(new Uint8Array([1]).buffer)))}),target={closest:s=>s.includes('#texturesPanel')?target:null};const a=delayed('A.png',r=>releaseA=r),b=delayed('B.png',r=>releaseB=r);const first=c.dispatch('drop',{target,dataTransfer:{files:[a,b]},clientX:1,clientY:1});assert.deepEqual(c.$('texGrid').children.slice(0,2).map(e=>e.title),['A.png','B.png']);const second=c.dispatch('drop',{target,dataTransfer:{files:[{name:'C.png',type:'image/png',arrayBuffer:async()=>new Uint8Array([2]).buffer}]},clientX:1,clientY:1});releaseB();await second;releaseA();await first;assert.deepEqual(c.$('texGrid').children.map(e=>e.title),['C.png','A.png','B.png','Built-in texture 1','Built-in texture 2']);assert.ok(c.$('texGrid').children.every(e=>e.dataset.pending===undefined));assert.equal(c.undoDepth(),0);assert.equal(c.frameMaterialAssets.size,0);assert.equal(c.frameTextureSources.size,3);assert.equal(c.imageCreates,5,'Each imported and stock image has a single cached image object');
 });
 await test('Async OS imports retain the captured material/slot, and scene replacement prevents late assignment',async()=>{
  for(const reset of [false,true]){const c=fixture(html),m=c.materials[1],other=c.addMaterial();let release;const task=c.dispatch('drop',{target:c.buttons.get('roughAsset'),dataTransfer:{files:[{name:'slow.png',type:'image/png',arrayBuffer:()=>new Promise(r=>release=()=>r(new Uint8Array([1]).buffer))}]},clientX:1,clientY:1});c.activeMaterial=2;if(reset)c.nodes=[];release();await task;assert.equal(!!m.roughAsset,!reset);assert.equal(other.roughAsset,undefined);assert.equal(c.undoDepth(),reset?0:1);}
 });
 await test('Failed asynchronous image imports remove only their pending card and revoke the failed URL',async()=>{
  const c=fixture(html);c.renderTextures();await assert.rejects(c.frameImportTexture({name:'broken.png',arrayBuffer:async()=>{throw Error('broken file');}}),/broken file/);assert.deepEqual(c.$('texGrid').children.map(e=>e.title),['Built-in texture 1','Built-in texture 2']);assert.equal(c.frameMaterialAssets.size,0);assert.equal(c.textureImages.size,2);assert.equal(c.revoked.length,1);assert.equal(c.undoDepth(),0);
 });
 await test('File-picker import also adds to the front and retains its material before the asynchronous read',async()=>{
  const c=fixture(html),m=c.materials[1],other=c.addMaterial();c.renderTextures();c.run(line(html,'function chooseTexture(')+'\n'+line(html,'textureInput.onchange='));let release;c.textureInput.click=()=>{};c.chooseTexture('roughAsset');c.textureInput.files=[{name:'picker.png',type:'image/png',arrayBuffer:()=>new Promise(r=>release=()=>r(new Uint8Array([1]).buffer))}];const task=c.textureInput.onchange();assert.equal(c.$('texGrid').children[0].title,'picker.png');c.activeMaterial=2;c.chooseTexture('normalAsset');release();await task;assert.ok(m.roughAsset);assert.equal(other.normalAsset,undefined);assert.equal(c.frameMaterialAssets.size,1);
 });
 await test('Cached but undecoded library image waits before object assignment, preserving one image',async()=>{
  const c=fixture(html), owner=c.object(1,1);
  c.textureCard('textures/loading.png','Loading');
  const img=c.textureImages.get('textures/loading.png');img.complete=false;img.naturalWidth=0;let release;c.decodeWait=new Promise(r=>release=r);const before=c.snapshot();c.frameHasAlpha=image=>{assert.ok(image.complete&&image.naturalWidth);return false;};const task=c.assignTexture(owner.id,'textures/loading.png');await Promise.resolve();assert.equal(c.decodes,1);assert.deepEqual(c.snapshot(),before);assert.equal(c.undoDepth(),0);release();await task;assert.equal(c.materials[owner.tags[0].material].map,img);assert.equal(c.imageCreates,1);assert.equal(c.undoDepth(),1);
 });
 await test('Historical cached-image assignment without decode is rejected by the readiness oracle',async()=>{
  const c=fixture(html);c.run(replaceCode(range(html,'async function assignTexture(','const textureInput='),'const img=frameMaterialImage(url);if(!img.complete||!img.naturalWidth)await frameDecodeMaterialImage(url,img);','let img=textureImages.get(url);if(!img){img=new Image();img.src=url;await img.decode();textureImages.set(url,img);}'));const owner=c.object(1,1),img=c.frameMaterialImage('textures/loading.png');img.complete=false;img.naturalWidth=0;c.frameHasAlpha=image=>{assert.ok(image.complete&&image.naturalWidth,'Undecoded image reached material transaction');return false;};await assert.rejects(c.assignTexture(owner.id,'textures/loading.png'),/Undecoded image/);assert.equal(c.decodes,0);
 });
 await test('Keyboard Enter/Space activations survive canceled-drag suppression while pointer release clicks remain suppressed',async()=>{
  for(const key of ['Enter','Space']){const c=fixture(html);await c.loadMaterialTexture('blob:one','roughAsset');c.press('roughAsset');c.dispatch('pointermove',{pointerId:1,clientX:25,clientY:25});c.dispatch('keydown',{key:'Escape'});assert.equal(c.suppressMaterialClick,true);c.buttons.get('roughAsset').onclick({detail:0,key});assert.equal(c.suppressMaterialClick,false);assert.equal(c.materials[1].roughAsset,undefined);c.buttons.get('roughAsset').onclick({detail:0,key});assert.equal(c.picker,1);}
 });
 await test('Shelf-owned embedded sources survive New and remain outside document serialization until assigned',async()=>{
  const c=fixture(html),url=await c.frameImportTexture({name:'shelf.png',arrayBuffer:async()=>new Uint8Array([1,2,3]).buffer}),id=c.frameAssetURLs.get(url),img=c.textureImages.get(url);await c.loadMaterialTexture(url,'map');c.clearHistory();c.frameInstallMaterialState(null);assert.equal(c.frameMaterialAssets.size,0);assert.equal(c.frameTextureSources.size,1);assert.equal(c.revoked.length,0);assert.equal(c.$('texGrid').children[0].dataset.texture,url);assert.equal(c.frameMaterialState().assets.length,0);await c.loadMaterialTexture(url,'map');const m=c.materials.at(-1);assert.equal(m.colorAsset,id);assert.equal(m.map,img);assert.deepEqual([...c.frameMaterialAssets.get(id).bytes],[1,2,3]);
 });
 await test('Repeated same-UID HASH installs retain shelf order, one URL and image, with byte-equivalent decoded payloads',async()=>{
  const c=fixture(html),url=await c.frameImportTexture({name:'shelf.png',arrayBuffer:async()=>new Uint8Array([4,5,6]).buffer});await c.loadMaterialTexture(url,'map');c.syncMaterials();const id=c.materials[1].colorAsset,img=c.materials[1].map;for(let i=0;i<5;i++){const data=c.appearanceLibrary();data.assets=data.assets.map(a=>({...a,bytes:new Uint8Array(a.bytes)}));c.clearHistory();c.frameInstallMaterialState(data);assert.equal(c.materials[1].map,img);assert.equal(c.materials[1].texture,url);assert.equal(c.materials[1].colorAsset,id);}assert.equal(c.$('texGrid').children.length,1);assert.equal(c.frameTextureSources.size,1);assert.equal(c.urlSerial,1);assert.equal(c.revoked.length,0);
 });
 await test('Production Merge appearance install and rollback retain prior edit Undo/Redo URLs and payload identities',async()=>{
  const c=fixture(html);c.releaseMaterialState=()=>{};c.run(range(html,'    function captureMergeAppearance(','    function releaseMergeAppearance('));const bytes=new Uint8Array([7,8,9]);c.frameMaterialAsset('blob:original',bytes);await c.loadMaterialTexture('blob:original','map');const uid=c.materials[1].uid,asset=c.materials[1].colorAsset,img=c.materials[1].map;c.commit(()=>{c.materials[1].rough=12;},false);c.syncMaterials();const before=c.captureMergeAppearance(c.scene),existing=c.appearanceLibrary();const imported=c.addMaterial();c.frameMaterialAsset('blob:imported',new Uint8Array([10,11]));await c.loadMaterialTexture('blob:imported','map',imported);c.popLastUndo();c.syncMaterials();const merged=c.appearanceLibrary();c.frameInstallMaterialState(merged);assert.equal(c.materials.find(m=>m.uid===uid).map,img);assert.equal(c.revoked.includes('blob:original'),false);
  assert.equal(c.restoreMergeAppearance(c.scene,c.renderer,before),true);assert.equal(c.materials.find(m=>m.uid===uid).map,img);await c.frameUndoUI(true);assert.equal(c.materials.find(m=>m.uid===uid).rough,50);assert.equal(c.materials.find(m=>m.uid===uid).map,img);assert.equal(c.frameMaterialState().library.find(m=>m.uid===uid).colorAsset,asset);assert.equal(c.frameMaterialAssets.get(asset).bytes,bytes);await c.frameUndoUI(false);assert.equal(c.materials.find(m=>m.uid===uid).rough,12);assert.equal(c.materials.find(m=>m.uid===uid).map,img);c.frameInstallMaterialState(merged);assert.equal(c.materials.find(m=>m.uid===uid).map,img);c.restoreMergeAppearance(c.scene,c.renderer,before);assert.equal(c.materials.find(m=>m.uid===uid).map,img);assert.equal(c.revoked.includes('blob:original'),false);assert.equal(c.frameTextureSources.has(asset),true);assert.equal(existing.assets[0].url,undefined);
 });
 await test('Historical scalar-only references reactivate their payload after an intervening install',async()=>{
  const c=fixture(html);const bytes=new Uint8Array([3,6,9]);c.frameMaterialAsset('blob:scalar',bytes);await c.loadMaterialTexture('blob:scalar','roughAsset');const uid=c.materials[1].uid,asset=c.materials[1].roughAsset;c.removeMaterialTexture('roughAsset');c.syncMaterials();c.frameInstallMaterialState(c.appearanceLibrary());assert.equal(c.frameMaterialAssets.has(asset),false);assert.equal(c.frameTextureSources.has(asset),true);await c.frameUndoUI(true);const state=c.frameMaterialState();assert.equal(state.library.find(m=>m.uid===uid).roughAsset,asset);assert.equal(state.assets.find(a=>a.uid===asset).bytes,bytes);assert.equal(c.revoked.includes('blob:scalar'),false);
 });
 await test('Pending shelf import crosses New without registering a document resource or losing its card',async()=>{
  const c=fixture(html);let release;const task=c.frameImportTexture({name:'pending.png',arrayBuffer:()=>new Promise(r=>release=()=>r(new Uint8Array([1,9]).buffer))});c.clearHistory();c.frameInstallMaterialState(null);release();const url=await task;assert.equal(c.$('texGrid').children[0].dataset.texture,url);assert.equal(c.frameMaterialState().assets.length,0);assert.equal(c.frameTextureSources.size,1);assert.equal(c.revoked.length,0);
 });
 await test('Install releases cache resources without a shelf, incoming scene or retained history owner',async()=>{
  const c=fixture(html);c.frameMaterialAsset('blob:unused',new Uint8Array([1]));c.frameMaterialImage('blob:unused');c.frameInstallMaterialState(null);assert.deepEqual(c.revoked,['blob:unused']);assert.equal(c.frameMaterialAssets.size,0);assert.equal(c.frameTextureSources.size,0);assert.equal(c.frameAssetURLs.size,0);assert.equal(c.textureImages.size,0);
 });
 await test('Conflicting payload cannot overwrite a history-pinned UID; unpinned shelf keeps its separate resource',async()=>{
  const c=fixture(html),url=await c.frameImportTexture({name:'original.png',arrayBuffer:async()=>new Uint8Array([1]).buffer});await c.loadMaterialTexture(url,'map');c.commit(()=>{c.materials[1].rough=23;},false);const data=c.frameMaterialState(),asset=c.materials[1].colorAsset;data.assets=data.assets.map(a=>({...a,bytes:new Uint8Array([2])}));assert.throws(()=>c.frameInstallMaterialState(data),/conflicts with retained history/);assert.equal(c.frameTextureSources.get(asset).bytes[0],1);c.clearHistory();c.frameInstallMaterialState(data);const shelfId=c.frameAssetURLs.get(url);assert.notEqual(shelfId,asset);assert.equal(c.frameTextureSources.get(shelfId).bytes[0],1);assert.equal(c.frameMaterialAssets.get(asset).bytes[0],2);assert.equal(c.$('texGrid').children[0].dataset.texture,url);
 });
 await test('A completed 16 MiB identity-preserving image install fits its CPU budget without retaining a second payload',()=>{
  const c=fixture(html),bytes=new Uint8Array(16*1024*1024);bytes[bytes.length-1]=137;const id=c.frameMaterialAsset('blob:large',bytes),source=c.frameTextureSources.get(id),incoming={assets:[{uid:id,path:'',bytes:new Uint8Array(bytes)}],library:c.materials.map(({map,opacityMap,...m})=>m)},at=performance.now();c.frameInstallMaterialState(incoming);const ms=performance.now()-at;assert.equal(c.frameTextureSources.get(id),source);assert.equal(c.frameMaterialAssets.get(id).bytes,bytes);assert.equal(c.revoked.length,0);timings.push({name:'16 MiB byte-equivalent payload install; CPU metadata, image decoding inert',ms,budgetMs:1000});assert.ok(ms<1000);
 });
 await test('Restored render environment source reactivates after removal, install and native UI Undo',async()=>{
  const c=fixture(html),bytes=new Uint8Array([6,5,4]),asset=c.frameMaterialAsset('blob:environment',bytes),n=c.object(1,0,'render');n.params['environment image']=asset;c.commit(()=>delete n.params['environment image'],false);c.syncMaterials();c.frameInstallMaterialState(c.appearanceLibrary());await c.frameUndoUI(true);const state=c.frameMaterialState();assert.equal(state.assets.find(a=>a.uid===asset).bytes,bytes);c.syncMaterials();assert.ok(c.scene.records.get(c.FrameHash.K.assets).value.includes(asset));assert.equal(c.revoked.length,0);
 });
 await test('Native render history pins image resources until its action retires',()=>{
  {const c=fixture(html),bytes=new Uint8Array([4,4]),asset=c.frameMaterialAsset('blob:native-history',bytes);c.frameMaterialImage('blob:native-history');c.frameHostLeases.set(999,{id:999,kind:4,metadata:{before:{objects:[]},after:{objects:[{spline:{type:'render',params:{'environment image':asset}}}]}}});c.frameInstallMaterialState(null);assert.equal(c.frameMaterialAssets.size,0);assert.equal(c.frameTextureSources.has(asset),true);assert.equal(c.revoked.length,0);c.frameHostLeases.delete(999);c.frameInstallMaterialState(null);assert.equal(c.frameTextureSources.has(asset),false);assert.deepEqual(c.revoked,['blob:native-history']);}
 });
 await test('Actual main native copy Undo keeps the catalogue through intervening installer and Redo with original image bytes',async()=>{
  const c=fixture(html),bytes=new Uint8Array([8,5,2]);c.frameMaterialAsset('blob:copy',bytes);await c.loadMaterialTexture('blob:copy','map');const material=c.materials[1],asset=material.colorAsset,img=material.map,n=c.object(1,1),objects=[{hash:n.nativeHash,tags:[{uid:'copied-tag',kind:'material',materialUID:material.uid,params:{}}]}];c.poseObjects=()=>objects;c.FrameAuthorData.restoreObjects=x=>x;c.FrameAuthorData.restoreRoot=()=>{};c.restoreFrames=()=>{};c.disposeMesh=()=>{};c.undoBytes=0;c.undoReservedBytes=0;c.RAM_UNDO_LIMIT=1e8;c.morphStates=new Map();c.restoreStructure=async os=>{c.nodes=os.map((o,i)=>({id:'n'+i,nativeHash:o.hash,params:{},tags:o.tags.map(t=>({...t,material:c.materials.findIndex(m=>m.uid===t.materialUID)}))}));};
  c.run(range(html,'    let replayingHistoryGroup=', '    function syncHistoryBudget('));
  c.run(range(html,'    async function undoObjectCopy(','    let capturingRedo=false,appearanceRestorePin=null;'));const action={before:{objects:[],selection:[],frames:{}},after:{objects,selection:[],frames:{}},created:[]};c.syncMaterials();c.clearHistory();c.frameHostLeases.set(998,{id:998,kind:4,metadata:action});await c.undoObjectCopy(action);assert.equal(action.materialArchive,undefined);assert.ok(c.materials.some(m=>m.colorAsset===asset));c.frameInstallMaterialState(c.appearanceLibrary());assert.equal(c.frameTextureSources.has(asset),true);assert.equal(c.revoked.includes('blob:copy'),false);await c.redoObjectCopy(action);const state=c.frameMaterialState(),restored=state.library.find(m=>m.uid===material.uid);assert.equal(restored.colorAsset,asset);assert.equal(restored.map,img);assert.equal(state.assets.find(a=>a.uid===asset).bytes,bytes);
 });
 await test('Material clipboard preserves encoded shared images across New and reactivates them on Paste',async()=>{
  const c=fixture(html),bytes=new Uint8Array([2,5,8]);c.frameMaterialAsset('blob:clipboard',bytes);await c.loadMaterialTexture('blob:clipboard','map');const id=c.materials[1].colorAsset,img=c.materials[1].map;await c.instanceMaterialTexture(id,'roughAsset');c.selectedMaterials=new Set([1]);c.run(line(html,'function frameMaterialInLibrary(')+'\n'+extractFunction(html,'copySelectedMaterials'));c.copySelectedMaterials();c.$('texGrid').firstChild.remove();c.clearHistory();c.frameInstallMaterialState(null);assert.equal(c.frameMaterialAssets.size,0);assert.equal(c.revoked.length,0);assert.equal(c.frameMaterialState().assets.length,0);c.insertMaterialCopies(c.materialClipboard);const state=c.frameMaterialState(),m=state.library[1];assert.equal(m.colorAsset,id);assert.equal(m.roughAsset,id);assert.equal(m.map,img);assert.equal(state.assets.find(a=>a.uid===id).bytes,bytes);c.materialClipboard=[];c.clearHistory();c.frameInstallMaterialState(null);assert.equal(c.frameTextureSources.has(id),false);assert.deepEqual(c.revoked,['blob:clipboard']);
 });
 await test('Failed cached image is evicted so explicit retry fetches again; late failures cannot evict its replacement',async()=>{
  const c=fixture(html),card=c.frameAddTexture('textures/retry.png','Retry'),first=c.textureImages.get('textures/retry.png');first.complete=false;first.naturalWidth=0;first.decode=async()=>{throw Error('Transient image failure');};await assert.rejects(c.loadMaterialTexture('textures/retry.png','roughAsset'),/Transient/);assert.equal(c.textureImages.has('textures/retry.png'),false);await c.loadMaterialTexture('textures/retry.png','roughAsset');const replacement=c.textureImages.get('textures/retry.png');assert.notEqual(replacement,first);assert.equal(card.querySelector('img'),replacement);first.onerror();assert.equal(c.textureImages.get('textures/retry.png'),replacement);assert.ok(c.materials[1].roughAsset);assert.equal(c.imageCreates,2);replacement.onerror();assert.equal(c.textureImages.has('textures/retry.png'),false);
 });
 await test('New/Open changed payload with a copied material retains old clipboard image under a separate UID',async()=>{
  const c=fixture(html),bytes=new Uint8Array([1,2]);c.frameMaterialAsset('blob:copied-original',bytes);await c.loadMaterialTexture('blob:copied-original','map');const asset=c.materials[1].colorAsset,img=c.materials[1].map;c.materialClipboard=[{...c.materials[1]}];const data=c.frameMaterialState();data.assets=data.assets.map(a=>({...a,bytes:new Uint8Array([9,8])}));c.clearHistory();c.frameInstallMaterialState(data);assert.equal(c.frameMaterialAssets.get(asset).bytes[0],9);const retained=c.materialClipboard[0].colorAsset;assert.notEqual(retained,asset);assert.equal(c.materialClipboard[0].map,img);assert.equal(c.frameTextureSources.get(retained).bytes,bytes);c.insertMaterialCopies(c.materialClipboard);const state=c.frameMaterialState();assert.ok(state.assets.some(a=>a.uid===retained&&a.bytes===bytes));assert.ok(state.assets.some(a=>a.uid===asset&&a.bytes[0]===9));assert.equal(c.revoked.length,0);
 });
 await test('Object texture drops revalidate document and owner after delayed image decode and polygon capture',async()=>{
  for(const phase of ['decode','capture'])for(const change of ['new','delete','replace']){
   const c=fixture(html),owner=c.object(1,1);let release;if(phase==='decode'){const image=c.frameMaterialImage('blob:delayed-object');image.complete=false;image.naturalWidth=0;c.decodeWait=new Promise(resolve=>release=resolve);}else c.window.frameEngine.capturePolygonSelection=()=>new Promise(resolve=>release=()=>resolve(null));
   const task=c.assignTexture(owner.id,'blob:delayed-object');await Promise.resolve();assert.equal(typeof release,'function');
   if(change==='new'){c.nodes=[];c.clearHistory();c.frameInstallMaterialState(null);}else if(change==='delete')c.nodes.splice(c.nodes.indexOf(owner),1);else{c.nodes.splice(c.nodes.indexOf(owner),1);c.object(1,1);}
   const before=c.snapshot(),history=c.undoDepth(),tags=plain(owner.tags);release();await task;assert.deepEqual(c.snapshot(),before,phase+' '+change);assert.equal(c.undoDepth(),history);assert.deepEqual(plain(owner.tags),tags);assert.equal(c.materialGesture,null);assert.equal(c.$('dragInfo'),null);
  }
 });
 await test('Canceled object drags and stale viewport picks cannot mutate a replacement document or removed source',async()=>{
  for(const change of ['cancel','new','source']){const c=fixture(html);await c.loadMaterialTexture('blob:object-drag','roughAsset');const owner=c.object(1,1);let release,picks=0;c.frameViewportAt=()=>0;c.window.frameEngine.materialDropTarget=()=>{picks++;return new Promise(resolve=>release=()=>resolve(owner.nativeHash));};c.hit={closest:()=>null};c.press('roughAsset');await c.dispatch('pointermove',{pointerId:1,clientX:25,clientY:25});if(change==='cancel')await c.dispatch('keydown',{key:'Escape'});await c.dispatch('pointerup',{pointerId:1,clientX:25,clientY:25});if(change==='cancel')assert.equal(picks,0);else if(change==='new'){c.nodes=[];c.clearHistory();c.frameInstallMaterialState(null);c.object(1,0);}else delete c.materials[1].roughAsset;const before=c.snapshot(),history=c.undoDepth();if(release)release();for(let i=0;i<20;i++)await Promise.resolve();assert.deepEqual(c.snapshot(),before,change);assert.equal(c.undoDepth(),history);assert.equal(c.materialGesture,null);assert.equal(c.$('dragInfo'),null);}
 });
 await test('Historical missing slot handler is rejected by the gesture oracle',async()=>{
  const pointerStmt=extractStatement(html,'button.onpointerdown=e=>{if(!startsMaterialGesture(e))return;suppressMaterialClick=false;');
  const old=html.replace(pointerStmt,'');assert.notEqual(old,html);const c=fixture(old);await c.loadMaterialTexture('blob:one','roughAsset');assert.equal(c.buttons.get('roughAsset').onpointerdown,undefined);
 });
 return {pass:checks.every(x=>x.pass),checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false};
}
  return {textureSlotDragChecks};
})();
export {textureSlotDragChecks};

export async function materialLayoutChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 const readBoot=Function('crypto','globalThis',extractBetween(html,'// generated material bindings','const tabs = {tabPlugins:')+
  '\nreturn {materials,frameMaterialValues,frameMaterialKeys,frameMaterialDefaults,frameMapFields,frameTextureSlots};');
 const early=new Proxy({}, {get(){throw Error('Material boot cannot depend on WASM startup');}});
 const boot=readBoot(webcrypto,early),initial=boot.materials[0],other=readBoot(webcrypto,early).materials[0];
 assert.notEqual(initial.uid,other.uid);assert.match(initial.uid,/^[a-f0-9]{32}$/);
 assert.equal(initial.name,'Default');assert.equal(initial.map,null);
 assert.deepEqual(Object.keys(initial),['uid','name','h','s','l','emm','rough','metal','opac','bump','heightBump','ior','sss','sssRadius','map']);
 assert.deepEqual(Object.keys(boot.frameMaterialDefaults),boot.frameMaterialKeys.slice(8));
 checks.push({name:'Material identity, presence and order exist synchronously before the core starts',pass:true});
 const core=await loadActualBrowserFrameWasmCore();
 const {FrameValue}=await import('./hash-codec-fixture.mjs');
 const h=core.editorSession();
 const planCreate=(name,params)=>{
  const step=core.editorSessionExec(h,0,{name:'material.create',args:{name,...params?{params}:{}}},FrameValue);
  assert.equal(step.status,1,step.message);
  try{return step.requests[0].params;}
  finally{core.editorSessionExec(h,2,{execId:step.execId},FrameValue);}
 };
 const values=planCreate('Default',null).values;
 assert.deepEqual([...boot.frameMaterialValues(initial)],values);
 const params={h:15.125,s:16,l:17,emm:18,rough:19,metal:20,opac:21,bump:22,
  opacityChannel:4,roughChannel:1,metalChannel:2,aoChannel:3,alphaMode:2,alphaCutoff:24,
  aoStrength:25,heightBump:-26,normalY:-1,ior:1.75,sss:27,sssRadius:28.125};
 assert.deepEqual(boot.frameMaterialKeys,Object.keys(params));
 assert.deepEqual([...boot.frameMaterialValues(params)],planCreate('Ordered',params).values);
 const matUid='a'.repeat(32);
 const planTextureSlot=name=>{
  const q=core.editorSessionExec(h,0,{name:'material.texture',args:{material:matUid,slot:name,remove:true}},FrameValue);
  if(q.status===0)return {ok:false,code:q.code,message:q.message};
  const [{slot,kind}]=q.requests;
  const a=core.editorSessionExec(h,1,{execId:q.execId,replies:[{slot,kind,ok:true,data:{materials:[{uid:matUid,name:'Default',isDefault:true,hasUv:true}]}}]},FrameValue);
  assert.equal(a.status,1,a.message);
  try{return {ok:true,slot:a.requests[0].params.slotIndex};}
  finally{core.editorSessionExec(h,2,{execId:a.execId},FrameValue);}
 };
 for(const [name,[field,channel]] of Object.entries(boot.frameTextureSlots)){
  const slot=planTextureSlot(name);
  assert.equal(slot.ok,true);assert.equal(boot.frameMapFields[slot.slot],field);
  if(channel)assert.equal(channel,field.replace(/Asset$/,'Channel'));
 }
 assert.equal(Object.keys(boot.frameTextureSlots).length,7);
 assert.equal(planTextureSlot('mr').ok,false);
 const packed={};core.materialTexture(packed,'metalRoughAsset','asset0',null,0);
 assert.equal(boot.frameMapFields[3],'metalRoughAsset');assert.equal(packed.metalRoughAsset,'asset0');
 checks.push({name:'Material order, defaults, editable maps and packed map agree with the shared operations',pass:true});
 return {pass:true,checks,browserVerified:false,gpuVerified:false};
}

export async function pathEmitterChecks(){
 globalThis.frameWasm??=await loadActualBrowserFrameWasmCore();
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 const check=(name,value)=>{assert.ok(value,name);checks.push({name,pass:true});};
 const pack=Function(extractFunction(html,'pathFaceMaterials')+';return pathFaceMaterials')();
 const code=extractBetween(html,'rebuildEmissiveTris(validOccs, matArray) {','syncFloatingOrigin(camPosWorld) {');
 const limits={maxBufferSize:1<<20,maxStorageBufferBindingSize:1<<20};
 const pt=Function('device','return {'+code+'}')({limits});
 const count=16387,wideId=65536,ids=new Uint32Array(count).fill(1),table={};
 const blas={triCount:count,triGeom:new Float32Array(count*12),triShading:new Uint32Array(count*4)};
 for(let f=0;f<count;f++){blas.triShading[f*4+3]=f;blas.triGeom[f*12+4]=blas.triGeom[f*12+9]=1;}
 const data=new Float32Array((wideId+1)*32);
 const world=[1,0,0,0,0,1,0,0,0,0,1,0],occ={world,mesh:{materialTable:table},hasEmissive:true,grouped:true,blas,triOffset:128};
 pt.instanceMeta=[{slot:3}];pt.faceMatEntries=new Map();
 for(const id of [65535,wideId]){
   data.fill(1,32,36);data.fill(1,id*32,id*32+4);data[id*32+3]=2;
   ids[count-1]=id;
   const entry=pack('mask',ids);
   check('Face storage for material '+id,entry.wide===(id===wideId)&&entry.words.length===(entry.wide?count:Math.ceil(count/2)));
   pt.faceMatEntries.set(table,entry);pt.rebuildEmissiveTris([occ],{data});
   const a=pt.emissiveTris,words=new Uint32Array(a.buffer);
   check('Every emitting face contributes to the CDF for material '+id,pt.emissiveCount===count&&a.byteLength===16*count&&
     words.at(-4)===3&&words.at(-3)===count-1+128&&a.at(-2)===2*a[2]&&a.at(-1)===1);
 }
 limits.maxStorageBufferBindingSize=128;
 assert.throws(()=>pt.rebuildEmissiveTris([occ],{data}),/GPU buffer/);
 pt.rebuildEmissiveTris([],{data});
 check('Empty PT scene drops the previous emitter table',!pt.emissiveCount&&!pt.totalEmissivePower&&!pt.emissiveTris);
 return {pass:true,checks,browserVerified:false,gpuVerified:false};
}

export async function atlasPlannerChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 const check=(name,value)=>{assert.ok(value,name);checks.push({name,pass:true});};
 const {plan,code,tier,layer}=Function(extractBetween(html,'function atlasMipCount(w,h)','function atlasClampSize(w,h,maxDim)')+
   ';return {plan:materialAtlasPlan,code:atlasCode,tier:atlasTier,layer:atlasLayer};')();
 const pack=(dims,max,ids=[])=>plan(dims.map((_,uid)=>({uid})),dims,new Set(ids),max);
 const filled=pack(Array(6).fill([64,64]),2,[1]),slots=new Set([0,...filled.entryTiers.map((t,i)=>t*2+filled.entrySlots[i])]);
 const normal=filled.normalSlots.get(1);
 check('Four arrays share free layers without overwriting the white slot',filled.tierCounts.every(n=>n===2)&&slots.size===7&&!slots.has(normal.tier*2+normal.layer));
 assert.throws(()=>pack(Array(7).fill([64,64]),2,[1]),/Too many material texture layers/);
 const wide=pack(Array(4096).fill([1,1]),4097),extended=code(wide.entryTiers[4095],wide.entrySlots[4095]);
 check('Layer 4096 keeps both array and layer identifiers',tier(extended)===0&&layer(extended)===4096&&extended!==0);
 const mixed=pack([[8192,16],[16,8192]],8,[0,1]);
 check('Orthogonal rectangles retain full-size normals in smaller arrays',mixed.bytes<4*1024*1024&&mixed.entryTiers[0]!==mixed.entryTiers[1]&&[...mixed.normalSlots.values()].every(n=>!n.mip));
 const square=pack([[8192,8192]],8,[0]);
 check('A large square keeps its original normal scratch peak',square.normalSlots.get(0).mip===1&&square.tierW[2]===4096);
 return {pass:true,checks,browserVerified:false,gpuVerified:false};
}

export const materialsUvCpuStages = [
  {id: "materialLayoutCPU", run: materialLayoutChecks},
  {id: "atlasPlannerCPU", run: atlasPlannerChecks},
  {id: "pathEmitterCPU", run: pathEmitterChecks},
  {id: "textureDndSourceContract", run: textureDndSourceContractChecks},
  {id: "textureSlotDragCPU", run: textureSlotDragChecks},
];

export const materialsUvCpuChecks = (options = {}) => runCPUSuite("materials-uv-cpu", materialsUvCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("materials-uv-cpu", materialsUvCpuStages, {cli: true, reportFile: "materials-uv-cpu.json"}));
}
