import {readFile} from 'node:fs/promises';
import {extractBetween} from './source-extract.mjs';
// Exercise shared bridge pixels and native GPU submissions, without a mock renderer.
export async function pluginWarningModeChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),red=c=>c[0]>70&&c[0]-c[1]>40&&c[0]-c[2]>40;
 const check=(name,pass,detail)=>{checks.push({name:'Plugin warning modes: '+name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 try{
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),factory=Function(extractBetween(html,'function pluginHelperDescriptor(','function use(entry)')+';return pluginViewportDescriptor;')(),base={bounds:{min:[0,0,0],max:[1,1,1]},lines:new Float32Array(),color:[1,1,1,1],selectedColor:[1,1,1,1],settings:()=>[0,0,0,0],shader:'discard'};
  check('callback kind defaults to solid',factory(base,[]).renderKind==='solid');for(const renderKind of ['solid','overlay','helper'])check('accepts callback kind '+renderKind,factory({...base,renderKind},[]).renderKind===renderKind);for(const renderKind of ['wireframe',null,true,1,[]]){let rejected=false;try{factory({...base,renderKind},[]);}catch{rejected=true;}check('rejects invalid callback kind '+JSON.stringify(renderKind),rejected);}
  const old=await call('scene.inspect');if(old.objects.length)await call('scene.delete',{ids:old.objects.filter(n=>!n.parent).map(n=>n.hash)});
  const printer=await call('plugins.create',{plugin:'3d-printer'}),cube=await call('scene.create',{type:'cube'});
  await call('transform.set',{channel:'position',axis:1,value:300});await call('scene.select',{ids:[]});
  await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:printer.hash});const camera=(await call('scene.inspect')).view.camera;camera[1]=-Math.PI/2;await call('view.set',{camera,focus:printer.hash});
  const point=(await call('view.project',{point:[60,300,45]})).screen,sample=async()=>{await call('diagnostics.frame',{frames:2});return (await call('diagnostics.pixels',{points:[(await call('view.project',{point:[60,300,45]})).screen]})).colors[0];};
  const modes=['solid','solid-wire','solid-isoparms','wireframe','isoparms','off'];
  for(const shading of modes){
   const started=performance.now();await call('view.set',{shading});
   const draws=await page.evaluate(async()=>{const p=GPURenderPassEncoder.prototype,original={setPipeline:p.setPipeline,draw:p.draw,drawIndexed:p.drawIndexed},current=new WeakMap(),rows=[];p.setPipeline=function(value){current.set(this,value);return original.setPipeline.call(this,value);};for(const method of ['draw','drawIndexed'])p[method]=function(...args){rows.push({method,label:current.get(this)?.label,edge:[frameEngine.renderer,frameEngine.renderer.ortho,frameEngine.renderer.posed,frameEngine.renderer.posedOrtho].some(r=>r?.edgePipeline===current.get(this)),count:args[0]});return original[method].apply(this,args);};try{await frameAI.call('diagnostics.frame',{frames:3});return rows;}finally{Object.assign(p,original);}});
   const rgba=await sample(),linesOnly=['wireframe','isoparms'].includes(shading);
   check(shading+' exposed warning and depth policy',red(rgba)===(shading!=='off')&&draws.some(d=>d.label==='3d-printer warning')===(shading!=='off')&&draws.some(d=>d.label==='3d-printer occlusion depth')===linesOnly,{rgba,draws});
   check(shading+' helpers persist without enabling solid geometry',draws.some(d=>d.label==='3d-printer box')&&(!linesOnly&&shading!=='off'||draws.filter(d=>d.method==='drawIndexed').every(d=>d.edge||['3d-printer warning','3d-printer occlusion depth'].includes(d.label))),draws);
   const frame=await call('diagnostics.frame',{frames:6}),ms=performance.now()-started;timings.push({name:shading+' warning transition and frames',ms,limit:2000,...frame});check(shading+' bounded completed CPU/GPU work',ms<2000&&frame.timestampQueries&&frame.frames.every(f=>Number.isFinite(f.gpuMs)&&f.gpuMs<100&&f.cpuMs<50),{ms,frame});
   for(const [id,patch,label]of [[cube.hash,{visible:false},'hidden geometry'],[printer.hash,{visible:false},'hidden plugin'],[printer.hash,{enabled:false},'disabled plugin']]){await call('scene.update',{id,...patch});check(shading+' '+label+' does not warn',!red(await sample()));await call('scene.update',{id,...Object.fromEntries(Object.keys(patch).map(k=>[k,true]))});}
  }
  // This cover discards its bed-contact warning but must still write occlusion depth.
  const cover=await call('scene.create',{type:'cube',params:{'size x':980,'size y':450,'size z':980}});for(const [axis,value]of [[0,-490],[1,0],[2,-490]])await call('transform.set',{channel:'position',axis,value});await call('scene.select',{ids:[]});
  for(const shading of modes){await call('view.set',{shading});check(shading+' hides buried warning',!red(await sample()));await call('scene.update',{id:cover.hash,visible:false});check(shading+' hidden occluder restores eligible warning',red(await sample())===(shading!=='off'));await call('scene.update',{id:cover.hash,visible:true});}
  const policies=await page.evaluate(async()=>{const entry=[...frameEngine.renderer.pluginViewports.keys()].find(e=>e.manifest.id==='3d-printer'),original=entry.viewport,rows=[];let count=0;try{for(const kind of [undefined,'solid','overlay','helper']){entry.viewport={...original,renderKind:kind,render:()=>count++};for(const shading of ['solid','solid-wire','solid-isoparms','wireframe','isoparms','off']){await frameAI.call('view.set',{shading});count=0;const started=performance.now(),frame=await frameAI.call('diagnostics.frame',{frames:2});rows.push({kind:kind??'default',shading,count,ms:performance.now()-started,frame});}}}finally{entry.viewport=original;}return rows;});
  for(const row of policies){const expected=row.kind==='helper'||(row.kind==='overlay'?row.shading!=='off':['solid','solid-wire','solid-isoparms'].includes(row.shading));check(row.kind+' callback eligibility in '+row.shading,(row.count>0)===expected&&row.ms<2000,row);}
  await call('scene.delete',{ids:[cover.hash,cube.hash,printer.hash]});
  const cut=await call('plugins.create',{plugin:'cut'}),optics=await call('plugins.create',{plugin:'optics'}),circuit=await call('plugins.create',{plugin:'circuit'});await call('plugins.command',{id:circuit.hash,operation:'create-component',args:{kind:'resistor'}});await call('scene.select',{ids:[]});await call('view.set',{shading:'solid',focus:cut.hash});await call('diagnostics.frame',{frames:4});await page.waitForTimeout(100);
  for(const shading of modes){
   await call('view.set',{shading});
   const draws=await page.evaluate(async()=>{
    const [optics,viewport]=[...frameEngine.renderer.pluginViewports].find(([entry])=>entry.manifest.id==='optics');
    const expected=optics.viewport.lines.length/3,first=viewport.helperOffsets.get(optics.viewport);
    const p=GPURenderPassEncoder.prototype,original={setPipeline:p.setPipeline,draw:p.draw,drawIndexed:p.drawIndexed},current=new WeakMap(),labels=[];
    let lens=false;
    p.setPipeline=function(value){current.set(this,value);return original.setPipeline.call(this,value);};
    for(const method of ['draw','drawIndexed'])p[method]=function(...args){
     const pipeline=current.get(this);labels.push(pipeline?.label);
     if(method==='draw'&&viewport.lines.includes(pipeline)&&expected>0&&args[0]===expected&&args[1]===1&&args[2]===first)lens=true;
     return original[method].apply(this,args);
    };
    try{await frameAI.call('diagnostics.frame',{frames:3});return {labels,lens,expected,first};}finally{Object.assign(p,original);}
   });
   check(shading+' draws native Cut, Circuit and Optics helpers',draws.lens&&['Cut local axes','Circuit symbol lines'].every(label=>draws.labels.includes(label)),draws);
  }
  const left=await call('scene.inspect');await call('scene.delete',{ids:left.objects.filter(n=>!n.parent).map(n=>n.hash)});return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}
