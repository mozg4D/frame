import {checkPluginTab} from './dock-icon.mjs';
import {ensureMaterialGallery} from './scenes/generate-material-gallery.mjs';
import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {fileURLToPath} from "node:url";
import {readFile, writeFile, mkdir} from "node:fs/promises";
import {createHash} from "node:crypto";
import {box} from "./box-fixture.mjs";

// A camera frame is final output even on the first use of a shader variant.
export async function cameraMaterialChecks(page){
  const checks=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,value)=>{assert.ok(value,name);checks.push({name,pass:true});};
  await call('scene.new');
  await call('scene.create',{type:'render',params:{renderer:'Viewport','resolution x':192,'resolution y':112,samples:1}});
  const {hash:id}=await call('scene.create',{type:'cube'});
  const {uid}=await call('material.create',{name:'Dark polymer',params:{h:220,s:3,l:10,rough:46,bump:35}});
  const capture=async()=>{
    await call('render.export',{kind:'image',download:false});
    return (await call('render.pixels',{points:[[.5,.5],[.53,.49]]})).colors.flat();
  };
  const neutral=await capture();
  await call('material.assign',{id,material:uid});
  const first=await capture();
  check('First camera export uses the assigned dark material',first[0]<.75*neutral[0]);
  assert.deepEqual(first,await capture(),'First and repeated camera colors');
  const base64=await page.evaluate(()=>{
    const c=document.createElement('canvas'),ctx=c.getContext('2d');
    ctx.fillStyle='#ed180f';ctx.fillRect(0,0,c.width,c.height);
    return c.toDataURL().split(',')[1];
  });
  const paint=await call('material.create',{name:'Paint',params:{s:0,l:95}});
  await call('material.texture',{material:paint.uid,slot:'baseColor',base64});
  await call('material.assign',{id,material:paint.uid});
  const mapped=await capture();
  check('First mapped camera frame uses the texture',mapped[0]>mapped[1]+20);
  assert.deepEqual(mapped,await capture(),'First and repeated texture colors');
  check('Camera restores the interactive shader state',await page.evaluate(()=>!frameEngine.renderer.cameraPipelines));
  return {pass:true,checks};
}

// The path tracer must observe the current atlas, including redirected layers.
export async function atlasGrowthChecks(page){
  const result=await page.evaluate(async()=>{
    const call=(name,args={})=>frameAI.call(name,args),gpu=frameEngine.renderer.device;
    const paint=async(id,w,h,color)=>{
      const c=document.createElement('canvas');c.width=w;c.height=h;
      const ctx=c.getContext('2d');ctx.fillStyle=color;ctx.fillRect(0,0,w,h);
      const {uid}=await call('material.create',{name:color,params:{s:0,l:95,bump:15}});
      await call('material.texture',{material:uid,slot:'baseColor',base64:c.toDataURL().split(',')[1]});
      await call('material.assign',{id,material:uid});
      await frameEngine.renderer.materialState.assetsReady;
    };
    const move=(id,value)=>call('transform.set',{ids:[id],coordinates:'world',channel:'position',axis:0,value});
    const sample=async()=>{
      await call('render.export',{kind:'image',download:false});
      return (await call('render.pixels',{points:[[.5,.5]],linear:true})).colors[0];
    };
    await call('scene.new');
    const a=await call('scene.create',{type:'cube'}),b=await call('scene.create',{type:'cube'});
    await move(b.hash,1000);await paint(a.hash,256,32,'#ee0505');
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:a.hash});
    await call('scene.create',{type:'render',params:{renderer:'Path tracer',realtime:'off','resolution x':96,'resolution y':64,samples:12}});
    const before=await sample();
    await paint(b.hash,32,256,'#05ee05');
    const next=await sample();
    await move(a.hash,-1000);await move(b.hash,0);
    const after=await sample(),state=frameEngine.renderer.materialState;
    await gpu.queue.onSubmittedWorkDone();
    return {before,next,after,tiers:state.atlas._tiers.map(t=>[t.width,t.height]),errors:(await call('render.inspect')).errors};
  });
  assert.deepEqual(result.errors,[]);
  assert.ok(result.before[0]>result.before[1]*3&&result.next[0]>result.next[1]*3&&result.after[1]>result.after[0]*3,JSON.stringify(result));
  assert.ok([[256,32],[32,256]].every(([w,h])=>result.tiers.some(([a,b])=>a===w&&b===h)),JSON.stringify(result));
  return {pass:true,checks:[{name:'PT keeps existing colors and samples the new full-resolution layer',pass:true}]};
}

// Material startup
export async function materialStartupChecks(page){
  const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const check=(name,value)=>{assert.ok(value,name);checks.push({name,pass:true});};
  const settle=()=>page.evaluate(async()=>{
    const r=frameEngine.renderer;await frameEngine.draw(true);await r.materialState.assetsReady;
    await Promise.all(r.materialState.pending.values());await frameEngine.draw(true);await r.device.queue.onSubmittedWorkDone();
  });
  const measure=async(name,limit,operation)=>{
    const start=performance.now(),result=await operation();await settle();
    const ms=performance.now()-start;timings.push({name,ms,limit});check(name+' completes within budget',ms<limit);return result;
  };
  await call('scene.new');await call('view.set',{index:0,single:true,shading:'solid'});
  const car=await measure('Stock car material frame',2000,()=>call('scene.create',{type:'car'}));
  const paint=(await call('scene.inspect')).materials.find(m=>/paint/i.test(m.name));
  check('Stock paint uses the colour-only pipeline and a single white texel',await page.evaluate(hash=>{
    const r=frameEngine.renderer,m=frameEngine.scene.meshes.find(m=>m.hashId===hash);
    window.materialStartupProgram=r.materialProgram;
    return !m.materialBindings.mapped&&r.materialState.layers.size===0&&r.materialState.atlas.width===1;
  },car.hash));
  const png=await page.evaluate(()=>{
    const c=document.createElement('canvas');c.width=257;c.height=99;
    const ctx=c.getContext('2d'),data=ctx.createImageData(c.width,c.height);
    for(let i=0;i<data.data.length;i+=4)data.data.set([i%251,(i>>2)%255,117,i%20?255:73],i);
    ctx.putImageData(data,0,0);return c.toDataURL().split(',')[1];
  });
  await page.evaluate(()=>{window.materialTestWorker=window.Worker;window.materialWorkerCalls=0;window.Worker=class extends Worker{
    constructor(url,options){if(options?.name==='Frame material image'){window.materialWorkerCalls++;if(window.materialWorkerUnavailable)throw Error('Worker unavailable');}super(url,options);}
  };});
  try{
    for(const unavailable of [false,true]){
      await page.evaluate(flag=>window.materialWorkerUnavailable=flag,unavailable);
      await call('material.texture',{material:paint.uid,slot:'roughness',base64:png});await settle();
      const result=await page.evaluate(async hash=>{
        const r=frameEngine.renderer,state=r.materialState,d=r.device,mesh=frameEngine.scene.meshes.find(m=>m.hashId===hash);
        const [uid,layer]=[...state.layers][0],asset=frameMaterialState().assets.find(a=>a.uid===uid);
        const image=new Image();image.src=asset.url;await image.decode();
        const w=state.atlas.width,h=state.atlas.height,c=document.createElement('canvas');c.width=w;c.height=h;
        c.getContext('2d',{willReadFrequently:true}).drawImage(image,0,0,w,h);
        const reference=d.createTexture({size:[w,h],format:'rgba8unorm',usage:GPUTextureUsage.RENDER_ATTACHMENT|GPUTextureUsage.COPY_DST|GPUTextureUsage.COPY_SRC});
        const pitch=Math.ceil(w*4/256)*256,size=pitch*h,read=d.createBuffer({size:size*2,usage:GPUBufferUsage.MAP_READ|GPUBufferUsage.COPY_DST});
        try{
          d.queue.copyExternalImageToTexture({source:c},{texture:reference},[w,h]);
          const e=d.createCommandEncoder();
          e.copyTextureToBuffer({texture:reference},{buffer:read,bytesPerRow:pitch},[w,h]);
          e.copyTextureToBuffer({texture:state.atlas,origin:[0,0,layer]},{buffer:read,offset:size,bytesPerRow:pitch},[w,h]);
          d.queue.submit([e.finish()]);await read.mapAsync(GPUMapMode.READ);const bytes=new Uint8Array(read.getMappedRange());
          return {same:bytes.subarray(0,size).every((v,i)=>v===bytes[size+i]),alpha:state.alphaAssets.get(uid),mapped:mesh.materialBindings.mapped,workers:materialWorkerCalls};
        }finally{read.destroy();reference.destroy();}
      },car.hash);
      check((unavailable?'Fallback':'Worker')+' preserves every scaled RGBA texel and detects transparency',result.workers>Number(unavailable)&&result.same&&result.alpha&&result.mapped);
      await call('material.texture',{material:paint.uid,slot:'roughness',remove:true});await settle();
      check('Removing the final map restores colour-only shading',await page.evaluate(h=>!frameEngine.scene.meshes.find(m=>m.hashId===h).materialBindings.mapped,car.hash));
    }
  }finally{await page.evaluate(()=>{window.Worker=window.materialTestWorker;});}
  await call('scene.merge',{url:'tests/scenes/DamagedHelmet/DamagedHelmet.gltf'});await settle();
  check('Merging the helmet keeps both mapped and colour-only draws in the same view',await page.evaluate(h=>{
    const meshes=frameEngine.scene.meshes;return meshes.some(m=>m.hashId===h&&!m.materialBindings.mapped)&&meshes.some(m=>m.hashId!==h&&m.materialBindings?.mapped);
  },car.hash));
  await measure('Helmet material frame',3000,()=>call('scene.open',{url:'tests/scenes/DamagedHelmet/DamagedHelmet.gltf'}));
  check('Opening the helmet reuses the device program and binds all five maps',await page.evaluate(()=>{
    const r=frameEngine.renderer;return r.materialProgram===window.materialStartupProgram&&r.materialState.layers.size===5&&frameEngine.scene.meshes[0].materialBindings.mapped;
  }));
  check('An undecodable glTF image is skipped best-effort while keeping valid geometry and maps',await page.evaluate(async()=>{
    const url=new URL('tests/scenes/DamagedHelmet/DamagedHelmet.gltf',location),doc=await (await fetch(url)).json();
    doc.images[0].uri='data:image/png;base64,eA==';
    await frameEngine.loadFile(new File([JSON.stringify(doc)],'broken.gltf'),{baseURL:url.href});
    await frameEngine.draw(true);await frameEngine.renderer.materialState.assetsReady;
    await Promise.all(frameEngine.renderer.materialState.pending.values());await frameEngine.draw(true);
    return frameEngine.scene.meshes.length===1&&frameEngine.scene.meshes[0].triangleCount===15452&&frameEngine.renderer.materialState.layers.size===4;
  }));
  check('An unopenable glTF leaves the displayed document and its atlas intact',await page.evaluate(async()=>{
    const before=frameEngine.scene,atlas=frameEngine.renderer.materialState.atlas;
    try{await frameEngine.loadFile(new File([JSON.stringify({asset:{version:'2.0'},meshes:[]})],'empty.gltf'));return false;}
    catch{return frameEngine.scene===before&&frameEngine.renderer.materialState.atlas===atlas;}
  }));
  return {pass:true,checks,timings};
}

