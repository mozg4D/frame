import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import {holdCameraReadback} from "./camera-lines-browser.mjs";
import assert from "node:assert/strict";
import {readFile, writeFile} from "node:fs/promises";
import {createHash} from "node:crypto";

// Polygon tool gestures
export async function polygonToolGesturesChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const app=await launch({headless:true}),page=app.page;
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
const project=async(hash,point)=>(await call('view.project',{id:hash,point})).screen;
const state=()=>call('scene.inspect');
const historyKey=async key=>{await page.keyboard.press(key);await page.waitForFunction(()=>frameEngine.idle);await page.evaluate(()=>frameEngine.draw(true));};
const geometry=async hash=>page.evaluate(async h=>{
  const mesh=frameEngine.scene.meshes.find(m=>m.hashId===h),raw=await frameEngine.readGeometry(mesh);
  return {vertices:Array.from(raw.vertices),indices:Array.from(raw.indices)};
},hash);
const quad={vertices:[-60,-60,0,60,-60,0,60,60,0,-60,60,0],indices:[0,1,2,0,2,3]};
const gap={vertices:[-100,-40,0,-40,-40,0,-40,40,0,-100,40,0,40,-40,0,100,-40,0,100,40,0,40,40,0],indices:[0,1,2,0,2,3,4,5,6,4,6,7]};
const errors=[],failures=[];
page.on('pageerror',e=>{errors.push(e.stack||e.message);console.error('Browser error '+(e.stack||e.message));});
async function fixture(data,mode,storage,view=2){
  await page.keyboard.press('Escape');
  await call('scene.new');
  const n=await call('mesh.create',{...data,storage});
  await call('view.set',{index:view,single:true,mode,shading:'solid-wire',focus:n.hash,snap:false,quantize:false,pivot:false});
  await call('scene.select',{ids:[n.hash],mode,...mode==='edge'?{}:{components:[]}});
  return n;
}
async function choose(at,name){
  await page.mouse.click(...at,{button:'right'});
  await page.getByRole('menuitem',{name,exact:true}).click();
}
async function drag(a,b){
  await page.mouse.move(...a);await page.mouse.down();
  await page.mouse.move(...b,{steps:5});await page.mouse.up();
}
function vertexAt(g,p,tolerance=.001){
  for(let i=0;i<g.vertices.length;i+=3)if(Math.hypot(...p.map((x,k)=>x-g.vertices[i+k]))<tolerance)return i/3;
  return -1;
}
async function checkPointGizmo(owner,g){
  const id=g.vertices.length/3-1,point=g.vertices.slice(-3);
  const selected=await page.evaluate(h=>frameEngine.polygonSelection(h),owner.hash);
  const xy=await project(owner.hash,point),gizmo=await page.evaluate(()=>frameEngine.gizmoState?.at);
  assert.deepEqual(selected.vertices,[id],'the added vertex is the only component selected');
  assert.ok(gizmo&&Math.hypot(gizmo[0]-xy[0],gizmo[1]-xy[1])<1,'added vertex '+xy+' and gizmo '+gizmo);
}
// The two endpoints must be connected by actual mesh edges on the finite segment.
function seam(g,a,b,tolerance=.001){
  const start=vertexAt(g,a,tolerance),end=vertexAt(g,b,tolerance),dir=b.map((x,k)=>x-a[k]),length=dir.reduce((s,x)=>s+x*x,0);
  if(start<0||end<0)return false;
  const on=v=>{const d=a.map((x,k)=>g.vertices[v*3+k]-x),t=d.reduce((s,x,k)=>s+x*dir[k],0)/length;return t>=-.001&&t<=1.001&&Math.hypot(...d.map((x,k)=>x-t*dir[k]))<tolerance;};
  const neighbours=new Map();
  for(let i=0;i<g.indices.length;i+=3)for(let k=0;k<3;k++){
    const v=g.indices[i+k],w=g.indices[i+(k+1)%3];if(!on(v)||!on(w))continue;
    for(const [x,y] of [[v,w],[w,v]]){if(!neighbours.has(x))neighbours.set(x,[]);neighbours.get(x).push(y);}
  }
  const seen=new Set([start]);for(const v of seen)for(const w of neighbours.get(v)||[])seen.add(w);
  return seen.has(end);
}
const filter=isMainModule(import.meta.url)&&!process.argv[2]?.startsWith('-')?process.argv[2]:null;
let exercised=0;
async function test(name,fn){
  if(filter&&!name.includes(filter))return;
  exercised++;
  try{const start=performance.now();await fn();console.log('PASS '+name+' ('+Math.round(performance.now()-start)+' ms)');}
  catch(error){console.error('FAIL '+name+' '+error.message);failures.push(name);}
}
try{
  await ready(page);
  assert.equal(await page.evaluate(()=>frameEngine.renderer.device.adapterInfo.isFallbackAdapter),false);
  await page.evaluate(()=>{window.gestureGPUErrors=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>gestureGPUErrors.push(e.error.message));});
  for(const storage of ['auto','texture']){
    for(const view of [2,0])await test(storage+' Ctrl Add Point '+(view?'orthographic':'perspective'),async()=>{
      const data={vertices:[-50,-50,-12,50,-50,4,50,50,12,-50,50,-4],indices:[0,1,2,0,2,3]};
      for(const [where,point,triangles] of [['shared edge',[-25,-25,-6],4],['face',[22,-10,2.72],4],['boundary',[50,-21,6.32],3]]){
        const n=await fixture(data,'vertex',storage,view),at=await project(n.hash,point);
        await call('scene.select',{ids:[n.hash],mode:'vertex',components:[3]});
        await page.keyboard.down('Control');await page.mouse.click(...at);await page.keyboard.up('Control');
        const edited=(await state()).objects.find(o=>o.id===n.id),g=await geometry(edited.hash);
        assert.equal(g.vertices.length,15,where);assert.equal(g.indices.length/3,triangles,where);
        await checkPointGizmo(edited,g);const screen=await project(edited.hash,g.vertices.slice(-3));
        assert.ok(Math.hypot(screen[0]-at[0],screen[1]-at[1])<1.5,where+' click '+at+' created '+screen);
        await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),data);
        assert.deepEqual((await page.evaluate(h=>frameEngine.polygonSelection(h),n.hash)).vertices,[3]);
        await call('edit.history',{action:'redo'});assert.deepEqual(await geometry(edited.hash),g);await checkPointGizmo(edited,g);
      }
    });
    await test(storage+' Ctrl Add Point on a transformed mesh',async()=>{
      const n=await fixture(quad,'vertex',storage,0),parent=await call('scene.group',{ids:[n.hash]});
      await call('transform.apply',{ids:[parent.hash],position:[160,70,-35],rotation:[21,15,29]});
      await call('view.set',{index:0,focus:n.hash,mode:'vertex'});await call('scene.select',{ids:[n.hash],mode:'vertex',components:[]});
      const target=await project(n.hash,[-32,-32,0]);await page.keyboard.down('Control');await page.mouse.click(...target);await page.keyboard.up('Control');
      const owner=(await state()).objects.find(o=>o.id===n.id),g=await geometry(owner.hash);assert.equal(g.indices.length,12);
      assert.ok(vertexAt(g,[-32,-32,0],.6)>=0);await checkPointGizmo(owner,g);
      await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),quad);
      await call('edit.history',{action:'redo'});await checkPointGizmo(owner,g);
      const start=await project(owner.hash,g.vertices.slice(-3)),view=(await state()).view.camera;
      await drag(start,[start[0]+19,start[1]-15]);await state();const moved=await geometry(owner.hash);
      assert.deepEqual(moved.vertices.slice(0,-3),g.vertices.slice(0,-3));assert.notDeepEqual(moved.vertices.slice(-3),g.vertices.slice(-3));
      assert.deepEqual((await state()).view.camera,view);
    });
    await test(storage+' Ctrl click through a gizmo handle and near an edge',async()=>{
      const n=await fixture(quad,'vertex',storage);await call('scene.select',{ids:[n.hash],mode:'vertex',components:[0,1,2,3]});await call('diagnostics.frame',{frames:1});
      const handle=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move0').suggested);
      await page.keyboard.down('Control');await page.mouse.click(...handle);await page.keyboard.up('Control');
      let owner=(await state()).objects.find(o=>o.id===n.id),g=await geometry(owner.hash),xy=await project(owner.hash,g.vertices.slice(-3));
      assert.equal(g.vertices.length,15);assert.ok(Math.hypot(xy[0]-handle[0],xy[1]-handle[1])<1.5);await call('edit.history',{action:'undo'});
      const near=await project(n.hash,[-8,-6.6,0]),onEdge=await project(n.hash,[-7.3,-7.3,0]);
      await page.mouse.move(...near);await page.keyboard.down('Control');
      const marker=page.locator('#frame-spline-insert');await marker.waitFor({state:'visible',timeout:3000});
      const box=await marker.boundingBox(),at=[box.x+box.width/2,box.y+box.height/2];
      assert.ok(Math.hypot(at[0]-onEdge[0],at[1]-onEdge[1])<1.5,'preview snaps to edge '+at+' vs '+onEdge);
      await page.mouse.click(...near);await page.keyboard.up('Control');
      owner=(await state()).objects.find(o=>o.id===n.id);g=await geometry(owner.hash);xy=await project(owner.hash,g.vertices.slice(-3));
      assert.equal(g.vertices.length,15);assert.equal(g.indices.length/3,4);assert.ok(Math.hypot(xy[0]-at[0],xy[1]-at[1])<1.5);await call('edit.history',{action:'undo'});
    });
    await test(storage+' component rotation, scale and geodesic soft move',async()=>{
      const data={vertices:[-60,-30,0,-20,-30,0,-60,10,0,40,0,0,60,0,0,40,20,0],indices:[0,1,2,3,4,5]},n=await fixture(data,'polygon',storage);
      const at=await project(n.hash,[-50,-18,0]);await page.mouse.click(...at);await state();
      for(const [channel,axis,value]of [['rotation',2,35],['size',0,65]]){
        await call('transform.set',{channel,axis,value,coordinates:'world'});const g=await geometry(n.hash);
        assert.deepEqual(g.vertices.slice(9),data.vertices.slice(9));assert.notDeepEqual(g.vertices.slice(0,9),data.vertices.slice(0,9));assert.deepEqual(g.indices,data.indices);
        await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),data);
      }
      await call('scene.select',{ids:[n.hash],mode:'vertex',components:[0]});await call('selection.soft',{enabled:true,radius:80});
      const weights=await call('diagnostics.softSelection',{id:n.hash,vertices:[0,1,2,3]});assert.deepEqual(weights.weights,[1,.5,.5,0]);
      await call('transform.set',{channel:'position',axis:2,value:10,coordinates:'world'});const moved=await geometry(n.hash);
      assert.deepEqual(moved.vertices.filter((v,i)=>i%3===2),[10,5,5,0,0,0]);
      await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),data);await call('selection.soft',{enabled:false});
    });
    await test(storage+' collinear weld preserves a thin adjacent face',async()=>{
      const data={vertices:[0,30,0,0,0,0,-30,0,0,30,0,0,30,.001,0,-30,-30,0],indices:[0,2,3,0,3,4,1,5,2]};
      const n=await fixture(data,'vertex',storage);await call('scene.select',{ids:[n.hash],mode:'vertex',components:[0]});await call('view.set',{snap:true});
      await drag(await project(n.hash,[0,30,0]),await project(n.hash,[0,0,0]));await state();const g=await geometry(n.hash);
      assert.equal(g.indices.length,6);const triangles=[];
      for(let i=0;i<g.indices.length;i+=3){const [a,b,c]=g.indices.slice(i,i+3).map(v=>g.vertices.slice(v*3,v*3+3));triangles.push(Math.abs((b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])));}
      assert.ok(triangles.every(a=>a>0)&&triangles.some(a=>a<.04));await call('edit.history',{action:'undo'});assert.equal((await geometry(n.hash)).indices.length,9);
    });
    await test(storage+' immediate Loop and Close Hole',async()=>{
      const data={vertices:[-60,-40,0,0,-40,0,60,-40,0,-60,40,0,0,40,0,60,40,0],indices:[0,1,4,0,4,3,1,2,5,1,5,4]},n=await fixture(data,'edge',storage);
      const at=await project(n.hash,[-37,-40,0]);at[1]+=5;await choose(at,'Loop Selection');await page.mouse.click(...at);
      await state();assert.deepEqual((await page.evaluate(h=>frameEngine.polygonSelection(h),n.hash)).edges.sort(),['0:1','1:2']);
      const open={vertices:[-60,-50,0,60,-50,0,0,55,0,0,0,-45],indices:[1,0,3,2,1,3,0,2,3]},hole=await fixture(open,'edge',storage);
      const rim=await project(hole.hash,[-22,-50,0]);rim[1]+=5;await choose(rim,'Close Polygonal Hole');
      await page.mouse.click(rim[0],rim[1]+45);assert.equal((await state()).selection.tool,'closeHole');
      await page.mouse.click(...rim);const edited=(await state()).objects.find(o=>o.id===hole.id);
      assert.equal(edited.mesh.triangles,4);assert.deepEqual((await geometry(edited.hash)).indices.slice(-3).sort(),[0,1,2]);
      await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(hole.hash),open);
    });
    for(const soft of [false,true])await test(storage+' snap drops collapsed faces and orphans'+(soft?' with isolated Soft Selection':''),async()=>{
      const data={vertices:[-30,-30,0,30,-30,0,30,30,0,-30,30,0,-60,-56,0],indices:[0,1,2,0,2,3,1,0,4]},n=await fixture(data,'vertex',storage);
      await call('scene.select',{ids:[n.hash],mode:'vertex',components:[0]});await call('view.set',{snap:true});
      if(soft)await call('selection.soft',{enabled:true,radius:1});
      const from=await project(n.hash,[-30,-30,0]),to=await project(n.hash,[30,-30,0]);await drag(from,[to[0]+3,to[1]-2]);
      if(soft)await call('selection.soft',{enabled:false});
      const edited=(await state()).objects.find(o=>o.id===n.id),g=await geometry(edited.hash);
      assert.equal(g.indices.length,3,JSON.stringify(g));assert.equal(g.vertices.length,9);
      assert.deepEqual(g.indices.map(v=>g.vertices.slice(v*3,v*3+3)),[[30,-30,0],[30,30,0],[-30,30,0]]);
      await historyKey('Control+z');await state();assert.deepEqual(await geometry(n.hash),data);
      await historyKey('Control+Shift+z');await state();assert.deepEqual(await geometry(edited.hash),g);
    });
    await test(storage+' weld the last polygon, Undo and Redo',async()=>{
      const data={vertices:[-40,-40,0,40,-40,0,0,40,0],indices:[0,1,2]},n=await fixture(data,'vertex',storage);
      await call('scene.select',{ids:[n.hash],mode:'vertex',components:[1]});await call('view.set',{snap:true});
      const a=await project(n.hash,[40,-40,0]),b=await project(n.hash,[-40,-40,0]);await drag(a,b);
      const empty=(await state()).objects.find(o=>o.id===n.id);assert.ok(empty?.type==='mesh'&&!empty.mesh?.triangles,JSON.stringify(empty));
      await historyKey('Control+z');await state();assert.deepEqual(await geometry(n.hash),data);
      assert.deepEqual((await page.evaluate(h=>frameEngine.polygonSelection(h),n.hash)).vertices,[1]);
      await historyKey('Control+Shift+z');const again=(await state()).objects.find(o=>o.id===n.id);assert.ok(again?.type==='mesh'&&!again.mesh?.triangles);
    });
    for(const gesture of ['Shift selection','two clicks','one preselected','drag','retry']){
      await test(storage+' Bridge '+gesture,async()=>{
        const n=await fixture(gap,'edge',storage),a=await project(n.hash,[-40,0,0]),b=await project(n.hash,[40,0,0]);
        // Inside the hover radius on the empty side of both silhouette edges.
        a[0]+=7;b[0]-=7;
        if(gesture==='Shift selection'||gesture==='one preselected')await page.mouse.click(...a);
        if(gesture==='Shift selection'){await page.keyboard.down('Shift');await page.mouse.click(...b);await page.keyboard.up('Shift');}
        if(gesture==='retry'){
          await choose(a,'Bridge');await page.mouse.move(...a);await page.mouse.down();await page.mouse.move(...b);
          await page.keyboard.press('Escape');await page.mouse.up();assert.deepEqual(await geometry(n.hash),gap);
        }
        await choose(a,'Bridge');const started=performance.now();
        if(gesture==='two clicks'){await page.mouse.click(...a);await page.mouse.click(...b);}
        if(gesture==='retry'){await page.mouse.click(...a);await page.mouse.click(...a);await page.mouse.click((a[0]+b[0])/2,a[1]);await page.mouse.click(...b);}
        if(gesture==='one preselected')await page.mouse.click(...b);
        if(gesture==='drag')await drag(a,b);
        const edited=(await state()).objects.find(o=>o.id===n.id);
        assert.equal(edited.mesh.triangles,6);assert.ok(performance.now()-started<2000);
        const g=await geometry(edited.hash);
        assert.ok(g.indices.slice(12).includes(1)&&g.indices.slice(12).includes(2)&&g.indices.slice(12).includes(4)&&g.indices.slice(12).includes(7));
        await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),gap);
        if(gesture==='Shift selection')assert.deepEqual((await page.evaluate(h=>frameEngine.polygonSelection(h),n.hash)).edges.sort(),['1:2','4:7']);
      });
    }
    await test(storage+' Bridge adjoining edges and occupied faces',async()=>{
      const data={vertices:[-80,0,0,0,0,0,0,80,0,-80,-80,0,80,80,0],indices:[1,0,3,2,1,4]},n=await fixture(data,'edge',storage);
      const a=await project(n.hash,[-40,0,0]),b=await project(n.hash,[0,40,0]);await choose(a,'Bridge');await drag(b,a);
      const edited=(await state()).objects.find(o=>o.id===n.id);assert.equal(edited.mesh.triangles,3);
      assert.deepEqual((await geometry(edited.hash)).indices.slice(-3).sort(),[0,1,2]);
      const sheet=await fixture(quad,'edge',storage);
      await assert.rejects(call('mesh.edit',{id:sheet.hash,op:'bridge',edges:['0:1','2:3']}),/Bridge/);
      assert.deepEqual(await geometry(sheet.hash),quad);
    });
    for(const gesture of ['highlighted vertices','highlighted edges','two face interiors','drag across face']){
      await test(storage+' Line Cut '+gesture,async()=>{
        const snapped=gesture==='highlighted vertices',edge=gesture==='highlighted edges',n=await fixture(quad,snapped?'vertex':edge?'edge':'polygon',storage);
        const a=snapped?[60,-60,0]:edge?[-60,10,0]:[-32,12,0],b=snapped?[-60,60,0]:edge?[60,-10,0]:[23,20,0];
        const A=await project(n.hash,a),B=await project(n.hash,b);
        await choose(A,'Line Cut');
        if(snapped){A[0]+=4;A[1]+=3;B[0]-=4;B[1]-=3;}
        if(edge){A[0]-=7;B[0]+=7;}
        const started=performance.now();
        if(gesture.startsWith('drag'))await drag(A,B);else{await page.mouse.click(...A);await page.mouse.click(...B);}
        const edited=(await state()).objects.find(o=>o.id===n.id),g=await geometry(edited.hash);
        assert.ok(seam(g,a,b,snapped?.001:.5),'missing cut edge chain '+JSON.stringify(g));
        assert.ok(performance.now()-started<2000);
        await page.keyboard.press('Enter');await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),quad);
      });
    }

    await test(storage+' Line Cut uses matching button release',async()=>{
      const n=await fixture(quad,'polygon',storage),a=await project(n.hash,[-30,10,0]),b=await project(n.hash,[33,22,0]);
      const control=page.locator('[aria-label="Line cut visible only"]');
      await choose(a,'Line Cut');
      await page.locator('#btnSnap').hover();await page.mouse.down();
      assert.equal(await control.count(),1);
      await page.mouse.move(...a);await page.mouse.up();
      assert.equal(await control.count(),1);
      await page.mouse.click(...a);
      await page.mouse.move(...b);await page.mouse.down();
      await page.evaluate(()=>new Promise(ok=>requestAnimationFrame(()=>requestAnimationFrame(ok))));
      assert.deepEqual(await geometry(n.hash),quad);
      await page.keyboard.press('Escape');await page.mouse.up();
      assert.deepEqual(await geometry(n.hash),quad);
      await choose(a,'Line Cut');await page.mouse.click(...a);await page.mouse.click(...b);
      await page.mouse.down({button:'right'});
      await page.evaluate(()=>new Promise(ok=>requestAnimationFrame(()=>requestAnimationFrame(ok))));
      assert.equal(await control.count(),1);
      await page.mouse.up({button:'right'});await state();
      assert.equal(await control.count(),0);assert.equal(await page.locator('#menu').isHidden(),true);
      await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),quad);
    });
    await test(storage+' Line Cut continuous strokes and background',async()=>{
      const n=await fixture(quad,'polygon',storage),a=[-45,30,0],bend=[-13,8,0],b=[33,22,0];
      await call('scene.select',{ids:[n.hash],mode:'polygon',components:[0]});
      const points=await Promise.all([a,bend,b].map(p=>project(n.hash,p)));await choose(points[0],'Line Cut');
      for(const p of points)await page.mouse.click(...p);
      await page.mouse.click(...points.at(-1),{button:'right'});
      const edited=(await state()).objects.find(o=>o.id===n.id),g=await geometry(edited.hash);
      assert.ok(seam(g,a,bend,.5)&&seam(g,bend,b,.5),'both spans must be connected across the surface');
      const junction=vertexAt(g,bend,.5);assert.equal(g.vertices.filter((v,i)=>i%3===0&&Math.hypot(...g.vertices.slice(i,i+3).map((x,k)=>x-g.vertices[junction*3+k]))<.001).length,1);
      const miss=await Promise.all([[-70,-70,0],[-79,-67,0]].map(p=>project(edited.hash,p))),before=await page.evaluate(()=>frameSessionHistory(2).undoDepth);
      await choose(miss[0],'Line Cut');for(const p of miss)await page.mouse.click(...p);await state();
      assert.equal(await page.evaluate(()=>frameSessionHistory(2).undoDepth),before);assert.deepEqual(await geometry(edited.hash),g);
      await page.keyboard.press('Escape');await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),quad);
      await call('edit.history',{action:'redo'});assert.deepEqual(await geometry(edited.hash),g);
    });
    for(const immediate of [false,true])await test(storage+' deselect after vertex move '+(immediate?'immediate':'settled'),async()=>{
      const n=await fixture(quad,'vertex',storage);await call('scene.select',{ids:[n.hash],mode:'vertex',components:[0]});
      const a=await project(n.hash,[-60,-60,0]),b=[a[0]+24,a[1]-15],blank=await project(n.hash,[-78,-68,0]);
      await drag(a,b);if(!immediate)await state();await page.mouse.click(...blank);
      const after=await state(),g=await geometry(after.objects.find(o=>o.id===n.id).hash);
      assert.ok(vertexAt(g,[-60,-60,0])<0,'move must have completed');
      assert.ok(after.selection.counts.every(n=>!n)&&!await page.evaluate(()=>frameEngine.gizmoState),'selection or gizmo survived');
    });
    for(const view of [2,0])await test(storage+' vertex snap '+(view?'orthographic':'perspective'),async()=>{
      const source=[-34,-11,0],target=[23.4,16.6,view?0:9],fixtureData={vertices:[...source,-70,-18,0,-48,-52,0,...target,51,8,-15,33,52,-10],indices:[0,1,2,3,4,5]};
      const n=await fixture(fixtureData,'vertex',storage,view);
      await call('scene.select',{ids:[n.hash],mode:'vertex',components:[0]});await call('view.set',{snap:true});
      const a=await project(n.hash,source),b=await project(n.hash,target),end=[b[0]+7,b[1]-4];
      await drag(a,end);await page.mouse.move(27,55);
      const after=await state(),g=await geometry(after.objects.find(o=>o.id===n.id).hash),id=vertexAt(g,target);
      assert.equal(g.vertices.length/3,5,'expected a weld at the stationary vertex '+JSON.stringify(g));
      assert.ok(id>=0&&g.indices.filter(v=>v===id).length===2);
    });
    await test(storage+' snap to a second mesh and release a previous target',async()=>{
      const source=[-34,-11,0],target=[18.7,14.3,0],n=await fixture({vertices:[...source,-65,-35,0,-54,46,0],indices:[0,1,2]},'vertex',storage);
      const second=await call('mesh.create',{vertices:[...target,30,-23,0,52,20,0],indices:[0,1,2],storage});
      const group=await call('scene.group',{ids:[n.hash,second.hash]});await call('view.set',{snap:true,focus:group.hash});await call('scene.select',{ids:[n.hash],mode:'vertex',components:[0]});
      const a=await project(n.hash,source),b=await project(n.hash,target);
      await drag(a,[b[0]+4,b[1]+2]);await state();let g=await geometry(n.hash);
      assert.equal(vertexAt(g,target),0,JSON.stringify({g,a,b,target,snap:await page.locator('#frame-engine-canvas').getAttribute('data-snap'),canvas:await page.locator('#frame-engine-canvas').boundingBox()}));assert.equal(g.vertices.length/3,3);
      await page.mouse.move(...b);await page.mouse.down();await page.mouse.move(b[0]+4,b[1]+2);
      await page.mouse.move(b[0]+36,b[1]+27,{steps:3});await page.mouse.up();await state();g=await geometry(n.hash);
      assert.ok(vertexAt(g,target)<0);assert.ok(Math.hypot(...g.vertices.slice(0,3).map((x,k)=>x-target[k]))>2);
    });
  }
  await test('weld preserves surviving material masks and corner UVs',async()=>{
    const n=(await call('scene.open',{url:'tests/scenes/material-selects.gltf'})).objects.find(o=>o.mesh);
    const data=await geometry(n.hash),appearance=(hash,corners,faces)=>call('diagnostics.appearance',{id:hash,corners,faces});
    const before=await appearance(n.hash,[0,1,2,3,4,5],[0,1]),shared=data.indices.slice(0,3).filter(v=>data.indices.slice(3).includes(v));
    const source=data.indices.slice(0,3).find(v=>!shared.includes(v)),target=shared[0],at=v=>project(n.hash,data.vertices.slice(v*3,v*3+3));
    await call('view.set',{index:2,single:true,mode:'vertex',focus:n.hash,snap:true});await call('scene.select',{ids:[n.hash],mode:'vertex',components:[source]});
    await drag(await at(source),await at(target));await state();
    const g=await geometry(n.hash),after=await appearance(n.hash,[0,1,2],[0]);assert.equal(g.indices.length,3);
    assert.deepEqual(after.uv.samples.map(q=>q.value),before.uv.samples.slice(3).map(q=>q.value));
    assert.deepEqual(after.materials.map(q=>q.samples[0].selected),before.materials.map(q=>q.samples[1].selected));
    await call('edit.history',{action:'undo'});assert.deepEqual(await geometry(n.hash),data);assert.deepEqual(await appearance(n.hash,[0,1,2,3,4,5],[0,1]),before);
    await call('edit.history',{action:'redo'});assert.deepEqual(await appearance(n.hash,[0,1,2],[0]),after);
    const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'welded.hash',base64:saved.base64});
    assert.deepEqual(await geometry(n.hash),g);const loaded=await appearance(n.hash,[0,1,2],[0]);
    assert.deepEqual(loaded.uv.samples,after.uv.samples);assert.deepEqual(loaded.materials.map(m=>m.samples),after.materials.map(m=>m.samples));
  });
  await test('Perspective orbit keeps visible inside-corner vertices and hides covered vertices',async()=>{
    const folded={vertices:[],indices:[]};
    for(const y of [-60,0,60])for(const x of [-60,0,60])folded.vertices.push(x,y,-Math.abs(x));
    for(const i of [0,1,3,4])folded.indices.push(i,i+1,i+4,i,i+4,i+3);
    const n=await fixture(folded,'vertex','auto',0);
    const cover=await call('mesh.create',{vertices:[-80,-80,-30,80,-80,-30,80,80,-30,-80,80,-30],indices:[0,1,2,0,2,3]});
    const bounds=await page.locator('#frame-engine-canvas').boundingBox(),start=[bounds.x+bounds.width*.13,bounds.y+bounds.height*.24];
    for(const shading of ['solid-wire','solid'])for(const selected of [false,true]){
      for(const covered of [false,true]){
        await call('scene.update',{id:cover.hash,visible:covered});
        await call('view.set',{index:0,single:true,mode:'vertex',shading,camera:[0,0,1,0,0,0,0,0,0,0,-300,300]});
        await call('scene.select',{ids:[n.hash],mode:'vertex',components:selected?[4]:[]});
        await page.mouse.move(...start);await page.mouse.down();
        const wrong=[],angles=new Set();
        try{for(let i=1;i<=18;i++){
          await page.mouse.move(start[0]+i*3,start[1]+Math.sin(i/3)*3);
          const p=await project(n.hash,[0,0,0]),color=(await call('diagnostics.pixels',{points:[p]})).colors[0];
          const marker=selected?color[0]>248&&Math.abs(color[1]-122)<=2&&color[2]<25:[153,163,179].every((v,k)=>Math.abs(color[k]-v)<=2);
          angles.add(await page.evaluate(()=>frameEngine.viewCamera(0).camera[0]));
          if(marker===covered)wrong.push({frame:i,color,point:p});
        }}finally{await page.mouse.up();}
        assert.ok(angles.size>=12,'native drag must orbit the camera');
        assert.equal(wrong.length,0,JSON.stringify({shading,selected,covered,wrong}));
      }
    }
  });
  await test('Perspective framing survives polygon cuts, vertex moves and Undo key repeats',async()=>{
    async function checkViewDuringShortcut(keys){
      await page.evaluate(()=>{
        const read=()=>[...frameEngine.viewCamera(0).camera,...frameEngine.pluginProject([23,17,5])];
        const before=read();let changed=null,frames=0,ticket;
        function sample(){const view=read();frames++;if(!changed&&view.some((v,k)=>v!==before[k]))changed=view;}
        function tick(){sample();ticket=requestAnimationFrame(tick);}
        ticket=requestAnimationFrame(tick);
        window.finishHistoryViewSample=()=>{cancelAnimationFrame(ticket);sample();return {before,changed,frames};};
      });
      const start=performance.now();let sample;
      try{
        await keys();await page.waitForFunction(()=>frameEngine.idle);
        await page.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))));
      }finally{sample=await page.evaluate(()=>{const result=window.finishHistoryViewSample();delete window.finishHistoryViewSample;return result;});}
      assert.ok(performance.now()-start<2500,'camera and polygon history must settle within 2500 ms');
      assert.ok(sample.frames>=2);assert.equal(sample.changed,null,JSON.stringify(sample));
    }
    const cutOwner=await fixture(quad,'polygon','auto',0);
    const a=await project(cutOwner.hash,[-32,12,0]),b=await project(cutOwner.hash,[23,20,0]);
    await choose(a,'Line Cut');await page.mouse.click(...a);await page.mouse.click(...b);
    await checkViewDuringShortcut(()=>page.keyboard.press('Control+z'));
    assert.equal((await state()).objects.find(o=>o.id===cutOwner.id)?.hash,cutOwner.hash,'immediate Undo must keep the original editable mesh');
    assert.deepEqual(await geometry(cutOwner.hash),quad);
    await checkViewDuringShortcut(()=>page.keyboard.press('Control+Shift+z'));
    const cut=(await state()).objects.find(o=>o.id===cutOwner.id);
    assert.ok((await geometry(cut.hash)).indices.length>quad.indices.length);

    const source=[-34,-11,0],target=[23.4,16.6,9];
    const mesh={vertices:[...source,-70,-18,0,-48,-52,0,...target,51,8,-15,33,52,-10],indices:[0,1,2,3,4,5]};
    const owner=await fixture(mesh,'vertex','auto',0),original=await geometry(owner.hash);
    await call('scene.select',{ids:[owner.hash],mode:'vertex',components:[0]});await call('view.set',{snap:true});
    const from=await project(owner.hash,source),to=await project(owner.hash,target);
    await drag(from,[to[0]+7,to[1]-4]);await state();
    assert.equal((await geometry(owner.hash)).vertices.length,15);
    await checkViewDuringShortcut(async()=>{
      await page.keyboard.down('Control');await page.keyboard.down('z');await page.keyboard.up('Control');
      // A held key repeats with the current modifiers after Control is released.
      await page.keyboard.down('z');await page.keyboard.up('z');
    });
    assert.deepEqual(await geometry(owner.hash),original);
    await call('view.set',{snap:false});await call('scene.select',{ids:[owner.hash],mode:'vertex',components:[0]});
    await drag(from,[from[0]+22,from[1]-19]);
    await checkViewDuringShortcut(()=>page.keyboard.press('Control+z'));
    assert.deepEqual(await geometry(owner.hash),original);
    const beforeFocus=(await state()).view.frame;
    await page.keyboard.press('z');
    assert.notDeepEqual((await state()).view.frame,beforeFocus,'a fresh Z press must still frame the selection');
  });
  await test('immediate Undo after Ctrl Add Point leaves the Camera and navigation intact',async()=>{
    const n=await fixture(quad,'vertex','auto',0),cam=await call('scene.create',{type:'render',params:{realtime:'off'}});
    await call('scene.select',{ids:[n.hash],mode:'vertex',components:[]});
    const at=await project(n.hash,[-25,12,0]),before=(await state()).view;
    await page.keyboard.down('Control');await page.mouse.click(...at);await page.keyboard.press('z');await page.keyboard.up('Control');
    await state();await page.waitForFunction(()=>frameEngine.idle);const latest=await state(),owner=latest.objects.find(o=>o.id===n.id);
    assert.ok(latest.objects.some(o=>o.id===cam.id),'Undo reverted Camera creation instead of Add Point');
    assert.deepEqual(await geometry(owner.hash),quad);assert.deepEqual(latest.view.frame,before.frame);
    await historyKey('Control+Shift+z');const edited=(await state()).objects.find(o=>o.id===n.id);assert.equal(edited.mesh.vertices,5);
  });
  await test('modeling and Undo keep the navigated Camera pose',async()=>{
    const n=await fixture(gap,'edge','auto',0);
    const cam=await call('scene.create',{type:'render',params:{realtime:'on'}});
    try{
      await call('scene.select',{ids:[n.hash],mode:'edge'});await call('diagnostics.frame',{frames:1});
      const a=await project(n.hash,[-40,0,0]),b=await project(n.hash,[40,0,0]);await choose(a,'Bridge');await drag(a,b);
      let edited=(await state()).objects.find(o=>o.id===n.id);assert.equal(edited.mesh.triangles,6);await call('diagnostics.frame',{frames:1});
      await call('view.set',{mode:'vertex'});await call('scene.select',{ids:[edited.hash],mode:'vertex',components:[]});
      const at=await project(edited.hash,[-82,-10,0]);await page.keyboard.down('Control');await page.mouse.click(...at);await page.keyboard.up('Control');
      edited=(await state()).objects.find(o=>o.id===n.id);assert.equal(edited.mesh.triangles,8);await call('diagnostics.frame',{frames:1});
      const added=(await geometry(edited.hash)).vertices.slice(-3);await call('scene.select',{ids:[edited.hash],mode:'vertex',components:[8]});await call('view.set',{snap:true});
      await drag(await project(edited.hash,added),await project(edited.hash,[-100,-40,0]));
      const welded=(await state()).objects.find(o=>o.id===n.id),afterWeld=await geometry(welded.hash);assert.equal(afterWeld.indices.length/3,6);await call('diagnostics.frame',{frames:1});
      await call('view.set',{mode:'polygon'});await call('scene.select',{ids:[welded.hash],mode:'polygon',components:[]});
      const A=await project(welded.hash,[-80,17,0]),B=await project(welded.hash,[-55,21,0]);await choose(A,'Line Cut');await page.mouse.click(...A);await page.mouse.click(...B);await state();await page.keyboard.press('Enter');
      const cut=(await state()).objects.find(o=>o.id===n.id),afterCut=await geometry(cut.hash);assert.ok(afterCut.indices.length>afterWeld.indices.length);await call('diagnostics.frame',{frames:1});
      const rect=await page.locator('#frame-engine-canvas').boundingBox(),p=[rect.x+rect.width*.8,rect.y+rect.height*.3],before=(await state()).view.frame;
      await drag(p,[p[0]+42,p[1]+25]);await page.mouse.wheel(0,-80);await call('diagnostics.frame',{frames:3});
      const viewed=(await state()).view;assert.notDeepEqual(viewed.frame,before);
      for(const [key,hash,g]of [['Control+z',welded.hash,afterWeld],['Control+Shift+z',cut.hash,afterCut]]){
        await historyKey(key);await state();assert.deepEqual(await geometry(hash),g);await call('diagnostics.frame',{frames:1});
        const after=(await state()).view;assert.deepEqual(after.camera,viewed.camera);assert.deepEqual(after.frame,viewed.frame);
      }
    }finally{await call('scene.update',{id:cam.hash,params:{realtime:'off'}});await call('render.stop');}
  });
  for(const output of ['Image','Video'])await test('manual '+output+' render permits Ctrl Add Point and Undo at the displayed Camera',async()=>{
    const n=await fixture(quad,'vertex','texture',0),cam=await call('scene.create',{type:'render',params:{realtime:'off','resolution x':512,'resolution y':320}});
    await call('scene.select',{ids:[cam.hash]});await page.locator('#tabAttributes').click();await holdCameraReadback(page);await page.locator('#frameRender'+output).click();
    try{
      await page.waitForFunction(kind=>{const r=frameEngine.renderState();return r.exportKind===kind&&r.running;},output.toLowerCase());
      await call('scene.select',{ids:[n.hash],mode:'vertex',components:[]});const before=(await state()).view,at=await project(n.hash,[-24,17,0]);
      await page.keyboard.down('Control');await page.mouse.click(...at);await page.keyboard.up('Control');
      const owner=(await state()).objects.find(o=>o.id===n.id);assert.equal(owner.mesh.vertices,5);
      await historyKey('Control+z');const after=await state();assert.deepEqual(await geometry(n.hash),quad);
      assert.deepEqual(after.view.frame,before.frame);assert.deepEqual(after.view.camera,before.camera);
      const film=await call('render.inspect');assert.equal(film.exportKind,output.toLowerCase());assert.ok(film.running);
    }finally{await page.evaluate(()=>{frameEngine.renderStop();releaseCameraReadback();});await page.waitForFunction(()=>!frameEngine.renderState().exportKind);}
  });
  await test('rapid Undo and Redo still restore two authored Camera moves',async()=>{
    await fixture(quad,'vertex','auto',0);const cam=await call('scene.create',{type:'render',params:{realtime:'off'}});
    const initial=cam.matrix,original=cam.matrix.slice(-3);const pose=async()=>{await page.evaluate(()=>frameEngine.draw(true));return (await state()).objects.find(o=>o.id===cam.id).matrix;};
    for(const dx of [11,29])await call('transform.apply',{ids:[cam.hash],position:original.map((v,i)=>v+(i===0?dx:0))});
    const moved=await pose();assert.notDeepEqual(moved,initial);await page.keyboard.press('Control+z');await historyKey('Control+z');assert.deepEqual(await pose(),initial);
    await page.keyboard.press('Control+Shift+z');await historyKey('Control+Shift+z');assert.deepEqual(await pose(),moved);
  });
  await test('Undo and Redo at the current animated Camera frame',async()=>{
    const n=await fixture(quad,'vertex','auto',0),cam=await call('scene.create',{type:'render',params:{realtime:'off'}});
    const pos=cam.matrix.slice(-3);
    for(const [frame,delta] of [[0,0],[25,35]])await call('animation.key',{id:cam.hash,path:'position',frame,value:pos.map((v,i)=>v+(i===0?delta:0))});
    await call('animation.seek',{frame:0});const edit=await call('mesh.edit',{id:n.hash,op:'addPoint',face:0});
    await call('animation.seek',{frame:25});await page.evaluate(()=>frameEngine.draw(true));const before=(await state()).view;
    for(const [key,hash,triangles] of [['Control+z',n.hash,2],['Control+Shift+z',edit.id,4]]){
      await historyKey(key);const current=await state();assert.equal((await geometry(hash)).indices.length/3,triangles);
      assert.equal(await page.evaluate(()=>timelineFrame),25);assert.deepEqual(current.view.frame,before.frame);assert.deepEqual(current.view.camera,before.camera);
    }
  });
  assert.ok(exercised,'No polygon gestures matched '+filter);
  assert.deepEqual(await page.evaluate(()=>gestureGPUErrors),[]);assert.deepEqual(errors,[]);assert.deepEqual(failures,[]);
}finally{await app.close();}
    return finalizeCapturedScript("polygonToolGestures", _logs, _exitCode);
  })();
}

