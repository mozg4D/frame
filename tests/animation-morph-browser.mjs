import {ensureMaterialGallery} from './scenes/generate-material-gallery.mjs';
import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import {fileURLToPath} from "node:url";
import {readFile} from "node:fs/promises";
import assert from "node:assert/strict";
import {buildSkinnedBendGLB} from './scenes/skinned-bend.mjs';
import {anatomyData, anatomyPoint, fingerPoses} from "./scenes/morph-anatomy.mjs";

// Morph trajectories
export async function morphTrajectoryChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},clear=async()=>{await call('render.stop');const s=await call('scene.inspect');if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});};
 try{
  const golden=JSON.parse(await readFile(new URL('./scenes/morph-r248-reference.json',import.meta.url),'utf8')),parity=await page.evaluate(g=>{const outputs=g.samples.map(s=>frameWasm.morphEvaluate(g.model,s.values)),inverse=frameWasm.morphInverse(g.model,g.targets,{tolerance:1e-6});return {outputs,inverse};},golden),maxError=Math.max(...golden.samples.flatMap((sample,i)=>Object.entries(sample.points).flatMap(([id,p])=>p.map((v,a)=>Math.abs(v-parity.outputs[i][id][a])))));
  check('Arc/Spline composition matches unchanged main r248 numerical reference',maxError<1e-10,{maxError,source:golden.source});check('Bounded IK matches unchanged main r248 solver',parity.inverse.converged&&Math.max(...parity.inverse.values.map((v,i)=>Math.abs(v-golden.inverse.values[i])))<1e-9,{actual:parity.inverse,expected:golden.inverse});
  for(const kind of ['mesh','spline_patch']){
   await clear();const base=[0,0,10,100,0,0,0,100,0];let n,key,data;
   if(kind==='mesh'){n=await call('mesh.create',{vertices:base,indices:[0,1,2]});key='0';}
   else{n=await call('scene.create',{type:'spline_patch'});data=await page.evaluate(base=>{const K=FrameSpline.K(),d=K.createSplineData(),ids=[];for(let i=0;i<3;i++)ids.push(K.addSplineVertex(d,base.slice(i*3,i*3+3)));const q=K.addSplineSequence(d);for(let i=0;i<3;i++)K.addSplineSegment(d,q,ids[i],ids[(i+1)%3]);d.sequences[0].closed=true;return d;},base);await call('spline.replace',{id:n.hash,data});key='v:'+Object.keys(data.vertices)[0];}
   const other=await call('scene.create',{type:'group',name:'Scene animation'});await call('animation.key',{id:other.hash,path:'position',frame:0,value:[0,0,0]});await call('animation.key',{id:other.hash,path:'position',frame:120,value:[120,0,0]});await call('animation.seek',{frame:30});
   await call('morph.edit',{id:n.hash,action:'create'});const added=await call('morph.edit',{id:n.hash,action:'add',name:'Trajectory'}),pose=added.tag.poses[0],path='pose:'+pose.id+':'+key;
   const state=await call('animation.inspect');check(kind+' Edit isolates the pose timeline and scene channels',state.frame===50&&state.total===100&&!(await call('animation.inspect',{id:other.hash})).channels.length);
   await call('scene.select',{ids:[n.hash],mode:'vertex',components:[kind==='mesh'?0:key.slice(2)]});await call('animation.inspect');const visible=await page.evaluate(()=>frameCurvesChannels());check(kind+' Curves shows only the selected point XYZ trajectories',visible.length===3&&visible.every(ch=>ch.path===path),{visible:visible.map(ch=>ch.path)});
   await call('animation.key',{id:n.hash,path,frame:0,value:[0,0,10],interpolation:'hard'});await call('animation.key',{id:n.hash,path,frame:100,value:[0,100,10],interpolation:'hard'});
   await page.evaluate(({id,path})=>{const before=snapshot(),track=frameGetTrack(id,path);for(const f of [0,100])frameSetMode(track,track.keys.get(f),1,'soft');frameWriteAxisHandle(track,track.keys.get(0),1,'out',[100/3,80]);frameWriteAxisHandle(track,track.keys.get(100),1,'in',[-100/3,0]);delete track._frames;frameCurvesChanged();checkpoint(before);},{id:n.id,path});
   await call('animation.seek',{frame:50});const points=async()=>kind==='mesh'?await page.evaluate(async hash=>Array.from((await frameEngine.readGeometry(hash)).vertices),n.hash):Object.values((await call('spline.inspect',{id:n.hash})).data.vertices).flat();
   let p=await points();check(kind+' native trajectory tangents give the r248 cubic midpoint',Math.abs(p[1]-80)<1e-5&&Math.abs(p[0])<1e-5&&Math.abs(p[2]-10)<1e-5,{point:p.slice(0,3)});check(kind+' an edited trajectory leaves unrelated points unchanged',p.slice(3).every((v,i)=>Math.abs(v-base[i+3])<1e-5));
   let rejected=false;try{await call('animation.key',{id:n.hash,path,frame:101,value:[0,0,10]});}catch{rejected=true;}let seekRejected=false;try{await call('animation.seek',{frame:101});}catch{seekRejected=true;}check(kind+' pose authoring bounds stay at 0..100',rejected&&seekRejected&&(await call('animation.inspect')).total===100);
   await call('morph.edit',{id:n.hash,action:'set',values:{Trajectory:50}});p=await points();const scene=await call('animation.inspect');check(kind+' Solve uses the same edited trajectory',Math.abs(p[1]-80)<1e-5,{point:p.slice(0,3)});check(kind+' leaving Edit restores the scene timeline and its channels',scene.frame===30&&scene.total===120&&(await call('animation.inspect',{id:other.hash})).channels.length===1);
   const digest=await call('diagnostics.mesh',{id:n.hash,geometry:true});await call('morph.edit',{id:n.hash,action:'mode',mode:'Edit'});await call('animation.seek',{frame:25});const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'morph-trajectories.hash',base64:saved.base64});
   const reopenedDigest=await call('diagnostics.mesh',{id:n.hash,geometry:true}),reopenedState=await call('animation.inspect');check(kind+' saving during Edit preserves authored trajectories and the scene pose',reopenedDigest.positionsSHA256===digest.positionsSHA256&&reopenedState.frame===30,{before:digest,after:reopenedDigest,animation:reopenedState,tag:(await call('morph.edit',{id:n.hash,action:'inspect'})).tag,points:await points()});
   const restored=await call('morph.edit',{id:n.hash,action:'inspect'});check(kind+' HASH preserves native tangent metadata',restored.tag.poses[0].nativeCurves&&restored.tag.poses[0].curveMeta['point:'+(kind==='mesh'?'0':key.slice(2))].some(([f,k])=>f===0&&Math.abs(k.hout[1]-80)<1e-8));
   await call('morph.edit',{id:n.hash,action:'set',values:{Trajectory:0}});await call('view.set',{index:2,single:true,mode:'vertex',focus:n.hash,coordinates:'world',snap:false,quantize:false});await call('scene.select',{ids:[n.hash],mode:'vertex',components:[kind==='mesh'?0:key.slice(2)]});const from=(await call('view.project',{id:n.hash,point:[0,0,10]})).screen,to=(await call('view.project',{id:n.hash,point:[0,80,10]})).screen,handle=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move1')?.suggested);if(!handle)throw Error('Missing Y gizmo');const start=performance.now();await page.mouse.move(...handle);await page.mouse.down();await page.mouse.move(handle[0]+to[0]-from[0],handle[1]+to[1]-from[1],{steps:5});await call('diagnostics.frame',{frames:2});const live=await call('scene.inspect'),value=live.objects.find(o=>o.hash===n.hash).tags.find(t=>t.kind==='morph').params.Trajectory;p=await points();check(kind+' live IK follows the edited cubic trajectory',Math.abs(value-50)<.1&&Math.abs(p[1]-80)<.1,{value,point:p.slice(0,3),selection:live.selection});await page.mouse.up();await call('scene.inspect');const ms=performance.now()-start;timings.push({name:kind+' trajectory IK',ms,budget:2000});check(kind+' trajectory IK latency',ms<2000,{ms});await call('edit.history',{action:'undo'});check(kind+' trajectory IK Undo restores the weight',(await call('morph.edit',{id:n.hash,action:'inspect'})).tag.params.Trajectory===0);
   await call('morph.edit',{id:n.hash,action:'mode',mode:'Modelling'});const topoStart=performance.now();
   if(kind==='mesh'){const edited=await call('mesh.edit',{id:n.hash,op:'addPoint',edge:'0:1',t:.5});n={...n,hash:edited.id};await call('morph.edit',{id:n.hash,action:'set',values:{Trajectory:50}});p=await points();check('Polygon topology retains existing trajectories and gives new points inherited motion',p.length===12&&Math.abs(p[1]-80)<1e-5&&p.slice(3,9).every((v,i)=>Math.abs(v-base[i+3])<1e-5)&&p.every(Number.isFinite),{vertices:p});await call('edit.history',{action:'undo'});await call('edit.history',{action:'undo'});n=(await call('scene.inspect')).objects.find(o=>o.type==='mesh');check('Polygon topology Undo restores the old logical controls',n.mesh.vertices===3);}
   else{const old=(await call('spline.inspect',{id:n.hash})).data,next=structuredClone(old);await page.evaluate(d=>{const K=FrameSpline.K();K.splitSplineSegment(d,Object.keys(d.segments)[0],.5);return d;},next).then(async d=>{await call('spline.replace',{id:n.hash,data:d});});await call('morph.edit',{id:n.hash,action:'set',values:{Trajectory:50}});const now=(await call('spline.inspect',{id:n.hash})).data;check('Spline topology retains existing trajectories and inherits new controls',Object.keys(now.vertices).length===4&&Math.abs(now.vertices[key.slice(2)][1]-80)<1e-5&&Object.values(now.vertices).flat().every(Number.isFinite),now.vertices);}
   const topologyMs=performance.now()-topoStart;timings.push({name:kind+' Morph topology adaptation',ms:topologyMs,budget:2500});check(kind+' topology adaptation latency',topologyMs<2500,{ms:topologyMs});
  }
  await clear();const ui=await call('mesh.create',{vertices:[0,0,10,100,0,0,0,100,0],indices:[0,1,2]});await call('morph.edit',{id:ui.hash,action:'create'});await page.evaluate(()=>render());await page.locator(`[data-id="${ui.id}"] [data-tag="0"]`).click();await page.locator('[data-mode="Edit"]').click();await page.locator('#morph-add').click();await call('animation.inspect');let uiTag=(await call('morph.edit',{id:ui.hash,action:'inspect'})).tag;const uiPose=uiTag.poses[0];check('Native Add Morph creates the original Spline trajectory pose',uiPose.nativeCurves&&uiPose.interpolation==='Spline'&&uiPose.min===0&&uiPose.max===100);
  await call('scene.select',{ids:[ui.hash],mode:'vertex',components:[0]});await call('animation.seek',{frame:0});await page.locator(`[data-id="${ui.id}"] [data-tag="0"]`).click();const row=page.locator('[data-morph="'+uiPose.id+'"]');await row.click({button:'right'});await page.getByText('Set morph key',{exact:true}).click();await call('animation.inspect');const uiPath='pose:'+uiPose.id+':0';check('Set morph key records only selected component trajectories',(await call('animation.inspect',{id:ui.hash})).channels.find(ch=>ch.path===uiPath)?.track.keys.some(([f])=>f===0));await call('animation.seek',{frame:100});await call('transform.set',{channel:'position',axis:1,value:100,coordinates:'world'});await row.click({button:'right'});await page.getByText('Set morph key',{exact:true}).click();await call('animation.inspect');await call('edit.history',{action:'undo'});check('Morph key Undo restores the authoring curves',!(await call('animation.inspect',{id:ui.hash})).channels.find(ch=>ch.path===uiPath)?.track.keys.some(([f])=>f===100));await call('edit.history',{action:'redo'});check('Morph key Redo restores the authored endpoint',(await call('animation.inspect',{id:ui.hash})).channels.find(ch=>ch.path===uiPath)?.track.keys.some(([f])=>f===100));await page.locator('[data-mode="Solve"]').click();await call('animation.inspect');await call('edit.history',{action:'undo'});check('Undo leaving Edit restores the isolated pose editor',await page.evaluate(()=>!!frameCurves.morphPose&&timelineTotal===100&&timelineFrame===100));await call('edit.history',{action:'redo'});check('Redo leaving Edit restores the scene animation',await page.evaluate(()=>!frameCurves.morphPose&&timelineTotal===120));await call('morph.edit',{id:ui.hash,action:'set',values:{[uiPose.name]:100}});const uiPoints=await page.evaluate(async hash=>Array.from((await frameEngine.readGeometry(hash)).vertices),ui.hash);check('Native Edit move and Set morph key persist in Solve',Math.abs(uiPoints[1]-100)<1e-5,{point:uiPoints.slice(0,3)});
  await call('morph.edit',{id:ui.hash,action:'mode',mode:'Modelling'});await call('view.set',{index:2,single:true,focus:ui.hash,mode:'edge',coordinates:'world'});await call('scene.select',{ids:[ui.hash],mode:'edge'});const at=(await call('view.project',{id:ui.hash,point:[50,0,5]})).screen;await call('selection.pick',{x:at[0],y:at[1]});const shiftHandle=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move0')?.suggested);if(!shiftHandle)throw Error('Missing Morph extrusion gizmo');const shiftStarted=performance.now();await page.keyboard.down('Shift');await page.mouse.move(...shiftHandle);await page.mouse.down();await page.mouse.move(shiftHandle[0]+35,shiftHandle[1],{steps:4});await page.mouse.up();await page.keyboard.up('Shift');const shiftState=await call('scene.inspect'),extruded=shiftState.objects.find(n=>n.hash===ui.hash);check('Modelling Shift drag adapts Morph to the new topology',extruded.mesh.vertices===5&&(await call('morph.edit',{id:ui.hash,action:'inspect'})).tag.vertexIds?.length===5,{mesh:extruded.mesh,selection:shiftState.selection,error:await page.locator('#frame-engine-canvas').getAttribute('data-operation-stack'),undo:await page.locator('#frame-engine-canvas').getAttribute('data-undo')});await call('edit.history',{action:'undo'});let reverted=await call('morph.edit',{id:ui.hash,action:'inspect'});check('Native geometry Undo restores Morph control mapping and topology',reverted.object.mesh.vertices===3&&(!reverted.tag.vertexIds||reverted.tag.vertexIds.length===3),reverted.tag.vertexIds);await call('edit.history',{action:'redo'});reverted=await call('morph.edit',{id:ui.hash,action:'inspect'});check('Native geometry Redo restores adapted Morph controls',reverted.object.mesh.vertices===5&&reverted.tag.vertexIds.length===5,reverted.tag.vertexIds);const shiftMs=performance.now()-shiftStarted;timings.push({name:'Morph native extrusion and history',ms:shiftMs,budget:2500});check('Morph extrusion and history complete within 2.5 s',shiftMs<2500,{ms:shiftMs});
  await call('morph.edit',{id:ui.hash,action:'add',name:'Second'});await call('morph.edit',{id:ui.hash,action:'mode',mode:'Solve'});await call('morph.edit',{id:ui.hash,action:'mode',mode:'Edit'});await page.evaluate(async id=>{const n=node(id),p=FrameMorph.tagOf(n).poses[0];await Promise.all([FrameMorph.openPose(n,p),FrameMorph.openPose(n,p)]);},ui.id);await call('animation.seek',{frame:25});check('Overlapping pose switches retain the original scene channels',await page.evaluate(()=>[...FrameMorph.sceneChannels().values()].every(tracks=>[...tracks.keys()].every(path=>!path.startsWith('pose:')))&&frameCurves.morphPose.saved.total===120));await call('morph.edit',{id:ui.hash,action:'mode',mode:'Solve'});check('Leaving a rapidly switched pose restores the scene timeline',(await call('animation.inspect')).total===120&&!(await call('animation.inspect',{id:ui.hash})).channels.some(ch=>ch.path.startsWith('pose:')));
  await page.evaluate(async id=>{const n=node(id),p=FrameMorph.tagOf(n).poses[0];await Promise.all([FrameMorph.openPose(n,p),FrameMorph.mode(n,'Solve')]);},ui.id);check('Leaving Edit during a pending pose switch keeps the requested Solve mode',await page.evaluate(id=>!frameCurves.morphPose&&FrameMorph.tagOf(node(id)).params.mode==='Solve'&&timelineTotal===120,ui.id));
  // A menu key and a region edit share the exact pose coordinate. Moving
  // the interval relocates track times without changing authored positions.
  await clear();
  const triangle=await call('mesh.create',{vertices:[0,0,10,100,0,0,0,100,0],indices:[0,1,2]});
  const id=triangle.hash,edit=args=>call('morph.edit',{id,...args});
  const read=async()=>(await edit({action:'inspect'})).tag.poses[0],step=1e-25;
  await edit({action:'create'});
  await edit({action:'add',name:'Touch',interpolation:'Linear'});
  await edit({action:'key',frame:0,regions:[],min:0,max:step});
  await edit({action:'mode',mode:'Edit'});
  const pose=await read(),path='pose:'+pose.id+':0';
  await call('scene.select',{ids:[id],mode:'vertex',components:[0]});
  await call('animation.seek',{frame:51});
  await page.locator('[data-id="'+triangle.id+'"] [data-tag="0"]').click();
  await call('transform.set',{channel:'position',axis:1,value:5,coordinates:'world'});
  await page.locator('[data-morph="'+pose.id+'"]').click({button:'right'});
  await page.getByText('Set morph key',{exact:true}).click();
  const track=(await call('animation.inspect',{id})).channels.find(ch=>ch.path===path)?.track;
  check('Menu records the selected Morph point at 51 percent',track?.keys.some(([f])=>f===51),track);
  await edit({action:'mode',mode:'Solve'});
  const positions=async expected=>{
    const p=await read(),q=p.keys.map(k=>k.q);
    check('Distinct keys preserve original pose units',q.length===expected.length&&expected.every((v,i)=>q[i]===v),q);
  };
  const put=(frame,y)=>edit({action:'key',frame,values:{Touch:frame},regions:[
    {controls:['0'],center:[0,0,10],axis:[0,0,1],angle:0,position:[0,y,0],referenceFrame:true}
  ]});
  const verify=async y=>{
    const pos=(await call('mesh.inspect',{id,vertices:[0]})).vertices[0].position;
    check('Curves samples the authored Morph key',Math.abs(pos[1]-y)<1e-6,pos);
  };
  const first=[0,step*.51],next=[...first,step*.52];
  await positions(first);
  await put(51,8);await positions(first);await verify(8);
  await put(52,9);await positions(next);await verify(9);
  await edit({action:'options',max:step*2,values:{Touch:25.5}});
  await verify(8);
  await call('scene.open',{name:'curve.hash',base64:(await call('scene.export',{includeData:true})).base64});
  const frames=(await read()).curveMeta['point:0'].map(([f])=>f);
  check('HASH keeps the fractional Morph key',frames.length===3&&frames[1]===25.5&&frames[2]===26,frames);
  await edit({action:'mode',mode:'Edit'});
  await call('animation.key',{id,path,frame:50,value:[0,12,10],interpolation:'hard'});
  await edit({action:'mode',mode:'Solve'});
  await positions([...next,step]);await verify(8);
  return {pass:true,checks,timings};
 }catch(error){await page.mouse.up();await page.screenshot({path:fileURLToPath(new URL('./results/morph-trajectories-failure.png',import.meta.url))}).catch(()=>{});return {pass:false,checks,timings,error:error.stack};}
}

