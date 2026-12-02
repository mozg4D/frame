import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';
import {launch,ready} from '../tools/browser.mjs';
import {cylinder,icosphere} from './curvature-prediction-fixtures.mjs';

function makeSaddle(nx=24,ny=24,size=80,amp=16){
  const vertices=[],indices=[];
  for(let j=0;j<=ny;j++){
    const v=(j/ny-0.5)*2;
    for(let i=0;i<=nx;i++){
      const u=(i/nx-0.5)*2;
      const x=u*size*0.5,z=v*size*0.5,y=amp*(u*u-v*v);
      vertices.push(x,y,z);
    }
  }
  for(let j=0;j<ny;j++)for(let i=0;i<nx;i++){
    const a=j*(nx+1)+i,b=a+1,c=a+nx+1,d=c+1;
    indices.push(a,c,b,b,c,d);
  }
  return [vertices,indices];
}

function makeNoisyCylinder(sides=32,rows=24,R=50,H=100,noiseAmp=0.35){
  const vertices=[],indices=[];
  for(let r=0;r<=rows;r++){
    const y=r/rows*H;
    for(let i=0;i<sides;i++){
      const a=i/sides*Math.PI*2;
      const jitter=r>0&&r<rows?Math.sin(i*7.13+r*11.37)*noiseAmp:0;
      const rad=R+jitter;
      vertices.push(rad*Math.cos(a),y,rad*Math.sin(a));
    }
  }
  for(let r=0;r<rows;r++)for(let i=0;i<sides;i++){
    const a=r*sides+i,b=r*sides+(i+1)%sides,c=a+sides,d=b+sides;
    indices.push(a,b,d,a,d,c);
  }
  return [vertices,indices];
}

function makeDenseSheet(nx=275,ny=275){
  const vertices=[],indices=[];
  for(let j=0;j<=ny;j++){
    const v=j/ny;
    for(let i=0;i<=nx;i++){
      const u=i/nx;
      const x=(u-0.5)*200,z=(v-0.5)*200;
      const y=25*Math.sin(Math.PI*u)*Math.sin(Math.PI*v);
      vertices.push(x,y,z);
    }
  }
  for(let j=0;j<ny;j++)for(let i=0;i<nx;i++){
    const a=j*(nx+1)+i,b=a+1,c=a+nx+1,d=c+1;
    indices.push(a,c,b,b,c,d);
  }
  return [vertices,indices];
}

