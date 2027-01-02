import {isMainModule, runCPUSuite, createCapturedConsole, finalizeCapturedScript, testDprs} from "./test-policy.mjs";
import {atomicDisplayBoundsChecks, atomicMaterialReadinessChecks} from "../plugins/atomic/tests/display-bounds.mjs";
import assert from "node:assert/strict";
import {readFile, writeFile, mkdir} from "node:fs/promises";
import vm, {runInNewContext} from "node:vm";
import {extractCommandCatalog, extractStatement, extractValue, hasCode, replaceCode, extractBetween, extractFunction, findCode} from "./source-extract.mjs";
import {keySource, codecSource, FrameValue} from "./hash-codec-fixture.mjs";
import {authorRuntime, createSessionFields, html, fragment} from "./scene-data-runtime.mjs";
import {createHash, webcrypto} from "node:crypto";

// Plugin navigation
export async function pluginNavigationChecks(){
 const source=await readFile(new URL('../index.html',import.meta.url),'utf8'),line=extractStatement(source,'function dispatch(method,...args)'),checks=[];
 assert.ok(line,'Native plugin dispatcher exists');
 const dispatch=hooks=>vm.runInNewContext(line+';dispatch',{hooks:()=>hooks});
 const test=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 await test('Navigation without providers returns no hit',async()=>assert.equal(await dispatch([])('navigation',1,2),null));
 await test('An asynchronous miss cannot intercept a later navigation provider',async()=>{const calls=[],hit={depth:4};const run=dispatch([{navigation:async(x,y)=>{calls.push([x,y]);return null;}},{navigation:async(x,y)=>{calls.push([x,y]);return hit;}}]);assert.equal(await run('navigation',17,23),hit);assert.deepEqual(calls,[[17,23],[17,23]]);});
 await test('All synchronous and asynchronous navigation hits compete by depth',async()=>{const near={depth:2},far={depth:9};assert.equal(await dispatch([{navigation:()=>far},{navigation:async()=>near},{navigation:async()=>({depth:5})}])('navigation'),near);});
 await test('Invalid navigation depths cannot win',async()=>{const hit={depth:3},invalid=[undefined,null,{depth:NaN},{depth:Infinity},{depth:0},{depth:-1},{depth:'1'}];assert.equal(await dispatch([...invalid.map(value=>({navigation:async()=>value})),{navigation:()=>hit}])('navigation'),hit);});
 await test('Equal-depth navigation keeps provider order',async()=>{const first={depth:2},second={depth:2};assert.equal(await dispatch([{navigation:async()=>first},{navigation:async()=>second}])('navigation'),first);});
 await test('Other plugin hooks retain their first handled result',()=>{const run=dispatch([{pick:()=>false},{pick:()=>42},{pick:()=>{throw Error('Unexpected extra handler');}}]);assert.equal(run('pick'),42);});
 await test('Navigation provider errors remain observable',async()=>{await assert.rejects(dispatch([{navigation:async()=>{throw Error('Navigation failed');}}])('navigation'),/Navigation failed/);});
 return {pass:true,checks,timings:[]};
}

export async function pluginPanelChecks(source=html){
 const checks=[],check=(name,condition)=>{assert.ok(condition,name);checks.push({name,pass:true});};
 const names=['pluginHelperDescriptor','pluginViewportDescriptor','pluginHelperVertices','syncPluginActionButton','show'];
 const buttons=[],rows=Array.from({length:73},(_,i)=>({id:'item'+i,name:'Item '+i,icon:'icon'+i}));
 const setup=names.map(name=>extractFunction(source,name)).join('\n');
 const api=vm.runInNewContext('let panelPending;'+setup+';({'+names.join(',')+'})',{
  Float32Array,iconCatalogue:async()=>rows,pluginButtons:new Map(),errors:new Map(),icons:{},readPluginIcon:async()=>'<svg/>',
  document:{createElement:()=>({dataset:{},append(){}})},Image:class{},$:()=>({append:b=>buttons.push(b)})
 });
 await api.show();await api.show();
 check('The entire declared icon catalogue appears once, in order',buttons.length===rows.length&&buttons.every((b,i)=>b.dataset.plugin===rows[i].id));
 const progress={hasAttribute:()=>true},button={previousElementSibling:progress,classList:{toggle(){}},setAttribute(){}};
 for(const value of ['Detailed plugin status '.repeat(5),0]){
  api.syncPluginActionButton(button,{progress:value});
  check('Plugin action text preserves '+String(value).length+' characters',progress.textContent===String(value));
 }
 const bounds={min:[0,0,0],max:[1,1,1]},lines=new Float32Array(6*10001);
 lines[lines.length-1]=0.75;
 const viewport=api.pluginViewportDescriptor({lines,bounds,color:[1,1,1,1],selectedColor:[0,0,0,1],settings(){},shader:'',
  helpers:{part:{lines,bounds,axisLines:[0,1,10000]}}},[{type:'part'}]);
 const mesh=api.pluginHelperVertices(viewport);
 check('Helper batches keep every segment, vertex offset and axis beyond 10000',
  mesh.stride===4&&mesh.values.length===40004*4&&mesh.offsets.get(viewport.helpers.part)===20002&&mesh.values.at(-2)===0.75&&mesh.values.at(-1)===3);
 assert.throws(()=>api.pluginHelperDescriptor({bounds,lines:lines.subarray(1)}),/Invalid plugin helper/);
 assert.throws(()=>api.pluginHelperDescriptor({bounds,lines,axisLines:[0,1,10001]}),/axis lines/);
 lines[lines.length-1]=NaN;
 assert.throws(()=>api.pluginHelperDescriptor({bounds,lines}),/Invalid plugin helper/);
 check('Partial segments, out-of-range axis indices and nonfinite endpoints stay invalid',true);
 return {pass:true,checks};
}

// Plugin overlay refresh
const {pluginOverlayRefreshChecks, pluginOverlayRefreshNegatives} = (() => {
  const sourceLine=(source,prefix)=>extractStatement(source,prefix);
function requestAttributesSource(source){return extractValue(source,'requestAttributes:');}
function harness(source,atomic){
 const draw=sourceLine(source,'function drawOverlays('),overlay=sourceLine(atomic,'function overlay()'),cancel=sourceLine(atomic,'function cancelPlacement()'),request=requestAttributesSource(source);
 return vm.runInNewContext(`(()=>{
  ${keySource}
  const metrics={nodeScans:0,rowReads:0,otherOverlays:0,rebuilds:0,attributes:0,draws:0},panels=new Map();
  const createElement=()=>({dataset:{},children:[],attributes:{},style:{setProperty(){}},classList:{toggle(){}},ownerDocument:{defaultView:{innerWidth:1000}},setAttribute(k,v){this.attributes[k]=v;},getAttribute(k){return this.attributes[k];},replaceChildren(){metrics.rebuilds++;this.children=[];},append(el){this.children.push(el);},remove(){panels.delete(this.id);}});
  const node={nativeHash:'atomic-owner',type:'atomic'},D={current:node,nodes:[node]},elements=new Map([[6,{z:6,sym:'C'}]]);
  let addMode={hash:node.nativeHash,species:6},elementsVisible=true,overlayOwner=node.nativeHash;
  const ancestor=()=>node,find=h=>h===node.nativeHash?node:null,eligible=()=>true,rgb=()=> '#fff',elementColor=()=>[1,1,1];
  ${overlay}
  const entry={manifest:{id:'atomic'},editor:{overlay}},other={manifest:{id:'other'},editor:{overlay(){metrics.otherOverlays++;return null;}}},entries=new Map([['atomic',entry],['other',other]]);
  const nodes=new Proxy([node],{get(target,key,receiver){if(key===Symbol.iterator)metrics.nodeScans++;return Reflect.get(target,key,receiver);}});
  const frameBrowserWindow={mounted:new Map([[0,{ink:''}]]),rows:[{get n(){metrics.rowReads++;return node;}}]};
  const owner=()=>entry,dispatch=()=>null,objectColor=()=>'',document={createElement},$=id=>panels.get(id),framePlaceOverlay=panel=>panels.set(panel.id,panel),fileOperationError=e=>{throw e;};
  const window={frameEngine:{pluginView:()=>({instance:0,rect:{left:0,top:0,width:800,height:600}})}};
  const refreshAttributes=()=>metrics.attributes++;
  ${draw}
  const context={requestAttributes:${request},requestDraw(){metrics.draws++;}};
  ${cancel}
  return {metrics,draw:()=>drawOverlays(),refresh:()=>context.requestAttributes(),cancel:cancelPlacement,activate(){addMode={hash:node.nativeHash,species:6};},hide(){elementsVisible=false;},withoutOverlay(){entry.editor={};},state:()=>({placing:!!addMode,aria:panels.get('frame-plugin-overlay-atomic')?.children.find(b=>b.dataset.pluginElement==='C')?.getAttribute('aria-pressed')}),reset(){for(const k of Object.keys(metrics))metrics[k]=0;}};
 })()`);
}
function pluginOverlayRefreshChecks(source,atomic){
 const checks=[],check=(name,pass)=>{assert.ok(pass,name);checks.push({name:'Plugin overlay refresh: '+name,pass:true});};
 const h=harness(source,atomic);h.draw();check('Full draw visits mounted rows and overlay descriptors without scanning the scene',h.metrics.nodeScans===0&&h.metrics.rowReads===1&&h.metrics.otherOverlays===1&&h.state().aria==='true');
 h.reset();h.cancel();check('Working Atomic cancellation immediately clears native pressed state',!h.state().placing&&h.state().aria==='false');
 check('Attribute refresh updates only its owner overlay without scanning scene rows',h.metrics.nodeScans===0&&h.metrics.rowReads===0&&h.metrics.otherOverlays===0&&h.metrics.rebuilds===1&&h.metrics.attributes===1&&h.metrics.draws===1);
 h.reset();h.refresh();check('An unchanged owner descriptor retains the existing DOM stamp cache',h.metrics.rebuilds===0&&h.metrics.nodeScans===0&&h.metrics.rowReads===0&&h.metrics.otherOverlays===0&&h.state().aria==='false');
 h.activate();h.refresh();check('Reactivation publishes pressed state through the same owner refresh',h.state().aria==='true');
 h.hide();h.refresh();check('An absent owner descriptor removes its previous overlay',h.state().aria===undefined);
 h.reset();h.withoutOverlay();h.refresh();check('Plugins without overlay hooks keep attribute refresh without overlay work',h.metrics.attributes===1&&h.metrics.nodeScans===0&&h.metrics.rowReads===0&&h.metrics.otherOverlays===0&&h.metrics.rebuilds===0);
 check('High-frequency plugin requestDraw remains unchanged',hasCode(source,'requestDraw:()=>window.frameEngine?.draw(true)'));
 return checks;
}
function pluginOverlayRefreshNegatives(source,atomic){
 const current=requestAttributesSource(source),old='()=>refreshAttributes(entry)';assert.notEqual(current,old);
 const replaced=replaceCode(source,'requestAttributes:'+current,'requestAttributes:'+old);
 const stale=harness(replaced,atomic);stale.draw();stale.reset();stale.cancel();assert.equal(stale.state().placing,false);assert.equal(stale.state().aria,'true');
 assert.throws(()=>pluginOverlayRefreshChecks(replaced,atomic),/Working Atomic cancellation/);
 const mutations=[
  ['Owner refresh cannot scan the scene Browser',s=>replaceCode(s,'if(!only&&frameBrowserWindow)','if(frameBrowserWindow)')],
  ['Owner refresh cannot visit unrelated overlays',s=>replaceCode(s,'for(const entry of only?[only]:entries.values())','for(const entry of entries.values())')],
  ['The unchanged-descriptor DOM stamp cache must remain active',s=>replaceCode(s,'if(panel?.dataset.stamp===stamp)continue;','')]
 ];
 for(const [name,mutate]of mutations){const changed=mutate(source);assert.notEqual(changed,source,name);assert.throws(()=>pluginOverlayRefreshChecks(changed,atomic),undefined,name);}
 return ['Old requestAttributes leaves stale aria despite working cancellation',...mutations.map(([name])=>name)];
}
  return {pluginOverlayRefreshChecks, pluginOverlayRefreshNegatives};
})();
export {pluginOverlayRefreshChecks, pluginOverlayRefreshNegatives};

// Plugin references
  // Execute the shipped helpers, whole native copy function, and HASH spec path.
