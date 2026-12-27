// NAV-14. Run from a paired checkout with --headless.
// All three trusted packets must reach the editor. Hold only the completion of
// the first real pick in the second pass. This tests ordering, not stall frequency.
import assert from 'node:assert/strict';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
assert(process.argv.includes('--headless'));
const {launch,ready}=await import(pathToFileURL(resolve('tools/browser.mjs')));
const session=await launch({headless:true}),{page}=session;
const failures=[], errors=[];
page.on('pageerror',e=>errors.push(e.message));
try{
 await ready(page);
 const cdp=await page.context().newCDPSession(page);
 const meta=await page.evaluate(()=>{
   const device=frameEngine.renderer.device,adapter=device.adapterInfo;
   device.pushErrorScope('validation');
   const state=window.probe={log:[],armed:false,mapped:0};
   window.addEventListener('wheel',e=>state.log.push([e.clientX,e.clientY,e.deltaY,e.isTrusted,performance.now()]),true);
   const map=GPUBuffer.prototype.mapAsync;
   GPUBuffer.prototype.mapAsync=function(...args){
     const job=map.apply(this,args);
     if(this.label!=='pooled pick readback'||!state.log.length)return job;
     state.mapped++;
     if(!state.armed)return job;
     state.armed=false;
     const held=new Promise(resolve=>{
       const timer=setTimeout(()=>{state.timedOut=true;resolve();},1500);
       state.release=()=>{clearTimeout(timer);resolve();};
     });
     return job.then(()=>held);
   };
   return [adapter.vendor,adapter.architecture,adapter.isFallbackAdapter,devicePixelRatio];
 });
 assert(meta[0]&&meta[2]===false&&meta[3]===1);console.log(meta);
 const box=await page.locator('#frame-engine-canvas').boundingBox();
 const cx=box.x+box.width/2,cy=box.y+box.height/2,A=[cx-137,cy+52],B=[cx+106,cy-84];
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const wait=async()=>{await page.waitForTimeout(180);await page.evaluate(()=>frameEngine.renderer.device.queue.onSubmittedWorkDone())};
 await call('scene.new');
 await call('mesh.create',{vertices:[-480,-480,0,480,-480,0,480,480,0,-480,480,0],indices:[0,2,1,0,3,2]});
 await call('scene.select',{ids:[]});
 for(const gated of [false,true])for(const [kind,last,dir] of [['same',A,1],['move',B,1],['reverse',B,-1]]){
   await call('view.set',{index:0,single:true,mode:'object',shading:'solid',camera:[0,0,1,0,0,0,0,0,0,0,-400,400]});await wait();
   const before=await call('edit.history',{action:'status'});
   await page.evaluate(armed=>{Object.assign(window.probe,{log:[],armed,mapped:0,release:null,timedOut:false});},gated);
   const row=[[A,120*dir],[A,120*dir],[last,-120*dir]];
   for(const [[x,y],deltaY] of row)await cdp.send('Input.dispatchMouseEvent',{type:'mouseWheel',x,y,deltaX:0,deltaY});
   await page.waitForFunction(()=>window.probe.log.length===3,null,{timeout:800});
   const sample=await page.evaluate(()=>{
     const {log,release,mapped,timedOut}=window.probe;release?.();
     return {log,mapped,timedOut,held:!!release,span:log[2][4]-log[0][4]};
   });
   assert.deepEqual(sample.log.map(t=>t.slice(0,4)),row.map(([p,d])=>[...p,d,true]));
   assert.equal(sample.held,gated,'Expected the first pick readback');
   assert(!sample.timedOut,'The readback gate expired before all input arrived');
   await wait();
   let expected=[cx,cy],z=1;
   for(const [at,dy] of row){const factor=Math.exp(-.0015*dy);z*=factor;expected=expected.map((p,j)=>at[j]+(p-at[j])*factor);}
   const actual=(await call('view.project',{point:[0,0,0]})).screen;
   const scale=(await call('scene.inspect')).view.camera[2];
   const err=Math.hypot(...expected.map((v,k)=>v-actual[k]));
   assert(Math.abs(z-scale)<1e-12);assert.deepEqual(await call('edit.history',{action:'status'}),before);
   console.log(JSON.stringify({kind,gated,err,span:sample.span,mapped:sample.mapped,scale}));
   if(!(err<.01))failures.push({kind,gated,err});
 }
 assert.deepEqual(errors,[]);assert.equal(await page.evaluate(async()=>(await frameEngine.renderer.device.popErrorScope())?.message||null),null);
 await cdp.detach();
 assert.deepEqual(failures,[],'Trusted ticks lost their individual anchors');
}finally{await session.close()}
