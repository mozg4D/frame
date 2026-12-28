// NAV-15. First use viewport-profile.mjs --create for the synthetic scene.
// Run from the target checkout with --dir=<same folder> --scene=assembly|dense|far --headless.
// Latency ends when the observer receives changed pixels. Includes PNG and CDP transport.
// Chromium's metadata timestamp can precede GPU completion. Do not infer physical presentation.
// Use --no-capture for a separate control on instrumentation cost.
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {readFile} from 'node:fs/promises';
const option = key => process.argv.find(v=>v.startsWith('--'+key+'='))?.split('=')[1];
const dir = option('dir'), scene = option('scene')||'assembly';
const capture = !process.argv.includes('--no-capture');
assert(dir && process.argv.includes('--headless') && ['dense','assembly','far'].includes(scene));
const {launch,ready} = await import(pathToFileURL(resolve('tools/browser.mjs')));
const session = await launch({headless:true,isolated:true,directory:resolve(option('root') || '.')});
const {page,browser,url} = session;
const errors = [];
page.on('pageerror',e=>errors.push(e.message));
const call = (n,a={}) => page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
const stats = a => {
  a = a.toSorted((x,y)=>x-y);
  return {n:a.length,ms:[.5,.95,.99,1].map(p=>a.length?+a[Math.ceil(a.length*p)-1].toFixed(3):null)};
};
try {
  await ready(page);
  await page.evaluate(() => { window.frameDatasetDiagnostics = true; });
  const {root,lod,digest} = JSON.parse(await readFile(resolve(dir,scene+'.json'),'utf8'));
  const path = resolve(dir,scene+'.hash');
  assert.equal(createHash('sha256').update(await readFile(path)).digest('hex'),digest);
  await page.route(url+'/wheel-input.hash',r=>r.fulfill({path,contentType:'application/octet-stream'}));
  await call('scene.open',{url:url+'/wheel-input.hash'});
  await call('scene.select',{ids:[], mode:'object'});
  const focus = scene==='dense'?lod:root;
  const {camera} = await call('view.set',{single:true,index:0,shading:'solid-isoparms',focus});
  const {coreSourceId} = await call('diagnostics.frame',{frames:8});
  if (option('core')) assert.equal(coreSourceId,option('core'));
  const box = await page.locator('#frame-engine-canvas').boundingBox();
  const x = Math.round(box.x+box.width*.559), y = Math.round(box.y+box.height*.455);
  await page.mouse.move(x,y);
  await page.waitForTimeout(500);
  const {point} = await call('view.pick',{x,y});
  assert(point && point.every(Number.isFinite));
  const project = async ()=>(await call('view.project',{point})).screen;
  const error = ([u,v])=>Math.hypot(u-x,v-y);
  assert(error(await project()) < .01);
  const adapter = await page.evaluate(()=>{
    const node=document.querySelector('#frame-engine-canvas'), r=frameEngine.renderer, d=r.device, a=d.adapterInfo;
    d.pushErrorScope('validation');
    const wheel=[], cameras=[], geometry=[], timing=new Map();
    window.addEventListener('wheel',e=>{
      if(e.isTrusted) wheel.push([performance.timeOrigin+e.timeStamp,performance.timeOrigin+performance.now(),e.deltaY,e.clientX,e.clientY]);
    },true);
    new MutationObserver(rows=>{
      const now=performance.timeOrigin+performance.now(), raw=r.lastFrameRaw;
      if(rows.some(m=>m.attributeName==='data-camera')) cameras.push(now);
      if(rows.some(m=>m.attributeName==='data-hover')&&JSON.parse(node.dataset.gpuPasses).geometry)
        geometry.push([now,JSON.parse(node.dataset.hover).presentations]);
      if(raw && rows.some(m=>m.attributeName==='data-frame-timing'))timing.set(raw.id,[raw.cpuMs,raw.gpuMs]);
    }).observe(node,{attributeFilter:['data-hover','data-frame-timing','data-camera']});
    window.measurePackets=()=>({wheel,cameras,geometry,timing:[...timing],zoomError:node.dataset.zoomError});
    return {vendor:a.vendor,fallback:a.isFallbackAdapter,dpr:devicePixelRatio,stamps:d.features.has('timestamp-query')};
  });
  assert(adapter.vendor && adapter.fallback===false && adapter.dpr===1 && !/software|swiftshader|llvmpipe/i.test(adapter.vendor));
  console.log(JSON.stringify({scene,capture,coreSourceId,digest,adapter,browser:browser.version(),box,x,y,point,camera}));
  // Node's process epoch can be several ms away from Chromium's on Windows.
  // Map monotonic receipt times to the page clock using the shortest round trip.
  async function calibrate() {
    const trials=[];
    for(let i=0;i<12;i++) {
      const start=performance.now();
      const now=await page.evaluate(()=>performance.timeOrigin+performance.now());
      const end=performance.now();
      trials.push({offset:now-(start+end)/2,uncertainty:(end-start)/2});
    }
    return trials.sort((a,b)=>a.uncertainty-b.uncertainty)[0];
  }
  const clock=await calibrate();
  const frames=[], latency=[], positions=[];
  const cdp = await page.context().newCDPSession(page);
  cdp.on('Page.screencastFrame',({data,metadata,sessionId})=>{
    frames.push([clock.offset+performance.now(),data,metadata.timestamp*1000]);
    cdp.send('Page.screencastFrameAck',{sessionId}).catch(e=>errors.push(e.message));
  });
  if (capture) await cdp.send('Page.startScreencast',{format:'png',maxWidth:640,maxHeight:450,everyNthFrame:1});
  await page.waitForTimeout(320);
  for(let i=0;i<24;i++){
    await page.mouse.wheel(0,(i%4<2?1:-1)*120);
    await page.waitForTimeout(160);
    const cameraNow=(await call('scene.inspect')).view.camera;
    positions.push({anchor:error(await project()),eye:Math.hypot(...cameraNow.slice(8,11).map((v,j)=>v-camera[j+8])),scale:cameraNow[2]});
  }
  await page.waitForTimeout(400);
  if (capture) await cdp.send('Page.stopScreencast');
  const after=await calibrate();
  const drift=Math.abs(clock.offset-after.offset);
  console.log(JSON.stringify({uncertainty:clock.uncertainty,endUncertainty:after.uncertainty,drift}));
  assert(clock.uncertainty<1 && after.uncertainty<1 && drift<1,'Uncertain epoch conversion');
  const {wheel,cameras,geometry,timing,zoomError}=await page.evaluate(()=>measurePackets());
  assert(!zoomError);
  assert.equal(wheel.length,positions.length);
  assert.deepEqual(errors,[]);
  assert.equal(await page.evaluate(async()=>(await frameEngine.renderer.device.popErrorScope())?.message||null),null);
  await cdp.detach();
  // Decode only the isolated editor viewport, after all timed input. No screenshots saved.
  const regions=await page.evaluate(async ({frames,box})=>{
    const canvas = new OffscreenCanvas(256,225), ctx = canvas.getContext('2d',{willReadFrequently:true});
    const tiles=[];
    let prev;
    for(const [received,b64,stamp] of frames) {
      const bytes=Uint8Array.from(atob(b64),c=>c.charCodeAt(0));
      const img=await createImageBitmap(new Blob([bytes],{type:'image/png'}));
      const scale=img.width/innerWidth;
      ctx.drawImage(img,box.x*scale,box.y*scale,box.width*scale,box.height*scale,0,0,256,225);
      img.close();
      const rgb=ctx.getImageData(0,0,256,225).data;
      let changes=0;
      if(prev) {
        for(let i=0;i<rgb.length;i+=4)
          if(Math.abs(prev[i]-rgb[i])+Math.abs(prev[i+1]-rgb[i+1])+Math.abs(prev[i+2]-rgb[i+2])>40)changes++;
      }
      tiles.push([received,changes,stamp]);
      prev=rgb;
    }
    return tiles;
  },{frames,box});
  const timingById=new Map(timing);
  for(const [i,[ts,start,delta,u,v]] of wheel.entries()){
    assert(u===x && v===y && delta===(i%4<2?120:-120));
    const end = wheel[i+1]?.[0]||ts+260;
    const current = t=>t>=start&&t<end;
    const cam=cameras.find(current);
    const geo=geometry.find(([t])=>current(t)&&(!cam||t>=cam));
    const pixel=regions.find(([t,count])=>current(t)&&count>=500);
    if (pixel) assert(geo && pixel[0]>=geo[0]-1,'Image precedes the submitted geometry');
    // The compositor can stamp a frame before its GPU work finishes. Receipt also includes
    // copy, PNG encoding and transport. Neither timestamp is a physical display reading.
    const pair = timingById.get(geo?.[1]);
    latency.push({dispatch:start-ts,cam:cam-start,submit:geo?.[0]-start,
      eventToReceipt:pixel?.[0]-ts,handlerToReceipt:pixel?.[0]-start,pixels:pixel?.[1],
      cpu:pair?.[0],gpu:adapter.stamps?pair?.[1]:null,...positions[i]});
  }
  const summary={};
  for(const name of ['dispatch','cam','submit','eventToReceipt','handlerToReceipt','cpu','gpu'])
    summary[name]=stats(latency.map(row=>row[name]).filter(Number.isFinite));
  // Flag inconsistent protocol timestamps separately. They never enter the latency metrics.
  const unreliableStamps=regions.filter(([t,n,stamp])=>n>=500 && stamp>t+1).length;
  console.log(JSON.stringify({unreliableStamps,frames:frames.length,changes:regions.filter(([,n])=>n>=500).length,summary,
    anchorMax:Math.max(...positions.map(p=>p.anchor)),returnMax:Math.max(...positions.filter((_,i)=>i%4===3).map(p=>p.eye))}));
  console.log(JSON.stringify({latency}));
  assert(positions.every(p=>Number.isFinite(p.eye)&&Number.isFinite(p.scale)));
  assert(positions.filter((_,i)=>i%4===3).every(p=>Math.abs(p.scale/camera[2]-1)<1e-8));
  assert(positions.every(p=>p.anchor < .05),'Point under the fixed cursor moved');
  assert(positions.filter((_,i)=>i%4===3).every(p=>p.eye < .01),'Eye did not return');
  if (capture) {
    assert(regions.some(([t])=>t<wheel[0][0]),'Missing initial image');
    assert(!regions.some(([t,n])=>t<wheel[0][0] && n>=500),'Unstable idle image');
    assert(summary.eventToReceipt.n===wheel.length,'Missing input-to-pixel sample');
  }
} finally { await session.close(); }