// Texture slot drag
export async function textureSlotDragBrowserChecks(page){
 const checks=[],timings=[],frames=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),inspect=()=>call('scene.inspect');
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,fn,budgetMs=2000)=>{const at=performance.now(),v=await fn(),ms=performance.now()-at;timings.push({name,ms,budgetMs});check(name+' completed latency',ms<budgetMs,{ms,budgetMs});return v;};
 const material=async uid=>(await inspect()).materials.find(m=>m.uid===uid),select=async uid=>{const s=await inspect(),i=s.materials.findIndex(m=>m.uid===uid);await page.locator('#tabMaterials').click();await page.locator(`[data-material="${i}"] canvas`).click();await page.locator('#tabMaterialMgr').click();},point=async selector=>{const b=await page.locator(selector).boundingBox();if(!b)throw Error('Missing visible drag target '+selector);return {x:b.x+b.width/2,y:b.y+b.height/2};};
 const drag=async(from,to,cancel=false)=>{const a=await point(from),b=await point(to);await page.mouse.move(a.x,a.y);await page.mouse.down();await page.mouse.move(a.x+6,a.y+6,{steps:2});await page.mouse.move(b.x,b.y,{steps:6});if(cancel)await page.keyboard.press('Escape');await page.mouse.up();await inspect();};
 const gpuInstance=async(asset,remember=false)=>page.evaluate(([asset,remember])=>{const state=frameEngine.renderer.materialState;if(!state?.atlas||!state.layers?.has(asset))throw Error('Assigned texture has no native GPU atlas layer');const current={atlas:state.atlas,key:state.assetKey,ticket:state.assetTicket,layers:JSON.stringify([...state.layers].sort()),dimensions:[state.atlas.width,state.atlas.height,state.atlas.depthOrArrayLayers].join('x'),layer:state.layers.get(asset)};if(remember)window.__textureInstanceAtlas=current;const before=window.__textureInstanceAtlas;return {sameAtlas:current.atlas===before.atlas,sameKey:current.key===before.key,sameTicket:current.ticket===before.ticket,sameLayers:current.layers===before.layers,sameDimensions:current.dimensions===before.dimensions,layer:current.layer,expectedLayer:before.layer,dimensions:current.dimensions};},[asset,remember]);
 const checkGPU=async(name,asset)=>{const state=await gpuInstance(asset);check(name+' reuses the same native GPU atlas allocation and layer',state.sameAtlas&&state.sameKey&&state.sameTicket&&state.sameLayers&&state.sameDimensions&&state.layer===state.expectedLayer,state);};
 const transfer=files=>page.evaluateHandle(files=>{const d=new DataTransfer();for(const f of files){const bytes=Uint8Array.from(atob(f.base64),c=>c.charCodeAt(0));d.items.add(new File([bytes],f.name,{type:'image/png'}));}return d;},files);
 const hoverDrop=async(selector,d,drop=false)=>{await page.locator(selector).dispatchEvent('dragover',{dataTransfer:d});if(drop)await page.locator(selector).dispatchEvent('drop',{dataTransfer:d});};
 try{
  await call('render.stop');await call('scene.open',{url:'tests/scenes/material-models/BoxTextured.glb'});const owner=(await inspect()).objects.find(n=>n.mesh),src=await call('material.create',{name:'Texture instance source',params:{rough:47,bump:35,normalY:-1}}),dst=await call('material.create',{name:'Texture instance destination',params:{rough:61,bump:29,normalY:1}});await call('material.assign',{id:owner.hash,material:src.uid});await call('view.set',{index:0,single:true,shading:'solid',mode:'object',focus:owner.hash});
  const base64=await page.evaluate(()=>{const c=document.createElement('canvas');c.width=c.height=4;const x=c.getContext('2d');x.fillStyle='rgb(90,160,220)';x.fillRect(0,0,4,4);return c.toDataURL('image/png').split(',')[1];});await call('material.texture',{material:src.uid,slot:'roughness',base64,channel:'g'});const asset=(await material(src.uid)).roughAsset;
  await select(src.uid);
  const rough=await point('#btnRoughnessTex');
  // External commands are serialized behind active gestures. Rebind the
  // live record in place, as an evaluation update would during a hold.
  const rebind=channel=>page.evaluate(([uid,channel])=>{
    const row=frameMaterialState().library.find(m=>m.uid===uid);
    const before=row.roughAsset;row.roughChannel=channel;return before;
  },[src.uid,channel]);
  await page.mouse.move(rough.x,rough.y);
  await page.mouse.down();
  try {
    check('Texture slot waits for release',await rebind(0)===asset);
  } finally { await page.mouse.up(); }
  const replaced=await material(src.uid);
  check('Pointer release cannot remove a rebound channel',replaced.roughAsset===asset&&replaced.roughChannel===0,replaced);
  const roughButton=page.locator('#btnRoughnessTex');
  await roughButton.focus();await page.keyboard.down('Enter');
  try { await rebind(1); }
  finally { await page.keyboard.up('Enter'); }
  const keyed=await material(src.uid);
  check('Key release cannot remove a rebound channel',keyed.roughAsset===asset&&keyed.roughChannel===1,keyed);
  await gpuInstance(asset,true);
  await measure('Native roughness to metalness instance',()=>drag('#btnRoughnessTex','#btnMetalnessTex'));let m=await material(src.uid);check('Native drop retains source UID and target scalar settings',m.roughAsset===asset&&m.metalAsset===asset&&m.roughChannel===1&&m.metalChannel===0,m);
  await call('edit.history',{action:'undo'});m=await material(src.uid);check('One Undo removes only the new instance',m.roughAsset===asset&&!m.metalAsset,m);await call('edit.history',{action:'redo'});check('Redo restores exact instance identity',(await material(src.uid)).metalAsset===asset);await checkGPU('Initial slot drop / Undo / Redo',asset);
  await select(src.uid);const before=await material(src.uid);await measure('Native Escape cancellation',()=>drag('#btnRoughnessTex','#btnEmissiveTex',true));check('Escape preserves source, destination and settings',JSON.stringify(await material(src.uid))===JSON.stringify(before));for(const key of ['Enter','Space']){await drag('#btnRoughnessTex','#btnEmissiveTex',true);await page.locator('#btnRoughnessTex').focus();await page.keyboard.press(key);await inspect();check(key+' activates slot after a canceled drag',!(await material(src.uid)).roughAsset);await call('edit.history',{action:'undo'});await select(src.uid);}await measure('Native self drop',()=>drag('#btnRoughnessTex','#btnRoughnessTex'));check('Self drop keeps the source texture',(await material(src.uid)).roughAsset===asset);
  const normalBefore=await page.evaluate(()=>frameEngine.renderer.materialState.normalGenerations||0);
  for(const [button,field]of [['#btnLoadTex','colorAsset'],['#btnEmissiveTex','emissionAsset'],['#btnOpacityTex','opacityAsset'],['#btnNormalTex','normalAsset'],['#btnAOTex','aoAsset']]){await measure('Native slot drag '+field,async()=>{await drag('#btnRoughnessTex',button);if(field==='colorAsset')await page.evaluate(()=>frameEngine.renderer.materialState.assetsReady);});m=await material(src.uid);check('Target shares source asset '+field,m[field]===asset&&m.roughAsset===asset,m);if(field==='colorAsset'){const derived=await page.evaluate(asset=>{const s=frameEngine.renderer.materialState;return {layer:s.layers.get('normal:'+asset),generations:s.normalGenerations};},asset);check('First base-color use prepares one shared derived normal',derived.layer>0&&derived.generations===normalBefore+1&&!m.normalAsset,derived);await gpuInstance(asset,true);}else await checkGPU('Existing image instance '+field,asset);}check('Scalar channels and normal convention remain independent',m.opacityChannel===4&&m.roughChannel===1&&m.normalY===-1&&m.bump===35,m);await checkGPU('All slot assignments',asset);
  await call('material.texture',{material:dst.uid,slot:'baseColor',asset});await call('material.texture',{material:dst.uid,slot:'opacity',asset,channel:'a'});check('Cross-material API preserves common asset UID',(await material(dst.uid)).colorAsset===asset&&(await material(dst.uid)).opacityAsset===asset);check('Shared references use the same cached image object',await page.evaluate(([a,b])=>{const s=frameMaterialState(),x=s.library.find(m=>m.uid===a),y=s.library.find(m=>m.uid===b);return x.map===y.map&&y.map===y.opacityMap&&s.assets.filter(a=>a.uid===x.colorAsset).length===1;},[src.uid,dst.uid]));
  const secondOwner=await call('scene.create',{type:'cube',name:'Shared texture second owner'});
  await call('transform.apply',{ids:[secondOwner.hash],size:[200,400,800]});
  await call('material.assign',{id:secondOwner.hash,material:dst.uid});await checkGPU('Cross-material assignment on two rendered owners',asset);await measure('Repeated same-asset native assignments',async()=>{for(let i=0;i<5;i++)await call('material.texture',{material:dst.uid,slot:'baseColor',asset});},2000);await checkGPU('Repeated identical bindings',asset);
  const nativeUV=p=>page.evaluate(({id,p})=>{
    const mesh=frameEngine.scene.meshes.find(m=>m.hashId===id),matrix=new Float32Array(mesh.mappingWords.buffer);
    return [0,1,2].map(i=>matrix[i]*p[0]+matrix[4+i]*p[1]+matrix[8+i]*p[2]+matrix[12+i]);
  },{id:secondOwner.hash,p});
  const pointOnCube=[20,10,5],at40mm=await nativeUV(pointOnCube);
  check('Texture on a pre-scaled object starts at one repeat per metre',at40mm.every(v=>Math.abs(v-.04)<1e-7),at40mm);
  await call('transform.apply',{ids:[secondOwner.hash],size:[400,800,1600]});
  await call('diagnostics.frame',{frames:1});
  const afterScale=await nativeUV(pointOnCube);
  check('Later object scaling carries the texture with the same surface point',afterScale.every((v,i)=>Math.abs(v-at40mm[i])<1e-7),afterScale);
  await call('view.set',{index:1,single:true,mode:'object',shading:'solid',focus:secondOwner.hash,uv:true});
  const projectionOutline=()=>page.locator('.frame-projection-cube:visible').getAttribute('d');
  const boxBefore=await projectionOutline();
  await call('transform.set',{channel:'size',axis:0,value:250});
  await call('diagnostics.frame',{frames:1});
  const boxAfter=await projectionOutline(),uvAfter=await nativeUV(pointOnCube);
  check('The UV cube stretches with the physical repeat',boxBefore!==boxAfter&&Math.abs(uvAfter[0]-.32)<1e-7,{boxBefore,boxAfter,uvAfter});
  await call('edit.history',{action:'undo'});
  await call('diagnostics.frame',{frames:1});check('Undo restores the attached cubic frame',(await nativeUV(pointOnCube)).every((v,i)=>Math.abs(v-afterScale[i])<1e-7));
  await call('edit.history',{action:'redo'});
  await call('view.set',{index:0,uv:false});
  await select(src.uid);await page.locator('#btnRoughnessTex').click();await inspect();m=await material(src.uid);check('Click still removes only its slot, other instances survive',!m.roughAsset&&m.metalAsset===asset&&(await material(dst.uid)).colorAsset===asset,m);await checkGPU('Removing one shared reference',asset);await call('edit.history',{action:'undo'});await checkGPU('Restoring one shared reference with Undo',asset);
  const saved=await measure('Shared texture HASH save',()=>call('scene.export',{includeData:true}),5000);await measure('Shared texture HASH open',()=>call('scene.open',{name:'texture-instances.hash',base64:saved.base64}),5000);check('HASH restores asset identity across materials',(await material(src.uid)).roughAsset===asset&&(await material(dst.uid)).colorAsset===asset);check('HASH reload shares one decoded image',await page.evaluate(([a,b])=>{const s=frameMaterialState(),x=s.library.find(m=>m.uid===a),y=s.library.find(m=>m.uid===b);return x.map===y.map&&y.map===y.opacityMap;},[src.uid,dst.uid]));
  check('HASH Open shows the current filename in the application title',await page.title()==='Frame - texture-instances.hash');
  await page.locator('#tabTextures').click();
  await call('diagnostics.frame',{frames:1});check('HASH retains the edited cubic frame',(await nativeUV(pointOnCube)).every((v,i)=>Math.abs(v-uvAfter[i])<1e-7));
  const shelf=()=>page.evaluate(()=>{const cards=[...document.querySelectorAll('#texGrid .tex-card')],assets=new Set(materials.flatMap(m=>frameMapFields.map(k=>m[k])).filter(Boolean));return {count:cards.length,assets:assets.size,valid:[...assets].every(id=>{const a=frameMaterialAssets.get(id),matches=cards.filter(c=>c.dataset.texture===a.url);return matches.length===1&&matches[0].querySelector('img')===textureImages.get(a.url);})};});
  const restoredShelf=await shelf();check('HASH images appear once in Textures and reuse the decoded material images',restoredShelf.assets>0&&restoredShelf.valid,restoredShelf);
  await page.evaluate(()=>{renderTextures();renderTextures();});check('Repeated Textures rendering adds no duplicate cards',(await shelf()).count===restoredShelf.count);
  await measure('HASH Open refreshes an already visible Textures tab',()=>call('scene.open',{name:'texture-instances.hash',base64:saved.base64}),5000);const visibleShelf=await shelf();check('Visible Textures remains synchronized after HASH replacement',visibleShelf.valid&&visibleShelf.count===restoredShelf.count,visibleShelf);
  await select(src.uid);const originalRough=(await material(src.uid)).rough,originalURL=await page.evaluate(uid=>frameMaterialState().library.find(m=>m.uid===uid).texture,src.uid);await page.locator('#inpRough').fill('23');await page.locator('#inpRough').press('Enter');await inspect();const mergeRoute='**/tests/texture-instance-merge.hash',serveMerge=route=>route.fulfill({status:200,contentType:'application/octet-stream',body:Buffer.from(saved.base64,'base64')});await page.route(mergeRoute,serveMerge);try{await measure('Texture native Merge',()=>call('scene.merge',{url:'tests/texture-instance-merge.hash'}),6000);check('Merge retains the current document title',await page.title()==='Frame - texture-instances.hash');await call('edit.history',{action:'undo'});await call('edit.history',{action:'undo'});check('Undo prior edit after Merge keeps texture URL and source payload',(await material(src.uid)).rough===originalRough&&await page.evaluate(([uid,url])=>{const s=frameMaterialState(),m=s.library.find(m=>m.uid===uid);return m.texture===url&&!!m.map&&s.assets.find(a=>a.uid===m.colorAsset)?.bytes?.length>0;},[src.uid,originalURL]));await call('edit.history',{action:'redo'});await call('edit.history',{action:'redo'});check('Merge Redo retains original shared texture URL',await page.evaluate(([uid,url])=>frameMaterialState().library.find(m=>m.uid===uid).texture===url,[src.uid,originalURL]));}finally{await page.unroute(mergeRoute,serveMerge);}await call('scene.open',{name:'texture-instances.hash',base64:saved.base64});
  await select(src.uid);await measure('Native slot drag opens Textures and adds one card',async()=>{const a=await point('#btnRoughnessTex'),b=await point('#tabTextures');await page.mouse.move(a.x,a.y);await page.mouse.down();await page.mouse.move(b.x,b.y,{steps:8});await page.waitForFunction(()=>document.getElementById('tabTextures').ariaSelected==='true');await page.mouse.up();await inspect();});check('Slot to library retains material instance',(await material(src.uid)).roughAsset===asset);const front=page.locator('#texGrid .tex-card').first(),url=await front.getAttribute('data-texture');check('Slot is first in Textures',url===await page.evaluate(asset=>frameMaterialState().assets.find(a=>a.uid===asset).url,asset));const count=await page.locator('#texGrid .tex-card').count();
  await measure('Library drag opens Material Editor and assigns shared texture',async()=>{const a=await point('#texGrid .tex-card:first-child'),tab=await point('#tabMaterialMgr');await page.mouse.move(a.x,a.y);await page.mouse.down();await page.mouse.move(tab.x,tab.y,{steps:8});await page.waitForFunction(()=>document.getElementById('tabMaterialMgr').ariaSelected==='true');const b=await point('#btnMetalnessTex');await page.mouse.move(b.x,b.y,{steps:5});await page.mouse.up();await inspect();});check('Library assignment keeps existing asset identity',(await material(src.uid)).metalAsset===asset);
  const os=await transfer([{name:'OS-first.png',base64},{name:'OS-second.png',base64}]);try{await hoverDrop('#tabTextures',os);check('OS image hover opens Textures',await page.locator('#tabTextures').getAttribute('aria-selected')==='true');const prior=await material(src.uid);await measure('OS library multi-file drop',async()=>{await hoverDrop('#tabTextures',os,true);await page.waitForFunction(()=>{const cards=[...document.querySelectorAll('#texGrid .tex-card')];return cards[0]?.title==='OS-first.png'&&cards[1]?.title==='OS-second.png'&&cards.slice(0,2).every(c=>c.dataset.pending===undefined);});await inspect();});check('OS library-only drop adds in input order at the beginning',await page.locator('#texGrid .tex-card').count()===count+2);check('Library-only drop does not assign to the active material',JSON.stringify(await material(src.uid))===JSON.stringify(prior));await hoverDrop('#tabMaterialMgr',os);check('OS image hover opens Material Editor',await page.locator('#tabMaterialMgr').getAttribute('aria-selected')==='true');}finally{await os.dispose();}
  // File.arrayBuffer delay is a test-only input fixture, restored after use. Runtime paths remain unchanged.
  await page.evaluate(()=>{window.__textureArrayBuffer=File.prototype.arrayBuffer;window.__textureReadRelease=[];File.prototype.arrayBuffer=function(){if(this.name.startsWith('Slow-'))return new Promise(resolve=>__textureReadRelease.push(()=>resolve(__textureArrayBuffer.call(this))));return __textureArrayBuffer.call(this);};});
  const slow=await transfer([{name:'Slow-A.png',base64},{name:'Slow-B.png',base64}]),latest=await transfer([{name:'Latest.png',base64}]);try{await hoverDrop('#tabTextures',slow,true);await hoverDrop('#tabTextures',latest,true);await page.waitForFunction(()=>document.querySelector('#texGrid .tex-card')?.title==='Latest.png'&&document.querySelector('#texGrid .tex-card').dataset.pending===undefined);await page.evaluate(()=>__textureReadRelease.reverse().forEach(fn=>fn()));await page.waitForFunction(()=>![...document.querySelectorAll('#texGrid .tex-card')].some(c=>c.dataset.pending!==undefined));const names=await page.locator('#texGrid .tex-card').evaluateAll(c=>c.slice(0,3).map(e=>e.title));check('Async import completion cannot reorder batches or their files',JSON.stringify(names)===JSON.stringify(['Latest.png','Slow-A.png','Slow-B.png']),names);}finally{await slow.dispose();await latest.dispose();await page.evaluate(()=>{File.prototype.arrayBuffer=__textureArrayBuffer;delete window.__textureArrayBuffer;delete window.__textureReadRelease;});}
  await select(src.uid);await call('material.texture',{material:src.uid,slot:'emissive',remove:true});await measure('Native empty-slot picker import appears at beginning',async()=>{const choose=page.waitForEvent('filechooser');await page.locator('#btnEmissiveTex').click();await (await choose).setFiles({name:'Picker-first.png',mimeType:'image/png',buffer:Buffer.from(base64,'base64')});await page.waitForFunction(()=>document.querySelector('#texGrid .tex-card')?.title==='Picker-first.png'&&document.querySelector('#texGrid .tex-card').dataset.pending===undefined);await inspect();});check('Picker import populated requested emissive slot',!!(await material(src.uid)).emissionAsset);
  const frame=await measure('Shared texture native frame samples',()=>call('diagnostics.frame',{frames:8}),4000);frames.push(frame);check('Shared texture CPU/GPU frame budgets',frame.timestampQueries&&frame.frames.every(f=>f.cpuMs<50&&f.gpuMs<100),frame);check('No stale drag ghost after all paths',await page.locator('#dragInfo').count()===0);const shelfURL=await page.locator('#texGrid .tex-card').first().getAttribute('data-texture'),shelfCount=await page.locator('#texGrid .tex-card').count();await call('scene.new');await page.locator('#tabTextures').click();check('New retains shelf card, embedded URL and image',await page.locator('#texGrid .tex-card').count()===shelfCount&&await page.evaluate(async url=>(await fetch(url)).ok,shelfURL));await measure('Shelf texture assigns after New',async()=>{const a=await point('#texGrid .tex-card:first-child'),tab=await point('#tabMaterialMgr');await page.mouse.move(a.x,a.y);await page.mouse.down();await page.mouse.move(tab.x,tab.y,{steps:6});await page.waitForFunction(()=>document.getElementById('tabMaterialMgr').ariaSelected==='true');const b=await point('#btnLoadTex');await page.mouse.move(b.x,b.y,{steps:4});await page.mouse.up();await inspect();});check('New scene receives embedded shelf payload without broken path',await page.evaluate(url=>{const s=frameMaterialState(),m=s.library.find(m=>m.texture===url);return !!m&&!!m.map&&s.assets.find(a=>a.uid===m.colorAsset)?.bytes?.length>0;},shelfURL));
  await call('edit.history',{action:'undo'});
  check('Undo removes the assignment and leaves its image in Textures',await page.evaluate(url=>
    !materials.some(m=>m.texture===url)&&[...document.querySelectorAll('#texGrid .tex-card')].some(c=>c.dataset.texture===url),shelfURL));
  await call('scene.new');
  const cube=await call('scene.create',{type:'cube'}),green=await call('material.create',{name:'Green ordered',params:{h:120,s:100,l:50}});
  await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:cube.hash});
  const {screen}=await call('view.project',{id:cube.hash,point:[10,10,10]}),image=await transfer([{name:'ordered-drop.png',base64}]);
  try{
   const originalOwner=await page.evaluate(async({data,screen})=>{
    const original=frameEngine.materialDropTarget;
    const hold=new Promise(resolve=>{window.__releaseTexturePick=resolve;});
    let found,failed;const picked=new Promise((resolve,reject)=>{found=resolve;failed=reject;});
    const deadline=setTimeout(()=>failed(Error('The viewport drop did not resolve its native pick')),3000);
    frameEngine.materialDropTarget=async(...args)=>{try{const hit=await original(...args);found(hit);await hold;return hit;}catch(error){failed(error);throw error;}};
    try{
     document.getElementById('frame-engine-canvas').dispatchEvent(new DragEvent('drop',{clientX:screen[0],clientY:screen[1],dataTransfer:data,bubbles:true,cancelable:true}));
     return await picked;
    }finally{clearTimeout(deadline);frameEngine.materialDropTarget=original;}
   },{data:image,screen});
   check('The delayed native texture drop picked the cube',originalOwner===cube.hash,originalOwner);
   const assignment=call('material.assign',{id:cube.hash,material:green.uid});
   // Give a later command the opportunity to finish while the original GPU pick is held.
   await Promise.race([assignment,page.waitForTimeout(300)]);
   await page.evaluate(()=>__releaseTexturePick());await assignment;
   await page.waitForFunction(()=>materials.some(m=>m.texture===document.querySelector('#texGrid .tex-card[title="ordered-drop.png"]')?.dataset.texture));
   const bound=async()=>{const state=await inspect(),tag=state.objects.find(n=>n.hash===cube.hash).tags.find(t=>t.kind==='material');return state.materials[tag?.material];};
   check('A later material assignment survives an earlier asynchronous image drop',(await bound())?.uid===green.uid);
   await call('edit.history',{action:'undo'});const dropped=await bound();check('One Undo restores the dropped image',!!dropped?.colorAsset&&dropped.uid!==green.uid,dropped);
   await call('edit.history',{action:'redo'});check('Redo restores the later material',(await bound())?.uid===green.uid);
  }finally{await page.evaluate(()=>{window.__releaseTexturePick?.();delete window.__releaseTexturePick;});await image.dispose();}
  await call('scene.new');return {pass:true,checks,timings,frames};
 }catch(error){return {pass:false,checks,timings,frames,error:error.stack};}finally{await page.evaluate(()=>{delete window.__textureInstanceAtlas;}).catch(()=>{});}
}

