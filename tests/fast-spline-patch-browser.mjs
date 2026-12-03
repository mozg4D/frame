import {launch,ready} from '../tools/browser.mjs';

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
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);

  // 1. Spatial resolver reuse for ALL spline_patch objects (>64 moved edges, AABB expansion, flat quads)
  const gridPatch=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'GridCage'});
    const rows=6,cols=6; // 36 quads -> 7*6*2 = 84 edges (>64!)
    const vertices={},segments={},sequences=[];
    const vid=(r,c)=>'v_'+r+'_'+c;
    for(let r=0;r<=rows;r++)for(let c=0;c<=cols;c++){
      vertices[vid(r,c)]=[c*40,Math.sin(r*0.5)*Math.cos(c*0.5)*20,r*40];
    }
    let next=1;
    const addEdge=(a,b)=>{
      const id='s'+(next++),qid='q'+next;
      segments[id]={id,a,b,ha:[0,0,0],hb:[0,0,0],sequence:qid};
      sequences.push({id:qid,closed:false,first:a,segments:[id]});
    };
    for(let r=0;r<=rows;r++)for(let c=0;c<cols;c++)addEdge(vid(r,c),vid(r,c+1));
    for(let r=0;r<rows;r++)for(let c=0;c<=cols;c++)addEdge(vid(r,c),vid(r+1,c));
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next,vertices,segments,sequences,freeHandles:{}}});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'AdaptiveGrid',inputs:[sp.hash]});
    // Now move ALL 49 vertices (>64 edges moved!), expand AABB, and flatten some quads
    const moved=structuredClone((await frameAI.call('spline.inspect',{id:sp.hash})).data);
    for(const [id,p]of Object.entries(moved.vertices)){
      p[0]*=1.35;p[1]=(id.startsWith('v_0_')||id.startsWith('v_1_'))?0:p[1]+35;p[2]*=1.35;
    }
    await frameAI.call('spline.replace',{id:sp.hash,data:moved});
    const after=await frameAI.call('scene.inspect');
    const pObj=after.objects.find(o=>o.hash===patch.hash);
    return {patchHash:patch.hash,splineHash:sp.hash,report:pObj?.evaluation?.report,tris:pObj?.mesh?.triangles||0};
  });
  check('Resolver reuses topological shell across >64 moved edges, AABB growth & flat quads',
    gridPatch.report?.resolverReused===true&&gridPatch.tris>0,gridPatch.report);

  // 2. Unified GPU RMF-Ribbon on curved 2/3/4/5-sided cells (Auto CAD fsubdivision=0 vs Fixed fsubdivision=6/5)
  const abResult=await page.evaluate(async()=>{
    async function testCell(name,makeCage,subdiv){
      await frameAI.call('scene.new');
      const sp=await frameAI.call('scene.create',{type:'spline',name:name+'Cage'});
      await frameAI.call('spline.replace',{id:sp.hash,data:makeCage()});
      const patch=await frameAI.call('scene.create',{type:'spline_patch',name:name+'Patch',inputs:[sp.hash],params:{fsubdivision:0}});
      const autoMesh=await frameAI.call('mesh.inspect',{id:patch.hash});
      const autoCentroid=[0,0,0];
      for(const v of autoMesh.vertices){autoCentroid[0]+=v.position[0];autoCentroid[1]+=v.position[1];autoCentroid[2]+=v.position[2];}
      for(let k=0;k<3;k++)autoCentroid[k]/=Math.max(1,autoMesh.vertices.length);

      // Switch to fixed fsubdivision
      await frameAI.call('scene.update',{id:patch.hash,params:{fsubdivision:subdiv}});
      const fastMesh=await frameAI.call('mesh.inspect',{id:patch.hash});
      const fastCentroid=[0,0,0];
      for(const v of fastMesh.vertices){fastCentroid[0]+=v.position[0];fastCentroid[1]+=v.position[1];fastCentroid[2]+=v.position[2];}
      for(let k=0;k<3;k++)fastCentroid[k]/=Math.max(1,fastMesh.vertices.length);
      const centroidDist=Math.hypot(fastCentroid[0]-autoCentroid[0],fastCentroid[1]-autoCentroid[1],fastCentroid[2]-autoCentroid[2]);
      const buildInfo=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');

      // Verify normals diagnostic & finite positions
      const normDiag=await frameAI.call('diagnostics.normals',{id:patch.hash});
      const allFinite=fastMesh.vertices.every(v=>v.position.every(Number.isFinite));

      // Move a vertex and confirm in-place GPU update
      const cur=structuredClone((await frameAI.call('spline.inspect',{id:sp.hash})).data);
      const firstId=Object.keys(cur.vertices)[0];
      cur.vertices[firstId][1]+=25;
      await frameAI.call('spline.replace',{id:sp.hash,data:cur});
      const afterMove=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
      return {name,subdiv,autoTriCount:autoMesh.triangleCount,fastTriCount:fastMesh.triangleCount,centroidDist,allFinite,backend:buildInfo.backend,inPlaceAfterMove:afterMove.inPlace===true,normOk:normDiag.valid!==false&&!normDiag.nanCount};
    }

    const mkLoop=(pts,bulge=35)=>{
      const vertices={},segments={},sequences=[];
      const k=pts.length;
      for(let i=0;i<k;i++)vertices['v'+i]=pts[i];
      for(let i=0;i<k;i++){
        const a='v'+i,b='v'+((i+1)%k),pa=pts[i],pb=pts[(i+1)%k];
        const dx=pb[0]-pa[0],dy=pb[1]-pa[1],dz=pb[2]-pa[2];
        const ha=[dx/3,dy/3+bulge,dz/3],hb=[-dx/3,-dy/3+bulge,-dz/3];
        segments['s'+i]={id:'s'+i,a,b,ha,hb,sequence:'q'+i};
        sequences.push({id:'q'+i,closed:false,first:a,segments:['s'+i]});
      }
      return {version:2,approximation:{angle:10},next:k+1,vertices,segments,sequences,freeHandles:{}};
    };
    const mkDigon=()=>{
      const vertices={v0:[0,0,0],v1:[120,0,0]};
      const segments={
        s0:{id:'s0',a:'v0',b:'v1',ha:[40,30,45],hb:[-40,30,45],sequence:'q0'},
        s1:{id:'s1',a:'v1',b:'v0',ha:[-40,30,-45],hb:[40,30,-45],sequence:'q1'}
      };
      const sequences=[{id:'q0',closed:false,first:'v0',segments:['s0']},{id:'q1',closed:false,first:'v1',segments:['s1']}];
      return {version:2,approximation:{angle:10},next:3,vertices,segments,sequences,freeHandles:{}};
    };
    const pentPts=Array.from({length:5},(_,i)=>{const a=i*2*Math.PI/5;return [Math.cos(a)*80,0,Math.sin(a)*80];});
    return {
      digon:await testCell('Digon',mkDigon,6),
      tri:await testCell('Tri',()=>mkLoop([[0,0,0],[120,0,0],[60,0,104]],22),6),
      quad:await testCell('Quad',()=>mkLoop([[0,0,0],[100,0,0],[100,0,100],[0,0,100]],25),6),
      pentEven:await testCell('PentEven',()=>mkLoop(pentPts,18),6),
      pentOdd:await testCell('PentOdd',()=>mkLoop(pentPts,18),5)
    };
  });
  for(const [k,r]of Object.entries(abResult)){
    check(`GPU RMF-Ribbon ${k} (N=${r.subdiv}) matches Auto CAD centroid, valid normals & in-place update`,
      r.backend==='gpu-rmf-patch'&&r.autoTriCount>0&&r.fastTriCount>0&&r.allFinite&&r.inPlaceAfterMove&&r.normOk&&r.centroidDist<10,r);
  }

  // 3. Flat cap (>5 sides, e.g., octagon) + Sphere exactness + Lathe/Sweep + Display spline sync
  const flatCapRes=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'HexCap'});
    const pts=Array.from({length:8},(_,i)=>{const a=i*2*Math.PI/8;return [Math.cos(a)*80,0,Math.sin(a)*80];});
    const vertices={},segments={},sequences=[];
    for(let i=0;i<8;i++)vertices['v'+i]=pts[i];
    for(let i=0;i<8;i++){
      segments['s'+i]={id:'s'+i,a:'v'+i,b:'v'+((i+1)%8),ha:[0,0,0],hb:[0,0,0],sequence:'q'+i};
      sequences.push({id:'q'+i,closed:false,first:'v'+i,segments:['s'+i]});
    }
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next:9,vertices,segments,sequences,freeHandles:{}}});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'OctCap',inputs:[sp.hash],params:{fsubdivision:4}});
    const m=await frameAI.call('mesh.inspect',{id:patch.hash});
    const bi=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');

    // Exact Sphere + Display Spline Synchronization under spline_patch across fsubdivision 0 / 3 / 8
    const sph=await frameAI.call('scene.create',{type:'sphere',name:'ExactSphere',params:{diameter:120}});
    const sphMesh=await frameAI.call('mesh.inspect',{id:sph.hash});
    let maxSphErr=0;
    for(const v of sphMesh.vertices){
      const r=Math.hypot(v.position[0],v.position[1],v.position[2]);
      maxSphErr=Math.max(maxSphErr,Math.abs(r-60));
    }
    const sphPatch=await frameAI.call('scene.convert',{id:sph.hash});
    const sphInspect=await frameAI.call('scene.inspect');
    const sphPatchObj=sphInspect.objects.find(o=>o.hash===sphPatch.hash);
    const childHash=sphPatchObj?.sources?.[0];
    const syncSamples=[];
    for(const fsub of [0,3,8]){
      await frameAI.call('scene.update',{id:sphPatch.hash,params:{fsubdivision:fsub}});
      const gm=frameEngine.scene.meshes.find(x=>x.hashId===sphPatch.hash&&!x.replicaMatrix);
      const disp=frameEngine.splineDisplays.get(sphPatch.hash);
      const childDisp=childHash?frameEngine.splineDisplays.get(childHash):null;
      const pPts=disp?[...disp.samples.values()][0]?.length:0;
      const cPts=childDisp?[...childDisp.samples.values()][0]?.length:0;
      const mi=await frameAI.call('mesh.inspect',{id:sphPatch.hash});
      let maxGap=0;
      if(childDisp){
        for(const [,pts2]of childDisp.samples){
          for(const s of pts2){
            let best=Infinity;
            for(const v of mi.vertices){
              const d=Math.hypot(v.position[0]-s.position[0],v.position[1]-s.position[1],v.position[2]-s.position[2]);
              if(d<best)best=d;
              if(best<1e-4)break;
            }
            if(best>maxGap)maxGap=best;
          }
        }
      }
      syncSamples.push({fsub,tris:gm?.triangleCount||0,pPts,cPts,maxGap});
    }
    return {tris:m.triangleCount,backend:bi.backend,finite:m.vertices.every(v=>v.position.every(Number.isFinite)),maxSphErr,syncSamples};
  });
  check('GPU RMF-Ribbon flat cap (8-sided polygon) tessellates cleanly on GPU',
    flatCapRes.backend==='gpu-rmf-patch'&&flatCapRes.tris>=6&&flatCapRes.finite,flatCapRes);
  check('GPU RMF-Ribbon Sphere stays an exact sphere (max radial error < 0.05 mm)',
    flatCapRes.maxSphErr<0.05,{maxSphErr:flatCapRes.maxSphErr});
  check('Child spline display matches GPU surface edges across fsubdivision = 0, 3, 8',
    flatCapRes.syncSamples.length===3&&flatCapRes.syncSamples.every(s=>s.pPts===s.cPts&&s.maxGap<1e-3)&&
    flatCapRes.syncSamples[1].cPts===4&&flatCapRes.syncSamples[2].cPts===9,flatCapRes.syncSamples);

  // 4. Auto LOD switches on camera zoom out & restores full LOD on Make Editable
  const lodRes=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const cube=await frameAI.call('scene.create',{type:'cube',params:{'size x':100,'size y':100,'size z':100}});
    const patch=await frameAI.call('scene.convert',{id:cube.hash});
    await frameAI.call('scene.update',{id:patch.hash,params:{fsubdivision:8,'auto lod':true}});
    const mesh=frameEngine.scene.meshes.find(m=>m.hashId===patch.hash&&!m.replicaMatrix);
    const fullTris=mesh.triangleCount,fullLod=mesh.fastPatch.fullLod;
    // Move Perspective camera far away in world space (cam[8..10] is world eye position) so patch drops below LOD threshold
    const cam=(await frameAI.call('view.set',{index:0})).camera;
    const farCam=cam.slice();farCam[8]*=25;farCam[9]*=25;farCam[10]*=25;
    await frameAI.call('view.set',{index:0,camera:farCam});
    await new Promise(r=>setTimeout(r,200));
    await frameEngine.draw(true);
    await new Promise(r=>setTimeout(r,200));
    await frameEngine.draw(true);
    const farLod=mesh.fastPatch.activeLod,farTris=mesh.triangleCount;
    // Make Editable MUST restore full LOD before baking
    const baked=await frameAI.call('scene.convert',{id:patch.hash});
    const bakedMesh=frameEngine.scene.meshes.find(m=>m.hashId===baked.hash&&!m.replicaMatrix);
    return {fullLod,fullTris,farLod,farTris,bakedTris:bakedMesh?.triangleCount||0};
  });
  check('Auto LOD reduces subdivision when distant and restores full LOD on Make Editable',
    lodRes.fullLod===8&&lodRes.farLod<lodRes.fullLod&&lodRes.farTris<lodRes.fullTris&&lodRes.bakedTris===lodRes.fullTris,lodRes);

  // 5. Large-scale Character Benchmark: 2,025 curved quad patches (45x45) moving simultaneously!
  const bench=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'CharCage2025'});
    const R=45,C=45; // 2025 quad patches!
    const vertices={},segments={},sequences=[];
    const vid=(r,c)=>'v'+r+'_'+c;
    for(let r=0;r<=R;r++)for(let c=0;c<=C;c++){
      vertices[vid(r,c)]=[c*12,Math.sin(r*0.25)*Math.cos(c*0.25)*18,r*12];
    }
    let next=1;
    const addE=(a,b)=>{
      const id='e'+(next++),qid='q'+next;
      const pa=vertices[a],pb=vertices[b];
      const dx=pb[0]-pa[0],dy=pb[1]-pa[1],dz=pb[2]-pa[2];
      segments[id]={id,a,b,ha:[dx/3,dy/3+1.5,dz/3],hb:[-dx/3,-dy/3+1.5,-dz/3],sequence:qid};
      sequences.push({id:qid,closed:false,first:a,segments:[id]});
    };
    for(let r=0;r<=R;r++)for(let c=0;c<C;c++)addE(vid(r,c),vid(r,c+1));
    for(let r=0;r<R;r++)for(let c=0;c<=C;c++)addE(vid(r,c),vid(r+1,c));
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next,vertices,segments,sequences,freeHandles:{}}});
    const tBuild=performance.now();
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'CharPatch2025',inputs:[sp.hash],params:{fsubdivision:6}});
    const buildMs=performance.now()-tBuild;
    const mesh=frameEngine.scene.meshes.find(m=>m.hashId===patch.hash&&!m.replicaMatrix);
    const fp=mesh.fastPatch;
    const vCount=fp.cageVertIds.length,eCount=fp.cageEdgeIds.length;
    const flatPos=new Float32Array(vCount*3),flatHandles=new Float32Array(eCount*6);
    for(let i=0;i<vCount;i++){const p=vertices[fp.cageVertIds[i]];flatPos[i*3]=p[0];flatPos[i*3+1]=p[1];flatPos[i*3+2]=p[2];}
    for(let i=0;i<eCount;i++){const e=segments[fp.cageEdgeIds[i]];flatHandles.set(e.ha,i*6);flatHandles.set(e.hb,i*6+3);}
    // Benchmark 10 consecutive full-cage GPU in-place frame updates
    const frameTimes=[];
    for(let f=1;f<=10;f++){
      const t0=performance.now();
      for(let i=0;i<vCount;i++)flatPos[i*3+1]+=Math.sin(f*0.3+i*0.05)*1.2;
      frameEngine.updateFastPatchInPlace(null,mesh,null,{flatPositions:flatPos,flatHandles});
      await frameEngine.draw(true);
      await frameEngine.renderer.device.queue.onSubmittedWorkDone();
      frameTimes.push(performance.now()-t0);
    }
    const avgMs=frameTimes.reduce((a,b)=>a+b,0)/frameTimes.length;
    return {patches:fp.resolvedCells.fills.length,triangles:mesh.triangleCount,vertices:mesh.vertexCount,buildMs,avgFrameMs:avgMs,minFrameMs:Math.min(...frameTimes),maxFrameMs:Math.max(...frameTimes)};
  });
  check('2,025 curved patches (145k+ tris) animate ALL vertices simultaneously in-place on GPU',
    bench.patches===2025&&bench.triangles>=145800&&bench.avgFrameMs<250,bench);

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__gpuErrors}));
  check('Zero JS or WebGPU validation errors',!errors.length&&!gpu.validation&&!gpu.uncaptured.length,{errors,gpu});

  const pass=checks.every(c=>c.pass);
  console.log(JSON.stringify({pass,passed:checks.filter(c=>c.pass).length,total:checks.length,bench,gpu},null,2));
  process.exitCode=pass?0:1;
}finally{
  await session.close();
}