// Spline line cut
export async function splineLineCutBrowserChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const app=await launch({headless:true}),page=app.page,report={checks:[],timings:[],errors:[]};
const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]),check=(name,pass,detail)=>{report.checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));console.log('PASS '+name);};
page.on('pageerror',e=>report.errors.push(e.stack));page.on('console',m=>{if(m.type()==='error')report.errors.push(m.text());});
try{
 await ready(page);report.adapter=await page.evaluate(()=>{const a=frameEngine.renderer.device.adapterInfo;window.cutErrors=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>cutErrors.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');return {vendor:a.vendor,architecture:a.architecture,isFallbackAdapter:a.isFallbackAdapter};});assert.equal(report.adapter.isFallbackAdapter,false);assert.ok(!/swiftshader|software|llvmpipe/i.test(JSON.stringify(report.adapter)));
 await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
 const data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),v=[[-50,-50,0],[50,-50,0],[50,50,0],[-50,50,0]].map(p=>K.addSplineVertex(d,p));v.forEach((a,i)=>K.addSplineSegment(d,q,a,v[(i+1)%v.length]));return d;});
 const source=await call('scene.create',{type:'spline'});await call('spline.replace',{id:source.hash,data});const patch=await call('scene.create',{type:'spline_patch',inputs:[source.hash]});await call('view.set',{focus:patch.hash});
 const project=async p=>(await call('view.project',{id:source.hash,point:p})).screen,spline=async()=>(await call('spline.inspect',{id:source.hash})).data,original=JSON.stringify(await spline());
 await call('scene.update',{id:patch.hash,enabled:false});await call('scene.select',{ids:[]});
 for(const shading of ['solid','solid-wire','solid-isoparms','wireframe','isoparms']){
  await call('view.set',{shading});const screens=await Promise.all([[-30,-50,0],[20,50,0],[-50,20,0]].map(project)),points=screens.flatMap(([x,y])=>[-1,0,1].flatMap(dy=>[-1,0,1].map(dx=>[x+dx,y+dy]))),pixels=(await call('diagnostics.pixels',{points,presentation:true})).colors;
  check('Disabled patch exposes unselected source in '+shading,screens.every((_,i)=>pixels.slice(i*9,i*9+9).some(c=>c[1]>c[0]+20&&c[2]>c[0]+30)),pixels);
 }
 await call('scene.update',{id:source.hash,visible:false});check('Explicit source visibility still hides its cage',await page.evaluate(h=>!frameEngine.splineDisplays.get(h).visible,source.hash));await call('scene.update',{id:source.hash,visible:true});
 await call('scene.select',{ids:[patch.hash],mode:'vertex',components:[]});await call('view.set',{shading:'solid-isoparms'});const start=await project([-80,10,0]),end=await project([80,10,0]);
 await page.mouse.click(...start,{button:'right'});const menu=page.getByRole('menuitem',{name:'Line Cut',exact:true});check('Spline context menu exposes enabled Line Cut',await menu.count()===1&&await menu.isEnabled());await menu.click();
 const began=performance.now();await page.mouse.click(...start);await page.mouse.click(...end);await call('scene.inspect');const elapsed=performance.now()-began;report.timings.push({name:'Native spline Line Cut',ms:elapsed,budgetMs:2000});check('Native spline Line Cut finishes within budget',elapsed<2000,{ms:elapsed});
 const cut=await spline();check('UI Line Cut adds boundary points and an interior segment',Object.keys(cut.vertices).length===6&&Object.keys(cut.segments).length===7,cut);check('Cut partitions native resolved cell into two',await page.evaluate(d=>FrameSpline.cells(d).length===2,cut));check('Cut leaves Spline Patch disabled',(await call('scene.inspect')).objects.find(o=>o.hash===patch.hash).enabled===false);await page.keyboard.press('Enter');
 await call('edit.history',{action:'undo'});check('One Undo restores exact source cage',JSON.stringify(await spline())===original);await call('edit.history',{action:'redo'});check('Redo restores exact cut cage',JSON.stringify(await spline())===JSON.stringify(cut));
 await call('scene.update',{id:patch.hash,enabled:true});const mesh=await call('diagnostics.mesh',{id:patch.hash,geometry:true});check('Re-enabled patch rebuilds valid divided surface',mesh.finite&&mesh.indicesValid&&mesh.triangles===4,mesh);
 const history=()=>page.evaluate(()=>frameSessionHistory(2).undoDepth),beforeNoop=await history(),miss=[await project([80,80,0]),await project([100,80,0])],noop=await call('spline.lineCut',{id:patch.hash,line:miss,visibleOnly:false});check('Finite missed cut creates no history entry',!noop.changed&&await history()===beforeNoop);
 let invalid=false;try{await call('spline.lineCut',{id:patch.hash,line:miss,segments:['missing-segment']});}catch{invalid=true;}check('Unknown segment rejects before mutation or history',invalid&&JSON.stringify(await spline())===JSON.stringify(cut)&&await history()===beforeNoop);
 await call('scene.select',{ids:[],mode:'object'});const cover=await call('mesh.create',{vertices:[-70,-70,10,70,-70,10,70,70,10,-70,70,10],indices:[0,1,2,0,2,3]});await call('scene.select',{ids:[]});const hiddenBefore=JSON.stringify(await spline()),hiddenHistory=await history(),occluded=await call('spline.lineCut',{id:patch.hash,line:[await project([10,-80,0]),await project([10,80,0])],visibleOnly:true});check('Visible Only skips covered cubic intersections and connecting segments',!occluded.changed&&JSON.stringify(await spline())===hiddenBefore&&await history()===hiddenHistory,occluded);await call('scene.delete',{ids:[cover.hash]});
 const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'spline-cut.hash',base64:saved.base64});check('HASH retains cut graph',JSON.stringify((await call('spline.inspect',{id:source.hash})).data)===JSON.stringify(cut));
 const polygon=await call('mesh.create',{vertices:[-50,-50,30,50,-50,30,50,50,30,-50,50,30],indices:[0,1,2,0,2,3]});await call('view.set',{focus:polygon.hash,mode:'polygon'});await call('scene.select',{ids:[polygon.hash],mode:'polygon',components:[]});const geometry=await call('diagnostics.mesh',{id:polygon.hash,geometry:true}),a=(await call('view.project',{point:[10,-55,30]})).screen,b=(await call('view.project',{point:[10,55,30]})).screen;await page.mouse.click(...a,{button:'right'});check('Polygon context menu retains Line Cut',await page.getByRole('menuitem',{name:'Line Cut',exact:true}).count()===1,await page.evaluate(a=>({menu:document.getElementById('menu').innerText,hidden:document.getElementById('menu').hidden,point:a,target:document.elementFromPoint(...a)?.outerHTML.slice(0,250),mode:document.getElementById('frame-engine-canvas').dataset.elementMode}),a));await page.getByRole('menuitem',{name:'Line Cut',exact:true}).click();await page.mouse.click(...a);await page.mouse.click(...b);await page.keyboard.press('Enter');let state=await call('scene.inspect'),edited=state.objects.find(n=>n.id===polygon.id);check('Existing polygon Line Cut still uses native topology path',edited?.mesh?.vertices>4&&edited.mesh.triangles>2,edited);await call('edit.history',{action:'undo'});const restored=await call('diagnostics.mesh',{id:polygon.hash,geometry:true});check('Polygon Line Cut Undo still restores exact geometry',restored.positionsSHA256===geometry.positionsSHA256&&restored.indicesSHA256===geometry.indicesSHA256);
 report.gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:cutErrors}));check('No native GPU or page errors',!report.gpu.validation&&!report.gpu.uncaptured.length&&!report.errors.length,{gpu:report.gpu,errors:report.errors});report.pass=true;
}catch(error){report.pass=false;report.error=error.stack;console.error(error.stack);}
finally{report.indexSHA256=createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex');await writeFile(new URL('results/spline-line-cut-browser.json',import.meta.url),JSON.stringify(report,null,2));await app.close();console.log(JSON.stringify({pass:report.pass,checks:report.checks.length,error:report.error}));process.exitCode=report.pass?0:1;}
    return finalizeCapturedScript("splineLineCutBrowser", _logs, _exitCode);
  })();
}