// Material editor
const {materialModels, materialEditorChecks} = (() => {
  const materialModels=['Avocado','BoomBox','DamagedHelmet','Duck','Lantern','WaterBottle','BarramundiFish','AntiqueCamera','BoxTextured','MetalRoughSpheres','AlphaBlendModeTest','NormalTangentMirrorTest'];
async function materialEditorChecks(page){
 const checks=[],timings=[],frames=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const t=performance.now(),v=await fn(),ms=performance.now()-t;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return v;},inspect=()=>call('scene.inspect');
 const selectMaterial=async uid=>{const s=await inspect(),i=s.materials.findIndex(m=>m.uid===uid);await page.locator('#tabMaterials').click();await page.locator(`[data-material="${i}"] canvas`).click();await page.locator('#tabMaterialMgr').click();};
 const image=rgba=>page.evaluate(rgba=>{const c=document.createElement('canvas');c.width=c.height=2;const x=c.getContext('2d');x.fillStyle=`rgba(${rgba[0]},${rgba[1]},${rgba[2]},${rgba[3]/255})`;x.fillRect(0,0,2,2);return c.toDataURL().split(',')[1];},rgba);
 const renderDone=()=>call('render.export',{kind:'image',download:false});
 try{
  for(const name of materialModels){const bytes=await readFile(new URL(`./scenes/material-models/${name}.glb`,import.meta.url)),doc=JSON.parse(bytes.subarray(20,20+bytes.readUInt32LE(12)).toString());await measure(name+' import',8000,()=>call('scene.open',{url:`tests/scenes/material-models/${name}.glb`}));const state=await inspect();check(name+' material count',state.materials.length===doc.materials.length,{actual:state.materials.length,expected:doc.materials.length});
   for(const [i,source]of doc.materials.entries()){const m=state.materials[i],p=source.pbrMetallicRoughness||{};check(name+' factors '+i,Math.abs(m.rough-(p.roughnessFactor??1)*100)<1e-7&&Math.abs(m.metal-(p.metallicFactor??1)*100)<1e-7&&Math.abs(m.bump-(source.normalTexture?.scale??1)*100)<1e-7,m);check(name+' image bindings '+i,!!m.colorAsset===!!p.baseColorTexture&&!!m.roughAsset===!!p.metallicRoughnessTexture&&!!m.metalAsset===!!p.metallicRoughnessTexture&&!!m.normalAsset===!!source.normalTexture&&!!m.aoAsset===!!source.occlusionTexture&&!!m.opacityAsset===!!(p.baseColorTexture&&['BLEND','MASK'].includes(source.alphaMode)),m);
    await measure(name+' editor '+i,1500,()=>selectMaterial(m.uid));const ui=await page.evaluate(()=>{const ids=['btnEmissiveTex','btnRoughnessTex','btnMetalnessTex','btnOpacityTex','btnNormalTex','btnAOTex'];return {normal:!!document.querySelector('#inpBump').getClientRects().length,strength:Number(document.querySelector('#inpBump').value),rough:Number(document.querySelector('#inpRough').value),metal:Number(document.querySelector('#inpMetal').value),slots:ids.map(id=>{const el=document.getElementById(id),a=el.getBoundingClientRect(),b=el.nextElementSibling.getBoundingClientRect();return {id,asset:el.dataset.asset||null,channel:el.dataset.channel,visible:!!el.getClientRects().length,left:a.right<=b.left+1};})};});
    check(name+' editor values '+i,ui.normal&&(!m.normalAsset||Math.abs(ui.strength-m.bump)<.11)&&Math.abs(ui.rough-m.rough)<.11&&Math.abs(ui.metal-m.metal)<.11,ui);check(name+' texture buttons left of labels '+i,ui.slots.filter(s=>s.visible).every(s=>s.left)&&ui.slots[1].asset===m.roughAsset&&ui.slots[2].asset===m.metalAsset&&ui.slots[4].asset===m.normalAsset,ui);
    if(m.roughAsset)check(name+' packed MR channels '+i,m.roughAsset===m.metalAsset&&ui.slots[1].channel==='G'&&ui.slots[2].channel==='B',ui.slots);
   }
   if(['DamagedHelmet','AlphaBlendModeTest','NormalTangentMirrorTest'].includes(name)){await call('view.set',{index:0,single:true,shading:'solid',mode:'object',focus:state.objects.find(n=>!n.parent).hash});frames.push({name,...await measure(name+' frame samples',4000,()=>call('diagnostics.frame',{frames:4}))});}
  }
  await call('scene.open',{url:'tests/scenes/material-models/BoxTextured.glb'});let state=await inspect();const owner=state.objects.find(n=>n.mesh),created=await call('material.create',{name:'Channel checks',params:{h:0,s:0,l:80,rough:50,metal:0}});await call('material.assign',{id:owner.hash,material:created.uid});const uid=created.uid;await call('view.set',{index:0,single:true,shading:'solid',mode:'object',focus:owner.hash});await call('scene.select',{ids:[]});await selectMaterial(uid);
  const b=await page.locator('#inpRough').boundingBox();await page.mouse.move(b.x+8,b.y+8);await page.mouse.down();await page.mouse.move(b.x+20,b.y-4);await page.mouse.up();state=await inspect();const rough=state.materials.find(m=>m.uid===uid).rough;check('Material diagonal scrubbing uses unit steps',rough>50&&rough<=54&&Number.isInteger(rough),rough);
  const alpha=await image([180,90,30,128]);await measure('Embedded alpha image drop',2000,async()=>{const transfer=await page.evaluateHandle(b64=>{const d=new DataTransfer(),bytes=Uint8Array.from(atob(b64),c=>c.charCodeAt(0));d.items.add(new File([bytes],'base-alpha.png',{type:'image/png'}));return d;},alpha);await page.locator('#btnLoadTex').dispatchEvent('drop',{dataTransfer:transfer});await page.waitForFunction(uid=>{const m=frameMaterialState().library.find(m=>m.uid===uid);return m?.colorAsset&&m.opacityAsset===m.colorAsset&&m.opacityChannel===3;},uid);await inspect();await transfer.dispose();});state=await inspect();let m=state.materials.find(m=>m.uid===uid);check('Embedded alpha appears as shared opacity texture',m.opacityAsset===m.colorAsset&&await page.locator('#btnOpacityTex').getAttribute('data-channel')==='A',m);
  const orm=await image([64,128,220,255]);await measure('Packed ORM assignment',2000,()=>call('material.texture',{material:uid,slot:'roughness',base64:orm,packed:true}));m=(await inspect()).materials.find(m=>m.uid===uid);check('ORM uses one asset with R/G/B selectors',m.roughAsset===m.metalAsset&&m.metalAsset===m.aoAsset&&m.roughChannel===1&&m.metalChannel===2&&m.aoChannel===0,m);
  const normal=await image([230,128,210,255]);await measure('Normal map assignment',2000,()=>call('material.texture',{material:uid,slot:'normal',base64:normal}));await selectMaterial(uid);check('Normal number remains available with an explicit normal image',await page.locator('#inpBump').isVisible()&&await page.locator('#btnAOTex').isVisible());
  const layout=await page.locator('#matEditorContent').evaluate(el=>{const r=e=>e.getBoundingClientRect(),pal=document.getElementById('mePal'),pr=r(pal),params=el.querySelector('.me-params'),preview=r(document.getElementById('matPreview')),base=r(document.getElementById('btnLoadTex')),beside=[...params.children].filter(x=>x.getClientRects().length&&r(x).top<pr.bottom);return {client:el.clientWidth,scroll:el.scrollWidth,palette:pr.right<=r(el).right-3,paletteGap:Math.min(...beside.map(x=>pr.left-r(x).right)),swatch:[r(pal.firstElementChild).width,r(pal.firstElementChild).height],inputs:[...params.querySelectorAll('input')].filter(x=>!x.hidden).map(x=>r(x).width),offsets:[...params.querySelectorAll('.me-tex-btn')].filter(x=>!x.hidden).map(x=>r(x.nextElementSibling).top-r(x).top),baseBottom:preview.bottom-base.bottom,transparencyLabel:document.getElementById('btnOpacityTex').nextElementSibling.textContent.trim(),hasTranslucency:!!document.getElementById('inpTranslucency')};});check('Palette and material inputs fit the sidebar',layout.scroll===layout.client&&layout.palette&&layout.paletteGap>=0&&layout.swatch[0]===15&&layout.swatch[1]===16&&layout.inputs.every(x=>x===48)&&layout.transparencyLabel==='Transparency'&&!layout.hasTranslucency,layout);check('Only parameter texture buttons move up one pixel',layout.offsets.every(x=>x===1)&&layout.baseBottom===0,layout);await page.locator('#matEditorContent').screenshot({path:new URL('./results/material-editor-layout.png',import.meta.url).pathname.replace(/^\//,'')});
  for(const [slot,buttonID,field]of [['baseColor','btnLoadTex','colorAsset'],['emissive','btnEmissiveTex','emissionAsset'],['roughness','btnRoughnessTex','roughAsset'],['metalness','btnMetalnessTex','metalAsset'],['opacity','btnOpacityTex','opacityAsset'],['normal','btnNormalTex','normalAsset'],['ao','btnAOTex','aoAsset']]){
   if(!(await inspect()).materials.find(x=>x.uid===uid)[field])await call('material.texture',{material:uid,slot,base64:alpha});await selectMaterial(uid);const button=page.locator('#'+buttonID),before=(await inspect()).materials.find(x=>x.uid===uid);check(slot+' loaded texture shows a remove cross',(await button.getAttribute('aria-label')).startsWith('Remove ')&&await button.evaluate(e=>{const c=getComputedStyle(e,'::before');return c.backgroundImage.includes('data:image/svg+xml')&&c.backgroundColor==='rgba(0, 0, 0, 0)'&&parseFloat(c.width)>e.clientWidth/2&&parseFloat(c.height)>e.clientHeight/2}));let opened=0;const unexpected=chooser=>{opened++;chooser.setFiles([]);};page.on('filechooser',unexpected);await measure(slot+' click removes texture',1500,async()=>{await button.click();await inspect();});page.off('filechooser',unexpected);let after=(await inspect()).materials.find(x=>x.uid===uid);check(slot+' removal clears only its map and updates the slot',!after[field]&&opened===0&&!await button.getAttribute('data-asset')&&(await button.getAttribute('aria-label')).startsWith('Load '),after);check(slot+' removal preserves other packed texture slots',['colorAsset','opacityAsset','emissionAsset','roughAsset','metalAsset','normalAsset','aoAsset'].filter(k=>k!==field&&!(slot==='baseColor'&&k==='opacityAsset')).every(k=>after[k]===before[k]),{before,after});if(slot==='baseColor')check('Removing base image also clears its linked alpha',!after.opacityAsset);if(slot==='opacity')check('Removing linked alpha disables integrated base alpha',after.alphaMode===1);if(slot==='opacity'){const out=await measure('Removed alpha GLB export',4000,()=>call('scene.export',{format:'glb',includeData:true})),bytes=Buffer.from(out.base64,'base64'),doc=JSON.parse(bytes.subarray(20,20+bytes.readUInt32LE(12)).toString());check('GLB preserves removed alpha as opaque',doc.materials.find(m=>m.name===after.name).alphaMode==='OPAQUE');}
   await measure(slot+' empty slot opens load and accepts another image',2000,async()=>{const pending=page.waitForEvent('filechooser');await button.click();const chooser=await pending;await chooser.setFiles({name:'replacement.png',mimeType:'image/png',buffer:Buffer.from(alpha,'base64')});await page.waitForFunction(([uid,field])=>!!frameMaterialState().library.find(m=>m.uid===uid)?.[field],[uid,field]);await inspect();});check(slot+' replacement updates cross and preview',!!await button.getAttribute('data-asset')&&(await button.getAttribute('aria-label')).startsWith('Remove '));await call('edit.history',{action:'undo'});await call('edit.history',{action:'undo'});after=(await inspect()).materials.find(x=>x.uid===uid);check(slot+' remove and reload preserve Undo',after[field]===before[field]&&after.opacityAsset===before.opacityAsset&&after.alphaMode===before.alphaMode,{before,after});await selectMaterial(uid);
  }
  await page.locator('.ob-tag.uv').first().click();await page.mouse.move(200,100);await measure('UV tag removal updates AO availability',1500,()=>page.keyboard.press('Delete'));check('AO hides immediately when its UV tag is removed',!await page.locator('#btnAOTex').isVisible());await call('edit.history',{action:'undo'});await selectMaterial(uid);check('Undo restores UV-dependent AO slot',await page.locator('#btnAOTex').isVisible());
  const saved=await measure('Channel HASH save',3000,()=>call('scene.export',{includeData:true}));await measure('Channel HASH load',3000,()=>call('scene.open',{name:'channels.hash',base64:saved.base64}));m=(await inspect()).materials.find(m=>m.uid===uid);check('HASH preserves maps, packed channels and linked alpha',m.normalAsset&&m.roughAsset===m.metalAsset&&m.aoAsset===m.roughAsset&&m.opacityAsset===m.colorAsset&&m.opacityChannel===3,m);
  const exported=await measure('Channel GLB export',4000,()=>call('scene.export',{format:'glb',includeData:true}));await measure('Channel GLB import',4000,()=>call('scene.open',{name:'channels.glb',base64:exported.base64}));state=await inspect();check('GLB round trip preserves normal AO MR and alpha bindings',state.materials.some(m=>m.normalAsset&&m.aoAsset&&m.roughAsset&&m.metalAsset&&m.opacityAsset),state.materials);
  m=state.materials.find(m=>m.name==='Channel checks');const renderCamera=await call('scene.create',{type:'render',params:{samples:2,realtime:'on'}});let output=await measure('Textured Camera image',18000,renderDone),r=await call('render.inspect');check('Camera output uses the imported material',output.bytes>0&&r.hasImage&&!r.errors?.length,{output,r});
  output=await measure('Export after material edit',15000,async()=>{await call('material.texture',{material:m.uid,slot:'normal',remove:true});return renderDone();});r=await call('render.inspect');check('Camera export finishes after the material edit',output.bytes>0&&r.hasImage&&!r.errors?.length,{output,r});await call('render.stop');await call('scene.update',{id:renderCamera.hash,params:{realtime:'off'}});await selectMaterial(m.uid);check('Normal field controls color-derived OpenGL relief after map removal',await page.locator('#inpBump').isVisible()&&await page.locator('#btnNormalY').isDisabled()&&await page.locator('#inpHeight').count()===0);
  // Near-opaque blending must approach the opaque image continuously.
  for(const slot of ['baseColor','opacity','roughness','metalness','ao'])await call('material.texture',{material:m.uid,slot,remove:true});await selectMaterial(m.uid);await call('scene.select',{ids:[]});const view=await page.locator('#frame-engine-canvas').boundingBox(),points=[[view.x+view.width*.5,view.y+view.height*.5],[view.x+view.width*.47,view.y+view.height*.5]],opacityPixels=[];
  for(const value of [0,.01,.1,50])opacityPixels.push(await measure('Viewport transmission '+value,1500,async()=>{await page.locator('#inpOpac').fill(String(value));await page.locator('#inpOpac').press('Enter');await inspect();await call('diagnostics.frame',{frames:3});return (await call('diagnostics.pixels',{points})).colors;}));
  check('Almost zero transmission matches opaque viewport color',opacityPixels.slice(1,3).every(colors=>colors.every((c,i)=>c.slice(0,3).every((v,k)=>Math.abs(v-opacityPixels[0][i][k])<=2))),opacityPixels);
  check('Opacity edits affect the assigned surface',opacityPixels[3].some((c,i)=>c.slice(0,3).some((v,k)=>Math.abs(v-opacityPixels[0][i][k])>8)),opacityPixels);
  await page.locator('#inpOpac').fill('0');await page.locator('#inpOpac').press('Enter');const transparent=await image([255,0,0,0]);await call('material.texture',{material:m.uid,slot:'baseColor',base64:transparent});await call('scene.update',{id:renderCamera.hash,params:{realtime:'on'}});await measure('Camera embedded-alpha coverage',15000,renderDone);const through=await call('render.pixels',{points:[[.5,.5],[.47,.5]]}),visibleMesh=(await inspect()).objects.find(n=>n.mesh);await call('scene.update',{id:visibleMesh.hash,visible:false});await measure('Camera hidden object reference',15000,renderDone);const hidden=await call('render.pixels',{points:[[.5,.5],[.47,.5]]});check('Zero alpha matches the hidden object reference',through.colors.every((c,i)=>c.slice(0,3).every((v,k)=>Math.abs(v-hidden.colors[i][k])<=.0001)),{through,hidden});await call('render.stop');await call('scene.update',{id:renderCamera.hash,params:{realtime:'off'}});await call('scene.update',{id:visibleMesh.hash,visible:true});
  // Opacity and material deletion use their actual pointer/input paths.
  await page.locator('#tabMaterials').click();const i=(await inspect()).materials.findIndex(x=>x.uid===m.uid);await page.locator(`[data-material="${i}"] canvas`).click();const card=await page.locator(`[data-material="${i}"] canvas`).boundingBox();await page.mouse.move(card.x+10,card.y+10);await measure('Material Delete under library pointer',1500,()=>page.keyboard.press('Delete'));check('Delete removes hovered-library selected material',!(await inspect()).materials.some(x=>x.uid===m.uid));await call('edit.history',{action:'undo'});check('Material deletion is undoable',(await inspect()).materials.some(x=>x.uid===m.uid));
  await call('scene.open',{url:'tests/scenes/material-models/BoxTextured.glb'});state=await inspect();const firstUID=state.materials[0].uid;await page.locator('#tabMaterials').click();await page.locator('[data-material="0"] canvas').click();const firstCard=await page.locator('[data-material="0"] canvas').boundingBox();await page.mouse.move(firstCard.x+5,firstCard.y+5);await measure('Delete first imported library material',1500,()=>page.keyboard.press('Backspace'));check('First imported material can be deleted and library stays usable',!(await inspect()).materials.some(x=>x.uid===firstUID)&&(await inspect()).materials.length>0);await call('edit.history',{action:'undo'});check('First material deletion restores its bindings on Undo',(await inspect()).materials.some(x=>x.uid===firstUID));
  return {pass:true,checks,timings,frames,models:materialModels};
 }catch(e){return {pass:false,checks,timings,frames,error:e.stack};}
}
  return {materialModels, materialEditorChecks};
})();
export {materialModels, materialEditorChecks};

// Material interaction
export async function materialInteractionChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),state=()=>call('scene.inspect'),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,budget,fn)=>{const t=performance.now(),r=await fn(),ms=performance.now()-t;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});return r;};
 const clear=async()=>{await page.keyboard.press('Escape');await call('render.stop');const s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(o=>!o.parent).map(o=>o.hash)});},project=async(point,id)=>(await call('view.project',{point,...id?{id}:{}})).screen;
 const image=rgb=>page.evaluate(rgb=>{const c=document.createElement('canvas');c.width=c.height=4;const x=c.getContext('2d');x.fillStyle='rgb('+rgb.join(',')+')';x.fillRect(0,0,4,4);return c.toDataURL().split(',')[1];},rgb);
 const drop=async(selector,at,base64)=>{await page.locator(selector).evaluate((target,{at,base64})=>{const dt=new DataTransfer();dt.items.add(new File([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))],'folder-image.png',{type:'image/png'}));target.dispatchEvent(new DragEvent('drop',{bubbles:true,cancelable:true,dataTransfer:dt,clientX:at[0],clientY:at[1]}));},{at,base64});};
 const selectMaterial=async uid=>{const i=(await state()).materials.findIndex(m=>m.uid===uid);await page.locator('#tabMaterials').click();await page.locator('[data-material="'+i+'"] canvas').click();await page.locator('#tabMaterialMgr').click();};
 try{
  await clear();let n=await call('mesh.create',{...box(100,100,100)});await call('view.set',{index:0,single:true,mode:'vertex',shading:'solid',focus:n.hash});
  await measure('Cold component shader warmup',2000,()=>page.evaluate(()=>frameEngine.renderer.editWarmup));check('Topology shaders are ready before the first drag',await page.evaluate(()=>frameEngine.renderer.editWarmupMs>0&&frameEngine.renderer.paged.pipelines.has('GPU topology operation:faces')));
  for(const mode of ['vertex','edge','polygon'])for(const modifier of ['Control','Shift']){
   await clear();n=await call('mesh.create',{vertices:[-40,-40,0,40,-40,0,40,40,0,-40,40,0],indices:[0,1,2,0,2,3]});await call('view.set',{index:2,single:true,mode,focus:n.hash,shading:'solid-wire',snap:false,quantize:false});await call('scene.select',{ids:[n.hash],mode,...mode==='vertex'?{components:[0,1,2]}:{}});
   if(mode!=='vertex'){const at=await project(mode==='edge'?[0,-40,0]:[20,-20,0],n.hash);await call('selection.pick',{x:at[0],y:at[1]});}
   const before=await call('diagnostics.mesh',{id:n.hash,geometry:true});await call('diagnostics.frame',{frames:1});const at=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move1')?.suggested);check(mode+' has a native move handle',at);
   await measure('First '+modifier+' '+mode+' drag',650,async()=>{await page.keyboard.down(modifier);try{await page.mouse.move(...at);await page.mouse.down();await page.mouse.move(at[0]+24,at[1]-29,{steps:4});await page.mouse.up();await state();}finally{await page.keyboard.up(modifier);}});
   const after=await call('diagnostics.mesh',{id:n.hash,geometry:true});check(modifier+' '+mode+' adds native topology',after.triangles>before.triangles,{before,after});await call('edit.history',{action:'undo'});check(modifier+' '+mode+' Undo restores exact source',(await call('diagnostics.mesh',{id:n.hash,geometry:true})).positionsSHA256===before.positionsSHA256);await call('edit.history',{action:'redo'});check(modifier+' '+mode+' Redo restores topology',(await call('diagnostics.mesh',{id:n.hash})).triangles===after.triangles);
  }
  await clear();n=await call('mesh.create',{...box(100,100,100)});await call('view.set',{index:0,mode:'object',shading:'solid',focus:n.hash});await call('scene.select',{ids:[n.hash]});
  const visibility=page.locator('#row-'+n.id+' [data-action="visible"]'),r=await visibility.boundingBox();await page.mouse.move(r.x+r.width/2,r.y+r.height/2);await page.mouse.down();
  await call('diagnostics.frame',{frames:2});
  check('Visibility press keeps the selected owner visible',await page.evaluate(h=>frameEngine.scene.meshes.find(m=>m.hashId===h).frameVisible!==false,n.hash));
  await measure('Visibility release publication',200,async()=>{
    await page.mouse.up();
    await page.waitForFunction(h=>frameEngine.scene.meshes.find(m=>m.hashId===h)?.frameVisible===false,n.hash);
  });
  await state();await call('edit.history',{action:'undo'});check('Visibility paint remains one Undo',(await state()).objects.find(o=>o.hash===n.hash).visible);await call('edit.history',{action:'redo'});check('Visibility paint Redo hides owner',!(await state()).objects.find(o=>o.hash===n.hash).visible);await call('edit.history',{action:'undo'});
  const red=await image([240,20,10]),center=await project([0,50,0],n.hash),beforeObjects=(await state()).objects.length;
  await measure('Native folder image drop on viewport',1800,async()=>{await drop('#frame-engine-canvas',center,red);await page.waitForFunction(h=>nodes.find(n=>n.nativeHash===h)?.tags.some(t=>t.kind==='material'),n.hash);await state();});let s=await state(),tag=s.objects.find(o=>o.hash===n.hash).tags.find(t=>t.kind==='material');check('Viewport drop assigns a texture without changing objects or selection',s.objects.length===beforeObjects&&s.selection.objects.includes(n.hash)&&!!s.materials[tag.material]?.colorAsset,s.selection);
  await call('edit.history',{action:'undo'});check('File texture assignment supports Undo',!(await state()).objects.find(o=>o.hash===n.hash).tags.some(t=>t.kind==='material'));await call('edit.history',{action:'redo'});
  const tagsBefore=JSON.stringify((await state()).objects.find(o=>o.hash===n.hash).tags);await drop('#frame-engine-canvas',[25,25],red);await page.waitForTimeout(80);await state();check('Empty viewport image drop leaves object materials unchanged',JSON.stringify((await state()).objects.find(o=>o.hash===n.hash).tags)===tagsBefore);
  await call('view.set',{index:1,single:false});const top=await project([0,100,0],n.hash);await call('view.set',{index:0});await measure('Image drop into inactive Top',1500,async()=>{await drop('.view[data-view="1"]',top,red);await page.waitForTimeout(40);await state();});check('Inactive view image drop activates Top',(await state()).view.index===1);
  await call('view.set',{single:true,index:0,shading:'wireframe'});const mat=await call('material.create',{name:'Wire green',params:{h:120,s:100,l:50,rough:100}});await call('material.assign',{id:n.hash,material:mat.uid});await call('scene.select',{ids:[]});await page.waitForFunction(()=>!!frameEngine.renderer.wireRaster?.pixels);await call('diagnostics.frame',{frames:3});const edgePoints=[];for(let axis=0;axis<3;axis++)for(const a of [-50,50])for(const b of [-50,50]){const p=[0,50,0],other=[0,1,2].filter(k=>k!==axis);p[other[0]]+=a;p[other[1]]+=b;const at=await project(p,n.hash);for(const d of [[0,0],[1,0],[-1,0],[0,1],[0,-1]])edgePoints.push([at[0]+d[0],at[1]+d[1]]);}const colors=(await call('diagnostics.pixels',{points:edgePoints})).colors,wire=await page.evaluate(()=>{const w=frameEngine.renderer.wireRaster;return {bytes:w.pixels.size,width:w.width,height:w.height};});
  const expectedWireLuma=await page.evaluate(()=>255*(frameOrthoMajorGrid+.09));
  const mutedGreen=colors.some(([r,g,b])=>{const chroma=g-Math.min(r,b);return Math.abs(r-b)<=2&&chroma>=32&&chroma<=40&&Math.abs(.2126*r+.7152*g+.0722*b-expectedWireLuma)<=3;});
  check('Wireframe displays muted material green without extra pixel storage',mutedGreen&&wire.bytes===wire.width*wire.height*4,{wire,colors,expectedWireLuma});
  const native=await call('diagnostics.frame',{frames:12});check('Colored wire native CPU/GPU frames stay bounded',native.timestampQueries&&native.frames.every(f=>f.cpuMs<50&&f.gpuMs<30),native);timings.push({name:'Colored wire native frames',...native});
  await call('view.set',{shading:'solid'});const normal=await image([128,230,204]),inverse=await image([128,25,204]);await call('material.texture',{material:mat.uid,slot:'normal',base64:normal});await selectMaterial(mat.uid);check('Normal convention starts at OpenGL',await page.locator('#btnNormalY').textContent()==='+Y');await measure('Normal convention UI toggle',500,async()=>{await page.locator('#btnNormalY').click();await state();});check('One button switches to DirectX',(await state()).materials.find(m=>m.uid===mat.uid).normalY===-1&&await page.locator('#btnNormalY').textContent()==='−Y');await call('edit.history',{action:'undo'});check('Convention toggle supports Undo',(await state()).materials.find(m=>m.uid===mat.uid).normalY===1);await call('edit.history',{action:'redo'});
  const saved=await call('scene.export',{includeData:true});await call('scene.open',{base64:saved.base64,name:'normal-y.hash'});check('HASH preserves normal map convention',(await state()).materials.find(m=>m.uid===mat.uid).normalY===-1);
  const glb=await measure('DirectX normal GLB export',1500,()=>call('scene.export',{format:'glb',includeData:true})),green=await page.evaluate(async base64=>{const bytes=Uint8Array.from(atob(base64),c=>c.charCodeAt(0)),v=new DataView(bytes.buffer),length=v.getUint32(12,true),doc=JSON.parse(new TextDecoder().decode(bytes.subarray(20,20+length))),m=doc.materials.find(m=>m.name==='Wire green'),img=doc.images[doc.textures[m.normalTexture.index].source],b=doc.bufferViews[img.bufferView],start=28+length+(b.byteOffset||0),bitmap=await createImageBitmap(new Blob([bytes.subarray(start,start+b.byteLength)],{type:img.mimeType})),c=document.createElement('canvas');c.width=bitmap.width;c.height=bitmap.height;const x=c.getContext('2d');x.drawImage(bitmap,0,0);bitmap.close();return x.getImageData(0,0,1,1).data[1];},glb.base64);check('GLB bakes DirectX and cubic image-space handedness into UV pixels',green===230,{green});
  await selectMaterial(mat.uid);await page.locator('#btnNormalY').click();await state();await call('scene.select',{ids:[]});const points=[];for(let y=.35;y<=.65;y+=.1)for(let x=.35;x<=.65;x+=.1)points.push([x,y]);const rect=await page.locator('#frame-engine-canvas').boundingBox(),pixels=points.map(p=>[rect.x+p[0]*rect.width,rect.y+p[1]*rect.height]);await call('diagnostics.frame',{frames:3});const vpGL=(await call('diagnostics.pixels',{points:pixels})).colors;
  await call('scene.create',{type:'render',params:{environment:'off',realtime:'off','resolution x':160,'resolution y':120}});
  await call('scene.create',{type:'infinite',params:{'angular size':0}});const render=async(name,budget=4000)=>{await measure(name,budget,()=>call('render.export',{kind:'image',download:false}));const result=await call('render.pixels',{points});await call('render.stop');return result.colors;};const gl=await render('Projected OpenGL normal render',22000);await selectMaterial(mat.uid);await page.locator('#btnNormalY').click();await state();await call('scene.select',{ids:[]});const dx=await render('Projected DirectX normal render');await call('diagnostics.frame',{frames:3});const vpDX=(await call('diagnostics.pixels',{points:pixels})).colors;
  const delta=(a,b)=>Math.max(...a.flatMap((c,i)=>c.slice(0,3).map((v,k)=>Math.abs(v-b[i][k]))));check('Projected normal Y convention changes Camera output',delta(gl,dx)>3,{delta:delta(gl,dx),gl,dx});check('Normal Y convention also changes viewport lighting',delta(vpGL,vpDX)>3,{delta:delta(vpGL,vpDX)});
  await selectMaterial(mat.uid);await page.locator('#btnNormalY').click();await state();await call('material.texture',{material:mat.uid,slot:'normal',base64:inverse});const oracle=await render('Independent green-channel inversion oracle');check('DirectX matches independently inverted OpenGL normal pixels',delta(dx,oracle)<=1,{delta:delta(dx,oracle)});
  const uvExport=await call('scene.export',{format:'glb',includeData:true}),uvPath='tests/results/normal-basis.glb';await page.route('**/'+uvPath,r=>r.fulfill({body:Buffer.from(uvExport.base64,'base64'),contentType:'model/gltf-binary'}));const merged=await call('scene.merge',{url:uvPath});await call('scene.update',{id:n.hash,visible:false});const uvOracle=await render('Explicit UV normal basis oracle');check('Cubic normal basis matches independently exported UV geometry',delta(oracle,uvOracle)<=1,{delta:delta(oracle,uvOracle),projected:oracle,uv:uvOracle});await call('scene.delete',{ids:merged.objects.map(o=>o.hash)});await call('scene.update',{id:n.hash,visible:true});
  await call('material.texture',{material:mat.uid,slot:'normal',remove:true});// Removing the last map compiles the untextured shader variant on its first render.
  const firstFlat=await render('First untextured material render',22000),flat=await render('Flat surface render reference');
  check('Cold and warm untextured renders agree',delta(firstFlat,flat)<.015,{delta:delta(firstFlat,flat)});check('Normal map affects cubic projection without imported UV',delta(oracle,flat)>.015,{delta:delta(oracle,flat)});
  const requests=[];page.on('request',r=>requests.push(r.url()));await page.evaluate(()=>textureFiles.push('src/must-not-load.png'));await page.locator('#tabTextures').click();await page.waitForFunction(()=>document.querySelectorAll('#texGrid .tex-card').length>0);check('Built-in texture catalogue loads only root files',await page.evaluate(()=>[...document.querySelectorAll('#texGrid .tex-card')].filter(c=>c.dataset.texture.startsWith('textures/')).every(c=>/^textures\/[^/\\]+$/.test(c.dataset.texture))));
  check('Texture subfolders are never requested',!requests.some(u=>u.includes('/textures/src/')),requests.filter(u=>u.includes('/textures/')));await page.evaluate(()=>textureFiles.pop());await clear();return {pass:true,checks,timings};
 }catch(error){await page.mouse.up().catch(()=>{});return {pass:false,checks,timings,error:error.stack};}
}