// Scene bookkeeping is stubbed; no browser/GPU qualification is implied.
export async function pluginReferenceChecks(){
 let FramePlugins;const {FrameAuthorData,FrameParameters}=authorRuntime({FramePlugins:{owner:n=>FramePlugins?.owner(n)}});const runtimeFunction=(...args)=>new Function('FrameAuthorData','FrameParameters',...args).bind(null,FrameAuthorData,FrameParameters);
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];
 const between=(start,end)=>extractBetween(html,start,end),line=start=>extractStatement(html,start);
 const check=(name,test)=>{test();checks.push(name);},hash=c=>c.repeat(32),A=hash('a'),B=hash('b'),C=hash('c'),E=hash('e'),R=hash('f');
 try{
 const declaration={type:'reference_fixture',fields:{Owner:'',External:'',Note:'',Path:'',Choice:[A,'other'],Number:1},textFields:['Note','Path'],parameterResets:{Owner:{Number:0}}};
 const entry={manifest:{id:A,objects:[declaration,{type:A,fields:{Owner:''}}]}},types=new Map([[declaration.type,entry],[A,entry]]);
 const helpers=[line('  function owner(n)'),line('  function referenceField('),line('  function remapAuthoring('),line('  function parameterPatch(')].join('\n');
 FramePlugins=runtimeFunction('types',helpers+';return {owner,referenceField,remapAuthoring,parameterPatch};')(types);
 check('Only declared strings excluding textFields are references',()=>{assert.equal(FramePlugins.referenceField(declaration.type,'Owner'),true);for(const key of ['Note','Path','Choice','Number','missing'])assert.equal(FramePlugins.referenceField(declaration.type,key),false);assert.equal(FramePlugins.referenceField('unknown','Owner'),false);});
 const metadata={version:1,plugin:{id:A,type:declaration.type,params:{Owner:A,External:E,Note:A,Path:'pose:'+A+':x',Choice:A,Number:1}},tags:[],animation:[]},mapping=new Map([[A,B],[C,R]]),input=structuredClone(metadata);
 const remapped=FramePlugins.remapAuthoring(input,mapping);
 check('Declared plugin reference remaps with no literal or external changes',()=>{assert.equal(remapped.plugin.params.Owner,B);for(const key of ['External','Note','Path','Choice','Number'])assert.deepEqual(remapped.plugin.params[key],input.plugin.params[key]);assert.equal(remapped.plugin.id,A);});
 check('Authoring remap preserves originals and independent copied parameters',()=>{remapped.plugin.params.Note='changed';assert.deepEqual(input,metadata);assert.notEqual(remapped.plugin,input.plugin);assert.notEqual(remapped.plugin.params,input.plugin.params);});
 check('Plugin type equal to a copied hash remains unchanged',()=>assert.equal(FramePlugins.remapAuthoring({...metadata,plugin:{id:A,type:A,params:{Owner:A}}},mapping).plugin.type,A));
 check('Null and non-plugin authoring preserve their shapes',()=>{assert.equal(FramePlugins.remapAuthoring(null,mapping),null);assert.deepEqual(FramePlugins.remapAuthoring({version:1,tags:[]},mapping),{version:1,tags:[]});});
 const owner={id:'n1',nativeHash:A,type:'group',parent:null,params:{}},other={id:'n2',nativeHash:B,type:'group',parent:null,params:{}},ref={id:'n3',nativeHash:C,type:declaration.type,parent:null,params:{...metadata.plugin.params,Number:7}},wrong={id:'n4',nativeHash:E,type:'mesh',parent:null,params:{}},nodes=[owner,other,ref,wrong];
 const node=id=>nodes.find(n=>n.id===id);
 const {objectReference,frameLookupNode}=runtimeFunction('nodes',between('function createFrameNodeLookup(','let frameLoadNodeIndex=null;')+line('function objectReference(')+';return {objectReference,frameLookupNode};')(nodes);
 const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
 const frameWasm=await loadActualBrowserFrameWasmCore();
 const frameTargetValid=runtimeFunction('objectReference','nodes','node','globalThis',
   line('function frameTargetRows(')+'\n'+line('function frameConstraintHierarchyValid(')+'\n'+line('function frameTargetValid(')+';return frameTargetValid;')(objectReference,nodes,node,{frameWasm});
 let validates=0,history=[],errors=[];
 entry.editor={parameters(n,changes){validates++;for(const key of ['Owner','External'])if(Object.hasOwn(changes,key)&&changes[key]&&!nodes.some(q=>q.nativeHash===changes[key]&&q.type==='group'))throw Error('Expected canonical group reference');return {...changes};}};
 const definitions=Object.fromEntries(['instance','cloner','target'].map(type=>[type,[type,'icon',{object:''}]]));
 const FrameSpline=runtimeFunction('nodes','frameLookupNode','objectReference','globalThis',
   line('  function dependencyValid(')+';return {dependencyValid};')(nodes,frameLookupNode,objectReference,{frameWasm});
 const setReference=runtimeFunction('node','FramePlugins','definitions','window','frameTargetValid','FrameSpline','commit','fileOperationError',
   line('function frameSetObjectReference(')+';return frameSetObjectReference;')(
     node,FramePlugins,definitions,{},frameTargetValid,FrameSpline,fn=>{history.push(structuredClone(nodes));fn();},e=>errors.push(e.message));
 const field={dataset:{owner:ref.id,field:'Owner'}};
 check('Native reference drop validates the canonical hash before committing',()=>{assert.equal(setReference(field,other.id),true);assert.equal(ref.params.Owner,B);assert.equal(ref.params.Number,0);assert.equal(validates,1);assert.equal(history.length,1);assert.equal(history[0][2].params.Owner,A);});
 check('Wrong-type drop reports normal UI error without mutation or history',()=>{const before=structuredClone(nodes),count=history.length;assert.doesNotThrow(()=>assert.equal(setReference(field,wrong.id),false));assert.deepEqual(nodes,before);assert.equal(history.length,count);assert.equal(errors.at(-1),'Expected canonical group reference');});
 check('Missing/self references reject before mutation',()=>{for(const id of ['gone',ref.id]){const before=structuredClone(nodes);assert.equal(setReference(field,id),false);assert.deepEqual(nodes,before);}});
 check('Text and enum fields cannot be used as object references',()=>{for(const key of ['Note','Choice']){const before=structuredClone(nodes);assert.equal(setReference({dataset:{owner:ref.id,field:key}},owner.id),false);assert.deepEqual(nodes,before);}});
 check('Keyboard clear uses the same parameter validator and native transaction',()=>{const before=validates;assert.equal(setReference(field),true);assert.equal(ref.params.Owner,'');assert.equal(validates,before+1);assert.equal(history.at(-1)[2].params.Owner,B);});
 entry.editor.parameters=()=>{throw Error('Clear forbidden');};
 check('Invalid clear cannot mutate or create Undo state',()=>{const before=structuredClone(nodes),count=history.length;assert.equal(setReference(field),false);assert.deepEqual(nodes,before);assert.equal(history.length,count);});
 entry.editor=null;
 owner.name=B;
 check('Native hash takes precedence over an earlier matching object name',()=>assert.equal(objectReference(B),other));
 owner.name=other.id;check('Session UI ID keeps precedence over a matching object name',()=>assert.equal(objectReference(other.id),other));
 owner.name='Legacy named reference';check('Named references retain their fallback',()=>assert.equal(objectReference(owner.name),owner));
 check('Missing references still resolve to null',()=>assert.equal(objectReference('missing reference'),null));owner.name=B;
 const collisionTarget={id:'collision-target',nativeHash:hash('5'),type:'target',parent:other.id,params:{object:''}};nodes.push(collisionTarget);const collisionField={dataset:{owner:collisionTarget.id,field:'object'}};
 check('Hash/name collision cannot hide a real Target hierarchy cycle',()=>{const count=history.length;assert.equal(setReference(collisionField,other.id),false);assert.equal(collisionTarget.params.object,'');assert.equal(history.length,count);});
 collisionTarget.parent=null;owner.type='target';
 check('A Target named like a real group hash cannot falsely reject a valid link',()=>{assert.equal(setReference(collisionField,other.id),true);assert.equal(collisionTarget.params.object,B);});collisionTarget.params.object='';owner.type='group';
 const shape=runtimeFunction('supported','special','objectReference',line('  function shape(n)')+';return shape;')(new Set(),new Set(['instance','cloner','target']),objectReference);
 check('Actual native shape serialization preserves the intended hash under a name collision',()=>{for(const type of ['instance','cloner','target'])assert.equal(shape({type,params:{object:B}}).params.object,B);});delete owner.name;
 owner.name='';other.name='Drop object';
 check('Empty and placeholder references never resolve through object names',()=>{assert.equal(objectReference(''),null);assert.equal(objectReference('Drop object'),null);assert.equal(objectReference(owner.nativeHash),owner);assert.equal(objectReference(other.id),other);});
 for(const type of ['instance','cloner','target']){
  const cleared={id:'sentinel-'+type,nativeHash:hash(type==='instance'?'6':type==='cloner'?'7':'8'),type,parent:null,params:{object:B}};nodes.push(cleared);
  check(type+' native clear stays empty through actual shape serialization with named shadows',()=>{assert.equal(setReference({dataset:{owner:cleared.id,field:'object'}}),true);assert.equal(cleared.params.object,'');assert.equal(shape(cleared).params.object,'');});
 }
 check('Cloner default placeholder stays unbound through actual shape serialization',()=>assert.equal(shape({type:'cloner',params:{object:'Drop object'}}).params.object,'Drop object'));delete owner.name;delete other.name;
 for(const type of ['instance','cloner','target']){
  const n={id:'builtin-'+type,nativeHash:hash(type==='instance'?'1':type==='cloner'?'2':'3'),type,parent:null,params:{object:''}};nodes.push(n);const f={dataset:{owner:n.id,field:'object'}};
  check(type+' drop stores a canonical native reference',()=>{assert.equal(setReference(f,owner.id),true);assert.equal(n.params.object,A);});
  check(type+' clear is a valid native edit',()=>{assert.equal(setReference(f),true);assert.equal(n.params.object,'');});
  if(type==='instance'){
   other.parent=n.id;
   check('Instance descendant source is rejected before mutation',()=>{
    const depth=history.length;
    assert.equal(setReference(f,other.id),false);
    assert.match(errors.at(-1),/dependency cycle/);
    assert.equal(n.params.object,'');
    assert.equal(history.length,depth);
   });
   other.parent=null;
  }
  if(type==='target'){n.parent=owner.id;check('Target cycle is rejected using the native constraint validator',()=>assert.equal(setReference(f,owner.id),false));n.parent=null;const target={id:'target-other',nativeHash:hash('4'),type:'target',parent:null,params:{object:''}};nodes.push(target);check('Target-to-Target is rejected',()=>assert.equal(setReference(f,target.id),false));}
 }
 ref.tags=[];setReference(field,owner.id);
 const frameAuthoring=runtimeFunction('frameCurves','FrameMorph','FramePlugins','framePolygonCreaseType','frameCreaseAngleKey','framePolygonCreaseAngle','frameDefaultCreaseAngle',line('function frameAuthoring(')+';return frameAuthoring;')({}, {sceneChannels:()=>new Map(),serializedTags:(_n,t)=>t}, FramePlugins, ()=>false, 'crease angle', ()=>44, 44),savedAuthoring=frameAuthoring(ref);
 check('Actual authoring serializer persists the dropped native hash',()=>assert.equal(savedAuthoring.plugin.params.Owner,A));
 const restoreAuthoring=runtimeFunction('FramePlugins','definitions','tagDefinitions','globalThis',
   line('const defaults = (type,stored=false)')+'\n'+line('function frameRestoreAuthoring(')+';return frameRestoreAuthoring;')(
     FramePlugins,{[declaration.type]:['Fixture','icon',declaration.fields]},{},{frameWasm});
 const restored={tags:[]};restoreAuthoring(restored,savedAuthoring);
 check('Actual authoring restore preserves native references and literal controls',()=>assert.deepEqual(restored.params,ref.params));
 check('Pointer drop routes the first dragged owner to the reference field without moving rows',()=>{
  const calls=[],link={dataset:{field:'Owner'}},idle=()=>{};
  const document={},owner={id:A};
  const env={document,node:id=>id===A?owner:null,
   treeGesture:{kind:'node',pointerId:12,moved:true,id:A,owner,ids:[A,B],drop:null},
   FrameViewWindows:{onDocument:(event,release)=>{
     assert.equal(event,'pointerup');
     release({currentTarget:document,pointerId:12,button:0,ctrlKey:true});
   }},
   cancelTreeGesture:()=>assert.fail('Valid pointer release cancelled'),
   updateTreeDrop:g=>{g.drop={link};},
   $:()=>({style:{}}),endTreeCursor:idle,hideTreeDrop:idle,finishTreeMarquee:idle,
   moveRows:()=>assert.fail('A reference drop must not reorder the Browser'),
   frameSetObjectReference:(...args)=>calls.push(args)};
  new Function(...Object.keys(env),line("FrameViewWindows.onDocument('pointerup',e=>{const g=treeGesture;"))(...Object.values(env));
  assert.deepEqual(calls,[[link,A]]);
 });
 check('Delete/Backspace uses the same reference setter',()=>{
  const render=extractFunction(html,'renderAttributes');
  assert.ok(hasCode(render,"for(const field of all('.cloner-object-drop',content))")&&hasCode(render,'frameSetObjectReference(field);'));
 });
 const recordValues={[R]:{type:4,value:[B,E]},[hash('0')]:{type:7,value:A}},objects=[
  {hash:A,type:0,name:'Parent A',parent:null,tags:[],authoring:{version:1,tags:[],animation:[]}},
  {hash:B,type:0,name:'Owner B',parent:null,tags:[],authoring:{version:1,plugin:{id:A,type:A,params:{Owner:A}},tags:[],animation:[]}},
  {hash:C,type:0,name:'Reference C',parent:A,tags:[],authoring:{...structuredClone(metadata),plugin:{...metadata.plugin,params:{...metadata.plugin.params,Owner:B}},recordValues,instanceCloud:[{source:B},{source:E}]},spline:{type:'instance',params:{object:B}}}
 ];
 const original=structuredClone(objects),scene={meshes:[]},renderer={};let counter=0;
 const FrameHash={newId:()=>String(++counter).padStart(32,'0'),K:{materials:'materials',assets:'assets'},T:{},address:(h,f)=>h+':'+f};
 Object.assign(FramePlugins,{flush:async()=>{},dispatch:async()=>null});
 const copySource=between('    function planRowCopy(','    let nativeClipboard=null'),mergeSource=between('const {K,T}=FrameHash,get=(h,f)=>plan.records','          for(let i=0;i<plan.objects.length;i++)');
 const createCopy=runtimeFunction('FramePlugins','scene','renderer','poseObjects','selectedRoots','FrameWasmCore','FrameHash','snapshotFrames','copyAppearanceTags','objectSelection','restoreStructure','selectionFrame','const cameraConfig=()=>null;let frameBatchDepth=0;'+copySource+';return duplicateGizmoObjects;');
 const duplicate=createCopy(FramePlugins,scene,renderer,()=>objects,()=>[A,B],frameWasm,FrameHash,()=>({}),t=>structuredClone(t),[],async()=>{},()=>({}));
 const verify=(specs,label)=>{const copiedA=specs.find(n=>n.name==='Parent A'),copiedB=specs.find(n=>n.name==='Owner B'),copiedC=specs.find(n=>n.name==='Reference C');check(label+': explicit owner (not parent) remaps',()=>{assert.equal(copiedC.parent,copiedA.hash);assert.equal(copiedC.authoring.plugin.params.Owner,copiedB.hash);assert.notEqual(copiedC.authoring.plugin.params.Owner,copiedA.hash);assert.equal(copiedB.authoring.plugin.params.Owner,copiedA.hash);});check(label+': plugin text, enum, IDs/types and external reference are unchanged',()=>{for(const key of ['External','Note','Path','Choice','Number'])assert.deepEqual(copiedC.authoring.plugin.params[key],original[2].authoring.plugin.params[key]);assert.equal(copiedB.authoring.plugin.id,A);assert.equal(copiedB.authoring.plugin.type,A);});check(label+': native type-4, instanceCloud and spline references still remap',()=>{assert.deepEqual(copiedC.authoring.recordValues[R].value,[copiedB.hash,E]);assert.deepEqual(copiedC.authoring.instanceCloud.map(r=>r.source),[copiedB.hash,E]);assert.equal(copiedC.spline.params.object,copiedB.hash);});};
 const direct={space:scene};await duplicate(direct);verify(direct.copySpecs,'Ordinary duplicate');
 const clipboard={space:scene,clipboard:{objects:structuredClone(objects),roots:[A,B]}};await duplicate(clipboard);verify(clipboard.copySpecs,'Same-tab clipboard');
 const lone={space:scene,clipboard:{objects:[structuredClone(objects[2])],roots:[C]}};await duplicate(lone);
 check('Copying a reference alone preserves its uncopied owner and original parent',()=>{assert.equal(lone.copySpecs[0].authoring.plugin.params.Owner,B);assert.equal(lone.copySpecs[0].parent,A);assert.deepEqual(lone.copySpecs[0].authoring.recordValues[R].value,[B,E]);});
 const partial={space:scene,clipboard:{objects:structuredClone(objects),roots:[A]}};await duplicate(partial);
 check('Parent plus child copy cannot infer owner from hierarchy',()=>{const child=partial.copySpecs.find(n=>n.name==='Reference C');assert.equal(child.authoring.plugin.params.Owner,B);assert.equal(child.parent,partial.copySpecs.find(n=>n.name==='Parent A').hash);});
 const merge=runtimeFunction('FramePlugins','FrameHash','plan','matchHashMaterials','const options={clipboard:true},newTracks=new Map();let specs,preparedAuthor,importedAuthorData,authorMapping,rootMapping;'+mergeSource+';return specs;'),merged=merge(FramePlugins,FrameHash,{objects:structuredClone(objects),records:new Map()},()=>new Set());verify(merged,'HASH merge/cross-tab clipboard spec construction');
 check('Every copy path leaves original native records and authoring intact',()=>assert.deepEqual(objects,original));
 check('Copied type-4 arrays are independently owned',()=>{const copied=direct.copySpecs.find(n=>n.name==='Reference C');assert.notEqual(copied.authoring.recordValues[R],objects[2].authoring.recordValues[R]);assert.notEqual(copied.authoring.recordValues[R].value,objects[2].authoring.recordValues[R].value);copied.authoring.recordValues[R].value[0]=E;assert.deepEqual(objects,original);});
 // Existing broad remap of non-plugin metadata is explicitly outside this fix.
 const knownNonPluginTextRemap=merged.find(n=>n.name==='Reference C').authoring.recordValues[hash('0')].value!==A;
 const timed=async(operation,budgetMs,fn)=>{const t=performance.now();await fn();const ms=performance.now()-t;timings.push({operation,ms,budgetMs});check(operation+' latency budget',()=>assert.ok(ms<budgetMs,ms+'ms'));};
 await timed('10000 completed plugin authoring remaps',500,()=>{for(let i=0;i<10000;i++)FramePlugins.remapAuthoring(metadata,mapping);});
 await timed('100 completed native metadata duplicates',500,async()=>{for(let i=0;i<100;i++)await duplicate({space:scene});});
 await timed('100 completed HASH copy spec constructions',500,()=>{for(let i=0;i<100;i++)merge(FramePlugins,FrameHash,{objects,records:new Map()},()=>new Set());});
 await timed('1000 completed validated reference field edits',500,()=>{for(let i=0;i<1000;i++)setReference(field,other.id);});
 return {pass:true,checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),browserVerified:false,gpuVerified:false,knownLimitations:{nonPluginType7TextStillRemaps:knownNonPluginTextRemap}};
 }catch(error){return {pass:false,checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),error:error.stack};}
}