// October25 polygons
// The DOM buttons only handle input. Read the painted rows in the same
// animation frame as the shared WebGPU menu submission.
async function readMenuRows(page){
 return page.evaluate(async()=>{
  const root=document.getElementById('menu'),canvas=root.querySelector('canvas');
  const buttons=[...root.querySelectorAll('button')].slice(0,2);
  if(!canvas||buttons.length!==2)return [];
  root.dispatchEvent(new Event('scroll'));
  await new Promise(resolve=>FrameUI.queue(resolve));
  const bounds=canvas.getBoundingClientRect(),copy=document.createElement('canvas');
  copy.width=canvas.width;copy.height=canvas.height;
  const ctx=copy.getContext('2d',{willReadFrequently:true});
  ctx.drawImage(canvas,0,0);
  const {data}=ctx.getImageData(0,0,copy.width,copy.height);
  const sx=copy.width/bounds.width,sy=copy.height/bounds.height;
  return buttons.map(button=>{
   const r=button.getBoundingClientRect(),x=Math.round(5*sx);
   const y0=Math.round((r.top-bounds.top)*sy),y1=Math.round((r.bottom-bounds.top)*sy);
   const i=(Math.floor((y0+y1)/2)*copy.width+x)*4;
   let blue=false;
   for(let y=y0;y<y1;y++)for(let x=0;x<copy.width;x++){
    if(x>1&&x<copy.width-2&&y>y0+1&&y<y1-2)continue;
    const k=(y*copy.width+x)*4;
    if(data[k]===143&&data[k+1]===184&&data[k+2]===255&&data[k+3])blue=true;
   }
   return {text:button.textContent,focused:button.matches(':focus'),keyboard:button.matches(':focus-visible'),
    transparent:getComputedStyle(button).opacity==='0',hovered:button.matches(':hover'),
    color:Array.from(data.subarray(i,i+4)).join(','),blue};
  });
 });
}
export async function polygonFeedbackChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),state=()=>call('scene.inspect'),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,budget,fn)=>{const t=performance.now(),r=await fn(),ms=performance.now()-t;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});return r;};
 const clear=async()=>{await page.keyboard.press('Escape');await call('render.stop');const s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(o=>!o.parent).map(o=>o.hash)});await call('view.set',{index:2,single:true,mode:'object',shading:'solid-wire',snap:false,quantize:false,pivot:false,uv:false});};
 const project=async(id,point)=>(await call('view.project',{id,point})).screen,plane=async(x=0)=>call('mesh.create',{vertices:[x-40,-40,0,x+40,-40,0,x+40,40,0,x-40,40,0],indices:[0,1,2,0,2,3]}),drag=async(a,b,key,button='left')=>{if(key)await page.keyboard.down(key);try{await page.mouse.move(...a);await page.mouse.down({button});await page.mouse.move(...b,{steps:8});await page.mouse.up({button});await state();}finally{if(key)await page.keyboard.up(key);}},handle=async(part)=>{await call('diagnostics.frame',{frames:1});return page.evaluate(p=>frameEngine.gizmoState.handles.find(h=>h.part===p)?.suggested,part);},menu=async(at)=>{await page.mouse.click(...at,{button:'right'});await page.locator('#menu').waitFor({state:'visible'});};
 const raw=hash=>page.evaluate(async hash=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===hash),r=await frameEngine.readGeometry(m);return {vertices:Array.from(r.vertices),indices:Array.from(r.indices)};},hash),orientation=g=>{const edges=new Map();for(let f=0;f<g.indices.length;f+=3)for(let i=0;i<3;i++){const a=g.indices[f+i],b=g.indices[f+(i+1)%3],k=Math.min(a,b)+':'+Math.max(a,b);if(!edges.has(k))edges.set(k,[]);edges.get(k).push([a,b]);}return [...edges].filter(([,a])=>a.length===2&&a[0][0]===a[1][0]).map(([k])=>k);};
 try{
  await clear();let a=await plane(-70);
  await plane(70);await call('view.set',{focus:a.hash,shading:'wireframe'});let rect=await page.locator('#frame-engine-canvas').boundingBox(),box=[rect.x+2,rect.y+2,rect.x+rect.width-2,rect.y+rect.height-2];
  for(const [mode,count]of [['vertex',4],['edge',5],['polygon',2]]){await call('scene.select',{ids:[a.hash],mode});let r=await measure(mode+' active-owner marquee',1200,()=>call('selection.rectangle',{rect:box}));check(mode+' marquee stays inside the active mesh',r.counts.reduce((s,n)=>s+n,0)===count&&r.rectangle.candidateObjects===1,r);await measure(mode+' inversion',800,()=>call('selection.invert'));check(mode+' invert can empty the component selection while retaining its owner',(await state()).selection.objects.includes(a.hash)&&(await state()).selection.counts.every(v=>!v),(await state()).selection);await call('selection.invert');check(mode+' invert can restore all components',(await state()).selection.counts.reduce((s,n)=>s+n,0)===count,(await state()).selection);}
  await call('scene.select',{ids:[a.hash],mode:'vertex',components:[]});let at=await project(a.hash,[-60,10,0]);for(let i=0;i<2;i++){await page.mouse.click(...at);await state();check('Repeated surface click retains vertex-mode owner '+i,(await state()).objects.find(o=>o.hash===a.hash)?.selected,(await state()).selection);}
  await call('scene.select',{ids:[a.hash],mode:'vertex',components:[0]});await page.mouse.move(150,150);await page.keyboard.press('KeyI');await state();check('Physical I inverts the active mesh vertex selection',(await state()).selection.counts.reduce((s,n)=>s+n,0)===3,(await state()).selection);await menu(await project(a.hash,[-60,10,0]));check('Vertex context menu offers Invert Selection (I)',await page.getByRole('menuitem',{name:'Invert Selection (I)',exact:true}).isVisible());
  const second=page.locator('#menu button').nth(1);
  await second.hover();
  const pointerRows=await readMenuRows(page),active='58,58,58,255',idle='38,38,38,255';
  check('Pointer focus uses the painted menu row without a blue DOM outline',
   pointerRows.length===2&&pointerRows[0].focused&&pointerRows[1].hovered&&pointerRows[1].color===active&&
   pointerRows.every(r=>r.transparent&&!r.blue),pointerRows);
  await page.mouse.move(1,1);
  await page.keyboard.press('Tab');
  const keyboardRows=await readMenuRows(page);
  check('Tab moves visible keyboard focus between WebGPU menu rows',
   keyboardRows.length===2&&keyboardRows[0].color===idle&&keyboardRows[1].keyboard&&keyboardRows[1].color===active&&
   keyboardRows.every(r=>r.transparent&&!r.blue),keyboardRows);
  await page.keyboard.press('Escape');
  await clear();a=await call('scene.create',{type:'car'});await call('view.set',{index:0,mode:'vertex',focus:a.hash});await call('diagnostics.frame',{frames:2});check('Parametric Car has no editable vertex markers',(await state()).stats.vertexDisplay.vertices===0,(await state()).stats);let rejected=false;try{await call('scene.select',{ids:[a.hash],mode:'vertex',components:[0]});}catch{rejected=true;}check('Explicit component IDs on parametric Car reject before mutation',rejected);for(const mode of ['vertex','edge','polygon']){await call('scene.select',{ids:[a.hash],mode});rect=await page.locator('#frame-engine-canvas').boundingBox();const r=await call('selection.rectangle',{rect:[rect.x+2,rect.y+2,rect.x+rect.width-2,rect.y+rect.height-2]});check('Parametric '+mode+' marquee stays empty',r.counts.every(n=>!n),r);}
  const stockTag=(await state()).objects.find(o=>o.hash===a.hash).tags.find(t=>t.mask);await page.evaluate(([hash,mask])=>frameEngine.restorePolygonSelection(hash,mask),[a.hash,stockTag.mask]);check('Material selection cannot edit a parametric Car',(await state()).selection.counts.every(v=>!v));a=await call('scene.convert',{id:a.hash});await call('scene.select',{ids:[a.hash],mode:'vertex'});await call('diagnostics.frame',{frames:1});check('Make Editable exposes Car vertices',(await state()).stats.vertexDisplay.vertices>0);
  await clear();a=await plane();await call('view.set',{focus:a.hash,mode:'polygon'});await call('scene.select',{ids:[a.hash],mode:'polygon'});at=await project(a.hash,[20,-20,0]);await call('selection.pick',{x:at[0],y:at[1]});const mat=await call('material.create',{name:'Selected red',params:{h:0,s:80,l:50}});await call('scene.select',{ids:[a.hash],mode:'polygon'});await call('selection.pick',{x:at[0],y:at[1]});await page.evaluate(async([hash,uid])=>{await frameAssignMaterial(nodes.find(n=>n.nativeHash===hash).id,materials.findIndex(m=>m.uid===uid));},[a.hash,mat.uid]);await state();let appearance=await call('diagnostics.appearance',{id:a.hash,faces:[0,1]});check('Material starts on exactly one polygon',appearance.materials.some(m=>m.material===mat.uid&&m.triangles===1),appearance);
  const tag=(await state()).objects.find(o=>o.hash===a.hash).tags.find(t=>t.mask),tagEl=page.locator('#row-'+a.id+' [data-tag="0"]');await tagEl.dblclick();await state();check('Double-clicking a masked material tag restores its polygon selection',(await state()).selection.counts.reduce((s,n)=>s+n,0)===1,(await state()).selection);
  await page.locator('#tabMaterials').click();const mi=(await state()).materials.findIndex(m=>m.uid===mat.uid);await page.locator('[data-material="'+mi+'"] canvas').dblclick();await state();check('Double-clicking the library material selects its corresponding polygons',(await state()).selection.counts.reduce((s,n)=>s+n,0)===1,(await state()).selection);
  for(const modifier of ['Control','Shift']){await page.locator('#tabAttributes').click();await page.evaluate(([hash,mask])=>frameEngine.restorePolygonSelection(hash,mask),[a.hash,tag.mask]);await call('view.set',{index:0,focus:a.hash});at=await handle('move2');await measure(modifier+' masked polygon drag',1800,()=>drag(at,[at[0]+18,at[1]-22],modifier));let mesh=(await state()).objects.find(o=>o.id===a.id);a={...a,hash:mesh.hash};appearance=await call('diagnostics.appearance',{id:a.hash});const n=modifier==='Control'?2:7;check(modifier+' new polygons join the original material selection',appearance.materials.find(m=>m.material===mat.uid)?.triangles===n,appearance);check(modifier+' topology has coherent shared-edge winding',orientation(await raw(a.hash)).length===0,orientation(await raw(a.hash)));await call('edit.history',{action:'undo'});appearance=await call('diagnostics.appearance',{id:a.hash});check(modifier+' Undo restores material selection',appearance.materials.find(m=>m.material===mat.uid)?.triangles===1,appearance);await call('edit.history',{action:'redo'});appearance=await call('diagnostics.appearance',{id:a.hash});check(modifier+' Redo restores new polygon materials',appearance.materials.find(m=>m.material===mat.uid)?.triangles===n,appearance);await call('edit.history',{action:'undo'});}
  for(const modifier of ['Control','Shift']){await call('view.set',{index:2,focus:a.hash});await call('scene.select',{ids:[a.hash],mode:'edge'});at=await project(a.hash,[0,-40,0]);await call('selection.pick',{x:at[0],y:at[1]});at=await handle('move1');await measure(modifier+' masked edge drag',1800,()=>drag(at,[at[0],at[1]-35],modifier));appearance=await call('diagnostics.appearance',{id:a.hash});check(modifier+' edge wall inherits incident material',appearance.materials.find(m=>m.material===mat.uid)?.triangles===3,appearance);check(modifier+' edge wall winding is coherent',orientation(await raw(a.hash)).length===0,orientation(await raw(a.hash)));await call('edit.history',{action:'undo'});}
  for(const storage of ['auto','texture']){await clear();a=await call('mesh.create',{storage,vertices:[-40,-40,0,40,-40,0,40,40,0,-40,40,0],indices:[0,1,2,0,2,3]});await call('view.set',{index:2,mode:'polygon',focus:a.hash});await call('scene.select',{ids:[a.hash],mode:'polygon'});at=await project(a.hash,[-20,20,0]);await call('selection.pick',{x:at[0],y:at[1]});const m=await call('material.create',{name:'Second incident face',params:{h:200,s:70,l:50}});await call('scene.select',{ids:[a.hash],mode:'polygon'});await call('selection.pick',{x:at[0],y:at[1]});await page.evaluate(async([hash,uid])=>frameAssignMaterial(nodes.find(n=>n.nativeHash===hash).id,materials.findIndex(m=>m.uid===uid)),[a.hash,m.uid]);await state();await call('scene.select',{ids:[a.hash],mode:'edge'});at=await project(a.hash,[0,0,0]);await call('selection.pick',{x:at[0],y:at[1]});await call('view.set',{index:0,focus:a.hash});at=await handle('move2');await measure(storage+' shared edge material extrusion',2000,()=>drag(at,[at[0]+15,at[1]-25],'Control'));appearance=await call('diagnostics.appearance',{id:a.hash});check(storage+' new edge wall inherits the second incident face selection',appearance.materials.find(q=>q.material===m.uid)?.triangles===3,appearance);await call('edit.history',{action:'undo'});check(storage+' edge material Undo restores source mask',(await call('diagnostics.appearance',{id:a.hash})).materials.find(q=>q.material===m.uid)?.triangles===1);}
  await clear();a=await plane();await call('view.set',{index:0,focus:a.hash,mode:'edge'});await call('scene.select',{ids:[a.hash],mode:'edge'});at=await project(a.hash,[0,-40,0]);await menu(at);await page.getByRole('menuitem',{name:'Loop Selection',exact:true}).click();await page.mouse.move(...at);await page.waitForFunction(()=>!!frameEngine&&document.querySelector('#frame-polygon-guide path'));const cam=(await state()).view.camera;await page.mouse.down();await page.mouse.move(at[0]+35,at[1]+20,{steps:5});check('Loop ghost disappears during navigation',await page.locator('#frame-polygon-guide path').count()===0);await page.mouse.up();await state();check('Loop-hover drag orbits without selecting edges',(await state()).view.camera.some((v,i)=>Math.abs(v-cam[i])>1e-5)&&(await state()).selection.counts.every(v=>!v),(await state()).selection);await page.keyboard.press('Escape');check('Escape exits Loop Selection',!(await state()).selection.tool);
  await call('view.set',{index:2,focus:a.hash,mode:'vertex'});await call('scene.select',{ids:[a.hash],mode:'vertex'});at=await project(a.hash,[0,0,0]);await menu(at);await page.getByRole('menuitem',{name:'Line Cut',exact:true}).click();await page.mouse.click(...at,{button:'right'});check('Right click before the first cut opens the context menu',await page.locator('#menu').isVisible()&&!(await state()).selection.tool);await page.keyboard.press('Escape');await menu(at);await page.getByRole('menuitem',{name:'Line Cut',exact:true}).click();const v=await project(a.hash,[-40,-40,0]);await page.mouse.move(v[0]+3,v[1]-2);await page.mouse.click(v[0]+3,v[1]-2);await state();let points=await page.locator('#frame-polygon-guide polyline').getAttribute('points');check('Line Cut starts on the highlighted vertex exactly',Math.hypot(...points.split(' ')[0].split(',').map((x,i)=>+x-v[i]))<1e-5,{points,v});const endpoint=await project(a.hash,[40,0,0]);await page.mouse.click(...endpoint);await page.keyboard.press('Enter');await state();a=(await state()).objects.find(o=>o.type==='mesh');const cut=await raw(a.hash);check('Committed Line Cut reuses the highlighted endpoint without a nearby duplicate',cut.vertices.filter((_,i)=>i%3===0&&Math.hypot(...cut.vertices.slice(i,i+3).map((x,k)=>x-[-40,-40,0][k]))<1e-3).length===1&&a.mesh.triangles>2,{cut,mesh:a.mesh});await page.keyboard.press('Escape');
  for(const key of ['Escape','right']){await call('selection.soft',{enabled:true,radius:50});if(key==='Escape')await page.keyboard.press('Escape');else await page.mouse.click(...at,{button:'right'});await state();check(key+' disables Soft Selection',!(await call('diagnostics.softSelection',{id:a.hash,vertices:[0]})).enabled);await page.keyboard.press('Escape');}
  await clear();await call('scene.open',{url:'tests/scenes/october25-polygons.hash'});a=(await state()).objects[0];check('Supplied scene retains its original geometry digest',(await call('diagnostics.mesh',{id:a.hash,geometry:true})).positionsSHA256==='fa109d833f3ab98f3cef6d8f33561dd8576db77a9d9b50f093da954c4ff771c7');check('Supplied scene contains two oppositely wound shared edges',orientation(await raw(a.hash)).length===2,orientation(await raw(a.hash)));await call('scene.select',{ids:[a.hash],mode:'vertex',components:[]});await call('view.set',{index:2,focus:a.hash});at=await project(a.hash,[-95,50,80]);await call('selection.pick',{x:10,y:10,connected:true});check('Empty Select Connected retains the active mesh',(await state()).selection.objects.includes(a.hash),(await state()).selection);const geom=await raw(a.hash),face=geom.indices.slice(0,3),centroid=[0,1,2].map(k=>face.reduce((s,v)=>s+geom.vertices[v*3+k]/3,0));at=await project(a.hash,centroid);await measure('Surface-seeded Select Connected',800,()=>call('selection.pick',{x:at[0],y:at[1],connected:true}));check('Select Connected from a polygon interior reaches all seven vertices',(await state()).selection.counts[0]===7,(await state()).selection);
  await clear();a=await plane();await call('view.set',{index:0,focus:a.hash});const camera=await call('scene.create',{type:'render',params:{renderer:'Viewport',realtime:'off','resolution x':256,'resolution y':144}});await call('scene.create',{type:'infinite'});await call('scene.select',{ids:[camera.hash]});for(const kind of ['image','video']){await holdCameraReadback(page);await page.locator('#frameRender'+(kind==='image'?'Image':'Video')).click();const button=page.getByRole('button',{name:'Stop '+kind+' render',exact:true});await button.waitFor({state:'visible'});check(kind+' button becomes stop',await button.textContent()==='stop');await measure(kind+' export Stop',1500,async()=>{await button.click();await page.evaluate(()=>releaseCameraReadback());await page.waitForFunction(()=>!frameEngine.renderState().exportKind);});check(kind+' cancellation hides and stops the render',await page.evaluate(()=>{const s=frameEngine.renderState();return !s.running&&!s.visible;}));}
  const native=await call('diagnostics.frame',{frames:4});check('Viewport frames use native timestamps within budgets',native.timestampQueries&&native.frames.every(f=>f.cpuMs<100&&f.gpuMs<100),native);timings.push({name:'Polygon feedback frames',...native});await clear();return {pass:true,checks,timings};
 }catch(error){await page.mouse.up().catch(()=>{});return {pass:false,checks,timings,error:error.stack};}
}

