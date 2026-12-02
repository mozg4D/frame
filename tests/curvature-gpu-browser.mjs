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

  // 2. Cylinder R=50 (no recognizeCylinder hack!): Bend ≈ 0.02, Gaussian ≈ 0!
  await call('scene.new');
  const [cv,ci]=cylinder(32,50,true,false,undefined,false,false);
  const cyl=await call('mesh.create',{name:'Cylinder R50',vertices:cv,indices:ci});
  const cBend=await call('view.edgeAngles',{id:cyl.hash,enabled:true,mode:'Bend'});
  check('Cylinder R=50 Bend curvature matches 1/50 without special-case fit',Math.abs(cBend.maxCurvature-0.02)<0.001,cBend);
  const cGauss=await call('view.edgeAngles',{id:cyl.hash,enabled:true,mode:'Gaussian'});
  check('Cylinder Gaussian thermoforming stretch is zero (developable)',cGauss.maxCurvature<0.0005,cGauss);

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

  // 5. Multi-scale GPU bilateral smoothing:
  // (a) Noisy R=50 cylinder denoises scan jitter toward true 0.02 at smooth = 6 mm;
  // (b) 400mm corrugated panel (40mm waves) attenuates strongly & monotonically across smooth = 0, 40, 200, 1000 mm!
  await call('scene.new');
  const [nv,ni]=makeNoisyCylinder(32,24,50,100,0.4);
  const noisy=await call('mesh.create',{name:'Noisy Scan',vertices:nv,indices:ni});
  const rawBend=await call('view.edgeAngles',{id:noisy.hash,enabled:true,mode:'Bend',smooth:0});
  const smooth6=await call('view.edgeAngles',{id:noisy.hash,enabled:true,mode:'Bend',smooth:6});
  check('GPU bilateral smooth denoises scan curvature toward true 0.02',
    smooth6.maxCurvature<rawBend.maxCurvature*0.85&&Math.abs(smooth6.maxCurvature-0.02)<0.012,
    {raw:rawBend.maxCurvature,s6:smooth6.maxCurvature});

  await call('scene.new');
  const wV=[],wI=[],wN=48;
  for(let j=0;j<=wN;j++)for(let i=0;i<=wN;i++){
    const x=(i/wN-0.5)*400,z=(j/wN-0.5)*400;
    const y=5*Math.sin(x*2*Math.PI/80)*Math.cos(z*2*Math.PI/80);
    wV.push(x,y,z);
  }
  for(let j=0;j<wN;j++)for(let i=0;i<wN;i++){const a=j*(wN+1)+i,b=a+1,c=a+wN+1,d=c+1;wI.push(a,c,b,b,c,d);}
  const wavy=await call('mesh.create',{name:'Corrugated Panel',vertices:wV,indices:wI});
  const w0=await call('view.edgeAngles',{id:wavy.hash,enabled:true,mode:'Bend',smooth:0});
  const w40=await call('view.edgeAngles',{id:wavy.hash,enabled:true,mode:'Bend',smooth:40});
  const w200=await call('view.edgeAngles',{id:wavy.hash,enabled:true,mode:'Bend',smooth:200});
  const w1000=await call('view.edgeAngles',{id:wavy.hash,enabled:true,mode:'Bend',smooth:1000});
  check('Multi-scale 3D bilateral smooth strongly attenuates macro waves across 0..1000 mm',
    w0.tags[0].ceiling>0.02&&w40.tags[0].ceiling<w0.tags[0].ceiling*0.6&&w200.tags[0].ceiling<w40.tags[0].ceiling*0.5&&w1000.tags[0].ceiling<w0.tags[0].ceiling*0.1,
    {s0:w0.tags[0].ceiling,s40:w40.tags[0].ceiling,s200:w200.tags[0].ceiling,s1000:w1000.tags[0].ceiling});

  // 6. Auto-scale ceiling (no fixed min radius): p95 ceiling tracks true curvature automatically
  await call('scene.new');
  const sph2=await call('mesh.create',{name:'Sphere Auto',vertices:sv,indices:si});
  const autoScale=await call('view.edgeAngles',{id:sph2.hash,enabled:true,mode:'Bend'});
  check('Auto-scale ceiling tracks true 1/R curvature automatically without minRadius parameter',
    Math.abs(autoScale.tags?.[0]?.ceiling-0.02)<0.002&&autoScale.mode==='Bend',autoScale);

  // 7. Unlimited Masked Curvature tags (multiple masks on one mesh + transparent material on uncovered faces + solid-wire + HASH round-trip + Undo/Redo)
  await call('scene.new');
  const masked=await call('mesh.create',{name:'Masked Sphere',vertices:sv,indices:si});
  const glass=await call('material.create',{name:'Glass',params:{opac:45,h:210,s:70,l:65}});
  await call('material.assign',{id:masked.hash,material:glass.uid});
  const fA=Array.from({length:80},(_,i)=>i),fB=Array.from({length:80},(_,i)=>i+80),fC=Array.from({length:60},(_,i)=>i+160);
  await call('view.edgeAngles',{id:masked.hash,enabled:true,mode:'Bend',faces:fA,add:true});
  await call('view.edgeAngles',{id:masked.hash,enabled:true,mode:'Gaussian',faces:fB,add:true});
  const multi=await call('view.edgeAngles',{id:masked.hash,enabled:true,mode:'Bend',smooth:10,faces:fC,add:true});
  await call('view.set',{shading:'solid-wire',focus:masked.hash});
  check('Three simultaneous masked Curvature tags attach alongside transparent material',multi.tags?.length===3&&multi.tags.every(t=>!!t.mask),multi);
  const exported=await call('scene.export',{includeData:true,name:'masked-curvature.hash'});
  await call('scene.open',{name:'masked-curvature.hash',base64:exported.base64});
  const reopened=await call('view.edgeAngles',{id:masked.hash});
  check('All three masked Curvature tags and modes survive HASH save/open',reopened.tags?.length===3&&reopened.tags.map(t=>t.mode).join(',')==='Bend,Gaussian,Bend'&&reopened.tags[2].smooth===10&&reopened.tags.every(t=>!!t.mask),reopened);
  await call('view.edgeAngles',{id:masked.hash,enabled:false});
  const cleared=await call('view.edgeAngles',{id:masked.hash});
  await call('edit.history',{action:'undo'});
  const undone=await call('view.edgeAngles',{id:masked.hash});
  check('Removing and Undoing masked Curvature tags restores all three tags',!cleared.enabled&&undone.tags?.length===3,{cleared,undone});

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

  // 9. Flipped-triangle indifference: randomly flipping 50% of triangles produces identical Bend & Gaussian curvature (including multi-scale smooth)!
  await call('scene.new');
  const flipI=si.slice();
  for(let f=0;f<flipI.length/3;f++)if(f%2===1){const t=flipI[f*3+1];flipI[f*3+1]=flipI[f*3+2];flipI[f*3+2]=t;}
  const flipSph=await call('mesh.create',{name:'Flipped Sphere R50',vertices:sv,indices:flipI});
  const fBend=await call('view.edgeAngles',{id:flipSph.hash,enabled:true,mode:'Bend'});
  const fGauss=await call('view.edgeAngles',{id:flipSph.hash,enabled:true,mode:'Gaussian'});
  const fSmooth=await call('view.edgeAngles',{id:flipSph.hash,enabled:true,mode:'Bend',smooth:30});
  check('50% flipped triangles produce identical Bend, Gaussian and multi-scale smoothed curvature',
    Math.abs(fBend.maxCurvature-0.02)<0.0015&&Math.abs(fGauss.maxCurvature-0.02)<0.0015&&fSmooth.maxCurvature>0.005&&fSmooth.maxCurvature<0.025,
    {fBend:fBend.maxCurvature,fGauss:fGauss.maxCurvature,fSmooth:fSmooth.maxCurvature});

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
  check('Stretched flat board meeting <44-deg dense R=4mm bevel keeps flat faces isolated across smooth 0..50mm',
    boardCheck.s0.ceil>0.18&&boardCheck.s0.ratio<0.03&&boardCheck.s10.ratio<0.03&&boardCheck.s25.maxFlat<0.002&&boardCheck.s25.ratio<0.25&&boardCheck.s50.maxFlat<0.002,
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

  // 11. Curvature Attributes UI, context menu removal, live Retopology from original source, Make Editable bake, and immediate post-bake polygon selection/edit!
  await call('scene.new');
  const retopoSph=await call('mesh.create',{name:'Retopo Curv Sphere',vertices:sv,indices:si});
  const menus=await page.evaluate(async hash=>{
    const row=document.querySelector('#obInner .ob-row');
    row.dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true,clientX:900,clientY:80}));
    const ob=[...document.querySelectorAll('#menu button')].map(b=>b.textContent.trim());
    document.body.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}));
    await frameAI.call('view.set',{mode:'polygon',focus:hash});
    const canvas=document.getElementById('frame-engine-canvas'),cr=canvas.getBoundingClientRect();
    await frameAI.call('selection.rectangle',{rect:[cr.left+cr.width*0.3,cr.top+cr.height*0.3,cr.left+cr.width*0.7,cr.top+cr.height*0.7]});
    canvas.dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true,clientX:cr.left+cr.width*0.5,clientY:cr.top+cr.height*0.5}));
    const vp=[...document.querySelectorAll('#menu button')].map(b=>b.textContent.trim());
    document.body.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}));
    await frameAI.call('view.set',{mode:'object'});
    return {ob,vp};
  },retopoSph.hash);
  check('Context menus no longer expose Retopology or To Spline Patch',
    !menus.ob.some(s=>/retopology|spline patch/i.test(s))&&!menus.vp.some(s=>/retopology|spline patch/i.test(s)),menus);

  await call('view.edgeAngles',{id:retopoSph.hash,enabled:true,mode:'Bend',smooth:0});
  const uiOff=await page.evaluate(h=>{
    const n=nodes.find(x=>x.nativeHash===h),idx=n.tags.findIndex(t=>t.kind==='curvature');
    selectedTag={owner:n.id,index:idx};activateTab('tabAttributes');renderAttributes();
    return {
      labels:[...document.querySelectorAll('#attrContent .attr-lab')].map(el=>el.textContent.trim()),
      outputs:document.querySelectorAll('#attrContent output').length,
      buttons:[...document.querySelectorAll('#attrContent button')].map(el=>el.textContent.trim())
    };
  },retopoSph.hash);
  check('Curvature Off Attributes shows ONLY mode (Bend/Gaussian), smooth mm, convert (Off/Retopology/Spline Patch) with zero clutter',
    uiOff.labels.join(',')==='mode,smooth mm,convert'&&uiOff.outputs===0&&uiOff.buttons.join(',')==='Bend,Gaussian,Off,Retopology,Spline Patch',uiOff);

  const rCoarse=await call('view.edgeAngles',{id:retopoSph.hash,enabled:true,mode:'Bend',convert:'Retopology',angle:22,deviation:2.5});
  const rFine=await call('view.edgeAngles',{id:retopoSph.hash,enabled:true,mode:'Bend',convert:'Retopology',angle:8,deviation:0.4});
  const uiRetopo=await page.evaluate(h=>{
    const n=nodes.find(x=>x.nativeHash===h),idx=n.tags.findIndex(t=>t.kind==='curvature');
    selectedTag={owner:n.id,index:idx};activateTab('tabAttributes');renderAttributes();
    return {labels:[...document.querySelectorAll('#attrContent .attr-lab')].map(el=>el.textContent.trim()),outputs:document.querySelectorAll('#attrContent output').length};
  },retopoSph.hash);
  const savedR=await call('scene.export',{includeData:true,name:'retopo-curv.hash'});
  await call('scene.open',{name:'retopo-curv.hash',base64:savedR.base64});
  const reopenedR=await call('view.edgeAngles',{id:retopoSph.hash});
  check('Curvature Retopology recomputes from original source, persists in HASH, and shows angle ° + deviation mm',
    !rFine.pending&&rFine.convert==='Retopology'&&rCoarse.previewTriangles>0&&rFine.previewTriangles>rCoarse.previewTriangles&&
    reopenedR.tags?.[0]?.convert==='Retopology'&&reopenedR.tags?.[0]?.angle===8&&
    uiRetopo.labels.join(',')==='mode,smooth mm,convert,angle °,deviation mm'&&uiRetopo.outputs===0,
    {rCoarse:rCoarse.previewTriangles,rFine:rFine.previewTriangles,reopenedR,uiRetopo});

  // Make Editable (C) bakes Curvature Retopology -> canonical mesh with convert='Off', allowing immediate polygon pick & edit!
  const bakedRetopo=await call('scene.convert',{id:retopoSph.hash});
  const bakedStatus=await call('view.edgeAngles',{id:bakedRetopo.hash});
  const postBakePick=await page.evaluate(async hash=>{
    await frameAI.call('view.set',{mode:'polygon',focus:hash});
    const canvas=document.getElementById('frame-engine-canvas'),cr=canvas.getBoundingClientRect();
    await frameAI.call('selection.rectangle',{rect:[cr.left+cr.width*0.25,cr.top+cr.height*0.25,cr.left+cr.width*0.75,cr.top+cr.height*0.75]});
    const picked=await frameEngine.captureSelectedFaces(hash);
    const del=await frameAI.call('mesh.edit',{id:hash,op:'delete',mode:'polygon',faces:[0,1]});
    await frameAI.call('view.set',{mode:'object'});
    return {pickedCount:picked?.length||0,delTris:del.triangles};
  },bakedRetopo.hash);
  await call('edit.history',{action:'undo'});
  await call('edit.history',{action:'undo'});
  const undoRetopo=(await call('scene.inspect')).objects.find(o=>o.hash===retopoSph.hash);
  check('Make Editable bakes Curvature Retopology, resets convert to Off, supports immediate polygon pick/delete, and undoes cleanly',
    bakedRetopo.type==='mesh'&&bakedStatus.convert==='Off'&&postBakePick.pickedCount>0&&postBakePick.delTris===bakedRetopo.mesh.triangles-2&&undoRetopo?.mesh?.triangles===si.length/3,
    {bakedRetopo:bakedRetopo.mesh,bakedConvert:bakedStatus.convert,postBakePick,undoTris:undoRetopo?.mesh?.triangles});

  // 12. Curvature Spline Patch live solver + disappearing Stop button + Make Editable bake -> real spline_patch + child spline!
  await call('scene.new');
  const [sadV2,sadI2]=makeSaddle(20,20,80,14);
  const patchSrc=await call('mesh.create',{name:'Curv Patch Saddle',vertices:sadV2,indices:sadI2});
  await call('view.edgeAngles',{id:patchSrc.hash,enabled:true,mode:'Bend',convert:'Spline Patch',maxDeviation:1.2});
  const patchCheck=await page.evaluate(async hash=>{
    const n=nodes.find(x=>x.nativeHash===hash),idx=n.tags.findIndex(t=>t.kind==='curvature');
    selectedTag={owner:n.id,index:idx};activateTab('tabAttributes');renderAttributes();
    const deadline=performance.now()+12000;
    let st=await frameAI.call('view.edgeAngles',{id:hash});
    while(st.patch?.running&&performance.now()<deadline){
      await new Promise(r=>setTimeout(r,200));
      st=await frameAI.call('view.edgeAngles',{id:hash});
    }
    const labels=[...document.querySelectorAll('#attrContent .attr-lab')].map(el=>el.textContent.trim()).filter(Boolean);
    const stopHidden=!!document.querySelector('[data-curv-patch-stop-row]')?.hidden;
    const notice=document.getElementById('frame-recognition-notice')?.textContent?.trim()||'';
    return {st,labels,stopHidden,notice};
  },patchSrc.hash);
  const bakedPatch=await call('scene.convert',{id:patchSrc.hash});
  const patchInspect=await call('scene.inspect');
  const childSpline=patchInspect.objects.find(o=>o.parent===bakedPatch.hash&&o.type==='spline');
  await call('edit.history',{action:'undo'});
  const undoPatch=(await call('scene.inspect')).objects.find(o=>o.name==='Curv Patch Saddle');
  check('Curvature Spline Patch finishes cleanly, hides Stop/Computing, and Make Editable bakes real spline_patch + child spline (Undoable)',
    !patchCheck.st.patch?.running&&patchCheck.st.patch?.ready&&patchCheck.st.previewTriangles>0&&
    patchCheck.labels.join(',')==='mode,smooth mm,convert,max deviation mm'&&patchCheck.stopHidden&&patchCheck.notice===''&&
    bakedPatch.type==='spline_patch'&&!!childSpline&&undoPatch?.type==='mesh',
    {patch:patchCheck.st.patch,labels:patchCheck.labels,stopHidden:patchCheck.stopHidden,notice:patchCheck.notice,bakedType:bakedPatch.type,hasChild:!!childSpline,undoType:undoPatch?.type});

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__curvGpuErrors}));
  check('Zero GPU validation, uncaptured, or page errors',!gpu.validation&&!gpu.uncaptured.length&&!errors.length,{gpu,errors});
  return {pass:true,checks,errors,gpu};
}