// Plugin tag fields
export async function pluginTagFieldsChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    const bytes=await readFile(new URL('../index.html',import.meta.url)),html=bytes.toString(),checks=[],timings=[];
const section=(a,b)=>extractBetween(html,a,b),line=a=>extractStatement(html,a),check=(name,fn)=>{fn();checks.push(name);};
const tags=new Function(section('const FramePluginTags=','// Author data')+';return FramePluginTags;')();
const materials=['Electrical Steel M19','Electrical Steel M27','Pure Iron','NdFeB N35','NdFeB N42','NdFeB N52'];
const tagDefinitions={magneto:{plugin:'magneto',fields:tags.declaration({fields:{Material:materials}})},marker:{plugin:'old',fields:{}},scalar:{plugin:'test',fields:{Count:1,Enabled:true,Choice:[1,2]}}},tagOwners=new Map(Object.keys(tagDefinitions).map(k=>[k,{manifest:{id:tagDefinitions[k].plugin}}]));
let commits=0,uid=0;const history=[];
let owners=[{id:'a',nativeHash:'a'.repeat(32),type:'mesh',tags:[{kind:'material',uid:'f'.repeat(32),params:{},material:3}]},{id:'b',nativeHash:'b'.repeat(32),type:'mesh',tags:[]}];
const runtime=new Function('FramePluginTags','tagDefinitions','tagOwners','commit','FrameHash',[line('  function tagPlan('),line('  function setTags('),line('  function tagList(')].join('\n')+';return {tagPlan,setTags,tagList};')(tags,tagDefinitions,tagOwners,fn=>{history.push(structuredClone(owners));commits++;fn();},{newId:()=> (++uid).toString(16).padStart(32,'0')});
runtime.readTags=(targets,kind)=>{
  const core=globalThis.frameWasm,h=core.editorSession();
  core.editorSessionHost(h,1,{owners:owners.map(o=>({hash:o.nativeHash||'',parentHash:''}))},FrameValue);
  let step=core.editorSessionExec(h,0,{name:'tag.read',args:{ids:targets.map(n=>n.nativeHash),kind}},FrameValue);
  while(step.status===1){
    const replies=step.requests.map(({slot,kind:rk})=>({
      slot,kind:rk,ok:true,data:{
        decl:tagDefinitions[kind]?.plugin?tagDefinitions[kind]:null,
        objects:targets.map(n=>({
          id:n.id,hash:n.nativeHash||null,
          tags:(n.tags||[]).filter(t=>t.kind===kind).map(t=>({
            ...(t.uid!==undefined?{uid:t.uid}:{}),
            kind:t.kind,
            ...(t.params!==undefined?{params:t.params}:{})
          }))
        }))
      }
    }));
    step=core.editorSessionExec(h,1,{execId:step.execId,replies},FrameValue);
  }
  if(!step.ok)throw Object.assign(Error(step.message||'Tag read failed'),{code:step.code||'INVALID_ARGUMENT'});
  return step.data.objects;
};
check('fieldless declarations stay empty',()=>assert.deepEqual(tags.declaration({}),{}));
check('enum declarations clone and default to first option',()=>{assert.deepEqual(tags.params(tagDefinitions.magneto),{Material:materials[0]});assert.notEqual(tagDefinitions.magneto.fields.Material,materials);});
for(const fields of [null,[],{X:''},{X:{}},{X:[]},{X:[1,'2']},{X:[NaN]},{X:['a','a']},{X:Infinity},{constructor:1},{['X'+'\ud800']:0}])check('invalid field declaration '+JSON.stringify(fields),()=>assert.throws(()=>tags.fields(fields)));
check('tag definitions preserve large field and option lists',()=>{
 const key='K'.repeat(129),choices=Array.from({length:65},(_,i)=>'value'+i);
 const fields=Object.fromEntries(choices.map((k,i)=>[k,i]));fields[key]=choices;
 assert.deepEqual(tags.fields(fields),fields);
});
for(const options of [{ranges:{}},{fieldOptions:{Unknown:{unit:'N'}}},{fieldOptions:{Count:{minimum:10,maximum:5}},fields:{Count:7}},{vectors:[{label:'Bad',fields:['X','Y']}],fields:{X:0,Y:0}},{multiple:'yes'},{inherit:'invalid'}])check('unsupported or malformed tag options reject explicitly '+JSON.stringify(options),()=>assert.throws(()=>tags.declaration(options)));
const forceMeta=tags.meta({fields:{'Force X':0,'Force Y':0,'Force Z':0,'Torque X':0,'Torque Y':0,'Torque Z':0},fieldOptions:{'Force X':{unit:'N'},'Force Y':{unit:'N'},'Force Z':{unit:'N'},'Torque X':{unit:'Nm'},'Torque Y':{unit:'Nm'},'Torque Z':{unit:'Nm'}},vectors:[{label:'Force',unit:'N',fields:['Force X','Force Y','Force Z']},{label:'Torque',unit:'Nm',fields:['Torque X','Torque Y','Torque Z']}],multiple:true,inherit:'additive'});
check('tag fieldOptions, vectors, multiple and inherit validate cleanly',()=>{assert.equal(forceMeta.multiple,true);assert.equal(forceMeta.inherit,'additive');assert.equal(forceMeta.units['Force X'],'N');assert.equal(forceMeta.vectors.length,2);});
const customMeta=tags.meta({fields:{Material:['Aluminium','NdFeB','Custom'],Conductivity:50,Axis:['+Z','-Z']},fieldOptions:{Conductivity:{unit:'W/m·K',minimum:0.0001,visibleWhen:{field:'Material',equals:'Custom'}},Axis:{visibleWhen:{field:'Material',in:['NdFeB','Custom']}}},inherit:'nearest'});
check('tag visibleWhen fieldOption validates cleanly and rejects malformed targets',()=>{
  assert.deepEqual(customMeta.fieldOptions.Conductivity.visibleWhen,{field:'Material',equals:'Custom'});
  assert.deepEqual(customMeta.fieldOptions.Axis.visibleWhen,{field:'Material',in:['NdFeB','Custom']});
  assert.throws(()=>tags.meta({fields:{Material:['Aluminium','Custom'],Conductivity:50},fieldOptions:{Conductivity:{visibleWhen:{field:'Missing',equals:'Custom'}}}}));
  assert.throws(()=>tags.meta({fields:{Material:['Aluminium','Custom'],Conductivity:50},fieldOptions:{Conductivity:{visibleWhen:{field:'Material',equals:'Unknown'}}}}));
  assert.throws(()=>tags.meta({fields:{Material:['Aluminium','Custom'],Conductivity:50},fieldOptions:{Conductivity:{visibleWhen:{field:'Material',in:[]}}}}));
  assert.throws(()=>tags.meta({fields:{Material:['Aluminium','Custom'],Conductivity:50},fieldOptions:{Conductivity:{visibleWhen:{field:'Material',in:['Unknown']}}}}));
  assert.throws(()=>tags.meta({fields:{Material:['Aluminium','Custom'],Conductivity:50},fieldOptions:{Conductivity:{visibleWhen:{field:'Material',equals:'Custom',in:['Custom']}}}}));
  assert.throws(()=>tags.meta({fields:{Conductivity:50},fieldOptions:{Conductivity:{visibleWhen:{field:'Conductivity',equals:50}}}}));
});
for(const params of [{Material:'unknown'},{Material:1},{Unknown:1},null,[]])check('invalid parameter rejects before commit '+JSON.stringify(params),()=>{const before=JSON.stringify(owners),count=commits;assert.throws(()=>runtime.setTags(owners,'magneto',true,params));assert.equal(JSON.stringify(owners),before);assert.equal(commits,count);});
check('multi-owner assignment uses one native commit and preserves Frame Material',()=>{runtime.setTags(owners,'magneto',true);assert.equal(commits,1);assert.equal(owners[0].tags[0].kind,'material');for(const n of owners)assert.equal(n.tags.at(-1).params.Material,materials[0]);});
const ids=owners.map(n=>n.tags.at(-1).uid),containers=owners.map(n=>n.tags.at(-1).params);
check('parameter edit preserves UID and parameter container in one commit',()=>{runtime.setTags(owners,'magneto',true,{Material:materials[4]});assert.equal(commits,2);owners.forEach((n,i)=>{assert.equal(n.tags.at(-1).uid,ids[i]);assert.equal(n.tags.at(-1).params,containers[i]);});});
check('no-op and duplicate targets do not create extra history or tags',()=>{runtime.setTags([...owners,...owners],'magneto',true,{Material:materials[4]});assert.equal(commits,2);assert.equal(owners[0].tags.length,2);});
check('read returns validated independent values',()=>{const result=runtime.readTags(owners,'magneto');assert.equal(result[0].tags[0].uid,ids[0]);result[0].tags[0].params.Material='bad';assert.equal(owners[0].tags.at(-1).params.Material,materials[4]);});
check('one invalid owner blocks every mutation',()=>{const before=JSON.stringify(owners);assert.throws(()=>runtime.setTags([...owners,{tags:null}],'magneto',true,{Material:materials[0]}));assert.equal(JSON.stringify(owners),before);assert.equal(commits,2);});
check('invalid current values prevent read and atomic batch edit',()=>{owners[1].tags.at(-1).params.Unknown=1;const before=JSON.stringify(owners);assert.throws(()=>runtime.readTags(owners,'magneto'));assert.throws(()=>runtime.setTags(owners,'magneto',true,{Material:materials[0]}));assert.equal(JSON.stringify(owners),before);delete owners[1].tags.at(-1).params.Unknown;});
check('removal with params rejects before mutation',()=>{assert.throws(()=>runtime.setTags(owners,'magneto',false,{}));assert.equal(commits,2);});
check('fieldless marker defaults and unknown parameter rejection',()=>{runtime.setTags(owners,'marker',true);assert.deepEqual(owners[0].tags.at(-1).params,{});assert.throws(()=>runtime.setTags(owners,'marker',true,{Material:'x'}));});
tagDefinitions.force={plugin:'structural',name:'Force',...forceMeta};tagOwners.set('force',{manifest:{id:'structural'}});
check('multiple-instance tag supports add:true, uid-targeted edit and uid-targeted removal',()=>{
  const baseCommits=commits;
  runtime.setTags([owners[0]],'force',true,{'Force Y':-100},{add:true});
  runtime.setTags([owners[0]],'force',true,{'Force X':50},{add:true});
  const list=runtime.readTags([owners[0]],'force')[0].tags;
  assert.equal(list.length,2);assert.notEqual(list[0].uid,list[1].uid);assert.equal(list[0].params['Force Y'],-100);assert.equal(list[1].params['Force X'],50);
  runtime.setTags([owners[0]],'force',true,{'Force Y':-250},{uid:list[0].uid});
  const edited=runtime.readTags([owners[0]],'force')[0].tags;
  assert.equal(edited[0].params['Force Y'],-250);assert.equal(edited[1].params['Force X'],50);
  runtime.setTags([owners[0]],'force',false,undefined,{uid:list[0].uid});
  const after=runtime.readTags([owners[0]],'force')[0].tags;
  assert.equal(after.length,1);assert.equal(after[0].uid,list[1].uid);
  runtime.setTags([owners[0]],'force',false);
  assert.equal(runtime.readTags([owners[0]],'force')[0].tags.length,0);
  assert.equal(commits,baseCommits+5);
  assert.throws(()=>runtime.setTags([owners[0]],'magneto',true,undefined,{add:true}));
});
check('numeric boolean enum validation remains strict',()=>{for(const p of [{Count:NaN},{Count:'1'},{Enabled:1},{Choice:'1'},{Choice:3}])assert.throws(()=>tags.params(tagDefinitions.scalar,p));assert.deepEqual(tags.params(tagDefinitions.scalar,{Count:-2,Enabled:false,Choice:2}),{Count:-2,Enabled:false,Choice:2});});
check('existing range validator is preserved',()=>{for(const Count of [-1,11,1.5])assert.throws(()=>tags.params({fields:{Count:0},ranges:{Count:{min:0,max:10,int:true}}},{Count}));});
const A='a'.repeat(32),channels=[];
const validate=new Function('FrameAuthorData','FramePlugins','definitions','tagDefinitions','FramePluginTags',line('function frameValidateAuthoring(')+';return frameValidateAuthoring;')({envelope:x=>x},{owner:()=>null},{},tagDefinitions,tags);
const restore=new Function('FrameAuthorData','FramePlugins','definitions','tagDefinitions','FramePluginTags','FramePluginRecords','frameRestoreChannels','FrameHash','frameCreaseAngleKey','frameDefaultCreaseAngle',line('function frameRestoreAuthoring(')+';return frameRestoreAuthoring;')({envelope:x=>x},{owner:()=>null},{},tagDefinitions,tags,{},rows=>channels.push(...rows),{newId:()=> (++uid).toString(16).padStart(32,'0')},'crease angle',44);
const authored={version:1,tags:[{uid:A,kind:'magneto',params:{Material:materials[3]}}],animation:[['tag:'+A+':Material',{kind:'discrete',dimensions:1,keys:[[0,{v:3}]]}]]};
check('known HASH validates and restores native parameters plus animation identity',()=>{const n={id:'new',tags:[]};restore(n,validate(authored));assert.deepEqual(n.tags,authored.tags);assert.equal(channels[0][1],'tag:'+A+':Material');});
check('HASH adds defaults for missing fields',()=>{const n={id:'new',tags:[]};restore(n,validate({...authored,tags:[{uid:A,kind:'magneto',params:{}}]}));assert.equal(n.tags[0].params.Material,materials[0]);});
const serialize=new Function('FrameMorph','frameCurves','FramePlugins','framePackTrack','framePolygonCreaseType','frameDefaultCreaseAngle',line('function frameAuthoring(')+';return frameAuthoring;')({sceneChannels:()=>new Map(),serializedTags:(_n,t)=>structuredClone(t)},{},{owner:()=>null},t=>t,()=>false,44);
function focusTag(n){const input={dataset:{field:'Material'},matches:()=>true,addEventListener:(event,fn)=>input[event]=fn},label={dataset:{},addEventListener:(event,fn)=>label[event]=fn},row={querySelector:()=>label};input.closest=()=>row;new Function('FrameHash','FRAME_TRANSFORM_FIELDS','selectedTag','node','all','$','frameDescriptor','frameDescriptorAnimated','frameRefreshAnimationUI','selected','document','frameCurves', 'let frameChannelSelection;'+section('function frameBindAnimationUI(){','function frameDescriptorAnimated(')+';frameBindAnimationUI();')({newId:()=> (++uid).toString(16).padStart(32,'0')},[],{owner:n.id,index:0},()=>n,()=>[input],()=>({}),(h,path)=>({h,path}),()=>false,()=>{},new Set(),{},{});input.focus();label.click({shiftKey:false});return input._frameAnimationBinding.resolve()[0];}
check('missing UID restore then native focus/label resolve and serialized HASH validation stays canonical',()=>{const n={id:'restored',type:'mesh',params:{},tags:[]};restore(n,validate({version:1,tags:[{kind:'magneto',params:{Material:materials[1]}}],animation:[]}));const id=n.tags[0].uid;assert.match(id,/^[a-f0-9]{32}$/);const d=focusTag(n);assert.equal(d.path,'tag:'+id+':Material');assert.equal(n.tags[0].uid,id);const saved=serialize(n);assert.deepEqual(validate(saved),saved);const again={id:'again',type:'mesh',params:{},tags:[]};restore(again,saved);assert.equal(again.tags[0].uid,id);});
check('valid UID survives restore focus label and serialize unchanged',()=>{const n={id:'stable',type:'mesh',params:{},tags:[]};restore(n,validate(authored));focusTag(n);assert.equal(n.tags[0].uid,A);assert.equal(validate(serialize(n)).tags[0].uid,A);});
check('old fieldless marker without UID remains unchanged on restore and serialization',()=>{const marker={kind:'marker',params:{}},n={id:'marker',type:'group',params:{},tags:[]};restore(n,validate({version:1,tags:[marker],animation:[]}));assert.deepEqual(n.tags,[marker]);assert.deepEqual(validate(serialize(n)).tags,[marker]);});
check('native animation binding fallback creates canonical IDs and keeps them stable',()=>{const n={id:'fallback',type:'mesh',params:{},tags:[{kind:'magneto',params:{Material:materials[0]}}]};const d=focusTag(n),id=n.tags[0].uid;assert.match(id,/^[a-f0-9]{32}$/);assert.equal(d.path,'tag:'+id+':Material');focusTag(n);assert.equal(n.tags[0].uid,id);assert.equal(validate(serialize(n)).tags[0].uid,id);});
check('known HASH wrong-type fields reject while stale enum/unknown fields sanitize safely',()=>{for(const params of [{Material:'bad'},{Unknown:1}])assert.throws(()=>tags.params(tagDefinitions.magneto,params));assert.throws(()=>validate({...authored,tags:[{uid:A,kind:'magneto',params:{Material:123}}]}));const migrated=validate({...authored,tags:[{uid:A,kind:'magneto',params:{Material:'bad',Unknown:1}}]});assert.deepEqual(migrated.tags[0].params,{Material:'bad'});});
check('unknown HASH remains best-effort opaque and unresolved known tag remains ignored',()=>{for(const tag of [{uid:A,kind:'absent',params:{anything:[1,2]}},{uid:A,kind:'magneto',params:{Unknown:1},referencesUnresolved:true}]){const n={id:'new',tags:[]};restore(n,validate({...authored,tags:[tag]}));assert.deepEqual(n.tags,[]);assert.deepEqual(n.ignoredAuthoring.tags,[tag]);}});
check('native Attributes and animation writes use strict shared validator',()=>{assert.ok(hasCode(html,'Object.assign(values,FramePluginTags.params(tagDefinitions[tag.kind],{...values,[key]:value}))'));assert.ok(hasCode(html,'if(field.tagSpec)FramePluginTags.params(field.tagSpec,{[key]:next});'));});
const animation=new Function('tagDefinitions','FramePluginTags','frameTarget','FRAME_TRANSFORM_FIELDS','frameIsPLAPath','frameCreaseAngleKey','window',[line('function frameParameter('),section('function frameWriteAttribute(','function frameDescriptor(')].join('\n')+';return {frameParameter,frameWriteAttribute};')(tagDefinitions,tags,()=>owners[0],[],()=>false,'crease angle',{});
check('native animation executes against exact tag container and validates finite numeric values',()=>{const tag=owners[0].tags.find(t=>t.kind==='magneto'),path='tag:'+tag.uid+':Material';animation.frameWriteAttribute('a',path,2);assert.equal(tag.params.Material,materials[2]);animation.frameWriteAttribute('a',path,99);assert.equal(tag.params.Material,materials[5]);assert.throws(()=>animation.frameWriteAttribute('a',path,NaN));assert.equal(tag.params.Material,materials[5]);});
const updateSource=extractStatement(extractFunction(html,'renderAttributes'),'const update=(key,value)=>{');
check('native Attributes update executes strict before-mutation validation',()=>{const tag=owners[0].tags.find(t=>t.kind==='magneto'),values=tag.params,n=owners[0];const update=new Function('tag','tagDefinitions','FramePluginTags','n','values','hardwareName','frameCreaseAngleKey','window','choices',updateSource+';return update;')(tag,tagDefinitions,tags,n,values,()=>null,'crease angle',{},false);const prior=structuredClone(values);assert.throws(()=>update('Material','invalid'));assert.deepEqual(values,prior);update('Material',materials[1]);assert.equal(values.Material,materials[1]);});
const tagSetCpp=await readFile(new URL('../native/src/editor/frame_ai_materials.cpp',import.meta.url),'utf8');
check('API schemas expose params/read and validate before module activation',()=>{const tagSet=line('const runTagSet =');const queryBlock=extractStatement(tagSet,"if (a.phase === 'queryAsync')"),queryAt=findCode(tagSet,"if (a.phase === 'queryAsync')"),ensureAfter=queryAt&&findCode(tagSet.slice(queryAt.end),'await FramePlugins.ensureTag');assert.ok(queryBlock&&!findCode(queryBlock,'ensureTag')&&ensureAfter);const cppStart=tagSetCpp.indexOf('Operation::TagSet'),cppBody=tagSetCpp.slice(cppStart,cppStart+8000),cppQuery=cppBody.indexOf('"queryAsync"'),cppPlan=cppBody.indexOf('plugin::planPluginTagSet('),cppApply=cppBody.indexOf('"apply"');assert.ok(cppStart>=0&&cppQuery>=0&&cppPlan>cppQuery&&cppApply>cppPlan);const {catalog}=extractCommandCatalog(html);assert.deepEqual(catalog['tag.read'][2].required,['ids','kind']);assert.equal(catalog['tag.set'][2].properties.params.type,'object');assert.ok(line('const runTagRead ='));});
const start=performance.now();for(let i=0;i<100;i++)runtime.setTags(owners,'magneto',true,{Material:materials[i%6]});const ms=performance.now()-start;timings.push({name:'100 completed two-owner edits',ms,limit:500});check('completed-operation CPU latency under 500ms',()=>assert.ok(ms<500));
const result={pass:true,indexSHA256:createHash('sha256').update(bytes).digest('hex'),checks,timings,scope:'CPU source-extracted native paths only. Browser/GPU/full suite not run.'};await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/plugin-tag-fields-cpu.json',import.meta.url),JSON.stringify(result,null,2));console.log(JSON.stringify(result,null,2));
    return finalizeCapturedScript("pluginTagFields", _logs);
  })();
}