// Animation transaction
  // Native events and production history in the suite's isolated browser scene.

export async function animationTransactionBrowserChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,...detail?{detail}:{}});assert.ok(pass,name+': '+JSON.stringify(detail));};
 try{
  await call('render.stop');await call('scene.new');const object=await call('scene.create',{type:'cube',name:'Animation transaction'});
  for(const [frame,value]of [[0,[0,0,0]],[20,[100,60,20]],[40,[40,90,50]]])await call('animation.key',{id:object.hash,path:'position',frame,value,interpolation:'soft'});
  await call('animation.seek',{frame:0});await call('scene.select',{ids:[object.hash]});await call('view.set',{index:2,single:true,mode:'object',focus:object.hash});
  await page.locator('[data-curves-toggle="position"]').click();await page.waitForFunction(()=>frameCurves.open&&!frameCurves.raf&&frameCurves.channels.length===3);
  const tracks=async()=>JSON.stringify((await call('animation.inspect',{id:object.hash})).channels),before=await tracks();
  const point=await page.evaluate(()=>{const c=frameCurves,r=c.canvas.getBoundingClientRect();return {x:r.x+c.xy(7,0)[0],y:r.y+c.plot.bottom+4,depth:frameSessionHistory(2).undoDepth,revision:frameAnimationRevision};});
  const started=performance.now();await page.keyboard.down('Control');try{await page.mouse.click(point.x,point.y);}finally{await page.keyboard.up('Control');}
  const trajectory=await call('animation.trajectory',{id:object.hash}),after=await tracks(),ms=performance.now()-started;
  timings.push({operation:'Native Ctrl-click position insertion',ms,budgetMs:1500});check('Native Ctrl-click insertion completes within 1500 ms',ms<1500,{ms});
  check('Actual pointer event inserts the native position key',trajectory.keys.map(k=>k.frame).join(',')==='0,7,20,40',trajectory.keys);
  const ui=await page.evaluate(()=>({depth:frameSessionHistory(2).undoDepth,revision:frameAnimationRevision,selected:frameCurves.selection.map(x=>({...x}))}));
  check('Native insertion has one checkpoint, revision and XYZ selection',ui.depth===point.depth+1&&ui.revision===point.revision+1&&ui.selected.length===3&&ui.selected.every(s=>s.f===7),ui);
  await page.waitForFunction(()=>document.querySelector('.frame-motion[data-view="2"] [data-frame="7"]:not([data-side])'));
  check('Existing motion-path renderer displays the new key',await page.locator('.frame-motion[data-view="2"] [data-frame="7"]:not([data-side])').count()===1);
  await call('edit.history',{action:'undo'});check('Native Undo restores exact authored keys and tangents',await tracks()===before);
  await call('edit.history',{action:'redo'});check('Native Redo restores the inserted key and adjacent tangents',await tracks()===after);
  await call('edit.history',{action:'undo'});
  for(const mode of ['mutate','evaluate']){
   const failure=await page.evaluate(({hash,mode})=>{const n=nodes.find(n=>n.nativeHash===hash),track=frameGetTrack(n.id,'position'),before=JSON.stringify(frameSerializeChannels()),state=snapshot(),histState=()=>JSON.stringify([frameSessionHistory(2),frameSessionHistory(22,{branchKind:1}).rows,frameSessionHistory(22,{branchKind:0}).rows]),history=histState(),epoch=FrameAuthorData.epoch,revision=frameAnimationRevision,original=frameEvaluateAnimation;let calls=0,error=null;
    if(mode==='evaluate')frameEvaluateAnimation=function(frame){original(frame);if(++calls===1)throw Error('native evaluation regression fault');};
    try{frameAnimationTransaction([{h:n.id,path:'position'}],()=>{frameInsertCurveKey(track,11,0);frameSetKeyComponent(track,track.keys.get(11),0,333);n.params['size x']=177;if(mode==='mutate')throw Error('native mutation regression fault');});}catch(e){error=e.message;}finally{frameEvaluateAnimation=original;}
    return {mode,error,before,after:JSON.stringify(frameSerializeChannels()),historySame:history===histState(),size:nodes.find(q=>q.nativeHash===hash).params['size x'],expectedSize:FrameHash.openSnapshot(state).nodes.find(q=>q.nativeHash===hash).params['size x'],epochChanged:epoch!==FrameAuthorData.epoch,revisionChanged:revision<frameAnimationRevision,busy:frameUITransaction,calls};
   },{hash:object.hash,mode});
   await call('scene.inspect');check('Native '+mode+' failure restores keys, tangents, attributes and existing Redo',failure.error==='native '+(mode==='mutate'?'mutation':'evaluation')+' regression fault'&&failure.before===failure.after&&failure.historySame&&failure.size===failure.expectedSize&&failure.epochChanged&&failure.revisionChanged&&failure.busy===0&&(mode!=='evaluate'||failure.calls===1),failure);
  }
  await call('edit.history',{action:'redo'});check('Redo remains usable after both failed native edits',await tracks()===after);
  const material=await call('material.create',{name:'Rollback current material',params:{rough:20}});
  await call('animation.key',{id:object.hash,path:'param:size x',frame:0,value:100});await call('animation.key',{id:'mat:'+material.uid,path:'material:rough',frame:0,value:20});
  const current=await page.evaluate(({hash,uid})=>{const n=nodes.find(n=>n.nativeHash===hash),owner='mat:'+uid;frameWriteAttribute(n.id,'param:size x',999);frameWriteAttribute(owner,'material:rough',99);frameEngine.animationTransform(hash,'position',[9,8,7]);const affine=frameEngine.pluginLocal(hash);affine[4]+=.125;frameEngine.pluginSetLocal(hash,affine);const before={frame:JSON.stringify(frameEngine.uiFrames().find(f=>f.hash===hash)),size:n.params['size x'],rough:frameTarget(owner).rough,channels:JSON.stringify(frameSerializeChannels())};let error;try{frameAnimationTransaction([{h:n.id,path:'position'}],()=>{frameInsertCurveKey(frameGetTrack(n.id,'position'),13,0);n.params['size x']=123;throw Error('current-value regression fault');});}catch(e){error=e.message;}return {error,before,after:{frame:JSON.stringify(frameEngine.uiFrames().find(f=>f.hash===hash)),size:node(n.id).params['size x'],rough:frameTarget(owner).rough,channels:JSON.stringify(frameSerializeChannels())}};},{hash:object.hash,uid:material.uid});
  await call('scene.inspect');check('Native failed edit preserves exact unkeyed affine matrix, parameter and material instead of sampled values',current.error==='current-value regression fault'&&JSON.stringify(current.before)===JSON.stringify(current.after),current);
  const frame=await call('diagnostics.frame',{frames:6});timings.push({operation:'Native animation frame sample',frames:frame.frames});check('Native motion paths retain bounded CPU/GPU frame times',frame.timestampQueries&&frame.frames.every(f=>f.cpuMs<50&&f.gpuMs<100),frame);
  await call('scene.new');const sphere=await call('scene.create',{type:'sphere'});
  for(const [path,value] of [['param:diameter',80],['param:angle approximation',20],['position',[2,4,6]]])await call('animation.key',{id:sphere.hash,path,frame:0,value});
  await call('scene.select',{ids:[sphere.hash]});await page.locator('#tabAttributes').click();
  const field=key=>page.locator('#attrContent input[data-field="'+key+'"]'),label=key=>field(key).locator('xpath=ancestor::*[contains(@class,"attr-row")][1]').locator('.attr-lab');
  const visible=()=>page.evaluate(()=>frameCurvesChannels().map(c=>c.path+'|'+c.axis));
  const appendStart=performance.now();
  await label('diameter').click();check('Plain attribute opens its own curve',(await visible()).join()==='param:diameter|0');
  await label('angle approximation').click({modifiers:['Shift']});await label('angle approximation').click({modifiers:['Shift']});
  check('Shift-click appends an attribute once',(await visible()).join()==='param:diameter|0,param:angle approximation|0');
  await label('diameter').click();await field('angle approximation').click({modifiers:['Shift']});
  check('Shift-click of an unfocused numeric field preserves the previous channel',(await visible()).length===2);
  await page.locator('[data-curves-toggle="position"]').click({modifiers:['Shift']});
  check('Shift-click of a transform label adds its three animated axes',(await visible()).length===5);
  check('Attribute gestures complete within 3 seconds',performance.now()-appendStart<3000);
  await page.evaluate(()=>frameShowCurves(false));
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}finally{await page.keyboard.up('Control');await page.mouse.up();}
}

