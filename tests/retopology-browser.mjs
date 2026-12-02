import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';
import {launch,ready} from '../tools/browser.mjs';

function makeCreasedHood(nx=40,ny=40){
  const vertices=[],indices=[],uv=[];
  for(let j=0;j<=ny;j++){
    const v=j/ny;
    for(let i=0;i<=nx;i++){
      const u=i/nx;
      const x=(u-0.5)*200,z=(v-0.5)*160;
      const y=22*Math.sin(Math.PI*v)+8*Math.cos(Math.PI*(u-0.5))-48*Math.abs(u-0.5);
      vertices.push(x,y,z);
    }
  }
  for(let j=0;j<ny;j++)for(let i=0;i<nx;i++){
    const a=j*(nx+1)+i,b=a+1,c=a+nx+1,d=c+1;
    indices.push(a,c,b,b,c,d);
    const u0=i/nx,u1=(i+1)/nx,v0=j/ny,v1=(j+1)/ny;
    uv.push(u0,v0, u0,v1, u1,v0,  u1,v0, u0,v1, u1,v1);
  }
  return {vertices,indices,uv};
}

export async function retopologyBrowserChecks(page){
  const errors=[],checks=[];
  page.on('pageerror',e=>errors.push(e.message));
  await ready(page);
  await page.evaluate(()=>{
    const d=frameEngine.renderer.device;window.__retopoGpuErrors=[];
    d.addEventListener('uncapturederror',e=>window.__retopoGpuErrors.push(e.error.message));
    d.pushErrorScope('validation');
  });
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,cond,detail)=>{assert.ok(cond,name+': '+JSON.stringify(detail));checks.push({name,detail});};

  // 1. High-poly curved hood with sharp internal crease + UV + Material mask + Curvature mask!
  const {vertices,indices,uv}=makeCreasedHood(40,40);
  const hood=await call('mesh.create',{name:'Car Hood',vertices,indices});
  const mat=await call('material.create',{name:'Paint',params:{h:210,s:70,l:55}});
  const selFaces=[];
  for(let j=6;j<34;j++)for(let i=6;i<34;i++){const f=(j*40+i)*2;selFaces.push(f,f+1);} // 1568 faces crossing central crease!
  await call('mesh.replace',{id:hood.hash,vertices,indices,sourceFaces:Array.from({length:indices.length/3},(_,i)=>i),uv});
  const hoodHash=(await call('scene.inspect')).objects.find(o=>o.type==='mesh').hash;
  await call('material.assign',{id:hoodHash,material:mat.uid,faces:selFaces});
  await call('view.edgeAngles',{id:hoodHash,enabled:true,mode:'Bend',faces:selFaces,add:true});

  const beforeDiag=await call('diagnostics.mesh',{id:hoodHash,geometry:true});
  const beforeTopo=(await call('mesh.inspect',{id:hoodHash,topology:true,faces:[0]})).topology;
  const res=await call('mesh.retopologize',{id:hoodHash,faces:selFaces,angle:10,deviation:0.8,creaseAngle:15});
  const afterHash=res.object.hash;
  const afterTopo=(await call('mesh.inspect',{id:afterHash,topology:true,faces:[0]})).topology;
  const appAfter=await call('diagnostics.appearance',{id:afterHash,corners:[0,1,2],faces:[0]});
  const curvAfter=await call('view.edgeAngles',{id:afterHash});

  check('Selection retopology significantly reduces triangle count within deviation',
    res.report.selectedInputTriangles===1568&&res.report.selectedOutputTriangles<600&&res.report.maxDeviation<=0.85,res.report);
  check('100% of selection boundary edges AND internal crease edges are preserved without splitting',
    res.report.sheets===2&&res.report.lockedEdges===140&&res.report.lockedEdgesPreserved===res.report.lockedEdges,res.report);
  check('Stitched output mesh is manifold, oriented, and preserves exact outer perimeter boundary count',
    afterTopo.nonmanifold.length===0&&afterTopo.orientationWarnings===0&&afterTopo.boundary.length===beforeTopo.boundary.length,{before:beforeTopo.boundary.length,after:afterTopo.boundary.length,nonmanifold:afterTopo.nonmanifold.length,orientWarn:afterTopo.orientationWarnings});
  check('UVs, material mask, and masked Curvature tag survive retopology',
    !!appAfter.uv&&appAfter.materials.some(m=>m.material===mat.uid&&m.triangles>0)&&curvAfter.tags?.length===1&&!!curvAfter.tags[0].mask,{appAfter,curvAfter});

  // 2. Single Undo restores exact original GPU buffers & triangle count!
  await call('edit.history',{action:'undo'});
  const undoDiag=await call('diagnostics.mesh',{id:hoodHash,geometry:true});
  check('One Undo restores exact pre-retopology buffers',
    undoDiag.triangles===beforeDiag.triangles&&undoDiag.positionsSHA256===beforeDiag.positionsSHA256&&undoDiag.indicesSHA256===beforeDiag.indicesSHA256,{before:beforeDiag.triangles,undo:undoDiag.triangles});

  // 3. Interactive Attributes dialog: live preview -> Cancel restores untouched (0 Undo), then Apply commits 1 Undo!
  const uiRes=await page.evaluate(async([hash,faces])=>{
    const owner=nodes.find(n=>n.nativeHash===hash);
    await frameAI.call('scene.select',{ids:[hash]});
    await FrameGeometry.retopoDialog(owner,faces);
    await FrameGeometry.flush();
    const statusPreview=document.querySelector('[data-retopo-status]')?.textContent||'';
    const creaseRow=document.querySelector('[data-retopo="crease"]')?.closest('.attr-row')?.getBoundingClientRect();
    const statusBox=document.querySelector('[data-retopo-status]')?.getBoundingClientRect();
    const btnRow=document.querySelector('[data-retopo-apply]')?.closest('.attr-row')?.getBoundingClientRect();
    const noOverlap=!!(creaseRow&&statusBox&&btnRow&&statusBox.top>=creaseRow.bottom-0.5&&btnRow.top>=statusBox.bottom-0.5);
    const trisPreview=frameEngine.scene.meshes.find(m=>m.hashId===hash)?.triangleCount;
    await FrameGeometry.endRetopo(false); // Cancel!
    const trisAfterCancel=frameEngine.scene.meshes.find(m=>m.hashId===hash)?.triangleCount;
    await FrameGeometry.retopoDialog(owner,faces);
    await FrameGeometry.flush();
    await FrameGeometry.endRetopo(true); // Apply!
    const trisAfterApply=frameEngine.scene.meshes.find(m=>m.hashId===owner.nativeHash)?.triangleCount;
    return {statusPreview,noOverlap,trisPreview,trisAfterCancel,trisAfterApply};
  },[hoodHash,selFaces]);
  check('Interactive Retopology preview shows live result without overlap, Cancel restores exact mesh, Apply commits cleanly',
    uiRes.statusPreview.includes('locked')&&uiRes.noOverlap&&uiRes.trisPreview<3200&&uiRes.trisAfterCancel===3200&&uiRes.trisAfterApply<3200,uiRes);

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__retopoGpuErrors}));
  check('Zero GPU validation, uncaptured, or page errors',!gpu.validation&&!gpu.uncaptured.length&&!errors.length,{gpu,errors});
  return {pass:true,checks,errors,gpu};
}

if(process.argv[1]===fileURLToPath(import.meta.url)){
  const session=await launch({headless:process.argv.includes('--headless')});
  try{
    const result=await retopologyBrowserChecks(session.page);
    console.log(JSON.stringify(result,null,2));
  }catch(e){
    console.error(e);
    process.exitCode=1;
  }finally{
    await session.close();
  }
}