// Authoring stamp
const {authoringStampFixture, authoringStampCPUChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Execute shipped authoring/transaction/tag/field/FIFO functions, not counter mocks.

const A='a'.repeat(32);
const plain = value => JSON.parse(JSON.stringify(value));
function authoringStampFixture(){
 const sess=globalThis.frameWasm.editorSession();
 globalThis.frameWasm.editorSessionHistory(sess,8);globalThis.frameWasm.editorSessionHistory(sess,0,{totalLimit:1024*1024*1024,uiLimit:256*1024*1024,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
 const frameHostLeases=new Map();
 const frameSessionHistory=(op,opts)=>{const r=globalThis.frameWasm.editorSessionHistory(sess,op,opts);for(const id of r.evicted||[])frameHostLeases.delete(id);return r;};
 const c={crypto:webcrypto,console,performance,structuredClone,TextEncoder,TextDecoder,DOMException,frameWasm:globalThis.frameWasm,FrameWasmCore:globalThis.frameWasm,scene:{},nativeIOBusy:false,undoBusy:false,frameUITransaction:0,frameBatchDepth:0,numericSession:null,treeGesture:null,api:{transforming:false,ready:Promise.resolve()},heldPointers:new Set(),boxDrag:null,drag:null,editFinishing:false,
  nodes:[{id:'a',nativeHash:A,type:'cube',name:'Native',visible:true,enabled:true,parent:null,params:{'size x':100},tags:[]}],definitions:{cube:['Cube','cube',{'size x':100},{'size x':{unit:'mm',minimum:0,access:'read-write'}}]},timelineFrame:0,timelineTotal:120,
  selected:new Set(),selectedTags:new Set(),focusId:null,selectedTag:null,activeMaterial:0,materialAnchor:0,selectedMaterials:new Set(),materials:[],frameHostLeases,frameBatchContext:null,frameHistoryPins:new Set(),frameSessionHistory,frameRetainedUiBytes:()=>{let n=0;for(const l of frameHostLeases.values())if(l.kind===1)n+=l.uiBytes||0;return n;},frameChannels:new Map(),frameChannelSelection:[],textureImages:new Map(),materialThumbnails:new Map(),root:null,
  FramePlugins:{owner:()=>null,referenceField:()=>false,parameterPatch:(n,p)=>({...p}),dispatch:()=>{}},FrameMorph:{historyState:()=>null,restoreEditor:()=>{}},FramePluginRecords:{bytes:()=>0,replacer:(k,v)=>v,reviver:(k,v)=>v},FrameHash:{newId:()=>webcrypto.randomUUID().replaceAll('-','')},tagOwners:new Map([['thermal',{id:'thermal'}]]),tagDefinitions:{thermal:{fields:{Heater:0,Material:['Steel','Copper']}}},
  frameGetTrack:()=>null,frameHistoryBudget:{bytes:1024*1024*1024,uiBytes:256*1024*1024,uiSlot:192},frameSerializeChannels:()=>[],frameRestoreChannels:()=>{},frameSyncEngineVisibility:()=>{},frameChangedMaterials:new Set(),framePruneRemovedMaterials:()=>{},framePruneTextureCards:()=>{},frameTrimHistory:()=>{},frameSyncMaterials:()=>{},render:()=>{},renderMaterials:()=>{},syncMaterial:()=>{},frameEvaluateAnimation:()=>{},frameRefreshAnimationUI:()=>{},frameSelectEngineObjects:()=>{},frameTarget:()=>true,$:()=>({dataset:{elementMode:'object'}}),
  tail:Promise.resolve(),sequence:0,tools:new Map(),validate:()=>{},copy:plain,json:plain,fail:(code,message)=>{throw Object.assign(Error(message),{code});},settle:async()=>{},settleDocument:async()=>{},docs:{get:()=>({version:'d:0'})},CustomEvent:class{constructor(type,options){this.type=type;this.detail=options.detail;}},window:{frameEngine:{requestLibrary:()=>{},draw:()=>{}},dispatchEvent:()=>{}},
 };
 c.undoDepth=()=>c.frameSessionHistory(2).undoDepth;
 c.redoDepth=()=>c.frameSessionHistory(2).redoDepth;
 c.lastUiSnapshot=()=>{const rows=c.frameSessionHistory(22,{branchKind:1}).rows;const last=rows.filter(r=>r.kind===1).at(-1);return last?frameHostLeases.get(last.leaseId)?.uiSnapshot:null;};
 vm.createContext(c);
 vm.runInContext(extractFunction(html,'setMaterialRows')+codecSource+'const FrameHash=createFrameHashCodec(),FrameValue=FrameHash.values;'+keySource+fragment('const FramePluginTags=','// Author data')+fragment('const FrameAuthorData=','const FrameDocumentation=')+'\n'+['function snapshot(){return FrameHash.snapshot({authorData:','function checkpoint(before)','function commit(action, refresh=true)','function restore(value,heldAnimation=null){','  function tagPlan(','  function setTags(','    function pluginAuthoringStamp()'].map(x=>fragment(x,x.includes('pluginAuthoringStamp')?'    function pluginSnapshot':'\n')).join('\n')+'\n'+fragment('let documentationWindow=null;','      async function settleDocument')+'\n'+fragment('async function call(name,args={},bridgeGuard=')+'\nthis.F=FrameAuthorData;this.FrameFields=FrameFields;FrameAuthorData.attach(()=>root,v=>root=v);FrameAuthorData.installed();',c);
 c.fields=createSessionFields({FrameFields:c.FrameFields,nodes:()=>c.nodes,wasm:()=>c.frameWasm});
 c.run=source=>vm.runInContext(source,c);c.stamp=()=>c.pluginAuthoringStamp();c.same=(a,b)=>a.epoch===b.epoch&&a.revision===b.revision;
 c.write=(field,value)=>{c.input={...plain(c.fields.read(A,field)),owner:A,field,value};c.run('fields.write([{owner:input.owner,field:input.field,value:input.value,epoch:input.epoch,revision:input.revision}])');};
 c.tag=heater=>{c.heater=heater;c.run('setTags([nodes[0]],"thermal",true,{Heater:heater})');};
 const catalog=c.run('commandCatalog');
 c.register=(name,run)=>{
  const [operation,,inputSchema,readOnly,policy]=catalog[name];
  c.tools.set(name,{operation,inputSchema,annotations:{readOnlyHint:readOnly},...policy,run});
 };
 c.register('fields.read',a=>c.fields.read(a.owner,a.field));
 return c;
}
async function authoringStampCPUChecks(){
 const checks=[],timings=[];const test=async(name,fn)=>{const start=performance.now();try{await fn();checks.push({name,pass:true,ms:performance.now()-start});}catch(e){checks.push({name,pass:false,error:e.stack});}};
 await test('Exact shipped context method exposes a frozen scalar-only synchronous observation',()=>{const e=authoringStampFixture(),s=e.stamp();assert.deepEqual(Object.keys(s),['epoch','revision']);assert.equal(typeof s.epoch,'string');assert.equal(s.revision,0);assert.equal(s.then,undefined);assert.ok(Object.isFrozen(s));assert.throws(()=>{s.revision=5;});assert.ok(hasCode(html,'fields:Object.freeze({authoringStamp:()=>window.frameEngine.pluginAuthoringStamp()})'));});
 await test('Native tag set and edit-back ABA advance actual checkpoint generation',()=>{const e=authoringStampFixture();e.tag(5);const s=e.stamp(),before=plain(e.nodes[0].tags);e.tag(8);e.tag(5);assert.deepEqual(plain(e.nodes[0].tags),before);assert.ok(!e.same(s,e.stamp()));assert.equal(e.stamp().epoch,s.epoch);assert.equal(e.stamp().revision,s.revision+2);});
 await test('Actual field CAS increments global generation and rejects stale exact-value ABA',()=>{const e=authoringStampFixture(),s=e.stamp();e.write('name','Temporary');e.write('name','Native');assert.ok(!e.same(s,e.stamp()));assert.throws(()=>e.fields.write([{owner:A,field:'name',value:'Bad',...s}]),x=>x.code==='CONFLICT');assert.equal(e.nodes[0].name,'Native');});
 await test('Declared native parameter CAS shares the same authoritative stamp',()=>{const e=authoringStampFixture(),s=e.stamp();e.write('param:size x',200);assert.equal(e.nodes[0].params['size x'],200);assert.ok(!e.same(s,e.stamp()));});
 await test('No-op field and tag writes preserve stamp and history',()=>{const e=authoringStampFixture();e.tag(5);const s=e.stamp(),history=e.undoDepth();e.write('name','Native');e.tag(5);assert.ok(e.same(s,e.stamp()));assert.equal(e.undoDepth(),history);});
 await test('Native field/tag preflight rejection does not mutate or invalidate',()=>{const e=authoringStampFixture(),s=e.stamp(),before=e.snapshot();assert.throws(()=>e.write('param:size x',-1));assert.throws(()=>e.tag('invalid'));assert.deepEqual(e.snapshot(),before);assert.ok(e.same(s,e.stamp()));});
 await test('Author-data CAS uses actual native transaction and global stamp',()=>{const e=authoringStampFixture(),s=e.stamp();e.run('const data=F.get("scene");F.replace("scene",{epoch:data.epoch,revision:data.data.revision},[{id:"1".repeat(32),revision:0,name:"Source",kind:"source",refs:[],payload:{language:"text",text:"inert"}}])');assert.ok(!e.same(s,e.stamp()));assert.equal(e.F.get('scene').data.records.length,1);});
 await test('Owner delete and replacement with identical native hash do not reuse the stamp',()=>{const e=authoringStampFixture(),s=e.stamp();e.run('const original=nodes[0];commit(()=>nodes=[]);commit(()=>nodes=[{...original}]);');assert.equal(e.nodes[0].nativeHash,A);assert.ok(!e.same(s,e.stamp()));});
 await test('Native checkpoint restore with identical values changes the history epoch',()=>{const e=authoringStampFixture(),s=e.stamp(),snapshot=e.snapshot();e.restore(snapshot);assert.notEqual(e.stamp().epoch,s.epoch);assert.equal(e.stamp().revision,0);assert.equal(e.nodes[0].name,'Native');});
 await test('Native Undo restoration of deleted owner preserves hash but invalidates epoch',()=>{const e=authoringStampFixture(),s=e.stamp();e.run('commit(()=>nodes=[])');e.restore(e.lastUiSnapshot());assert.equal(e.nodes[0].nativeHash,A);assert.notEqual(e.stamp().epoch,s.epoch);});
 await test('Document replacement and incomplete installation reject before exposure',()=>{const e=authoringStampFixture(),s=e.stamp();e.F.invalidateDocument();assert.throws(()=>e.stamp(),x=>x.code==='NOT_READY');e.F.installed();assert.notEqual(e.stamp().epoch,s.epoch);e.scene=null;assert.throws(()=>e.stamp(),x=>x.code==='NOT_READY');});
 await test('Nested native busy scopes reject until both idempotent releases complete',()=>{const e=authoringStampFixture(),a=e.F.begin(),b=e.F.begin();assert.throws(()=>e.stamp(),x=>x.code==='BUSY');a();a();assert.throws(()=>e.stamp(),x=>x.code==='BUSY');b();assert.ok(e.stamp());});
 await test('All existing authoring barriers plus batching and finishing reject synchronous exposure',()=>{const e=authoringStampFixture();for(const key of ['nativeIOBusy','undoBusy','frameUITransaction','frameBatchDepth','numericSession','treeGesture','boxDrag','drag','editFinishing']){e[key]=true;assert.throws(()=>e.stamp(),x=>x.code==='BUSY',key);e[key]=false;}e.api.transforming=true;assert.throws(()=>e.stamp(),x=>x.code==='BUSY');e.api.transforming=false;e.heldPointers.add(1);assert.throws(()=>e.stamp(),x=>x.code==='BUSY');});
 await test('Reentrant stamp rejects partial transaction before checkpoint notification',()=>{const e=authoringStampFixture();e.commit(()=>{e.nodes[0].name='Partial';assert.throws(()=>e.stamp(),x=>x.code==='BUSY');},false);assert.equal(e.stamp().revision,1);});
 await test('Lifecycle notification cannot synchronously observe a partial nested transaction',()=>{const e=authoringStampFixture();let calls=0,blocked=0;e.F.observe(()=>{calls++;try{e.stamp();}catch(error){if(error.code==='BUSY')blocked++;}});e.commit(()=>{e.commit(()=>{e.nodes[0].name='Nested';},false);e.nodes[0].visible=false;},false);assert.equal(calls,2);assert.equal(blocked,2);assert.equal(e.stamp().revision,2);});
 await test('Reset and native owner notification reject reentrant intermediate observations',()=>{const e=authoringStampFixture();let blocked=0;e.F.observe(()=>{try{e.stamp();}catch(error){if(error.code==='BUSY')blocked++;}});e.F.reset();e.F.changed();assert.equal(blocked,2);assert.equal(e.F.busy,false);assert.ok(e.stamp());});
 await test('GPU draw and plugin compute activity are not authoring barriers',()=>{const e=authoringStampFixture(),s=e.stamp();e.window.frameEngine.renderer={running:true,computePending:true};e.window.frameEngine.pluginJob={state:'running'};assert.ok(e.same(s,e.stamp()));});
 await test('Failed native action invalidates despite partial write and does not claim rollback',()=>{const e=authoringStampFixture(),s=e.stamp();assert.throws(()=>e.commit(()=>{e.nodes[0].name='Partial';throw Error('aborted');},false),/aborted/);assert.equal(e.nodes[0].name,'Partial');assert.equal(e.undoDepth(),0);assert.ok(!e.same(s,e.stamp()));assert.equal(e.frameUITransaction,0);});
 await test('Failed action after edit-back ABA still invalidates conservative observation',()=>{const e=authoringStampFixture(),s=e.stamp();assert.throws(()=>e.commit(()=>{e.nodes[0].name='Temporary';e.nodes[0].name='Native';throw Error('abort');},false));assert.equal(e.nodes[0].name,'Native');assert.ok(!e.same(s,e.stamp()));});
 await test('Failure before mutation conservatively invalidates; success no-op remains stable',()=>{const e=authoringStampFixture(),s=e.stamp();e.commit(()=>{},false);assert.ok(e.same(s,e.stamp()));assert.throws(()=>e.commit(()=>{throw Error('abort');},false));assert.ok(!e.same(s,e.stamp()));});
 await test('Snapshot failure before action cannot execute that action',()=>{const e=authoringStampFixture();let ran=false;e.root={bad:true};assert.throws(()=>e.commit(()=>ran=true));assert.equal(ran,false);});
 await test('Pending FIFO work is not a stamp fence; executed mutation invalidates before reuse',async()=>{const e=authoringStampFixture();let release;const hold=new Promise(r=>release=r);e.register('tag.set',async()=>{await hold;e.tag(9);return true;});const before=e.stamp(),pending=e.call('tag.set',{ids:[A],kind:'thermal',enabled:true});assert.ok(e.same(before,e.stamp()));await Promise.resolve();assert.ok(e.same(before,e.stamp()));release();await pending;assert.ok(!e.same(before,e.stamp()));});
 await test('Exact native FIFO post-await ABA negative control and synchronous recovery',async()=>{const e=authoringStampFixture();e.tag(5);const before=e.stamp();e.window.dispatchEvent=event=>{if(event.detail.name==='fields.read'&&event.detail.state==='complete'){e.tag(9);e.tag(5);}};const read=await e.run('call("fields.read",{owner:"'+A+'",field:"name"})');assert.equal(read.epoch,before.epoch);assert.equal(read.revision,before.revision);assert.equal(e.nodes[0].tags[0].params.Heater,5);assert.ok(!e.same(read,e.stamp()),'Synchronous observation rejects token captured before awaiting continuation');});
 await test('Scalar copies are observations, not unforgeable lease/checker certificates',()=>{const e=authoringStampFixture(),s=e.stamp();assert.ok(e.same(s,{...s}));for(const fake of [{},{epoch:s.epoch},{epoch:s.epoch,revision:String(s.revision)},{epoch:'wrong',revision:s.revision},{epoch:s.epoch,revision:-1}])assert.ok(!e.same(s,fake));assert.equal(e.stamp.length,0);assert.equal(e.F.generation,s.revision);});
 await test('Stamp hot path is constant-sized, no scene traversal, GPU allocation or readback',()=>{const e=authoringStampFixture(),before=e.snapshot(),s=e.stamp();e.nodes=new Proxy(e.nodes,{get(){throw Error('No traversal permitted');}});const n=100000,start=performance.now();for(let i=0;i<n;i++){const value=e.stamp();assert.equal(value.revision,s.revision);}const ms=performance.now()-start,budgetMs=500;timings.push({operation:'context.fields.authoringStamp',calls:n,ms,microsecondsPerCall:ms*1000/n,budgetMs});assert.ok(ms<budgetMs);assert.equal(e.F.generation,s.revision);const source=fragment('    function pluginAuthoringStamp()','    function pluginSnapshot');assert.ok(!/await|GPU|createBuffer|mapAsync|readback|nodes|meshes/.test(source));});
 await test('Exact shipped generation increment rotates epoch before unsafe integer reuse',()=>{const body=fragment('changed(runtime = false, programs = true) {','get generation()'),probe=new Function('crypto','let fileRevision=0,epoch="old",generation=Number.MAX_SAFE_INTEGER-2;const notify=()=>{};const native={'+body+'};native.changed();const near={epoch,generation};native.changed();return {near,epoch,generation};')(webcrypto);assert.equal(probe.near.generation,Number.MAX_SAFE_INTEGER-1);assert.equal(probe.near.epoch,'old');assert.equal(probe.generation,0);assert.notEqual(probe.epoch,'old');});
 await test('Native owner/history/HASH reset and generation rollover remain source-bound',()=>{assert.ok(hasCode(fragment('function notifyObjects('),'FrameAuthorData.changed(runtime)'));assert.ok(hasCode(fragment('async function restoreStructure('),'FrameAuthorData.reset(runtime)'));assert.ok(hasCode(fragment('function nativeSceneEvent('),'FrameAuthorData.reset()'));assert.ok(hasCode(html,'FrameAuthorData.invalidateDocument();scene=sceneFromMeshes'));assert.ok(hasCode(html,'if(generation>=Number.MAX_SAFE_INTEGER-1){epoch=crypto.randomUUID();generation=0;}else generation++;'));});
 return {pass:checks.every(x=>x.pass),checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),scope:'Actual source-extracted native authoring, tag, fields, history and FIFO; rendering stubs only. No GPU/browser qualification.'};
}
  return {authoringStampFixture, authoringStampCPUChecks};
})();
export {authoringStampFixture, authoringStampCPUChecks};

