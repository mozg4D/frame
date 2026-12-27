// Run from an editor checkout with paired artifacts. Use --headless and optionally --binary=...
import assert from 'node:assert/strict';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';

assert(process.argv.includes('--headless'));
const load = file => import(pathToFileURL(resolve('tests',file)));
const {webHost} = await load('ungroup-baseline-hosts.mjs');
const {connectNativeBridge,option} = await load('native-test-harness.mjs');

const data = {
  version:2, next:72, approximation:{angle:10}, vertices:{v1:[0,4,0],v2:[12,4,0]},
  segments:{s1:{id:'s1',a:'v1',b:'v2',ha:[0,0,0],hb:[0,0,0],sequence:'q1'}},
  sequences:[{id:'q1',first:'v1',closed:false,segments:['s1']}],freeHandles:{}
};

async function exercise(host,call) {
  await call('scene.new');
  // A stale Perspective camera collapses an XY cut into a single line in Right.
  for(const [index,expected] of [[0,[7,-3,2]],[1,[7,-3,2]],[2,[7,2,3]],[3,[3,2,-7]]]){
    await call('view.set',{index,single:true,mode:'object'});
    for(const type of ['spline','square']){
      const {hash}=await call('scene.create',{type});
      const {point}=await call('view.project',{id:hash,point:[7,2,3]});
      assert.deepEqual(point,expected,host+' creation plane for '+type+' in view '+index);
    }
  }
  console.log('PASS',host,'spline and profile creation in all four views');
  await call('scene.new');
  await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
  const parent=(await call('scene.create',{type:'group'})).hash;
  const id = (await call('scene.create',{type:'spline',parent})).hash;
  await call('spline.replace',{id,data});
  await call('view.set',{index:2,single:true,focus:id});
  const inspect = async () => (await call('spline.inspect',{id})).data;
  const original = await inspect();
  assert.equal(original.segments.s1.approximation,undefined);
  assert.deepEqual(original.vertices,data.vertices);
  const project=async point=>(await call('view.project',{id,point})).screen;
  const [x,y]=await project(data.vertices.v1),[u,v]=await project(data.vertices.v2);
  const span=Math.hypot(u-x,v-y);
  assert(span>1 && Math.min(x,u)>10,'Use a visible segment outside the corner control');
  const line=[-24,24].map(s=>[(x+u)/2-s*(v-y)/span,(y+v)/2+s*(u-x)/span]);
  const rows = [];
  for(const [kind,points] of [['screen',line],['local',[[6,2],[6,6]]]]) {
    const result = await call('spline.lineCut',{id,line:points,segments:['s1'],visibleOnly:false,useSelection:false});
    const current = await inspect();
    const keys = Object.keys(current.vertices);
    assert.equal(result.changed,kind==='screen');
    assert.deepEqual(result.vertices,kind==='screen'?['v20']:[]);
    assert.deepEqual(result.segments,[]);
    rows.push(keys.length);
    if (keys.length!==2) {
      assert.equal(keys.length,3);
      const newId=keys.find(k=>k!=='v1'&&k!=='v2');
      assert(Math.abs(current.vertices[newId][0]-6)<.001);
      for(const edge of Object.values(current.segments))
        for(const n of [...edge.ha,...edge.hb])assert(n===0);
      for(const [action,want] of [['undo',original],['redo',current],['undo',original]]) {
        await call('edit.history',{action});
        assert.deepEqual(await inspect(),want);
      }
    } else assert.deepEqual(current,original);
  }
  // Neither an explicit empty restriction nor an invalid polyline consumes Redo.
  const cut=options=>call('spline.lineCut',{id,line,visibleOnly:false,...options});
  const preserved=await cut({segments:[]});
  assert.equal(preserved.changed,false);
  for(const args of [{line:[1,2,3,4]},{line:[[1,2,3],[4,5,6]]},{line:[line[0]]},
      {segments:[0]},{segments:['missing']}]) await assert.rejects(()=>cut(args));
  assert.deepEqual(await inspect(),original);
  const replay=async action=>{await call('edit.history',{action});return inspect();};
  assert.equal(Object.keys((await replay('redo')).vertices).length,3);
  assert.deepEqual(await replay('undo'),original);

  const poly=[];
  for(const [px,py] of [[9,2],[9,6],[3,6],[3,2]])poly.push(await project([px,py,0]));
  const twice=await cut({line:poly});
  assert.equal(twice.changed,true);
  assert.deepEqual(twice.vertices,['v20','v22']);
  const pair=await inspect();
  for (const [i,key] of twice.vertices.entries())
    assert(Math.abs(pair.vertices[key][0]-(3+6*i))<1e-7, 'two cuts in intrinsic segment order');
  assert.deepEqual(await replay('undo'),original);
  assert.deepEqual(await replay('redo'),pair);
  assert.deepEqual(await replay('undo'),original);

  await call('transform.apply',{ids:[parent],position:[27.75,-9.125,40],rotation:[10,23,11],coordinates:'world'});
  await call('view.set',{index:0,single:true,focus:id});
  const [l,r,mid]=await Promise.all([[0,4,0],[12,4,0],[6,4,0]].map(project));
  const len=Math.hypot(r[1]-l[1],r[0]-l[0]);
  assert(len>1);
  const atMid=[-20,20].map(d=>[mid[0]-d*(r[1]-l[1])/len,mid[1]+d*(r[0]-l[0])/len]);
  await call('scene.select',{ids:[id],mode:'vertex',components:['v1']});
  const selection=async()=>(await call('scene.inspect')).selection.components;
  const result=await cut({line:atMid});
  assert.deepEqual(result.vertices,['v20']);
  const tilted=await inspect();
  assert(Math.abs(tilted.vertices.v20[0]-6)<1e-6);
  assert.deepEqual(await selection(),['v20']);
  assert.deepEqual(await replay('undo'),original);
  assert.deepEqual(await selection(),['v1']);
  assert.deepEqual(await replay('redo'),tilted);
  assert.deepEqual(await selection(),['v20']);
  console.log('PASS',host,'screen coordinates, restrictions, preserved Redo, two hits, perspective, component selection');
  await call('scene.new');
  await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
  const square=structuredClone(data);
  square.version=4;
  square.vertices={v1:[-50,-50,0],v2:[50,-50,0],v3:[50,50,0],v4:[-50,50,0]};
  const keys=['s1','s2','s3','s4'];
  square.sequences[0].closed=true;
  square.sequences[0].segments=keys;
  square.segments=Object.fromEntries(keys.map((edge,i)=>[edge,{...data.segments.s1,id:edge,
    a:'v'+(i+1),b:'v'+(1+(i+1)%4)}]));
  square.segments.s2.approximation={angle:7};
  square.sourceCells=[{loops:[keys.toReversed().map(edge=>({edge,reversed:true}))]}];
  const source=(await call('scene.create',{type:'spline'})).hash;
  await call('spline.replace',{id:source,data:square});
  const patch=(await call('scene.create',{type:'spline_patch',inputs:[source]})).hash;
  await call('view.set',{index:2,single:true,focus:patch});
  const screen=async (x,y)=>(await call('view.project',{id:source,point:[x,y,0]})).screen;
  const read=async()=>(await call('spline.inspect',{id:source})).data;
  const before=await read();
  const path=[await screen(-65,10),await screen(65,10)];
  const edit=options=>call('spline.lineCut',{id:patch,line:path,...options});
  await call('scene.select',{ids:[source],mode:'edge',components:['s4']});
  const selected=await edit({visibleOnly:false});
  assert.equal(selected.vertices.length,1);
  assert.deepEqual(selected.segments,[]);
  assert(Math.abs((await read()).vertices[selected.vertices[0]][0]+50)<1e-6);
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await read(),before);
  const polygon=components=>call('scene.select',{ids:[patch],mode:'polygon',components});
  await assert.rejects(()=>polygon(['cell:0junk']));
  await polygon(['cell:0']);
  const inCell=await edit({visibleOnly:false});
  assert.equal(inCell.vertices.length,2);
  assert.equal(inCell.segments.length,1);
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await selection(),['cell:0']);
  await call('scene.select',{ids:[],mode:'object'});
  await call('mesh.create',{vertices:[-70,-70,10,70,-70,10,70,70,10,-70,70,10],indices:[0,1,2,0,2,3]});
  assert.equal((await edit({})).changed,false,'solid occluder');
  assert.deepEqual(await read(),before);
  const through=await edit({visibleOnly:false,useSelection:false});
  assert.equal(through.vertices.length,2);
  assert.equal(through.segments.length,1);
  assert.equal((await read()).sourceCells.length,2);
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await read(),before);
  await call('view.set',{shading:'wireframe'});
  const bent=await edit({line:[path[0],await screen(0,0),path[1]],visibleOnly:true});
  assert.equal(bent.vertices.length,3);
  assert.equal(bent.segments.length,2);
  const final=await read();
  assert.equal(final.sourceCells.length,2,'a two-edge path splits one explicit cell');
  for(const edge of bent.segments)
    assert.equal(final.sourceCells.flatMap(c=>c.loops.flat()).filter(e=>e.edge===edge).length,2);
  const {base64}=await call('scene.export',{format:'hash',includeData:true});
  await call('scene.open',{name:'cut.hash',base64});
  assert.deepEqual(await read(),final);
  console.log('PASS',host,'selected edge, occluder, through cut, wireframe, explicit bent partition, HASH');
  // Generated cells exist even when a cage has no authored sourceCells field.
  const dynamic=structuredClone(square);
  dynamic.version=2;
  delete dynamic.sourceCells;
  await call('spline.replace',{id:source,data:dynamic});
  await polygon(['cell:0']);
  assert.equal((await edit({line:[await screen(-65,10),await screen(65,10)]})).segments.length,1);
  assert.deepEqual(rows,[3,2],host+' screen and local controls');
  return {source,base64,final};
}