// Animation feedback
export async function animationFeedbackChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),state=()=>call('scene.inspect'),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},near=(a,b,eps=1e-6)=>a.length===b.length&&a.every((v,i)=>Math.abs(v-b[i])<eps),clear=async()=>{const s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});},measure=async(name,limit,fn)=>{const start=performance.now(),result=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return result;};
 try{
  await clear();const cube=await call('scene.create',{type:'cube'});for(const axis of [0,1,2])await call('transform.set',{channel:'position',axis,value:-50});await call('view.set',{index:2,single:true,shading:'solid',mode:'object',focus:cube.hash});
  for(const [frame,value]of [[0,[-100,0,0]],[10,[0,60,0]],[20,[100,0,0]]])await call('animation.key',{id:cube.hash,path:'position',frame,value,interpolation:'soft'});
  await call('animation.seek',{frame:10});const count=(await state()).objects.length;
  let trajectory=await call('animation.trajectory',{id:cube.hash});check('trajectory reads native key vertices',trajectory.keys.length===3&&near(trajectory.keys[1].position,[0,60,0]),trajectory);
  const path=page.locator('.frame-motion[data-view="2"]');check('selected animation is visible as an editable path',await path.locator('[data-motion-owner]').count()===1&&await path.locator('[data-motion-key]:not([data-side])').count()===3);
  check('path ticks represent frames between keys',await path.locator('[data-motion-frame="5"]').count()===1);
  check('viewport trajectory creates no browser objects',(await state()).objects.length===count);
  const identity=()=>page.evaluate(()=>[...document.querySelectorAll('.frame-motion')].map(s=>s.innerHTML));const before=JSON.stringify(await identity());await call('view.set',{single:false});check('motion paths appear in every viewport',await page.locator('.frame-motion:visible').count()===4);await call('view.set',{single:true,index:2});
  const key=path.locator('[data-frame="10"]:not([data-side])'),box=await key.boundingBox(),from=[box.x+box.width/2,box.y+box.height/2];await page.mouse.move(...from);await page.mouse.down();await page.mouse.move(from[0]+36,from[1]-24,{steps:4});await page.mouse.up();await state();
  trajectory=await call('animation.trajectory',{id:cube.hash});const moved=trajectory.keys[1].position;check('dragging a path vertex edits position at the same frame',moved[0]>0&&moved[1]>60&&trajectory.keys.map(k=>k.frame).join(',')==='0,10,20',trajectory);
  await call('edit.history',{action:'undo'});check('path vertex Undo restores native values',near((await call('animation.trajectory',{id:cube.hash})).keys[1].position,[0,60,0]));await call('edit.history',{action:'redo'});check('path vertex Redo restores movement',near((await call('animation.trajectory',{id:cube.hash})).keys[1].position,moved));
  const tangent=path.locator('[data-frame="10"][data-side="out"]'),tb=await tangent.boundingBox();check('spatial tangent handles are present',!!tb);const ti=[tb.x+tb.width/2,tb.y+tb.height/2],old=await call('animation.inspect',{id:cube.hash});await page.mouse.move(...ti);await page.mouse.down();await page.mouse.move(ti[0]+20,ti[1]-30,{steps:4});await page.mouse.up();await state();const edited=await call('animation.inspect',{id:cube.hash});check('tangent drag updates the shared animation curve',JSON.stringify(old.channels)!==JSON.stringify(edited.channels));
  const t0=old.channels.find(c=>c.path==='position').track,t1=edited.channels.find(c=>c.path==='position').track;check('spatial edits preserve tangent timing',JSON.stringify(t0.keys.map(([f,k])=>[f,k.tin,k.tout]))===JSON.stringify(t1.keys.map(([f,k])=>[f,k.tin,k.tout])),{before:t0.keys,after:t1.keys});
  await call('edit.history',{action:'undo'});check('tangent Undo restores exact tracks',JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels)===JSON.stringify(old.channels));
  const cancelBefore=JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels),kb=await key.boundingBox();await page.mouse.move(kb.x+4,kb.y+4);await page.mouse.down();await page.mouse.move(kb.x+54,kb.y+24);await page.keyboard.press('Escape');await page.mouse.up();check('Escape cancels trajectory movement exactly',JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels)===cancelBefore);
  await measure('Native tangent edit',1200,()=>call('animation.tangent',{id:cube.hash,frame:10,side:'out',vector:[40,-20,0],independent:true}));check('automation edits the same spatial tangent',near((await call('animation.trajectory',{id:cube.hash})).keys[1].out,[40,-20,0]));
  const invalidBefore=JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels);let rejected=false;try{await call('animation.tangent',{id:cube.hash,frame:999,side:'out',vector:[1,2,3]});}catch{rejected=true;}check('invalid tangent edits reject before mutation',rejected&&JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels)===invalidBefore);
  await call('animation.key',{id:cube.hash,path:'rotation',frame:0,value:[0,0,0],interpolation:'hard'});await call('animation.key',{id:cube.hash,path:'rotation',frame:20,value:[0,0,90],interpolation:'hard'});await call('animation.key',{id:cube.hash,path:'scale',frame:0,value:[1,1,1],interpolation:'hard'});await call('animation.key',{id:cube.hash,path:'scale',frame:20,value:[2,3,4],interpolation:'hard'});await call('animation.seek',{frame:10});const tr=(await state()).objects.find(n=>n.hash===cube.hash).worldMatrix;check('rotation and scale evaluate together',near([Math.hypot(...tr.slice(0,3)),Math.hypot(...tr.slice(4,7)),Math.hypot(...tr.slice(8,11))],[1.5,2,2.5])&&Math.abs(Math.atan2(tr[1],tr[0])-Math.PI/4)<1e-6,tr);
  await call('animation.key',{id:cube.hash,path:'param:size x',frame:0,value:100,interpolation:'hard'});await call('animation.key',{id:cube.hash,path:'param:size x',frame:20,value:180,interpolation:'hard'});await call('animation.seek',{frame:10});check('animated geometry parameter rebuilds its evaluated surface',(await state()).objects.find(n=>n.hash===cube.hash).params['size x']===140);
  const parent=await call('scene.create',{type:'group'});await call('scene.update',{id:cube.hash,parent:parent.hash});await call('animation.key',{id:parent.hash,path:'position',frame:0,value:[0,0,0],interpolation:'hard'});await call('animation.key',{id:parent.hash,path:'position',frame:20,value:[200,0,0],interpolation:'hard'});const sample=(await call('animation.trajectory',{id:cube.hash,frame:10})).sample;check('motion world coordinates include animated parent frames',near(sample.world,sample.position.map((v,i)=>v+(i===0?100:0))),sample);
  const saved=await call('scene.export',{includeData:true}),authored=JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels);await call('scene.open',{name:'animated-trajectory.hash',base64:saved.base64});check('trajectory keys and tangents survive HASH exactly',JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels.map(c=>({path:c.path,track:c.track})))===JSON.stringify(JSON.parse(authored).map(c=>({path:c.path,track:c.track}))));
  await call('scene.select',{ids:[cube.hash]});await call('view.set',{index:2,single:true,focus:cube.hash});const frame=await measure('Trajectory frames',2500,()=>call('diagnostics.frame',{frames:6}));check('trajectory rendering keeps bounded native CPU/GPU frame times',frame.timestampQueries&&frame.frames.every(f=>f.cpuMs<50&&f.gpuMs<100),frame);
  await clear();await page.locator('#btnSpline').click();const pressed=await page.locator('#btnSpline').evaluate(el=>{const a=getComputedStyle(el),b=getComputedStyle(document.getElementById('btnVertexMode'));return {pressed:el.getAttribute('aria-pressed'),bg:a.backgroundColor,other:b.backgroundColor,shadow:a.boxShadow,otherShadow:b.boxShadow};});check('Draw Spline uses the shared pressed appearance',pressed.pressed==='true'&&pressed.bg===pressed.other&&pressed.shadow===pressed.otherShadow,pressed);await page.keyboard.press('Escape');
  await clear();const symmetry=await call('scene.create',{type:'symmetry'});for(const [frame,value]of [[0,1],[20,0]])await call('animation.key',{id:symmetry.hash,path:'param:X',frame,value});await call('animation.seek',{frame:19});check('boolean animation holds until the next key',(await state()).objects.find(n=>n.hash===symmetry.hash).params.X===true);await call('animation.seek',{frame:20});check('boolean animation switches at its key',(await state()).objects.find(n=>n.hash===symmetry.hash).params.X===false);
  await clear();const camera=await call('scene.create',{type:'render',params:{realtime:'off'}}),options=(await call('app.describe')).objects.render.parameters.environment;for(const [frame,value]of [[0,0],[20,1]])await call('animation.key',{id:camera.hash,path:'param:environment',frame,value});await call('animation.seek',{frame:19});check('enum animation holds its selected option',(await state()).objects.find(n=>n.hash===camera.hash).params.environment===options[0]);await call('animation.seek',{frame:20});check('enum animation changes at its key',(await state()).objects.find(n=>n.hash===camera.hash).params.environment===options[1]);
  for(const [frame,value]of [[0,4],[20,9]])await call('animation.key',{id:camera.hash,path:'param:samples',frame,value,interpolation:'hard'});await call('animation.seek',{frame:10});check('integer parameters evaluate to integers',(await state()).objects.find(n=>n.hash===camera.hash).params.samples===7);
  const material=await call('material.create',{name:'Animated material',params:{rough:20}});for(const [frame,value]of [[0,20],[20,80]])await call('animation.key',{id:'mat:'+material.uid,path:'material:rough',frame,value,interpolation:'hard'});await call('animation.seek',{frame:10});check('material parameters share the native animation evaluator',(await state()).materials.find(m=>m.uid===material.uid).rough===50);
  await call('scene.select',{ids:[camera.hash]});await call('transform.set',{channel:'rotation',axis:0,value:35});await call('scene.delete',{ids:[camera.hash]});const placement=await page.evaluate(()=>frameEngine.cameraPlacement().matrix);check('deleting a rolled camera levels the main camera',Math.abs(placement[7])<1e-8,placement);
  const galleryFixture = await ensureMaterialGallery();
  await call('scene.open',{url:galleryFixture.url});const g=await state(),gc=g.objects.find(n=>n.type==='render'),root=g.objects.find(n=>n.name==='Textured models'),m=gc.worldMatrix,delta=root.bounds.center.map((v,i)=>v-m[12+i]),aim=delta.reduce((sum,v,i)=>sum+v*m[i],0)/Math.hypot(...delta);check('material gallery camera faces its models with a level horizon',aim>.98&&Math.abs(m[9])<1e-8,{aim,m});
  return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}

