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

  // 1. Default Spline Patch UI/params (CAD default, Auto LOD ON, Subdivision hidden in CAD & 1..256 in Organic) + Resolver reuse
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
    await frameAI.call('scene.select',{ids:[patch.hash]});
    const uiCadHasSubdiv=!!document.querySelector('#attrContent [data-field="subdivision"]');
    const defParams=(await frameAI.call('scene.inspect')).objects.find(o=>o.hash===patch.hash)?.params;
    // Toggle to Organic -> subdivision input appears
    await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic'}});
    const uiOrgHasSubdiv=!!document.querySelector('#attrContent [data-field="subdivision"]');
    await frameAI.call('scene.update',{id:patch.hash,params:{mode:'cad'}});
    // Now move ALL 49 vertices (>64 edges moved!), expand AABB, and flatten some quads
    const moved=structuredClone((await frameAI.call('spline.inspect',{id:sp.hash})).data);
    for(const [id,p]of Object.entries(moved.vertices)){
      p[0]*=1.35;p[1]=(id.startsWith('v_0_')||id.startsWith('v_1_'))?0:p[1]+35;p[2]*=1.35;
    }
    await frameAI.call('spline.replace',{id:sp.hash,data:moved});
    const after=await frameAI.call('scene.inspect');
    const pObj=after.objects.find(o=>o.hash===patch.hash);
    return {patchHash:patch.hash,splineHash:sp.hash,defParams,uiCadHasSubdiv,uiOrgHasSubdiv,report:pObj?.evaluation?.report,tris:pObj?.mesh?.triangles||0};
  });
  check('Default spline_patch is CAD mode with Auto LOD ON, hiding Subdivision until Organic mode is selected',
    gridPatch.defParams?.mode==='cad'&&gridPatch.defParams?.['auto lod']===true&&!gridPatch.uiCadHasSubdiv&&gridPatch.uiOrgHasSubdiv,gridPatch);
  check('Resolver reuses topological shell across >64 moved edges, AABB growth & flat quads',
    gridPatch.report?.resolverReused===true&&gridPatch.tris>0,gridPatch.report);

  // 2. Dual-mode GPU evaluation on curved 2/3/4/5-sided cells (CAD RMF-Ribbon vs Organic Bicubic Coons/Gregory)
  const abResult=await page.evaluate(async()=>{
    async function testCell(name,makeCage,subdiv){
      await frameAI.call('scene.new');
      const sp=await frameAI.call('scene.create',{type:'spline',name:name+'Cage'});
      await frameAI.call('spline.replace',{id:sp.hash,data:makeCage()});
      const patch=await frameAI.call('scene.create',{type:'spline_patch',name:name+'Patch',inputs:[sp.hash],params:{mode:'cad'}});
      const cadMesh=await frameAI.call('mesh.inspect',{id:patch.hash});
      const cadBuild=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
      const cadCentroid=[0,0,0];
      for(const v of cadMesh.vertices){cadCentroid[0]+=v.position[0];cadCentroid[1]+=v.position[1];cadCentroid[2]+=v.position[2];}
      for(let k=0;k<3;k++)cadCentroid[k]/=Math.max(1,cadMesh.vertices.length);

      // Switch to Organic mode with uniform Subdivision
      await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:subdiv}});
      const orgMesh=await frameAI.call('mesh.inspect',{id:patch.hash});
      const orgCentroid=[0,0,0];
      for(const v of orgMesh.vertices){orgCentroid[0]+=v.position[0];orgCentroid[1]+=v.position[1];orgCentroid[2]+=v.position[2];}
      for(let k=0;k<3;k++)orgCentroid[k]/=Math.max(1,orgMesh.vertices.length);
      const centroidDist=Math.hypot(orgCentroid[0]-cadCentroid[0],orgCentroid[1]-cadCentroid[1],orgCentroid[2]-cadCentroid[2]);
      const buildInfo=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');

      // Verify normals diagnostic & finite positions
      const normDiag=await frameAI.call('diagnostics.normals',{id:patch.hash});
      const allFinite=orgMesh.vertices.every(v=>v.position.every(Number.isFinite));

      // Move a vertex and confirm 1-pass in-place Organic GPU update
      const cur=structuredClone((await frameAI.call('spline.inspect',{id:sp.hash})).data);
      const firstId=Object.keys(cur.vertices)[0];
      cur.vertices[firstId][1]+=25;
      await frameAI.call('spline.replace',{id:sp.hash,data:cur});
      const afterMove=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
      return {name,subdiv,cadBackend:cadBuild.backend,cadTriCount:cadMesh.triangleCount,orgTriCount:orgMesh.triangleCount,centroidDist,allFinite,backend:buildInfo.backend,inPlaceAfterMove:afterMove.inPlace===true,normOk:normDiag.invalidAliases===0&&normDiag.logicalVertexMismatches===0};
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
    check(`GPU CAD & Organic ${k} (N=${r.subdiv}) evaluate validly with in-place Organic update`,
      r.cadBackend==='gpu-rmf-patch'&&r.backend==='gpu-organic-patch'&&r.cadTriCount>0&&r.orgTriCount>0&&r.allFinite&&r.inPlaceAfterMove&&r.normOk&&r.centroidDist<16,r);
  }

  // 3. Flat cap (>5 sides), Subdivision=256 single patch, Long narrow curved CAD strip, Sphere exactness, & Display spline sync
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
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'OctCap',inputs:[sp.hash],params:{mode:'organic',subdivision:4}});
    const m=await frameAI.call('mesh.inspect',{id:patch.hash});
    const bi=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');

    // Subdivision = 256 on a single curved Organic quad (131,072 tris, zero errors!)
    const sp256=await frameAI.call('scene.create',{type:'spline',name:'Quad256Cage'});
    await frameAI.call('spline.replace',{id:sp256.hash,data:{
      version:2,approximation:{angle:10},next:6,
      vertices:{v0:[0,0,0],v1:[100,0,0],v2:[100,0,100],v3:[0,0,100]},
      segments:{
        s0:{id:'s0',a:'v0',b:'v1',ha:[33,20,0],hb:[-33,20,0],sequence:'q0'},
        s1:{id:'s1',a:'v1',b:'v2',ha:[0,15,33],hb:[0,15,-33],sequence:'q1'},
        s2:{id:'s2',a:'v2',b:'v3',ha:[-33,20,0],hb:[33,20,0],sequence:'q2'},
        s3:{id:'s3',a:'v3',b:'v0',ha:[0,15,-33],hb:[0,15,33],sequence:'q3'}
      },
      sequences:['s0','s1','s2','s3'].map((s,i)=>({id:'q'+i,closed:false,first:'v'+i,segments:[s]})),
      freeHandles:{}
    }});
    const p256=await frameAI.call('scene.create',{type:'spline_patch',name:'Quad256',inputs:[sp256.hash],params:{mode:'organic',subdivision:256,'auto lod':false}});
    const d256=await frameAI.call('diagnostics.mesh',{id:p256.hash,geometry:true});

    // Long narrow curved CAD strip (500mm x 3mm curved rail + mismatched arch-to-straight narrow ribbon!)
    const spNarrow=await frameAI.call('scene.create',{type:'spline',name:'NarrowCadCage'});
    await frameAI.call('spline.replace',{id:spNarrow.hash,data:{
      version:2,approximation:{angle:10},next:10,
      vertices:{v0:[0,0,0],v1:[500,0,0],v2:[500,0,3],v3:[0,0,3],v4:[0,0,15],v5:[500,0,15]},
      segments:{
        s0:{id:'s0',a:'v0',b:'v1',ha:[140,180,0],hb:[-140,180,0],sequence:'q0'},
        s1:{id:'s1',a:'v1',b:'v2',ha:[0,0,0],hb:[0,0,0],sequence:'q1'},
        s2:{id:'s2',a:'v2',b:'v3',ha:[-140,180,0],hb:[140,180,0],sequence:'q2'},
        s3:{id:'s3',a:'v3',b:'v0',ha:[0,0,0],hb:[0,0,0],sequence:'q3'},
        s4:{id:'s4',a:'v2',b:'v5',ha:[0,0,0],hb:[0,0,0],sequence:'q4'},
        s5:{id:'s5',a:'v5',b:'v4',ha:[0,0,0],hb:[0,0,0],sequence:'q5'},
        s6:{id:'s6',a:'v4',b:'v3',ha:[0,0,0],hb:[0,0,0],sequence:'q6'}
      },
      sequences:[
        {id:'q0',closed:false,first:'v0',segments:['s0']},{id:'q1',closed:false,first:'v1',segments:['s1']},
        {id:'q2',closed:false,first:'v2',segments:['s2']},{id:'q3',closed:false,first:'v3',segments:['s3']},
        {id:'q4',closed:false,first:'v2',segments:['s4']},{id:'q5',closed:false,first:'v5',segments:['s5']},
        {id:'q6',closed:false,first:'v4',segments:['s6']}
      ],
      freeHandles:{}
    }});
    const pNarrow=await frameAI.call('scene.create',{type:'spline_patch',name:'NarrowCad',inputs:[spNarrow.hash],params:{mode:'cad','auto lod':false}});
    const narrowDiag=await frameAI.call('diagnostics.mesh',{id:pNarrow.hash,geometry:true});
    const narrowNorm=await frameAI.call('diagnostics.normals',{id:pNarrow.hash});
    const narrowFP=frameEngine.scene.meshes.find(x=>x.hashId===pNarrow.hash&&!x.replicaMatrix)?.fastPatch;
    const narrowLod=narrowFP?.lods?.get(narrowFP.fullLod);
    const s1Sub=narrowLod?.edgeSubdivs?.[narrowFP.edgeMap.get('s1')];
    const s3Sub=narrowLod?.edgeSubdivs?.[narrowFP.edgeMap.get('s3')];
    const s5Sub=narrowLod?.edgeSubdivs?.[narrowFP.edgeMap.get('s5')];

    // Exact Sphere + Display Spline Synchronization under CAD and Organic (3, 8)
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
    for(const cfg of [{mode:'cad','auto lod':false},{mode:'organic',subdivision:3,'auto lod':false},{mode:'organic',subdivision:8,'auto lod':false}]){
      await frameAI.call('scene.update',{id:sphPatch.hash,params:cfg});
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
      syncSamples.push({mode:cfg.mode,sub:cfg.subdivision||0,tris:gm?.triangleCount||0,pPts,cPts,maxGap});
    }
    return {
      tris:m.triangleCount,backend:bi.backend,finite:m.vertices.every(v=>v.position.every(Number.isFinite)),
      sub256:{tris:d256.triangles,finite:d256.finite,indicesValid:d256.indicesValid},
      narrow:{tris:narrowDiag.triangles,finite:narrowDiag.finite,indicesValid:narrowDiag.indicesValid,normOk:narrowNorm.invalidAliases===0&&narrowNorm.logicalVertexMismatches===0,s1Sub,s3Sub,s5Sub},
      maxSphErr,syncSamples
    };
  });
  check('Organic flat cap (8-sided polygon) tessellates cleanly on GPU',
    flatCapRes.backend==='gpu-organic-patch'&&flatCapRes.tris>=6&&flatCapRes.finite,flatCapRes);
  check('Organic Subdivision = 256 builds 131,072 finite triangles on GPU cleanly',
    flatCapRes.sub256.tris===131072&&flatCapRes.sub256.finite&&flatCapRes.sub256.indicesValid,flatCapRes.sub256);
  check('CAD long narrow curved strip preserves n=1 short ends while subdividing twisting straight seam cleanly',
    flatCapRes.narrow.finite&&flatCapRes.narrow.indicesValid&&flatCapRes.narrow.normOk&&flatCapRes.narrow.s1Sub===1&&flatCapRes.narrow.s3Sub===1&&flatCapRes.narrow.s5Sub>1,flatCapRes.narrow);
  check('CAD RMF-Ribbon Sphere stays an exact sphere (max radial error < 0.05 mm)',
    flatCapRes.maxSphErr<0.05,{maxSphErr:flatCapRes.maxSphErr});
  check('Child spline display matches GPU surface edges across CAD and Organic (subdivision 3, 8)',
    flatCapRes.syncSamples.length===3&&flatCapRes.syncSamples.every(s=>s.pPts===s.cPts&&s.maxGap<1e-3)&&
    flatCapRes.syncSamples[1].cPts===4&&flatCapRes.syncSamples[2].cPts===9,flatCapRes.syncSamples);

  // 4. Auto LOD ON in BOTH Organic and CAD modes reduces distant tris, keeps shading/hard seams, keeps orbit-pick accurate & restores full LOD on Make Editable
  const lodRes=await page.evaluate(async()=>{
    async function testAutoLod(setup,checkShading=false){
      await frameAI.call('scene.new');
      const patchHash=await setup();
      const mesh=frameEngine.scene.meshes.find(m=>m.hashId===patchHash&&!m.replicaMatrix);
      const fullTris=mesh.triangleCount,fullLod=mesh.fastPatch.fullLod;
      const fullNormalCount=mesh.normalCount,fullVerts=mesh.vertexCount;
      const cam=(await frameAI.call('view.set',{index:0})).camera;
      const farCam=cam.slice();farCam[8]*=40;farCam[9]*=40;farCam[10]*=40;
      await frameAI.call('view.set',{index:0,camera:farCam});
      for(let i=0;i<8;i++){await new Promise(r=>setTimeout(r,120));await frameEngine.draw(true);if(mesh.fastPatch.activeLod<fullLod)break;}
      const farLod=mesh.fastPatch.activeLod,farTris=mesh.triangleCount,farNormalCount=mesh.normalCount,farVerts=mesh.vertexCount;
      let shadingOk=true,shadingDetail=null;
      if(checkShading){
        const r=frameEngine.renderer,d=r.device,l=mesh.fastPatch.lods.get(farLod);
        const readU32=async(buf,n)=>{const b=d.createBuffer({size:n*4,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});const e=d.createCommandEncoder();e.copyBufferToBuffer(buf,0,b,0,n*4);d.queue.submit([e.finish()]);await b.mapAsync(GPUMapMode.READ);const out=new Uint32Array(b.getMappedRange()).slice();b.unmap();b.destroy();return out;};
        const info=new Float32Array((await readU32(l.info,12)).buffer);
        const norm=Array.from(await readU32(l.normals,Math.min(24,l.normalCount*2)));
        const nonZero=norm.filter((_,i)=>i%2===1&&norm[i]!==0).length;
        const hardPairs=(l.patchHardEdges?.length||0)/2;
        shadingDetail={infoScale:info[3],nonZero,hardPairs,farNormalCount,farVerts,farTris};
        // Info scale must be populated (>0), normals non-zero, not flat-faceted (nCount < 3*tris), and hard seams split when present
        shadingOk=info[3]>0&&Number.isFinite(info[3])&&nonZero>0&&farNormalCount<farTris*3&&(hardPairs===0||farNormalCount>farVerts);
      }
      // Quad view must agree on a coherent LOD without thrashing
      await frameAI.call('view.set',{single:false});
      await frameAI.call('diagnostics.frame',{frames:3});
      const quadCpuMs=frameEngine.renderer.lastFrameRaw?.cpuMs||0;
      await frameAI.call('view.set',{single:true});
      // Make Editable MUST restore full LOD before baking
      const baked=await frameAI.call('scene.convert',{id:patchHash});
      const bakedMesh=frameEngine.scene.meshes.find(m=>m.hashId===baked.hash&&!m.replicaMatrix);
      return {fullLod,fullTris,fullNormalCount,fullVerts,farLod,farTris,farNormalCount,farVerts,shadingOk,shadingDetail,quadCpuMs,bakedTris:bakedMesh?.triangleCount||0};
    }
    const orgLod=await testAutoLod(async()=>{
      const cube=await frameAI.call('scene.create',{type:'cube',params:{'size x':100,'size y':100,'size z':100}});
      const patch=await frameAI.call('scene.convert',{id:cube.hash});
      await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:8}});
      return patch.hash;
    },false);
    const cadLod=await testAutoLod(async()=>{
      const cyl=await frameAI.call('scene.create',{type:'cylinder',params:{diameter:100,height:100}});
      const patch=await frameAI.call('scene.convert',{id:cyl.hash});
      return patch.hash;
    },true);
    return {orgLod,cadLod};
  });
  check('Auto LOD (default ON) reduces Organic subdivision when distant & restores full LOD on Make Editable',
    lodRes.orgLod.fullLod===8&&lodRes.orgLod.farLod<lodRes.orgLod.fullLod&&lodRes.orgLod.farTris<lodRes.orgLod.fullTris&&lodRes.orgLod.bakedTris===lodRes.orgLod.fullTris&&lodRes.orgLod.quadCpuMs<25,lodRes.orgLod);
  check('Auto LOD (default ON) reduces CAD tessellation with valid smooth+hard-seam normals & restores full LOD on Make Editable',
    lodRes.cadLod.fullLod>2&&lodRes.cadLod.farLod<lodRes.cadLod.fullLod&&lodRes.cadLod.farTris<lodRes.cadLod.fullTris&&lodRes.cadLod.shadingOk&&lodRes.cadLod.bakedTris===lodRes.cadLod.fullTris&&lodRes.cadLod.quadCpuMs<25,lodRes.cadLod);

  // 4b. Orbit target ray-pick works 100% across alternating full <-> coarse LOD transitions (no stale pickPool buffers)
  const orbitPickRes=await (async()=>{
    const patchHash=await page.evaluate(async()=>{
      await frameAI.call('scene.new');
      const sph=await frameAI.call('scene.create',{type:'sphere',params:{diameter:200}});
      const patch=await frameAI.call('scene.convert',{id:sph.hash});
      await frameAI.call('scene.select',{ids:[]});
      frameEngine.focusSpline(patch.hash);
      await frameAI.call('diagnostics.frame',{frames:2});
      return patch.hash;
    });
    const baseCam=await page.evaluate(async()=>(await frameAI.call('view.set',{index:0})).camera);
    const farCam=baseCam.slice();farCam[8]*=18;farCam[9]*=18;farCam[10]*=18;
    const canvas=page.locator('#frame-engine-canvas'),box=await canvas.boundingBox();
    const hits=[];
    for(let k=0;k<4;k++){
      const wantCoarse=k%2===0;
      await page.evaluate(async([cam,coarse])=>{
        await frameAI.call('view.set',{index:0,camera:cam});
        const m=frameEngine.scene.meshes.find(x=>x.fastPatch&&!x.replicaMatrix);
        for(let i=0;i<10;i++){
          await new Promise(r=>setTimeout(r,80));
          await frameEngine.draw(true);
          if(coarse?m.fastPatch.activeLod<m.fastPatch.fullLod:m.fastPatch.activeLod===m.fastPatch.fullLod)break;
        }
      },[wantCoarse?farCam:baseCam,wantCoarse]);
      const pt=await page.evaluate(async()=>(await frameAI.call('view.project',{point:[0,0,0]})).screen);
      const px=box.x+pt[0],py=box.y+pt[1];
      await page.evaluate(()=>{const c=document.getElementById('frame-engine-canvas');delete c.dataset.orbitHit;delete c.dataset.orbitWorld;});
      await page.mouse.move(px,py);
      await page.mouse.down({button:'left'});
      await page.mouse.move(px+24,py+12,{steps:4});
      await page.mouse.up({button:'left'});
      await page.waitForTimeout(80);
      hits.push(await page.evaluate(()=>{
        const c=document.getElementById('frame-engine-canvas'),m=frameEngine.scene.meshes.find(x=>x.fastPatch&&!x.replicaMatrix);
        return {lod:m?.fastPatch?.activeLod,tris:m?.triangleCount,hit:c.dataset.orbitHit||null,hasWorld:!!c.dataset.orbitWorld};
      }));
    }
    return hits;
  })();
  check('Orbit target ray-pick succeeds across alternating LOD transitions without stale pickPool buffers',
    orbitPickRes.length===4&&orbitPickRes.every(h=>h.hit==='true'&&h.hasWorld)&&new Set(orbitPickRes.map(h=>h.lod)).size>=2,orbitPickRes);

  // 5. Large-scale Character Benchmark: 2,025 curved Organic patches (45x45) moving ALL vertices simultaneously in 1 GPU compute pass!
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
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'CharPatch2025',inputs:[sp.hash],params:{mode:'organic',subdivision:6,'auto lod':false}});
    const buildMs=performance.now()-tBuild;
    const mesh=frameEngine.scene.meshes.find(m=>m.hashId===patch.hash&&!m.replicaMatrix);
    const fp=mesh.fastPatch;
    const vCount=fp.cageVertIds.length,eCount=fp.cageEdgeIds.length;
    const flatPos=new Float32Array(vCount*3),flatHandles=new Float32Array(eCount*6);
    for(let i=0;i<vCount;i++){const p=vertices[fp.cageVertIds[i]];flatPos[i*3]=p[0];flatPos[i*3+1]=p[1];flatPos[i*3+2]=p[2];}
    for(let i=0;i<eCount;i++){const e=segments[fp.cageEdgeIds[i]];flatHandles.set(e.ha,i*6);flatHandles.set(e.hb,i*6+3);}
    // Benchmark 10 consecutive full-cage 1-pass Organic GPU in-place frame updates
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
    return {mode:fp.mode,patches:fp.resolvedCells.fills.length,triangles:mesh.triangleCount,vertices:mesh.vertexCount,buildMs,avgFrameMs:avgMs,minFrameMs:Math.min(...frameTimes),maxFrameMs:Math.max(...frameTimes)};
  });
  check('2,025 curved Organic patches (145k+ tris) animate ALL vertices simultaneously in 1 GPU compute pass',
    bench.mode==='organic'&&bench.patches===2025&&bench.triangles>=145800&&bench.avgFrameMs<250,bench);

  // 6. Sphere -> To Spline Patch: CAD live-drag stability (no polygon jumping) & Organic true G1 Gregory seams (< 0.1 deg)
  const sphChecks=await (async()=>{
    await page.evaluate(()=>frameAI.call('scene.new'));
    const sph=await page.evaluate(()=>frameAI.call('scene.create',{type:'sphere',params:{diameter:100}}));
    const patch=await page.evaluate(id=>frameAI.call('scene.convert',{id}),sph.hash);
    const childHash=await page.evaluate(ph=>frameAI.call('scene.inspect').then(s=>s.objects.find(o=>o.hash===ph)?.sources?.[0]||null),patch.hash);
    await page.evaluate(pHash=>frameAI.call('scene.update',{id:pHash,params:{mode:'cad','auto lod':false}}),patch.hash);
    await page.evaluate(pHash=>frameAI.call('view.set',{index:0,single:true,mode:'vertex',focus:pHash}),patch.hash);

    const eqVertex=await page.evaluate(async cHash=>{
      const sp=await frameAI.call('spline.inspect',{id:cHash});
      const entry=Object.entries(sp.data.vertices).find(([,p])=>p[0]>40&&Math.abs(p[1])<1&&Math.abs(p[2])<1)||Object.entries(sp.data.vertices)[0];
      await frameAI.call('scene.select',{ids:[cHash],mode:'vertex',components:[entry[0]]});
      const scr=(await frameAI.call('view.project',{point:entry[1]})).screen;
      return {vid:entry[0],pos:entry[1],screen:scr};
    },childHash);
    await page.waitForFunction(()=>frameEngine.gizmoState?.handles?.some(h=>h.part==='move0'),{timeout:5000});
    const box=await page.locator('#frame-engine-canvas').boundingBox();
    const handle=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move0').suggested);
    const initialStats=await page.evaluate(pHash=>{
      const m=frameEngine.scene.meshes.find(x=>x.hashId===pHash&&!x.replicaMatrix);
      return {verts:m?.vertexCount||0,tris:m?.triangleCount||0};
    },patch.hash);

    await page.mouse.move(box.x+handle[0],box.y+handle[1]);
    await page.mouse.down();
    const liveSteps=[];
    for(let step=1;step<=5;step++){
      await page.mouse.move(box.x+handle[0]+step*10,box.y+handle[1]-step*6,{steps:2});
      await page.waitForTimeout(25);
      liveSteps.push(await page.evaluate(pHash=>{
        const c=document.getElementById('frame-engine-canvas');
        const build=c.dataset.splineBuild?JSON.parse(c.dataset.splineBuild):null;
        const m=frameEngine.scene.meshes.find(x=>x.hashId===pHash&&!x.replicaMatrix);
        return {inPlace:build?.inPlace??null,verts:m?.vertexCount||0,tris:m?.triangleCount||0,subdiv:build?.subdiv??null};
      },patch.hash));
    }
    await page.mouse.up();
    await page.waitForFunction(()=>!FrameSpline.busy,{timeout:5000});
    const postRelease=await page.evaluate(pHash=>{
      const m=frameEngine.scene.meshes.find(x=>x.hashId===pHash&&!x.replicaMatrix);
      return {verts:m?.vertexCount||0,tris:m?.triangleCount||0,finite:!!m};
    },patch.hash);

    // Check B: Organic G1 Gregory octant-seam continuity (< 0.1 deg) before and after moving a collinear-tangent vertex
    const measureOrganicSeamDeg=async()=>{
      const seamPairs=await page.evaluate(async pHash=>{
        const mi=await frameAI.call('mesh.inspect',{id:pHash});
        const posByVert=new Map(mi.vertices.map(v=>[v.id,v.position]));
        const cornersByVert=new Map();
        for(const f of mi.faces)for(let k=0;k<3;k++){
          const c=f.id*3+k,vi=f.vertices[k];
          let arr=cornersByVert.get(vi);if(!arr){arr=[];cornersByVert.set(vi,arr);}
          arr.push(c);
        }
        // Octant boundary seams + poles + displaced +X apex lie on |x|, |y|, or |z| < 0.05 (plus poles arr.length === 4/8)
        const seamEntries=[];
        for(const [vi,arr] of cornersByVert){
          if(arr.length<2)continue;
          const p=posByVert.get(vi);
          const onSeam=Math.abs(p[0])<0.05||Math.abs(p[1])<0.05||Math.abs(p[2])<0.05;
          if(onSeam)seamEntries.push({vi,arr,p});
        }
        // Prioritize +X moved apex & its neighbors, poles (arr.length === 4/8), and spread across all seams (~180 corners max -> 3 batches)
        seamEntries.sort((a,b)=>(b.p[0]-a.p[0])||(a.arr.length-b.arr.length));
        const groups=[],checkCorners=[];
        const picked=[];
        for(let i=0;i<seamEntries.length&&checkCorners.length+seamEntries[i].arr.length<=192;i++){
          if(i>8&&i%3!==0)continue;
          picked.push(seamEntries[i]);
          groups.push(seamEntries[i].arr);
          for(const c of seamEntries[i].arr)checkCorners.push(c);
        }
        const normByCorner=new Map();
        for(let i=0;i<checkCorners.length;i+=64){
          const batch=checkCorners.slice(i,i+64);
          const r=await frameAI.call('diagnostics.normals',{id:pHash,corners:batch});
          for(const s of r.samples)normByCorner.set(s.corner,s.normal);
        }
        let maxDeg=0,pairCount=0;
        for(const g of groups){
          for(let i=0;i<g.length;i++)for(let j=i+1;j<g.length;j++){
            const n0=normByCorner.get(g[i]),n1=normByCorner.get(g[j]);
            if(!n0||!n1)continue;
            const d=Math.max(-1,Math.min(1,n0[0]*n1[0]+n0[1]*n1[1]+n0[2]*n1[2]));
            const deg=Math.acos(d)*180/Math.PI;
            if(deg>maxDeg)maxDeg=deg;
            pairCount++;
          }
        }
        return {maxDeg,pairCount,seamVerts:groups.length};
      },patch.hash);
      return seamPairs;
    };

    await page.evaluate(pHash=>frameAI.call('scene.update',{id:pHash,params:{mode:'organic',subdivision:8,'auto lod':false}}),patch.hash);
    const organicInit=await measureOrganicSeamDeg();

    // Displace the selected collinear-tangent vertex outward by +18 mm (retaining collinear handles)
    await page.evaluate(async([cHash,vid])=>{
      const sp=await frameAI.call('spline.inspect',{id:cHash});
      const d=sp.data;
      d.vertices[vid][0]+=18;
      await frameAI.call('spline.replace',{id:cHash,data:d});
    },[childHash,eqVertex.vid]);
    const organicMoved=await measureOrganicSeamDeg();

    return {initialStats,liveSteps,postRelease,organicInit,organicMoved};
  })();
  check('Sphere To Spline Patch CAD live drag keeps constant topology and uses inPlace update',
    sphChecks.initialStats.tris>0&&sphChecks.liveSteps.length===5&&sphChecks.liveSteps.every(s=>s.inPlace===true&&s.verts===sphChecks.initialStats.verts&&s.tris===sphChecks.initialStats.tris)&&sphChecks.postRelease.finite,
    sphChecks);
  check('Sphere Organic G1 Gregory octant seams stay < 0.1 deg initially and after collinear-tangent move',
    sphChecks.organicInit.pairCount>0&&sphChecks.organicInit.maxDeg<0.1&&sphChecks.organicMoved.pairCount>0&&sphChecks.organicMoved.maxDeg<0.1,
    {organicInit:sphChecks.organicInit,organicMoved:sphChecks.organicMoved});

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__gpuErrors}));
  check('Zero JS or WebGPU validation errors',!errors.length&&!gpu.validation&&!gpu.uncaptured.length,{errors,gpu});

  const pass=checks.every(c=>c.pass);
  console.log(JSON.stringify({pass,passed:checks.filter(c=>c.pass).length,total:checks.length,bench,gpu},null,2));
  process.exitCode=pass?0:1;
}finally{
  await session.close();
}