// Use one package from each host, restore it on the other, then return
// the browser package after a native save. Preserve loop order and IDs.
async function exchange(call,{source,base64,final}) {
  await call('scene.open',{name:'interchange.hash',base64});
  const got=(await call('spline.inspect',{id:source})).data;
  assert.deepEqual(got.sourceCells,final.sourceCells);
  assert.deepEqual(got.sequences,final.sequences);
  assert.deepEqual(got.segments,final.segments);
  assert.deepEqual(got.freeHandles,final.freeHandles);
  assert.equal(got.next,final.next);
  assert.deepEqual(got.approximation,final.approximation);
  assert.deepEqual(Object.keys(got.vertices).sort(),Object.keys(final.vertices).sort());
  for(const [key,point] of Object.entries(final.vertices)) for(let i=0;i<3;i++)
    assert(Math.abs(got.vertices[key][i]-point[i])<=16*Number.EPSILON*Math.max(1,Math.abs(point[i])));
}

const web=await webHost(process.cwd());
let pwa,exe,core,returned;
try {
  console.log(web.adapter);
  core=(await web.call('diagnostics.frame')).coreSourceId;
  pwa=await exercise('PWA',web.call);
} finally {await web.close();}
let adapter;
const session=await connectNativeBridge({executable:resolve(option('binary')||'Frame.exe'),repoRoot:process.cwd(),
  mode:'desktop',onDiagnostic:s=>{if(s.includes('[DX12] Adapter:'))adapter=s;}});
try {
  const call=(name,args={})=>session.call(name,args);
  assert(adapter&&!/warp|software/i.test(adapter));
  assert(core&&core===(await call('diagnostics.frame')).coreSourceId);
  console.log(core,adapter);
  exe=await exercise('EXE',call);
  await exchange(call,pwa);
  returned=await call('scene.export',{format:'hash',includeData:true});
} finally {assert.equal((await session.close()).code,0);}
const reader=await webHost(process.cwd());
try {
  await exchange(reader.call,exe);
  await exchange(reader.call,{...pwa,base64:returned.base64});
} finally {await reader.close();}
console.log('PASS Line Cut PWA to EXE and back, EXE to PWA');