export async function curveViewportChecks(page){
 const checks=[],check=(name,value)=>{checks.push({name,pass:!!value});assert.ok(value,name);};
 const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
 await call('scene.new');
 const cube=await call('scene.create',{type:'cube'});
 for(const [frame,value] of [[0,[0,0,0]],[10,[20,0,35]],[20,[20,20,45]],[30,[0,20,30]]])
   await call('animation.key',{id:cube.hash,path:'position',frame,value,interpolation:'hard'});
 await page.locator('[data-curves-toggle="position"]').click();
 await page.waitForFunction(()=>frameCurves.open&&!frameCurves.raf&&frameCurves.channels.length>=3);
 const snapshot=async()=>{
  await page.waitForFunction(()=>!frameCurves.raf);
  return page.evaluate(()=>{
   const c=frameCurves,r=c.canvas.getBoundingClientRect(),points=c.depProjected||[];
   return {x:r.left+r.width*.46,y:r.top+r.height*.55,view:c.view,ranges:[...c.ranges],plane:c.depView,
     orbit:c.depOrbit,axes:c.depAxes,mode:c.mode,drag:!!c.drag,open:!$('menu').hidden,
     points:points.length,pixels:points.every(p=>Number.isFinite(p.x)&&Number.isFinite(p.y)),
     history:frameSessionHistory(2).undoDepth};
  });
 };
 try{
  const start=await snapshot(),{x,y}=start;
  await page.mouse.move(x,y);await page.mouse.down({button:'middle'});
  await page.mouse.move(x+35,y+12,{steps:4});
  const pan=await snapshot();
  check('MMB pan moves Time and every visible range',pan.view.f0<start.view.f0&&
   pan.ranges.every(([,r],i)=>r.v0>start.ranges[i][1].v0));
  await page.keyboard.press('Escape');await page.mouse.up({button:'middle'});
  const escaped=await snapshot();
  assert.deepEqual(escaped.view,start.view);assert.deepEqual(escaped.ranges,start.ranges);
  check('Escape restores the complete Time gesture',!escaped.drag);
  const wheel=(deltaY,ctrlKey=false)=>page.evaluate(({x,y,deltaY,ctrlKey})=>{
    frameCurves.canvas.dispatchEvent(new WheelEvent('wheel',{clientX:x,clientY:y,deltaY,ctrlKey,cancelable:true}));
  },{x,y,deltaY,ctrlKey});
  await wheel(-48000,true);
  const close=await snapshot();
  check('Ctrl wheel magnifies Time below a single frame',close.view.f1>close.view.f0&&close.view.f1-close.view.f0<1e-5);
  assert.deepEqual(close.ranges,start.ranges);
  await page.locator('[data-curves-mode="2d"]').click();
  await call('curves.view',{open:true,mode:'2d',axes:[0,1],fit:true});
  const flat=await snapshot();
  check('2D receives projected samples from the shared core',flat.mode==='2d'&&flat.points>=4&&flat.pixels);
  const axis=page.locator('[data-curves-axis="X"]'),b=await axis.boundingBox();
  await page.mouse.move(b.x+b.width/2,b.y+b.height/2);await page.mouse.down();
  assert.deepEqual((await snapshot()).axes,flat.axes);
  await page.mouse.up();
  const cycled=await snapshot();
  check('X and Y exchange on release',cycled.axes[0]===1&&cycled.axes[1]===0);
  await page.mouse.move(x,y);await page.mouse.down({button:'right'});await page.mouse.move(x+60,y+20);
  const changed=await snapshot();
  check('Right drag changes the 2D horizontal range',changed.plane.x1-changed.plane.x0<cycled.plane.x1-cycled.plane.x0);
  await page.evaluate(()=>window.dispatchEvent(new Event('blur')));await page.mouse.up({button:'right'});
  const restored=await snapshot();
  assert.deepEqual(restored.plane,cycled.plane);
  check('Blur cancels the 2D zoom and menu',!restored.open&&!restored.drag);
  await page.locator('[data-curves-mode="3d"]').click();
  const perspective=await snapshot();
  check('3D receives the complete projected surface',perspective.mode==='3d'&&perspective.points>=4&&perspective.pixels);
  await wheel(-5000);
  const large=await snapshot();
  check('3D wheel exceeds the old zoom ceiling',large.orbit.zoom>100&&large.pixels);
  await wheel(1e200);
  assert.deepEqual((await snapshot()).orbit,large.orbit);
  await page.mouse.move(x,y);await page.mouse.down();await page.mouse.move(x+12,y+145);
  const turned=await snapshot();
  check('3D orbit crosses the previous pitch stop',turned.orbit.pitch>1.45&&turned.pixels);
  await page.keyboard.press('Escape');await page.mouse.up();
  const after=await snapshot();
  assert.deepEqual(after.orbit,large.orbit);
  check('Navigation and cancellation add no authoring history',after.history===start.history&&!after.drag);
  return {checks,timings:[]};
 }finally{
  for(const button of ['middle','left','right'])await page.mouse.up({button});
  await page.evaluate(()=>{frameCurves.mode='time';frameShowCurves(false);});
 }
}

export async function curveButtonReleaseChecks(page){
 const checks=[],check=(name,value)=>{checks.push({name,pass:!!value});assert.ok(value,name);};
 const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
 await call('scene.new');
 const cube=await call('scene.create',{type:'cube'});
 for(const frame of [0,30])await call('animation.key',{id:cube.hash,path:'position',frame,value:[frame,frame,frame]});
 await page.locator('[data-curves-toggle="position"]').click();
 await page.waitForFunction(()=>frameCurves.open&&frameCurves.hits.some(h=>h.kind==='track'));
 try{
  const [x,y]=await page.evaluate(()=>{
   const c=frameCurves,r=c.canvas.getBoundingClientRect(),ticks=c.hits.filter(h=>h.kind==='track');
   return [r.x+(ticks[0].x+ticks.at(-1).x)/2,r.y+ticks[0].y];
  });
  const inserted=()=>page.evaluate(()=>frameCurves.channels.some(ch=>frameGetTrack(ch.h,ch.path).keys.has(15)));
  await page.mouse.move(x,y);await page.keyboard.down('Control');
  await page.mouse.down();check('Curves Ctrl press only arms an insertion',!await inserted());
  await page.keyboard.press('Escape');await page.mouse.up();
  check('Escape keeps the original animation keys',!await inserted());
  await page.mouse.down();await page.mouse.up();await page.keyboard.up('Control');
  check('Ctrl release inserts the key at the pressed frame',await inserted());
  await call('edit.history',{action:'undo'});check('Curve insert undoes in one step',!await inserted());
  await page.evaluate(()=>{frameCurves.mode='2d';frameDrawCurves();});
  await page.waitForFunction(()=>!frameCurves.raf);
  await page.mouse.move(x,y-60);await page.mouse.down({button:'right'});
  await page.evaluate(()=>window.dispatchEvent(new Event('blur')));
  await page.mouse.up({button:'right'});
  check('Blur cancels a pending dependency-view menu',await page.evaluate(()=>$('menu').hidden&&!frameCurves.drag));
  await page.mouse.down({button:'right'});check('Dependency view waits for right release',await page.locator('#menu').isHidden());
  await page.mouse.up({button:'right'});check('Dependency right click opens the menu',await page.locator('#menu').isVisible());
  await page.keyboard.press('Escape');
  return {checks,timings:[]};
 }finally{
  await page.keyboard.up('Control');await page.mouse.up();await page.mouse.up({button:'right'});
  await page.evaluate(()=>{frameCurves.mode='time';frameShowCurves(false);});
 }
}