// Delete context
export async function deleteContextChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),state=()=>call('scene.inspect'),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},clear=async()=>{const s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});},create=async()=>{await clear();let n=await call('mesh.create',{vertices:[-60,-20,0,-20,-20,0,-60,20,0,20,-20,0,60,-20,0,20,20,0],indices:[0,1,2,3,4,5]});const file=await call('scene.export',{includeData:true});await call('scene.open',{name:'delete.hash',base64:file.base64});n=(await state()).objects.find(n=>n.type==='mesh');await call('view.set',{index:2,single:true,mode:'object',focus:n.hash,pivot:false});return n;};
 try{
  for(const mode of ['vertex','edge','polygon']){const n=await create(),before=await call('diagnostics.mesh',{id:n.hash,geometry:true});await call('scene.select',{ids:[n.hash]});await call('view.set',{pivot:true});await call('transform.set',{channel:'position',axis:0,value:15});await call('view.set',{pivot:false});const pivot=await page.evaluate(()=>frameEngine.transformState.position);await call('scene.select',{ids:[n.hash],mode,...mode==='vertex'?{components:[0]}:{}});if(mode!=='vertex'){const xy=(await call('view.project',{point:mode==='edge'?[-40,-20,0]:[-47,-7,0]})).screen;await call('selection.pick',{x:xy[0],y:xy[1]});}await page.mouse.move(400,350);await page.locator('#frame-engine-canvas').focus();const start=performance.now();await page.keyboard.press('Delete');let now=await state(),owner=now.objects.find(o=>o.id===n.id);timings.push({name:'Polygon '+mode+' Delete',ms:performance.now()-start,limit:1500});check(mode+' Delete removes only incident/selected faces',owner?.type==='mesh'&&owner.mesh?.triangles===1&&owner.mesh.vertices===3,{objects:now.objects,selection:now.selection});await call('scene.select',{ids:[owner.hash],mode:'object'});check(mode+' Delete retains authored pivot',await page.evaluate(p=>frameEngine.transformState.position.every((v,i)=>Math.abs(v-p[i])<1e-5),pivot));check(mode+' Delete latency',timings.at(-1).ms<1500,timings.at(-1));await call('edit.history',{action:'undo'});const restored=await call('diagnostics.mesh',{id:n.hash,geometry:true});check(mode+' Delete Undo restores exact imported geometry',restored.positionsSHA256===before.positionsSHA256&&restored.indicesSHA256===before.indicesSHA256);await call('edit.history',{action:'redo'});check(mode+' Delete Redo restores result',(await state()).objects.find(o=>o.id===n.id)?.mesh?.triangles===1);}
  let n=await create();await call('scene.select',{ids:[n.hash],mode:'polygon'});await page.mouse.move(400,350);await page.locator('#frame-engine-canvas').focus();await page.keyboard.press('Control+a');await page.keyboard.press('Backspace');let now=await state(),empty=now.objects.find(o=>o.id===n.id);check('Deleting all faces retains an empty polygon owner',empty?.type==='mesh'&&!empty.mesh,now.objects);const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'empty.hash',base64:saved.base64});check('Empty polygon owner survives HASH',(await state()).objects.some(o=>o.hash===empty.hash&&o.type==='mesh'&&!o.mesh));
  n=await create();await call('scene.select',{ids:[n.hash],mode:'vertex',components:[]});await page.mouse.move(400,350);await page.keyboard.press('Delete');check('No mesh components selected deletes the selected polygon owner',!(await state()).objects.some(o=>o.hash===n.hash));await call('edit.history',{action:'undo'});check('Undo restores polygon owner deleted with empty component selection',(await state()).objects.some(o=>o.hash===n.hash&&o.mesh?.triangles===2));await call('scene.select',{ids:[n.hash],mode:'vertex'});await page.mouse.move(1100,300);await page.keyboard.press('Backspace');check('Pointer outside viewport deletes the polygon owner',!(await state()).objects.some(o=>o.hash===n.hash));
  const curve=await call('scene.create',{type:'circle'});await call('scene.convert',{id:curve.hash});await call('scene.select',{ids:[curve.hash],mode:'vertex',components:[]});await page.mouse.move(400,350);await page.keyboard.press('Delete');check('No spline controls selected deletes the selected spline owner',!(await state()).objects.some(o=>o.hash===curve.hash));await call('edit.history',{action:'undo'});check('Undo restores spline owner deleted with empty component selection',(await state()).objects.some(o=>o.hash===curve.hash));
  await clear();const car=await call('scene.create',{type:'car'});await page.locator('#tabAttributes').click();const field=page.locator('#attrContent [data-field="color preset"]');await field.focus();await page.mouse.move(400,350);await field.press('Delete');check('Focused attribute choice keeps Delete from deleting its object',(await state()).objects.some(o=>o.hash===car.hash));await page.mouse.move(1100,300);await field.press('Backspace');check('Focused attribute choice keeps Backspace outside viewport',(await state()).objects.some(o=>o.hash===car.hash));
  await clear();return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}