// Simd
export async function simdChecks(){
 const {loadActualBrowserFrameWasmCore,decodeWorkerFile}=await import('./wasm-browser-core.mjs');
 const wasmCore=await loadActualBrowserFrameWasmCore();
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[];
 const check=(name,pass)=>{checks.push({name,pass:!!pass});if(!pass)throw Error(name);},digest=a=>createHash('sha256').update(new Uint8Array(a.buffer,a.byteOffset,a.byteLength)).digest('hex');
 check('STL import has no JS parser', !html.includes('function convertBinarySTL('));
 check('Standalone stl-simd base64 blobs are removed from index.html',!html.includes('function FrameAffineSIMD(')&&(html.match(/AGFzbQE/g)||[]).length===0);
 function stl(count,repeat=false){const bytes=new ArrayBuffer(84+count*50),v=new DataView(bytes);v.setUint32(80,count,true);for(let t=0;t<count;t++){const x=repeat?0:t*4;for(let i=0;i<3;i++)for(let k=0;k<3;k++)v.setFloat32(96+t*50+i*12+k*4,k===0?x+(i===1?1:0):k===1?(i===2?1:-0):0,true);}return bytes;}
 for(const repeat of [false,true]){
  const wasm=await decodeWorkerFile(wasmCore,'stl',new Uint8Array(stl(12288,repeat)));
  const hash=createHash('sha256').update(wasm.vertices).update(wasm.indices).digest('hex');
  const expected=repeat?'2382b431ed7dca6dcfe64772c885d1bbf0b690d890685370fb57ac4bb3e32a3b':'eed78325244a47fdded06f8f5d8e884b39beb7949cb885c45f4aebc12d64c0e8';
  check((repeat?'repeated':'independent')+' STL worker returns every triangle',wasm.triangleCount===12288);
  check((repeat?'repeated':'independent')+' STL exact position/index bits',hash===expected);
  check('STL exact unique vertex count '+repeat,wasm.vertexCount===(repeat?3:36864));
 }
 for(const count of [2,8191,8192])for(const value of [NaN,Infinity,-Infinity]){
  const input=stl(count);
  new DataView(input).setFloat32(input.byteLength-14,value,true);
  let rejected=false;
  try{await decodeWorkerFile(wasmCore,'stl',new Uint8Array(input));}catch(e){rejected=/NaN|infinite/.test(e.message);}
  check('WASM STL rejects '+value+' in final coordinate of '+count+' facets',rejected);
 }
 check('Shared frame-core affine kernel available',typeof wasmCore.affineTransform==='function');
 const positions=new Float32Array(150000);let seed=71;for(let i=0;i<positions.length;i++){seed=(Math.imul(seed,1664525)+1013904223)>>>0;positions[i]=(seed/4294967296-.5)*100000;}
 const matrix=[1.01234567,.123456789,-.51234,0,.451234,1.6789,.987654,0,.156789,.0123456,1.2345678,0,137.25,-52.125,301.625,1],expected=new Float64Array(positions.length);
 for(let i=0;i<positions.length;i+=3)for(let k=0;k<3;k++)expected[i+k]=matrix[k]*positions[i]+matrix[k+4]*positions[i+1]+matrix[k+8]*positions[i+2]+matrix[k+12];
 const transformed=wasmCore.affineTransform(positions,matrix,true);check('Float64 affine is bit-identical to scalar JS',digest(transformed)===digest(expected));
 const expectedF32=Float32Array.from(expected);
 check('Float32 output preserves JS double intermediates',digest(wasmCore.affineTransform(positions,matrix,false))===digest(expectedF32));
 const dest=new Float32Array(positions.length+9);wasmCore.affineTransform(positions,matrix,false,dest,9);
 check('Affine transform destination+offset is bit-identical',digest(dest.subarray(9))===digest(expectedF32));
 return {pass:true,checks};
}