// October24 curves
export async function october24CurvesChecks(page){const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const t=performance.now(),r=await fn(),ms=performance.now()-t;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return r;},info=async()=>{await page.waitForFunction(()=>!frameCurves.raf);return page.evaluate(()=>{const c=frameCurves,r=c.canvas.getBoundingClientRect();return {rect:{x:r.x,y:r.y,width:r.width,height:r.height},hits:c.hits.filter(h=>['track','key'].includes(h.kind)).map(h=>({kind:h.kind,f:h.f,x:h.x+r.x,y:h.y+r.y,id:h.ch?.id,items:h.items})),selection:c.selection.map(q=>({...q})),view:{...c.view},bottom:c.plot.bottom+r.y};});};
try{await page.keyboard.press('Escape');await call('render.stop');let s=await call('scene.inspect');if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});const cube=await call('scene.create',{type:'cube'});for(const [frame,value]of [[0,[0,0,0]],[10,[20,30,40]],[20,[40,-10,20]],[30,[60,10,50]]])await call('animation.key',{id:cube.hash,path:'position',frame,value});await page.locator('[data-curves-toggle="position"]').click();await page.waitForFunction(()=>frameCurves.open&&frameCurves.hits.some(h=>h.kind==='key'));
 let ui=await info(),key=ui.hits.find(h=>h.kind==='key'&&h.f===10);await page.mouse.click(key.x,key.y,{button:'right'});check('Curves vertex context menu is visible',await page.locator('#menu').isVisible());check('Curves vertex context has Soft Hard Equal tangents Fit',(await page.locator('#menu').innerText()).split('\n').filter(Boolean).join('|')==='Soft|Hard|Equal tangents|Fit',await page.locator('#menu').innerText());await measure('Curve key Hard context command',1000,()=>page.locator('#menu').getByText('Hard',{exact:true}).click());let tracks=(await call('animation.inspect',{id:cube.hash})).channels.find(c=>c.path==='position').track;check('Hard edits the selected key interpolation',tracks.keys.find(([f])=>f===10)[1].modes?.includes('hard')||tracks.keys.find(([f])=>f===10)[1].mode==='hard',tracks.keys.find(([f])=>f===10));await call('edit.history',{action:'undo'});
 for(const command of ['Soft','Equal tangents','Fit']){ui=await info();key=ui.hits.find(h=>h.kind==='key'&&h.f===10);await page.mouse.click(key.x,key.y,{button:'right'});await measure('Curve context '+command,1000,()=>page.locator('#menu').getByText(command,{exact:true}).click());check(command+' closes the menu',!(await page.locator('#menu').isVisible()));}
 ui=await info();
 check('Fit frames the selected key',ui.view.f0<10&&ui.view.f1>10&&ui.view.f1<20,ui.view);
 await page.evaluate(()=>{frameCurvesSelect([]);frameCurvesFit();});
 ui=await info();check('Fit with no selection includes the full track',ui.view.f0<=0&&ui.view.f1>=30,ui.view);
 const a=ui.hits.find(h=>h.kind==='track'&&h.f===10),b=ui.hits.find(h=>h.kind==='track'&&h.f===20),authored=JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels),view=ui.view;await measure('Completed Alt timeline marquee',1000,async()=>{await page.keyboard.down('Alt');await page.mouse.move(a.x-5,ui.bottom+1);await page.mouse.down();await page.mouse.move(b.x+5,ui.rect.y+ui.rect.height-1,{steps:4});await page.mouse.up();await page.keyboard.up('Alt');});ui=await info();check('Alt drag selects keys in the timeline strip',ui.selection.length===6&&ui.selection.every(q=>q.f===10||q.f===20),ui.selection);check('Alt timeline selection preserves curve view and key values',JSON.stringify(ui.view)===JSON.stringify(view)&&JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels)===authored,{view,after:ui.view});await page.locator('#frame-curves-canvas').focus();await page.keyboard.press('Delete');check('Delete acts on keys selected in the timeline',(await call('animation.inspect',{id:cube.hash})).channels.find(c=>c.path==='position').track.keys.map(([f])=>f).join(',')==='0,30');await call('edit.history',{action:'undo'});check('Timeline key deletion is one exact Undo',JSON.stringify((await call('animation.inspect',{id:cube.hash})).channels)===authored);
 await page.evaluate(()=>frameShowCurves(false));await call('scene.delete',{ids:[cube.hash]});return {pass:true,checks,timings};}catch(e){return {pass:false,checks,timings,error:e.stack};}finally{await page.keyboard.up('Alt');await page.mouse.up();}}