// Large delete
export async function largeDeleteChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 try{
  const N=1024,V=(N+1)**2,F=N*N*2,header=Buffer.from(`ply\nformat binary_little_endian 1.0\nelement vertex ${V}\nproperty float x\nproperty float y\nproperty float z\nelement face ${F}\nproperty list uchar uint vertex_indices\nend_header\n`),p=Buffer.alloc(V*12),ix=Buffer.alloc(F*13);for(let y=0;y<=N;y++)for(let x=0;x<=N;x++){const i=y*(N+1)+x;p.writeFloatLE(x,i*12);p.writeFloatLE(y,i*12+4);}let f=0;for(let y=0;y<N;y++)for(let x=0;x<N;x++){const a=y*(N+1)+x,b=a+1,c=a+N+2,d=a+N+1;for(const tri of [[a,b,c],[a,c,d]]){ix[f*13]=3;for(let k=0;k<3;k++)ix.writeUInt32LE(tri[k],f*13+1+k*4);f++;}}
  await writeFile(new URL('results/large-delete.ply',import.meta.url),Buffer.concat([header,p,ix]));const t=performance.now(),opened=await call('scene.open',{url:'tests/results/large-delete.ply'}),n=opened.objects.find(n=>n.mesh);timings.push({name:'36 MiB polygon import',ms:performance.now()-t,limit:15000});check('Deletion fixture exceeds former 32 MiB cap',V*12+F*12>32*1024*1024&&n.mesh.triangles===F,{vertices:V,triangles:F,bytes:V*12+F*12});check('Large fixture import latency',timings.at(-1).ms<15000,timings.at(-1));
  const original=await page.evaluate(async id=>{const r=await frameEngine.readGeometry(id),sha=async a=>Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',a)),v=>v.toString(16).padStart(2,'0')).join('');return {p:await sha(r.vertices),ix:await sha(r.indices)};},n.hash);
  for(const mode of ['vertex','edge','polygon']){const start=performance.now(),r=await call('mesh.edit',{id:n.hash,op:'delete',mode,...mode==='vertex'?{vertices:[0]}:mode==='edge'?{edges:['0:1']}:{faces:[0]}}),ms=performance.now()-start;timings.push({name:'36 MiB '+mode+' delete',ms,limit:15000});check('Large '+mode+' deletion completes within budget',ms<15000,{ms});check('Large '+mode+' deletion keeps expected counts',r.object.mesh.triangles===F-(mode==='vertex'?2:1)&&r.object.mesh.vertices===V-(mode==='vertex'?1:0),r.object.mesh);
   const verified=await page.evaluate(async({id,mode})=>{const r=await frameEngine.readGeometry(id);let invalid=0;for(const i of r.indices)if(i>=r.vertexCount)invalid++;return {invalid,finite:r.vertices.every(Number.isFinite),originReferenced:Array.from(r.indices.subarray(0,6))};},{id:r.object.hash,mode});check('Large '+mode+' result has valid canonical geometry',verified.invalid===0&&verified.finite,verified);
   await call('edit.history',{action:'undo'});const restored=await page.evaluate(async id=>{const r=await frameEngine.readGeometry(id),sha=async a=>Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',a)),v=>v.toString(16).padStart(2,'0')).join('');return {p:await sha(r.vertices),ix:await sha(r.indices)};},n.hash);check('Large '+mode+' Undo restores exact arrays',JSON.stringify(restored)===JSON.stringify(original));
  }
  const frames=await call('diagnostics.frame',{frames:3});check('Large edited scene renders with measured frames',frames.frames.length===3&&frames.frames.every(f=>Number.isFinite(f.cpuMs)),frames);await call('scene.delete',{ids:[n.hash]});return {pass:true,checks,timings,frames};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}

async function cageInteractionChecks(page) {
  const checks=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const check=(name,ok,detail)=>{assert.ok(ok,name+' '+JSON.stringify(detail));checks.push({name,pass:true});};
  try {
    await call('scene.new');
    await call('view.set',{index:2,single:true,mode:'edge',shading:'solid-wire',snap:true});
    await page.mouse.click(310,270,{button:'right'});
    const menu=await page.locator('#menu button').allTextContents();
    check('Empty scene omits component selection commands',!menu.some(s=>/Select Connected|Invert Selection/.test(s)),menu);
    await page.keyboard.press('Escape');
    const square=[[-50,-50,0],[50,-50,0],[50,50,0],[-50,50,0]];
    const data=await page.evaluate(points=>{
      const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),v=points.map(p=>K.addSplineVertex(d,p));
      v.forEach((a,i)=>K.addSplineSegment(d,q,a,v[(i+1)%4]));
      return d;
    },square);
    for(const storage of ['auto','texture','spline']){
      await call('scene.new');
      const spline=storage==='spline';
      await call('view.set',{index:2,single:true,mode:'object'});
      const n=await call(spline?'scene.create':'mesh.create',spline?{type:'spline'}:{storage,vertices:square.flat(),indices:[0,1,2,0,2,3]});
      const id=n.hash;
      if(spline)await call('spline.replace',{id,data});
      await call('view.set',{index:2,single:true,focus:id,mode:'polygon',shading:'solid-wire',snap:true});
      await call('scene.select',{ids:[id],mode:'polygon',components:[]});
      const project=async point=>(await call('view.project',{id,point})).screen;
      const edge=await project([0,-50,0]),vertex=await project(square[0]);
      async function hover(point,offset,label){
        await page.mouse.move(point[0]+offset[0],point[1]+offset[1]);
        await page.waitForFunction(([x,y])=>{
          const marker=document.querySelector('#frame-spline-insert');
          return !marker.hidden&&Math.hypot(parseFloat(marker.style.left)-x,parseFloat(marker.style.top)-y)<1;
        },point,{timeout:2000});
        check(storage+' '+label,true);
      }
      await page.mouse.click(...edge,{button:'right'});
      await page.getByRole('menuitem',{name:'Line Cut',exact:true}).click({timeout:2500});
      await hover(edge,[0,5],'Line Cut previews an edge in polygon mode');
      await hover(vertex,[-3,4],'Line Cut previews a vertex outside the face');
      await page.keyboard.press('Escape');
      if(spline){
        await call('scene.select',{ids:[id],mode:'vertex',components:[Object.keys(data.vertices)[2]]});
        await page.keyboard.down('Control');
        await hover(vertex,[4,3],'Ctrl previews the active vertex');
        await hover(edge,[0,6],'Ctrl previews the active edge');
        await page.mouse.down();await page.mouse.up();await page.keyboard.up('Control');
        const d=(await call('spline.inspect',{id})).data;
        check('Ctrl splits at the preview and connects the new vertex',Object.values(d.vertices).some(([x,y])=>Math.abs(x)<.02&&Math.abs(y+50)<.001)&&Object.keys(d.segments).length===6,d);
        await call('edit.history',{action:'undo'});
        await page.keyboard.down('Control');
        const freePoint=await project([5,5,0]);
        await page.mouse.move(...freePoint);await page.mouse.down();
        await page.keyboard.press('Escape');await page.mouse.up();
        const cancelled=(await call('spline.inspect',{id})).data;
        check('Escape cancels an unfinished Ctrl extension',Object.keys(cancelled.vertices).length===4&&
          Object.keys(cancelled.segments).length===4,cancelled);
        await page.mouse.click(...freePoint);
        await call('scene.inspect');
        await hover(vertex,[4,3],'Ctrl keeps snapping after a free point');
        await page.mouse.down();await page.mouse.up();await page.keyboard.up('Control');
        const connected=(await call('spline.inspect',{id})).data;
        const first=Object.keys(data.vertices)[0];
        check('Continued Ctrl drawing reuses the snapped vertex',Object.keys(connected.vertices).length===5&&
          Object.values(connected.segments).some(e=>[e.a,e.b].includes(first)&&(!data.vertices[e.a]||!data.vertices[e.b])),connected);
        await call('edit.history',{action:'undo'});
        await call('edit.history',{action:'undo'});
      }
      await call('view.set',{mode:'edge',snap:false});
      const key=spline?Object.keys(data.segments)[0]:'0:1';
      for(const modifier of ['Shift','Control']){
        await call('scene.select',{ids:[id],mode:'edge',...spline?{components:[key]}:{}});
        if(!spline)await call('selection.pick',{x:edge[0],y:edge[1]});
        await call('diagnostics.frame',{frames:2});
        const at=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move1').suggested);
        await page.mouse.move(...at);await page.keyboard.down(modifier);await page.mouse.down();
        await page.mouse.move(at[0],at[1]-40,{steps:5});await page.mouse.up();await page.keyboard.up(modifier);
        await page.waitForFunction(()=>!frameEngine.transforming);
        await call('scene.inspect');
        const changed=spline?Object.keys((await call('spline.inspect',{id})).data.segments).length>4:(await call('diagnostics.mesh',{id})).triangles===4;
        check(storage+' '+modifier+' edge drag changes topology',changed);
        await call('edit.history',{action:'undo'});
        const restored=await page.evaluate(([id,spline])=>spline?[...FrameSpline.selection(id)]:frameEngine.polygonSelection(id).then(s=>s.edges),[id,spline]);
        check(storage+' '+modifier+' Undo restores selected edge',restored.length===1&&restored[0]===key,restored);
      }
    }
    return {pass:true,checks};
  } catch(error){return {pass:false,checks,error:error.stack};}
}

export const polygonToolsBrowserStages = [
  {id: "cageInteraction", run: cageInteractionChecks, isolated: true},
  {id: "polygonToolGestures", run: polygonToolGesturesChecks, script: true},
  {id: "splineLineCutBrowser", run: splineLineCutBrowserChecks, script: true},
  {id: "polygonFeedback", run: polygonFeedbackChecks},
  {id: "deleteContext", run: deleteContextChecks},
  {id: "largeDelete", run: largeDeleteChecks},
];

export const polygonToolsBrowserChecks = (options = {}) => runBrowserSuite("polygon-tools-browser", polygonToolsBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("polygon-tools-browser", polygonToolsBrowserStages, {cli: true, reportFile: "polygon-tools-browser.json"}));
}