// Material sharing
export async function materialSharingChecks(page){
  const checks=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const state=()=>call('scene.inspect'),update=(id,color)=>call('scene.update',{id,params:{'color preset':color}});
  const slots=(s,id)=>s.objects.find(o=>o.hash===id).tags.filter(t=>t.kind==='material').map(t=>t.materialUID);
  const check=(name,result)=>{assert.ok(result,name);checks.push({name,pass:true});};
  const card=i=>page.locator('#matList [data-material="'+i+'"]');
  async function inspectName(uid){return (await state()).materials.find(m=>m.uid===uid)?.name;}
  async function editValue(id,value){await page.locator('#'+id).fill(String(value));await page.locator('#'+id).press('Enter');}
  async function merge(file,bytes){
    const url='**/'+file;await page.route(url,r=>r.fulfill({status:200,body:bytes}));
    try{return await call('scene.merge',{url:file});}finally{await page.unroute(url);}
  }
  try{
    await call('scene.new');
    const car=(await call('scene.create',{type:'car'})).hash,one=await state(),blue=slots(one,car);
    const second=(await call('scene.create',{type:'car'})).hash;
    let s=await state();check('Two new blue cars share all ten material UIDs',blue.length===10&&one.materials.length===s.materials.length&&slots(s,second).every((id,i)=>id===blue[i]));
    await update(second,'red');s=await state();
    const red=slots(s,second);
    check('A different preset creates exactly two finishes',s.materials.length===one.materials.length+2&&red.filter((id,i)=>id!==blue[i]).length===2&&slots(s,car).every((id,i)=>id===blue[i]));
    await update(car,'red');s=await state();
    check('Matching the other car reuses both existing red UIDs',s.materials.length===one.materials.length&&slots(s,car).every((id,i)=>id===red[i]));
    await call('edit.history',{action:'undo'});s=await state();
    check('Undo restores the original blue and red assignments',s.materials.length===one.materials.length+2&&slots(s,car).every((id,i)=>id===blue[i])&&slots(s,second).every((id,i)=>id===red[i]));
    await update(second,'blue');s=await state();
    check('Returning to blue restores all shared UIDs',s.materials.length===one.materials.length&&slots(s,second).every((id,i)=>id===blue[i]));
    const original=await call('scene.export',{includeData:true});
    await merge('identical-cars.hash',Buffer.from(original.base64,'base64'));s=await state();
    check('Merging two more compact cars retains one palette',s.objects.length===4&&s.materials.length===one.materials.length&&s.objects.every(o=>slots(s,o.hash).every((id,i)=>id===blue[i])));

    const paint=s.materials.find(m=>m.name==='Paint'),paintIndex=s.materials.indexOf(paint),label=card(paintIndex).locator('input');
    const longName='Midnight blue hatchback paint';
    await page.locator('#tabMaterials').click();await label.dblclick();
    check('Double-clicking a shelf name selects its text and keeps Materials open',await label.evaluate(i=>!i.readOnly&&i===document.activeElement&&i.selectionEnd===i.value.length));
    await label.fill(longName);await label.press('Enter');
    check('Enter renames the shared material without creating another',await inspectName(paint.uid)===longName&&(await state()).materials.length===one.materials.length);
    await page.mouse.move(2,2);await card(paintIndex).hover();const tip=page.locator('#materialNameTip');
    check('Clipped material names wait before appearing at the cursor',!(await tip.isVisible()));
    await tip.waitFor({state:'visible',timeout:2500});
    check('The hover tooltip contains the entire material name',await tip.textContent()===longName);
    await card(s.materials.findIndex(m=>m.name==='Trim')).hover();await page.waitForTimeout(650);
    check('A name that fits has no tooltip',!(await tip.isVisible()));
    await label.dblclick();await label.fill('Discard');await label.press('Escape');
    check('Escape keeps the last committed name',await inspectName(paint.uid)===longName);
    await page.locator('#tabMaterialMgr').click();
    check('Material Editor exposes no material name field',await page.locator('#matName').count()===0);
    await page.locator('#tabMaterials').click();await label.dblclick();await label.fill('Night');await page.locator('#tabMaterialMgr').click();
    check('Leaving the shelf name commits the rename',await inspectName(paint.uid)==='Night');
    await call('edit.history',{action:'undo'});check('Rename Undo restores the shared label',await inspectName(paint.uid)===longName);
    await call('edit.history',{action:'redo'});check('Rename Redo restores the short label',await inspectName(paint.uid)==='Night');
    const renamed=await call('scene.export',{includeData:true});await call('scene.open',{name:'renamed.hash',base64:renamed.base64});
    const reopened=await state();
    check('A shared rename retains its UID and all four sets of material tags',
      reopened.materials.find(m=>m.uid===paint.uid)?.name==='Night'&&reopened.objects.length===4&&
      reopened.objects.every(o=>{const saved=slots(reopened,o.hash);return saved.length===blue.length&&saved.every((id,i)=>id===blue[i]);}));
    check('HASH keeps the ten authored finishes and omits the unused generated Default',
      reopened.materials.length===blue.length&&blue.every(id=>reopened.materials.some(m=>m.uid===id)));

    for(const type of ['tree','human']){
      await call('scene.new');const first=await call('scene.create',{type}),initial=await state();
      const next=await call('scene.create',{type});s=await state();
      check('A second '+type+' shares its complete stock palette',s.materials.length===initial.materials.length&&slots(s,next.hash).every((id,i)=>id===slots(initial,first.hash)[i]));
    }
    await call('scene.new');
    const first=await call('scene.create',{type:'cube'}),other=await call('scene.create',{type:'sphere'});
    const material=name=>call('material.create',{name,params:{h:47,s:40,l:30,rough:37}});
    const a=await material('Bronze'),b=await material('Another label');
    const assign=(id,m)=>call('material.assign',{id,material:m.uid});
    await assign(first.hash,a);await assign(other.hash,b);s=await state();
    check('Different primitive types reuse matching properties regardless of label',slots(s,first.hash)[0]===a.uid&&slots(s,other.hash)[0]===a.uid&&!s.materials.some(m=>m.uid===b.uid));
    await page.locator('#tabObjects').click();
    check('Object tags paint the shared finish on both visible GPU tile regions',await page.locator('.ob-tag.material').evaluateAll(chips=>{
      const tree=document.getElementById('obCanvas'),bounds=tree.getBoundingClientRect();
      const copy=document.createElement('canvas');copy.width=tree.width;copy.height=tree.height;
      const ctx=copy.getContext('2d',{willReadFrequently:true});
      // Read the current WebGPU image in the task that submitted it.
      frameDrawBrowser();
      ctx.drawImage(tree,0,0);
      const scale=tree.width/bounds.width;
      return chips.length===2&&chips.every(chip=>{
        const r=chip.getBoundingClientRect();
        const x=Math.round((r.left-bounds.left+2)*scale),y=Math.round((r.top-bounds.top+2)*scale);
        const px=ctx.getImageData(x,y,12*scale,12*scale).data;
        return new Set(new Uint32Array(px.buffer)).size>8;
      });
    }));
    await page.locator('#row-'+other.id+' .ob-tag.material').click();await editValue('inpRough',38);s=await state();
    const altered=slots(s,other.hash)[0];
    check('Editing an object material tag forks only its shared assignment',altered!==a.uid&&s.materials.find(m=>m.uid===altered)?.rough===38&&s.materials.find(m=>m.uid===a.uid)?.rough===37);
    await editValue('inpRough',37);s=await state();
    check('Restoring the exact finish rejoins the original material',slots(s,other.hash)[0]===a.uid&&!s.materials.some(m=>m.uid===altered));
    const img=await page.evaluate(()=>{const c=document.createElement('canvas');c.width=c.height=1;const ctx=c.getContext('2d');ctx.fillStyle='#957451';ctx.fillRect(0,0,1,1);return c.toDataURL().split(',')[1];});
    await call('material.texture',{material:a.uid,slot:'roughness',base64:img,channel:'r'});
    const c=await material('Same image');await call('material.texture',{material:c.uid,slot:'roughness',base64:img,channel:'g'});
    await assign(other.hash,c);s=await state();
    check('Distinct texture channels keep otherwise matching materials separate',slots(s,other.hash)[0]===c.uid&&slots(s,first.hash)[0]===a.uid);
    await call('material.texture',{material:c.uid,slot:'roughness',base64:img,channel:'r'});s=await state();
    check('Separate imports of the same image match by exact bytes',slots(s,other.hash)[0]===a.uid&&!s.materials.some(m=>m.uid===c.uid));
    const name=await call('material.rename',{material:a.uid,name:'Bronze R'});check('The automation rename updates the shared label',name.name==='Bronze R'&&await inspectName(a.uid)==='Bronze R');
    let rejected=false;try{await call('material.rename',{material:a.uid,name:'  '});}catch{rejected=true;}
    check('An invalid rename preserves the current label',rejected&&await inspectName(a.uid)==='Bronze R');
    const hash=await call('scene.export',{includeData:true});await merge('textured-shapes.hash',Buffer.from(hash.base64,'base64'));s=await state();
    check('Repeated textured HASH imports retain the existing label and UID',s.objects.length===4&&s.objects.every(o=>slots(s,o.hash)[0]===a.uid)&&s.materials.length===2);
    const glb=await call('scene.export',{format:'glb',includeData:true}),glbBytes=Buffer.from(glb.base64,'base64');
    await call('scene.new');await merge('textured-shapes.glb',glbBytes);const once=await state();
    await merge('textured-shapes.glb',glbBytes);s=await state();
    const ids=new Set(once.objects.flatMap(o=>slots(once,o.hash)));
    check('Repeated GLB imports reuse existing material UIDs',ids.size>0&&s.materials.length===once.materials.length&&s.objects.length===once.objects.length*2&&s.objects.every(o=>slots(s,o.hash).every(uid=>ids.has(uid))));

    await call('scene.new');
    const left=await call('scene.create',{type:'cube'}),right=await call('scene.create',{type:'cube'});
    const slow=await material('Slow'),fast=await material('Fast');
    const key=(m,frame,value)=>call('animation.key',{id:'mat:'+m.uid,path:'material:rough',frame,value,interpolation:'hard'});
    for(const m of [slow,fast]){await key(m,0,37);await key(m,10,m===slow?41:42);}
    await assign(left.hash,slow);await assign(right.hash,fast);s=await state();
    check('Equal values at the playhead keep distinct animated finishes',slots(s,left.hash)[0]===slow.uid&&slots(s,right.hash)[0]===fast.uid);
    const animated=await call('scene.export',{includeData:true});await merge('animated.hash',Buffer.from(animated.base64,'base64'));s=await state();
    check('HASH merge reuses materials with the same complete animation',s.materials.length===3&&s.objects.filter(o=>slots(s,o.hash)[0]===slow.uid).length===2&&s.objects.filter(o=>slots(s,o.hash)[0]===fast.uid).length===2);
    await call('scene.new');await merge('animated.hash',Buffer.from(animated.base64,'base64'));await call('animation.seek',{frame:10});s=await state();
    check('Newly merged materials retain distinct animation keys',s.materials.find(m=>m.name==='Slow')?.rough===41&&s.materials.find(m=>m.name==='Fast')?.rough===42);
    await call('animation.seek',{frame:0});
    const importedSlow=s.materials.find(m=>m.name==='Slow'),importedFast=s.materials.find(m=>m.name==='Fast');
    const matching=await key(importedFast,10,41);s=await state();
    check('Making the last key identical rejoins its matching animated material',matching.id===importedSlow.uid&&s.objects.every(o=>slots(s,o.hash)[0]===importedSlow.uid));
    await call('scene.new');return {pass:true,checks};
  }catch(error){return {pass:false,checks,error:error.stack};}
}