// Morph gesture
export async function morphGestureChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 try{
  await call('scene.new');
  const {hash:id}=await call('mesh.create',{vertices:[0,0,10,100,0,0,0,100,0],indices:[0,1,2]});
  await call('morph.edit',{id,action:'create'});
  const {tag}=await call('morph.edit',{id,action:'add',name:'Lift'});
  await call('morph.edit',{id,action:'set',deltas:[['0',[0,40,0]]],values:{Lift:0}});
  await call('morph.edit',{id,action:'mode',mode:'Solve'});
  for(const [frame,value] of [[0,0],[30,100]])
    await call('animation.key',{id,path:'tag:'+tag.uid+':Lift',frame,value,interpolation:'hard'});
  await call('scene.duplicate',{ids:[id]});
  for(const [action,count] of [['copy',2],['undo',1],['redo',2]]){
    if(action!=='copy')await call('edit.history',{action});
    await call('animation.seek',{frame:15});
    const {objects}=await call('scene.inspect'),{channels}=await call('animation.inspect');
    const tags=objects.map(o=>o.tags.find(t=>t.kind==='morph').uid);
    check(action+' binds the channel to each live Morph tag',objects.length===count&&channels.length===count&&
      new Set(tags).size===count&&objects.every((o,i)=>channels.some(t=>t.id===o.hash&&t.path==='tag:'+tags[i]+':Lift')));
    for(const o of objects){
      const {vertices}=await call('mesh.inspect',{id:o.hash,vertices:[0]});
      check(action+' evaluates the copied point at mid-frame',vertices[0].position[1]===20,vertices);
    }
    await call('animation.seek',{frame:0});
  }
for(const kind of ['spline','mesh']){await call('render.stop');const state=await call('scene.inspect');if(state.objects.length)await call('scene.delete',{ids:state.objects.filter(n=>!n.parent).map(n=>n.hash)});await call('view.set',{index:2,single:true,coordinates:'world',quantize:false,snap:false});let n,vertex;
  if(kind==='spline'){n=await call('scene.create',{type:'spline'});const data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),a=K.addSplineVertex(d,[-50,-20,0]),b=K.addSplineVertex(d,[50,-20,0]);K.addSplineSegment(d,K.addSplineSequence(d),a,b);return d;});await call('spline.replace',{id:n.hash,data});vertex=Object.keys(data.vertices)[1];}
  else{n=await call('mesh.create',{vertices:[-50,-20,0,50,-20,0,0,40,0],indices:[0,1,2]});vertex='1';}
  await call('morph.edit',{id:n.hash,action:'create'});await call('morph.edit',{id:n.hash,action:'add',name:'Lift'});await call('morph.edit',{id:n.hash,action:'set',deltas:[[kind==='spline'?'v:'+vertex:vertex,[0,40,0]]],values:{Lift:0}});await call('view.set',{index:2,single:true,mode:'vertex',focus:n.hash,shading:'wireframe'});await call('scene.select',{ids:[n.hash],mode:'vertex',components:[kind==='spline'?vertex:1]});const p=(await call('view.project',{id:n.hash,point:[50,-20,0]})).screen,target=(await call('view.project',{id:n.hash,point:[50,0,0]})).screen,start=performance.now();await page.mouse.move(...p);await page.mouse.down();await page.mouse.move(...target,{steps:5});const during=await call('scene.inspect'),weight=during.objects.find(q=>q.hash===n.hash).tags.find(t=>t.kind==='morph').params.Lift;check(kind+' Morph solves selected controls before pointer release',Math.abs(weight-50)<3,{weight});await page.mouse.up();await call('scene.inspect');const elapsed=performance.now()-start;timings.push({name:kind+' completed IK drag',ms:elapsed,budget:1500});check(kind+' IK gesture completes within 1.5s',elapsed<1500,{elapsed});await call('edit.history',{action:'undo'});const after=await call('scene.inspect'),rest=after.objects.find(q=>q.hash===n.hash).tags.find(t=>t.kind==='morph').params.Lift;check(kind+' Morph drag Undo restores weights',rest===0,{rest});
  if(kind==='mesh')for(const mode of ['edge','polygon']){await call('view.set',{mode});const at=(await call('view.project',{id:n.hash,point:mode==='edge'?[0,-20,0]:[0,0,0]})).screen;await call('selection.pick',{x:at[0],y:at[1]});const before=await call('scene.inspect'),expected=before.selection.counts,box=await page.locator('#frame-gizmo [data-part="move1"]').boundingBox(),p=[box.x+box.width*.5,box.y+box.height*.5],start=performance.now();await page.mouse.move(...p);await page.mouse.down();await page.mouse.move(p[0],p[1]-25,{steps:5});const live=await call('scene.inspect'),value=live.objects.find(q=>q.hash===n.hash).tags.find(t=>t.kind==='morph').params.Lift;await page.mouse.up();const end=await call('scene.inspect'),actual=end.selection.counts;check(mode+' Morph solves during gizmo drag',value>0&&value<=100,{value});check(mode+' selection survives Morph evaluation',expected.some(Boolean)&&JSON.stringify(actual)===JSON.stringify(expected),{expected,actual,selection:end.selection});const ms=performance.now()-start;timings.push({name:mode+' Morph IK gesture',ms,budget:1500});check(mode+' IK latency',ms<1500,{ms});await call('edit.history',{action:'undo'});}

 }


 // Explicit editor capture uses the native pose trajectories at intermediate time.
 for(const kind of ['mesh','spline']){
  const scene=await call('scene.inspect');await call('scene.delete',{ids:scene.objects.filter(n=>!n.parent).map(n=>n.hash)});const base=[10,0,0,40,0,0,10,20,0];let n,data;
  if(kind==='mesh')n=await call('mesh.create',{vertices:base,indices:[0,1,2]});else{n=await call('scene.create',{type:'spline'});data=await page.evaluate(base=>{const K=FrameSpline.K(),d=K.createSplineData(),ids=[];for(let i=0;i<3;i++)ids.push(K.addSplineVertex(d,base.slice(i*3,i*3+3)));for(let i=0;i<2;i++)K.addSplineSegment(d,K.addSplineSequence(d),ids[i],ids[i+1]);return d;},base);await call('spline.replace',{id:n.hash,data});}
  await call('morph.edit',{id:n.hash,action:'create'});await call('morph.edit',{id:n.hash,action:'add',name:'Joint'});await call('scene.select',{ids:[n.hash],mode:'vertex',components:kind==='mesh'?[0,1,2]:Object.keys(data.vertices)});const start=performance.now();await call('transform.set',{channel:'rotation',axis:2,value:90,coordinates:'world'});await call('morph.edit',{id:n.hash,action:'capture'});const captured=(await call('scene.inspect')).objects.find(o=>o.hash===n.hash).tags.find(t=>t.kind==='morph').poses[0],ms=performance.now()-start;
  check(kind+' editor records selected pose trajectories at time 50 as r248',captured.keys?.some(k=>k.q===.5)&&captured.nativeCurves&&(await call('animation.inspect',{id:n.hash})).channels.length>0&&!captured.deltas.length,{captured,ms});timings.push({name:kind+' Morph trajectory capture',ms,budget:1500});check(kind+' capture latency',ms<1500,{ms});
  const expected=await page.evaluate(({id,keys})=>{const n=node(id),p=FrameMorph.tagOf(n).poses[0];return keys.flatMap(key=>frameSampleRaw(frameGetTrack(id,FrameMorph.posePath(p,key)),25));},{id:n.id,keys:kind==='mesh'?['0','1','2']:Object.keys(data.vertices).map(id=>'v:'+id)});await call('morph.edit',{id:n.hash,action:'set',values:{Joint:25}});const actual=kind==='mesh'?await page.evaluate(async id=>Array.from((await frameEngine.readGeometry(id)).vertices),n.hash):Object.values((await call('spline.inspect',{id:n.hash})).data.vertices).flat();const error=Math.max(...actual.map((v,i)=>Math.abs(v-expected[i])));check(kind+' captured point trajectory matches r248 interpolation',error<2e-5,{error,actual,expected});
 }
 await call('scene.open',{url:'tests/scenes/morph-hands.hash'});const anatomy=await call('scene.inspect'),owners=anatomy.objects.filter(n=>['mesh','spline_patch'].includes(n.type));
 const controls=async n=>n.type==='mesh'?page.evaluate(async id=>Array.from((await frameEngine.readGeometry(id)).vertices),n.hash):Object.values((await call('spline.inspect',{id:n.hash})).data.vertices).flat();
 for(const n of owners){
  const elbow=n.name.startsWith('Elbow'),shape=anatomyData(elbow),tag=n.tags.find(t=>t.kind==='morph'),names=elbow?['Flex']:fingerPoses,zero=Object.fromEntries(names.map(name=>[name,0])),neutral=await call('diagnostics.mesh',{id:n.hash,geometry:true});
  check(n.name+' has independent region poses and no point animation',tag.poses.length===names.length&&tag.poses.every(p=>p.keys?.length===2&&p.keys[1].regions.length===1&&!p.deltas.length)&&(await call('animation.inspect',{id:n.hash})).channels.length===0,{poses:tag.poses.map(p=>p.name)});
  check(n.name+' uses a minimal quad cage',shape.ids.length===(elbow?12:16)&&shape.data.sourceCells.length===(elbow?9:13)&&(!elbow&&n.type==='mesh'?n.mesh.triangles===26:true));
  for(const name of names)for(const value of [25,50,75,100]){
   const start=performance.now();await call('morph.edit',{id:n.hash,action:'set',values:{...zero,[name]:value}});const actual=await controls(n),weights=names.map(key=>key===name?value/100:0),expected=shape.ids.flatMap(id=>anatomyPoint(shape.data.vertices[id],weights,elbow)),error=Math.max(...actual.map((v,i)=>Math.abs(v-expected[i]))),ms=performance.now()-start;
   timings.push({name:n.name+' '+name+' '+value,ms,budget:2000});check(n.name+' '+name+' '+value+' follows its joint arc',error<2e-5&&actual.every(Number.isFinite),{error,ms});check(n.name+' region latency',ms<2000,{ms});
  }
  await call('morph.edit',{id:n.hash,action:'set',values:zero});check(n.name+' returns to exact neutral GPU positions',(await call('diagnostics.mesh',{id:n.hash,geometry:true})).positionsSHA256===neutral.positionsSHA256);
  if(!elbow){const weights=[.3,.5,.7];await call('morph.edit',{id:n.hash,action:'set',values:Object.fromEntries(names.map((name,i)=>[name,weights[i]*100]))});const actual=await controls(n),expected=shape.ids.flatMap(id=>anatomyPoint(shape.data.vertices[id],weights)),error=Math.max(...actual.map((v,i)=>Math.abs(v-expected[i])));check(n.name+' composes independent joints in the moving chain',error<2e-5,{error});const centres=shape.xs.map((_,ring)=>[0,1,2].map(axis=>[0,1,2,3].reduce((sum,j)=>sum+actual[(ring*4+j)*3+axis],0)/4)),lengths=centres.slice(1).map((p,i)=>Math.hypot(...p.map((v,k)=>v-centres[i][k])));check(n.name+' retains all three phalanx lengths',lengths.every(v=>Math.abs(v-30)<2e-5),{lengths});await call('morph.edit',{id:n.hash,action:'set',values:zero});}
 }
 const finger=owners.find(n=>n.type==='mesh'), shape=anatomyData();
 const before=JSON.stringify((await call('scene.inspect')).objects),valid={controls:['0'],center:[0,0,0],axis:[0,0,1],angle:75};for(const region of [{...valid,axis:[0,0,0]},{...valid,controls:['9999']},{...valid,controls:['0','0']},{...valid,center:[0,0]},{...valid,angle:181}]){let rejected=false;try{await call('morph.edit',{id:finger.hash,action:'set',regions:[region]});}catch{rejected=true;}check('Invalid region rejects before mutation',rejected&&JSON.stringify((await call('scene.inspect')).objects)===before,{region});}
 for(const n of owners.filter(n=>!n.name.startsWith('Elbow'))){
  const count=shape.ids.length,point=shape.data.vertices[shape.ids.at(-1)],targetWeights=[.28,.36,.44],desired=anatomyPoint(point,targetWeights);await call('view.set',{index:2,single:true,mode:'vertex',focus:n.hash,shading:'wireframe'});await call('scene.select',{ids:[n.hash],mode:'vertex',components:[n.type==='mesh'?count-1:shape.ids.at(-1)]});const camera=(await call('scene.inspect')).view.camera;camera[17]*=2;await call('view.set',{camera});const a=(await call('view.project',{id:n.hash,point})).screen,b=(await call('view.project',{id:n.hash,point:desired})).screen,handle=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move01')?.suggested);if(!handle)throw Error('Missing XY move handle');const start=performance.now();await page.mouse.move(...handle);await page.mouse.down();await page.mouse.move(handle[0]+b[0]-a[0],handle[1]+b[1]-a[1],{steps:5});const during=await call('scene.inspect'),values=during.objects.find(o=>o.hash===n.hash).tags.find(t=>t.kind==='morph').params,posed=await controls(n),tip=posed.slice(-3),error=Math.hypot(...tip.map((v,i)=>v-desired[i]));check(n.name+' solves independent joints before pointer release',error<.1&&fingerPoses.filter(name=>values[name]>1).length>=2,{error,values,tip,desired,selection:during.selection});await page.mouse.up();await call('scene.inspect');const ms=performance.now()-start;timings.push({name:n.name+' multi-joint IK gesture',ms,budget:2500});check(n.name+' multi-joint IK stays interactive',ms<2500,{ms});await call('edit.history',{action:'undo'});const restored=(await call('scene.inspect')).objects.find(o=>o.hash===n.hash).tags.find(t=>t.kind==='morph').params;check(n.name+' IK Undo restores every independent weight',fingerPoses.every(name=>restored[name]===0),{restored});
 }
 await call('morph.edit',{id:finger.hash,action:'set',values:{Proximal:31,Middle:47,Distal:63}});const posed=await call('diagnostics.mesh',{id:finger.hash,geometry:true}),saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'joint-morphs.hash',base64:saved.base64});check('Region Morph HASH restores composed geometry without PLA',(await call('diagnostics.mesh',{id:finger.hash,geometry:true})).positionsSHA256===posed.positionsSHA256&&(await call('animation.inspect',{id:finger.hash})).channels.length===0);
 await call('morph.edit',{id:finger.hash,action:'mode',mode:'Edit'});await call('animation.seek',{frame:35});check('Morph Edit exposes native XYZ trajectories',(await call('animation.inspect',{id:finger.hash})).channels.length===16);await call('morph.edit',{id:finger.hash,action:'mode',mode:'Solve'});
 const frames=await call('diagnostics.frame',{frames:8});check('Minimal joint scene renders finite frame timings',frames.frames.length===8&&frames.frames.every(f=>Number.isFinite(f.cpuMs)&&f.cpuMs>=0&&f.cpuMs<100&&(!frames.timestampQueries||Number.isFinite(f.gpuMs)&&f.gpuMs>=0&&f.gpuMs<100)),frames);timings.push({name:'Minimal joint scene frames',frames});
 const trajectories=await morphTrajectoryChecks(page);checks.push(...trajectories.checks);timings.push(...trajectories.timings);if(!trajectories.pass)throw Error(trajectories.error);return {pass:true,checks,timings};}catch(e){await page.mouse.up();return {pass:false,checks,timings,error:e.stack};}
}

// Morph skeleton physics
export async function morphSkeletonPhysicsChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const headless=process.env.FRAME_HEADLESS!=='0';
const checks=[];
const check=(name,pass,detail)=>{
  checks.push({name,pass:!!pass,...detail!==undefined?{detail}:{}});
  console.log((pass?'PASS':'FAIL')+' '+name+(detail!==undefined&&!pass?' '+JSON.stringify(detail):''));
};