// Plugin icon alignment
const {validatePluginIconAlignment, pluginIconAlignmentChecks} = (() => {
  // Native-size artwork contract; no Frame runtime or GPU is loaded by this test.

const ids=['cfd','optics','magneto'];
const originalCFD=[
 'M8.5 10.5 17.5 5.5l8 5v11l-9 5-8-5zM8.5 10.5l8 5 9-5M16.5 15.5v11',
 'M3.5 13.5h6m-6 5h10m-10 5h6M12.5 16.5l2 2-2 2'
];
const expectedCFD=[
 'M10.5 10.5 19.5 5.5l8 5v11l-9 5-8-5zM10.5 10.5l8 5 9-5M18.5 15.5v11',
 'M5.5 13.5h6m-6 5h10m-10 5h6M14.5 16.5l2 2-2 2'
];
const originalLens='M14 4C10 10 10 22 14 28C18 22 18 10 14 4Z';
const expectedLens='M14 5C10 10.5 10 21.5 14 27C18 21.5 18 10.5 14 5Z';
const incoming='M3 8H9M3 16H9M3 24H9';
const expectedRays=incoming+'M19.5 8L29 16L19.5 24M19.5 16H29';
const magnetPaths=['M8 9h5v10a3 3 0 0 0 6 0V9h5v10a8 8 0 0 1-16 0Z','M8 6h5v4H8zm11 0h5v4h-5z'];
const paths=svg=>[...svg.matchAll(/<path\b[^>]*\bd="([^"]+)"/g)].map(m=>m[1]);
function validatePluginIconAlignment(sources){
 const checks=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 for(const id of ids){
  const source=sources[id];
  check(id+': native unscaled 32px vector',()=>{
   assert.match(source,/<svg\b[^>]*width="32"[^>]*height="32"[^>]*viewBox="0 0 32 32"/);
   assert.ok(!/\b(?:transform|style|href|filter)\s*=|<script|<image|<foreignObject/i.test(source));
   assert.ok(Buffer.byteLength(source)<750);
  });
 }
 check('CFD: all artwork is exactly 2px to the right with unchanged relative geometry',()=>assert.deepEqual(paths(sources.cfd),expectedCFD));
 check('CFD: original color and both native strokes retained',()=>{
  assert.match(sources.cfd,/stroke="#73adc7" stroke-width="1" stroke-linejoin="miter"/);
  assert.match(sources.cfd,/<path stroke-width="1.5" stroke-linecap="round"/);
 });
 check('Optics: lens height is 22px, centered at y=16; x controls unchanged',()=>{
  assert.equal(paths(sources.optics)[0],expectedLens);
  const old=originalLens.match(/-?\d+(?:\.\d+)?/g).map(Number),now=expectedLens.match(/-?\d+(?:\.\d+)?/g).map(Number);
  assert.deepEqual(now,old.map((n,i)=>i%2?(n-16)*22/24+16:n));
  assert.equal(Math.max(...now.filter((_,i)=>i%2))-Math.min(...now.filter((_,i)=>i%2)),22);
 });
 check('Optics: incoming rays and convergence point unchanged',()=>assert.deepEqual(paths(sources.optics),[expectedLens,expectedRays]));
 check('Optics: exactly 1px minimum clear stroke-to-stroke gap',()=>{
  assert.match(sources.optics,/stroke="#8fcbd6" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/);
  // Right cubic x(t)=14+12*t*(1-t), maximized at t=1/2, y=16.
  // All outgoing centerlines have x>=19.5; the middle round cap attains the bound.
  const lensRight=14+12*.5*(1-.5),rayLeft=19.5,halfStroke=1.5/2;
  assert.equal((rayLeft-halfStroke)-(lensRight+halfStroke),1);
 });
 check('Magneto: geometry and solid-fill rendering unchanged',()=>{
  assert.deepEqual(paths(sources.magneto),magnetPaths);assert.ok(!sources.magneto.includes('stroke='));
 });
 check('Magneto: each fill is exactly 8 RGB levels darker, with no opacity change',()=>{
  const colors=[...sources.magneto.matchAll(/fill="(#[\da-f]{6})"/g)].map(m=>m[1]);
  assert.deepEqual(colors,['#a57dbe','#cfc0d7']);assert.ok(!sources.magneto.includes('opacity'));
  for(const [i,before]of ['#ad85c6','#d7c8df'].entries())for(const p of [1,3,5])assert.equal(parseInt(before.slice(p,p+2),16)-parseInt(colors[i].slice(p,p+2),16),8);
 });
 return checks;
}
async function pluginIconAlignmentChecks(){
 const sources=Object.fromEntries(await Promise.all(ids.map(async id=>[id,await readFile(new URL('../plugins/'+id+'/icon.svg',import.meta.url),'utf8')])));
 const started=performance.now(),checks=validatePluginIconAlignment(sources);
 const mutants=[
  ['CFD stale position','cfd',s=>expectedCFD.reduce((v,p,i)=>v.replace(p,originalCFD[i]),s)],
  ['CFD scaled SVG','cfd',s=>s.replace('<path','<path transform="translate(2 0)"')],
  ['Optics stale height','optics',s=>s.replace(expectedLens,originalLens)],
  ['Optics closed gap','optics',s=>s.replaceAll('19.5','18')],
  ['Optics incoming rays changed','optics',s=>s.replace('M3 8H9','M4 8H9')],
  ['Magneto stale color','magneto',s=>s.replace('#a57dbe','#ad85c6')],
  ['Magneto altered shape','magneto',s=>s.replace('M8 9','M7 9')]
 ];
 for(const [name,id,mutate]of mutants){assert.throws(()=>validatePluginIconAlignment({...sources,[id]:mutate(sources[id])}));checks.push({name:'Reject mutant: '+name,pass:true});}
 const completedMs=performance.now()-started;assert.ok(completedMs<250,'Native icon source contracts and negative controls complete below 250ms');
 return {pass:true,checks,completedMs,hardwareGPUValidated:false,browserRasterValidated:false};
}
  return {validatePluginIconAlignment, pluginIconAlignmentChecks};
})();
export {validatePluginIconAlignment, pluginIconAlignmentChecks};