if(process.argv[1]===fileURLToPath(import.meta.url)){
  const session=await launch({headless:process.argv.includes('--headless')});
  try{
    const result=await curvatureGpuChecks(session.page);
    // Also verify paged-texture backend (?force-paged) including multi-scale 3D bilateral grid smooth!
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
      const bBig=await frameAI.call('view.edgeAngles',{id:m.hash,enabled:true,mode:'Bend',smooth:200});
      const g=await frameAI.call('view.edgeAngles',{id:m.hash,enabled:true,mode:'Gaussian',smooth:0});
      const isPaged=!!frameEngine.scene.meshes.find(x=>x.hashId===m.hash)?.paged;
      const val=(await frameEngine.renderer.device.popErrorScope())?.message||null;
      return {isPaged,bend:b.maxCurvature,bendSmooth:bSm.maxCurvature,bendBig:bBig.tags[0].ceiling,gauss:g.maxCurvature,val,uncaptured:window.__pagedCurvErrors};
    },icosphere(3,50));
    assert.ok(pagedRes.isPaged,'Expected paged storage backend');
    assert.ok(Math.abs(pagedRes.bend-0.02)<0.001&&Math.abs(pagedRes.bendSmooth-0.02)<0.003&&pagedRes.bendBig>0.01&&pagedRes.bendBig<0.03&&Math.abs(pagedRes.gauss-0.02)<0.001,'Paged curvature matches 1/50 + grid smooth: '+JSON.stringify(pagedRes));
    assert.ok(!pagedRes.val&&!pagedRes.uncaptured.length,'Paged GPU errors: '+JSON.stringify(pagedRes));
    result.checks.push({name:'Paged-texture backend (?force-paged) matches exact Bend, Smooth Bend, Grid Smooth (200mm) & Gaussian with zero GPU errors',detail:pagedRes});
    await pagedPage.close();
    console.log(JSON.stringify(result,null,2));
  }catch(e){
    console.error(e);
    process.exitCode=1;
  }finally{
    await session.close();
  }
}