// Materials selection feedback
export async function materialShelfSelectionChecks(page){
 const checks=[],check=(name,pass,detail)=>{assert.ok(pass,name+' '+JSON.stringify(detail));checks.push({name,pass:true});};
 const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
 const read=()=>page.evaluate(()=>({members:[...selectedMaterials],active:activeMaterial,anchor:materialAnchor,
   pressed:[...document.querySelectorAll('#matList .mat-card[aria-pressed=true]')].map(b=>+b.dataset.material)}));
 const expect=async(name,list,active,anchor)=>{
   const s=await read();
   check(name,s.members.join()===list.join()&&s.active===active&&s.anchor===anchor&&
     s.pressed.length===list.length&&s.pressed.every(i=>list.includes(i)),s);
 };
 await call('scene.new');
 for(let i=0;i<6;i++)await call('material.create',{name:'Shelf '+i,params:{h:29+i*38,s:70,l:42,rough:20+i}});
 await page.locator('#tabMaterials').click();
 const cards=page.locator('#matList > .mat-card');
 await cards.nth(2).waitFor({state:'visible'});
 const [a,b,c]=await cards.evaluateAll(items=>items.slice(0,3).map(card=>+card.dataset.material));
 const r=await cards.first().boundingBox(),next=await cards.nth(1).boundingBox();
 check('Two material cards share a row',r.y===next.y,{r,next});
 const mx=r.x+22,my=r.y+24;
 await cards.nth(2).click({position:{x:18,y:18}});
 await page.mouse.move(mx,my);await page.mouse.down();
 await expect('Material selection stays unchanged on press',[c],c,c);
 await page.mouse.up();
 await expect('A matching material release activates the card',[a],a,a);
 await cards.nth(2).click({position:{x:18,y:18}});
 await page.mouse.move(next.x-1,my);await page.mouse.down();await page.mouse.move(next.x+1,my);await page.mouse.up();
 await expect('A captured release on an adjacent material does not activate either card',[c],c,c);
 await cards.first().click({position:{x:18,y:18}});
 await cards.nth(2).click({position:{x:18,y:18},modifiers:['Control']});
 await cards.nth(1).click({position:{x:18,y:18},modifiers:['Shift']});
 await expect('Shift adds its range to the ordered Ctrl selection',[a,c,b],b,b);
 const start=async()=>{await page.mouse.move(r.x-1,my-12);await page.mouse.down();await page.mouse.move(mx,my,{steps:3});};
 await start();
 await expect('Shelf marquee previews without changing the active material',[a],b,b);
 await page.keyboard.press('Escape');await page.mouse.up();
 await expect('Escape restores shelf order and anchor',[a,c,b],b,b);
 await start();
 try{
   await page.evaluate(([x,y])=>{
     document.dispatchEvent(new PointerEvent('pointerup',{pointerId:materialGesture.pointerId,button:0,clientX:x,clientY:y,bubbles:true}));
   },[next.x+12,my]);
 }finally{await page.mouse.up();}
 await expect('Release recomputes the final material rectangle',[a,b],a,b);
 await cards.nth(2).click({position:{x:18,y:18}});
 await page.keyboard.down('Control');
 try{await start();await page.mouse.move(next.x+12,my);await page.mouse.up();}finally{await page.keyboard.up('Control');}
 await expect('Ctrl marquee adds cards and keeps the original primary',[c,a,b],c,c);
 const library=()=>page.evaluate(()=>materials.map(m=>m.uid));
 const before=await library();
 await page.keyboard.press('Control+c');
 await page.keyboard.press('Control+d');
 const duplicate=await library();
 check('Duplicate inserts the entire ordered selection after slot zero',
   duplicate.length===before.length+3&&duplicate.slice(4).join()===before.slice(1).join()&&
   duplicate.slice(1,4).every(id=>!before.includes(id)),duplicate);
 await expect('Duplicate selects the new contiguous shelf cards',[1,2,3],1,1);
 await call('edit.history',{action:'undo'});
 await expect('Undo restores the original order and marquee anchor',[c,a,b],c,c);
 await call('edit.history',{action:'redo'});
 await expect('Redo restores the duplicate selection',[1,2,3],1,1);
 check('Redo preserves every material UID',(await library()).join()===duplicate.join(),await library());
 await cards.first().hover();
 await page.keyboard.press('Delete');
 check('Delete removes the batch without removing a former active slot',(await library()).join()===before.join(),await library());
 await page.keyboard.press('Delete');
 await page.keyboard.press('Control+d');
 check('Empty selection Delete and Duplicate are no-ops',(await library()).join()===before.join(),await library());
 await call('edit.history',{action:'undo'});
 await expect('Undo after two no-ops restores the initial deleted batch',[1,2,3],1,1);
 await call('edit.history',{action:'redo'});
 await page.keyboard.press('Control+v');
 await expect('Paste selects all three captured cards',[1,2,3],1,1);
 const pasted=await library();
 check('Paste creates new UIDs in one batch',pasted.length===duplicate.length&&pasted.slice(1,4).every(id=>!duplicate.includes(id)),pasted);
 await page.keyboard.press('Control+a');
 const visible=await cards.evaluateAll(list=>list.map(card=>+card.dataset.material));
 await expect('Ctrl+A selects only editable shelf cards',visible,1,1);
 const input=cards.first().locator('input');
 await input.dblclick();
 await input.fill('Temporary');
 await input.press('Control+d');
 check('Inline rename never dispatches Duplicate',await input.evaluate(i=>!i.readOnly&&i.value==='Temporary')&&
   (await library()).join()===pasted.join(),await library());
 await input.press('Escape');
 const old=await input.inputValue();
 await input.dblclick();await input.fill('  Paint  ');
 await input.evaluate(el=>{
   el.dispatchEvent(new CompositionEvent('compositionstart',{bubbles:true}));
   el.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));
 });
 check('Composition Enter does not confirm a shelf label',await input.evaluate(i=>!i.readOnly&&i.value==='  Paint  '));
 await input.evaluate(el=>el.dispatchEvent(new CompositionEvent('compositionend',{bubbles:true})));
 await cards.nth(1).click({position:{x:18,y:18}});
 check('Blur updates the label without unmounting the next press target',
   await input.inputValue()==='Paint'&&await cards.first().getAttribute('aria-label')==='Paint material');
 await expect('The newly pressed card receives its release after rename',[2],2,2);
 await call('edit.history',{action:'undo'});
 check('A single Undo restores the original shelf label',await input.inputValue()===old,await input.inputValue());
 return {pass:true,checks};
}

