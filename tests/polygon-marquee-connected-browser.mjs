import {readFile,writeFile,mkdir} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {serve,ready} from '../tools/browser.mjs';
import {chromium} from 'playwright';

export async function polygonMarqueeConnectedChecks(page){
  const checks=[],timings=[];
  const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
  const state=()=>call('scene.inspect');
  const total=s=>(s.selection.counts||[]).reduce((a,b)=>a+b,0);
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const measure=async(name,budgetMs,fn)=>{const t=performance.now(),r=await fn(),ms=performance.now()-t;timings.push({name,ms,budgetMs});check(name+' latency',ms<budgetMs,{ms,budgetMs});return r;};
  const project=(id,point)=>call('view.project',{id,point}).then(r=>r.screen);
  const clear=async()=>{
    await page.keyboard.press('Escape');
    await call('render.stop');
    const s=await state();
    if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});
  };
  const altMarquee=async(a,b,modifier=null)=>{
    if(modifier)await page.keyboard.down(modifier);
    await page.keyboard.down('Alt');
    try{
      await page.mouse.move(a[0],a[1]);
      await page.mouse.down();
      await page.mouse.move(b[0],b[1],{steps:4});
      await page.mouse.up();
    }finally{
      await page.keyboard.up('Alt');
      if(modifier)await page.keyboard.up(modifier);
    }
    await state();
  };

  try{
    for(const storage of ['auto','texture']){
      // 1. Perspective Solid marquee (default Perspective camera is in (+X,+Y,-Z) looking toward origin, so -Z is closer to camera):
      //    - Large visible back-plate quad (z=0, x in [-100,100], y in [-100,100]): 2 triangles (faces 0, 1)
      //    - Foreground relief quad in FRONT (-Z) covering the (100,100,0) corner of face 0/1 (z=-20, x in [60,140], y in [60,140]): 2 triangles (faces 2, 3)
      //    - Completely occluded back quad BEHIND (+Z) the plate along the camera ray (z=+30, x in [-50,-10], y in [-45,-5]): 2 triangles (faces 4, 5)
      //    - Disconnected 4th island far to the left (z=0, x in [-220,-150], y in [-50,50]): 2 triangles (faces 6, 7)
      await clear();
      const mesh=await call('mesh.create',{
        storage,
        vertices:[
          // Island A (plate, 2 tris: faces 0,1)
          -100,-100,0,  100,-100,0,  100,100,0,  -100,100,0,
          // Island B (foreground relief at z=-20 occluding corner (100,100,0), 2 tris: faces 2,3)
          60,60,-20,  140,60,-20,  140,140,-20,  60,140,-20,
          // Island C (completely occluded behind plate at z=+30 along camera ray, 2 tris: faces 4,5)
          -50,-45,30,  -10,-45,30,  -10,-5,30,  -50,-5,30,
          // Island D (separate visible island on left, 2 tris: faces 6,7)
          -220,-50,0,  -150,-50,0,  -150,50,0,  -220,50,0,
        ],
        indices:[
          0,1,2, 0,2,3,
          4,5,6, 4,6,7,
          8,9,10, 8,10,11,
          12,13,14, 12,14,15,
        ],
      });

      // Set Perspective view with default camera in (+X,+Y,-Z) looking at origin
      await call('view.set',{index:0,single:true,mode:'polygon',shading:'solid-isoparms',focus:mesh.hash});
      await call('scene.select',{ids:[mesh.hash],mode:'polygon'});
      await call('diagnostics.frame',{frames:2});

      // 1a. Small marquee strictly inside the visible interior of Island A's big triangles (0 vertices inside rect!)
      const pA0=await project(mesh.hash,[-60,-20,0]);
      const pA1=await project(mesh.hash,[-20,20,0]);
      const rSmall=[Math.min(pA0[0],pA1[0]),Math.min(pA0[1],pA1[1]),Math.max(pA0[0],pA1[0]),Math.max(pA0[1],pA1[1])];
      const smallRes=await measure(storage+' perspective interior polygon marquee',1500,()=>call('selection.rectangle',{rect:rSmall}));
      const smallTotal=smallRes.counts.reduce((a,b)=>a+b,0);
      check(storage+' perspective interior marquee selects visible crossing polygon(s) without enclosed vertices',smallTotal>=1&&smallTotal<=2,{smallTotal,rSmall});

      // 1b. Marquee enclosing Island A + Island B (corner of Island A is occluded by Island B; Island C is completely occluded behind Island A)
      const cornersAB=await Promise.all([[-100,-100,0],[100,-100,0],[140,60,-20],[140,140,-20],[-100,100,0]].map(p=>project(mesh.hash,p)));
      const boxAB=[
        Math.min(...cornersAB.map(p=>p[0]))-8,
        Math.min(...cornersAB.map(p=>p[1]))-8,
        Math.max(...cornersAB.map(p=>p[0]))+8,
        Math.max(...cornersAB.map(p=>p[1]))+8,
      ];
      await measure(storage+' perspective partially-occluded marquee',1500,()=>call('selection.rectangle',{rect:boxAB}));
      const abCount=total(await state());
      check(storage+' perspective solid marquee selects all 4 visible faces of Island A+B (including partially occluded plate) and excludes occluded Island C and Island D',abCount===4,{abCount});

      // 1c. Now verify KeyU expands multi-island selection even when cursor hovers over an UNSELECTED 3rd island (Island D)!
      //     First select 1 face on Island A and 1 face on Island B (partial selection across 2 islands), move cursor onto Island D, press U!
      await call('scene.select',{ids:[mesh.hash],mode:'polygon',components:[0,2]});
      const pD=await project(mesh.hash,[-185,0,0]);
      await page.mouse.move(pD[0],pD[1]);
      await measure(storage+' KeyU multi-island expansion with cursor on 3rd island',1500,async()=>{
        await page.keyboard.press('KeyU');
        await state();
      });
      const afterU=total(await state());
      check(storage+' KeyU expands BOTH selected islands (4 faces) and ignores stray cursor on unselected Island D',afterU===4,{afterU});

      // 1d. Pressing KeyU again while cursor is on ALREADY-SELECTED Island A keeps all 4 faces (never shrinks to 2)!
      const pA=await project(mesh.hash,[-60,-60,0]);
      await page.mouse.move(pA[0],pA[1]);
      await page.keyboard.press('KeyU');
      await state();
      const afterU2=total(await state());
      check(storage+' repeated KeyU over already-selected island does not shrink multi-island selection',afterU2===4,{afterU2});

      // 1e. Hovering unselected Island D after connected expansion and pressing Shift+U adds Island D (4 -> 6 faces)!
      await page.mouse.move(pD[0],pD[1]);
      await page.keyboard.press('Shift+KeyU');
      await state();
      const afterShiftU=total(await state());
      check(storage+' Shift+KeyU over unselected Island D adds Island D (4 -> 6)',afterShiftU===6,{afterShiftU});

      // 1f. Double-click on Island D still selects ONLY Island D (2 faces)!
      await page.mouse.dblclick(pD[0],pD[1]);
      await state();
      const afterDbl=total(await state());
      check(storage+' double-click still selects only the clicked island (2 faces)',afterDbl===2,{afterDbl});

      // 1g. Real Alt+Left marquee drag in perspective view over Island A + B, ending cursor on Island D, then KeyU!
      //     Use a 2-subdivision grid for Island A and Island B so marquee selects a partial subset of each island.
      await clear();
      const multi=await call('mesh.create',{
        storage,
        vertices:[
          // Island 1 (left 2x1 strip, 4 tris)
          -120,-40,0, -80,-40,0, -40,-40,0,
          -120, 40,0, -80, 40,0, -40, 40,0,
          // Island 2 (middle 2x1 strip, 4 tris)
          -20,-40,0,  20,-40,0,  60,-40,0,
          -20, 40,0,  20, 40,0,  60, 40,0,
          // Island 3 (right 1x1 quad, 2 tris)
           90,-40,0, 140,-40,0, 140,40,0, 90,40,0,
        ],
        indices:[
          0,1,4, 0,4,3, 1,2,5, 1,5,4,
          6,7,10, 6,10,9, 7,8,11, 7,11,10,
          12,13,14, 12,14,15,
        ],
      });
      await call('view.set',{index:0,single:true,mode:'polygon',shading:'solid',focus:multi.hash});
      await call('scene.select',{ids:[multi.hash],mode:'polygon'});
      await call('diagnostics.frame',{frames:2});

      const mStart=await project(multi.hash,[-60,-10,0]);
      const mEnd=await project(multi.hash,[0,10,0]);
      await altMarquee(mStart,mEnd);
      const partialCount=total(await state());
      check(storage+' Alt+drag marquee in perspective solid selects partial triangles of Islands 1 and 2',partialCount>=2&&partialCount<8,{partialCount});

      const pRight=await project(multi.hash,[115,0,0]);
      await page.mouse.move(pRight[0],pRight[1]);
      await page.keyboard.press('KeyU');
      await state();
      const expandedCount=total(await state());
      check(storage+' KeyU after partial multi-island marquee expands full Islands 1+2 (8 tris) even with cursor over Island 3',expandedCount===8,{expandedCount,partialCount});

      // 1h. Wireframe mode: polygon marquee selects crossing triangle, AND KeyU does NOT accidentally select unrelated Island 3!
      await call('view.set',{index:2,single:true,mode:'polygon',shading:'wireframe',focus:multi.hash});
      await call('scene.select',{ids:[multi.hash],mode:'polygon'});
      await call('diagnostics.frame',{frames:2});
      const w0=await project(multi.hash,[-105,-5,0]);
      const w1=await project(multi.hash,[-95,5,0]);
      const wRect=[Math.min(w0[0],w1[0]),Math.min(w0[1],w1[1]),Math.max(w0[0],w1[0]),Math.max(w0[1],w1[1])];
      const wRes=await call('selection.rectangle',{rect:wRect});
      const wCount=wRes.counts.reduce((a,b)=>a+b,0);
      check(storage+' wireframe polygon marquee selects crossing polygon interior',wCount>=1&&wCount<=2,{wCount,wRect});
      await page.mouse.move(20,20);
      await page.keyboard.press('KeyU');
      await state();
      const wAfterU=total(await state());
      check(storage+' wireframe KeyU expands ONLY Island 1 (4 tris), not unrelated islands',wAfterU===4,{wAfterU});

      // 1i. Vertex & Edge modes: multi-island KeyU expansion also preserves all touched islands!
      await call('view.set',{index:2,single:true,mode:'vertex',shading:'solid-wire',focus:multi.hash});
      await call('scene.select',{ids:[multi.hash],mode:'vertex',components:[0,6]});
      await page.mouse.move(pRight[0],pRight[1]);
      await page.keyboard.press('KeyU');
      await state();
      const vAfterU=total(await state());
      check(storage+' vertex mode KeyU expands BOTH selected islands (12 vertices)',vAfterU===12,{vAfterU});

      // 1j. Overlay occlusion: selected back quad (z=+0.05) behind thin unselected front quad (z=0) must NOT bleed orange!
      await clear();
      const stack=await call('mesh.create',{
        storage,
        vertices:[
          // Unselected front quad at z=0 (closer to -Z perspective camera)
          -60,-60,0, 60,-60,0, 60,60,0, -60,60,0,
          // Selected back quad right behind at z=+0.05
          -60,-60,0.05, 60,-60,0.05, 60,60,0.05, -60,60,0.05,
        ],
        indices:[0,1,2, 0,2,3, 4,5,6, 4,6,7],
      });
      await call('view.set',{index:0,single:true,mode:'polygon',shading:'solid-isoparms',focus:stack.hash});
      await call('scene.select',{ids:[stack.hash],mode:'polygon',components:[]});
      await call('diagnostics.frame',{frames:2});
      const centerPt=await project(stack.hash,[0,0,0]);
      const basePx=(await call('diagnostics.pixels',{points:[centerPt]})).colors[0];
      await call('scene.select',{ids:[stack.hash],mode:'polygon',components:[2,3]});
      await call('diagnostics.frame',{frames:2});
      const afterSelPx=(await call('diagnostics.pixels',{points:[centerPt]})).colors[0];
      const delta=Math.max(Math.abs(afterSelPx[0]-basePx[0]),Math.abs(afterSelPx[1]-basePx[1]),Math.abs(afterSelPx[2]-basePx[2]));
      check(storage+' occluded selected polygon behind thin front face does not bleed orange overlay',delta<=2,{basePx,afterSelPx,delta});
      await call('scene.select',{ids:[stack.hash],mode:'polygon',components:[0,1]});
      await call('diagnostics.frame',{frames:2});
      const frontSelPx=(await call('diagnostics.pixels',{points:[centerPt]})).colors[0];
      const frontDelta=Math.max(Math.abs(frontSelPx[0]-basePx[0]),Math.abs(frontSelPx[1]-basePx[1]),Math.abs(frontSelPx[2]-basePx[2]));
      check(storage+' selecting the front face visibly highlights the tested pixel (positive control)',frontDelta>=20,{basePx,frontSelPx,frontDelta});
    }
    await clear();
    return {pass:true,checks,timings};
  }catch(e){
    await page.keyboard.up('Alt').catch(()=>{});
    await page.keyboard.up('Shift').catch(()=>{});
    await page.mouse.up().catch(()=>{});
    return {pass:false,checks,timings,error:e.stack};
  }
}