// Icon raster contract
const {iconIds, iconRasterReferences, deriveIconRasterExpectation, opticsIncomingComponent, opticsIncomingMutants, renderIconRasterVariants, decodeIconRasterVariants, shiftRaster, rasterDifference, alphaDifference, rasterBounds, iconRasterMutants, iconRasterContractCPUChecks} = (() => {
  // Independent main artwork references. Only tests import this file or its fixture.

const iconIds=['cfd','magneto','structural','optics','cut'];
const main='42f64a46d18f9a4a77c0c6e34ce92384b6d28fe0';
const pinned={cfd:'57a5604ce477e60f5cc60972db8c3a5d69cc9e4b3c60769e38bb5a9930488fd4',magneto:'e733e0b6b1c909f2d914e4a64c3555181cb4ec23e7e1f3631af0d074f0f44165',structural:'c12aedd9e3aefef5ceedbe390e47372efdf049ee7300dc8c623ca64d6d368069',optics:'0f08eab7388b8a2412d31b15ed161067940b23ffff693142df57224e582a1d29',cut:'c6af478ba10693b934d7604033fd7727611e2c3295bafe251e9085935fbed746'};
const hash=(data,kind='sha256')=>createHash(kind).update(data).digest('hex');
async function iconRasterReferences(){
 const fixture=JSON.parse(await readFile(new URL('fixtures/icon-main-42f64a46.json',import.meta.url),'utf8'));
 assert.equal(fixture.format,'frame-native-icon-main-reference-v1');assert.equal(fixture.baseCommit,main);assert.deepEqual(Object.keys(fixture.icons),iconIds);
 for(const id of iconIds){const row=fixture.icons[id],bytes=Buffer.from(row.svg);assert.equal(row.path,`plugins/${id}/icon.svg`);assert.equal(bytes.length,row.bytes);assert.equal(hash(bytes),pinned[id]);assert.equal(row.sha256,pinned[id]);assert.equal(hash(Buffer.concat([Buffer.from(`blob ${bytes.length}\0`),bytes]),'sha1'),row.gitBlob);}
 return fixture.icons;
}
function deriveIconRasterExpectation(id,reference){
 let svg=reference.svg;
 if(id==='cfd')return {svg,dx:2,dy:0,contract:'Every reference RGBA pixel translated exactly two native pixels right; no crop.'};
 if(id==='magneto'){
  let fills=0;svg=svg.replace(/fill="(#[a-f0-9]{6})"/g,(_match,color)=>{fills++;const rgb=[1,3,5].map(i=>parseInt(color.slice(i,i+2),16)-8);assert.ok(rgb.every(v=>v>=0));return 'fill="#'+rgb.map(v=>v.toString(16).padStart(2,'0')).join('')+'"';});assert.equal(fills,2);
  return {svg,dx:0,dy:0,contract:'Reference geometry/alpha unchanged; each fill channel reduced exactly eight RGB levels before rasterization.'};
 }
 if(id==='optics'){
  const lens=[...svg.matchAll(/<path d="([^"]+)"/g)][0][1];let coordinate=0;
  const shorter=lens.replace(/-?\d+(?:\.\d+)?/g,n=>String(coordinate++%2?16+(Number(n)-16)*22/24:Number(n)));assert.equal(coordinate,14);
  const outgoing='M18 8L29 16L18 24M18 16H29';assert.equal(svg.split(outgoing).length,2);
  svg=svg.replace(lens,shorter).replace(outgoing,'M19.5 8L29 16L19.5 24M19.5 16H29');
  return {svg,dx:0,dy:0,contract:'Reference lens Y mapped by 16+(y-16)*22/24; only outgoing starts move from x18 to x19.5.'};
 }
 assert.ok(id==='structural'||id==='cut');return {svg,dx:0,dy:0,contract:'Complete RGBA identical to pinned main artwork.'};
}
// Project the semantic incoming component, not a rectangular crop of composed pixels.
// Preserve the actual SVG/group/path attributes and every incoming coordinate.
function opticsIncomingComponent(svg){
 const paths=[...svg.matchAll(/<path\b[^>]*\/>/g)];assert.equal(paths.length,2,'Optics has the reviewed lens and ray paths');
 const attribute=paths[1][0].match(/\bd="([^"]+)"/);assert.ok(attribute,'Ray path has explicit geometry');
 const subpaths=attribute[1].match(/M[^M]*/g);assert.equal(subpaths?.length,5,'Three incoming and two outgoing subpaths');
 for(const d of subpaths.slice(0,3))assert.match(d,/^M-?\d+(?:\.\d+)?[ ,]+-?\d+(?:\.\d+)?H-?\d+(?:\.\d+)?$/,'Incoming rays remain horizontal absolute paths');
 const component=paths[1][0].replace(attribute[0],`d="${subpaths.slice(0,3).join('')}"`);
 return svg.replace(paths[0][0],'').replace(paths[1][0],component);
}
function opticsIncomingMutants(svg){
 const component=opticsIncomingComponent(svg);
 const changes=[['first ray coordinate','M3 8H9','M4 8H9'],['middle ray coordinate','M3 16H9','M4 16H9'],['last ray coordinate','M3 24H9','M4 24H9'],['stroke width','stroke-width="1.5"','stroke-width="1.25"'],['palette','#8fcbd6','#9fcbd6'],['round cap removed','stroke-linecap="round"','stroke-linecap="butt"']];
 const variants=changes.map(([name,before,after])=>{const mutated=svg.replace(before,after);assert.notEqual(mutated,svg,name+' must mutate full source');const projected=opticsIncomingComponent(mutated);assert.notEqual(projected,component,name+' must survive actual component extraction');return {name:'incoming '+name,svg:projected};});
 const missing=component.replace('M3 16H9','');assert.notEqual(missing,component);variants.push({name:'incoming middle ray missing',svg:missing});return variants;
}
// Playwright serializes this complete function into the browser. It has no
// outside dependencies. Every variant still gets its own decode/draw/readback.
async function renderIconRasterVariants({variants,dpr}){
 const started=performance.now(),rasters=[],size=32*dpr;let renderingMs=0,packingMs=0,transportedBytes=0;
 for(const {name,svg}of variants){
  const renderStarted=performance.now(),img=new Image();img.src='data:image/svg+xml;charset=utf-8,'+encodeURIComponent(svg);await img.decode();
  const c=document.createElement('canvas');c.width=c.height=size;const ctx=c.getContext('2d');ctx.scale(dpr,dpr);ctx.drawImage(img,0,0);
  const bytes=ctx.getImageData(0,0,c.width,c.height).data;renderingMs+=performance.now()-renderStarted;
  const packingStarted=performance.now();let binary='';for(let i=0;i<bytes.length;i+=8192)binary+=String.fromCharCode(...bytes.subarray(i,i+8192));
  rasters.push({name,rgbaBase64:btoa(binary)});transportedBytes+=bytes.length;packingMs+=performance.now()-packingStarted;
 }
 return {rasters,renderedImages:rasters.length,transportedBytes,renderingMs,packingMs,browserCompletedMs:performance.now()-started};
}
function decodeIconRasterVariants(result,variants,size){
 assert.equal(result.renderedImages,variants.length);assert.equal(result.rasters.length,variants.length);assert.equal(result.transportedBytes,variants.length*size*size*4);
 return result.rasters.map((row,i)=>{assert.equal(row.name,variants[i].name,'Raster order/name retained');assert.equal(typeof row.rgbaBase64,'string');const pixels=Buffer.from(row.rgbaBase64,'base64');assert.equal(pixels.length,size*size*4,'Complete RGBA byte payload');assert.equal(pixels.toString('base64'),row.rgbaBase64,'Canonical lossless raster transport');return {name:row.name,pixels};});
}
function shiftRaster(data,width,height,dx=0,dy=0){
 assert.equal(data.length,width*height*4);assert.ok([width,height,dx,dy].every(Number.isInteger));const pixels=new Uint8Array(data.length);let clippedAlpha=0;
 for(let y=0;y<height;y++)for(let x=0;x<width;x++){const from=(y*width+x)*4,xx=x+dx,yy=y+dy;if(xx<0||yy<0||xx>=width||yy>=height){clippedAlpha+=data[from+3];continue;}const to=(yy*width+xx)*4;for(let k=0;k<4;k++)pixels[to+k]=data[from+k];}
 return {pixels,clippedAlpha};
}
function rasterDifference(actual,expected){
 assert.equal(actual.length,expected.length);let differentChannels=0,maxDelta=0,firstChannel=-1;
 for(let i=0;i<actual.length;i++)if(actual[i]!==expected[i]){differentChannels++;maxDelta=Math.max(maxDelta,Math.abs(actual[i]-expected[i]));if(firstChannel<0)firstChannel=i;}
 return {equal:differentChannels===0,differentChannels,maxDelta,firstChannel};
}
function alphaDifference(actual,expected){assert.equal(actual.length,expected.length);let count=0;for(let i=3;i<actual.length;i+=4)if(actual[i]!==expected[i])count++;return count;}
function rasterBounds(data,width,height){let x0=width,y0=height,x1=-1,y1=-1;for(let y=0;y<height;y++)for(let x=0;x<width;x++)if(data[(y*width+x)*4+3]){x0=Math.min(x0,x);y0=Math.min(y0,y);x1=Math.max(x1,x);y1=Math.max(y1,y);}return [x0,y0,x1,y1];}
const translated=(svg,x,y)=>svg.replace(/(<svg\b[^>]*>)/,'$1<g transform="translate('+x+' '+y+')">').replace('</svg>','</g></svg>');
function iconRasterMutants(id,candidate,reference){
 const mutate=(name,svg)=>{assert.notEqual(svg,candidate,name+' must actually mutate SVG');return {name,svg};};
 if(id==='cfd')return [mutate('stale horizontal position',reference.svg),mutate('one-pixel rather than two-pixel shift',translated(candidate,-1,0)),mutate('three-pixel rather than two-pixel shift',translated(candidate,1,0)),mutate('vertical displacement',translated(candidate,0,1)),mutate('changed geometry',candidate.replace('M18.5 15.5v11','M18.5 15.5v10')),mutate('changed stroke width',candidate.replace('stroke-width="1.5"','stroke-width="1.25"')),mutate('changed palette',candidate.replace('#73adc7','#83adc7'))];
 if(id==='optics'){
  const oldLens=[...reference.svg.matchAll(/<path d="([^"]+)"/g)][0][1],newLens=[...candidate.matchAll(/<path d="([^"]+)"/g)][0][1];
  return [mutate('old lens height',candidate.replace(newLens,oldLens)),mutate('closed outgoing gap',candidate.replaceAll('19.5','18')),mutate('changed incoming ray',candidate.replace('M3 8H9','M4 8H9'))];
 }
 if(id==='magneto')return [mutate('old palette',reference.svg),mutate('changed alpha geometry',candidate.replace('M8 9','M7 9'))];
 if(id==='structural')return [mutate('changed frame geometry',candidate.replace('h17v15','h16v15'))];
 assert.equal(id,'cut');return [mutate('changed native stroke',candidate.replace('stroke-width="1.5"','stroke-width="1.25"'))];
}
async function iconRasterContractCPUChecks(){
 const started=performance.now(),references=await iconRasterReferences(),checks=[];const check=(name,fn)=>{fn();checks.push({name,pass:true});};
 check('Five predecessor SVGs bind to exact main bytes and Git blobs',()=>assert.equal(Object.keys(references).length,5));
 const expected=Object.fromEntries(iconIds.map(id=>[id,deriveIconRasterExpectation(id,references[id])]));
 check('CFD expectation preserves original SVG, with only exact native x+2 raster translation',()=>{assert.equal(expected.cfd.svg,references.cfd.svg);assert.equal(expected.cfd.dx,2);assert.equal(expected.cfd.dy,0);});
 check('Unchanged Structural and Cut references remain exact',()=>{for(const id of ['structural','cut'])assert.equal(expected[id].svg,references[id].svg);});
 check('Magneto independent reference recoloring retains every other source byte',()=>{assert.equal(expected.magneto.svg.replace('#a57dbe','#ad85c6').replace('#cfc0d7','#d7c8df'),references.magneto.svg);});
 check('Optics independent coordinate rule gives centered 22px lens and untouched incoming rays',()=>{assert.ok(expected.optics.svg.includes('M14 5C10 10.5 10 21.5 14 27C18 21.5 18 10.5 14 5Z'));assert.ok(expected.optics.svg.includes('M3 8H9M3 16H9M3 24H9M19.5 8L29 16L19.5 24M19.5 16H29'));});
 const incoming=opticsIncomingComponent(references.optics.svg);
 check('Optics semantic incoming projection preserves exact main bytes across independent lens/outgoing edits',()=>assert.equal(opticsIncomingComponent(expected.optics.svg),incoming));
 check('Optics incoming projection preserves original inherited group and path attributes',()=>{const custom=references.optics.svg.replace('stroke-width="1.5"','stroke-width="1.25"').replace('<path d="M3 8H9','<path opacity="0.5" d="M3 8H9');const projected=opticsIncomingComponent(custom);assert.ok(projected.includes('stroke-width="1.25"'));assert.ok(projected.includes('opacity="0.5"'));assert.notEqual(projected,incoming);});
 for(const ray of ['M3 8H9','M3 16H9','M3 24H9'])check('Optics incoming projection retains actual '+ray+' mutation',()=>assert.notEqual(opticsIncomingComponent(references.optics.svg.replace(ray,ray.replace('M3','M4'))),incoming));
 check('Optics incoming projection rejects missing subpath instead of silently restoring it',()=>assert.throws(()=>opticsIncomingComponent(references.optics.svg.replace('M3 16H9',''))));
 check('All seven incoming component negative controls actually change source',()=>assert.equal(opticsIncomingMutants(references.optics.svg).length,7));
 for(const dpr of testDprs){
  const n=32*dpr,seed=new Uint8Array(n*n*4);for(const [x,y,c]of [[3*dpr,4*dpr,[73,173,199,255]],[7*dpr,21*dpr,[74,173,198,17]]])for(let k=0;k<4;k++)seed[(y*n+x)*4+k]=c[k];
  const target=shiftRaster(seed,n,n,2*dpr,0);check('Exact native integer RGBA translation at DPR'+dpr,()=>{assert.equal(target.clippedAlpha,0);assert.ok(rasterDifference(target.pixels,shiftRaster(seed,n,n,2*dpr,0).pixels).equal);assert.deepEqual(rasterBounds(target.pixels,n,n),[5*dpr,4*dpr,9*dpr,21*dpr]);});
  for(const [name,dx,dy]of [['stale',0,0],['x+1',dpr,0],['x+3',3*dpr,0],['y+1',2*dpr,dpr]])check('Reject raster '+name+' mutant DPR'+dpr,()=>assert.ok(!rasterDifference(target.pixels,shiftRaster(seed,n,n,dx,dy).pixels).equal));
  for(const channel of [0,1,2,3]){const mutant=Uint8Array.from(target.pixels);mutant[(4*dpr*n+5*dpr)*4+channel]--;check('Reject changed RGBA channel '+channel+' DPR'+dpr,()=>assert.ok(!rasterDifference(mutant,target.pixels).equal));}
  check('Reject clipping instead of silent reference loss DPR'+dpr,()=>assert.ok(shiftRaster(seed,n,n,n,0).clippedAlpha>0));
 }
 for(const dpr of testDprs){
  const size=32*dpr,variants=Array.from({length:33},(_,i)=>({name:'variant-'+i,svg:'<svg data-fixture="'+i+'"/>'})),payloads=variants.map((_,j)=>Uint8ClampedArray.from({length:size*size*4},(_v,i)=>(i*73+j*29)&255));
  let decodes=0,draws=0,reads=0,scales=0,canvases=0;
  const fake={performance,btoa,Image:class{async decode(){decodes++;}},document:{createElement(tag){assert.equal(tag,'canvas');canvases++;return {getContext(type){assert.equal(type,'2d');return {scale(x,y){assert.equal(x,dpr);assert.equal(y,dpr);scales++;},drawImage(){draws++;},getImageData(x,y,w,h){assert.equal(x,0);assert.equal(y,0);assert.equal(w,size);assert.equal(h,size);return {data:payloads[reads++]};}};}};}}};
  const execute=runInNewContext('('+renderIconRasterVariants.toString()+')',fake),packed=await execute({variants,dpr}),decoded=decodeIconRasterVariants(packed,variants,size);
  check('All 33 independent decode/draw/readbacks survive exact packed transport DPR'+dpr,()=>{assert.deepEqual([decodes,draws,reads,scales,canvases],[33,33,33,33,33]);for(let i=0;i<33;i++)assert.ok(Buffer.from(payloads[i]).equals(decoded[i].pixels));assert.equal(packed.transportedBytes,33*size*size*4);});
  check('Reject truncated raster transport DPR'+dpr,()=>{const bad=structuredClone(packed);bad.rasters[0].rgbaBase64=Buffer.from(payloads[0].subarray(1)).toString('base64');assert.throws(()=>decodeIconRasterVariants(bad,variants,size));});
  check('Reject noncanonical raster transport DPR'+dpr,()=>{const bad=structuredClone(packed);bad.rasters[0].rgbaBase64+=' ';assert.throws(()=>decodeIconRasterVariants(bad,variants,size));});
  check('Reject omitted or reordered raster DPR'+dpr,()=>{const bad=structuredClone(packed);bad.rasters.reverse();assert.throws(()=>decodeIconRasterVariants(bad,variants,size));bad.rasters.pop();assert.throws(()=>decodeIconRasterVariants(bad,variants,size));});
  check('Changed transported RGBA byte still fails the exact raster comparator DPR'+dpr,()=>{const bad=structuredClone(packed),bytes=Buffer.from(bad.rasters[0].rgbaBase64,'base64');bytes[0]^=1;bad.rasters[0].rgbaBase64=bytes.toString('base64');assert.ok(!rasterDifference(decodeIconRasterVariants(bad,variants,size)[0].pixels,decoded[0].pixels).equal);});
 }
 const completedMs=performance.now()-started;assert.ok(completedMs<250,'Independent raster reference/negative CPU contracts finish below 250ms');return {pass:true,checks,completedMs,browserRasterValidated:false,hardwareGPUValidated:false};
}
  return {iconIds, iconRasterReferences, deriveIconRasterExpectation, opticsIncomingComponent, opticsIncomingMutants, renderIconRasterVariants, decodeIconRasterVariants, shiftRaster, rasterDifference, alphaDifference, rasterBounds, iconRasterMutants, iconRasterContractCPUChecks};
})();
export {iconIds, iconRasterReferences, deriveIconRasterExpectation, opticsIncomingComponent, opticsIncomingMutants, renderIconRasterVariants, decodeIconRasterVariants, shiftRaster, rasterDifference, alphaDifference, rasterBounds, iconRasterMutants, iconRasterContractCPUChecks};

