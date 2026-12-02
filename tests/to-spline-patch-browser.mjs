import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';
import {launch,ready} from '../tools/browser.mjs';

function makeHood(nx=24,ny=24){
  const vertices=[],indices=[];
  for(let j=0;j<=ny;j++){
    const v=j/ny;
    for(let i=0;i<=nx;i++){
      const u=i/nx;
      const x=(u-0.5)*200,z=(v-0.5)*160;
      const y=22*Math.sin(Math.PI*v)+8*Math.cos(Math.PI*(u-0.5))-18*Math.abs(u-0.5);
      vertices.push(x,y,z);
    }
  }
  for(let j=0;j<ny;j++)for(let i=0;i<nx;i++){
    const a=j*(nx+1)+i,b=a+1,c=a+nx+1,d=c+1;
    indices.push(a,c,b,b,c,d);
  }
  return {vertices,indices};
}

function makeOrganicSculpture(){
  const phi=(1+Math.sqrt(5))/2;
  let pts=[[-1,phi,0],[1,phi,0],[-1,-phi,0],[1,-phi,0],[0,-1,phi],[0,1,phi],[0,-1,-phi],[0,1,-phi],[phi,0,-1],[phi,0,1],[-phi,0,-1],[-phi,0,1]].map(p=>{const l=Math.hypot(...p);return p.map(x=>x/l);});
  let tris=[[0,11,5],[0,5,1],[0,1,7],[0,7,10],[0,10,11],[1,5,9],[5,11,4],[11,10,2],[10,7,6],[7,1,8],[3,9,4],[3,4,2],[3,2,6],[3,6,8],[3,8,9],[4,9,5],[2,4,11],[6,2,10],[8,6,7],[9,8,1]];
  for(let s=0;s<3;s++){
    const midMap=new Map(),next=[];
    const mid=(a,b)=>{
      const k=a<b?a+':'+b:b+':'+a;
      if(midMap.has(k))return midMap.get(k);
      const p=[0,1,2].map(i=>pts[a][i]+pts[b][i]),l=Math.hypot(...p),id=pts.length;
      pts.push(p.map(x=>x/l));midMap.set(k,id);return id;
    };
    for(const [a,b,c] of tris){const ab=mid(a,b),bc=mid(b,c),ca=mid(c,a);next.push([a,ab,ca],[b,bc,ab],[c,ca,bc],[ab,bc,ca]);}
    tris=next;
  }
  const vertices=[];
  for(const [nx,ny,nz] of pts){const r=50+10*Math.sin(2*nx)*Math.cos(2*ny)+7*Math.cos(3*nz);vertices.push(nx*r,ny*r,nz*r);}
  return {vertices,indices:tris.flat()};
}

