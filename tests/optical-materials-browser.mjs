import assert from 'node:assert/strict';
import {readFile,writeFile,mkdir} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {launch,ready} from '../tools/browser.mjs';

export async function opticalMaterialsChecks(page){
  const errors=[],checks=[],timings=[];
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const onPageErr=e=>errors.push(e.message),onConsole=m=>{if(m.type()==='error')errors.push(m.text());};
  page.on('pageerror',onPageErr);page.on('console',onConsole);
  const selectMaterial=async uid=>{
    const s=await call('scene.inspect'),i=s.materials.findIndex(m=>m.uid===uid);
    await page.locator('#tabMaterials').click();
    await page.locator(`[data-material="${i}"] canvas`).click();
    await page.locator('#tabMaterialMgr').click();
  };
  const rgbaPng=rgba=>page.evaluate(rgba=>{
    const c=document.createElement('canvas');c.width=c.height=4;
    const x=c.getContext('2d');x.fillStyle=`rgba(${rgba[0]},${rgba[1]},${rgba[2]},${rgba[3]/255})`;
    x.fillRect(0,0,4,4);return c.toDataURL().split(',')[1];
  },rgba);
  const luma=c=>0.2126*c[0]+0.7152*c[1]+0.0722*c[2];
  const avgLin=colors=>colors.reduce((a,c)=>[a[0]+c[0]/colors.length,a[1]+c[1]/colors.length,a[2]+c[2]/colors.length],[0,0,0]);
  const gridPts=(cx,cy,r=0.06)=>{const pts=[];for(let dy=-1;dy<=1;dy++)for(let dx=-1;dx<=1;dx++)pts.push([cx+dx*r,cy+dy*r]);return pts;};
  const aimCam=async(focusHash,yaw,pitch,zoomMult=1,shading='solid')=>{
    await call('view.set',{index:0,single:true,mode:'object',shading,focus:focusHash});
    const c=[...(await call('scene.inspect')).view.camera];
    c[0]=yaw;c[1]=pitch;
    await call('view.set',{camera:c,focus:focusHash});
    if(zoomMult!==1){
      const c2=[...(await call('scene.inspect')).view.camera];
      c2[2]*=zoomMult;
      await call('view.set',{camera:c2});
    }
    return (await call('scene.inspect')).view.frame;
  };
  const setRot=async(hash,rx,ry,rz)=>{
    await call('transform.apply',{ids:[hash],rotation:[rx,ry,rz]});
  };
  try{
    await mkdir(new URL('./results/',import.meta.url),{recursive:true});
    const adapter=await page.evaluate(()=>{
      const d=frameEngine.renderer.device;
      window.__optUncaptured=[];
      d.addEventListener('uncapturederror',e=>window.__optUncaptured.push(e.error.message));
      d.pushErrorScope('validation');
      const a=d.adapterInfo;
      return {vendor:a.vendor,description:a.description,fallback:a.isFallbackAdapter};
    });
    assert.equal(adapter.fallback,false);

    // 1. UI rename (Opacity -> Transparency), Translucency removal, Material Preview glass glint & HASH round-trip
    await call('scene.new');
    const hero=await call('scene.create',{type:'sphere',name:'GlassBall',params:{diameter:120}});
    const clearGlass=await call('material.create',{name:'SmartGlass',params:{h:195,s:25,l:96,rough:2,metal:0,opac:100,ior:1.5,sss:0,sssRadius:1}});
    await call('material.assign',{id:hero.hash,material:clearGlass.uid});
    await selectMaterial(clearGlass.uid);
    const ui=await page.evaluate(()=>{
      const el=document.getElementById('matEditorContent'),r=e=>e.getBoundingClientRect();
      const pal=r(document.getElementById('mePal')),params=el.querySelector('.me-params');
      const beside=[...params.children].filter(x=>x.getClientRects().length&&r(x).top<pal.bottom);
      const pv=document.getElementById('matPreview'),px=pv.getContext('2d').getImageData(0,0,pv.width,pv.height).data;
      let maxDiff=0;
      for(let i=0;i<px.length;i+=4)maxDiff=Math.max(maxDiff,Math.abs(px[i]-38),Math.abs(px[i+1]-38),Math.abs(px[i+2]-38));
      return {
        label:document.getElementById('btnOpacityTex').nextElementSibling.textContent.trim(),
        hasTranslucency:!!document.getElementById('inpTranslucency'),
        scrollFit:el.scrollWidth===el.clientWidth,
        paletteGap:Math.min(...beside.map(x=>pal.left-r(x).right)),
        previewGlassContrast:maxDiff
      };
    });
    check('Transparency UI replaces Opacity, removes Translucency, fits sidebar, and keeps glass preview specular',
      ui.label==='Transparency'&&!ui.hasTranslucency&&ui.scrollFit&&ui.paletteGap>=0&&ui.previewGlassContrast>45,ui);

    // Preview sphere at IOR 1.0, Metal 0, Transparency 100% fades cleanly without fake reflection
    const fadeGlass=await call('material.create',{name:'FadeGlass',params:{h:0,s:0,l:100,rough:2,metal:0,opac:100,ior:1.0}});
    await selectMaterial(fadeGlass.uid);
    const fadeContrast=await page.evaluate(()=>{
      const pv=document.getElementById('matPreview'),px=pv.getContext('2d').getImageData(0,0,pv.width,pv.height).data;
      let maxDiff=0;for(let i=0;i<px.length;i+=4)maxDiff=Math.max(maxDiff,Math.abs(px[i]-38),Math.abs(px[i+1]-38),Math.abs(px[i+2]-38));
      return maxDiff;
    });
    check('Material preview glass fades cleanly when IOR is 1.0 and Metalness is 0',fadeContrast<=2,{fadeContrast});

    // HASH round-trip keeps IOR/SSS/SSS radius/Transparency and never emits translucency
    const sssMatCheck=await call('material.create',{name:'WaxCheck',params:{h:25,s:65,l:62,rough:35,metal:0,opac:0,ior:1.42,sss:85,sssRadius:4.5}});
    const saved=await call('scene.export',{includeData:true});
    await call('scene.open',{name:'optical-roundtrip.hash',base64:saved.base64});
    const rtMat=(await call('scene.inspect')).materials.find(m=>m.name==='WaxCheck');
    check('HASH round-trip preserves IOR, SSS and SSS radius without translucency',
      rtMat&&Math.abs(rtMat.ior-1.42)<1e-4&&Math.abs(rtMat.sss-85)<1e-4&&Math.abs(rtMat.sssRadius-4.5)<1e-4&&!('translucency' in rtMat),rtMat);

    // 2. Viewport Solid/OIT Smart Glass: transparent interior + visible Fresnel rim & specular highlight + zero-alpha discard
    await call('scene.new');
    const vpBackdrop=await call('scene.create',{type:'cube',name:'RedBack',params:{'size x':220,'size y':220,'size z':10}});
    await call('scene.select',{ids:[vpBackdrop.hash]});
    await call('transform.set',{channel:'position',axis:0,value:-110});
    await call('transform.set',{channel:'position',axis:1,value:-110});
    await call('transform.set',{channel:'position',axis:2,value:-150});
    const redMat=await call('material.create',{name:'VividRed',params:{h:0,s:100,l:50,emm:80,rough:80}});
    await call('material.assign',{id:vpBackdrop.hash,material:redMat.uid});
    const vpSphere=await call('scene.create',{type:'sphere',name:'GlassSphereVP',params:{diameter:120}});
    const vpGlass=await call('material.create',{name:'ClearGlassVP',params:{h:195,s:15,l:96,rough:2,metal:0,opac:100,ior:1.5}});
    await call('material.assign',{id:vpSphere.hash,material:vpGlass.uid});
    // Place thin glass pane to the right over empty dark viewport background
    const vpPane=await call('mesh.create',{name:'ThinPaneVP',vertices:[-195,-65,0,-85,-65,0,-85,65,0,-195,65,0],indices:[0,1,2,0,2,3]});
    await call('material.assign',{id:vpPane.hash,material:vpGlass.uid});
    await aimCam(vpSphere.hash,Math.PI,0,0.85,'solid');
    await call('scene.select',{ids:[]});
    await selectMaterial(vpGlass.uid);
    await call('diagnostics.frame',{frames:4});
    // Sample sphere center (over red backdrop), sphere specular/rim ring (sampled densely across sphere), and empty background corner
    const vpRect=await page.locator('#frame-engine-canvas').boundingBox();
    const bgPx=(await call('diagnostics.pixels',{points:[[vpRect.x+20,vpRect.y+20]]})).colors[0];
    const centerPt=(await call('view.project',{id:vpSphere.hash,point:[0,0,60]})).screen;
    const centerPx=(await call('diagnostics.pixels',{points:[centerPt]})).colors[0];
    // Hide red backdrop to measure pure glass specular & Fresnel rim over dark background!
    await call('scene.update',{id:vpBackdrop.hash,visible:false});
    await call('diagnostics.frame',{frames:4});
    const spherePts=[];
    for(let a=-48;a<=48;a+=16)for(let b=-48;b<=48;b+=16){
      if(a*a+b*b<=56*56){
        const z=Math.sqrt(Math.max(0,60*60-a*a-b*b));
        spherePts.push((await call('view.project',{id:vpSphere.hash,point:[a,b,z]})).screen);
      }
    }
    const glassOverDark=(await call('diagnostics.pixels',{points:spherePts})).colors;
    const peakGlassLuma=Math.max(...glassOverDark.map(luma));
    const bgLuma=luma(bgPx);
    // Restore backdrop and save visual screenshot of viewport Smart Glass + Material Editor
    await call('scene.update',{id:vpBackdrop.hash,visible:true});
    await call('diagnostics.frame',{frames:4});
    await page.screenshot({path:new URL('./results/optical-glass-viewport.png',import.meta.url).pathname.replace(/^\//,'')});
    check('Viewport 100% transparent glass transmits red backdrop and keeps bright Fresnel/specular highlights',
      centerPx[0]>120&&centerPx[0]>centerPx[1]*2&&peakGlassLuma>bgLuma+35,
      {bgPx,bgLuma,centerPx,peakGlassLuma});

    // Zero-alpha PNG texture remains completely invisible in viewport (no specular ghost on empty texels!)
    await call('scene.update',{id:vpBackdrop.hash,visible:false});
    await call('scene.update',{id:vpSphere.hash,visible:false});
    await call('scene.select',{ids:[]});
    await call('diagnostics.frame',{frames:4});
    const hiddenSpherePx=(await call('diagnostics.pixels',{points:spherePts})).colors;
    const zeroPng=await rgbaPng([255,255,255,0]);
    const zeroMat=await call('material.create',{name:'ZeroAlpha',params:{h:0,s:0,l:100,rough:2,metal:0,opac:100,ior:1.5}});
    await call('material.texture',{material:zeroMat.uid,slot:'baseColor',base64:zeroPng});
    await call('material.assign',{id:vpSphere.hash,material:zeroMat.uid});
    await call('scene.update',{id:vpSphere.hash,visible:true});
    await call('scene.select',{ids:[]});
    await call('diagnostics.frame',{frames:4});
    const zeroPx=(await call('diagnostics.pixels',{points:spherePts})).colors;
    const zeroMaxDiff=Math.max(...zeroPx.map((c,i)=>Math.max(Math.abs(c[0]-hiddenSpherePx[i][0]),Math.abs(c[1]-hiddenSpherePx[i][1]),Math.abs(c[2]-hiddenSpherePx[i][2]))));
    check('Zero-alpha PNG stays 100% invisible in viewport without specular ghosting',zeroMaxDiff<=2,{zeroMaxDiff,zeroSample:zeroPx.slice(0,3),hiddenSample:hiddenSpherePx.slice(0,3)});

    // 3. Path Tracer Smart Glass: closed solid glass + thin single-sided window pane (front, back & oblique) + specular glint
    await call('scene.new');
    // Emissive cyan backdrop centered behind at z = -220
    const ptBack=await call('scene.create',{type:'cube',name:'CyanBack',params:{'size x':600,'size y':360,'size z':10}});
    await call('scene.select',{ids:[ptBack.hash]});
    await call('transform.set',{channel:'position',axis:0,value:-300});
    await call('transform.set',{channel:'position',axis:1,value:-180});
    await call('transform.set',{channel:'position',axis:2,value:-220});
    const cyanEm=await call('material.create',{name:'CyanEm',params:{h:190,s:95,l:50,emm:160,rough:100}});
    await call('material.assign',{id:ptBack.hash,material:cyanEm.uid});
    // Single-sided thin glass pane at z = 0 (open sheet, !isClosed)
    const thinPane=await call('mesh.create',{name:'ThinWindow',vertices:[-120,-120,0,120,-120,0,120,120,0,-120,120,0],indices:[0,1,2,0,2,3]});
    const ptGlass=await call('material.create',{name:'PTGlass',params:{h:0,s:0,l:98,rough:2,metal:0,opac:100,ior:1.5}});
    await call('material.assign',{id:thinPane.hash,material:ptGlass.uid});
    // Camera at +Z looking at -Z, plus strong Infinite Light behind camera at +Z so mirror reflection hits camera!
    await aimCam(thinPane.hash,Math.PI,0,1.1,'solid');
    const camPT=await call('scene.create',{type:'render',params:{realtime:'off',samples:12,environment:'off','resolution x':160,'resolution y':120}});
    await call('scene.select',{ids:[]});
    // 3a. Front-facing thin glass transmits cyan cleanly
    await call('render.export',{kind:'image',download:false});
    const thinFront=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.05),linear:true})).colors);
    // 3b. Flip thin glass 180° (back-facing!) AND tilt 62° oblique (beyond critical angle 41.8° for solid glass!)
    await call('scene.select',{ids:[thinPane.hash]});
    await call('transform.set',{channel:'rotation',axis:1,value:180+62});
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const thinBackOblique=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.02),linear:true})).colors);
    check('Single-sided thin glass transmits cleanly from front AND back at oblique grazing angle without fake TIR',
      thinFront[2]>0.4&&thinFront[2]>thinFront[0]*2.5&&thinBackOblique[2]>0.25&&thinBackOblique[2]>thinBackOblique[0]*2.0,
      {thinFront,thinBackOblique});

    // 3c. Direct-light specular highlight on BOTH smooth 100% transparent solid glass AND thin glass (no backdrop, dark env)
    await call('scene.update',{id:ptBack.hash,visible:false});
    await setRot(thinPane.hash,0,0,0);
    // Put Infinite Light at +Z (rot=[0, 90, 0] rotates local -X -> +Z) shining head-on into the pane -> direct reflection to camera at +Z!
    const specSun=await call('scene.create',{type:'infinite',name:'SpecSun',params:{intensity:350,'angular size':14}});
    await setRot(specSun.hash,0,90,0);
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const thinGlint=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.04),linear:true})).colors);
    // Replace pane with closed solid glass sphere of roughness 4% -> must show bright direct specular highlight!
    await call('scene.update',{id:thinPane.hash,visible:false});
    const ptSphere=await call('scene.create',{type:'sphere',name:'SolidGlassSphere',params:{diameter:120}});
    const glossyGlass=await call('material.create',{name:'GlossyGlass',params:{h:0,s:0,l:98,rough:6,metal:0,opac:100,ior:1.5}});
    await call('material.assign',{id:ptSphere.hash,material:glossyGlass.uid});
    await call('render.export',{kind:'image',download:false});
    const solidGlint=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.01),linear:true})).colors);
    check('100% transparent thin and solid glass reflect crisp direct-light specular highlights in Path Tracer',
      luma(thinGlint)>0.5&&luma(solidGlint)>0.5,{thinGlint,solidGlint});

    // 3d. Imported GLB material (alphaMode: 1) raised to Transparency 95% actually becomes transparent glass in Path Tracer!
    await call('scene.open',{url:'tests/scenes/material-models/BoxTextured.glb'});
    const glbBox=(await call('scene.inspect')).objects.find(n=>n.mesh);
    const glbMat=(await call('scene.inspect')).materials[0];
    assert.equal(glbMat.alphaMode,1);
    await selectMaterial(glbMat.uid);
    await page.locator('#inpOpac').fill('95');await page.locator('#inpOpac').press('Enter');
    await page.locator('#inpRough').fill('2');await page.locator('#inpRough').press('Enter');
    await call('material.texture',{material:glbMat.uid,slot:'baseColor',remove:true});
    const glbBack=await call('scene.create',{type:'cube',name:'GlbMagentaBack',params:{'size x':40,'size y':40,'size z':1}});
    await call('scene.select',{ids:[glbBack.hash]});
    await call('transform.set',{channel:'position',axis:0,value:-20});
    await call('transform.set',{channel:'position',axis:1,value:-20});
    await call('transform.set',{channel:'position',axis:2,value:-3});
    const magEm=await call('material.create',{name:'MagEm',params:{h:300,s:100,l:50,emm:200,rough:100}});
    await call('material.assign',{id:glbBack.hash,material:magEm.uid});
    await aimCam(glbBox.hash,Math.PI,0,1.0,'solid');
    await call('scene.create',{type:'render',params:{realtime:'off',samples:8,environment:'off','resolution x':128,'resolution y':96}});
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const glbTransLin=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.04),linear:true})).colors);
    check('Imported GLB alphaMode=1 material transmits light when Transparency is raised',
      glbTransLin[0]>0.12&&glbTransLin[2]>0.12&&glbTransLin[0]>glbTransLin[1]*4,{glbTransLin});

    // Save visual Path Tracer Smart Glass showcase (solid sphere + thin pane + colored pillars + default env + sun)
    await call('scene.new');
    const floorG=await call('scene.create',{type:'cube',name:'FloorG',params:{'size x':900,'size y':10,'size z':900}});
    await call('scene.select',{ids:[floorG.hash]});await call('transform.set',{channel:'position',axis:0,value:-450});await call('transform.set',{channel:'position',axis:1,value:-65});await call('transform.set',{channel:'position',axis:2,value:-450});
    const floorMat=await call('material.create',{name:'DarkSlate',params:{h:220,s:12,l:24,rough:65}});
    await call('material.assign',{id:floorG.hash,material:floorMat.uid});
    const stripeR=await call('scene.create',{type:'cube',name:'BackRed',params:{'size x':90,'size y':160,'size z':20}});
    await call('scene.select',{ids:[stripeR.hash]});await call('transform.set',{channel:'position',axis:0,value:20});await call('transform.set',{channel:'position',axis:1,value:-55});await call('transform.set',{channel:'position',axis:2,value:-140});
    await call('material.assign',{id:stripeR.hash,material:(await call('material.create',{name:'StripeR',params:{h:5,s:88,l:52,rough:60}})).uid});
    const stripeB=await call('scene.create',{type:'cube',name:'BackBlue',params:{'size x':90,'size y':160,'size z':20}});
    await call('scene.select',{ids:[stripeB.hash]});await call('transform.set',{channel:'position',axis:0,value:-110});await call('transform.set',{channel:'position',axis:1,value:-55});await call('transform.set',{channel:'position',axis:2,value:-140});
    await call('material.assign',{id:stripeB.hash,material:(await call('material.create',{name:'StripeB',params:{h:210,s:88,l:52,rough:60}})).uid});
    const showSphere=await call('scene.create',{type:'sphere',name:'ShowGlassSphere',params:{diameter:110}});
    await call('scene.select',{ids:[showSphere.hash]});await call('transform.set',{channel:'position',axis:0,value:65});
    const showGlassMat=await call('material.create',{name:'CrystalGlass',params:{h:190,s:12,l:97,rough:2,metal:0,opac:100,ior:1.52}});
    await call('material.assign',{id:showSphere.hash,material:showGlassMat.uid});
    const showPane=await call('mesh.create',{name:'ShowThinPane',vertices:[-125,-55,15,-15,-55,15,-15,65,15,-125,65,15],indices:[0,1,2,0,2,3]});
    await call('material.assign',{id:showPane.hash,material:showGlassMat.uid});
    const showSun=await call('scene.create',{type:'infinite',name:'ShowSun',params:{intensity:260,'angular size':8}});
    await setRot(showSun.hash,0,55,-35);
    await aimCam(showSphere.hash,Math.PI-0.14,0.16,0.65,'solid');
    await call('scene.create',{type:'render',params:{realtime:'on',samples:12,environment:'default'}});
    await call('scene.select',{ids:[]});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=8,{},{timeout:35000});
    await page.locator('#frame-engine-canvas').screenshot({path:new URL('./results/optical-glass-pathtracer.png',import.meta.url).pathname.replace(/^\//,'')});

    // 4. Path Tracer Smart SSS: open sheet, thin closed wall vs thick closed solid, local-BLAS isolation, backlit Oak foliage
    await call('scene.new');
    // 4a. Single-sided open sheet (sss = 100%) backlit AND front-lit
    const sssSheet=await call('mesh.create',{name:'LeafSheet',vertices:[-120,-120,0,120,-120,0,120,120,0,-120,120,0],indices:[0,1,2,0,2,3]});
    const sssLeafMat=await call('material.create',{name:'LeafSSS',params:{h:110,s:80,l:52,rough:65,metal:0,opac:0,ior:1.4,sss:100,sssRadius:1}});
    await call('material.assign',{id:sssSheet.hash,material:sssLeafMat.uid});
    // Backlight at -Z (rot=[0, -90, 0] rotates local -X -> -Z), camera at +Z
    const sssSun=await call('scene.create',{type:'infinite',name:'BackSun',params:{intensity:250,'angular size':5}});
    await setRot(sssSun.hash,0,-90,0);
    await aimCam(sssSheet.hash,Math.PI,0,1.15,'solid');
    await call('scene.create',{type:'render',params:{realtime:'off',samples:16,environment:'off','resolution x':128,'resolution y':96}});
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const sheetBacklit=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.05),linear:true})).colors);
    // Flip light to front (+Z, rot=[0, +90, 0]) -> front-lit sheet at sss=100% must stay bright (never turn black!)
    await setRot(sssSun.hash,0,90,0);
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const sheetFrontlit=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.05),linear:true})).colors);
    check('Open single-sided SSS=100% sheet glows strongly when backlit AND stays bright when front-lit',
      sheetBacklit[1]>0.18&&sheetBacklit[1]>sheetBacklit[0]*1.5&&sheetFrontlit[1]>0.18&&sheetFrontlit[1]>sheetFrontlit[0]*1.5,
      {sheetBacklit,sheetFrontlit});

    // 4b. Closed solid thickness sensitivity: thin 1 mm closed cube vs thick 80 mm closed cube (backlit, sssRadius = 3 mm)
    await call('scene.update',{id:sssSheet.hash,visible:false});
    await setRot(sssSun.hash,0,-90,0);
    const thinWall=await call('scene.create',{type:'cube',name:'ThinClosedWall',params:{'size x':220,'size y':220,'size z':1}});
    await call('scene.select',{ids:[thinWall.hash]});await call('transform.set',{channel:'position',axis:0,value:-110});await call('transform.set',{channel:'position',axis:1,value:-110});await call('transform.set',{channel:'position',axis:2,value:-0.5});
    const waxMat=await call('material.create',{name:'WaxSSS',params:{h:18,s:80,l:58,rough:45,metal:0,opac:0,ior:1.4,sss:100,sssRadius:3}});
    await call('material.assign',{id:thinWall.hash,material:waxMat.uid});
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const thinWallBack=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.05),linear:true})).colors);

    await call('scene.update',{id:thinWall.hash,visible:false});
    const thickBlock=await call('scene.create',{type:'cube',name:'ThickClosedBlock',params:{'size x':220,'size y':220,'size z':80}});
    await call('scene.select',{ids:[thickBlock.hash]});await call('transform.set',{channel:'position',axis:0,value:-110});await call('transform.set',{channel:'position',axis:1,value:-110});await call('transform.set',{channel:'position',axis:2,value:-40});
    await call('material.assign',{id:thickBlock.hash,material:waxMat.uid});
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const thickBlockBack=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.05),linear:true})).colors);
    check('Smart SSS transmits strongly through thin 1 mm closed shell and attenuates through thick 80 mm solid',
      thinWallBack[0]>0.2&&thinWallBack[0]>thickBlockBack[0]*4.0,{thinWallBack,thickBlockBack});

    // 4c. Local-BLAS isolation: a bright emissive cube enclosed inside a thick SSS solid MUST NOT leak light!
    await call('scene.delete',{ids:[sssSun.hash]});
    const deepWax=await call('material.create',{name:'DeepWax',params:{h:0,s:0,l:85,rough:50,metal:0,opac:0,ior:1.4,sss:100,sssRadius:25}});
    await call('material.assign',{id:thickBlock.hash,material:deepWax.uid});
    const nestedEm=await call('scene.create',{type:'cube',name:'NestedEmitter',params:{'size x':160,'size y':160,'size z':20}});
    await call('scene.select',{ids:[nestedEm.hash]});await call('transform.set',{channel:'position',axis:0,value:-80});await call('transform.set',{channel:'position',axis:1,value:-80});await call('transform.set',{channel:'position',axis:2,value:-10});
    const brightBlue=await call('material.create',{name:'NestedBlue',params:{h:220,s:100,l:50,emm:500,rough:100}});
    await call('material.assign',{id:nestedEm.hash,material:brightBlue.uid});
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const leakLin=avgLin((await call('render.pixels',{points:gridPts(0.5,0.5,0.05),linear:true})).colors);
    check('Local-BLAS random walk stays strictly inside hit instance without leaking from separate enclosed object',
      luma(leakLin)<0.005,{leakLin});

    // 4d. Backlit procedural Oak foliage (MAT_MASK, sss = 100 default): glows brighter than sss = 0 & stays fast!
    await call('scene.new');
    const oak=await call('scene.create',{type:'tree',name:'BacklitOak'});
    const oakLeafMat=(await call('scene.inspect')).materials.find(m=>m.alphaMode===2);
    check('Procedural Oak foliage defaults to SSS 100 without translucency',
      oakLeafMat&&oakLeafMat.sss===100&&!('translucency' in oakLeafMat),oakLeafMat);
    const treeSun=await call('scene.create',{type:'infinite',name:'TreeBackSun',params:{intensity:260,'angular size':6}});
    await setRot(treeSun.hash,0,-90,-18);
    await aimCam(oak.hash,Math.PI,0.06,1.0,'solid');
    await call('scene.create',{type:'render',params:{realtime:'on',samples:12,environment:'default'}});
    await call('scene.select',{ids:[]});
    await page.waitForFunction(()=>frameEngine.renderState().visible&&frameEngine.renderState().samples>=8,{},{timeout:35000});
    const oakGpuMs=await page.evaluate(()=>frameEngine.renderState().frameGpuMs||0);
    timings.push({name:'Backlit Oak Path Tracer GPU ms',ms:oakGpuMs});
    // Measure backlit crown luminance with SSS=100 vs SSS=0 (env off so only backlight counts!)
    await page.locator('#frame-engine-canvas').screenshot({path:new URL('./results/optical-sss-pathtracer.png',import.meta.url).pathname.replace(/^\//,'')});
    const oakCam=(await call('scene.inspect')).objects.find(n=>n.type==='render');
    await call('scene.update',{id:oakCam.hash,params:{realtime:'off',samples:12,environment:'off','resolution x':160,'resolution y':120}});
    await call('render.export',{kind:'image',download:false});
    const crownPts=[];for(let y=0.22;y<=0.48;y+=0.06)for(let x=0.32;x<=0.68;x+=0.06)crownPts.push([x,y]);
    const oakSssOn=avgLin((await call('render.pixels',{points:crownPts,linear:true})).colors);
    await selectMaterial(oakLeafMat.uid);
    await page.locator('#inpSss').fill('0');await page.locator('#inpSss').press('Enter');
    await call('scene.select',{ids:[]});
    await call('render.export',{kind:'image',download:false});
    const oakSssOff=avgLin((await call('render.pixels',{points:crownPts,linear:true})).colors);
    check('Backlit Oak foliage with Smart SSS=100 glows much brighter than SSS=0 with fast cutout path',
      oakSssOn[1]>oakSssOff[1]*2.0+0.02&&oakGpuMs<120,{oakSssOn,oakSssOff,oakGpuMs});

    await call('scene.new');
    const gpu=await page.evaluate(async()=>{
      await frameEngine.renderer.device.queue.onSubmittedWorkDone();
      return {validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__optUncaptured||[]};
    });
    check('Zero WebGPU validation or uncaptured errors',!gpu.validation&&!gpu.uncaptured.length,gpu);
    check('Zero JavaScript errors',!errors.length,errors);
    return {pass:true,adapter,checks,timings,gpu};
  }catch(e){
    return {pass:false,checks,timings,error:e.stack,errors};
  }finally{
    page.off('pageerror',onPageErr);page.off('console',onConsole);
  }
}

if(process.argv[1]===fileURLToPath(import.meta.url)){
  const session=await launch({headless:true});
  try{
    await ready(session.page);
    const result=await opticalMaterialsChecks(session.page);
    result.indexSHA256=createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex');
    await writeFile(new URL('./results/optical-materials.json',import.meta.url),JSON.stringify(result,null,2));
    console.log(JSON.stringify({pass:result.pass,checks:result.checks.length,timings:result.timings,error:result.error,errors:result.errors,gpu:result.gpu,last:result.checks.at(-1)},null,2));
    process.exitCode=result.pass?0:1;
  }finally{await session.close();}
}
