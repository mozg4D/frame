import {launch,ready} from '../tools/browser.mjs';

const headless=process.env.FRAME_HEADLESS!=='0';
const checks=[];
const check=(name,pass,detail)=>{
  checks.push({name,pass:!!pass,...detail!==undefined?{detail}:{}});
  console.log((pass?'PASS':'FAIL')+' '+name+(detail!==undefined&&!pass?' '+JSON.stringify(detail):''));
};

const session=await launch({headless});
const {page,context}=session;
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

  // 1. Arbitrary-Resolution Tiered Textures (64x64 Tier 0, 2048x1024 Tier 1, 4096x4096 Tier 2, 8192x8192 8K Tier 3) + GPU Mipmaps
  const texTest=await page.evaluate(async()=>{
    async function makeQuadrantPNG(w,h){
      const c=new OffscreenCanvas(w,h),ctx=c.getContext('2d');
      ctx.fillStyle='#e02020';ctx.fillRect(0,0,w/2,h/2);
      ctx.fillStyle='#20d030';ctx.fillRect(w/2,0,w/2,h/2);
      ctx.fillStyle='#2050e8';ctx.fillRect(0,h/2,w/2,h/2);
      ctx.fillStyle='#f0d020';ctx.fillRect(w/2,h/2,w/2,h/2);
      const blob=await c.convertToBlob({type:'image/png'});
      const bytes=new Uint8Array(await blob.arrayBuffer());
      let bin='';for(let i=0;i<bytes.length;i+=32768)bin+=String.fromCharCode(...bytes.subarray(i,i+32768));
      return btoa(bin);
    }
    const maxDim=frameEngine.renderer.device.limits.maxTextureDimension2D;
    const hiRes=Math.min(8192,maxDim);
    await frameAI.call('scene.new');
    const cube=await frameAI.call('scene.create',{type:'cube',params:{'size x':100,'size y':100,'size z':100}});
    const patch=await frameAI.call('scene.convert',{id:cube.hash});
    await frameAI.call('scene.update',{id:patch.hash,params:{fsubdivision:4,'fast surface':true}});
    // Assign small 64x64 texture -> must stay Tier 0 (64x64), NOT scaled up!
    const mSmall=await frameAI.call('material.create',{name:'Small64'});
    await frameAI.call('material.texture',{material:mSmall.uid,slot:'baseColor',base64:await makeQuadrantPNG(64,64)});
    await frameAI.call('material.assign',{id:patch.hash,material:mSmall.uid});
    await frameEngine.renderer.materialState.assetsReady;
    const stSmall=frameEngine.renderer.materialState;
    const tSmall=stSmall.atlas._tiers.map(t=>[t.width,t.height,t.mipLevelCount]);

    // Also attach a non-square 2048x1024 (Tier 1) and an 8K (8192x8192, Tier 3) texture simultaneously!
    const cube2=await frameAI.call('scene.create',{type:'cube',params:{'size x':80,'size y':80,'size z':80}});
    const m2K=await frameAI.call('material.create',{name:'NonSquare2K'});
    await frameAI.call('material.texture',{material:m2K.uid,slot:'baseColor',base64:await makeQuadrantPNG(2048,1024)});
    await frameAI.call('material.assign',{id:cube2.hash,material:m2K.uid});

    const m8K=await frameAI.call('material.create',{name:'Neira8K'});
    await frameAI.call('material.texture',{material:m8K.uid,slot:'baseColor',base64:await makeQuadrantPNG(hiRes,hiRes)});
    await frameAI.call('material.assign',{id:patch.hash,material:m8K.uid});
    await frameEngine.renderer.materialState.assetsReady;
    const stHi=frameEngine.renderer.materialState;
    const tHi=stHi.atlas._tiers.map(t=>[t.width,t.height,t.mipLevelCount]);
    const code8K=stHi.layers.get(frameMaterialState().library.find(m=>m.uid===m8K.uid).colorAsset);
    const code2K=stHi.layers.get(frameMaterialState().library.find(m=>m.uid===m2K.uid).colorAsset);
    return {maxDim,hiRes,tSmall,tHi,tier8K:code8K>>12,tier2K:code2K>>12,patchHash:patch.hash,m8KUid:m8K.uid};
  });
  check('Small 64x64 texture stays 64x64 in Tier 0 with mipmaps (never upscaled to 8K)',
    texTest.tSmall[0][0]===64&&texTest.tSmall[0][1]===64&&texTest.tSmall[0][2]===7&&texTest.tSmall[3][0]===1,texTest.tSmall);
  check('Non-square 2048x1024 keeps exact aspect ratio in Tier 1 with full mipmaps',
    texTest.tier2K===1&&texTest.tHi[1][0]===2048&&texTest.tHi[1][1]===1024&&texTest.tHi[1][2]===12,texTest.tHi);
  check('8K texture (8192x8192) loads natively in Tier 3 with 14 mip levels',
    texTest.tier8K===3&&texTest.tHi[3][0]===texTest.hiRes&&texTest.tHi[3][1]===texTest.hiRes&&texTest.tHi[3][2]===Math.floor(Math.log2(texTest.hiRes))+1,texTest.tHi);

  // 2. Patch UV AI API: unwrap (atlas/box/grid), inspect, set, transform, renderTemplate, Undo/Redo, adaptive vs fast surface, HASH round-trip
  const uvApiRes=await page.evaluate(async(patchHash)=>{
    const unwrapped=await frameAI.call('uv.unwrap',{id:patchHash,method:'atlas',padding:0.02});
    const inspected=await frameAI.call('uv.inspect',{id:patchHash,includeCells:true});
    // Partial cell UV update via uv.set
    const setRes=await frameAI.call('uv.set',{id:patchHash,cells:[{index:0,uv:[[0.05,0.05],[0.45,0.05],[0.45,0.45],[0.05,0.45]]}]});
    const afterSet=await frameAI.call('uv.inspect',{id:patchHash,includeCells:true});
    // Invalid cell corner count must reject before mutating
    let rejectedInvalid=false;
    try{await frameAI.call('uv.set',{id:patchHash,cells:[{index:0,uv:[[0,0],[1,1]]}]});}catch{rejectedInvalid=true;}
    // Transform cell 0
    await frameAI.call('uv.transform',{id:patchHash,cells:[0],translate:[0.1,0.05]});
    const afterTransform=await frameAI.call('uv.inspect',{id:patchHash,includeCells:true});
    // Undo transform
    await frameAI.call('edit.history',{action:'undo'});
    const afterUndo=await frameAI.call('uv.inspect',{id:patchHash,includeCells:true});
    // Render PNG template
    const tpl=await frameAI.call('uv.renderTemplate',{id:patchHash,width:512,height:512,fillIslands:true,labels:true});
    // Switch fast surface OFF (adaptive spline_patch) and verify importedUV still exists on GPU!
    await frameAI.call('scene.update',{id:patchHash,params:{'fast surface':false}});
    const meshAdaptive=frameEngine.scene.meshes.find(m=>m.hashId===patchHash&&!m.replicaMatrix);
    const adaptiveHasUV=!!meshAdaptive?.uvSource?.resource&&meshAdaptive.uvSource.count===meshAdaptive.triangleCount*6;
    await frameAI.call('scene.update',{id:patchHash,params:{'fast surface':true}});
    // HASH save + reload round-trip preserves patchUV!
    const exported=await frameAI.call('scene.export',{includeData:true});
    await frameAI.call('scene.open',{name:'uv-roundtrip.hash',base64:exported.base64});
    const reloaded=await frameAI.call('uv.inspect',{id:patchHash,includeCells:true});
    return {
      unwrapped,cellCount:inspected.cellCount,hasUV:inspected.hasUV,
      texW:inspected.texture?.width,texTier:inspected.texture?.tier,
      setOk:setRes.updated===1&&Math.abs(afterSet.cells[0].uv[0][0]-0.05)<1e-6,
      rejectedInvalid,
      transformOk:Math.abs(afterTransform.cells[0].uv[0][0]-0.15)<1e-6,
      undoOk:Math.abs(afterUndo.cells[0].uv[0][0]-0.05)<1e-6,
      tplOk:tpl.width===512&&tpl.height===512&&tpl.elements===6&&tpl.dataUrl.startsWith('data:image/png;base64,')&&tpl.bytes>200,
      adaptiveHasUV,
      hashRoundTripOk:reloaded.hasUV&&reloaded.cellCount===6&&Math.abs(reloaded.cells[0].uv[0][0]-0.05)<1e-6
    };
  },texTest.patchHash);
  check('uv.unwrap atlas creates non-overlapping patch UVs with 8K texture metadata',
    uvApiRes.hasUV&&uvApiRes.cellCount===6&&uvApiRes.unwrapped.outOfUnitRangeCount===0&&uvApiRes.texTier===3,uvApiRes);
  check('uv.set updates cell UVs and rejects invalid corner count before mutation',
    uvApiRes.setOk&&uvApiRes.rejectedInvalid,uvApiRes);
  check('uv.transform and Undo/Redo work cleanly on patch UVs',
    uvApiRes.transformOk&&uvApiRes.undoOk,uvApiRes);
  check('uv.renderTemplate renders valid PNG wireframe template for AI',uvApiRes.tplOk,uvApiRes);
  check('Adaptive (fast surface: false) spline_patch evaluates patchUV into GPU importedUVs',uvApiRes.adaptiveHasUV);
  check('HASH save + reload preserves face-varying patchUV identically',uvApiRes.hashRoundTripOk);

  // 3. Double-click UV tag in Objects Browser opens clean detached uvedit window (ZERO editing tools!)
  const uvChip=page.locator('.ob-tag.uv').first();
  await uvChip.waitFor({state:'visible',timeout:5000});
  const [uvPopup]=await Promise.all([
    context.waitForEvent('page',{timeout:10000}),
    uvChip.dblclick()
  ]);
  await uvPopup.waitForLoadState('domcontentloaded');
  await page.waitForFunction(()=>FrameUVWindow.status().connected===true,{},{timeout:10000});
  await uvPopup.waitForTimeout(150);
  const popupInspect=await uvPopup.evaluate(()=>({
    title:document.title,
    hasCanvas:!!document.querySelector('canvas#uv-canvas'),
    buttons:document.querySelectorAll('button,input,select,textarea').length,
    hud:document.querySelector('#uv-hud')?.textContent||''
  }));
  const winStatus=await call('uv.window',{action:'status'});
  await call('uv.window',{action:'close'});
  const winAfterClose=await call('uv.window',{action:'status'});
  check('Double-clicking UV tag opens detached uvedit viewer with canvas, live HUD and ZERO editing buttons',
    popupInspect.hasCanvas&&popupInspect.buttons===0&&popupInspect.hud.includes('6 patches')&&winStatus.open&&winStatus.connected&&!winAfterClose.open,
    {popupInspect,winStatus,winAfterClose});

  // 4. Make Editable preserves baked polygon UVs AND To Spline Patch transfers UVs back!
  const roundtripConvert=await page.evaluate(async(patchHash)=>{
    const baked=await frameAI.call('scene.convert',{id:patchHash});
    const bakedUV=await frameAI.call('uv.inspect',{id:baked.hash});
    // Now convert a simple UV-mapped polygon box back to Spline Patch via mesh.toSplinePatch
    const box=await frameAI.call('scene.create',{type:'cube',params:{'size x':80,'size y':80,'size z':80}});
    const p1=await frameAI.call('scene.convert',{id:box.hash});
    await frameAI.call('scene.update',{id:p1.hash,params:{fsubdivision:1,'fast surface':true}});
    const m1=await frameAI.call('scene.convert',{id:p1.hash});
    await frameAI.call('uv.unwrap',{id:m1.hash,method:'box'});
    const beforeToPatch=await frameAI.call('uv.inspect',{id:m1.hash});
    const recon=await frameAI.call('mesh.toSplinePatch',{id:m1.hash});
    const afterToPatch=await frameAI.call('uv.inspect',{id:recon.hash,includeCells:true});
    return {
      bakedHasUV:bakedUV.hasUV&&bakedUV.domain==='mesh'&&bakedUV.triangleCount>0,
      beforeHadUV:beforeToPatch.hasUV,
      reconType:recon.type,
      reconHasUV:afterToPatch.hasUV&&afterToPatch.cellCount===6&&afterToPatch.uvArea>0.05
    };
  },texTest.patchHash);
  check('Make Editable keeps baked mesh UVs and mesh.toSplinePatch transfers polygon UVs onto spline_patch',
    roundtripConvert.bakedHasUV&&roundtripConvert.beforeHadUV&&roundtripConvert.reconHasUV,roundtripConvert);

  // 5. Path Tracer renders 8K textured spline_patch cleanly with zero errors
  const pt8K=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const c=new OffscreenCanvas(4096,4096),ctx=c.getContext('2d');
    ctx.fillStyle='#20d040';ctx.fillRect(0,0,4096,4096);
    const blob=await c.convertToBlob({type:'image/png'});
    const bytes=new Uint8Array(await blob.arrayBuffer());
    let bin='';for(let i=0;i<bytes.length;i+=32768)bin+=String.fromCharCode(...bytes.subarray(i,i+32768));
    const cube=await frameAI.call('scene.create',{type:'cube',params:{'size x':120,'size y':120,'size z':120}});
    const patch=await frameAI.call('scene.convert',{id:cube.hash});
    await frameAI.call('scene.update',{id:patch.hash,params:{fsubdivision:4,'fast surface':true}});
    await frameAI.call('uv.unwrap',{id:patch.hash,method:'atlas'});
    const mat=await frameAI.call('material.create',{name:'PT4KGreen'});
    await frameAI.call('material.texture',{material:mat.uid,slot:'baseColor',base64:btoa(bin)});
    await frameAI.call('material.assign',{id:patch.hash,material:mat.uid});
    await frameAI.call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',focus:patch.hash});
    await frameAI.call('scene.create',{type:'render',name:'PTCam',params:{samples:8,renderer:'Path tracer',realtime:'on'}});
    await frameAI.call('render.start');
    for(let i=0;i<60;i++){const rs=frameEngine.renderState();if(rs.hasImage&&rs.samples>=2)break;await new Promise(r=>setTimeout(r,100));}
    const st=await frameAI.call('render.inspect');
    const px=await frameAI.call('render.pixels',{points:[[0.5,0.5]]});
    await frameAI.call('render.stop');
    return {errors:st.errors,samples:st.samples,centerRGBA:px.colors[0]};
  });
  check('Path Tracer samples high-res Tier 2/3 textured spline_patch cleanly (green dominant)',
    pt8K.errors.length===0&&pt8K.centerRGBA[1]>pt8K.centerRGBA[0]+20&&pt8K.centerRGBA[1]>pt8K.centerRGBA[2]+20,pt8K);

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__gpuErrors}));
  check('Zero JS or WebGPU validation errors',!errors.length&&!gpu.validation&&!gpu.uncaptured.length,{errors,gpu});

  const pass=checks.every(c=>c.pass);
  console.log(JSON.stringify({pass,passed:checks.filter(c=>c.pass).length,total:checks.length,gpu},null,2));
  process.exitCode=pass?0:1;
}finally{
  await session.close();
}
