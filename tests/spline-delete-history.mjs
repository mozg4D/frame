// Use --headless for PWA, --desktop --binary=Frame.exe for Windows, or a CPU bridge.
// Host modules come from the checkout under test, so a newer test can also
// check an earlier candidate without copying product sources.
import assert from 'node:assert/strict';
import {basename,resolve} from 'node:path';
import {pathToFileURL} from 'node:url';

const load=file=>import(pathToFileURL(resolve('tests',file)));
const {connectNativeBridge,option}=await load('native-test-harness.mjs');
if(option('binary')&&!process.argv.includes('--desktop')){
  assert(/^frame_core_bridge(?:\.exe)?$/i.test(basename(option('binary'))),
    'Pass --desktop with an editor executable. CPU mode requires frame_core_bridge.');
}
const errors=[];
let checks=0;
const shape={
  version:2,next:72,approximation:{angle:13},
  vertices:{v1:[0,0,0],v2:[10,0,0],v3:[20,5,0]},
  segments:{
    s1:{id:'s1',a:'v1',b:'v2',ha:[1,2,0],hb:[0,0,0],sequence:'q1',boundary:true},
    s2:{id:'s2',a:'v2',b:'v3',ha:[0,0,0],hb:[-3,1,0],sequence:'q1',approximation:{angle:7}}
  },
  sequences:[{id:'q1',first:'v1',closed:false,segments:['s1','s2']}],
  freeHandles:{v3:{in:[-4,0,0],out:[3,0,0]}}
};

async function exercise(label,call){
  const start=checks,failed=errors.length;
  const check=(stage,actual,expected)=>{
    ++checks;
    try {assert.deepEqual(actual,expected);}
    catch(e) {errors.push({label,stage,diff:e.message.slice(0,480)});}
  };
  await call('scene.new');
  await call('view.set',{index:2,single:true,mode:'object'});
  const {hash:id}=await call('scene.create',{type:'spline'});
  await call('spline.replace',{id,data:shape});
  const inspect=async()=>(await call('spline.inspect',{id})).data;
  const selected=async()=>(await call('scene.inspect')).selection.components;
  const exists=async()=>(await call('scene.inspect')).objects.some(o=>o.hash===id);
  const history=action=>call('edit.history',{action});
  const select=(mode,components)=>call('scene.select',{ids:[id],mode,components});
  const del=args=>call('spline.delete',{id,...args});
  await select('vertex',['v2']);
  const original=await inspect();
  check('initial selection',await selected(),['v2']);
  await assert.rejects(del({vertices:['v2','missing']}));
  check('rejected data',await inspect(),original);
  check('rejected selection',await selected(),['v2']);
  const result=await del({vertices:['v2']});
  check('dissolve result',[result?.id,result?.removed],[id,false]);
  const dissolved=await inspect();
  const edges=Object.keys(dissolved.segments);
  check('one bridge',edges.length,1);
  check('free handle',dissolved.freeHandles,original.freeHandles);
  check('dissolve selection',await selected(),[]);
  await history('undo');
  check('dissolve Undo',await inspect(),original);
  check('dissolve Undo selection',await selected(),['v2']);
  await assert.rejects(del({vertices:['v2'],segments:['missing']}));
  check('rejection before Redo',await inspect(),original);
  check('selection before Redo',await selected(),['v2']);
  await history('redo');
  check('dissolve Redo',await inspect(),dissolved);
  check('dissolve Redo selection',await selected(),[]);

  await select('edge',edges);
  check('bridge selection',await selected(),edges);
  const last=await del({segments:edges});
  check('remove result',[last?.id,last?.removed],[id,true]);
  check('removed',await exists(),false);
  check('removed selection',await selected(),[]);
  await history('undo');
  check('owner Undo',await exists(),true);
  check('owner Undo data',await inspect(),dissolved);
  check('owner Undo selection',await selected(),edges);
  await assert.rejects(del({segments:[...edges,'missing']}));
  check('owner selection before Redo',await selected(),edges);
  await history('redo');
  check('owner Redo',await exists(),false);
  check('owner Redo selection',await selected(),[]);
  await history('undo');
  check('owner Undo again',await selected(),edges);
  const saved=await call('scene.export',{format:'hash',includeData:true});
  await call('scene.open',{name:'spline-delete.hash',base64:saved.base64});
  check('reopened',await inspect(),dissolved);
  // Empty component selection and independent object deletion must not
  // inherit the edited owner's component IDs.
  await select('edge',[]);
  check('empty selection before remove',await selected(),[]);
  await del({segments:edges});
  await history('undo');
  check('empty selection Undo',await selected(),[]);
  check('empty selection owner',await inspect(),dissolved);
  await history('redo');
  check('empty selection Redo',await exists(),false);
  check('empty selection Redo components',await selected(),[]);

  await call('scene.new');
  const group=(await call('scene.create',{type:'group'})).hash;
  const hasGroup=async()=>(await call('scene.inspect')).objects.some(o=>o.hash===group);
  await call('scene.delete',{ids:[group]});
  check('ordinary remove',await hasGroup(),false);
  await history('undo');
  check('ordinary Undo',await hasGroup(),true);
  await history('redo');
  check('ordinary Redo',await hasGroup(),false);
  const first=(await call('scene.create',{type:'spline'})).hash;
  const second=(await call('scene.create',{type:'spline'})).hash;
  for(const owner of [first,second])await call('spline.replace',{id:owner,data:shape});
  await call('scene.select',{ids:[first],mode:'vertex',components:['v2']});
  await call('spline.delete',{id:second,vertices:['v2']});
  check('independent owner selection',await selected(),['v2']);
  await history('undo');
  check('independent owner Undo',await selected(),['v2']);
  await history('redo');
  check('independent owner Redo',await selected(),['v2']);
  console.log(label,{checks:checks-start,errors:errors.length-failed});
}

if(process.argv.includes('--headless')){
  const {webHost}=await load('ungroup-baseline-hosts.mjs');
  const web=await webHost(process.cwd());
  try {console.log(web.adapter);await exercise('Web',web.call);}
  finally {await web.close();}
}
if(option('binary')){
  const desktop=process.argv.includes('--desktop');
  let adapter;
  const native=await connectNativeBridge({executable:resolve(option('binary')),repoRoot:process.cwd(),
    mode:desktop?'desktop':'cpu-core',onDiagnostic:line=>{if(line.includes('[DX12] Adapter:'))adapter=line;}});
  try {
    if(desktop){assert(adapter&&!/warp|software/i.test(adapter));console.log(adapter);}
    await exercise(desktop?'Desktop':'CPU core',(name,args={})=>native.call(name,args));
  } finally {await native.close();}
}
assert(checks,'Pass --headless and/or --binary=...');
if(errors.length){console.log(JSON.stringify(errors,null,2));process.exitCode=1;}