export async function curvatureGpuChecks(page){
  const errors=[],checks=[];
  page.on('pageerror',e=>errors.push(e.message));
  await ready(page);
  await page.evaluate(()=>{
    const d=frameEngine.renderer.device;window.__curvGpuErrors=[];
    d.addEventListener('uncapturederror',e=>window.__curvGpuErrors.push(e.error.message));
    d.pushErrorScope('validation');
  });
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,cond,detail)=>{assert.ok(cond,name+': '+JSON.stringify(detail));checks.push({name,detail});};

  // 1. Sphere R=50: Bend ≈ 0.02, Gaussian ≈ 0.02 (both axes curve equally!)
  await call('scene.new');
  const [sv,si]=icosphere(3,50);
  const sphere=await call('mesh.create',{name:'Sphere R50',vertices:sv,indices:si});
  const sBend=await call('view.edgeAngles',{id:sphere.hash,enabled:true,mode:'Bend'});
  check('Sphere R=50 Bend curvature matches 1/50',Math.abs(sBend.maxCurvature-0.02)<0.001&&Math.abs(sBend.minRadius-50)<2.5,sBend);
  const sGauss=await call('view.edgeAngles',{id:sphere.hash,enabled:true,mode:'Gaussian'});
  check('Sphere R=50 Gaussian thermoforming stretch matches 1/50',Math.abs(sGauss.maxCurvature-0.02)<0.001&&Math.abs(sGauss.minRadius-50)<2.5,sGauss);

  // 2. Cylinder R=50 (no recognizeCylinder hack!): Bend ≈ 0.02, Gaussian ≈ 0, Angle ≈ 90°!
  await call('scene.new');
  const [cv,ci]=cylinder(32,50,true,false,undefined,false,false);
  const cyl=await call('mesh.create',{name:'Cylinder R50',vertices:cv,indices:ci});
  const cBend=await call('view.edgeAngles',{id:cyl.hash,enabled:true,mode:'Bend'});
  check('Cylinder R=50 Bend curvature matches 1/50 without special-case fit',Math.abs(cBend.maxCurvature-0.02)<0.001,cBend);
  const cGauss=await call('view.edgeAngles',{id:cyl.hash,enabled:true,mode:'Gaussian'});
  check('Cylinder Gaussian thermoforming stretch is zero (developable)',cGauss.maxCurvature<0.0005,cGauss);
  const cAngle=await call('view.edgeAngles',{id:cyl.hash,enabled:true,mode:'Angle'});
  check('Cylinder Angle mode reports 90 deg cap seam',Math.abs(cAngle.maxDegrees-90)<0.5,cAngle);

  // 3. Irregular skinny-triangle cylinder: unit-edge Rusinkiewicz stays accurate with zero Gaussian stretch!
  await call('scene.new');
  const [icv,ici]=cylinder(24,100,false,true,undefined,true,false);
  const icyl=await call('mesh.create',{name:'Irregular Cylinder R100',vertices:icv,indices:ici});
  const icBend=await call('view.edgeAngles',{id:icyl.hash,enabled:true,mode:'Bend'});
  const icGauss=await call('view.edgeAngles',{id:icyl.hash,enabled:true,mode:'Gaussian'});
  check('Irregular cylinder Bend ≈ 0.01 and Gaussian ≈ 0',Math.abs(icBend.maxCurvature-0.01)<0.0015&&icGauss.maxCurvature<0.0005,{icBend,icGauss});

  // 4. Saddle (negative Gaussian curvature K < 0): sqrt(|k1*k2|) > 0!
  await call('scene.new');
  const [sadV,sadI]=makeSaddle(24,24,80,16);
  const saddle=await call('mesh.create',{name:'Saddle',vertices:sadV,indices:sadI});
  const sadGauss=await call('view.edgeAngles',{id:saddle.hash,enabled:true,mode:'Gaussian'});
  check('Saddle double-axis Gaussian stretch is strongly non-zero',sadGauss.maxCurvature>0.015&&sadGauss.minRadius>0&&sadGauss.minRadius<60,sadGauss);

  // 5. GPU tangential smoothing (smooth > 0 mm) reduces high-frequency scan noise!
  await call('scene.new');
  const [nv,ni]=makeNoisyCylinder(32,24,50,100,0.4);
  const noisy=await call('mesh.create',{name:'Noisy Scan',vertices:nv,indices:ni});
  const rawBend=await call('view.edgeAngles',{id:noisy.hash,enabled:true,mode:'Bend',smooth:0});
  const smoothBend=await call('view.edgeAngles',{id:noisy.hash,enabled:true,mode:'Bend',smooth:6});
  check('GPU tangential smooth denoises scan curvature toward true 0.02',smoothBend.maxCurvature<rawBend.maxCurvature*0.85&&Math.abs(smoothBend.maxCurvature-0.02)<0.012,{raw:rawBend.maxCurvature,smooth:smoothBend.maxCurvature});

  // 6. Fixed minRadius & maxAngle ceilings + readout
  await call('scene.new');
  const sph2=await call('mesh.create',{name:'Sphere Fixed',vertices:sv,indices:si});
  const fixed=await call('view.edgeAngles',{id:sph2.hash,enabled:true,mode:'Bend',minRadius:25});
  check('Fixed minRadius parameter persists on Curvature tag and sets exact ceiling 1/R',fixed.tags?.[0]?.minRadius===25&&Math.abs(fixed.tags[0].ceiling-0.04)<1e-6&&fixed.mode==='Bend',fixed);

  // 7. Unlimited Masked Curvature tags (multiple masks on one mesh + transparent material on uncovered faces + solid-wire + HASH round-trip + Undo/Redo)
  await call('scene.new');
  const masked=await call('mesh.create',{name:'Masked Sphere',vertices:sv,indices:si});
  const glass=await call('material.create',{name:'Glass',params:{opac:45,h:210,s:70,l:65}});
  await call('material.assign',{id:masked.hash,material:glass.uid});
  const fA=Array.from({length:80},(_,i)=>i),fB=Array.from({length:80},(_,i)=>i+80),fC=Array.from({length:60},(_,i)=>i+160);
  await call('view.edgeAngles',{id:masked.hash,enabled:true,mode:'Bend',faces:fA,add:true});
  await call('view.edgeAngles',{id:masked.hash,enabled:true,mode:'Gaussian',faces:fB,add:true});
  const multi=await call('view.edgeAngles',{id:masked.hash,enabled:true,mode:'Angle',faces:fC,add:true});
  await call('view.set',{shading:'solid-wire',focus:masked.hash});
  check('Three simultaneous masked Curvature tags attach alongside transparent material',multi.tags?.length===3&&multi.tags.every(t=>!!t.mask),multi);
  const exported=await call('scene.export',{includeData:true,name:'masked-curvature.hash'});
  await call('scene.open',{name:'masked-curvature.hash',base64:exported.base64});
  const reopened=await call('view.edgeAngles',{id:masked.hash});
  check('All three masked Curvature tags and modes survive HASH save/open',reopened.tags?.length===3&&reopened.tags.map(t=>t.mode).join(',')==='Bend,Gaussian,Angle'&&reopened.tags.every(t=>!!t.mask),reopened);
  await call('view.edgeAngles',{id:masked.hash,enabled:false});
  const cleared=await call('view.edgeAngles',{id:masked.hash});
  await call('edit.history',{action:'undo'});
  const undone=await call('view.edgeAngles',{id:masked.hash});
  check('Removing and Undoing masked Curvature tags restores all three tags',!cleared.enabled&&undone.tags?.length===3, {cleared,undone});

  // 8. Zero artificial limits: >150,000 triangles mesh AND Cloner with >200 non-uniformly scaled/sheared instances!
  await call('scene.new');
  const [dv,di]=makeDenseSheet(275,275); // 151,250 triangles!
  const dense=await call('mesh.create',{name:'Dense 151k',vertices:dv,indices:di});
  const denseCurv=await call('view.edgeAngles',{id:dense.hash,enabled:true,mode:'Gaussian'});
  check('Mesh with >150,000 triangles computes GPU curvature with zero triangle limit',dense.mesh.triangles===151250&&denseCurv.enabled&&!denseCurv.pending&&denseCurv.maxCurvature>0.005,denseCurv);

  await call('scene.new');
  const unitSph=await call('mesh.create',{name:'Unit Sphere',vertices:icosphere(2,20)[0],indices:icosphere(2,20)[1]});
  const cloner=await call('scene.create',{type:'cloner',inputs:[unitSph.hash],params:{type:'matrix','count x':6,'count y':6,'count z':6,'spacing x':60,'spacing y':60,'spacing z':60,'uniform scale':false,'random scale x':40,'random scale y':25,'random scale z':50}});
  const clonerCurv=await call('view.edgeAngles',{id:cloner.hash,enabled:true,mode:'Bend'});
  await call('view.set',{shading:'solid',focus:cloner.hash});
  check('Cloner with 216 non-uniformly scaled instances computes GPU curvature with zero occurrence limit',clonerCurv.enabled&&!clonerCurv.pending&&clonerCurv.maxCurvature>0.02,clonerCurv);

  // 9. Flipped-triangle indifference: randomly flipping 50% of triangles produces identical Angle/Bend/Gaussian curvature!
  await call('scene.new');
  const flipI=si.slice();
  for(let f=0;f<flipI.length/3;f++)if(f%2===1){const t=flipI[f*3+1];flipI[f*3+1]=flipI[f*3+2];flipI[f*3+2]=t;}
  const flipSph=await call('mesh.create',{name:'Flipped Sphere R50',vertices:sv,indices:flipI});
  const fBend=await call('view.edgeAngles',{id:flipSph.hash,enabled:true,mode:'Bend'});
  const fGauss=await call('view.edgeAngles',{id:flipSph.hash,enabled:true,mode:'Gaussian'});
  const fAngle=await call('view.edgeAngles',{id:flipSph.hash,enabled:true,mode:'Angle'});
  check('50% flipped triangles produce identical Bend, Gaussian and Angle curvature (zero fake creases)',
    Math.abs(fBend.maxCurvature-0.02)<0.0015&&Math.abs(fGauss.maxCurvature-0.02)<0.0015&&fAngle.maxDegrees<25,
    {fBend:fBend.maxCurvature,fGauss:fGauss.maxCurvature,fAngle:fAngle.maxDegrees});

  // 10. Flat subdivided plate with skinny triangles & 178-deg obtuse cap slivers has zero fake curvature!
  await call('scene.new');
  const flatV=[],flatI=[];
  for(let j=0;j<=12;j++)for(let i=0;i<=12;i++)flatV.push(i*i*0.8,0,j*10);
  for(let j=0;j<12;j++)for(let i=0;i<12;i++){const a=j*13+i,b=a+1,c=a+13,d=c+1;flatI.push(a,c,b,b,c,d);}
  const flatPlate=await call('mesh.create',{name:'Flat Plate',vertices:flatV,indices:flatI});
  const flatBend=await call('view.edgeAngles',{id:flatPlate.hash,enabled:true,mode:'Bend'});
  check('Flat subdivided plate reports zero curvature',flatBend.maxCurvature<1e-4,flatBend);

  // 10b. Long zig-zag flat board (zero interior vertices) meeting densely tessellated <44-deg R=4mm rounded bevels:
  // Zero orange/cyan bleed onto flat faces across smooth = 0, 10, 25, 50 mm, while bevel keeps true ~0.25 curvature!
  await call('scene.new');
  const bV=[],bI=[],bFlat=[];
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
    for(let j=0;j<bProf.length;j++){
      const jz=(j===4||j===5)&&i>0&&i<bN?(i%2===0?1.2:-1.2):0;
      bV.push(bProf[j][0],bProf[j][1],z+jz);
    }
  }
  for(let i=0;i<bN;i++)for(let j=0;j<bProf.length-1;j++){
    const a=i*bProf.length+j,b=a+1,c=(i+1)*bProf.length+j,d=c+1,f0=bI.length/3;
    if(j===4){
      if(i%2===0)bI.push(a,c,b,b,c,d);else bI.push(a,c,d,a,d,b);
      bFlat.push(f0,f0+1);
    }else{
      const m=bV.length/3;
      bV.push((bV[a*3]+bV[b*3]+bV[c*3]+bV[d*3])*0.25,(bV[a*3+1]+bV[b*3+1]+bV[c*3+1]+bV[d*3+1])*0.25,(bV[a*3+2]+bV[b*3+2]+bV[c*3+2]+bV[d*3+2])*0.25);
      bI.push(a,c,m,c,d,m,d,b,m,b,a,m);
    }
  }
  const board=await call('mesh.create',{name:'Beveled Flat Board',vertices:bV,indices:bI});
  const boardCheck=await page.evaluate(async([hash,flatFaces])=>{
    const mesh=frameEngine.scene.meshes.find(x=>x.hashId===hash);
    const out={};
    for(const sm of [0,10,25,50]){
      const r=await frameAI.call('view.edgeAngles',{id:hash,enabled:true,mode:'Bend',smooth:sm});
      const pred=await frameEngine.readMeshSurfacePrediction(frameEngine.renderer,mesh,sm);
      let maxFlat=0;
      for(const f of flatFaces)for(let k=0;k<3;k++){
        const al=pred.renderIndices[f*3+k];
        maxFlat=Math.max(maxFlat,Math.abs(pred.surface[al*4]),Math.abs(pred.surface[al*4+1]));
      }
      out['s'+sm]={ceil:r.tags[0].ceiling,maxFlat,ratio:maxFlat/Math.max(r.tags[0].ceiling,1e-9)};
    }
    return out;
  },[board.hash,bFlat]);
  check('Stretched flat board meeting <44-deg dense R=4mm bevel keeps <3% flat curvature across smooth 0..50mm',
    boardCheck.s0.ceil>0.18&&boardCheck.s0.ratio<0.03&&boardCheck.s10.ratio<0.03&&boardCheck.s25.ratio<0.03&&boardCheck.s50.ratio<0.03,
    boardCheck);

  // 10c. Obtuse 178-deg cap sliver adjacent to gentle curve does not create a >1.0 spike!
  await call('scene.new');
  const capV=[
    0,0,0, 10,0,0, 20,0,0,
    0,0,10, 10,0.08,10, 20,0,10, // obtuse 179-deg cap vertex at (10,0.08,10) with height 0.08mm!
    0,-2,20, 10,-2,20, 20,-2,20  // 11-deg tilted strip below
  ];
  const capI=[0,3,1, 1,3,4, 1,4,2, 2,4,5, 3,5,4, 3,6,4, 4,6,7, 4,7,5, 5,7,8];
  const capMesh=await call('mesh.create',{name:'Obtuse Cap Sliver',vertices:capV,indices:capI});
  const capBend=await call('view.edgeAngles',{id:capMesh.hash,enabled:true,mode:'Bend',smooth:0});
  check('Ill-conditioned 178-deg obtuse cap sliver is rejected without curvature spike',capBend.maxCurvature<0.08,capBend);

  // 10d. Cylinder R=50 stays exact under bilateral normal smoothing (smooth=15mm)
  await call('scene.new');
  const cylSm=await call('mesh.create',{name:'Cyl Smooth',vertices:cv,indices:ci});
  const cylSmRes=await call('view.edgeAngles',{id:cylSm.hash,enabled:true,mode:'Bend',smooth:15});
  check('Cylinder R=50 preserves exact 0.02 curvature under smooth=15mm bilateral filtering',Math.abs(cylSmRes.maxCurvature-0.02)<0.001,cylSmRes);

  // 11. Curvature retopology option (non-destructive) + clean Attributes UI (units, retopology toggle, zero clutter/output readout)!
  await call('scene.new');
  const retopoSph=await call('mesh.create',{name:'Retopo Curv Sphere',vertices:sv,indices:si});
  const rCurv=await call('view.edgeAngles',{id:retopoSph.hash,enabled:true,mode:'Bend',retopology:true});
  const uiCurv=await page.evaluate(h=>{
    const n=nodes.find(x=>x.nativeHash===h);
    const idx=n.tags.findIndex(t=>t.kind==='curvature');
    selectedTag={owner:n.id,index:idx};
    activateTab('tabAttributes');renderAttributes();
    return {
      labels:[...document.querySelectorAll('#attrContent .attr-lab')].map(el=>el.textContent.trim()),
      outputs:document.querySelectorAll('#attrContent output').length,
      buttons:[...document.querySelectorAll('#attrContent button')].map(el=>el.textContent.trim())
    };
  },retopoSph.hash);
  const savedR=await call('scene.export',{includeData:true,name:'retopo-curv.hash'});
  await call('scene.open',{name:'retopo-curv.hash',base64:savedR.base64});
  const reopenedR=await call('view.edgeAngles',{id:retopoSph.hash});
  check('Curvature retopology option computes cleanly, persists in HASH, and Attributes shows units + toggle with zero clutter',
    !rCurv.pending&&rCurv.tags?.[0]?.retopology===true&&Math.abs(rCurv.maxCurvature-0.02)<0.005&&
    reopenedR.tags?.[0]?.retopology===true&&
    uiCurv.labels.join(',')==='mode,smooth mm,min radius mm,retopology'&&uiCurv.outputs===0&&uiCurv.buttons.includes('on'),
    {rCurv,reopenedR,uiCurv});

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__curvGpuErrors}));
  check('Zero GPU validation, uncaptured, or page errors',!gpu.validation&&!gpu.uncaptured.length&&!errors.length,{gpu,errors});
  return {pass:true,checks,errors,gpu};
}