export async function materialsSelectionChecks(page){
 const checks=[],timings=[],frames=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const start=performance.now(),v=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return v;};
 const clear=async()=>{const s=await call('scene.inspect');if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(o=>!o.parent).map(o=>o.hash)});};
 try{
  await checkPluginTab(page,check);
  await call('scene.open',{url:'tests/scenes/material-models/BoxTextured.glb'});await page.locator('#tabMaterials').click();await page.locator('.mat-card canvas').first().click();await page.locator('#tabMaterialMgr').click();
  const gaps=await page.locator('.me-params .me-tex-btn').evaluateAll(buttons=>buttons.filter(b=>b.getClientRects().length).map(b=>({label:b.nextElementSibling.getBoundingClientRect().left,icon:b.querySelector('svg')?.getBoundingClientRect().right,button:b.getBoundingClientRect().right})));
  check('Material labels gain one pixel of spacing after texture icons',gaps.length>=4&&gaps.every(g=>g.label-g.icon===3&&g.label-g.button===3),gaps);
  check('Diagnostic FPS is absent while frame timings remain available',await page.locator('#frame-engine-fps').count()===0&&(await call('diagnostics.frame',{frames:2})).frames.length===2);
  await clear();let cube=await call('scene.create',{type:'cube'});cube=await call('scene.convert',{id:cube.hash});await call('view.set',{index:2,single:true,mode:'edge',focus:cube.hash});let data=(await call('spline.inspect',{id:cube.hash})).data;
  const border=await page.evaluate(d=>FrameSpline.cells(d)[0].loops.flat().map(r=>r.edge),data);
  await call('scene.select',{ids:[cube.hash],mode:'edge',components:border});const rect=await page.locator('#frame-engine-canvas').boundingBox(),menuAt=[rect.x+rect.width*.8,rect.y+rect.height*.8];
  const toggle=async()=>{await page.mouse.click(...menuAt,{button:'right'});const item=page.getByRole('menuitem',{name:'Toggle Border',exact:true});check('Context menu retains r248 Toggle Border action',await item.count()===1&&await item.isEnabled(),{menu:await page.locator('#menu').innerText(),selection:(await call('scene.inspect')).selection});await item.click();await call('scene.inspect');};
  await measure('Toggle Border set',1800,toggle);data=(await call('spline.inspect',{id:cube.hash})).data;check('Toggle Border marks every selected segment and removes the smaller fill',border.every(id=>data.segments[id].boundary)&&(await call('spline.inspect',{id:cube.hash})).report.cells===5);
  await measure('Toggle Border clear',1800,toggle);data=(await call('spline.inspect',{id:cube.hash})).data;check('Toggle Border clears a fully marked selection and restores the fill',border.every(id=>!data.segments[id].boundary)&&(await call('spline.inspect',{id:cube.hash})).report.cells===6);
  await call('spline.border',{id:cube.hash,segments:[border[0]],enabled:true});await call('scene.select',{ids:[cube.hash],mode:'edge',components:border});await toggle();data=(await call('spline.inspect',{id:cube.hash})).data;check('Mixed border selection becomes uniformly marked as r248',border.every(id=>data.segments[id].boundary));await call('edit.history',{action:'undo'});data=(await call('spline.inspect',{id:cube.hash})).data;check('Toggle Border Undo restores mixed segment flags',data.segments[border[0]].boundary&&border.slice(1).every(id=>!data.segments[id].boundary));await call('spline.border',{id:cube.hash,segments:border,enabled:false});
  // Hover a visible authored cell in each viewport; its boundary must use the existing line pipeline.
  for(const index of [0,1,2,3]){await call('view.set',{index,single:true,mode:'polygon',shading:'solid-isoparms',focus:cube.hash});await call('scene.select',{ids:[cube.hash],mode:'polygon',components:[]});
   const probe=await page.evaluate(id=>{const owner=nodes.find(n=>n.nativeHash===id),n=FrameSpline.sourceNode(owner)||owner,d=n.splineData;for(const [i,cell]of FrameSpline.cells(d).entries()){const ids=[...new Set(cell.loops.flat().flatMap(r=>[d.segments[r.edge].a,d.segments[r.edge].b]))],center=[0,1,2].map(k=>ids.reduce((s,v)=>s+d.vertices[v][k],0)/ids.length),at=frameEngine.projectSplinePoint(n.nativeHash,center),hit=frameEngine.hitSpline(...at);if(hit?.cell!=='cell:'+i)continue;const edges=cell.loops.flat().map(r=>{const cp=FrameSpline.K().segmentPoints(d,r.edge);return frameEngine.projectSplinePoint(n.nativeHash,FrameSpline.K().cubicPoint(cp,.5));});return {at,edges};}return null;},cube.hash);check('Visible patch cell exists in view '+index,!!probe);
   const start=performance.now();await page.mouse.move(...probe.at);await call('diagnostics.frame',{frames:2});const pixels=await call('diagnostics.pixels',{points:probe.edges.flatMap(([x,y])=>Array.from({length:9},(_,i)=>[x+i%3-1,y+Math.floor(i/3)-1]))});check('Polygon hover highlights patch boundary edges in view '+index,pixels.colors.some(c=>c[1]>c[0]*1.4&&c[1]>c[2]*1.2),pixels);const ms=performance.now()-start;timings.push({name:'Patch cell hover view '+index,ms,limit:1500});check('Patch hover latency view '+index,ms<1500,{ms});frames.push({index,...await call('diagnostics.frame',{frames:4})});
  }
  await call('scene.open',{url:'tests/scenes/morph-hands.hash'});const owners=(await call('scene.inspect')).objects.filter(o=>['mesh','spline_patch'].includes(o.type));
  for(const owner of owners){for(const sibling of owners)await call('scene.update',{id:sibling.hash,visible:sibling.hash===owner.hash});const morph=owner.tags.find(t=>t.kind==='morph');for(const weight of [0,55,100,0]){await measure(owner.name+' pose '+weight,2500,()=>call('morph.edit',{id:owner.hash,action:'set',values:Object.fromEntries(morph.poses.map(p=>[p.name,weight]))}));
   const box=await page.evaluate(async id=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===id),raw=await frameEngine.readGeometry(id),min=[Infinity,Infinity,Infinity],max=[-Infinity,-Infinity,-Infinity],a=m.frameWorld;for(let i=0;i<raw.vertices.length;i+=3){const p=Array.from(raw.vertices.subarray(i,i+3));for(let k=0;k<3;k++){const v=a[k]*p[0]+a[4+k]*p[1]+a[8+k]*p[2]+a[12+k];min[k]=Math.min(min[k],v);max[k]=Math.max(max[k],v);}}return {min,max,actualMin:m.boundsMin,actualMax:m.boundsMax};},owner.hash);
   check(owner.name+' world bounds follow evaluated geometry at '+weight,box.min.every((v,k)=>Math.abs(v-box.actualMin[k])<1e-4&&Math.abs(box.max[k]-box.actualMax[k])<1e-4),box);
   for(const index of [0,1,2,3]){await call('view.set',{index,single:true,mode:'object',focus:owner.hash,shading:'solid-isoparms'});await call('scene.select',{ids:[]});
    const points=await page.evaluate(async id=>{const raw=await frameEngine.readGeometry(id),out=[];for(let f=0;f<raw.indices.length;f+=3){const vertices=[0,1,2].map(j=>Array.from(raw.vertices.subarray(raw.indices[f+j]*3,raw.indices[f+j]*3+3))),screen=[];for(const point of vertices)screen.push((await frameAI.call('view.project',{id,point})).screen);const [a,b,c]=screen,area=Math.abs((b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]));if(area>4)out.push({area,at:[0,1].map(k=>screen.reduce((s,p)=>s+p[k],0)/3)});}return out.sort((a,b)=>b.area-a.area).map(p=>p.at);},owner.hash);
    let picked=false;const start=performance.now();for(const at of points.slice(0,1)){await page.mouse.click(...at);const s=await call('scene.inspect');if(s.selection.objects.includes(owner.hash)){picked=true;break;}}
    check(owner.name+' surface is clickable in view '+index+' at pose '+weight,picked,picked?undefined:{point:points[0],selection:(await call('scene.inspect')).selection});const ms=performance.now()-start;timings.push({name:owner.name+' pick view '+index+' pose '+weight,ms,limit:1800});check('Object picking latency',ms<1800,{ms});
    const selection=(await call('scene.inspect')).selection;check(owner.name+' selection flash uses current world bounds',selection.bounds.min.every((v,k)=>owner.type==='mesh'?Math.abs(v-box.min[k])<1e-4:v<=box.min[k]+1e-4)&&selection.bounds.max.every((v,k)=>owner.type==='mesh'?Math.abs(v-box.max[k])<1e-4:v>=box.max[k]-1e-4),selection.bounds);
   }
  }}
  return {pass:true,checks,timings,frames};
 }catch(e){return {pass:false,checks,timings,frames,error:e.stack};}
}

// Material gallery
export async function materialGalleryChecks(pool) {
  const galleryFixture = await ensureMaterialGallery();
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const s=await launch({headless:process.argv.includes('--headless')}),r={errors:[]};try{const p=s.page;await ready(p);p.on('pageerror',e=>r.errors.push(e.message));p.on('console',m=>{if(m.type()==='error')r.errors.push(m.text());});const call=(n,a={})=>p.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);await p.evaluate(()=>{window.__gpu=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__gpu.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});let t=performance.now();await call('scene.open',{url:galleryFixture.url});r.loadMs=performance.now()-t;t=performance.now();for(let i=0;i<2;i++){await p.evaluate(async()=>{const m=frameEngine.renderer.materialState;await m?.assetsReady;await Promise.all(m?.pending.values()||[]);});await call('diagnostics.frame',{frames:4});}r.viewportReadyMs=performance.now()-t;const state=await call('scene.inspect');r.scene={objects:state.objects.length,materials:state.materials.length,triangles:state.stats.triangles};r.frames=await call('diagnostics.frame',{frames:8});r.cameraUI={addMs:[]};for(let i=0;i<2;i++){t=performance.now();await p.locator('#btnRender').click();const changed=await call('scene.inspect');r.cameraUI.addMs.push(performance.now()-t);if(changed.objects.filter(x=>x.type==='render').length!==i+2||changed.objects.filter(x=>x.type==='render'&&x.enabled).length!==1||!(await call('render.inspect')).visible)throw Error('Bottom camera icon did not add a unique active camera');}await call('render.stop');await call('edit.history',{action:'undo'});await call('edit.history',{action:'undo'});if((await call('scene.inspect')).objects.length!==46)throw Error('Gallery camera creation Undo failed');await p.screenshot({path:fileURLToPath(new URL('./results/gallery-viewport.png',import.meta.url))});const camera=state.objects.find(x=>x.type==='render');await call('scene.update',{id:camera.hash,params:{realtime:'off','resolution x':640,'resolution y':360}});await call('scene.select',{ids:[camera.hash]});await p.locator('#tabAttributes').click();await call('render.stop');t=performance.now();await call('render.export',{kind:'image',download:false});r.renderMs=performance.now()-t;r.render=await call('render.inspect');await p.screenshot({path:fileURLToPath(new URL('./results/gallery-render.png',import.meta.url))});r.gpu=await p.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message,uncaptured:__gpu}));r.indexSHA256=createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex');r.pass=r.scene.materials>=18&&r.scene.objects>=46&&r.scene.triangles===567305&&r.loadMs<10000&&r.viewportReadyMs<10000&&r.renderMs<60000&&r.render.phase==='complete'&&r.render.hasImage&&r.cameraUI.addMs.every(ms=>ms<1800)&&!r.errors.length&&!r.gpu.validation&&!r.gpu.uncaptured.length;await writeFile(new URL('./results/gallery-qa.json',import.meta.url),JSON.stringify(r,null,2));console.log(JSON.stringify({pass:r.pass,scene:r.scene,loadMs:r.loadMs,viewportReadyMs:r.viewportReadyMs,renderMs:r.renderMs,gpu:r.gpu,errors:r.errors,indexSHA256:r.indexSHA256}));process.exitCode=r.pass?0:1;}finally{await s.close();}
    return finalizeCapturedScript("materialGallery", _logs, _exitCode);
  })();
}

// Automatic normal
const {automaticNormalBrowserChecks} = await (async () => {
  const _logs = [], console = createCapturedConsole(_logs);
  const reference=JSON.parse(await readFile(new URL('./fixtures/automatic-normal-reference.json',import.meta.url),'utf8'));
async function automaticNormalBrowserChecks(page){
const checks=[],errors=[];let scopeOpen=false;
try{
  const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
  page.on('pageerror',e=>errors.push(e.message));
  await page.evaluate(()=>{window.normalErrors=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>normalErrors.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});
  scopeOpen=true;
  const check=(name,pass,detail)=>{assert.ok(pass,name+': '+JSON.stringify(detail));checks.push(name);console.log('PASS '+name);};
  const plane={vertices:[-50,-50,0,50,-50,0,50,50,0,-50,50,0],indices:[0,1,2,0,2,3]};
  await call('render.stop');const owner=await call('mesh.create',plane),material=await call('material.create',{name:'Automatic normal smoke',params:{l:100,rough:75,bump:100,normalY:-1}});
  await call('material.assign',{id:owner.hash,material:material.uid});await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:owner.hash});
  const state=()=>call('scene.inspect'),select=async()=>{const i=(await state()).materials.findIndex(m=>m.uid===material.uid);await page.locator('#tabMaterials').click();await page.locator(`[data-material="${i}"] canvas`).click();await page.locator('#tabMaterialMgr').click();};
  await select();check('Normal intensity is editable before connecting any texture',await page.locator('#inpBump').isVisible()&&await page.locator('#inpBump').isEnabled());
  const samples=async points=>page.evaluate(async points=>{
    const s=frameEngine.renderer.materialState,d=frameEngine.renderer.device,layer=s.layers.get('normal:'+frameMaterialState().library.find(m=>m.name==='Automatic normal smoke').colorAsset),side=s.atlas.width,stride=Math.ceil(side*4/256)*256;
    const b=d.createBuffer({size:stride*side,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
    try{const e=d.createCommandEncoder();e.copyTextureToBuffer({texture:s.atlas,origin:[0,0,layer]},{buffer:b,bytesPerRow:stride},[side,side]);d.queue.submit([e.finish()]);await b.mapAsync(GPUMapMode.READ);const bytes=new Uint8Array(b.getMappedRange());return points.map(([x,y])=>Array.from(bytes.slice(y*stride+x*4,y*stride+x*4+4)));}finally{b.destroy();}
  },points);
  for(const fixture of reference.materials){
    await call('material.texture',{material:material.uid,slot:'baseColor',url:fixture.source});
    const pixels=await samples(fixture.points),delta=Math.max(...pixels.flatMap((p,i)=>p.map((v,c)=>Math.abs(v-fixture.normals[i][c]))));
    check('Matches reviewed '+fixture.source.slice(9,15),delta<=2,{maxByteDelta:delta});
  }
  await select();check('Normal strength is available without a normal map; Bump row is removed',await page.locator('#inpBump').isVisible()&&await page.locator('#inpHeight').count()===0&&await page.locator('#heightLab').count()===0);
  check('Automatic convention is OpenGL and cannot be toggled',await page.locator('#btnNormalY').textContent()==='+Y'&&await page.locator('#btnNormalY').isDisabled());
  const before=await page.evaluate(()=>{const s=frameEngine.renderer.materialState;window.normalAtlasBefore=s.atlas;return {ticket:s.assetTicket,generations:s.normalGenerations};});
  await page.locator('#inpBump').fill('250');await page.locator('#inpBump').press('Enter');await state();
  const settings=()=>page.evaluate(async uid=>{
    const s=frameEngine.renderer.materialState,d=frameEngine.renderer.device,b=d.createBuffer({size:s.data.size,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
    try{const e=d.createCommandEncoder();e.copyBufferToBuffer(s.data,0,b,0,s.data.size);d.queue.submit([e.finish()]);await b.mapAsync(GPUMapMode.READ);const f=new Float32Array(b.getMappedRange()),library=frameMaterialState().library,index=library.findIndex(m=>m.uid===uid),at=(index+1)*28;return {sameAtlas:s.atlas===normalAtlasBefore,ticket:s.assetTicket,generations:s.normalGenerations,strength:f[at+7],normalY:f[at+24],normalLayer:f[at+14],explicitLayer:s.layers.get(library[index].normalAsset),generatedLayer:s.layers.get('normal:'+library[index].colorAsset)};}finally{b.destroy();}
  },material.uid);
  const after=await settings();
  check('Strength edit reuses GPU atlas and generated normals',after.sameAtlas&&after.ticket===before.ticket&&after.generations===before.generations&&after.strength===2.5&&after.normalY===1,after);
  await call('edit.history',{action:'undo'});check('Normal intensity supports Undo',(await state()).materials.find(m=>m.uid===material.uid).bump===100);await call('edit.history',{action:'redo'});
  const normal=await page.evaluate(()=>{const c=document.createElement('canvas');c.width=c.height=4;const x=c.getContext('2d');x.fillStyle='rgb(128,230,204)';x.fillRect(0,0,4,4);return c.toDataURL().split(',')[1];});
  await call('material.texture',{material:material.uid,slot:'normal',base64:normal});await select();
  const explicit=await settings();check('Explicit normal overrides the retained estimate and keeps DirectX',await page.locator('#btnNormalY').isEnabled()&&await page.locator('#btnNormalY').textContent()==='−Y'&&explicit.normalLayer===explicit.explicitLayer&&explicit.normalLayer!==explicit.generatedLayer&&explicit.normalY===-1&&explicit.generations===before.generations,explicit);
  await call('material.texture',{material:material.uid,slot:'normal',remove:true});await select();
  const restored=await settings();check('Removing explicit normal reuses OpenGL estimate and intensity',await page.locator('#btnNormalY').isDisabled()&&await page.locator('#btnNormalY').textContent()==='+Y'&&(await state()).materials.find(m=>m.uid===material.uid).bump===250&&restored.normalLayer===restored.generatedLayer&&restored.normalY===1&&restored.generations===before.generations,restored);
  const hash=await call('scene.export',{includeData:true});await call('scene.open',{base64:hash.base64,name:'automatic-normal.hash'});
  const loaded=(await state()).materials.find(m=>m.uid===material.uid);
  check('HASH preserves authoring and regenerates normals without adding a normal asset',loaded.bump===250&&loaded.normalY===-1&&!loaded.normalAsset&&await page.evaluate(()=>frameEngine.renderer.materialState.autoNormalIds.size===1));
  const fixture=reference.materials.at(-1),pixels=await samples(fixture.points);
  check('HASH regeneration preserves reviewed pixels',Math.max(...pixels.flatMap((p,i)=>p.map((v,c)=>Math.abs(v-fixture.normals[i][c]))))<=2);
  const glb=await call('scene.export',{format:'glb',includeData:true}),bytes=Buffer.from(glb.base64,'base64'),doc=JSON.parse(bytes.subarray(20,20+bytes.readUInt32LE(12))),exported=doc.materials.find(m=>m.name==='Automatic normal smoke');
  check('GLB exports generated normal texture with current strength',exported.normalTexture?.scale===2.5&&!!doc.images[doc.textures[exported.normalTexture.index].source]);
  await call('scene.create',{type:'render',params:{realtime:'off','resolution x':96,'resolution y':96}});await call('render.export',{kind:'image',download:false});const rendered=await call('render.inspect');
  check('Camera exports the generated normal on the shared device',rendered.phase==='complete'&&rendered.hasImage&&rendered.sharedDevice,rendered);await call('render.stop');
  await call('scene.new');
  const flat=await call('material.create',{name:'Flat paint',params:{bump:0}}),panel=await call('mesh.create',plane);
  await call('material.texture',{material:flat.uid,slot:'baseColor',base64:normal});
  await call('material.assign',{id:panel.hash,material:flat.uid});
  const derived=()=>page.evaluate(async()=>{const s=frameEngine.renderer.materialState;await s.assetsReady;return [...s.layers.keys()].filter(k=>k.startsWith('normal:')).length;});
  check('Flat color uses no derived normal texture',await derived()===0);
  for(const [frame,value] of [[0,0],[10,80]])
    await call('animation.key',{id:'mat:'+flat.uid,path:'material:bump',frame,value,interpolation:'hard'});
  check('Adding a relief key prepares the live normal before seeking',await derived()===1);
  const saved=await call('scene.export',{includeData:true});
  await call('scene.open',{name:'animated-normal.hash',base64:saved.base64});
  check('A zero-strength first frame still prepares the animated normal',await derived()===1);
  await call('animation.seek',{frame:10});
  const animated=Buffer.from((await call('scene.export',{format:'glb',includeData:true})).base64,'base64');
  const active=JSON.parse(animated.subarray(20,20+animated.readUInt32LE(12)).toString()).materials.find(m=>m.name==='Flat paint');
  check('The keyed frame exports the generated normal',active?.normalTexture?.scale===.8,active);
  const validation=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message??null,uncaptured:normalErrors}));
  scopeOpen=false;
  check('No JavaScript or GPU validation errors',!errors.length&&!validation.validation&&!validation.uncaptured.length,{errors,...validation});
  const report={pass:true,checks,validation,indexSHA256:createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex')};
  await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/automatic-normal-browser.json',import.meta.url),JSON.stringify(report,null,2));
  console.log(`${checks.length} focused checks passed.`);
  return report;
}catch(error){
  const validation=scopeOpen?await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message??null,uncaptured:normalErrors})).catch(e=>({error:e.message})):null;
  return {pass:false,checks,error:error.stack,validation};
}
}
  return {automaticNormalBrowserChecks};
})();
export {automaticNormalBrowserChecks};

