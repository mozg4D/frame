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

  const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
  const project=async(id,p)=>(await call('view.project',{...(id?{id}:{}),point:p})).screen;
  const gizmo=async()=>{await call('diagnostics.frame',{frames:1});return page.evaluate(()=>frameEngine.gizmoState);};
  const handle=async(part)=>(await gizmo())?.handles?.find(h=>h.part===part)?.suggested||null;
  const drag=async(a,b,steps=10)=>{
    if(!a)throw Error('Missing gizmo handle');
    await page.mouse.move(...a);
    await page.mouse.down();
    await page.mouse.move(...b,{steps});
    await page.mouse.up();
    await page.waitForFunction(()=>!frameEngine.transforming);
    await call('scene.inspect');
  };

  // =========================================================================
  // 1. Active-view shading including detached windows + main toolbar clicks
  // =========================================================================
  await call('scene.new');
  await call('scene.create',{type:'cube',name:'ShadeBox'});
  await call('view.set',{index:0,single:true,shading:'solid-isoparms'});

  const detachedEv=page.waitForEvent('popup');
  await page.click('[data-open-view="0"]');
  const detachedPage=await detachedEv;
  await detachedPage.waitForSelector('.view');
  const detachedIdx=Number(await detachedPage.locator('.view').first().getAttribute('data-view'));
  await detachedPage.waitForTimeout(150);

  // Activate detached window by clicking its viewport area
  const dBox=await detachedPage.locator('.view').first().boundingBox();
  await detachedPage.mouse.click(dBox.x+20,dBox.y+20);
  await page.waitForFunction(i=>FrameViewWindows.inspect().views.some(v=>v.index===i&&v.active),detachedIdx);

  // Click main toolbar #btnSolid (Surface cycle: solid -> render) — main window receives focus,
  // but activeView MUST stay on the detached window and change ONLY the detached window!
  await page.click('#btnSolid');
  await page.waitForTimeout(100);
  const afterDetSurface=await call('view.windows');
  const mainV1=afterDetSurface.views.find(v=>v.index===0);
  const detV1=afterDetSurface.views.find(v=>v.index===detachedIdx);
  check('Toolbar #btnSolid changes active detached view without stealing focus to main',
    detV1?.active===true&&mainV1?.shading==='solid-isoparms'&&detV1?.shading==='render-isoparms',
    {mainV1,detV1});

  // Click main toolbar #btnShading (Lines cycle: isoparms -> wire) — still targets detached view!
  await page.click('#btnShading');
  await page.waitForTimeout(100);
  const afterDetLines=await call('view.windows');
  const mainV2=afterDetLines.views.find(v=>v.index===0);
  const detV2=afterDetLines.views.find(v=>v.index===detachedIdx);
  check('Toolbar #btnShading changes active detached view lines only',
    detV2?.active===true&&mainV2?.shading==='solid-isoparms'&&detV2?.shading==='render-wire',
    {mainV2,detV2});

  // Clicking the main viewport returns activeView to main view 0; #btnShading then changes ONLY main view 0
  const mBox=await page.locator('.view[data-view="0"]').boundingBox();
  await page.mouse.click(mBox.x+20,mBox.y+20);
  await page.waitForFunction(()=>FrameViewWindows.inspect().views.some(v=>v.index===0&&v.active));
  await page.click('#btnShading');
  await page.waitForTimeout(100);
  const afterMainLines=await call('view.windows');
  const mainV3=afterMainLines.views.find(v=>v.index===0);
  const detV3=afterMainLines.views.find(v=>v.index===detachedIdx);
  check('Main viewport click returns shading ownership to main view without touching detached view',
    mainV3?.active===true&&mainV3?.shading==='solid-wire'&&detV3?.shading==='render-wire',
    {mainV3,detV3});

  await detachedPage.close({runBeforeUnload:true});
  await page.waitForFunction(()=>FrameViewWindows.size===0);

  // =========================================================================
  // 2. Vertex snapping reliability (overlapping moving mesh, passive views,
  //    Solid occlusion vs Wireframe pass-through, and Component self-snap)
  // =========================================================================
  // 2a. Quad view (passive views active every frame) + moving Cube overlapping target corner
  await call('scene.new');
  const setPos=async(id,p)=>{await call('scene.select',{ids:[id]});for(let k=0;k<3;k++)if(p[k])await call('transform.set',{channel:'position',axis:k,value:p[k]});};
  const target=await call('scene.create',{type:'cube',name:'SnapTarget',params:{'size x':100,'size y':100,'size z':100}});
  await setPos(target.hash,[220,0,0]);
  const mover=await call('scene.create',{type:'cube',name:'SnapMover',params:{'size x':100,'size y':100,'size z':100}});
  await call('scene.select',{ids:[target.hash,mover.hash]});
  await call('view.set',{index:0,single:false,shading:'solid-isoparms',snap:true,mode:'object',coordinates:'world',focusSelection:true});
  await call('scene.select',{ids:[mover.hash]});
  await call('diagnostics.frame',{frames:2});
  const surfFlag=await page.evaluate(()=>frameEngine.renderer.surfaceUniformFlag);
  check('renderPassiveViews preserves main surfaceUniformFlag for snap visibility',surfFlag===1,{surfFlag});

  const gSnap=await gizmo();
  const aMove=await handle('move');
  const goalCorner=[220,0,0]; // cube minimum corner is at its position [220,0,0]
  const pPivot=await project(null,gSnap.pivot);
  const pGoal=await project(null,goalCorner);
  await drag(aMove,[aMove[0]+pGoal[0]-pPivot[0],aMove[1]+pGoal[1]-pPivot[1]],14);
  const afterOverlap=(await gizmo())?.pivot;
  check('Overlapping moving Cube snaps cleanly to stationary Cube corner with passive views active',
    Array.isArray(afterOverlap)&&Math.hypot(afterOverlap[0]-goalCorner[0],afterOverlap[1]-goalCorner[1],afterOverlap[2]-goalCorner[2])<0.05,
    {actual:afterOverlap,goal:goalCorner});

  // 2b. Occlusion contract: Solid blocks behind-wall vertex, Wireframe snaps to behind-wall vertex
  // Use Right Ortho (view 2, looks -Z, +X right, +Y up) so Wall at z=[40,260] cleanly sits in front of HiddenTarget at z=[-200,-100]!
  await call('scene.new');
  const hTgt=await call('scene.create',{type:'cube',name:'HiddenTarget',params:{'size x':100,'size y':100,'size z':100}});
  await setPos(hTgt.hash,[120,0,-200]);
  const wall=await call('scene.create',{type:'cube',name:'Wall',params:{'size x':280,'size y':280,'size z':220}});
  await setPos(wall.hash,[40,-100,40]);
  const occMover=await call('scene.create',{type:'cube',name:'OccMover',params:{'size x':50,'size y':50,'size z':50}});
  await setPos(occMover.hash,[-180,0,-200]);
  const hiddenCorner=[120,0,-100]; // front corner of HiddenTarget, directly behind Wall in view 2 (-Z look)
  await call('scene.select',{ids:[hTgt.hash,wall.hash,occMover.hash]});
  await call('view.set',{index:2,single:true,shading:'solid',snap:true,mode:'object',coordinates:'world',focusSelection:true});
  await call('scene.select',{ids:[occMover.hash]});
  await call('diagnostics.frame',{frames:2});
  let gOcc=await gizmo(),hOcc=(await handle('move'))||(await handle('move01'))||(await handle('move0')),pStart=await project(null,gOcc.pivot),pHidden=await project(null,hiddenCorner);
  // Drag 6 CSS px away from hiddenCorner (well within the 10 px snap radius):
  // - If occluded (Solid), it stays ~6 px away without snapping (solidDist > 1 mm)
  // - If unoccluded (Wireframe), it snaps to exact hiddenCorner (wireDist < 0.05 mm)
  await drag(hOcc,[hOcc[0]+pHidden[0]-pStart[0]+6,hOcc[1]+pHidden[1]-pStart[1]+5],10);
  const solidPivot=(await gizmo())?.pivot;
  const solidDist=solidPivot?Math.hypot(solidPivot[0]-hiddenCorner[0],solidPivot[1]-hiddenCorner[1]):1e9;
  await call('edit.history',{action:'undo'});

  await call('view.set',{index:2,single:true,shading:'wireframe',snap:true,mode:'object',coordinates:'world'});
  await call('diagnostics.frame',{frames:2});
  gOcc=await gizmo();hOcc=(await handle('move'))||(await handle('move01'))||(await handle('move0'));pStart=await project(null,gOcc.pivot);pHidden=await project(null,hiddenCorner);
  await drag(hOcc,[hOcc[0]+pHidden[0]-pStart[0]+6,hOcc[1]+pHidden[1]-pStart[1]+5],10);
  const wirePivot=(await gizmo())?.pivot;
  const wireDist=wirePivot?Math.hypot(wirePivot[0]-hiddenCorner[0],wirePivot[1]-hiddenCorner[1]):1e9;
  check('Solid mode blocks occluded vertex behind Wall while Wireframe snaps to it',
    solidDist>1.5&&wireDist<0.05,{solidPivot,wirePivot,hiddenCorner,solidDist,wireDist});

  // 2c. Component single-vertex snap onto adjacent stationary vertex without self-occlusion (auto-welds cleanly!)
  await call('scene.new');
  const polyBox=await call('mesh.create',{
    name:'CompBox',
    vertices:[
      0,0,0, 100,0,0, 100,100,0, 0,100,0,
      0,0,100, 100,0,100, 100,100,100, 0,100,100
    ],
    indices:[
      4,5,6, 4,6,7,  1,0,3, 1,3,2,
      0,4,7, 0,7,3,  5,1,2, 5,2,6,
      3,7,6, 3,6,2,  0,1,5, 0,5,4
    ]
  });
  const mHash=polyBox.hash;
  const beforeMesh=await call('mesh.inspect',{id:mHash});
  await call('view.set',{index:0,single:true,shading:'solid-isoparms',snap:true,mode:'vertex',coordinates:'world',focus:mHash});
  await call('scene.select',{ids:[mHash],mode:'vertex',components:[4]}); // vertex 4 = [0,0,100], target vertex 5 = [100,0,100]
  await call('diagnostics.frame',{frames:2});
  const gComp=await gizmo(),hComp=(await handle('move'))||(await handle('move0'));
  const pSrc=await project(mHash,[0,0,100]),pDst=await project(mHash,[100,0,100]);
  await drag(hComp,[hComp[0]+pDst[0]-pSrc[0]+4,hComp[1]+pDst[1]-pSrc[1]],12);
  const compSnapAttr=await page.locator('#frame-engine-canvas').getAttribute('data-snap');
  const compWeldAttr=await page.locator('#frame-engine-canvas').getAttribute('data-weld');
  const afterMesh=await call('mesh.inspect',{id:mHash});
  check('Component vertex snap hits adjacent stationary vertex and auto-welds without self-occlusion',
    afterMesh.vertexCount===beforeMesh.vertexCount-1&&afterMesh.triangleCount<beforeMesh.triangleCount,
    {beforeVerts:beforeMesh.vertexCount,afterVerts:afterMesh.vertexCount,beforeTris:beforeMesh.triangleCount,afterTris:afterMesh.triangleCount,compSnapAttr,compWeldAttr,v4:afterMesh.vertices?.[4],v5:afterMesh.vertices?.[5]});

  // =========================================================================
  // 3. SplinePatch vertex drag with detached window open: no jumping polygons,
  //    no corrupt live renderIndices, no mid-drag LOD thrash, 0 GPU errors
  // =========================================================================
  await call('scene.new');
  const patchSetup=await page.evaluate(async()=>{
    const sp=await frameAI.call('scene.create',{type:'spline',name:'DragCage'});
    const pts=[
      [0,0,0],[120,0,0],[120,120,0],[0,120,0],
      [0,0,120],[120,0,120],[120,120,120],[0,120,120]
    ];
    const vertices={},segments={},sequences=[];
    pts.forEach((p,i)=>vertices['v'+i]=p);
    const edges=[[0,1],[1,2],[2,3],[3,0],[4,5],[5,6],[6,7],[7,4],[0,4],[1,5],[2,6],[3,7]];
    edges.forEach(([a,b],i)=>{
      const id='s'+i,qid='q'+i;
      const pa=pts[a],pb=pts[b];
      const dx=pb[0]-pa[0],dy=pb[1]-pa[1],dz=pb[2]-pa[2];
      const mx=(pa[0]+pb[0])/2-60,my=(pa[1]+pb[1])/2-60,mz=(pa[2]+pb[2])/2-60;
      const ml=Math.hypot(mx,my,mz)||1;
      const bulge=22;
      segments[id]={id,a:'v'+a,b:'v'+b,ha:[dx/3+mx/ml*bulge,dy/3+my/ml*bulge,dz/3+mz/ml*bulge],hb:[-dx/3+mx/ml*bulge,-dy/3+my/ml*bulge,-dz/3+mz/ml*bulge],sequence:qid};
      sequences.push({id:qid,closed:false,first:'v'+a,segments:[id]});
    });
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next:32,vertices,segments,sequences,freeHandles:{}}});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'DragPatch',inputs:[sp.hash],params:{mode:'cad','auto lod':true}});
    await frameAI.call('scene.select',{ids:[sp.hash],mode:'vertex',components:['v6']});
    await frameAI.call('view.set',{index:0,single:true,shading:'solid-isoparms',snap:false,mode:'vertex',coordinates:'world',focus:patch.hash});
    await frameEngine.draw(true);
    await frameEngine.renderer.device.queue.onSubmittedWorkDone();
    return {spHash:sp.hash,patchHash:patch.hash};
  });

  // Open detached Perspective window so BOTH main and detached render concurrently during vertex drag
  const patchDetEv=page.waitForEvent('popup');
  await page.click('[data-open-view="0"]');
  const patchDetPage=await patchDetEv;
  await patchDetPage.waitForSelector('.view');
  await patchDetPage.waitForTimeout(200);

  // Return active view to main view 0 so we drag from main while detached renders live
  const mainBoxP=await page.locator('.view[data-view="0"]').boundingBox();
  await page.mouse.click(mainBoxP.x+16,mainBoxP.y+16);
  await call('scene.select',{ids:[patchSetup.spHash],mode:'vertex',components:['v6']});
  await call('diagnostics.frame',{frames:2});

  // Monitor SplinePatch LOD + buffer invariants on every rAF tick during drag
  await page.evaluate((patchHash)=>{
    window.__patchMonitor={ticks:0,lods:new Set(),nullNormals:0,pendingAliasLeaks:0,stop:false};
    const tick=()=>{
      const pm=frameEngine.scene.meshes.find(m=>m.hashId===patchHash);
      if(pm&&pm.fastPatch){
        window.__patchMonitor.ticks++;
        window.__patchMonitor.lods.add(pm.fastPatch.activeLod);
        if(!pm.renderIndices||!pm.normals||pm.normalCount<=0)window.__patchMonitor.nullNormals++;
        if(pm.renderIndices.label==='pending fast patch aliases'&&pm.fastPatch.normalInFlight)window.__patchMonitor.pendingAliasLeaks++;
      }
      if(!window.__patchMonitor.stop)requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
  },patchSetup.patchHash);

  const hPatch=await handle('move0');
  await page.mouse.move(...hPatch);
  await page.mouse.down();
  await page.mouse.move(hPatch[0]+75,hPatch[1]-25,{steps:24});
  // Freeze drag-phase LOD/alias monitor BEFORE release (post-release CAD adaptive subdiv may legitimately refine)
  await page.evaluate(()=>{window.__patchMonitor.stop=true;});
  await page.mouse.up();
  await page.waitForFunction(()=>!frameEngine.transforming);
  await call('scene.inspect');
  await page.waitForTimeout(200);

  const patchReport=await page.evaluate(async({spHash,patchHash})=>{
    await frameEngine.draw(true);
    await frameEngine.renderer.device.queue.onSubmittedWorkDone();
    const sp=(await frameAI.call('spline.inspect',{id:spHash})).data;
    const diag=await frameAI.call('diagnostics.normals',{id:patchHash});
    const m=frameEngine.scene.meshes.find(x=>x.hashId===patchHash);
    let maxAlias=-1,outOfRange=0,aliasLen=0;
    if(m&&m.renderIndices&&m.renderIndices.size>0){
      const dev=frameEngine.renderer.device;
      const bytes=m.renderIndices.size;
      aliasLen=bytes/4;
      const rb=dev.createBuffer({size:bytes,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
      const enc=dev.createCommandEncoder();
      enc.copyBufferToBuffer(m.renderIndices,0,rb,0,bytes);
      dev.queue.submit([enc.finish()]);
      await rb.mapAsync(GPUMapMode.READ);
      const arr=new Uint32Array(rb.getMappedRange());
      for(let i=0;i<arr.length;i++){
        if(arr[i]>maxAlias)maxAlias=arr[i];
        if(arr[i]>=m.normalCount)outOfRange++;
      }
      rb.unmap();rb.destroy();
    }
    return {
      v6After:sp?.vertices?.v6||null,
      ticks:window.__patchMonitor.ticks,
      lods:[...window.__patchMonitor.lods],
      nullNormals:window.__patchMonitor.nullNormals,
      pendingAliasLeaks:window.__patchMonitor.pendingAliasLeaks,
      aliasLen,
      outOfRange,
      maxAlias,
      normalCount:m?.normalCount||0,
      diag
    };
  },patchSetup);

  check('SplinePatch vertex drag with detached window moves vertex smoothly without LOD thrash or pending alias leaks',
    Array.isArray(patchReport.v6After)&&Math.hypot(patchReport.v6After[0]-120,patchReport.v6After[1]-120,patchReport.v6After[2]-120)>10&&
    patchReport.ticks>=5&&patchReport.lods.length===1&&patchReport.nullNormals===0&&patchReport.pendingAliasLeaks===0,
    patchReport);
  check('SplinePatch renderIndices stay strictly in-range and diagnostics.normals stays clean after drag',
    patchReport.aliasLen>0&&patchReport.outOfRange===0&&patchReport.maxAlias>=0&&patchReport.maxAlias<patchReport.normalCount&&
    patchReport.diag?.invalidAliases===0&&patchReport.diag?.logicalVertexMismatches===0,
    patchReport);

  await patchDetPage.close({runBeforeUnload:true});
  await page.waitForFunction(()=>FrameViewWindows.size===0);

  const gpuValidation=await page.evaluate(async()=>{
    const scope=await frameEngine.renderer.device.popErrorScope();
    return {scope:scope?scope.message:null,uncaptured:window.__gpuErrors||[]};
  });
  check('Zero WebGPU validation/uncaptured errors and zero page errors',
    !gpuValidation.scope&&gpuValidation.uncaptured.length===0&&errors.length===0,
    {gpuValidation,errors});

  const failed=checks.filter(c=>!c.pass);
  console.log(JSON.stringify({pass:failed.length===0,passed:checks.length-failed.length,total:checks.length,failed},null,2));
  process.exitCode=failed.length?1:0;
}finally{
  await session.close();
}