if(process.argv[1]===fileURLToPath(import.meta.url)){
  const session=await launch({headless:process.argv.includes('--headless')});
  try{
    const result=await curvatureGpuChecks(session.page);
    // Also verify paged-texture backend (?force-paged)!
    const pagedPage=await session.context.newPage();
    await pagedPage.goto(session.url+'?force-paged');
    await ready(pagedPage);
    await pagedPage.evaluate(()=>{
      const d=frameEngine.renderer.device;window.__pagedCurvErrors=[];
      d.addEventListener('uncapturederror',e=>window.__pagedCurvErrors.push(e.error.message));
      d.pushErrorScope('validation');
    });
    const pagedRes=await pagedPage.evaluate(async([sv,si])=>{
      const m=await frameAI.call('mesh.create',{name:'Paged Sphere',vertices:sv,indices:si});
      const b=await frameAI.call('view.edgeAngles',{id:m.hash,enabled:true,mode:'Bend',smooth:0});
      const bSm=await frameAI.call('view.edgeAngles',{id:m.hash,enabled:true,mode:'Bend',smooth:10});
      const g=await frameAI.call('view.edgeAngles',{id:m.hash,enabled:true,mode:'Gaussian',smooth:0});
      const isPaged=!!frameEngine.scene.meshes.find(x=>x.hashId===m.hash)?.paged;
      const val=(await frameEngine.renderer.device.popErrorScope())?.message||null;
      return {isPaged,bend:b.maxCurvature,bendSmooth:bSm.maxCurvature,gauss:g.maxCurvature,val,uncaptured:window.__pagedCurvErrors};
    },icosphere(3,50));
    assert.ok(pagedRes.isPaged,'Expected paged storage backend');
    assert.ok(Math.abs(pagedRes.bend-0.02)<0.001&&Math.abs(pagedRes.bendSmooth-0.02)<0.003&&Math.abs(pagedRes.gauss-0.02)<0.001,'Paged curvature matches 1/50: '+JSON.stringify(pagedRes));
    assert.ok(!pagedRes.val&&!pagedRes.uncaptured.length,'Paged GPU errors: '+JSON.stringify(pagedRes));
    result.checks.push({name:'Paged-texture backend (?force-paged) matches exact Bend, Smooth Bend & Gaussian with zero GPU errors',detail:pagedRes});
    await pagedPage.close();
    console.log(JSON.stringify(result,null,2));
  }catch(e){
    console.error(e);
    process.exitCode=1;
  }finally{
    await session.close();
  }
}