// October26 maps tools
export async function mapsToolsChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),state=()=>call('scene.inspect'),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const start=performance.now(),result=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return result;},near=(a,b,t=1e-5)=>a.length===b.length&&a.every((v,i)=>Math.abs(v-b[i])<t),project=async(point,id)=>(await call('view.project',{point,...id?{id}:{}})).screen;
 const clear=async()=>{await page.keyboard.press('Escape');await call('render.stop');const s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(o=>!o.parent).map(o=>o.hash)});await call('view.set',{index:2,single:true,coordinates:'world',mode:'object',snap:false,quantize:false,pivot:false,shading:'solid'});};
 const raw=async id=>page.evaluate(async id=>{const r=await frameEngine.readGeometry(id);return {vertices:Array.from(r.vertices),indices:Array.from(r.indices)};},id),quad={vertices:[-40,-40,0,40,-40,0,40,40,0,-40,40,0],indices:[0,1,2,0,2,3]};
 try{
  await clear();await call('scene.open',{url:'tests/scenes/october26-cube.hash'});let s=await state(),source=s.objects.find(o=>o.type==='spline'),cube=s.objects.find(o=>o.type==='spline_patch');await call('view.set',{mode:'vertex',single:false,coordinates:'world',focus:cube.hash});
  for(const view of [1,2]){await call('view.set',{index:view,focus:cube.hash});await call('scene.select',{ids:[source.hash],mode:'vertex',components:[]});const p=await project([50,50,50],source.hash);await measure('Cube native view '+view+' vertex pick',1000,async()=>{await page.mouse.click(...p);await state();});const chosen=await page.evaluate(h=>{const d=nodes.find(n=>n.nativeHash===h).splineData,ids=[...FrameSpline.edits.get(h).selection];return {ids,points:ids.map(id=>d.vertices[id]),position:frameEngine.transformState.position};},source.hash);check('View '+view+' chooses the frontmost positive XYZ vertex',chosen.ids.length===1&&near(chosen.points[0],[50,50,50])&&near(chosen.position,[50,50,50]),chosen);await page.mouse.move(5,5);await call('view.set',{index:0});const color=(await call('diagnostics.pixels',{points:[await project([50,50,50],source.hash)]})).colors[0];check('Perspective shows the same selected positive XYZ control',near(color,[255,196,0,255],2),color);}
  await clear();cube=await call('scene.create',{type:'cube'});await call('scene.select',{ids:[cube.hash]});await call('transform.set',{channel:'position',axis:0,value:180});const before=(await state()).objects,child=before.find(o=>o.parent===cube.hash);await call('scene.select',{ids:[]});await measure('Whole scene native Rescale +',1000,async()=>{await page.locator('#rP').click();await state();});s=await state();check('Empty selection rescales the whole hierarchy around world zero once',s.objects.every(o=>{const old=before.find(p=>p.hash===o.hash);return o.worldMatrix.every((v,i)=>Math.abs(v-(i===15?old.worldMatrix[i]:old.worldMatrix[i]*10))<1e-6);}),s.objects);check('Whole-scene Rescale retains empty selection',s.selection.objects.length===0&&await page.evaluate(()=>frameEngine.transformState===null));await call('edit.history',{action:'undo'});check('Whole-scene Rescale Undo restores frames', (await state()).objects.every(o=>near(o.worldMatrix,before.find(p=>p.hash===o.hash).worldMatrix)));await call('edit.history',{action:'redo'});await page.locator('#rM').click();await state();check('Whole-scene Rescale − restores exact size and placement',(await state()).objects.every(o=>near(o.worldMatrix,before.find(p=>p.hash===o.hash).worldMatrix)));
  // Both native storage backends use the active component domain.
  for(const storage of ['auto','texture'])for(const mode of ['edge','polygon']){await clear();let n=await call('mesh.create',{...quad,storage});await call('view.set',{index:2,mode,focus:n.hash});await call('scene.select',{ids:[n.hash],mode});const pick=await project(mode==='edge'?[0,-40,0]:[20,-20,0]);await call('selection.pick',{x:pick[0],y:pick[1]});const cut=await measure(storage+' selected '+mode+' Line Cut',1500,async()=>call('mesh.edit',{id:n.hash,op:'lineCut',line:[await project([0,-60,0]),await project([0,60,0])],visibleOnly:false}));let r=await raw(cut.id),newPoints=Array.from({length:r.vertices.length/3-4},(_,i)=>r.vertices.slice((i+4)*3,(i+5)*3));check(storage+' '+mode+' cuts only selected components',mode==='edge'?newPoints.length===1&&near(newPoints[0],[0,-40,0]):newPoints.length===2&&newPoints.every(p=>p[1]<=1e-5),newPoints);const after=await call('diagnostics.mesh',{id:cut.id,geometry:true});check('Restricted cut retains valid indices',after.indicesValid);await call('edit.history',{action:'undo'});check('Restricted cut Undo restores source',JSON.stringify(await raw(n.hash))===JSON.stringify(quad));await call('edit.history',{action:'redo'});check('Restricted cut Redo restores topology',(await call('diagnostics.mesh',{id:cut.id,geometry:true})).positionsSHA256===after.positionsSHA256);}
  await clear();let n=await call('scene.create',{type:'spline'});const data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),v=[[-60,0,0],[-20,0,0],[20,0,0],[60,0,0]].map(p=>K.addSplineVertex(d,p)),q=K.addSplineSequence(d);for(let i=1;i<v.length;i++)K.addSplineSegment(d,q,v[i-1],v[i]);return d;});await call('spline.replace',{id:n.hash,data});const originalData=(await call('spline.inspect',{id:n.hash})).data;const outlined=await measure('Outline collinear cleanup',1500,()=>call('spline.outline',{id:n.hash,distance:15,segments:Object.keys(data.segments)})),out=(await call('spline.inspect',{id:n.hash})).data;check('Straight open chain outlines to four sides without redundant points',Object.keys(out.vertices).length===4&&Object.keys(out.segments).length===4,{vertices:out.vertices,segments:out.segments,outlined});await call('edit.history',{action:'undo'});check('Outline Undo retains the original authored controls',JSON.stringify((await call('spline.inspect',{id:n.hash})).data)===JSON.stringify(originalData));await call('edit.history',{action:'redo'});check('Outline Redo retains the simplified contour',Object.keys((await call('spline.inspect',{id:n.hash})).data.vertices).length===4);
  await clear();cube=await call('scene.create',{type:'cube'});await call('view.set',{coordinates:'object',index:2,focus:cube.hash});await call('scene.select',{ids:[cube.hash]});check('Exactly coincident gizmo plane hides duplicate screen handles',!await page.locator('#frame-gizmo [data-part="move"]').count());await call('transform.set',{channel:'rotation',axis:1,value:1});await call('diagnostics.frame',{frames:1});check('One-degree difference retains both screen-plane handles',await page.locator('#frame-gizmo [data-part="move"]').count()===1&&await page.locator('#frame-gizmo [data-part="screenRotate"]').count()===1);
  await clear();const halfSide=300,projectionPeriod=1000,box={vertices:[-1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1].map(n=>n*halfSide),indices:[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,1,2,6,1,6,5,0,4,7,0,7,3]};cube=await call('mesh.create',box);const mat=await call('material.create',{name:'Analytic normal',params:{l:60,rough:100}}),plain=await call('material.create',{name:'Geometric normal oracle',params:{l:60,rough:100}});await call('material.assign',{id:cube.hash,material:mat.uid});const paletteOwner=await call('scene.create',{type:'group',name:'Oracle material holder'});const light=await call('scene.create',{type:'infinite',params:{intensity:150,'angular size':10}});
  const image=rgb=>page.evaluate(rgb=>{const c=document.createElement('canvas');c.width=c.height=8;const ctx=c.getContext('2d');ctx.fillStyle='rgb('+rgb.join(',')+')';ctx.fillRect(0,0,8,8);return c.toDataURL().split(',')[1];},rgb),rgb=[204,166,222],unit=v=>{const l=Math.hypot(...v);return v.map(x=>x/l);},cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]],q=unit(rgb.map(x=>x/127.5-1));await call('material.texture',{material:mat.uid,slot:'normal',base64:await image(rgb)});await call('material.assign',{id:paletteOwner.hash,material:plain.uid});
  const oracle=async(face,T,B,sample=q,center=face.map(x=>x*halfSide))=>{const N=unit(face.map((x,i)=>x*sample[2]+T[i]*sample[0]+B[i]*sample[1])),rt=unit(cross(Math.abs(N[1])<.9?[0,1,0]:[1,0,0],N)),rb=cross(N,rt),ref=await call('mesh.create',{vertices:[[-1,-1],[1,-1],[1,1],[-1,1]].flatMap(([x,y])=>center.map((v,i)=>v+20*(x*rt[i]+y*rb[i]))),indices:[0,1,2,0,2,3]});await call('material.assign',{id:ref.hash,material:plain.uid});await call('scene.select',{ids:[light.hash]});await call('transform.set',{channel:'rotation',axis:1,value:33});await call('transform.set',{channel:'rotation',axis:2,value:18});await call('scene.select',{ids:[]});await call('view.set',{index:0,single:true,shading:'solid',camera:[Math.atan2(-face[0],-face[2]),Math.asin(face[1]),1,0,0,0,0,0,0,0,0,3.2],focus:cube.hash});const pixel=await project(center);await call('scene.update',{id:ref.hash,visible:false});await call('diagnostics.frame',{frames:3});const mapped=(await call('diagnostics.pixels',{points:[pixel]})).colors[0];await call('scene.update',{id:ref.hash,visible:true});await call('scene.update',{id:cube.hash,visible:false});await call('diagnostics.frame',{frames:3});const geometric=(await call('diagnostics.pixels',{points:[pixel]})).colors[0];check('Infinite light normal matches geometric normal on '+face.join(','),near(mapped,geometric,4),{mapped,geometric,N});await call('scene.update',{id:cube.hash,visible:true});await call('scene.delete',{ids:[ref.hash]});};
  await measure('Six-face independent Infinite-light normal oracle',12000,async()=>{for(const [face,T,B]of [[[0,0,1],[1,0,0],[0,1,0]],[[0,0,-1],[-1,0,0],[0,1,0]],[[1,0,0],[0,0,-1],[0,1,0]],[[-1,0,0],[0,0,1],[0,1,0]],[[0,1,0],[1,0,0],[0,0,-1]],[[0,-1,0],[1,0,0],[0,0,1]]])await oracle(face,T,B);});
  const hemi=(await readFile(new URL('./scenes/normal-hemisphere.png',import.meta.url))).toString('base64');await call('material.texture',{material:mat.uid,slot:'normal',base64:hemi});const u=180.5/256,v=90.5/256,nx=(u-.5)/.4,ny=(.5-v)/.4,sample=unit([nx,ny,Math.sqrt(1-nx*nx-ny*ny)].map(x=>Math.round((x*.5+.5)*255)/127.5-1));await oracle([0,0,1],[1,0,0],[0,1,0],sample,[(u-.5)*projectionPeriod,(.5-v)*projectionPeriod,halfSide]);
  const frames=await call('diagnostics.frame',{frames:12});timings.push({name:'Blended cubic normal CPU/GPU frames',...frames});check('Native blended-map frames retain timestamp queries and bounded latency',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<50&&f.gpuMs<40),frames);await clear();const seamMaterial=await call('material.create',{name:'Cubic seam oracle',params:{l:0,rough:100}}),seamImage=await page.evaluate(()=>{const c=document.createElement('canvas');c.width=c.height=16;const x=c.getContext('2d');x.fillStyle='#ff0000';x.fillRect(0,0,8,16);x.fillStyle='#0000ff';x.fillRect(8,0,8,16);return c.toDataURL().split(',')[1];});await call('material.texture',{material:seamMaterial.uid,slot:'emissive',base64:seamImage});const seam=[];const seamPalette=await call('scene.create',{type:'group',name:'Seam material holder'});await call('material.assign',{id:seamPalette.hash,material:seamMaterial.uid});
  await measure('Short cubic transition native frame oracle',10000,async()=>{for(const angle of [44,44.9,45,45.1,46]){const a=angle*Math.PI/180,N=[Math.cos(a),0,Math.sin(a)],T=[N[2],0,-N[0]],center=[20,0,20],owner=await call('mesh.create',{vertices:[[-1,-1],[1,-1],[1,1],[-1,1]].flatMap(([x,y])=>center.map((v,i)=>v+15*(x*T[i]+y*(i===1?1:0)))),indices:[0,1,2,0,2,3]});await call('material.assign',{id:owner.hash,material:seamMaterial.uid});await call('view.set',{index:0,single:true,shading:'solid',camera:[-3*Math.PI/4,0,1,0,0,0,0,0,0,0,0,3.2],focus:owner.hash,uv:true,coordinates:'world'});for(let axis=0;axis<3;axis++)await call('transform.set',{channel:'size',axis,value:100});for(let axis=0;axis<3;axis++)await call('transform.set',{channel:'position',axis,value:0});await call('view.set',{uv:false});await call('scene.select',{ids:[]});await call('diagnostics.frame',{frames:3});seam.push((await call('diagnostics.pixels',{points:[await project(center)]})).colors[0]);await call('scene.delete',{ids:[owner.hash]});}});
  check('Cubic transition retains pure axes just one degree from the tie',seam[0][0]>240&&seam[0][2]<25&&seam[4][2]>240&&seam[4][0]<25,seam);check('Cubic projection crosses the axis tie continuously over a short band',near(seam[1],seam[3],8)&&Math.abs(seam[2][0]-seam[2][2])<3&&seam[2][0]>100,seam);
  await clear();return {pass:true,checks,timings};
 }catch(error){await page.mouse.up().catch(()=>{});return {pass:false,checks,timings,error:error.stack};}
}

// Highres textures UV
export async function highresTexturesUvChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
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
    await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:4}});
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
    // Switch mode to CAD and verify importedUV still exists on GPU!
    await frameAI.call('scene.update',{id:patchHash,params:{mode:'cad'}});
    const meshAdaptive=frameEngine.scene.meshes.find(m=>m.hashId===patchHash&&!m.replicaMatrix);
    const adaptiveHasUV=!!meshAdaptive?.uvSource?.resource&&meshAdaptive.uvSource.count===meshAdaptive.triangleCount*6;
    await frameAI.call('scene.update',{id:patchHash,params:{mode:'organic',subdivision:4}});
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
  check('CAD mode spline_patch evaluates patchUV into GPU importedUVs',uvApiRes.adaptiveHasUV);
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
  uvPopup.on('pageerror',e=>errors.push(e.stack||e.message));
  await uvPopup.waitForFunction(()=>document.title.includes(' · UV · Frame'));
  const uvMotion=await uvPopup.evaluate(()=>{
    const c=document.querySelector('#uv-canvas'),ctx=c.getContext('2d'),rect=ctx.rect.bind(ctx),r=c.getBoundingClientRect();
    let box;
    ctx.rect=(x,y,w,h)=>{box={x,y,w,h};return rect(x,y,w,h);};
    const fit=()=>{window.dispatchEvent(new KeyboardEvent('keydown',{key:'f'}));return box;};
    const x=Math.round(r.width*.63),y=Math.round(r.height*.41);
    const tick=dy=>{
      c.dispatchEvent(new WheelEvent('wheel',{clientX:x+r.left,clientY:y+r.top,deltaY:dy,cancelable:true}));
      return box;
    };
    const pin=b=>[(x*c.width/r.width-b.x)/b.w,(y*c.height/r.height-b.y)/b.h];
    const a=fit(),near=tick(-4600),far=tick(8100),reset=fit();
    ctx.rect=rect;
    const anchor=pin(a);
    return {start:a.w,near:near.w,far:far.w,side:Math.min(c.width,c.height),
      fixed:[near,far].every(b=>pin(b).every((v,i)=>Math.abs(v-anchor[i])<1e-9)),
      reset:a.w===reset.w&&a.x===reset.x&&a.y===reset.y};
  });
  check('UV wheel keeps the exact cursor anchor and fits again outside the former zoom interval',
    uvMotion.near>128*uvMotion.side&&uvMotion.far<.05*uvMotion.side&&uvMotion.fixed&&uvMotion.reset,uvMotion);
  const popupInspect=await uvPopup.evaluate(()=>({
    title:document.title,
    hasCanvas:!!document.querySelector('canvas#uv-canvas'),
    buttons:document.querySelectorAll('button,input,select,textarea').length,
    hud:document.querySelector('#uv-hud')?.textContent||''
  }));
  const winStatus=await call('uv.window',{action:'status'});
  await call('uv.window',{action:'close'});
  const winAfterClose=await call('uv.window',{action:'status'});
  check('Double-clicking UV tag opens detached uvedit viewer with canvas, zero HUD text and ZERO editing buttons',
    popupInspect.hasCanvas&&popupInspect.buttons===0&&popupInspect.hud===''&&winStatus.open&&winStatus.connected&&!winAfterClose.open,
    {popupInspect,winStatus,winAfterClose});

  // 4. Make Editable preserves baked polygon UVs AND To Spline Patch transfers UVs back!
  const roundtripConvert=await page.evaluate(async(patchHash)=>{
    const baked=await frameAI.call('scene.convert',{id:patchHash});
    const bakedUV=await frameAI.call('uv.inspect',{id:baked.hash});
    // Now convert a simple UV-mapped polygon box back to Spline Patch via mesh.toSplinePatch
    const box=await frameAI.call('scene.create',{type:'cube',params:{'size x':80,'size y':80,'size z':80}});
    const p1=await frameAI.call('scene.convert',{id:box.hash});
    await frameAI.call('scene.update',{id:p1.hash,params:{mode:'organic',subdivision:1}});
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
    await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:4}});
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
    return finalizeCapturedScript("highresTexturesUv", _logs, _exitCode);
  })();
}

