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
  await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
  const id = (await call('scene.create',{type:'spline'})).hash;
  await call('spline.replace',{id,data});
  await call('view.set',{index:2,single:true,focus:id});
  const inspect = async () => (await call('spline.inspect',{id})).data;
  const original = await inspect();
  assert.deepEqual(original.vertices,data.vertices);
  const project=async point=>(await call('view.project',{id,point})).screen;
  const [x,y]=await project(data.vertices.v1),[u,v]=await project(data.vertices.v2);
  const span=Math.hypot(u-x,v-y);
  assert(span>1 && Math.min(x,u)>10,'Use a visible segment outside the corner control');
  const line=[-24,24].map(s=>[(x+u)/2-s*(v-y)/span,(y+v)/2+s*(u-x)/span]);
  console.log(host,'projected edge',[[x,y],[u,v]],'crossing',line);
  const rows = [];
  for(const [kind,points] of [['screen',line],['local',[[6,2],[6,6]]]]) {
    const result = await call('spline.lineCut',{id,line:points,segments:['s1'],visibleOnly:false,useSelection:false});
    const current = await inspect();
    const keys = Object.keys(current.vertices);
    console.log(host,kind,JSON.stringify({result,vertices:current.vertices,edges:Object.keys(current.segments),next:current.next}));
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
  return rows;
}

const web=await webHost(process.cwd());
let pwa,exe,core;
try {
  console.log(web.adapter);
  core=(await web.call('diagnostics.frame')).coreSourceId;
  pwa=await exercise('PWA',web.call);
} finally {await web.close();}
let adapter;
const session=await connectNativeBridge({executable:resolve(option('binary')||'Frame.exe'),repoRoot:process.cwd(),
  mode:'desktop',onDiagnostic:s=>{if(s.includes('[DX12] Adapter:'))adapter=s;}});
try {
  assert(adapter&&!/warp|software/i.test(adapter));
  assert(core&&core===(await session.call('diagnostics.frame',{})).coreSourceId);
  console.log(core,adapter);
  exe=await exercise('EXE',(name,args={})=>session.call(name,args));
} finally {assert.equal((await session.close()).code,0);}
assert.deepEqual(pwa,[3,2]);
assert.deepEqual(exe,pwa,'The same screen-space line contract should hold on both hosts');
