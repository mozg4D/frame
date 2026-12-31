// The raw pipe must expose structured results. Do not let a harness silently
// turn an old success message into a passing command contract.
import assert from 'node:assert/strict';
import {documentHierarchy,parentAssignment,absolutePosition,objectSelection,groupInspection,groupReplies,hierarchyReplay,
  historyFifo,hierarchyPrecision,historyReplies,positionRedo,emptySelectionScope,parentReplayAdmission,
  parentHistoryBytes,instanceHistoryBytes,parentTransaction,selectionAdmission,lifetimeAdmission,groupLifetime,groupHistoryBytes,
  nestedCreation,targetCreation,targetLinks,targetReplies,targetDependencies,targetDeletion,cameraHorizon,cameraDependencies,cameraTransfers,animatedHierarchy,navigationHits,targetOrigin,pointProjection,solidPlacement,groupCreationScope,groupBranchScope,groupAnchorReplay,groupPayloadReplay,groupKindConflict,
  transientPosition,positionAdmission,positionLiveReplay,historyBoundary,historyInverseBoundary,historyOrderConflict} from './document-hierarchy.mjs';
import {launch,ready} from '../tools/browser.mjs';
import {connectNativeBridge,repoRoot,option} from './native-test-harness.mjs';
import {resolve} from 'node:path';
import {mkdir,readFile,writeFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';

async function structuredInputs(host,call,other) {
  await call('scene.new');
  const history=action=>call('edit.history',{action});
  const params={h:17.25,s:32,l:68,rough:27.125,ior:1.75,sssRadius:16,opac:3};
  const {uid}=await call('material.create',{name:'Red\n"17"',params});
  const inspect=async()=>(await call('scene.inspect')).materials.find(m=>m.uid===uid);
  const check=async()=>{
    const saved=await inspect();
    assert.equal(saved.name,'Red\n"17"');
    for(const [key,value] of Object.entries(params)) assert.equal(saved[key],value,host+' material '+key);
  };
  await check();
  await history('undo');
  assert.equal(await inspect(),undefined);
  await assert.rejects(call('material.create',{params:{rough:-1}}));
  await history('redo');
  await check();

  const {hash:id}=await call('scene.create',{type:'square',name:'Typed cage'});
  await call('scene.convert',{id});
  const colliders=[{type:'sphere',center:[9,-13,250],radius:0.000125},
                   {type:'capsule',a:[0,100,0],b:[20,51,100],radius:2.5}];
  const read=async()=>(await call('physics.inspect',{id})).config.colliders;
  await call('physics.configure',{id,enabled:true,colliders});
  assert.deepEqual(await read(),colliders,host+' collider inputs');
  await call('physics.configure',{id,damping:.1});
  assert.deepEqual(await read(),colliders,host+' omitted collider list');
  await call('physics.configure',{id,colliders:[]});
  assert.deepEqual(await read(),[]);
  await history('undo');
  assert.deepEqual(await read(),colliders);
  await assert.rejects(call('physics.configure',{id,colliders:[{...colliders[0],radius:0}]}));
  await history('redo');
  assert.deepEqual(await read(),[]);
  await history('undo');
  assert.deepEqual(await read(),colliders);
  // Reopen locally before crossing hosts, then save back through the peer.
  for (const [source,target] of [[call,call],[call,other],[other,call]]) {
    const {base64}=await source('scene.export',{format:'hash',includeData:true});
    await target('scene.open',{name:'typed-inputs.hash',base64});
    assert.deepEqual((await target('physics.inspect',{id})).config.colliders,colliders,
      host+' collider precision after '+(source===target?'local':'cross-host')+' HASH');
  }
  await call('physics.configure',{id,colliders:[]});
  assert.deepEqual(await read(),[]);
  await history('undo');
  assert.deepEqual(await read(),colliders,host+' collider precision after reopen and Undo');
  await history('redo');
  assert.deepEqual(await read(),[]);
  console.log('PASS typed material and physics arguments, invalid edits, replay and cross-HASH',host);
}

const executable=resolve(repoRoot,option('binary','Frame.exe'));
const session=await launch({headless:true});
let desktop;
const missing='ffffffffffffffffffffffffffffffff';
const lift=(...ids)=>({name:'scene.ungroup',args:{ids}});
const ref=$ref=>({$ref});
const make={name:'scene.create',args:{type:'group',name:'Created'},as:'made'};
const invalid=[
  {},{commands:[]},{commands:[make],atomic:true,continueOnError:true},
  {commands:[make],continueOnError:1},{commands:[make],atomic:'yes'},
  {commands:[make,{tool:'scene.ungroup'}]},{commands:[make,{...lift(),extra:true}]},
  {commands:[make,make]},{commands:[{...make,as:''}]},{commands:[{...make,as:'0'}]},
  {commands:[make,{name:'api.batch',args:{commands:[make]}}]},
  {commands:[make,{name:'collab.participants'}]},{commands:[make,{name:'scene.file.wait',args:{after:0}}]},
  {commands:[make,{name:'scene.new'}],atomic:true},
  {commands:[make,lift(ref('made.hash'),7)]},{commands:[make,lift({$ref:'made.hash',extra:1})]},
  {commands:[make,lift(ref(1))]},{commands:[make,lift(ref('made..hash'))]},
  {commands:[make,lift(ref('00.hash'))]},{commands:[make,lift(ref('missing.hash'))]},
  {commands:[make,lift(ref('1.hash'))]},{commands:[make,lift(ref('later.hash')),{...make,as:'later'}]},
  {commands:[make,{name:'scene.ungroup',args:ref('made')}]},
  {commands:[make,{name:'scene.duplicate',args:{ids:[ref('made.hash'),1]}}]},
  {commands:[make,{name:'scene.create',args:{type:'group',parent:ref('missing.hash')}}]}
];
async function mixedHistory(host,call){
  const act=action=>call('edit.history',{action});
  const read=()=>call('scene.inspect');
  await call('scene.new');
  const {hash}=await call('mesh.create',{vertices:[0,0,0,2,0,0,0,2,0],indices:[0,1,2]});
  await act('clear');
  await call('mesh.edit',{id:hash,op:'addPoint',edge:'0:1',t:.19});
  await call('scene.select',{mode:'object',ids:[hash]});
  await call('scene.create',{type:'group',name:'Frame'});
  const saved=await act('status');
  assert.equal(saved.undoDepth,2);
  assert.equal((await act('undo')).changed,true);
  const before=await read();
  assert.equal(before.objects.length,1);
  assert.equal(before.objects[0].mesh.vertices,4);
  const held=await act('status');
  assert.deepEqual([held.undoDepth,held.redoDepth],[1,1]);
  assert.ok(held.historyBytes>0);
  const cleared=await act('clear');
  assert.deepEqual([cleared.undoDepth,cleared.redoDepth,cleared.historyBytes],[0,0,0]);
  for(const action of ['undo','redo']){
    const result=await act(action);
    assert.equal(result.changed,false);
    assert.deepEqual(result.objects,before.selection.objects);
  }
  const after=await read();
  assert.deepEqual(after.objects,before.objects);
  await call('mesh.edit',{id:hash,op:'addPoint',face:0,barycentric:[.2,.3,.5]});
  assert.equal((await read()).objects[0].mesh.vertices,5);
  assert.equal((await act('undo')).changed,true);
  assert.equal((await read()).objects[0].mesh.vertices,4);
  assert.equal((await act('redo')).changed,true);
  assert.equal((await read()).objects[0].mesh.vertices,5);
  console.log('PASS',host,'mixed history release, live mesh and new Undo branch');
}

async function selectionInputs(host,call,raw) {
  await call('scene.new');
  const {hash}=await call('mesh.create',{vertices:[0,0,0,2,0,0,0,2,0],indices:[0,1,2]});
  const ids=[hash];
  const many=await call('scene.select',{ids:Array(10001).fill(hash)});
  assert.deepEqual(many.objects,ids);
  assert.equal(many.primary,hash);
  assert.equal(many.count,1);
  for(const args of [{mode:'vertex',components:[0]},{mode:'vertex',components:[]},{mode:'object'}]){
    await call('scene.select',{ids,...args});
    const {selection}=await call('scene.inspect');
    assert.equal(selection.mode,args.mode);
    assert.deepEqual(selection.objects,ids);
  }
  for(const value of [{mode:'unknown'},{components:[false]},{ids:[null]}]){
    const reply=await raw('api.batch',{commands:[
      {name:'scene.select',args:{ids:[]}},
      {name:'scene.select',args:{ids,...value}}
    ]});
    assert.equal(reply.code,'INVALID_ARGUMENT');
    assert.equal((await call('scene.inspect')).selection.primary,hash);
  }
  console.log('PASS',host,'selection preflight, 10001 duplicate IDs, vertex owner and object mode');
}

async function probe(host,call,raw) {
  const inspect=()=>call('scene.inspect');
  const create=async (name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const batch=args=>raw('api.batch',args);
  const undo=()=>call('edit.history',{action:'undo'});
  const redo=()=>call('edit.history',{action:'redo'});
  const ungroup=ids=>raw('scene.ungroup',{ids});
  const state=async()=>{
    const {objects,selection}=await inspect();
    return {objects:objects.map(o=>[o.hash,o.parent,o.worldMatrix]),selection:selection.objects};
  };
  await call('scene.new');
  const group=await create('Parent'),child=await create('Child',group),next=await create('Next',group);
  await call('transform.set',{ids:[group],channel:'position',axis:0,value:42.25,coordinates:'world'});
  const before=await state();
  const order=before.objects.filter(o=>o[1]===group).map(o=>o[0]);
  assert.deepEqual(order,[next,child]);
  assert.deepEqual(await ungroup([group,missing]),{ok:false,code:'NOT_FOUND',message:'Object not found: '+missing});
  const bad=[];
  for (const args of [{ids:[]},{ids:[1]},{ids:'abc'},{ids:[null]},{id:group}]) {
    const error=await raw('scene.ungroup',args);
    assert.equal(error.code,'INVALID_ARGUMENT',JSON.stringify(error));
    bad.push(error.message);
  }
  assert.deepEqual(await state(),before);
  const result=await ungroup([group,group]);
  assert.ok(result.ok && Array.isArray(result.result?.objects),JSON.stringify(result));
  assert.deepEqual(result.result.objects.map(o=>o.hash),order);
  for (const obj of result.result.objects) {
    assert.equal(obj.parent,null);
    assert.equal(obj.selected,true);
    assert.equal(obj.type,'group');
    assert.equal(obj.worldMatrix[12],42.25);
    assert.equal(obj.matrix[9],42.25);
  }
  const after=await state();
  assert.deepEqual(after.selection,order);
  await undo();
  assert.deepEqual(await state(),before);
  for(const args of [{inputs:[child]},{parent:missing}]){
    const rejected=await raw('scene.create',{type:'target',...args});
    assert.equal(rejected.ok,false,JSON.stringify(rejected));
    assert.deepEqual(await state(),before,host+' invalid Target setup');
  }
  for(const args of invalid) {
    const rejected=await batch(args);
    assert.equal(rejected.code,'INVALID_ARGUMENT',JSON.stringify({args,rejected}));
    assert.deepEqual(rejected.results??[],[]);
  }
  assert.deepEqual(await state(),before);
  await redo();
  assert.deepEqual(await state(),after,'Rejected batch destroyed Redo');
  console.log('PASS',host,'direct results, order, 42.25 mm, errors and',invalid.length,'preflight rejections before mutation');
  await call('scene.new');
  for (const path of ['made.hash','0.hash']) {
    const receipt=await batch({atomic:true,commands:[make,lift(ref(path))]});
    assert.equal(receipt.ok,true,JSON.stringify(receipt));
    assert.equal(receipt.completed,2);
    assert.equal(receipt.results[0].name,'scene.create');
    assert.match(receipt.results[0].result.hash,/^[0-9a-f]{32}$/);
    assert.deepEqual(receipt.results[1],{index:1,name:'scene.ungroup',ok:true,result:{objects:[]}});
    assert.equal((await inspect()).objects.length,0);
  }
  const a=await create('A'),b=await create('B',a),c=await create('C',b);
  const initial=await state();
  for(const name of ['scene.group','scene.duplicate'])for(const args of [{},{ids:[]},{ids:['bad',1]},{ids:[a],parent:b}]) {
    const error=await raw(name,args);
    assert.equal(error.code,'INVALID_ARGUMENT',JSON.stringify(error));
  }
  for(const name of ['scene.group','scene.duplicate'])
    assert.equal((await raw(name,{ids:[b,missing]})).code,'NOT_FOUND');
  assert.deepEqual(await state(),initial);
  const wrap={name:'scene.group',args:{ids:[c,b,b]},as:'wrapped'};
  const rollback=await batch({atomic:true,commands:[wrap,lift(missing)]});
  assert.equal(rollback.rolledBack,true,JSON.stringify(rollback));
  assert.equal(rollback.failedIndex,1);
  assert.deepEqual(await state(),initial);
  const wrapped=await batch({atomic:true,commands:[wrap,lift(ref('wrapped.hash'))]});
  assert.equal(wrapped.completed,2,JSON.stringify(wrapped));
  assert.equal(wrapped.results[0].result.parent,a);
  assert.deepEqual(wrapped.results[1].result.objects.map(o=>o.hash),[b]);
  assert.deepEqual((await state()).selection,[b]);
  await undo();
  assert.deepEqual(await state(),initial);
  console.log('PASS',host,'Group validation, duplicate and covered roots, result reference and rollback');
  const chained=await batch({atomic:true,commands:[{...lift(a),as:'promoted'},lift(ref('promoted.objects.0.hash'))]});
  assert.equal(chained.completed,2,JSON.stringify(chained));
  assert.equal(chained.results[0].result.objects[0].hash,b);
  assert.equal(chained.results[1].result.objects[0].hash,c);
  await undo();
  assert.deepEqual(await state(),initial);
  const roll=await batch({atomic:true,commands:[lift(a),lift(missing)]});
  assert.equal(roll.failedIndex,1);
  assert.equal(roll.completed,0);
  assert.equal(roll.rolledBack,true);
  assert.deepEqual(await state(),initial);
  await redo();
  assert.deepEqual((await state()).selection,[c]);
  await undo();
  for(const keep of [false,true]) {
    const receipt=await batch({continueOnError:keep,commands:[lift(a),lift(missing),lift(b)]});
    assert.equal(receipt.ok,false);
    assert.equal(receipt.completed,keep?2:1);
    assert.equal(receipt.results.length,keep?3:2);
    assert.deepEqual(receipt.results[1],{name:'scene.ungroup',index:1,ok:false,
      error:{code:'NOT_FOUND',message:'Object not found: '+missing}});
    assert.deepEqual((await state()).selection,[keep?c:b]);
    if (keep) await undo();
    await undo();
    assert.deepEqual(await state(),initial);
  }
  const earlier=await batch({continueOnError:true,commands:[
    {...lift(missing),as:'failed'},lift(ref('failed.objects.0.hash')),lift(a)]});
  assert.equal(earlier.completed,1);
  assert.deepEqual(earlier.results[1].error,{code:'INVALID_ARGUMENT',message:'Unknown batch result: failed'});
  await undo();
  assert.deepEqual(await state(),initial);
  const [first,second,last]=await Promise.all([ungroup([a]),ungroup([a]),ungroup([b])]);
  assert.equal(first.result.objects[0].hash,b);
  assert.equal(second.code,'NOT_FOUND');
  assert.equal(last.result.objects[0].hash,c);
  await undo();
  await undo();
  assert.deepEqual(await state(),initial);
  console.log('PASS',host,'chained references, partial completion, continuation, rollback, FIFO and direct retry');
  const client=(await call('collab.join',{name:'Contract test'})).participant.id;
  const request={session:client,requestId:'ungroup-once',name:'scene.ungroup',args:{ids:[a]}};
  const apply=await call('collab.run',request),again=await call('collab.run',request);
  assert.equal(apply.state,'complete',JSON.stringify(apply));
  assert.deepEqual(again.result,apply.result);
  assert.equal(apply.result.objects?.[0]?.hash,b,JSON.stringify(apply));
  await undo();
  assert.deepEqual(await state(),initial);
  const partial=await call('collab.run',{session:client,requestId:'partial',name:'api.batch',
    args:{commands:[lift(missing),lift(a)]}});
  assert.equal(partial.state,'complete',JSON.stringify(partial));
  assert.equal(partial.result.ok,false);
  assert.equal(partial.result.completed,0);
  assert.deepEqual(await state(),initial);
  const refused=await call('collab.run',{...request,requestId:'unknown',args:{ids:[missing]}});
  assert.equal(refused.state,'failed');
  assert.equal(refused.error.code,'NOT_FOUND');
  console.log('PASS',host,'attributed retry and failed batch receipt');

  await call('scene.new');
  const solid=async name=>(await call('scene.create',{type:'cube',name})).hash;
  const one=await solid('One'),two=await solid('Two'),three=await solid('Three');
  const inputs=[two,three,one];
  await call('scene.select',{ids:inputs});
  const prior=await state();
  assert.deepEqual(prior.objects.map(o=>o[0]),[three,two,one]);
  assert.deepEqual(prior.selection,[three,two,one]);
  const owner=await call('scene.create',{type:'cloner',inputs,params:{type:'radial',count:3}});
  const assembled=await state();
  assert.deepEqual(assembled.objects.map(([id,parent])=>[id,parent]),
    [[owner.hash,null],...inputs.map(id=>[id,owner.hash])]);
  await undo();
  assert.deepEqual(await state(),prior);
  await redo();
  assert.deepEqual(await state(),assembled);
  await undo();
  await call('scene.select',{ids:[one]});
  const single=await state();
  assert.deepEqual(single.selection,[one]);
  const againOwner=await call('scene.create',{type:'cloner',inputs,params:{type:'radial',count:3}});
  assert.deepEqual((await state()).objects.map(([id,parent])=>[id,parent]),
    [[againOwner.hash,null],...inputs.map(id=>[id,againOwner.hash])]);
  await undo();
  assert.deepEqual(await state(),single);
  console.log('PASS',host,'explicit generator input order and one history step');
  return {bad,preflight:invalid.length,ordered:true,retry:true,fifo:true,atomic:true};
}
try {
  const {page}=session;
  await ready(page);
  const adapter=await page.evaluate(()=>[frameEngine.renderer.device.adapterInfo.vendor,
    frameEngine.renderer.device.adapterInfo.isFallbackAdapter,devicePixelRatio]);
  assert.ok(adapter[0] && !adapter[1] && adapter[2]===1);
  let dx12;
  desktop=await connectNativeBridge({executable,mode:'desktop',onDiagnostic:s=>{if(s.includes('[DX12] Adapter:'))dx12=s;}});
  assert.ok(dx12 && !/warp|software/i.test(dx12));
  const web=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const rawWeb=(name,args)=>page.evaluate(async ([n,a])=>{
    try {const result=await frameAI.call(n,a);return n==='api.batch'?result:{ok:true,result};}
    catch({code,message}){return {ok:false,code,message};}
  },[name,args]);
  const rawDesktop=(tool,args)=>desktop.request({op:'call',tool,args});
  const nested=await desktop.request({op:'getSchema',tool:'scene.inspect',probe:{op:'quit'}});
  assert.ok(nested.inputSchema,'Only a top-level quit may close the pipe');
  const tools=await page.evaluate(()=>frameAI.listTools());
  const descriptors=['scene.ungroup','scene.group','scene.duplicate','scene.select','scene.inspect','edit.history','api.batch'];
  for(const name of descriptors) {
    const a=tools.find(t=>t.name===name),b=desktop.listTools().find(t=>t.name===name);
    assert.deepEqual(b.inputSchema,a.inputSchema);
    assert.equal(b.description,a.description);
    assert.equal(b.annotations.readOnlyHint,a.annotations.readOnlyHint);
    assert.deepEqual((await desktop.request({op:'getSchema',tool:name})).inputSchema,a.inputSchema);
  }
  console.log('PASS descriptors',adapter,dx12);
  const nativeTools=new Map(desktop.listTools().map(t=>[t.name,t]));
  assert.equal(tools.length,153);
  assert.deepEqual([...nativeTools.keys()].sort(),tools.map(t=>t.name).sort());
  for(const {name,description,inputSchema,annotations} of tools){
    const desktopTool=nativeTools.get(name);
    assert.equal(desktopTool.description,description,name+' description');
    assert.deepEqual(desktopTool.inputSchema,inputSchema,name+' public arguments');
    const found=await desktop.request({op:'getSchema',tool:name});
    assert.deepEqual(found.inputSchema,inputSchema,name+' schema lookup');
    assert.deepEqual(found.params,desktopTool.params,name+' bindings');
    assert.deepEqual(found.params.map(p=>p.name).sort(),Object.keys(inputSchema.properties||{}).sort(),name+' properties');
    assert.deepEqual(found.params.filter(p=>p.required).map(p=>p.name).sort(),[...(inputSchema.required||[])].sort(),name+' required');
    assert.equal(desktopTool.annotations.readOnlyHint,annotations.readOnlyHint,name+' read only');
    const invalid={unknownField:true};
    const webError=await rawWeb(name,invalid),nativeError=await rawDesktop(name,invalid);
    for(const err of [webError,nativeError]){
      assert.equal(err.ok,false,name+' admitted an unknown argument');
      assert.equal(err.code,'INVALID_ARGUMENT',name+' '+err.message);
    }
    assert.equal(nativeError.message,webError.message,name);
  }
  console.log('PASS portable public schemas, access policy and invalid calls',tools.length);
  await structuredInputs('PWA',web,desktop.call);
  await structuredInputs('EXE',desktop.call,web);
  await web('scene.new');
  const part=await web('scene.create',{type:'bolt'});
  const paint=await web('material.create',{name:'Steel',params:{rough:25}});
  await web('material.assign',{id:part.hash,material:paint.uid});
  await web('scene.select',{ids:[part.hash]});
  const detached=await page.evaluate(async ([id,uid])=>{
    const read=async()=>{
      const r=await frameAI.call('scene.inspect');
      return [r.objects.find(o=>o.hash===id),r.selection,r.materials.find(m=>m.uid===uid),r.view];
    };
    const [obj,selection,mat,view]=await read();
    const expected=structuredClone([obj,selection,mat,view]);
    obj.params.type='changed';obj.bounds.min[0]=NaN;obj.matrix[0]=NaN;obj.tags[0].uid='changed';
    selection.bounds.min[1]=NaN;selection.objects.length=0;mat.rough=0;view.camera[0]=NaN;
    return {expected,actual:await read()};
  },[part.hash,paint.uid]);
  assert.deepEqual(detached.actual,detached.expected,'Inspection replies own their shape, material, bounds and selection data');
  const ownership=await page.evaluate(async()=>{
    const clone=globalThis.structuredClone;
    let copies=0;
    try{
      globalThis.structuredClone=function(value,...rest){
        if(value?.results?.[0]?.result?.objects)copies++;
        return clone(value,...rest);
      };
      const command={name:'scene.inspect'};
      const {results}=await frameAI.call('api.batch',{commands:[command,command]});
      const first=results[0].result.objects[0],expected=first.params.type;
      first.params.type='Detached';
      first.tags[0].uid='Detached';
      const independent=other=>other.params.type===expected&&other.tags[0].uid!=='Detached';
      return {copies,sibling:independent(results[1].result.objects[0]),
        live:independent((await frameAI.call('scene.inspect')).objects[0])};
    }finally{globalThis.structuredClone=clone;}
  });
  assert.deepEqual(ownership,{copies:0,sibling:true,live:true});
  for(const [host,call,raw] of [['PWA',web,rawWeb],['EXE',desktop.call,rawDesktop]]){
    await call('scene.new');
    const {hash}=await call('scene.create',{type:'group',name:'Original'});
    await call('edit.history',{action:'clear'});
    await call('scene.update',{id:hash,name:'After'});
    await call('edit.history',{action:'undo'});
    const state=async()=>{
      const {selection,objects}=await call('scene.inspect');
      return {selection:selection.objects,names:objects.map(o=>o.name),history:await call('edit.history',{action:'status'})};
    };
    const start=await state();
    assert.deepEqual(start.names,['Original']);
    for(const [name,args,reason] of [
      ['transform.set',{channel:'position',axis:3,value:4},'axis is out of range'],
      ['scene.delete',{ids:[...Array(10001).fill(hash),42]},'ids[10001] must be string'],
      ['material.create',{params:'{}'},'params must be object'],
      ['mesh.create',{vertices:[1,'bad',2],indices:[0,1,2]},'vertices[1] must be number'],
      ['scene.create',{type:0},'type must be string'],
      ['scene.update',{name:[],id:hash},'name must be string']
    ]){
      const error=await raw('api.batch',{commands:[
        {name:'scene.update',args:{id:hash,name:'Prefix'}},{name,args}
      ]});
      assert.equal(error.ok,false,host+' '+name);
      assert.equal(error.code,'INVALID_ARGUMENT',host+' '+name);
      assert.equal(error.message,'arguments.'+reason,host+' '+name);
      assert.deepEqual(await state(),start,host+' '+name+' changed the scene, selection or history');
    }
    assert.ok((await call('edit.history',{action:'redo'})).changed);
    assert.deepEqual((await state()).names,['After']);
    const longName='\u{1f680}'.repeat(2048)+'x';
    await call('scene.update',{id:hash,name:longName});
    assert.deepEqual((await state()).names,[longName]);
    const update=name=>({name:'scene.update',args:{id:ref('start.objects.0.hash'),name}});
    const old=ref('start.objects.0.name'),inspect={name:'scene.inspect'};
    const replay=await raw('api.batch',{atomic:true,commands:[
      {...inspect,as:'start'},update('Short'),inspect,update(old),update('Changed'),update(old),inspect
    ]});
    assert.equal(replay.completed,7);
    assert.deepEqual([0,2,6].map(i=>replay.results[i].result.objects[0].name),[longName,'Short',longName]);
    assert.deepEqual((await state()).names,[longName]);
    await call('scene.delete',{ids:Array(10001).fill(hash)});
    assert.deepEqual((await state()).names,[]);
    await call('edit.history',{action:'undo'});
    assert.deepEqual((await state()).names,[longName]);
    console.log('PASS',host,'malformed suffixes leave prefix unapplied and Redo intact');
  }
  await web('scene.new');
  const parent=await web('scene.create',{type:'group',name:'Menu'});
  const child=await web('scene.create',{type:'group',name:'Child',parent:parent.hash});
  await web('scene.select',{ids:[parent.hash]});
  const row=page.locator('[data-id="'+parent.id+'"] .ob-name');
  await row.hover({timeout:3000});
  await page.mouse.down();
  try {
    for (const [name,args] of [['scene.ungroup',{}],['api.batch',{commands:[lift(parent.hash)]}]])
      assert.equal((await rawWeb(name,args)).code,'BUSY');
    assert.equal(await page.evaluate(()=>frameEngine.undoEdit().then(()=>null,e=>e.code)),'BUSY');
    const operationError=()=>page.locator('#frame-engine-canvas').getAttribute('data-operation-error');
    const previous=await operationError();
    await page.keyboard.press('Control+z');
    await web('scene.inspect');
    assert.equal(await operationError(),previous);
    await web('collab.participants');
    assert.ok((await web('scene.inspect')).objects.some(o=>o.hash===parent.hash && o.sources[0]===child.hash));
  } finally {await page.mouse.up();}
  await row.click({button:'right',timeout:3000});
  await page.locator('#menu').getByRole('menuitem',{name:'Ungroup',exact:true}).click({timeout:3000});
  assert.deepEqual((await web('scene.inspect')).selection.objects,[child.hash]);
  await web('edit.history',{action:'undo'});
  assert.equal((await web('scene.inspect')).objects.find(o=>o.hash===child.hash).parent,parent.hash);
  console.log('PASS Browser context menu, held pointer BUSY for API and window history, coordination read, Undo');
  const documentStates=await documentHierarchy('PWA',web);
  assert.equal(await documentHierarchy('EXE',desktop.call),documentStates);
  const parentStates=await parentAssignment('PWA',web,rawWeb);
  assert.equal(await parentAssignment('EXE',desktop.call,rawDesktop),parentStates);
  const staleParents=await parentReplayAdmission(page);
  const staleSelections=await selectionAdmission(page);
  const staleGroups=await lifetimeAdmission(page);
  const lifetimeStates=await groupLifetime('PWA',web,rawWeb);
  assert.equal(await groupLifetime('EXE',desktop.call,rawDesktop),lifetimeStates);
  const transientStates=await transientPosition('PWA',web,rawWeb);
  assert.equal(await transientPosition('EXE',desktop.call,rawDesktop),transientStates);
  const missingPositions=await positionAdmission(page),livePositions=await positionLiveReplay(page);
  assert.deepEqual(missingPositions,{blocked:16,repaired:8});
  const ambiguous=await historyOrderConflict(page);
  assert.deepEqual(ambiguous,{blocked:8,repaired:4});
  assert.equal(livePositions.states,8);
  const retirement=await historyBoundary(page), inverseLimits=await historyInverseBoundary(page);
  const creationScope=await groupCreationScope(page);
  const branchScope=await groupBranchScope(page);
  const anchorStates=await groupAnchorReplay(page);
  assert.equal(anchorStates,18);
  const propertyStates=await groupPayloadReplay(page),kindConflicts=await groupKindConflict(page);
  assert.equal(propertyStates,12);
  assert.equal(kindConflicts,8);
  const nestedStates=await nestedCreation('PWA',web,rawWeb);
  assert.equal(await nestedCreation('EXE',desktop.call,rawDesktop),nestedStates);
  const targetStates=await targetCreation('PWA',web,rawWeb);
  assert.equal(targetStates,20);
  assert.equal(await targetCreation('EXE',desktop.call,rawDesktop),targetStates);
  const originStates=await targetOrigin('PWA',web);
  assert.equal(await targetOrigin('EXE',desktop.call),originStates);
  const projectionStates=await pointProjection('PWA',web);
  assert.equal(await pointProjection('EXE',desktop.call),projectionStates);
  const cameraPaths=await cameraDependencies(web,desktop.call);
  const cameraCopies=await cameraTransfers(web,[['PWA',web],['EXE',desktop.call]]);
  const groupTracks=await animatedHierarchy(web,[['PWA',web],['EXE',desktop.call]],page);
  const curveHits=[await navigationHits('PWA',web,page),await navigationHits('EXE',desktop.call)];
  const horizonStates=await cameraHorizon('PWA',web);
  assert.equal(await cameraHorizon('EXE',desktop.call),horizonStates);
  const deletionStates=await targetDeletion('PWA',web);
  assert.equal(await targetDeletion('EXE',desktop.call),deletionStates);
  const dependencyStates=await targetDependencies('PWA',web);
  assert.equal(await targetDependencies('EXE',desktop.call),dependencyStates);
  const targetReplyStates=await targetReplies('PWA',web,rawWeb);
  assert.equal(await targetReplies('EXE',desktop.call,rawDesktop),targetReplyStates);
  const solidStates=await solidPlacement('PWA',web);
  assert.equal(solidStates,27);
  assert.equal(await solidPlacement('EXE',desktop.call),solidStates);
  const constraints=await targetLinks('PWA',web,rawWeb);
  assert.deepEqual(await targetLinks('EXE',desktop.call,rawDesktop),constraints);
  const groupBytes={pwa:await groupHistoryBytes('PWA',web),native:await groupHistoryBytes('EXE',desktop.call)};
  const atomicParents=await parentTransaction('PWA',web,rawWeb);
  assert.equal(await parentTransaction('EXE',desktop.call,rawDesktop),atomicParents);
  const bindingBytes={pwa:await instanceHistoryBytes('PWA',web),native:await instanceHistoryBytes('EXE',desktop.call)};
  const parentBytes={pwa:await parentHistoryBytes('PWA',web),native:await parentHistoryBytes('EXE',desktop.call)};
  const positionStates=await absolutePosition('PWA',web,rawWeb);
  assert.equal(await absolutePosition('EXE',desktop.call,rawDesktop),positionStates);
  const selectionStates=await objectSelection('PWA',web,rawWeb);
  assert.equal(await objectSelection('EXE',desktop.call,rawDesktop),selectionStates);
  const inspectionStates=await groupInspection('PWA',web,rawWeb);
  assert.equal(await groupInspection('EXE',desktop.call,rawDesktop),inspectionStates);
  const groupReplyStates=await groupReplies('PWA',web,rawWeb);
  assert.equal(await groupReplies('EXE',desktop.call,rawDesktop),groupReplyStates);
  const precisionStates=await hierarchyPrecision('PWA',web);
  assert.equal(await hierarchyPrecision('EXE',desktop.call),precisionStates);
  const positionRedoStates=await positionRedo('PWA',web);
  assert.equal(await positionRedo('EXE',desktop.call),positionRedoStates);
  const fifo=await historyFifo(page);
  const replayStates=await hierarchyReplay('PWA',web,rawWeb);
  assert.equal(await hierarchyReplay('EXE',desktop.call,rawDesktop),replayStates);
  const replyStates=await historyReplies('PWA',web,rawWeb);
  assert.equal(await historyReplies('EXE',desktop.call,rawDesktop),replyStates);
  const scopeStates=await emptySelectionScope('PWA',web);
  assert.equal(await emptySelectionScope('EXE',desktop.call),scopeStates);
  await mixedHistory('PWA',web);
  await mixedHistory('EXE',desktop.call);
  await selectionInputs('PWA',web,rawWeb);
  await selectionInputs('EXE',desktop.call,rawDesktop);
  const browser=await probe('PWA',web,rawWeb);
  const native=await probe('EXE',desktop.call,rawDesktop);
  assert.deepEqual(browser,native);
  const coreSourceId=(await web('diagnostics.frame')).coreSourceId;
  assert.equal((await desktop.call('diagnostics.frame')).coreSourceId,coreSourceId);
  const dir=resolve(repoRoot,'tests/results/unified-core');
  await mkdir(dir,{recursive:true});
  const exe=createHash('sha256').update(await readFile(executable)).digest('hex');
  await writeFile(resolve(dir,'command-contract.json'),JSON.stringify({coreSourceId,exe,adapter,dx12,
    constraints,targetStates,targetReplyStates,dependencyStates,deletionStates,horizonStates,originStates,projectionStates,solidStates,propertyStates,kindConflicts,transientStates,missingPositions,livePositions,retirement,inverseLimits,ambiguous,
    descriptors,cameraPaths,cameraCopies,groupTracks,curveHits,documentStates,parentStates,parentBytes,bindingBytes,staleParents,staleSelections,staleGroups,lifetimeStates,groupBytes,creationScope,branchScope,anchorStates,nestedStates,atomicParents,positionStates,selectionStates,inspectionStates,groupReplyStates,replayStates,replyStates,precisionStates,positionRedoStates,scopeStates,fifo,browserMenu:true,gesture:true,browser,native},null,2)+'\n');
  console.log('PASS command contract',coreSourceId);
} finally {
  await desktop?.close();
  await session.close();
}