// Quad patch materials
export async function quadPatchMaterialsChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const s=await launch({headless:true}),checks=[],errors=[];
const {page,context}=s;
context.on('page',p=>p.on('pageerror',e=>errors.push(e.message)));
page.on('pageerror',e=>errors.push(e.message));
const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
const check=(name,pass,detail)=>{console.log((pass?'PASS ':'FAIL ')+name);checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
const same=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
let failure;
try{
 await ready(page);
 const expectedDpr=Number(process.env.FRAME_DPR||1);check('Hardware WebGPU at DPR '+expectedDpr,await page.evaluate(expected=>!frameEngine.renderer.device.adapterInfo.isFallbackAdapter&&devicePixelRatio===expected,expectedDpr));
 await page.evaluate(()=>{window.__gpuErrors=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__gpuErrors.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});
 const mesh=await call('mesh.create',{vertices:[0,0,0,80,0,0,0,80,0],indices:[0,1,2]});
 await call('view.set',{index:0,single:true,focus:mesh.hash});
 const main=(await call('view.windows')).views.map(v=>v.camera);
 const popup=context.waitForEvent('page');const opened=await call('view.window',{index:0,action:'open'}),child=await popup,id=opened.opened;
 await child.waitForSelector('.view');
 const start=performance.now();
 await child.locator('#frame-engine-canvas').click({button:'middle',position:{x:110,y:100}});
 await child.waitForFunction(()=>document.querySelectorAll('.view:not([hidden])').length===4,{},{timeout:3000});
 const quad=(await call('view.windows')).views.filter(v=>v.window===id);
 check('Middle click opens detached quad within 2 seconds',performance.now()-start<2000&&quad.length===4&&quad.every(v=>v.visible&&!v.single),quad);
 check('Detached quad contains four projection kinds',same(quad.map(v=>v.projection).sort(),[0,1,2,3]));
 const rects=await child.locator('.view').evaluateAll(els=>els.map(el=>{const r=el.getBoundingClientRect();return [r.x,r.y,r.width,r.height];}));
 check('Four non-overlapping equal viewports',new Set(rects.map(r=>r[0]+':'+r[1])).size===4&&rects.every(r=>Math.abs(r[2]-rects[0][2])<2&&Math.abs(r[3]-rects[0][3])<2),rects);
 const top=quad.find(v=>v.projection===1);
 await child.locator('[data-view="'+top.index+'"] canvas').click({button:'middle',position:{x:80,y:75}});
 await child.waitForFunction(()=>document.querySelectorAll('.view:not([hidden])').length===1);
 check('Middle click maximizes chosen detached projection',(await call('scene.inspect')).view.index===top.index&&(await call('scene.inspect')).view.single);
 await call('view.set',{single:false});
 check('API changes detached layout only',(await call('view.windows')).views.filter(v=>v.index<4).filter(v=>v.visible).length===1&&await child.locator('.view:visible').count()===4);
 check('Main cameras unchanged',same((await call('view.windows')).views.filter(v=>v.index<4).map(v=>v.camera),main));
 await call('view.window',{index:top.index,action:'close'});
 check('Closing any quad member releases all four views',(await call('view.windows')).views.length===4&&await page.locator('#frame-engine-canvas').count()===1);
 await call('scene.new');await call('view.set',{index:2,single:true,mode:'object'});
 const patch=await call('scene.create',{type:'spline_patch',name:'Painted Patch'}),sources=[];
 const group=await call('scene.create',{type:'group',parent:patch.hash,name:'Grouped source'});
 for(let source=0;source<2;source++){
  const n=await call('scene.create',{type:'spline',parent:source?group.hash:patch.hash,name:'Cage '+source});sources.push(n);
  const data=await page.evaluate(offset=>{const K=FrameSpline.K(),d=K.createSplineData(),v=[];for(let y=0;y<2;y++)for(let x=0;x<3;x++)v.push(K.addSplineVertex(d,[offset+x*60,y*60,0]));for(const [a,b]of [[0,1],[1,2],[3,4],[4,5],[0,3],[1,4],[2,5]])K.addSplineSegment(d,K.addSplineSequence(d),v[a],v[b]);return d;},source*180);
  await call('spline.replace',{id:n.hash,data});
 }
 const grouped=(await call('scene.inspect')).objects.find(n=>n.hash===patch.hash);
 check('A group grandchild contributes no Patch cells',grouped.evaluation.report.cells===2,grouped.evaluation);
 await call('scene.update',{id:sources[1].hash,parent:patch.hash});
 const patchInfo=(await call('scene.inspect')).objects.find(n=>n.hash===patch.hash);
 check('Two independent cages build four cells',patchInfo.evaluation.report.cells===4,patchInfo.evaluation);
 const colors=await page.evaluate(()=>({patch:objectColor('spline_patch'),extrude:objectColor('extrude'),mesh:objectColor('mesh')}));
 check('Browser Patch color is distinct',colors.patch!==colors.extrude&&colors.patch!==colors.mesh,colors);
 await call('view.set',{index:2,single:true,mode:'polygon',shading:'solid',focus:patch.hash});
 const red=await call('material.create',{name:'Cell red',params:{h:0,s:100,l:50}}),blue=await call('material.create',{name:'Cell blue',params:{h:240,s:100,l:50}});
 // GPU surface picking must return source-local cell IDs even with multiple cages.
 await call('scene.select',{ids:[patch.hash],mode:'polygon'});
 const at=(await call('view.project',{id:sources[1].hash,point:[210,30,0]})).screen;
 await call('selection.pick',{x:at[0],y:at[1]});
 const picked=(await call('scene.inspect')).selection;
 check('GPU pick selects a cell of the second cage',picked.splines.some(row=>row.id===sources[1].hash&&row.components.some(k=>k.startsWith('cell:'))),picked);
 await page.evaluate(async({source,uid})=>{const n=nodes.find(n=>n.nativeHash===source),i=materials.findIndex(m=>m.uid===uid);await frameAssignMaterial(n.id,i);},{source:sources[1].hash,uid:red.uid});
 await call('scene.inspect');
 const masks=()=>page.evaluate(async hash=>{const n=nodes.find(n=>n.nativeHash===hash),m=frameEngine.scene.meshes.find(m=>m.hashId===hash),d=frameEngine.renderer.device,out=[];for(const tag of n.tags.filter(t=>t.kind==='material')){const set=frameEngine.scene.records.get(FrameHash.address(tag.uid,'faces'))?.value;if(!set){out.push({uid:tag.uid,whole:true});continue;}const size=set.count*4,r=d.createBuffer({size,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ}),e=d.createCommandEncoder();e.copyBufferToBuffer(set.resource,0,r,0,size);d.queue.submit([e.finish()]);await r.mapAsync(GPUMapMode.READ);const bits=new Uint32Array(r.getMappedRange()).slice();r.unmap();r.destroy();out.push({uid:tag.uid,material:materials[tag.material].uid,cells:m.splineFaceRanges.map(([first,count])=>Array.from({length:count},(_,i)=>(bits[(first+i)>>5]>>>((first+i)&31))&1))});}return out;},patch.hash);
 let tags=await masks();
 check('Browser material assignment masks only one complete cell',tags.length===1&&!tags[0].whole&&tags[0].cells.filter(bits=>bits.every(Boolean)).length===1&&tags[0].cells.filter(bits=>bits.every(b=>!b)).length===3,tags);
 await call('scene.select',{ids:[sources[0].hash],mode:'polygon',components:['cell:1']});
 await call('material.assign',{id:sources[0].hash,material:blue.uid,selection:true});
 tags=await masks();check('API assigns another color to a different cell',tags.length===2&&tags[1].material===blue.uid&&tags[1].cells.filter(bits=>bits.every(Boolean)).length===1,tags);
 const beforeUndo=tags;
 await call('edit.history',{action:'undo'});check('Cell material Undo', (await masks()).length===1);
 await call('edit.history',{action:'redo'});check('Cell material Redo',same(await masks(),beforeUndo));
 await call('scene.select',{ids:[patch.hash],mode:'polygon'});
 await page.evaluate(async hash=>{const n=nodes.find(n=>n.nativeHash===hash);await frameEngine.restorePolygonSelection(hash,n.tags.find(t=>t.kind==='material').mask);},patch.hash);
 check('Material tag restores the second cage cell',(await call('scene.inspect')).selection.splines.some(row=>row.id===sources[1].hash&&row.components.length===1));
 await call('spline.rebuild',{id:patch.hash});check('Rebuild keeps cell materials',same(await masks(),beforeUndo));
 const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'painted-patch.hash',base64:saved.base64});
 check('HASH reload keeps cell materials',same(await masks(),beforeUndo));
 const cage=(await call('spline.inspect',{id:sources[0].hash})).data,edge=Object.values(cage.segments)[0];
 edge.ha=[20,0,28];edge.hb=[-20,0,28];
 const editStart=performance.now();await call('spline.replace',{id:sources[0].hash,data:cage});const changedPaint=await masks();
 check('Cage edit changes the face ranges of painted cells',!same(changedPaint[0].cells.map(bits=>bits.length),beforeUndo[0].cells.map(bits=>bits.length)));
 await call('edit.history',{action:'undo'});check('Cage Undo restores every original paint mask bit',same(await masks(),beforeUndo));
 await call('edit.history',{action:'redo'});check('Cage Redo restores the edited face masks',same(await masks(),changedPaint));
 await call('edit.history',{action:'undo'});check('Repeated cage history stays exact',same(await masks(),beforeUndo)&&performance.now()-editStart<5000);
 await call('view.set',{index:2,single:true,shading:'solid',mode:'object',focus:patch.hash});await call('scene.select',{ids:[]});
 await call('diagnostics.frame',{frames:2});
 const points=[];for(const [id,point]of [[sources[0].hash,[85,27,0]],[sources[1].hash,[205,27,0]]])points.push((await call('view.project',{id,point})).screen);
 const pixels=(await call('diagnostics.pixels',{points})).colors;
 await page.screenshot({path:'tests/results/quad-patch-materials.png'});
 check('Rendered cells visibly show independent blue and red materials',pixels[0][2]>pixels[0][0]+30&&pixels[1][0]>pixels[1][2]+30,pixels);
 const frames=await call('diagnostics.frame',{frames:2});check('Native frame completion',frames.frames.length===2);
 const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message,errors:__gpuErrors}));
 check('No JavaScript or GPU errors',!errors.length&&!gpu.validation&&!gpu.errors.length,{errors,gpu});
}catch(e){failure=e.stack;console.error(failure);process.exitCode=1;}
finally{await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/quad-patch-materials.json',import.meta.url),JSON.stringify({pass:!failure,checks,errors,failure,indexSHA256:createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex')},null,2));await s.close();}
    return finalizeCapturedScript("quadPatchMaterials", _logs, _exitCode);
  })();
}

// GLB orientation
export async function glbOrientationChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    // Independently authored glTF coordinates in metres. The sloping sheet has different extents on every axis.
const positions=[-.03,-.02,.011, .05,-.02,.021, .05,.04,.026, -.03,.04,.016];
const uv=[0,1,1,1,1,0,0,0],indices=[0,1,2,0,2,3];
function fixture(image){
 const views=[],parts=[];let length=0;
 function append(bytes){
  const padding=(4-length%4)%4;parts.push(Buffer.alloc(padding));length+=padding;
  const id=views.length;views.push({buffer:0,byteOffset:length,byteLength:bytes.length});
  parts.push(bytes);length+=bytes.length;return id;
 }
 append(Buffer.from(Float32Array.from(positions).buffer));append(Buffer.from(Float32Array.from(uv).buffer));
 append(Buffer.from(Uint16Array.from(indices).buffer));const picture=append(image);
 const doc={asset:{version:'2.0'},scene:0,scenes:[{nodes:[0]}],
  nodes:[{name:'Origin',translation:[.017,-.023,.031],children:[1,2]},{name:'Sheet',mesh:0},{name:'Reflected',mesh:0,translation:[.16,0,0],scale:[-1,1,1]}],
  meshes:[{primitives:[{attributes:{POSITION:0,TEXCOORD_0:1},indices:2,material:0}]}],
  materials:[{pbrMetallicRoughness:{baseColorTexture:{index:0},metallicFactor:0,roughnessFactor:1}}],
  textures:[{source:0}],images:[{mimeType:'image/png',bufferView:picture}],
  buffers:[{byteLength:length}],bufferViews:views,
  accessors:[{bufferView:0,componentType:5126,count:4,type:'VEC3',min:[-.03,-.02,.011],max:[.05,.04,.026]},{bufferView:1,componentType:5126,count:4,type:'VEC2'},{bufferView:2,componentType:5123,count:6,type:'SCALAR'}]};
 const json=Buffer.from(JSON.stringify(doc)),js=Buffer.alloc(Math.ceil(json.length/4)*4,32);json.copy(js);
 const bin=Buffer.concat([...parts,Buffer.alloc((4-length%4)%4)]),header=Buffer.alloc(20),chunk=Buffer.alloc(8);
 [0x46546c67,2,28+js.length+bin.length,js.length,0x4e4f534a].forEach((value,i)=>header.writeUInt32LE(value,4*i));
 chunk.writeUInt32LE(bin.length);chunk.writeUInt32LE(0x004e4942,4);return Buffer.concat([header,js,chunk,bin]);
}
const session=await launch({headless:true}),{page}=session;
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
try{
 await ready(page);
 const png=await page.evaluate(()=>{const c=document.createElement('canvas');c.width=c.height=16;const g=c.getContext('2d');
  ['#ff0000','#00ff00','#0000ff','#ffff00'].forEach((color,i)=>{g.fillStyle=color;g.fillRect((i%2)*8,(i>>1)*8,8,8);});return c.toDataURL().split(',')[1];});
 const start=performance.now();const scene=await call('scene.open',{name:'four-corners.glb',base64:fixture(Buffer.from(png,'base64')).toString('base64')});
 const sheet=scene.objects.find(n=>n.name==='Sheet'),reflected=scene.objects.find(n=>n.name==='Reflected');
 const geo=await call('mesh.inspect',{id:sheet.hash});
 geo.vertices.forEach(({position},i)=>position.forEach((v,k)=>assert.ok(Math.abs(v-positions[i*3+k]*1000)<.0001)));
 assert.deepEqual(geo.faces.flatMap(f=>f.vertices),indices);
 const appearance=await call('diagnostics.appearance',{id:sheet.hash,corners:[0,1,2,3,4,5]});
 assert.deepEqual(appearance.uv.samples.flatMap(row=>row.value),indices.flatMap(i=>uv.slice(2*i,2*i+2)));
 await call('scene.select',{ids:[sheet.hash,reflected.hash]});await call('view.set',{index:2,single:true,mode:'object',shading:'solid',focusSelection:true});
 await call('scene.select',{ids:[]});await call('diagnostics.frame',{frames:2});
 // Project independently computed world coordinates, without asking the importer to transform the samples.
 const probes=[];
 for(const mirror of [false,true])for(const [u,v] of [[.25,.25],[.75,.25],[.25,.75],[.75,.75]]){
  const x=-30+80*u;const point=[17+(mirror?160-x:x),-23+40-60*v,31+16+10*u-5*v];
  probes.push((await call('view.project',{point})).screen);
 }
 const {colors}=await call('diagnostics.pixels',{points:probes});
 const channels=[[1,0,0],[0,1,0],[0,0,1],[1,1,0]];
 colors.forEach((color,i)=>{const expected=channels[i%4],on=color.slice(0,3).filter((_,k)=>expected[k]),off=color.slice(0,3).filter((_,k)=>!expected[k]);
  assert.ok(Math.min(...on)>Math.max(...off)+30,'Texture corner '+i+' '+JSON.stringify(colors));});
 assert.ok(performance.now()-start<10000);console.log('PASS GLB XYZ, winding, metre scale, parent transform, reflection, UV corners and eight rendered color samples',JSON.stringify(colors));
}finally{await session.close();}
    return finalizeCapturedScript("glbOrientation", _logs);
  })();
}

export const materialsUvBrowserStages = [
  {id: "materialStartup", run: materialStartupChecks, isolated: true},
  {id: "cameraMaterials", run: cameraMaterialChecks, isolated: true},
  {id: "atlasGrowth", run: atlasGrowthChecks, isolated: true},
  {id: "textureSlotDrag", run: textureSlotDragBrowserChecks, isolated: true},
  {id: "materialEditor", run: materialEditorChecks},
  {id: "materialInteraction", run: materialInteractionChecks, isolated: true},
  {id: "materialSharing", run: materialSharingChecks, isolated: true},
  {id: "materialShelfSelection", run: materialShelfSelectionChecks, isolated: true},
  {id: "materialsSelection", run: materialsSelectionChecks},
  {id: "materialGallery", run: materialGalleryChecks, script: true},
  {id: "automaticNormal", run: automaticNormalBrowserChecks},
  {id: "mapsTools", run: mapsToolsChecks},
  {id: "highresTexturesUv", run: highresTexturesUvChecks, script: true},
  {id: "quadPatchMaterials", run: quadPatchMaterialsChecks, script: true},
  {id: "glbOrientation", run: glbOrientationChecks, script: true},
];

export const materialsUvBrowserChecks = (options = {}) => runBrowserSuite("materials-uv-browser", materialsUvBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("materials-uv-browser", materialsUvBrowserStages, {cli: true, reportFile: "materials-uv-browser.json"}));
}