const session=await launch({headless});
const {page}=session;
const errors=[];
page.on('pageerror',e=>errors.push(e.stack||e.message));
try{
  await ready(page);
  await page.evaluate(()=>{
    window.__gpuErrors=[];
    frameEngine.renderer.device.addEventListener('uncapturederror',e=>__gpuErrors.push(e.error.message));
    frameEngine.renderer.device.pushErrorScope('validation');
  });
  const glbB64=buildSkinnedBendGLB();

  // 1. glTF Skeletal inspect + bake into Morph Tag on imported polygon mesh
  const skelMeshRes=await page.evaluate(async(b64)=>{
    await frameAI.call('scene.new');
    const info=await frameAI.call('morph.importSkeleton',{base64:b64,name:'bend.glb',inspectOnly:true});
    const baked=await frameAI.call('morph.importSkeleton',{base64:b64,name:'bend.glb',samples:5,frameStart:0,frameEnd:40,mode:'keyframes'});
    // Frame 0: straight vertical (top around x=0, y=200)
    await frameAI.call('animation.seek',{frame:0});
    const m0=await frameAI.call('mesh.inspect',{id:baked.id});
    const topY0=Math.max(...m0.vertices.map(v=>v.position[1]));
    const minX0=Math.min(...m0.vertices.map(v=>v.position[0]));
    // Frame 40: bent 90 degrees around +Z -> tip moves to x ≈ -100, y ≈ 100!
    await frameAI.call('animation.seek',{frame:40});
    const m40=await frameAI.call('mesh.inspect',{id:baked.id});
    const topY40=Math.max(...m40.vertices.map(v=>v.position[1]));
    const minX40=Math.min(...m40.vertices.map(v=>v.position[0]));
    // Frame 20: midpoint interpolation
    await frameAI.call('animation.seek',{frame:20});
    const m20=await frameAI.call('mesh.inspect',{id:baked.id});
    const minX20=Math.min(...m20.vertices.map(v=>v.position[0]));
    return {info,baked,topY0,minX0,topY40,minX40,minX20};
  },glbB64);
  check('morph.importSkeleton inspects glTF skins & animations accurately',
    skelMeshRes.info.skins.length===1&&skelMeshRes.info.skins[0].jointCount===2&&skelMeshRes.info.animations[0].name==='Bend90',skelMeshRes.info);
  check('morph.importSkeleton bakes skeletal animation into polygon Morph Tag + timeline keyframes',
    skelMeshRes.baked.poseCount===5&&skelMeshRes.topY0>195&&skelMeshRes.minX40<-90&&skelMeshRes.topY40<135&&skelMeshRes.minX20<skelMeshRes.minX0-20&&skelMeshRes.minX20>skelMeshRes.minX40+10,skelMeshRes);

  // 2. Skeletal animation re-baking onto a curved fast spline_patch (vertex skinning + 3x3 polar handle rotation + in-place GPU Morph!)
  const skelPatchRes=await page.evaluate(async(b64)=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'LimbPatchCage'});
    // Curved ribbon from y=0..200mm with curved cubic handles!
    const data={
      version:2,approximation:{angle:10},next:20,freeHandles:{},
      vertices:{v0:[-20,0,0],v1:[20,0,0],v2:[-20,100,0],v3:[20,100,0],v4:[-20,200,0],v5:[20,200,0]},
      segments:{
        s0:{id:'s0',a:'v0',b:'v1',ha:[0,0,0],hb:[0,0,0],sequence:'q0'},
        s1:{id:'s1',a:'v2',b:'v3',ha:[0,0,0],hb:[0,0,0],sequence:'q1'},
        s2:{id:'s2',a:'v4',b:'v5',ha:[0,0,0],hb:[0,0,0],sequence:'q2'},
        s3:{id:'s3',a:'v0',b:'v2',ha:[0,33,8],hb:[0,-33,8],sequence:'q3'},
        s4:{id:'s4',a:'v1',b:'v3',ha:[0,33,8],hb:[0,-33,8],sequence:'q4'},
        s5:{id:'s5',a:'v2',b:'v4',ha:[0,33,8],hb:[0,-33,8],sequence:'q5'},
        s6:{id:'s6',a:'v3',b:'v5',ha:[0,33,8],hb:[0,-33,8],sequence:'q6'}
      },
      sequences:['s0','s1','s2','s3','s4','s5','s6'].map((s,i)=>({id:'q'+i,closed:false,first:({s0:'v0',s1:'v2',s2:'v4',s3:'v0',s4:'v1',s5:'v2',s6:'v3'})[s],segments:[s]}))
    };
    await frameAI.call('spline.replace',{id:sp.hash,data});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'FastLimb',inputs:[sp.hash],params:{mode:'organic',subdivision:6}});
    const baked=await frameAI.call('morph.importSkeleton',{id:patch.hash,base64:b64,name:'bend.glb',samples:5,frameStart:0,frameEnd:40,mode:'keyframes'});
    await frameAI.call('animation.seek',{frame:40});
    const after=await frameAI.call('spline.inspect',{id:sp.hash});
    const bi=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
    // At frame 40, v4/v5 should bend strongly to negative X AND handle s5.hb (originally [0,-33,8]) must rotate to positive X (+33, 0, 8)!
    return {
      poseCount:baked.poseCount,domain:baked.domain,
      v4:after.data.vertices.v4,s5_hb:after.data.segments.s5.hb,
      inPlace:bi.inPlace===true,backend:bi.backend
    };
  },glbB64);
  check('Skeletal GLB bakes onto organic spline_patch with rotated cubic handles & synchronous in-place GPU Morph',
    skelPatchRes.domain==='spline'&&skelPatchRes.v4[0]<-80&&skelPatchRes.s5_hb[0]>20&&skelPatchRes.inPlace&&skelPatchRes.backend==='gpu-organic-patch',skelPatchRes);

  // 3. Spline Cage Vertex-Mass Physics + Handle Rotation + Ground/Collider + HASH Round-trip
  const physRes=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'ClothCage'});
    // Horizontal 2x2 curved quad sheet at y=100; pin top row (z=0), let bottom rows (z=60,120) hang under gravity!
    const vertices={},segments={},sequences=[];
    const vid=(r,c)=>'v'+r+'_'+c;
    for(let r=0;r<=2;r++)for(let c=0;c<=2;c++)vertices[vid(r,c)]=[c*60,100,r*60];
    let next=1;
    const addE=(a,b)=>{
      const id='s'+(next++),qid='q'+next;
      const pa=vertices[a],pb=vertices[b];
      segments[id]={id,a,b,ha:[(pb[0]-pa[0])/3,8,(pb[2]-pa[2])/3],hb:[(pa[0]-pb[0])/3,8,(pa[2]-pb[2])/3],sequence:qid};
      sequences.push({id:qid,closed:false,first:a,segments:[id]});
    };
    for(let r=0;r<=2;r++)for(let c=0;c<2;c++)addE(vid(r,c),vid(r,c+1));
    for(let r=0;r<2;r++)for(let c=0;c<=2;c++)addE(vid(r,c),vid(r+1,c));
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next,vertices,segments,sequences,freeHandles:{}}});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'ClothPatch',inputs:[sp.hash],params:{mode:'organic',subdivision:6}});
    await frameAI.call('physics.configure',{id:patch.hash,enabled:true,defaultMass:1.0,gravity:[0,-9810,0],damping:0.05,stiffness:0.95,bendStiffness:0.2,substeps:6,groundY:10});
    await frameAI.call('physics.setMasses',{id:patch.hash,masses:{v0_0:0,v0_1:0,v0_2:0}});
    const beforeInsp=await frameAI.call('physics.inspect',{id:patch.hash});
    const stepOut=await frameAI.call('physics.step',{id:patch.hash,steps:45,dt:1/60});
    const afterData=(await frameAI.call('spline.inspect',{id:sp.hash})).data;
    const bi=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
    // Verify HASH round-trip preserves physics config & masses!
    const exp=await frameAI.call('scene.export',{includeData:true});
    await frameAI.call('scene.open',{name:'phys-roundtrip.hash',base64:exp.base64});
    const reloaded=await frameAI.call('physics.inspect',{id:patch.hash});
    return {
      pinned:beforeInsp.pinnedVertices,dynamic:beforeInsp.dynamicVertices,
      v0_1_y:afterData.vertices.v0_1[1],
      v2_1_y:afterData.vertices.v2_1[1],
      allAboveGround:Object.values(afterData.vertices).every(p=>p[1]>=9.99),
      maxDisp:stepOut.maxDisplacement,inPlace:bi.inPlace===true,
      reloadedOk:reloaded.enabled&&reloaded.pinnedVertices===3&&reloaded.dynamicVertices===6&&reloaded.config.groundY===10
    };
  });
  check('Spline cage vertex-mass physics pins mass=0, drops dynamic vertices with groundY clamping & GPU in-place update',
    physRes.pinned===3&&physRes.dynamic===6&&Math.abs(physRes.v0_1_y-100)<1e-4&&physRes.v2_1_y<70&&physRes.allAboveGround&&physRes.inPlace,physRes);
  check('Physics config & vertex masses persist cleanly across HASH save/reload',physRes.reloadedOk,physRes);

  // 4. Path Tracer GPU BLAS Refit on live deforming fast spline_patch!
  const ptRefitRes=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const cube=await frameAI.call('scene.create',{type:'cube',params:{'size x':120,'size y':120,'size z':120}});
    const patch=await frameAI.call('scene.convert',{id:cube.hash});
    await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:4}});
    const mat=await frameAI.call('material.create',{name:'RefitRed',params:{h:0,s:90,l:50}});
    await frameAI.call('material.assign',{id:patch.hash,material:mat.uid});
    await frameAI.call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',focus:patch.hash});
    await frameAI.call('scene.create',{type:'render',name:'RefitCam',params:{samples:8,renderer:'Path tracer',realtime:'on'}});
    await frameAI.call('render.start');
    for(let i=0;i<60;i++){const rs=frameEngine.renderState();if(rs.hasImage&&rs.samples>=2)break;await new Promise(r=>setTimeout(r,100));}
    const stBefore=await frameAI.call('render.inspect');
    const pxBefore=await frameAI.call('render.pixels',{points:[[0.5,0.5]]});

    // Deform the fast spline patch in-place on GPU (translate all cage vertices far off-center!)
    const mesh=frameEngine.scene.meshes.find(m=>m.hashId===patch.hash&&!m.replicaMatrix);
    const fp=mesh.fastPatch;
    const flatPos=new Float32Array(fp.cageVertIds.length*3),flatHandles=new Float32Array(fp.cageEdgeIds.length*6);
    for(let i=0;i<fp.cageVertIds.length;i++){
      const p=fp.data.vertices[fp.cageVertIds[i]];
      flatPos[i*3]=p[0]+450;flatPos[i*3+1]=p[1];flatPos[i*3+2]=p[2];
    }
    for(let i=0;i<fp.cageEdgeIds.length;i++){
      const e=fp.data.segments[fp.cageEdgeIds[i]];
      flatHandles.set(e.ha,i*6);flatHandles.set(e.hb,i*6+3);
    }
    frameEngine.updateFastPatchInPlace(null,mesh,null,{flatPositions:flatPos,flatHandles});
    for(let i=0;i<60;i++){const rs=frameEngine.renderState();if(rs.blasRefits>=1&&rs.samples>=2)break;await new Promise(r=>setTimeout(r,100));}
    const stAfter=await frameAI.call('render.inspect');
    const pxAfter=await frameAI.call('render.pixels',{points:[[0.5,0.5]]});
    await frameAI.call('render.stop');
    const diff=Math.abs(pxAfter.colors[0][0]-pxBefore.colors[0][0])+Math.abs(pxAfter.colors[0][1]-pxBefore.colors[0][1])+Math.abs(pxAfter.colors[0][2]-pxBefore.colors[0][2]);
    return {
      beforeRefits:stBefore.blasRefits,afterRefits:stAfter.blasRefits,refitMs:stAfter.refitMs,
      errors:stAfter.errors,pxBefore:pxBefore.colors[0],pxAfter:pxAfter.colors[0],diff
    };
  });
  check('Path Tracer runs GPU BLAS Refit (zero CPU BVH rebuild) and reflects deformed geometry in rendered pixels',
    ptRefitRes.afterRefits>=1&&ptRefitRes.errors.length===0&&ptRefitRes.diff>30,ptRefitRes);

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__gpuErrors}));
  check('Zero JS or WebGPU validation errors',!errors.length&&!gpu.validation&&!gpu.uncaptured.length,{errors,gpu});

  const pass=checks.every(c=>c.pass);
  console.log(JSON.stringify({pass,passed:checks.filter(c=>c.pass).length,total:checks.length,gpu},null,2));
  process.exitCode=pass?0:1;
}finally{
  await session.close();
}
    return finalizeCapturedScript("morphSkeletonPhysics", _logs, _exitCode);
  })();
}