if(process.argv[1]===fileURLToPath(import.meta.url)){
  let browser,server;
  const report={pass:false,errors:[],consoleErrors:[]};
  try{
    server=await serve();
    browser=await chromium.launch({
      headless:process.argv.includes('--headless'),
      channel:'chromium',
      executablePath:process.env.FRAME_BROWSER,
      ignoreDefaultArgs:['--enable-unsafe-swiftshader'],
      args:['--enable-unsafe-webgpu','--disable-background-timer-throttling','--disable-renderer-backgrounding'],
    });
    const context=await browser.newContext({viewport:{width:1280,height:900},deviceScaleFactor:Number(process.env.FRAME_DPR||1),serviceWorkers:'block'});
    const page=await context.newPage();
    page.on('pageerror',e=>report.errors.push(e.stack));
    page.on('console',m=>{if(m.type()==='error')report.consoleErrors.push(m.text());});
    await page.goto(server.url+'/index.html');
    await ready(page);
    report.adapter=await page.evaluate(()=>{const a=frameEngine.renderer.device.adapterInfo;return a?{vendor:a.vendor,architecture:a.architecture,device:a.device,description:a.description,isFallbackAdapter:a.isFallbackAdapter}:null;});
    if(!report.adapter||report.adapter.isFallbackAdapter!==false||!['vendor','architecture','device','description'].some(k=>typeof report.adapter[k]==='string'&&report.adapter[k].trim())||/swiftshader|llvmpipe|software/i.test(JSON.stringify(report.adapter)))throw Error('Hardware WebGPU required');
    await page.evaluate(()=>{
      window.__pmGPU=[];window.__pmLost=null;
      frameEngine.renderer.device.lost.then(i=>__pmLost={reason:i.reason,message:i.message});
      frameEngine.renderer.device.addEventListener('uncapturederror',e=>__pmGPU.push(e.error.message));
      frameEngine.renderer.device.pushErrorScope('validation');
    });
    Object.assign(report,await polygonMarqueeConnectedChecks(page));
    report.gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:__pmGPU,lost:__pmLost}));
    report.pass&&=!report.errors.length&&!report.consoleErrors.length&&!report.gpu.validation&&!report.gpu.uncaptured.length&&!report.gpu.lost;
  }catch(e){report.error=e.stack;report.pass=false;}
  finally{
    report.indexSHA256=createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex');
    await mkdir(new URL('results/',import.meta.url),{recursive:true});
    await writeFile(new URL('results/polygon-marquee-connected-browser.json',import.meta.url),JSON.stringify(report,null,2));
    console.log(JSON.stringify(report,null,2));
    await browser?.close();
    await server?.close();
    process.exitCode=report.pass?0:1;
  }
}
