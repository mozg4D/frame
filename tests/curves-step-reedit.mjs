// Run from the checkout containing C3's curves-step-interchange.mjs.
// One mixed Step axis. Read the evaluated world matrix after seeking, not only
// the trajectory query. The browser export is reopened by the desktop editor.
import assert from 'node:assert/strict';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
const load=k=>import(pathToFileURL(resolve('tests',k+'.mjs')));
const {stepFixture}=await load('curves-step-interchange');
const {webHost}=await load('ungroup-baseline-hosts');
const {connectNativeBridge,option}=await load('native-test-harness');
const failed=[];
async function test(label,call,input) {
 const open=base64=>call('scene.open',{name:'mixed-step.hash',base64});
 await open(input);
 const inspect=async()=>{const s=await call('scene.inspect');assert.equal(s.objects.length,1);return s.objects[0]};
 const id=(await inspect()).hash;
 const set=value=>call('animation.key',{id,path:'position',frame:3,interpolation:'hard',value});
 const history=action=>call('edit.history',{action});
 const pose=async (phase,end)=>{
   const row=[];
   for(const frame of [0,1,2,3]){
     await call('animation.seek',{frame});
     const state=await inspect(), m=state.worldMatrix;
     assert(m?.length===16,label+' world pose '+Object.keys(state).join(','));
     const xyz=m.slice(12,15),expected=[frame===3?end:0,frame*end/3,frame*end/3];
     if(!expected.every((v,i)=>Math.abs(v-xyz[i])<1e-6))failed.push({label,phase,frame,expected,xyz});
     row.push(xyz);
   }
   console.log(JSON.stringify({label,phase,row}));
 };
 await pose('open',6);
 await set([12,12,12]);await pose('edit',12);
 await history('undo');await pose('undo',6);
 await assert.rejects(set([1,2]));await history('redo');await pose('redo',12);
 const save=async()=>(await call('scene.export',{format:'hash',includeData:true})).base64;
 await open(await save());await pose('reopen',12);
 return save();
}
const bytes=await stepFixture(), web=await webHost(process.cwd());
let fromWeb;
try{console.log(web.adapter);fromWeb=await test('web',web.call,bytes);}finally{await web.close()}
let adapter;
const native=await connectNativeBridge({mode:'desktop',executable:resolve(option('binary')||'Frame.exe'),repoRoot:process.cwd(),onDiagnostic:t=>{if(t.includes('[DX12] Adapter:'))adapter=t;}});
try {
 assert.ok(adapter&&!/warp|software/i.test(adapter));console.log(adapter);
 const call=(n,a={})=>native.call(n,a);
 await test('desktop',call,bytes);
 await call('scene.open',{name:'mixed-reedited.hash',base64:fromWeb});
 for(const frame of [1,2]){await call('animation.seek',{frame});const m=(await call('scene.inspect')).objects[0].worldMatrix;assert.deepEqual(m.slice(12,15),[0,4*frame,4*frame]);}
} finally {const result=await native.close();assert(result.quitAcknowledged&&result.code===0)}
assert.deepEqual(failed,[]);console.log('PASS re-edited mixed Step world matrices');