export async function toSplinePatchBrowserChecks(page){
  const errors=[],checks=[];
  page.on('pageerror',e=>errors.push(e.message));
  await ready(page);
  await page.evaluate(()=>{
    const d=frameEngine.renderer.device;window.__patchGpuErrors=[];
    d.addEventListener('uncapturederror',e=>window.__patchGpuErrors.push(e.error.message));
    d.pushErrorScope('validation');
  });
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,cond,detail)=>{assert.ok(cond,name+': '+JSON.stringify(detail));checks.push({name,detail});};

  // 1. Complex curved car hood with stamped crease -> hybrid freeform solver builds sparse smooth Spline Patch within deviation!
  await call('scene.new');
  const hood=await call('mesh.create',{name:'Car Hood',...makeHood(24,24)});
  const hoodBefore=await call('diagnostics.mesh',{id:hood.hash,geometry:true});
  const hoodPatch=await call('mesh.toSplinePatch',{id:hood.hash,deviation:1.0,creaseAngle:15,timeLimit:5});
  check('Car hood converts to sparse smooth Spline Patch within 1.0 mm deviation',
    hoodPatch.type==='spline_patch'&&!hoodPatch.buildError&&hoodPatch.spline.cells>0&&hoodPatch.spline.cells<=40&&hoodPatch.mesh.triangles>0&&hoodPatch.report.solver==='hybrid-freeform'&&hoodPatch.report.maxDeviation<=1.0,
    {cells:hoodPatch.spline?.cells,report:hoodPatch.report});
  await call('edit.history',{action:'undo'});
  const hoodUndo=await call('diagnostics.mesh',{id:hood.hash,geometry:true});
  check('One Undo restores exact car hood polygon mesh',hoodUndo.positionsSHA256===hoodBefore.positionsSHA256&&hoodUndo.indicesSHA256===hoodBefore.indicesSHA256,{triangles:hoodUndo.triangles});

  // 2. Closed sculpted organic multi-lobe mesh -> watertight closed Spline Patch within deviation!
  await call('scene.new');
  const sculpture=await call('mesh.create',{name:'Organic Sculpture',...makeOrganicSculpture()});
  const scPatch=await call('mesh.toSplinePatch',{id:sculpture.hash,deviation:2.0,creaseAngle:44,timeLimit:6});
  const scCage=await call('spline.inspect',{id:scPatch.hash,cells:true});
  check('Closed organic sculpture converts to compact watertight Spline Patch within 2.0 mm',
    scPatch.type==='spline_patch'&&!scPatch.buildError&&scPatch.spline.cells>0&&scPatch.spline.cells<=64&&scPatch.report.maxDeviation<=2.0&&scCage.report.diagnostics.unresolvedBoundary.length===0,
    {cells:scPatch.spline?.cells,report:scPatch.report,diag:scCage.report.diagnostics});
  const saved=await call('scene.export',{includeData:true,name:'organic-patch.hash'});
  await call('scene.open',{name:'organic-patch.hash',base64:saved.base64});
  const reopened=await call('scene.inspect');
  check('Reconstructed organic Spline Patch survives HASH save/open',reopened.objects.some(o=>o.hash===scPatch.hash&&o.type==='spline_patch'&&o.spline.cells===scPatch.spline.cells));

  // 3. Variant B — Polygon selection creates NEW non-destructive Spline Patch alongside untouched original mesh!
  await call('scene.new');
  const hood2=await call('mesh.create',{name:'Scan Hood',...makeHood(20,20)});
  const origBefore=await call('diagnostics.mesh',{id:hood2.hash,geometry:true});
  const selFaces=[];
  for(let j=4;j<16;j++)for(let i=4;i<16;i++){const f=(j*20+i)*2;selFaces.push(f,f+1);}
  const subPatch=await call('mesh.toSplinePatch',{id:hood2.hash,faces:selFaces,deviation:1.0,creaseAngle:15,timeLimit:4});
  const afterScene=await call('scene.inspect');
  const origAfter=await call('diagnostics.mesh',{id:hood2.hash,geometry:true});
  check('Polygon selection creates new sibling Spline Patch (Variant B) leaving scan mesh untouched',
    subPatch.type==='spline_patch'&&subPatch.hash!==hood2.hash&&!subPatch.buildError&&subPatch.spline.cells>0&&subPatch.report.maxDeviation<=1.0&&
    afterScene.objects.some(o=>o.hash===hood2.hash&&o.type==='mesh')&&origAfter.positionsSHA256===origBefore.positionsSHA256,
    {newHash:subPatch.hash,origHash:hood2.hash,cells:subPatch.spline?.cells,report:subPatch.report});
  await call('edit.history',{action:'undo'});
  const undoScene=await call('scene.inspect');
  check('One Undo removes Variant B sibling Spline Patch cleanly',undoScene.objects.length===1&&undoScene.objects[0].hash===hood2.hash&&undoScene.objects[0].type==='mesh');

  // 4. Interactive Attributes UI: ONLY max deviation mm + disappearing Stop button, live Spline Patch, editing max deviation restarts fitting!
  await call('scene.new');
  const hood3=await call('mesh.create',{name:'Interactive Hood',...makeHood(20,20)});
  const ui=await page.evaluate(async hash=>{
    const owner=nodes.find(n=>n.nativeHash===hash);
    await frameAI.call('scene.select',{ids:[hash]});
    await FrameGeometry.patchDialog(owner,null,'freeform');
    const labelsRunning=[...document.querySelectorAll('#attrContent .attr-lab')].map(el=>el.textContent.trim()).filter(Boolean);
    const outputsRunning=document.querySelectorAll('#attrContent output').length;
    const buttonsRunning=[...document.querySelectorAll('#attrContent button')].filter(b=>!b.closest('[hidden]')).map(b=>b.textContent.trim());
    // Wait until solver finishes (or 3s) so Stop disappears when nothing left to optimize!
    const deadline=performance.now()+6000;
    while(!document.querySelector('[data-patch-stop-row]')?.hidden&&performance.now()<deadline){
      await new Promise(r=>setTimeout(r,80));
    }
    const stopHiddenDone=!!document.querySelector('[data-patch-stop-row]')?.hidden;
    const liveInstalledType=owner.type;
    // Edit max deviation mm -> fitting must restart cleanly and update in place!
    const inp=document.querySelector('[data-patch="deviation"]');
    const beforeVal=inp?.value||'';
    let restarted=false;
    if(inp){
      inp.focus();inp.value='2.5';
      inp.dispatchEvent(new Event('input',{bubbles:true}));
      inp.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));
      restarted=!document.querySelector('[data-patch-stop-row]')?.hidden;
    }
    await FrameGeometry.flush();
    const stopHiddenAfterRestart=!!document.querySelector('[data-patch-stop-row]')?.hidden;
    const applied=await FrameGeometry.endPatch(true);
    return {labelsRunning,outputsRunning,buttonsRunning,stopHiddenDone,liveInstalledType,beforeVal,restarted,stopHiddenAfterRestart,appliedType:applied?.node?.type};
  },hood3.hash);
  check('Interactive To Spline Patch UI has ONLY max deviation mm + disappearing Stop, installs live, and restarts on deviation edit',
    ui.labelsRunning.join(',')==='max deviation mm'&&ui.outputsRunning===0&&ui.buttonsRunning.join(',')==='Stop'&&
    ui.stopHiddenDone&&ui.liveInstalledType==='spline_patch'&&ui.restarted&&ui.stopHiddenAfterRestart&&ui.appliedType==='spline_patch',ui);

  // 5. Flipped-triangle + 1000x world-scale indifference!
  await call('scene.new');
  const hRaw=makeHood(20,20);
  const scaledV=hRaw.vertices.map(x=>x*0.001); // 1/1000 local, scaled 1000x in world!
  const flippedI=hRaw.indices.slice();
  for(let f=0;f<flippedI.length/3;f++)if(f%2===1){const t=flippedI[f*3+1];flippedI[f*3+1]=flippedI[f*3+2];flippedI[f*3+2]=t;}
  const fHood=await call('mesh.create',{name:'Scaled Flipped Hood',vertices:scaledV,indices:flippedI});
  const fSize=fHood.bounds.max.map((v,i)=>(v-fHood.bounds.min[i])*1000);
  await call('transform.apply',{ids:[fHood.hash],size:fSize});
  const fPatch=await call('mesh.toSplinePatch',{id:fHood.hash,deviation:1.0,creaseAngle:15,timeLimit:5});
  check('50% flipped triangles at 1000x world scale convert to accurate Spline Patch within 1.0 mm',
    fPatch.type==='spline_patch'&&!fPatch.buildError&&fPatch.spline.cells>0&&fPatch.spline.cells<=48&&fPatch.report.maxDeviation<=1.0,
    {cells:fPatch.spline?.cells,report:fPatch.report});

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__patchGpuErrors}));
  check('Zero GPU validation, uncaptured, or page errors',!gpu.validation&&!gpu.uncaptured.length&&!errors.length,{gpu,errors});
  return {pass:true,checks,errors,gpu};
}

if(process.argv[1]===fileURLToPath(import.meta.url)){
  const session=await launch({headless:process.argv.includes('--headless')});
  try{
    const result=await toSplinePatchBrowserChecks(session.page);
    console.log(JSON.stringify(result,null,2));
  }catch(e){
    console.error(e);
    process.exitCode=1;
  }finally{
    await session.close();
  }
}
