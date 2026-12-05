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
  check('Replacing and retopologizing geometry preserves the original owner hash',
    hoodHash===hood.hash&&afterHash===hood.hash,{created:hood.hash,replaced:hoodHash,retopologized:afterHash});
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

  // 3. Interactive Attributes dialog: ONLY angle ° and deviation mm (zero clutter/buttons/outputs), live apply, Cancel restores untouched!
  const uiRes=await page.evaluate(async([hash,faces])=>{
    const owner=nodes.find(n=>n.nativeHash===hash);
    await frameAI.call('scene.select',{ids:[hash]});
    await FrameGeometry.retopoDialog(owner,faces);
    await FrameGeometry.flush();
    const labels=[...document.querySelectorAll('#attrContent .attr-lab')].map(el=>el.textContent.trim());
    const outputs=document.querySelectorAll('#attrContent output').length;
    const buttons=document.querySelectorAll('#attrContent button').length;
    const trisPreview=frameEngine.scene.meshes.find(m=>m.hashId===hash)?.triangleCount;
    await FrameGeometry.endRetopo(false); // Cancel restores exact original mesh (0 Undo)!
    const trisAfterCancel=frameEngine.scene.meshes.find(m=>m.hashId===hash)?.triangleCount;
    await FrameGeometry.retopoDialog(owner,faces);
    await FrameGeometry.flush();
    await FrameGeometry.endRetopo(true); // Commit in 1 Undo!
    const trisAfterApply=frameEngine.scene.meshes.find(m=>m.hashId===owner.nativeHash)?.triangleCount;
    return {labels,outputs,buttons,trisPreview,trisAfterCancel,trisAfterApply};
  },[hoodHash,selFaces]);
  check('Interactive Retopology Attributes shows ONLY angle ° and deviation mm (zero clutter/buttons), Cancel restores, commit keeps result',
    uiRes.labels.join(',')==='angle °,deviation mm'&&uiRes.outputs===0&&uiRes.buttons===0&&uiRes.trisPreview<3200&&uiRes.trisAfterCancel===3200&&uiRes.trisAfterApply<3200,uiRes);

  // 4. Flipped-triangle indifference: 50% flipped triangles produce same 2 smooth sheets & manifold output!
  await call('scene.new');
  const flippedIdx=indices.slice();
  for(let f=0;f<flippedIdx.length/3;f++)if(f%2===1){const t=flippedIdx[f*3+1];flippedIdx[f*3+1]=flippedIdx[f*3+2];flippedIdx[f*3+2]=t;}
  const fHood=await call('mesh.create',{name:'Flipped Hood',vertices,indices:flippedIdx});
  const fRes=await call('mesh.retopologize',{id:fHood.hash,faces:selFaces,angle:10,deviation:0.8,creaseAngle:15});
  const fTopo=(await call('mesh.inspect',{id:fRes.object.hash,topology:true,faces:[0]})).topology;
  check('50% flipped triangles retopologize cleanly with identical 2 sheets and zero nonmanifold edges',
    fRes.report.sheets===2&&fRes.report.lockedEdgesPreserved===fRes.report.lockedEdges&&fTopo.nonmanifold.length===0,{report:fRes.report,nonmanifold:fTopo.nonmanifold.length});

  // 5. 1000x world scale + flat subdivided plane collapses to minimal boundary-only triangulation!
  await call('scene.new');
  const flatV=[],flatI=[];
  const N=20;
  for(let j=0;j<=N;j++)for(let i=0;i<=N;i++)flatV.push((i/N-0.5)*1.0,0,(j/N-0.5)*1.0); // 1m in local units -> 1000 mm in world!
  for(let j=0;j<N;j++)for(let i=0;i<N;i++){const a=j*(N+1)+i,b=a+1,c=a+N+1,d=c+1;flatI.push(a,c,b,b,c,d);}
  const flatMesh=await call('mesh.create',{name:'Scaled Flat Plane',vertices:flatV,indices:flatI});
  await call('transform.apply',{ids:[flatMesh.hash],size:[1000,0,1000]});
  const flatRet=await call('mesh.retopologize',{id:flatMesh.hash,angle:10,deviation:1.0});
  check('Flat 800-tri plane at 1000x world scale collapses all interior vertices to minimal boundary triangulation',
    flatRet.report.inputTriangles===800&&flatRet.report.outputTriangles<=82&&flatRet.report.maxDeviation<0.05,flatRet.report);

  // 6. Beveled Flat Board (smoothly connected flat top + R=4mm rounded bevels): flat top & straight bevel collapse cleanly with bounded valence!
  await call('scene.new');
  const bV=[],bI=[];
  const bN=24,bL=240,bW=60,bR=4,bH=20;
  const bProf=[
    [-bW/2-bR,-bH],[-bW/2-bR,-bR],
    [-bW/2-bR*Math.cos(Math.PI/6),-bR+bR*Math.sin(Math.PI/6)],
    [-bW/2-bR*Math.cos(Math.PI/3),-bR+bR*Math.sin(Math.PI/3)],
    [-bW/2,0],[bW/2,0],
    [bW/2+bR*Math.cos(Math.PI/3),-bR+bR*Math.sin(Math.PI/3)],
    [bW/2+bR*Math.cos(Math.PI/6),-bR+bR*Math.sin(Math.PI/6)],
    [bW/2+bR,-bR],[bW/2+bR,-bH]
  ];
  for(let i=0;i<=bN;i++){
    const z=(i/bN-0.5)*bL;
    for(let j=0;j<bProf.length;j++)bV.push(bProf[j][0],bProf[j][1],z);
  }
  for(let i=0;i<bN;i++)for(let j=0;j<bProf.length-1;j++){
    const a=i*bProf.length+j,b=a+1,c=(i+1)*bProf.length+j,d=c+1;
    if(j===4)bI.push(a,c,b,b,c,d);
    else{
      const m=bV.length/3;
      bV.push((bV[a*3]+bV[b*3]+bV[c*3]+bV[d*3])*0.25,(bV[a*3+1]+bV[b*3+1]+bV[c*3+1]+bV[d*3+1])*0.25,(bV[a*3+2]+bV[b*3+2]+bV[c*3+2]+bV[d*3+2])*0.25);
      bI.push(a,c,m,c,d,m,d,b,m,b,a,m);
    }
  }
  const board=await call('mesh.create',{name:'Beveled Flat Board',vertices:bV,indices:bI});
  const boardRet=await call('mesh.retopologize',{id:board.hash,angle:12,deviation:0.5,smooth:10});
  check('Smoothly connected flat board with R=4mm bevel collapses aggressively without sunburst hubs',
    boardRet.report.inputTriangles===816&&boardRet.report.outputTriangles<=300&&boardRet.report.lockedEdgesPreserved===boardRet.report.lockedEdges&&boardRet.report.maxValence<=14,
    boardRet.report);

  // 7. Smooth mm suppresses >44-deg noisy micro-bump facets during retopology while preserving outer boundaries!
  await call('scene.new');
  const nV=[],nI=[],nN=24;
  for(let j=0;j<=nN;j++)for(let i=0;i<=nN;i++){
    const x=(i/nN-0.5)*200,z=(j/nN-0.5)*200;
    const interior=i>1&&i<nN-1&&j>1&&j<nN-1;
    // Sharp micro-sawtooth corrugation (>55 deg dihedral > 44 deg creaseAngle, amplitude 3.5 mm)
    const y=interior?(i%2===0?3.5:-3.5):0;
    nV.push(x,y,z);
  }
  for(let j=0;j<nN;j++)for(let i=0;i<nN;i++){const a=j*(nN+1)+i,b=a+1,c=a+nN+1,d=c+1;nI.push(a,c,b,b,c,d);}
  const noisySlab=await call('mesh.create',{name:'Noisy Slab',vertices:nV,indices:nI});
  const rawRet=await call('mesh.retopologize',{id:noisySlab.hash,angle:12,deviation:4.5,smooth:0});
  await call('edit.history',{action:'undo'});
  const smoothRet=await call('mesh.retopologize',{id:noisySlab.hash,angle:12,deviation:4.5,smooth:25});
  check('Smooth mm suppresses >44-deg micro-bump noise and collapses noisy flat slab far more cleanly than smooth=0',
    rawRet.report.outputTriangles>800&&smoothRet.report.sheets===1&&smoothRet.report.outputTriangles<160&&smoothRet.report.lockedEdgesPreserved===smoothRet.report.lockedEdges,
    {rawTris:rawRet.report.outputTriangles,smoothTris:smoothRet.report.outputTriangles,rawSheets:rawRet.report.sheets,smoothSheets:smoothRet.report.sheets});

  for(const storage of ['auto','texture']){
    await call('scene.new');
    const vertices=[0,0,0,4,0,0,0,4,0],indices=[0,1,2],uv=[0,0,1,0,0,1];
    const {hash:id}=await call('mesh.create',{vertices,indices,storage});
    const instance=await call('scene.create',{type:'instance',params:{object:id}});
    const corners=async()=>(await call('uv.inspect',{id,includeTriangles:true})).triangles.flatMap(t=>t.uv.flat());
    const history=action=>call('edit.history',{action});
    await call('mesh.replace',{id,vertices,indices,uv});
    await call('uv.transform',{id,translate:[0.5,-0.25]});
    const shifted=[0.5,-0.25,1.5,-0.25,0.5,0.75];
    assert.deepEqual(await corners(),shifted);
    await history('undo');assert.deepEqual(await corners(),uv);
    await history('redo');assert.deepEqual(await corners(),shifted);
    await call('mesh.edit',{id,op:'delete',mode:'polygon',faces:[0],useSelection:false});
    const faceCount=async()=>(await call('mesh.inspect',{id,topology:true})).faces.length;
    assert.equal(await faceCount(),0);
    await history('undo');assert.equal(await faceCount(),1);assert.deepEqual(await corners(),shifted);
    await history('redo');assert.equal(await faceCount(),0);
    await history('undo');assert.deepEqual(await corners(),shifted);
    const objects=(await call('scene.inspect')).objects;
    check(storage+' topology and UV history restore exact corners and keep the Instance source',
      objects.find(o=>o.hash===instance.hash)?.params.object===id&&objects.some(o=>o.hash===id),{storage,id});
  }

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