export async function physicsCancellationChecks(page) {
  const ids=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const ids=[];
    for(const mass of [0,1]){
      const {hash:id}=await frameAI.call('scene.create',{type:'square'});
      ids.push(id);
      await frameAI.call('scene.convert',{id});
      const vertex=Object.keys((await frameAI.call('spline.inspect',{id})).data.vertices)[0];
      const applied=await frameAI.call('api.batch',{commands:[
        {name:'physics.configure',args:{id,defaultMass:mass,substeps:mass?70001:1,damping:0,groundY:12.5}},
        {name:'physics.setMasses',args:{id,masses:{[vertex]:mass}}},
        {name:'physics.configure',args:{id,groundY:null}}
      ]});
      if(!applied.ok)throw Error('Failed to apply physics authoring batch');
      const {config}=await frameAI.call('physics.inspect',{id});
      if(config.groundY!==null||config.masses[vertex]!==mass||config.defaultMass!==mass||
          config.damping!==0||config.substeps!==(mass?70001:1))throw Error('Stale physics row in batch');
    }
    return ids;
  });
  const snapshot=()=>page.evaluate(ids=>Promise.all(ids.map(async id=>[
    await frameAI.call('physics.inspect',{id}),(await frameAI.call('spline.inspect',{id})).data
  ])),ids);
  const before=await snapshot();
  const run=page.evaluate(()=>frameAI.call('physics.step',{steps:2000}).then(()=>null,e=>e.code));
  await page.waitForTimeout(50);
  await page.keyboard.press('Escape');
  assert.equal(await run,'CANCELLED');
  assert.deepEqual(await snapshot(),before);
  const step=steps=>page.evaluate(([id,steps])=>frameAI.call('physics.step',{id,steps}),[ids[1],steps]);
  await step(1);
  const direct=await step(1),expected=await snapshot();
  await page.evaluate(id=>frameAI.call('physics.reset',{id}),ids[1]);
  assert.deepEqual(await step(2),direct);
  assert.deepEqual(await snapshot(),expected);
  assert.equal(await page.evaluate(()=>frameAI.call('physics.step',{steps:Number.MAX_SAFE_INTEGER})
    .then(()=>null,e=>e.code)),'INVALID_ARGUMENT');
  assert.deepEqual(await snapshot(),expected);
  await page.evaluate(()=>frameAI.call('physics.step',{}));
  const again=await snapshot();
  assert.deepEqual(again.map(([tag])=>tag.step),expected.map(([tag])=>tag.step+1));
  return {pass:true,checks:[
    {name:'Batch reads the preceding physics edit and clears only the floor',pass:true},
    {name:'Counter overflow aborts all trials and releases every cage',pass:true},
    {name:'Escape discards the staged physics of both cages',pass:true},
    {name:'Batched substeps equal two direct steps after cancellation',pass:true}
  ]};
}

export async function timelineTransportChecks(page) {
  const call = (name, args = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
  const read = () => page.evaluate(() => {
    const {frame, total, playing, loop} = timelineStatus();
    return [frame, total, playing, loop, document.getElementById('tlLoop').ariaPressed === 'true'];
  });
  const checks = [], expect = async (name, ...values) => {
    assert.deepEqual(await read(), values, name);
    checks.push({name, pass:true});
  };
  const ui = await call('mesh.create', {vertices:[0,0,10,100,0,0,0,100,0], indices:[0,1,2]});
  await call('morph.edit', {id:ui.hash, action:'create'});
  await call('morph.edit', {id:ui.hash, action:'add', name:'Clock'});
  await call('morph.edit', {id:ui.hash, action:'mode', mode:'Solve'});
  await call('animation.seek', {frame:211});
  await call('animation.seek', {frame:57});
  await call('animation.loop', {enabled:true});
  await expect('API seeks extend duration and publish loop once', 57,211,false,true,true);
  await call('morph.edit', {id:ui.hash, action:'mode', mode:'Edit'});
  await expect('Morph saves the current clock and enters paused without loop', 50,100,false,false,false);
  await call('animation.seek', {frame:91});
  await call('morph.edit', {id:ui.hash, action:'mode', mode:'Solve'});
  await expect('Morph exit restores frame, duration and loop', 57,211,false,true,true);
  await call('edit.history', {action:'undo'});
  await expect('Undo leaves the isolated Morph clock consistent', 91,100,false,false,false);
  await call('edit.history', {action:'redo'});
  await expect('Redo restores the scene clock', 57,211,false,true,true);
  await page.evaluate(() => setTimelineFrame(45.5));
  await expect('UI scrubbing rounds to the nearest integer', 46,211,false,true,true);
  await page.evaluate(() => setTimelineFrame(1000));
  await expect('UI scrubbing stays within the authored duration', 211,211,false,true,true);
  await call('animation.play');
  await page.waitForFunction(() => timelineStatus().playing && timelineFrame < 211);
  await call('animation.pause');
  const paused = await read();
  assert.equal(paused[2], false);
  await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(() => resolve()))));
  await expect('Loop wrap is live and pause drains pending presentation', ...paused);
  await page.locator('#tlLoop').click();
  await expect('UI loop click updates the clock and button together', paused[0],211,false,false,false);
  return {pass:true,checks};
}

export async function animationVertexCaptureChecks(page) {
  const checks = [], timings = [];
  for (const storage of ['auto', 'texture']) {
    const result = await page.evaluate(async storage => {
      const call = (name,args={}) => frameAI.call(name,args);
      await call('scene.new');
      // A partial mask word and an additional readback after the first 4 MiB.
      const count = 349539, vertices = new Array(count*3), indices = new Array(count);
      for (let i = 0; i < count; ++i) {
        const triangle = Math.floor(i/3);
        indices[i] = i;
        vertices[3*i] = (triangle%512)*4 + (i%3===1 ? 1 : 0);
        vertices[3*i+1] = Math.floor(triangle/512)*4 + (i%3===2 ? 1 : 0);
        vertices[3*i+2] = -(triangle%11);
      }
      const {hash} = await call('mesh.create',{storage,vertices,indices});
      const owner = frameNodeByHash(hash), mesh = frameEngine.scene.meshes.find(m=>m.hashId===hash);
      const device = frameEngine.renderer.device;
      device.pushErrorScope('validation');
      await call('scene.select',{ids:[hash],mode:'vertex',components:indices});
      const start = performance.now(), captured = await frameEngine.animationSelection(owner);
      const ms = performance.now() - start;
      const mismatch = captured.findIndex(({h,path},i)=>{
        const p = frameEngine.animationVertex(hash,i);
        return h!==owner.id || path!=='pla:'+i || !p || p.some((v,k)=>v!==vertices[3*i+k]);
      });
      await call('scene.select',{ids:[hash],mode:'vertex',components:[count-1,32,31,0]});
      const sparse = (await frameEngine.animationSelection(owner)).map(row=>row.path);
      const explicit = (await frameEngine.animationSelection(owner,[count-1,0])).map(row=>row.path);
      const validation = (await device.popErrorScope())?.message;
      return {count, total:captured.length, mismatch, sparse, explicit, ms, paged:!!mesh.paged, validation};
    },storage);
    assert.equal(result.validation, undefined);
    assert.equal(result.paged, storage==='texture');
    assert.equal(result.total,result.count);
    assert.equal(result.mismatch,-1);
    assert.deepEqual(result.sparse,['pla:0','pla:31','pla:32','pla:'+(result.count-1)]);
    assert.deepEqual(result.explicit,['pla:'+(result.count-1),'pla:0']);
    const name = (result.paged?'PagedTexture':'GPUBuffer')+' captures '+result.count+' animated vertices in order';
    checks.push({name,pass:true});
    timings.push({name,ms:result.ms});
  }
  await page.evaluate(()=>frameAI.call('scene.new'));
  return {pass:true,checks,timings};
}

// Same point keys, split corners and seek order as native testPlaUvRows.
export async function animationPlaUvAliasesChecks(page) {
  const checks=[];
  for(const storage of ['auto','texture']){
    const results=await page.evaluate(async storage=>{
      const call=(name,args={})=>frameAI.call(name,args);
      await call('scene.new');
      const vertices=[0,0,0, 10,0,0, 10,10,0, 0,10,0, -10,10,0, -10,0,0, 0,0,0];
      const indices=[0,1,2,0,2,3,0,3,4,0,4,5];
      const {hash:id}=await call('mesh.create',{vertices,indices,storage});
      for(const [v,end] of [[0,[0,0,4]],[6,[0,2,0]]])
        for(const [frame,value] of [[0,[0,0,0]],[10,end]])
          await call('animation.key',{id,path:'pla:'+v,frame,value,interpolation:'hard'});
      const result=[];
      const triangles=indices.flatMap((v,c)=>[v ? v*.125 : c ? .5 : 0,0]);
      const seek=async(frame,shifted)=>{
        await call('animation.seek',{frame});
        const m=await call('mesh.inspect',{id,vertices:[0,1,2,3,4,5,6],faces:[0,1,2,3]});
        const uv=(await call('uv.inspect',{id,includeTriangles:true})).triangles.flatMap(t=>t.uv.flat());
        const expected=vertices.slice();
        if(frame===10){expected[2]=4;expected[19]=2;}
        const points=m.vertices.flatMap(v=>v.position);
        result.push(m.vertexCount===7 && m.faces.flatMap(f=>f.vertices).join()===indices.join() &&
          points.length===expected.length && points.every((v,i)=>Math.abs(v-expected[i])<.0001) &&
          uv.length===triangles.length && uv.every((v,i)=>v===(shifted&&i>=12&&i<18&&i%2 ? .25 : triangles[i])));
      };
      await call('animation.seek',{frame:0});
      await call('uv.set',{id,triangles});
      await seek(10,false);
      await call('uv.transform',{id,faces:[2],translate:[0,.25]});
      await seek(0,true);
      await call('edit.history',{action:'undo'});await seek(10,false);
      await call('edit.history',{action:'redo'});await seek(0,true);
      const {base64}=await call('scene.export',{includeData:true});
      await call('scene.new');
      await call('scene.open',{name:'pla-uv-seams.hash',base64});
      await seek(10,true);
      return result;
    },storage);
    assert.deepEqual(results,[true,true,true,true,true],storage+' PLA after UV seam, alias, Undo, Redo and HASH');
    checks.push({name:storage+' PLA retains original IDs and exact per-face UVs',pass:true});
  }
  await page.evaluate(()=>frameAI.call('scene.new'));
  return {pass:true,checks};
}

export const animationMorphBrowserStages = [
  {id:'animationPlaUvAliases',run:animationPlaUvAliasesChecks,isolated:true},
  {id:'animationVertexCapture',run:animationVertexCaptureChecks,isolated:true},
  {id:"timelineTransport", run:timelineTransportChecks},
  {id: "physicsCancellation", run: physicsCancellationChecks},
  {id: "animationTransactionBrowser", run: animationTransactionBrowserChecks},
  {id: "animationFeedback", run: animationFeedbackChecks},
  {id: "october24Curves", run: october24CurvesChecks},
  {id: "curveViewport", run: curveViewportChecks},
  {id: "curveButtonRelease", run: curveButtonReleaseChecks},
  {id: "morphGesture", run: morphGestureChecks},
  {id: "morphSkeletonPhysics", run: morphSkeletonPhysicsChecks, script: true},
];

export const animationMorphBrowserChecks = (options = {}) => runBrowserSuite("animation-morph-browser", animationMorphBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("animation-morph-browser", animationMorphBrowserStages, {cli: true, reportFile: "animation-morph-browser.json"}));
}