export const pluginsCoreCpuStages = [
  {id: "pluginNavigationCPU", run: pluginNavigationChecks},
  {id: "pluginPanelCPU", run: () => pluginPanelChecks()},
  {id: "pluginOverlayRefresh", run: async () => { const [src, atomic] = await Promise.all([readFile(new URL('../index.html', import.meta.url), 'utf8'), readFile(new URL('../plugins/atomic/plugin.js', import.meta.url), 'utf8')]); const checks = pluginOverlayRefreshChecks(src, atomic); const neg = pluginOverlayRefreshNegatives(src, atomic); return {pass: true, checks, negativeControls: neg}; }},
  {id: "pluginReferences", run: pluginReferenceChecks},
  {id: "pluginTagFields", run: pluginTagFieldsChecks},
  {id: "authoringStampCPU", run: authoringStampCPUChecks},
  {id: "simd", run: simdChecks},
  {id: "pluginIconAlignmentCPU", run: pluginIconAlignmentChecks, requireExtraPlugins: true},
  {id: "iconRasterContractCPU", run: iconRasterContractCPUChecks, requireExtraPlugins: true},
  {id: "atomicMaterialReadinessCPU", run: () => atomicMaterialReadinessChecks()},
  {id: "atomicDisplayBoundsCPU", run: () => atomicDisplayBoundsChecks()},
];

export const pluginsCoreCpuChecks = (options = {}) => runCPUSuite("plugins-core-cpu", pluginsCoreCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("plugins-core-cpu", pluginsCoreCpuStages, {cli: true, reportFile: "plugins-core-cpu.json"}));
}
