#!/usr/bin/env node
/**
 * Frame release E2E gate. Node >=22; no dependencies/GPU for --dry-run.
 *   node tests/pro-w3h-visual-e2e-harness.mjs --dry-run
 *   node tests/pro-w3h-visual-e2e-harness.mjs --mode=all --out="C:/Frame results"
 *   node tests/pro-w3h-visual-e2e-harness.mjs --mode=web --scene=models/car.hash
 * Live Web requires the repository's pinned Playwright (npm ci) and Chrome.
 * All models/*.hash and tests/scenes/*.hash are discovered recursively by default,
 * including optional pro-*.hash. Repeat --scene=... to run an explicit subset.
 * Outputs go to a fresh OS temp directory unless --out is supplied. No fixtures,
 * application sources, user browser profiles, or user runtime caches are changed.
 *
 * Source contracts: native/src/app_frame/main.cpp, tests/native-shared.mjs,
 * tests/{surface-wire-stability,plain-polygon-lines}-browser.mjs, tools/browser.mjs.
 * --wire means lines ONLY; compare --solid-wire against --solid for overlay
 * isolation. The shipped CLI spells Render Isoparms --render-iso. --count=0 is
 * NOT empty: use scene.new. PNG bytes cannot prove absence of internal GPU NaNs.
 */
import assert from 'node:assert/strict';
import {access, copyFile, mkdir, mkdtemp, readFile, readdir, realpath, rm, stat, writeFile} from 'node:fs/promises';
import {createReadStream} from 'node:fs';
import {createHash} from 'node:crypto';
import {spawn} from 'node:child_process';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {basename, dirname, extname, isAbsolute, join, relative, resolve, sep} from 'node:path';
import {fileURLToPath} from 'node:url';
import {deflateSync, inflateSync} from 'node:zlib';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const MODES = [
  {id:'solid', native:['--solid'], web:'solid'},
  {id:'wire', native:['--wire'], web:'wireframe'},
  {id:'solid-wire', native:['--solid-wire'], web:'solid-wire'},
  {id:'isoparms', native:['--isoparms'], web:'solid-isoparms'},
  {id:'render', native:['--render'], web:'render'},
  // --render also prevents the non-DXR screenshot startup path skipping Streamline.
  {id:'render-wire', native:['--render','--render-wire'], web:'render-wire'},
  {id:'render-isoparms', native:['--render','--render-iso'], web:'render-isoparms'},
  {id:'quad', native:['--solid','--quad'], web:'solid', quad:true},
];
const COUNTS = [10000, 100000, 500000];
// Provisional smoke ceilings, NOT measured RTX baselines. Calibration is explicit.
const DEFAULT_BUDGETS = {
  native: {
    solid: {'10000':{gpuMs:16.67,cpuMs:16.67,minHiZPercent:0.1},'100000':{gpuMs:33.34,cpuMs:33.34,minHiZPercent:0.1},'500000':{gpuMs:66.67,cpuMs:50,minHiZPercent:0.1}},
    render: {'10000':{gpuMs:50,cpuMs:33.34,minHiZPercent:0.1},'100000':{gpuMs:100,cpuMs:50,minHiZPercent:0.1},'500000':{gpuMs:200,cpuMs:100,minHiZPercent:0.1}},
  },
  web: {cpuP95Ms:100, gpuP95Ms:100},
  regressionPercent:25,
};
const PIXEL = {delta:4, minChanged:8, lineRadius:2, maxPngBytes:256*1024*1024};
const REQUIRED_SCENES = ['models/car.hash','tests/scenes/october26-cube.hash','tests/scenes/spline-surface-zoo.hash'];
const children = new Set();
const terminationPromises = new WeakMap();
let interrupted = false;
let processCleanupFailure = null;
const posix = p => p.split(sep).join('/');
const digest = data => createHash('sha256').update(data).digest('hex');
const exists = async p => {try {await access(p); return true;} catch {return false;}};
const finite = (n, label, min=0) => {assert.ok(typeof n==='number' && Number.isFinite(n) && n>=min, `${label}: invalid number ${n}`); return n;};
const errorInfo = e => ({name:e.name, message:e.message, code:e.code, stack:e.stack});
function blocked(message) {return Object.assign(new Error(message), {code:'BLOCKED'});}
function alive() {
  if (interrupted) throw new Error('Run interrupted; hardware qualification incomplete');
  if (processCleanupFailure) throw new Error('Previous process cleanup is unresolved; refusing another hardware launch: '+processCleanupFailure);
}
async function fileIdentity(path) {
  const s = await stat(path), h = createHash('sha256');
  for await (const chunk of createReadStream(path)) h.update(chunk);
  return {bytes:s.size, sha256:h.digest('hex')};
}
function slug(path) {return basename(path,'.hash').replace(/[^a-zA-Z0-9_-]+/g,'-')+'-'+digest(path).slice(0,8);}
function parseArgs(argv) {
  const o = {mode:'all', dryRun:false, scenes:[], frames:90, timeoutMs:180000,
    headed:false, debugGpu:false, nativeSize:{width:1440,height:860}, webSize:{width:1440,height:860}};
  for (const arg of argv) {
    if (arg==='--dry-run') o.dryRun=true;
    else if (arg==='--help' || arg==='-h') o.help=true;
    else if (arg==='--headed') o.headed=true;
    else if (arg==='--debug-gpu') o.debugGpu=true;
    else {
      const m = /^--([a-z-]+)=(.+)$/.exec(arg);
      assert.ok(m, `Unknown/incomplete option ${arg}; use --help`);
      const [,key,value] = m;
      if (key==='mode') {assert.ok(['native','web','all'].includes(value),'--mode=native|web|all'); o.mode=value;}
      else if (key==='scene') o.scenes.push(value);
      else if (['native','standalone','browser','out','budgets','baseline'].includes(key)) o[key]=resolve(value);
      else if (['frames','timeout-ms'].includes(key)) {
        assert.match(value,/^\d+$/,`--${key} must be an integer`);
        const n = Number(value); assert.ok(Number.isSafeInteger(n),`--${key} out of range`);
        if (key==='frames') {assert.ok(n>=30 && n<=10000,'--frames must be 30..10000 (15 warm-up frames)'); o.frames=n;}
        else {assert.ok(n>=1000 && n<=3600000,'--timeout-ms must be 1000..3600000'); o.timeoutMs=n;}
      } else if (key==='native-size' || key==='web-size') {
        const s=/^(\d+)x(\d+)$/.exec(value); assert.ok(s,`--${key}=WIDTHxHEIGHT`);
        const [width,height]=s.slice(1).map(Number);
        assert.ok(width>=320 && height>=240 && width*height<=16777216,`Invalid --${key}`);
        o[key==='native-size'?'nativeSize':'webSize']={width,height};
      } else throw new Error(`Unknown option --${key}`);
    }
  }
  return o;
}
function help() {
  console.log(`Frame visual E2E harness (Node >=22)
  --dry-run                 CPU self-tests + exact launch plan; no GPU claims
  --mode=native|web|all      default all; live qualification requires Windows RTX
  --scene=PATH               repeat for a subset; default all HASH under models/tests/scenes
  --native=EXE               or FRAME_NATIVE_DESKTOP; build EXE / Frame.exe auto-discovery
  --standalone=Frame.exe     isolated single-file cold starts (default repo Frame.exe)
  --browser=CHROME           or FRAME_BROWSER; otherwise installed Chrome channel
  --out=DIR                  new run subdirectory under DIR (default OS temp)
  --frames=90                native captures/benchmarks; at least 30
  --timeout-ms=180000        per native process / Web load, mode or pane; bounded cleanup
  --native-size=1440x860     expected PHYSICAL benchmark size; follows OS DPI, not a resize flag
  --web-size=1440x860        Chrome CSS window at DPR 1; viewport-only size also recorded
  --budgets=JSON             complete DEFAULT_BUDGETS schema, shown by --dry-run
  --baseline=REPORT.json     require same GPU, dimensions, fixture bytes; default +25% maximum
  --headed                  show isolated Chrome; no attachment to existing tabs
  --debug-gpu               request native debug layer (requires installed debug tools)
Exit: 0 pass, 1 observed failure, 2 blocked, 130 interrupted.
Native visual pairs use progressive --dlss-off for reproducible pixels; separate
10k/100k/500k Render benchmarks and cold starts require active DXR + DLSS-RR.
Missing hardware, timestamp queries, telemetry, frames, or RR never count as PASS.`);
}
async function walk(dir, predicate=()=>true) {
  const out=[];
  if (!await exists(dir)) return out;
  for (const d of (await readdir(dir,{withFileTypes:true})).sort((a,b)=>a.name<b.name?-1:a.name>b.name?1:0)) {
    const p=join(dir,d.name);
    if (d.isDirectory()) out.push(...await walk(p,predicate));
    else if (d.isFile() && predicate(p)) out.push(p); // Do not follow symlinks.
  }
  return out;
}
async function discoverScenes(o) {
  const paths=o.scenes.length ? o.scenes.map(p=>resolve(ROOT,p)) : [
    ...await walk(join(ROOT,'models'),p=>extname(p).toLowerCase()==='.hash'),
    ...await walk(join(ROOT,'tests/scenes'),p=>extname(p).toLowerCase()==='.hash'),
  ];
  const scenes=[];
  for (const p of [...new Set(paths)].sort()) {
    const actual=await realpath(p), rel=relative(ROOT,actual);
    assert.ok(rel && !rel.startsWith('..'+sep) && !isAbsolute(rel) && rel!=='..','Scenes must be within the repository (same-origin Web load)');
    assert.equal(extname(actual).toLowerCase(),'.hash',`Not a HASH fixture: ${p}`);
    const identity=await fileIdentity(actual); assert.ok(identity.bytes>0,`Empty fixture ${rel}`);
    scenes.push({path:actual, relative:posix(rel), id:slug(rel), ...identity});
  }
  assert.ok(scenes.length,'No HASH fixtures found');
  if (!o.scenes.length) for (const p of REQUIRED_SCENES) assert.ok(scenes.some(s=>s.relative===p),`Required fixture missing: ${p}`);
  return scenes;
}
function validateBudgets(b) {
  assert.deepEqual(Object.keys(b).sort(),['native','regressionPercent','web']);
  assert.deepEqual(Object.keys(b.native).sort(),['render','solid']);
  for (const mode of ['solid','render']) {
    assert.deepEqual(Object.keys(b.native[mode]).sort(),COUNTS.map(String).sort());
    for (const count of COUNTS) {
      const x=b.native[mode][count]; assert.deepEqual(Object.keys(x).sort(),['cpuMs','gpuMs','minHiZPercent']);
      finite(x.gpuMs,'GPU budget',0.001); finite(x.cpuMs,'CPU budget',0.001);
      finite(x.minHiZPercent,'Hi-Z budget'); assert.ok(x.minHiZPercent<=100);
    }
  }
  assert.deepEqual(Object.keys(b.web).sort(),['cpuP95Ms','gpuP95Ms']);
  finite(b.web.cpuP95Ms,'Web CPU budget',0.001); finite(b.web.gpuP95Ms,'Web GPU budget',0.001);
  finite(b.regressionPercent,'regressionPercent'); assert.ok(b.regressionPercent<=100);
  return b;
}

// Small checked PNG implementation: WIC and Chromium emit non-interlaced 8-bit
// RGB/RGBA; also handle 8-bit grayscale/gray-alpha/palette, all five row filters.
const CRC_TABLE=Uint32Array.from({length:256},(_,n)=>{let c=n;for(let k=0;k<8;k++)c=(c&1)?0xedb88320^(c>>>1):c>>>1;return c>>>0;});
function crc32(bytes) {let c=0xffffffff;for(const b of bytes)c=CRC_TABLE[(c^b)&255]^(c>>>8);return (c^0xffffffff)>>>0;}
const PNG_SIGNATURE=Buffer.from([137,80,78,71,13,10,26,10]);
function paeth(a,b,c) {const p=a+b-c,pa=Math.abs(p-a),pb=Math.abs(p-b),pc=Math.abs(p-c);return pa<=pb&&pa<=pc?a:pb<=pc?b:c;}
export function decodePng(bytes) {
  assert.ok(Buffer.isBuffer(bytes) && bytes.length>=33 && bytes.length<=PIXEL.maxPngBytes,'Invalid PNG length');
  assert.ok(bytes.subarray(0,8).equals(PNG_SIGNATURE),'Invalid PNG signature');
  let off=8, width, height, color, channels, palette, transparency, ended=false, hadIdat=false, idatClosed=false;
  const packed=[];
  while(off<bytes.length) {
    assert.ok(off+12<=bytes.length,'Truncated PNG chunk');
    const len=bytes.readUInt32BE(off),type=bytes.toString('ascii',off+4,off+8),end=off+12+len;
    assert.ok(end<=bytes.length,'PNG chunk exceeds file');
    const data=bytes.subarray(off+8,off+8+len);
    assert.equal(crc32(bytes.subarray(off+4,off+8+len)),bytes.readUInt32BE(off+8+len),`PNG ${type} CRC mismatch`);
    if (off===8) assert.equal(type,'IHDR','IHDR must be first');
    if (type==='IHDR') {
      assert.equal(width,undefined,'Duplicate IHDR'); assert.equal(len,13);
      width=data.readUInt32BE(0); height=data.readUInt32BE(4); color=data[9];
      assert.ok(width>0&&height>0&&width*height<=16777216,'PNG dimensions exceed bounded readback');
      assert.equal(data[8],8,'PNG bit depth must be 8');
      assert.ok(data[10]===0&&data[11]===0&&data[12]===0,'Unsupported PNG compression/filter/interlace');
      channels=({0:1,2:3,3:1,4:2,6:4})[color]; assert.ok(channels,'Unsupported PNG color type');
    } else if (type==='PLTE') {assert.ok(len>0&&len<=768&&len%3===0); palette=data;}
    else if (type==='tRNS') transparency=data;
    else if (type==='IDAT') {assert.ok(!idatClosed,'Nonconsecutive IDAT chunks'); hadIdat=true; packed.push(data);}
    else if (type==='IEND') {assert.equal(len,0); assert.equal(end,bytes.length,'Trailing PNG bytes'); ended=true; break;}
    else {assert.ok(type[0]===type[0].toLowerCase(),`Unsupported critical PNG chunk ${type}`);}
    if (hadIdat&&type!=='IDAT') idatClosed=true;
    off=end;
  }
  assert.ok(ended&&packed.length,'PNG missing IEND/IDAT');
  if (color===3) assert.ok(palette,'Indexed PNG without palette');
  const stride=width*channels, expected=(stride+1)*height;
  const raw=inflateSync(Buffer.concat(packed),{maxOutputLength:expected});
  assert.equal(raw.length,expected,'PNG decompressed size mismatch');
  const scan=Buffer.alloc(stride*height),rgba=Buffer.alloc(width*height*4);
  for(let y=0;y<height;y++) {
    const filter=raw[y*(stride+1)]; assert.ok(filter<=4,'Unknown PNG row filter');
    for(let x=0;x<stride;x++) {
      const i=y*stride+x,a=x>=channels?scan[i-channels]:0,b=y?scan[i-stride]:0,c=y&&x>=channels?scan[i-stride-channels]:0;
      const predictor=filter===0?0:filter===1?a:filter===2?b:filter===3?Math.floor((a+b)/2):paeth(a,b,c);
      scan[i]=(raw[y*(stride+1)+1+x]+predictor)&255;
    }
  }
  for(let p=0;p<width*height;p++) {
    const i=p*channels,j=p*4;
    if(color===6||color===2) {
      rgba[j]=scan[i];rgba[j+1]=scan[i+1];rgba[j+2]=scan[i+2];rgba[j+3]=color===6?scan[i+3]:255;
      if(color===2&&transparency?.length===6&&[0,1,2].every(k=>scan[i+k]===transparency.readUInt16BE(k*2)))rgba[j+3]=0;
    } else if(color===0||color===4) {
      rgba[j]=rgba[j+1]=rgba[j+2]=scan[i];rgba[j+3]=color===4?scan[i+1]:255;
      if(color===0&&transparency?.length===2&&scan[i]===transparency.readUInt16BE(0))rgba[j+3]=0;
    } else {
      const n=scan[i]; assert.ok(n*3+2<palette.length,'PNG palette index out of bounds');
      rgba[j]=palette[n*3];rgba[j+1]=palette[n*3+1];rgba[j+2]=palette[n*3+2];rgba[j+3]=transparency?.[n]??255;
    }
  }
  return {width,height,rgba};
}
function pngChunk(type,data) {const name=Buffer.from(type),head=Buffer.alloc(4),tail=Buffer.alloc(4);head.writeUInt32BE(data.length);tail.writeUInt32BE(crc32(Buffer.concat([name,data])));return Buffer.concat([head,name,data,tail]);}
function encodePng(im,filter=0,color=6,split=false) {
  const n=color===2?3:4,stride=im.width*n,raw=Buffer.alloc((stride+1)*im.height),scan=Buffer.alloc(stride*im.height);
  for(let p=0;p<im.width*im.height;p++)for(let k=0;k<n;k++)scan[p*n+k]=im.rgba[p*4+k];
  for(let y=0;y<im.height;y++) {
    raw[y*(stride+1)]=filter;
    for(let x=0;x<stride;x++) {
      const i=y*stride+x,a=x>=n?scan[i-n]:0,b=y?scan[i-stride]:0,c=y&&x>=n?scan[i-stride-n]:0;
      raw[y*(stride+1)+1+x]=(scan[i]-(filter===0?0:filter===1?a:filter===2?b:filter===3?Math.floor((a+b)/2):paeth(a,b,c))+256)&255;
    }
  }
  const ihdr=Buffer.alloc(13);ihdr.writeUInt32BE(im.width,0);ihdr.writeUInt32BE(im.height,4);ihdr[8]=8;ihdr[9]=color;
  const compressed=deflateSync(raw),cut=Math.floor(compressed.length/2);
  return Buffer.concat([PNG_SIGNATURE,pngChunk('IHDR',ihdr),...(split?[pngChunk('IDAT',compressed.subarray(0,cut)),pngChunk('IDAT',compressed.subarray(cut))]:[pngChunk('IDAT',compressed)]),pngChunk('IEND',Buffer.alloc(0))]);
}
function crop(im,x,y,width,height) {
  assert.ok(x>=0&&y>=0&&width>0&&height>0&&x+width<=im.width&&y+height<=im.height,'Invalid image crop');
  const rgba=Buffer.alloc(width*height*4);
  for(let row=0;row<height;row++)im.rgba.copy(rgba,row*width*4,((y+row)*im.width+x)*4,((y+row)*im.width+x+width)*4);
  return {width,height,rgba};
}
function pixelStats(im) {
  let lo=255,hi=0,sum=0,sum2=0,transparent=0,neon=0,salt=0;
  const bins=new Map(),n=im.width*im.height;
  for(let i=0;i<im.rgba.length;i+=4) {
    const [r,g,b,a]=im.rgba.subarray(i,i+4),l=.2126*r+.7152*g+.0722*b;
    lo=Math.min(lo,r,g,b);hi=Math.max(hi,r,g,b);sum+=l;sum2+=l*l;
    if(a<250)transparent++;
    if(r>245&&b>245&&g<10||g>245&&r<10&&b<10)neon++;
    const k=((r>>3)<<10)|((g>>3)<<5)|(b>>3);bins.set(k,(bins.get(k)||0)+1);
  }
  // Isolated black/white impulses surrounded by agreement: a corruption proxy,
  // not a proof about internal floating-point radiance or legitimate bright maps.
  for(let y=1;y<im.height-1;y++)for(let x=1;x<im.width-1;x++) {
    const i=(y*im.width+x)*4,c=im.rgba[i];
    if(!((c<2||c>253)&&Math.abs(c-im.rgba[i+1])<2&&Math.abs(c-im.rgba[i+2])<2))continue;
    const ns=[i-4,i+4,i-im.width*4,i+im.width*4].map(j=>(im.rgba[j]+im.rgba[j+1]+im.rgba[j+2])/3);
    if(Math.max(...ns)-Math.min(...ns)<8&&Math.abs(c-ns[0])>100)salt++;
  }
  return {width:im.width,height:im.height,min:lo,max:hi,meanLuma:sum/n,variance:Math.max(0,sum2/n-(sum/n)**2),
    colorBins:bins.size,dominantFraction:Math.max(...bins.values())/n,transparentFraction:transparent/n,neonFraction:neon/n,impulseFraction:salt/n};
}
function imageProblems(im,{empty=false}={}) {
  const s=pixelStats(im),problems=[];
  if(im.width<16||im.height<16)problems.push('undersized frame');
  if(!empty&&(s.colorBins<2||s.variance<.2||s.max-s.min<8))problems.push('empty/one-color frame');
  if(s.transparentFraction>.01)problems.push('unexpected transparent viewport');
  if(s.neonFraction>.98)problems.push('full-frame error-color artifact');
  if(s.impulseFraction>.02)problems.push('excess isolated black/white corruption candidates');
  return {stats:s,problems};
}
function diffImages(a,b,threshold=PIXEL.delta) {
  assert.ok(a.width===b.width&&a.height===b.height,'Image dimensions changed');
  const mask=new Uint8Array(a.width*a.height);let changed=0,sum=0,max=0;
  for(let p=0;p<mask.length;p++) {
    const i=p*4,d=Math.max(...[0,1,2].map(k=>Math.abs(a.rgba[i+k]-b.rgba[i+k])));
    sum+=d;max=Math.max(max,d);if(d>threshold){mask[p]=1;changed++;}
  }
  return {mask,changed,ratio:changed/mask.length,meanDelta:sum/mask.length,maxDelta:max};
}
function dilate(mask,width,height,radius) {
  const out=new Uint8Array(mask.length);
  for(let y=0;y<height;y++)for(let x=0;x<width;x++)if(mask[y*width+x]) {
    for(let yy=Math.max(0,y-radius);yy<=Math.min(height-1,y+radius);yy++)
      for(let xx=Math.max(0,x-radius);xx<=Math.min(width-1,x+radius);xx++)out[yy*width+xx]=1;
  }
  return out;
}
function strokeSupport(im) {
  const mask=new Uint8Array(im.width*im.height),w=im.width,h=im.height;
  const colorDelta=(a,b)=>Math.max(Math.abs(im.rgba[a]-im.rgba[b]),Math.abs(im.rgba[a+1]-im.rgba[b+1]),Math.abs(im.rgba[a+2]-im.rgba[b+2]));
  // Independent oracle from wire-ONLY pixels, never the Solid/overlay difference.
  // Opposite neighbors agreeing around a contrasting center locate thin strokes.
  for(let y=3;y<h-3;y++)for(let x=3;x<w-3;x++) {
    const p=y*w+x,i=p*4;
    for(const [dx,dy] of [[3,0],[0,3],[2,2],[2,-2]]) {
      const a=((y-dy)*w+x-dx)*4,b=((y+dy)*w+x+dx)*4;
      if(colorDelta(a,b)<=12&&Math.min(colorDelta(i,a),colorDelta(i,b))>=5){mask[p]=1;break;}
    }
  }
  return dilate(mask,w,h,PIXEL.lineRadius);
}
export function overlayDifference(solid,overlay,wire,background) {
  assert.ok(wire.width===solid.width&&wire.height===solid.height,'Wire control dimensions changed');
  // The actual wire-only minus geometry-free background signal also covers
  // dense/subpixel wires, junctions and clipped strokes. Sparse morphology is
  // only an infrastructure control when no background argument is supplied.
  const d=diffImages(solid,overlay),support=background?
    dilate(diffImages(wire,background,2).mask,wire.width,wire.height,PIXEL.lineRadius):strokeSupport(wire);
  let outside=0,covered=0;const samples=[];
  for(let p=0;p<support.length;p++) {
    covered+=support[p];
    if(d.mask[p]&&!support[p]) {outside++;if(samples.length<8)samples.push([p%solid.width,Math.floor(p/solid.width)]);}
  }
  return {changed:d.changed,ratio:d.ratio,offLinePixels:outside,offLineSamples:samples,lineSupportFraction:covered/support.length,
    deltaThreshold:PIXEL.delta,dilationPixels:PIXEL.lineRadius,oracle:background?'wire-minus-independent-background':'sparse-stroke-self-test'};
}
function quadPanels(im) {
  const x=Math.floor(im.width/2),y=Math.floor(im.height/2);
  return [crop(im,0,0,x,y),crop(im,x,0,im.width-x,y),crop(im,0,y,x,im.height-y),crop(im,x,y,im.width-x,im.height-y)];
}

export function parseTelemetry(text,{benchmark=false,stress=true}={}) {
  const adapterLine=/\[DX12\] Adapter:\s*(.*?)\s*\|.*MeshShaders=(\d).*EnhancedBarriers=(\d).*DXR1\.1=(\d)/.exec(text);
  const out={adapter:adapterLine?.[1]??null,meshShaders:adapterLine?adapterLine[2]==='1':null,
    enhancedBarriers:adapterLine?adapterLine[3]==='1':null,dxrSupported:adapterLine?adapterLine[4]==='1':null,
    rrSupported:/\[Streamline\] Ready:.*\bDLSS-RR=1\b/.test(text),dxrActive:false,rrActive:false};
  const dxr=/DXR PathTracer:\s*([^|\r\n]+)\|\s*(\d+)x(\d+)\s*->\s*(\d+)x(\d+)\s*\|\s*(\d+) spp\s*\|\s*Streamline:\s*([^\r\n]*)/.exec(text);
  if(dxr) Object.assign(out,{dxrActive:true,rrActive:/\bDLSS-RR\b/.test(dxr[1]),denoiser:dxr[1].trim(),
    renderWidth:+dxr[2],renderHeight:+dxr[3],outputWidth:+dxr[4],outputHeight:+dxr[5],samples:+dxr[6],streamline:dxr[7].trim()});
  if(!benchmark) return out;
  const header=/=== FRAME NATIVE DX12 BENCHMARK \((\d+) OBJECTS \/ (\d+) INSTANCES @ (\d+)x(\d+)\) ===/.exec(text);
  assert.ok(header,'Missing native benchmark header');
  const number=label=>{
    const m=new RegExp(label+':\\s*([^\\s]+) ms').exec(text);assert.ok(m,`Missing ${label}`);
    assert.match(m[1],/^(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?$/,`${label} is not finite numeric telemetry`);
    return finite(Number(m[1]),label,0.000001);
  };
  const drawn=/Drawn instances:\s*(\d+) \(P1=(\d+), P2=(\d+), OccludedRetest=(\d+)\) \| VisMeshlets=(\d+)/.exec(text);
  assert.ok(drawn,'Missing complete instance/Hi-Z counters');
  Object.assign(out,{objects:+header[1],instances:+header[2],width:+header[3],height:+header[4],gpuMs:number('Avg GPU frame'),cpuMs:number('Avg CPU submit'),
    drawn:+drawn[1],pass1:+drawn[2],pass2:+drawn[3],occludedRetest:+drawn[4],visibleMeshlets:+drawn[5]});
  for(const key of ['objects','instances','width','height','drawn','pass1','pass2','occludedRetest','visibleMeshlets']) assert.ok(Number.isSafeInteger(out[key])&&out[key]>=0,`Invalid ${key}`);
  assert.ok(out.width>0&&out.height>0,'Invalid benchmark extent');
  assert.equal(out.drawn,out.pass1+out.pass2,'Inconsistent drawn/pass counters');
  assert.ok(out.pass2<=out.occludedRetest,'Pass 2 exceeds occlusion retests');
  assert.ok(out.drawn<=out.instances,'Drawn count exceeds instances');
  if(stress) {
    const tested=out.pass1+out.occludedRetest;
    assert.ok(tested>0&&tested<=out.instances,'Invalid post-frustum Hi-Z denominator');
    out.hiZPercent=100*(out.occludedRetest-out.pass2)/tested;
    out.hiZMethod='100*(OccludedRetest-P2)/(P1+OccludedRetest); static opaque stress scene, post-frustum instances';
  } else {out.hiZPercent=null;out.hiZMethod='Not derived for a non-stress/translucent stock scene';}
  assert.ok(out.visibleMeshlets>0,'No meshlets rendered');
  if(!out.adapter) out.adapter=/^Adapter:\s*(.+)$/m.exec(text)?.[1]?.trim()??null;
  assert.ok(out.adapter,'Missing hardware adapter identity');
  return out;
}
function hardwareProblems(t,{render=false,rtx=true}={}) {
  const p=[];
  if(!t.adapter||/swiftshader|llvmpipe|lavapipe|software|basic render|\bWARP\b/i.test(t.adapter))p.push('Missing/unsupported hardware adapter');
  if(rtx&&!/RTX/i.test(t.adapter||''))p.push('RTX adapter required for this qualification profile');
  if(!t.meshShaders||!t.enhancedBarriers||!t.dxrSupported)p.push('Missing Mesh Shaders/Enhanced Barriers/DXR 1.1 capability evidence');
  if(render&&(!t.dxrActive||!t.rrActive||!t.rrSupported))p.push('Requested Render did not report active hardware DXR + DLSS-RR');
  return p;
}
function nativeScript(kind='scene') {
  const commands=[];
  if(kind==='empty'||kind==='stock')commands.push({tool:'scene.new',args:{}});
  if(kind==='stock')commands.push({tool:'stock.create',args:{kind:'car'}});
  // An isolated empty Group preserves the original cameras, origin and grid.
  // This is a separate process, so the authored fixture is never changed.
  if(kind==='background')commands.push(
    {tool:'scene.create',args:{type:'group',name:'W3H background control'},as:'blank'},
    {tool:'scene.isolate',args:{entity:{$ref:'blank.hash'}}});
  commands.push({tool:'animation.pause',args:{}},{tool:'scene.select',args:{ids:[],mode:'object'}},{tool:'view.set',args:{}},
    {tool:'scene.inspect',args:{}},{tool:'diagnostics.import',args:{}});
  return {op:'batch',commands,continueOnError:false};
}
function parseScriptResult(log,script) {
  const lines=log.split(/\r?\n/).filter(s=>s.startsWith('[frameAI] '));
  assert.equal(lines.length,1,'Expected one native AI batch receipt');
  const r=JSON.parse(lines[0].slice(10));assert.equal(r.ok,true,'Native AI script failed despite process exit');
  assert.equal(r.results?.length,script.commands.length,'Incomplete native AI batch');
  const data={};
  r.results.forEach((v,i)=>{
    assert.equal(v.ok,true,`Native ${script.commands[i].tool}: ${v.message}`);
    const value=typeof v.message==='string'&&/^[\[{]/.test(v.message.trim())?JSON.parse(v.message):v;
    data[script.commands[i].tool]=value;
  });
  const scene=data['scene.inspect'],imp=data['diagnostics.import'];
  assert.ok(Array.isArray(scene?.objects)&&scene.stats,'Missing native scene metrics');
  finite(scene.count,'native scene count'); assert.equal(imp.entityErrors,0,'Native import/generator errors');
  assert.equal(imp.entities,scene.count,'Native inspection counts disagree');
  return {scene,import:imp,view:data['view.set']};
}
function captureArgs({scene,mode,scriptPath,shotPath,frames,debugGpu=false,benchmark=false,count}) {
  const a=['--no-ui','--static-cam',`--frames=${frames}`];
  if(scene)a.push('--open='+scene);
  else a.push('--count='+String(count??1));
  a.push(...mode.native);
  if(mode.id.startsWith('render'))a.push(benchmark?'--dlss-quality':'--dlss-off');
  if(benchmark)a.push('--benchmark');
  if(debugGpu)a.push('--debug-gpu');
  if(scriptPath)a.push('--ai-script='+scriptPath);
  a.push('--screenshot='+shotPath);
  return a;
}
async function killTree(child) {
  if(!child.pid) return {attempted:false,success:true};
  if(terminationPromises.has(child))return terminationPromises.get(child);
  const pending=(async()=>{
    if(process.platform==='win32') {
      return await new Promise(resolveKill=>{
        let finished=false,timer;
        const killer=spawn(join(process.env.SystemRoot||'C:\\Windows','System32','taskkill.exe'),['/PID',String(child.pid),'/T','/F'],{windowsHide:true,stdio:'ignore'});
        const finish=result=>{
          if(finished)return;finished=true;clearTimeout(timer);
          if(!result.success) {
            // Killing only the parent does not establish that its descendants
            // stopped. Return that uncertainty to the supervisor explicitly.
            try {child.kill('SIGKILL');} catch {}
          }
          resolveKill({attempted:true,...result});
        };
        timer=setTimeout(()=>{try{killer.kill('SIGKILL');}catch{}killer.unref();finish({success:false,error:'taskkill cleanup deadline exceeded'});},5000);
        killer.once('error',e=>finish({success:false,error:e.message}));
        killer.once('close',(code,signal)=>finish({success:code===0||code===128,code,signal,...(code===128?{alreadyExited:true}:{}),...(code===0||code===128?{}:{error:`taskkill failed: code=${code} signal=${signal}`})}));
      });
    }
    try {process.kill(-child.pid,'SIGKILL');return {attempted:true,success:true};}
    catch(e) {
      // ESRCH means the isolated process group has already disappeared.
      if(e.code==='ESRCH')return {attempted:true,success:true,alreadyExited:true};
      try {child.kill('SIGKILL');}catch{}
      return {attempted:true,success:false,error:e.message};
    }
  })();
  terminationPromises.set(child,pending);
  return pending;
}
async function runProcess(executable,args,{cwd=ROOT,env=process.env,timeoutMs=180000,maxBytes=32*1024*1024}={}) {
  alive();const started=performance.now();
  const child=spawn(executable,args,{cwd,env,stdio:['ignore','pipe','pipe'],windowsHide:true,detached:process.platform!=='win32',shell:false});
  children.add(child);
  let stdout='',stderr='',length=0,timedOut=false,overflow=false,spawnError=null,heartbeat;
  let termination=null,hardTimer,drainTimer,closed=false,forcedSettlement=false,finishExit;
  const cleanup={requested:false,closeObserved:false,treeTerminated:null,unresolved:false};
  const exited=new Promise(resolveExit=>{finishExit=resolveExit;});
  const terminate=reason=>{
    if(termination)return; // A noisy child must not spawn one taskkill per chunk.
    cleanup.requested=true;cleanup.reason=reason;
    hardTimer=setTimeout(()=>{
      if(closed)return;
      forcedSettlement=true;cleanup.unresolved=true;
      cleanup.error='Process/stdio did not close within the 7 s cleanup grace';
      processCleanupFailure=`PID ${child.pid}: ${cleanup.error}`;
      try{child.kill('SIGKILL');}catch{}
      // Descendants can retain inherited pipes after the parent exits. Detach
      // the handles to allow the failed harness itself to finish its report.
      child.stdout.destroy();child.stderr.destroy();child.unref();
      finishExit({code:child.exitCode,signal:child.signalCode});
    },7000);
    termination=killTree(child).then(result=>{
      cleanup.treeTerminated=result.success;
      if(!result.success) {
        cleanup.unresolved=true;cleanup.error=result.error||'Process tree termination could not be verified';
        processCleanupFailure=`PID ${child.pid}: ${cleanup.error}`;
      }
      return result;
    });
  };
  const consume=which=>chunk=>{
    length+=Buffer.byteLength(chunk);
    if(length>maxBytes){overflow=true;terminate('output-limit');return;}
    if(which==='stdout')stdout+=chunk;else stderr+=chunk;
  };
  child.stdout.setEncoding('utf8');child.stderr.setEncoding('utf8');
  child.stdout.on('data',consume('stdout'));child.stderr.on('data',consume('stderr'));
  child.once('error',e=>{spawnError=errorInfo(e);});
  child.once('exit',()=>{
    // A native Agility relaunch or an accidental helper may inherit stdout.
    // Normal parent exit must not leave the harness awaiting pipe EOF forever.
    drainTimer=setTimeout(()=>{if(!closed)terminate('inherited-pipes');},5000);
  });
  child.once('close',(code,signal)=>{
    closed=true;cleanup.closeObserved=true;clearTimeout(hardTimer);clearTimeout(drainTimer);
    finishExit({code,signal});
  });
  const timer=setTimeout(()=>{timedOut=true;terminate('timeout');},timeoutMs);
  if(timeoutMs>30000)heartbeat=setInterval(()=>console.log(`[waiting] ${basename(executable)} ${Math.round((performance.now()-started)/1000)} s`),30000);
  try {
    const exit=await exited;
    if(termination)await termination; // killTree itself has a bounded deadline.
    return {...exit,stdout,stderr,timedOut,overflow,spawnError,cleanup,ms:performance.now()-started,executable,args,cwd};
  } finally {
    clearTimeout(timer);clearTimeout(hardTimer);clearTimeout(drainTimer);clearInterval(heartbeat);
    if(!forcedSettlement&&!cleanup.unresolved)children.delete(child);
  }
}
function processProblem(r) {
  if(r.spawnError)return `Could not launch: ${r.spawnError.message}`;
  if(r.cleanup?.unresolved)return 'Unresolved process cleanup: '+r.cleanup.error;
  if(r.timedOut)return 'Timed out; process tree terminated';
  if(r.overflow)return 'Diagnostic output exceeded bounded 32 MiB capture';
  if(r.cleanup?.reason==='inherited-pipes')return 'Parent exited with descendants retaining its diagnostic pipes';
  if(r.code!==0||r.signal)return `Process failed: code=${r.code} signal=${r.signal}`;
  if(/DXGI_ERROR_DEVICE_(?:REMOVED|HUNG|RESET)|D3D12 ERROR|GPU-based validation.*error|device removed|device hung|\b(?:NaN|Infinity)\b/i.test(r.stdout+'\n'+r.stderr))return 'Device failure, validation error, or non-finite numeric diagnostic';
  return null;
}
function makeRecorder(report) {
  return {
    check(id,pass,details={}) {
      report.checks.push({id,status:pass?'PASS':'FAIL',details});
      if(!pass)console.error(`[FAIL] ${id}: ${JSON.stringify(details).slice(0,800)}`);
      return pass;
    },
    note(id,details) {report.checks.push({id,status:'NOT_APPLICABLE',details});},
    async run(id,fn) {
      alive();console.log(`[run] ${id}`);const start=performance.now();
      try {const value=await fn();report.cases.push({id,status:'COMPLETE',ms:performance.now()-start});return value;}
      catch(e) {const status=e.code==='BLOCKED'?'BLOCKED':'FAIL';report.checks.push({id,status,error:errorInfo(e)});report.cases.push({id,status,ms:performance.now()-start});console.error(`[${status}] ${id}: ${e.message}`);return null;}
    },
  };
}
async function saveJson(path,data) {await mkdir(dirname(path),{recursive:true});await writeFile(path,JSON.stringify(data,null,2)+'\n');}
async function nativeRuntimeEnv(out) {
  // --open writes Frame/recent.txt and bundle extraction uses LOCALAPPDATA.
  // All runs share a private cache, never the interactive user's preferences.
  const appData=join(out,'native-runtime','appdata'),temp=join(out,'native-runtime','temp');
  await mkdir(appData,{recursive:true});await mkdir(temp,{recursive:true});
  const env={...process.env};
  for(const key of Object.keys(env))if(['LOCALAPPDATA','TEMP','TMP'].includes(key.toUpperCase()))delete env[key];
  return {...env,LOCALAPPDATA:appData,TEMP:temp,TMP:temp};
}
async function nativeCapture(executable,scene,mode,script,o,out,rec,caseId,extra={}) {
  const dir=join(out,'native',caseId);await mkdir(dir,{recursive:true});
  const scriptPath=join(dir,'probe.json'),shotPath=join(dir,'viewport.png');await saveJson(scriptPath,script);
  const args=captureArgs({scene:scene?.path,mode,scriptPath,shotPath,frames:o.frames,debugGpu:o.debugGpu,...extra});
  const env=extra.env??await nativeRuntimeEnv(out);
  const r=await runProcess(executable,args,{timeoutMs:o.timeoutMs,env,...extra});
  await writeFile(join(dir,'stdout.log'),r.stdout);await writeFile(join(dir,'stderr.log'),r.stderr);
  await saveJson(join(dir,'process.json'),{...r,stdout:undefined,stderr:undefined});
  const p=processProblem(r);assert.equal(p,null,p||undefined);
  assert.ok(await exists(shotPath),'Native reported no readable screenshot');
  const image=decodePng(await readFile(shotPath));
  const receipt=parseScriptResult(r.stdout,script),empty=script.commands[0].tool==='scene.new'&&!script.commands.some(c=>c.tool==='stock.create');
  const background=script.commands.some(c=>c.tool==='scene.isolate');
  if(empty)assert.equal(receipt.scene.count,0,'Empty scene must contain zero entities, not the default hero');
  assert.equal(receipt.view?.single,!mode.quad,'Native API did not observe the requested single/Quad layout');
  const visual=imageProblems(image,{empty:empty||background}),telemetry=parseTelemetry(r.stdout,{benchmark:extra.benchmark,stress:extra.stress??true});
  if(scene&&!background)rec.check(caseId+'/renderable-content',
    receipt.scene.stats.triangles>0||receipt.scene.objects.some(x=>x.spline?.segments>0),
    {stats:receipt.scene.stats,reason:'A nonempty HASH that became helpers/unsupported plugin records cannot qualify as a rendered scene'});
  rec.check(caseId+'/pixels',visual.problems.length===0,visual);
  rec.check(caseId+'/hardware',hardwareProblems(telemetry,{render:!!extra.benchmark&&mode.id.startsWith('render')}).length===0,
    {problems:hardwareProblems(telemetry,{render:!!extra.benchmark&&mode.id.startsWith('render')}),telemetry});
  await saveJson(join(dir,'observation.json'),{receipt,visual,telemetry,scene,mode:mode.id,screenshot:shotPath});
  return {image,receipt,visual,telemetry,screenshot:shotPath,processMs:r.ms};
}
function imageComparisons(captures,rec,prefix,hasSurfaces) {
  const get=id=>captures.get(id)?.image;
  for(const required of MODES.map(m=>m.id))rec.check(prefix+'/capture/'+required,!!get(required),{required});
  rec.check(prefix+'/background-control',!!get('background'),{reason:'Line support must come from an independent background control'});
  if(get('solid')&&get('background')&&hasSurfaces) {
    const d=diffImages(get('solid'),get('background'));
    rec.check(prefix+'/visible-scene-signal',d.changed>=PIXEL.minChanged,{changed:d.changed,ratio:d.ratio,reason:'A grid-only image cannot qualify loaded surface geometry'});
  }
  if(get('solid')&&get('wire')&&hasSurfaces) {
    const d=diffImages(get('solid'),get('wire'));rec.check(prefix+'/wire-visible',d.changed>=PIXEL.minChanged,{changed:d.changed,ratio:d.ratio});
  } else if(!hasSurfaces)rec.note(prefix+'/wire-visible',{reason:'Curve/plugin-only fixture: equal surface modes are not a missing-wire failure'});
  for(const [base,overlay] of [['solid','solid-wire'],['solid','isoparms'],['render','render-wire'],['render','render-isoparms']]) {
    if(!get(base)||!get(overlay)||!get('wire')||!get('background'))continue;
    const d=overlayDifference(get(base),get(overlay),get('wire'),get('background'));
    rec.check(prefix+'/'+overlay+'/line-zone',d.offLinePixels===0,d);
    if(hasSurfaces)rec.check(prefix+'/'+overlay+'/visible-lines',d.changed>=PIXEL.minChanged,d);
    else rec.note(prefix+'/'+overlay+'/visible-lines',{reason:'Scene has no inspected surface triangles; curves may already be visible in Solid',...d});
  }
  if(get('solid')&&get('render')) {
    const d=diffImages(get('solid'),get('render'));
    if(hasSurfaces)rec.check(prefix+'/render-differs',d.changed>=PIXEL.minChanged,{changed:d.changed,ratio:d.ratio});
    else rec.note(prefix+'/render-differs',{reason:'No inspected surface triangles',changed:d.changed});
  }
  if(get('quad')) {
    const panels=quadPanels(get('quad')).map(im=>({visual:imageProblems(im),sha256:digest(im.rgba)}));
    rec.check(prefix+'/four-panels',panels.every(p=>!p.visual.problems.length)&&new Set(panels.map(p=>p.sha256)).size>=2,{panels});
    if(get('quad-background')&&hasSurfaces) {
      const base=quadPanels(get('quad-background')),shown=quadPanels(get('quad'));
      const signal=shown.map((p,i)=>{const d=diffImages(p,base[i]);return {panel:i,changed:d.changed,ratio:d.ratio};});
      rec.check(prefix+'/quad-scene-signal',signal.some(p=>p.changed>=PIXEL.minChanged),{signal,reason:'A planar scene can be edge-on in some valid projections; all-grid Quad must fail'});
    }
  }
}
async function findExecutable(explicit,candidates) {
  if(explicit){assert.ok(await exists(explicit),`Executable missing: ${explicit}`);return resolve(explicit);}
  for(const p of candidates)if(await exists(p))return resolve(p);
  throw blocked('Native executable not found; supply --native or build the Windows application');
}
async function runNative(o,scenes,budgets,out,report,rec) {
  if(process.platform!=='win32')throw blocked('Native live matrix requires Windows + hardware RTX; use --dry-run on Linux');
  const executable=await findExecutable(o.native||process.env.FRAME_NATIVE_DESKTOP,[join(ROOT,'native/build/RelWithDebInfo/frame_native.exe'),join(ROOT,'Frame.exe')]);
  report.native={executable,identity:await fileIdentity(executable),scenes:[],benchmarks:[],cold:[]};
  for(const scene of scenes) {
    const captures=new Map();
    for(const mode of [MODES[1],MODES[7]]) {
      const id=`scene-${scene.id}-${mode.quad?'quad-background':'background'}`;
      const r=await rec.run('native/'+id,()=>nativeCapture(executable,scene,mode,nativeScript('background'),o,out,rec,id));
      if(r){rec.check(id+'/isolated-background',r.receipt.scene.isolated===true,{isolated:r.receipt.scene.isolated});captures.set(mode.quad?'quad-background':'background',r);}
    }
    for(const mode of MODES) {
      const id=`scene-${scene.id}-${mode.id}`;
      const r=await rec.run('native/'+id,()=>nativeCapture(executable,scene,mode,nativeScript(),o,out,rec,id));
      if(r)captures.set(mode.id,r);
    }
    imageComparisons(captures,rec,'native/'+scene.relative,(captures.get('solid')?.receipt.scene.stats.triangles??0)>0);
    const solid=captures.get('solid');
    report.native.scenes.push({relative:scene.relative,sha256:scene.sha256,inspect:solid?.receipt.scene??null,
      captures:Object.fromEntries([...captures].map(([mode,v])=>[mode,{screenshot:v.screenshot,stats:v.visual.stats,processMs:v.processMs}]))});
  }
  const empty=[];
  for(const mode of [MODES[0],MODES[4],MODES[4]]) {
    const id=`empty-${mode.id}-${empty.length}`;
    empty.push(await rec.run('native/'+id,()=>nativeCapture(executable,null,mode,nativeScript('empty'),o,out,rec,id)));
  }
  if(empty.every(Boolean)) {
    const a=diffImages(empty[0].image,empty[1].image,1),b=diffImages(empty[1].image,empty[2].image,1);
    rec.check('native/empty-render-background',a.changed===0,{changed:a.changed,meanDelta:a.meanDelta,expected:'Same cleared raster RGB(16,16,16)+grid as empty Solid'});
    rec.check('native/empty-render-repeat',b.changed===0,{changed:b.changed,meanDelta:b.meanDelta});
    // At least half the pixels must be the actual shader background, not VRAM.
    let bg=0;for(let i=0;i<empty[1].image.rgba.length;i+=4)if([0,1,2].every(k=>Math.abs(empty[1].image.rgba[i+k]-16)<=1))bg++;
    rec.check('native/empty-neutral-clear',bg/(empty[1].image.width*empty[1].image.height)>.5,{backgroundPixels:bg});
  } else rec.check('native/empty-render-controls',false,{reason:'One or more independent empty-scene captures failed'});
  for(const count of COUNTS)for(const mode of [MODES[0],MODES[4]]) {
    const id=`benchmark-${count}-${mode.id}`;
    const r=await rec.run('native/'+id,()=>nativeCapture(executable,null,mode,nativeScript(),o,out,rec,id,{benchmark:true,count}));
    if(!r)continue;
    const t=r.telemetry,b=budgets.native[mode.id][count];
    rec.check(id+'/count',t.objects===count&&t.instances===count,{expected:count,objects:t.objects,instances:t.instances});
    rec.check(id+'/extent',t.width===o.nativeSize.width&&t.height===o.nativeSize.height&&t.width===r.image.width&&t.height===r.image.height,{expected:o.nativeSize,actual:{width:t.width,height:t.height},reason:'Absolute budgets require the declared physical extent; DPI changes it'});
    rec.check(id+'/budgets',t.gpuMs<=b.gpuMs&&t.cpuMs<=b.cpuMs&&t.hiZPercent>=b.minHiZPercent,{measured:t,budget:b});
    report.native.benchmarks.push({count,mode:mode.id,...t,screenshot:r.screenshot});
    report.metrics.push({key:`native/${count}/${mode.id}`,engine:'native',adapter:t.adapter,width:t.width,height:t.height,
      workload:`populateStressScene(${count}) static exact LOD0`,statistic:'mean-after-15-warmup',frames:o.frames,gpuMs:t.gpuMs,cpuMs:t.cpuMs});
  }
  const standalone=await findExecutable(o.standalone,[join(ROOT,'Frame.exe')]);
  report.native.standalone={executable:standalone,identity:await fileIdentity(standalone)};
  for(const unicode of [false,true]) await rec.run('native/cold-'+(unicode?'unicode':'ascii'),async()=>{
    const cold=await mkdtemp(join(tmpdir(),'frame-w3h-cold-'));
    try {
      const bin=join(cold,unicode?'Приложение с пробелами':'standalone with spaces'),cwd=join(cold,unicode?'Пустая рабочая папка':'empty cwd');
      const cache=join(cold,unicode?'Новый кеш':'fresh cache'),temp=join(cold,unicode?'Временные файлы':'fresh temp');
      for(const d of [bin,cwd,cache,temp])await mkdir(d);
      const exe=join(bin,'Frame.exe');await copyFile(standalone,exe);
      assert.deepEqual(await readdir(bin),['Frame.exe']);assert.deepEqual(await readdir(cwd),[]);assert.deepEqual(await readdir(cache),[]);
      const win=process.env.SystemRoot||'C:\\Windows';
      const env={...process.env};
      // Windows environment keys are case-insensitive; do not retain a second
      // inherited Path/LocalAppData spelling alongside the isolated values.
      for(const key of Object.keys(env))if(['LOCALAPPDATA','TEMP','TMP','PATH'].includes(key.toUpperCase()))delete env[key];
      Object.assign(env,{LOCALAPPDATA:cache,TEMP:temp,TMP:temp,PATH:join(win,'System32')+';'+win});
      const id=unicode?'cold-Юникод с пробелами':'cold-ascii-spaces';
      const r=await nativeCapture(exe,null,MODES[4],nativeScript('stock'),o,out,rec,id,{cwd,env,benchmark:true,stress:false,count:1});
      rec.check(id+'/stock-content',r.receipt.scene.count>0&&r.receipt.scene.stats.triangles>0,{count:r.receipt.scene.count,stats:r.receipt.scene.stats});
      const extracted=await walk(cache),files=extracted.map(p=>posix(relative(cache,p)));
      rec.check(id+'/agility-extracted',files.some(p=>p.endsWith('/D3D12Core.dll'))&&files.some(p=>p.endsWith('/D3D12StateObjectCompiler.dll')),{files});
      const car=extracted.find(p=>posix(p).endsWith('/models/car.hash'));
      rec.check(id+'/embedded-car-bytes',!!car&&(await fileIdentity(car)).sha256===(await fileIdentity(join(ROOT,'models/car.hash'))).sha256,{car:car?posix(relative(cache,car)):null});
      rec.check(id+'/embedded-textures',files.some(p=>/\/textures\/.*\.(?:png|webp|jpg)$/i.test(p)),{textureFiles:files.filter(p=>p.includes('/textures/')).length});
      report.native.cold.push({unicode,onlyExecutable:true,initialCwdEmpty:true,freshLocalAppData:true,files,telemetry:r.telemetry,screenshot:r.screenshot});
    } finally {await rm(cold,{recursive:true,force:true});}
  });
}

async function serveRepository(root=ROOT) {
  const canonical=await realpath(root);
  const server=createServer(async(req,res)=>{
    try {
      if(!['GET','HEAD'].includes(req.method)){res.writeHead(405).end();return;}
      const u=new URL(req.url,'http://127.0.0.1');
      if(u.pathname==='/favicon.ico'){res.writeHead(204).end();return;}
      if(u.pathname==='/__frame/gpu-memory'){res.writeHead(200,{'Content-Type':'application/json'}).end('{"gpus":null}');return;}
      const requested=decodeURIComponent(u.pathname==='/'?'/index.html':u.pathname);
      if(requested.includes('\0')||requested.includes('\\')){res.writeHead(403).end();return;}
      const path=resolve(canonical,'.'+requested),rel=relative(canonical,path);
      if(rel==='..'||rel.startsWith('..'+sep)||isAbsolute(rel)){res.writeHead(403).end();return;}
      const actual=await realpath(path),realRel=relative(canonical,actual);
      if(realRel==='..'||realRel.startsWith('..'+sep)||isAbsolute(realRel)){res.writeHead(403).end();return;}
      const info=await stat(actual);if(!info.isFile()){res.writeHead(404).end();return;}
      const mime={'.html':'text/html; charset=utf-8','.js':'text/javascript','.mjs':'text/javascript','.json':'application/json',
        '.wasm':'application/wasm','.png':'image/png','.webp':'image/webp','.jpg':'image/jpeg','.svg':'image/svg+xml','.md':'text/plain; charset=utf-8'}[extname(actual)]||'application/octet-stream';
      res.writeHead(200,{'Content-Type':mime,'Content-Length':info.size,'Cache-Control':'no-store'});
      if(req.method==='HEAD'){res.end();return;}
      const stream=createReadStream(actual);stream.on('error',()=>res.destroy());res.on('close',()=>stream.destroy());stream.pipe(res);
    } catch {if(!res.headersSent)res.writeHead(404);res.end();}
  });
  await new Promise((ok,no)=>{server.once('error',no);server.listen(0,'127.0.0.1',ok);});
  return {url:`http://127.0.0.1:${server.address().port}`,close:()=>new Promise(ok=>{server.close(ok);server.closeAllConnections();})};
}
function browserGpuHook() {
  const state=window.__w3hGpu={errors:[],lost:[],devices:[],hookErrors:[]};
  if(typeof GPUAdapter==='undefined'){state.hookErrors.push('GPUAdapter unavailable');return;}
  try {
    const request=GPUAdapter.prototype.requestDevice;
    GPUAdapter.prototype.requestDevice=async function(...args) {
      const device=await request.apply(this,args);state.devices.push(device);
      device.addEventListener('uncapturederror',e=>state.errors.push({kind:'uncaptured',message:e.error?.message||String(e.error)}));
      device.lost.then(e=>state.lost.push({reason:e.reason,message:e.message}));
      const pop=device.popErrorScope.bind(device);
      device.popErrorScope=async(...values)=>{
        const e=await pop(...values);
        if(e)state.errors.push({kind:'scope',message:e.message});
        return e; // Preserve the application's own error handling.
      };
      return device;
    };
  } catch(e) {state.hookErrors.push(e.message);}
}
async function readWebImage(page) {
  // Read the application's actual final cached color, including path tracer and
  // modeling overlays. DOM HUD/buttons cannot contaminate the line-zone oracle.
  const r=await page.evaluate(async()=>{
    await frameEngine.draw(true);
    const r=frameEngine.renderer,d=r.device,w=r.width,h=r.height;
    if(!w||!h||w*h>16777216)throw Error('Invalid bounded viewport readback size');
    const stride=Math.ceil(w*4/256)*256;
    const buf=d.createBuffer({label:'w3h final color readback',size:stride*h,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
    try {
      const e=d.createCommandEncoder();e.copyTextureToBuffer({texture:r.cachedColor},{buffer:buf,bytesPerRow:stride},[w,h]);
      d.queue.submit([e.finish()]);await buf.mapAsync(GPUMapMode.READ);
      const src=new Uint8Array(buf.getMappedRange()),out=new Uint8Array(w*h*4),bgra=r.format.startsWith('bgra');
      for(let y=0;y<h;y++)for(let x=0;x<w;x++) {
        const s=y*stride+x*4,t=(y*w+x)*4;
        out[t]=src[s+(bgra?2:0)];out[t+1]=src[s+1];out[t+2]=src[s+(bgra?0:2)];out[t+3]=src[s+3];
      }
      let binary='';for(let i=0;i<out.length;i+=32768)binary+=String.fromCharCode(...out.subarray(i,i+32768));
      return {width:w,height:h,base64:btoa(binary),format:r.format};
    } finally {buf.unmap();buf.destroy();}
  });
  const rgba=Buffer.from(r.base64,'base64');assert.equal(rgba.length,r.width*r.height*4,'Incomplete WebGPU color readback');
  return {width:r.width,height:r.height,rgba};
}
const percentile=(a,p)=>{assert.ok(a.length);return [...a].sort((x,y)=>x-y)[Math.min(a.length-1,Math.ceil(a.length*p)-1)];};
function frameSummary(diag,{render=false}={}) {
  assert.equal(diag.timestampQueries,true,'Real GPU timestamps required; queue wall time is not GPU time');
  assert.ok(Array.isArray(diag.frames)&&diag.frames.length>=3,'Missing fresh Web frame samples');
  assert.equal(new Set(diag.frames.map(f=>f.id)).size,diag.frames.length,'Repeated stale frame observations');
  for(const f of diag.frames){finite(f.cpuMs,'Web CPU ms');finite(f.gpuMs,'Web GPU ms');}
  assert.ok(diag.frames.some(f=>f.gpuMs>0),'GPU timing samples are all zero');
  if(render)assert.ok(diag.frames.every(f=>f.source==='Path tracer'),'Render diagnostics did not come from the path tracer');
  return {cpuMs:percentile(diag.frames.map(f=>f.cpuMs),.95),
    gpuMs:render?diag.frames.at(-1).gpuMs:percentile(diag.frames.map(f=>f.gpuMs),.95),frames:diag.frames.length,
    statistic:render?'cpu-p95-presentations;gpu-last-pathtracer-dispatch':'p95-fresh-timestamped-frames',
    gpuIndependentSamples:render?null:diag.frames.length,
    provenance:render?'After convergence gpuMs is the renderer\'s retained last measured path-tracing dispatch, not a new GPU sample for each presentation. CPU is p95 of fresh presentations.':'CPU and GPU p95 of fresh raster frames with timestamp queries'};
}
async function waitWebFrame(page,call,{render=false,timeoutMs}) {
  await call('diagnostics.frame',{frames:3});
  await page.waitForFunction(()=>!frameEngine.renderer.materialState?.pending?.size,undefined,{timeout:timeoutMs});
  if(render) await page.waitForFunction(()=>{
    const s=frameEngine.renderState();
    if(s.errors?.length)throw Error('Path tracer error: '+JSON.stringify(s.errors));
    if(s.targetSamples>64)throw Error('Render exceeds the declared 64-sample test policy; an animated Camera field may own the sample count');
    return s.renderer==='Path tracer'&&s.visible&&s.hasImage&&s.phase==='complete'&&s.samples>=s.targetSamples;
  },undefined,{timeout:timeoutMs});
  await call('diagnostics.frame',{frames:2});
  await page.evaluate(()=>frameEngine.renderer.device.queue.onSubmittedWorkDone());
}
function matchActiveRtxAdapter(adapter,devices) {
  if(adapter.isFallbackAdapter===true||/swiftshader|llvmpipe|lavapipe|software|basic render/i.test(JSON.stringify(adapter)))throw blocked('The active WebGPU adapter is software/fallback');
  if(!/nvidia|10de/i.test(adapter.vendor||''))throw blocked('The active WebGPU adapter is not identified as NVIDIA');
  const rows=(devices||[]).filter(d=>Number(d.vendorId)===0x10de||/nvidia/i.test(d.vendorString||''));
  const raw=String(adapter.device||'').trim();
  let deviceId=null;
  if(/^0x[0-9a-f]+$/i.test(raw))deviceId=parseInt(raw.slice(2),16);
  else if(/^[0-9]+$/.test(raw))deviceId=Number(raw);
  else if(/^[0-9a-f]{4,8}$/i.test(raw))deviceId=parseInt(raw,16);
  if(Number.isSafeInteger(deviceId)&&deviceId>0) {
    const matches=rows.filter(d=>Number(d.deviceId)===deviceId);
    if(matches.length&&matches.every(d=>/RTX/i.test(d.deviceString||'')))return {method:'active WebGPU PCI device ID matched to CDP',deviceId,devices:matches};
    throw blocked('The active WebGPU device ID does not match an RTX device in CDP; another installed RTX does not qualify this renderer');
  }
  const normalize=s=>String(s||'').toLowerCase().replace(/[^a-z0-9]+/g,' ').trim();
  const description=normalize(adapter.description);
  const matches=rows.filter(d=>/RTX/i.test(d.deviceString||'')&&description&&normalize(d.deviceString)&&
    (description===normalize(d.deviceString)||description.includes(normalize(d.deviceString))));
  if(matches.length)return {method:'active WebGPU description matched to CDP',description:adapter.description,devices:matches};
  throw blocked('Active RTX identity cannot be established: Chrome redacted the active WebGPU device ID/description; the list of installed GPUs is insufficient');
}
async function boundedWebOperation(promise,timeoutMs,label) {
  let timer;
  try {return await Promise.race([promise,new Promise((_,reject)=>{timer=setTimeout(()=>reject(new Error(label+' timed out after '+timeoutMs+' ms')),timeoutMs);})]);}
  finally {clearTimeout(timer);}
}
function webDrawableObjects(inspect) {
  const byHash=new Map(inspect.objects.map(x=>[x.hash,x]));
  const shown=x=>{const seen=new Set();for(let n=x;n;n=byHash.get(n.parent)){if(n.visible===false||n.enabled===false||seen.has(n.hash))return false;seen.add(n.hash);}return true;};
  return inspect.objects.filter(x=>shown(x)&&x.bounds&&(x.mesh?.visible!==false&&x.mesh?.triangles>0||x.spline?.segments>0||['instance','cloner','symmetry','car','tree','human'].includes(x.type)));
}
async function pinWebFullLod(page) {
  return page.evaluate(async()=>{
    if(typeof frameEngine.ensureFastPatchFullLOD!=='function')throw Error('Missing canonical full-LOD diagnostic helper');
    const seen=new Set();let pinned=0;
    for(const mesh of frameEngine.scene.meshes)if(mesh.fastPatch&&!seen.has(mesh.fastPatch)) {
      seen.add(mesh.fastPatch);await frameEngine.ensureFastPatchFullLOD(mesh);pinned++;
    }
    await frameEngine.draw(true);await frameEngine.renderer.device.queue.onSubmittedWorkDone();
    return {pinnedMeshes:pinned,policy:'Pin canonical full LOD at the current camera/viewport key; no authored geometry changes'};
  });
}
async function frameWebPane(page,call,index,single,timeoutMs) {
  await call('view.set',{index,single,mode:'object',shading:'solid'});
  const before=await call('scene.inspect'),objects=webDrawableObjects(before);
  let policy='empty or helper-only scene: retain the loaded camera';
  if(before.view.navigationOwnedByAnimation)policy='animation owns this camera: retain the authored placement';
  else if(objects.length) {
    assert.ok(objects.length<=100000,'Whole-scene focus exceeds the scene.select API bound');
    try {await call('scene.select',{ids:objects.map(x=>x.hash)});await call('view.set',{focusSelection:true});}
    finally {await call('scene.select',{ids:[]});}
    policy='Temporarily select drawable visible owners, focus once, then clear selection; source HASH is unchanged';
  }
  await waitWebFrame(page,call,{timeoutMs});
  const lod=await pinWebFullLod(page),after=await call('scene.inspect');
  return {index,single,policy,owners:objects.length,cameraBefore:before.view.camera,camera:after.view.camera,
    cameraFrame:after.view.frame,navigationOwnedByAnimation:after.view.navigationOwnedByAnimation,lod};
}
function webProjectionExpectation(inspect) {
  const objects=webDrawableObjects(inspect),frame=inspect.view.frame;
  let areaObjects=0,lengthObjects=0,unbounded=0,surfaceObjects=0,curveObjects=0;
  for(const x of objects) {
    const surface=x.mesh?.visible!==false&&x.mesh?.triangles>0,curve=x.spline?.segments>0;
    if(surface)surfaceObjects++;if(curve)curveObjects++;
    const b=x.bounds;
    if(!Array.isArray(b?.min)||!Array.isArray(b?.max)||!Array.isArray(frame?.right)||!Array.isArray(frame?.up)){unbounded++;continue;}
    const extent=b.max.map((v,k)=>Math.max(0,v-b.min[k])),scale=Math.max(1,...extent),tol=scale*1e-8;
    const right=extent.reduce((v,e,k)=>v+e*Math.abs(frame.right[k]),0),up=extent.reduce((v,e,k)=>v+e*Math.abs(frame.up[k]),0);
    if(right>tol&&up>tol)areaObjects++;
    if(Math.max(right,up)>tol)lengthObjects++;
  }
  return {drawableObjects:objects.length,surfaceObjects,curveObjects,areaObjects,lengthObjects,unbounded,
    signalExpected:areaObjects>0||curveObjects>0&&lengthObjects>0||unbounded>0,
    exception:objects.length===0?'No visible drawable owners':areaObjects===0&&surfaceObjects>0?'Only geometrically edge-on/degenerate surface bounds in this projection':lengthObjects===0?'All known curve bounds collapse to points in this projection':null};
}
function validateQuadDom(layout) {
  assert.equal(layout.panels.length,4,'Quad must expose four visible main DOM panes');
  const ids=layout.panels.map(p=>p.index).sort();assert.deepEqual(ids,[0,1,2,3]);
  const v=layout.viewport;
  let area=0;
  for(const p of layout.panels) {
    assert.ok(p.width>16&&p.height>16&&p.canvases>0,'Missing/zero-size Quad canvas');
    assert.ok(p.x>=v.x-2&&p.y>=v.y-2&&p.x+p.width<=v.x+v.width+2&&p.y+p.height<=v.y+v.height+2,'Quad pane outside viewport');
    area+=p.width*p.height;
  }
  assert.ok(area>=v.width*v.height*.9&&area<=v.width*v.height*1.01,'Quad does not cover viewport in four panels');
  for(let i=0;i<4;i++)for(let j=i+1;j<4;j++) {
    const a=layout.panels[i],b=layout.panels[j];
    const overlap=Math.max(0,Math.min(a.x+a.width,b.x+b.width)-Math.max(a.x,b.x))*Math.max(0,Math.min(a.y+a.height,b.y+b.height)-Math.max(a.y,b.y));
    assert.ok(overlap<4,'Quad panels overlap');
  }
}
async function webFixture(browser,server,scene,o,budgets,out,report,rec) {
  const id=scene?.id||'empty',dir=join(out,'web',id);await mkdir(dir,{recursive:true});
  const context=await browser.newContext({viewport:o.webSize,deviceScaleFactor:1,serviceWorkers:'block'});
  const observed={consoleErrors:[],pageErrors:[],networkErrors:[],httpErrors:[],wasm:[],validation:null,phases:[]};
  const modes=scene?MODES:[MODES[0],MODES[4],{...MODES[4],id:'render-repeat'}];
  let closing=false,scopeOpen=false,page,abortError=null,rejectAbort,phaseTimer;
  const pending=[],framing=[],overrides=[],captures=new Map(),modeObservations=[];
  const aborted=new Promise((_,reject)=>{rejectAbort=reject;});aborted.catch(()=>{});
  const abort=error=>{
    if(abortError)return;abortError=error;
    observed.aborted={phase:observed.phase,error:errorInfo(error)};
    void context.close().catch(e=>{observed.abortCloseError=e.message;});
    rejectAbort(error);
  };
  // Each load, mode and Quad control has its own budget. This separate outer
  // watchdog bounds unexpected gaps between stages rather than timing the whole
  // eight-mode matrix as though it were a single frame operation.
  const outerLimit=o.timeoutMs*(modes.length+12)+15000;
  const outer=setTimeout(()=>abort(new Error('Web fixture exceeded the finite '+outerLimit+' ms outer watchdog')),outerLimit);
  const interruption=setInterval(()=>{if(interrupted)abort(new Error('Interrupted; closing the owned Web context'));},250);
  const stage=async(label,fn,limit=o.timeoutMs)=>{
    alive();observed.phase=label;const started=performance.now();
    phaseTimer=setTimeout(()=>abort(new Error(label+' exceeded its '+limit+' ms deadline')),limit);
    try {const value=await Promise.race([Promise.resolve().then(fn),aborted]);observed.phases.push({label,ms:performance.now()-started,status:'COMPLETE'});return value;}
    catch(e){observed.phases.push({label,ms:performance.now()-started,status:'FAILED',error:e.message});throw e;}
    finally {clearTimeout(phaseTimer);}
  };
  let api,adapter,rtxEvidence,call,inspect,initial;
  try {
    await stage('load-and-initialize',async()=>{
      await context.addInitScript(browserGpuHook);
      page=await context.newPage();page.setDefaultTimeout(o.timeoutMs);page.setDefaultNavigationTimeout(o.timeoutMs);
      page.on('console',m=>{if(!closing&&m.type()==='error')observed.consoleErrors.push({text:m.text(),location:m.location()});});
      page.on('pageerror',e=>{if(!closing)observed.pageErrors.push(errorInfo(e));});
      page.on('requestfailed',r=>{if(!closing)observed.networkErrors.push({url:r.url(),error:r.failure()?.errorText});});
      page.on('response',r=>{
        if(r.status()>=400)observed.httpErrors.push({url:r.url(),status:r.status()});
        if(new URL(r.url()).pathname==='/wasm/frame-core.wasm')pending.push((async()=>{
          try {observed.wasm.push({url:r.url(),status:r.status(),mime:r.headers()['content-type'],sha256:digest(await r.body())});}
          catch(e){observed.wasm.push({url:r.url(),error:e.message});}
        })());
      });
      await page.goto(server.url+'/index.html',{waitUntil:'domcontentloaded'});
      await page.waitForFunction(()=>window.frameAI&&['true','error'].includes(document.querySelector('#frame-engine-canvas')?.dataset.ready));
      assert.equal(await page.locator('#frame-engine-canvas').getAttribute('data-ready'),'true','WebGPU initialization failed');
      await page.evaluate(()=>frameAI.ready);
      api=await page.evaluate(()=>({version:frameAI.version,tools:frameAI.listTools().map(x=>x.name)}));
      for(const name of ['scene.open','scene.inspect','scene.new','scene.select','scene.update','view.set','view.windows','diagnostics.frame','render.inspect','render.pixels','animation.pause'])assert.ok(api.tools.includes(name),'frameAI missing '+name);
      adapter=await page.evaluate(()=>{
        const d=frameEngine.renderer.device,a=d.adapterInfo,h=window.__w3hGpu;
        if(!h?.devices.includes(d))throw Error('Startup GPU error hook did not observe the renderer device');
        d.pushErrorScope('validation');
        return {vendor:a?.vendor,architecture:a?.architecture,device:a?.device,description:a?.description,isFallbackAdapter:a?.isFallbackAdapter??null};
      });scopeOpen=true;
      rtxEvidence=matchActiveRtxAdapter(adapter,report.web.gpu?.devices);
      observed.activeRtx=rtxEvidence;
      call=(tool,args={})=>page.evaluate(([tool,args])=>frameAI.call(tool,args),[tool,args]);
      if(scene)await call('scene.open',{url:scene.relative.split('/').map(encodeURIComponent).join('/')});
      else await call('scene.new');
      await call('animation.pause');await call('scene.select',{ids:[]});
      // Capture authored metrics before the test camera moves or sample override.
      inspect=await call('scene.inspect');
      assert.ok(Array.isArray(inspect.objects)&&inspect.stats,'Missing web scene inspection');
      assert.equal(inspect.objects.filter(x=>x.buildError).length,0,'Web loaded a scene with failed procedural generators');
      if(!scene)assert.equal(inspect.objects.length,0,'Empty web scene contains objects');
      else assert.ok(inspect.objects.length>0,'HASH load yielded no authored objects');
      const camera=inspect.objects.find(x=>x.type==='render'&&x.enabled);
      if(camera?.params.renderer==='Path tracer'&&camera.params.samples>64) {
        overrides.push({owner:camera.hash,field:'samples',authored:camera.params.samples,testValue:64,reason:'Bounded deterministic isolated E2E accumulation; source HASH is never saved'});
        await call('scene.update',{id:camera.hash,params:{samples:64}});
      }
      await call('view.set',{index:0,single:true,mode:'object',shading:'solid'});
      await page.mouse.move(1,1);
      await waitWebFrame(page,call,{timeoutMs:o.timeoutMs});
      initial=await call('diagnostics.frame',{frames:3});
      assert.equal(initial.wasm?.ready,true,'WASM can fail while canvas data-ready remains true');
      assert.equal(initial.wasm.abiVersion,1);assert.equal(initial.wasm.error,null);finite(initial.wasm.memoryBytes,'WASM memory',16*1024*1024);
    });
    await stage('single-camera-and-background',async()=>{
      framing.push(await frameWebPane(page,call,0,true,o.timeoutMs));
      await call('view.set',{shading:'off'});
      await waitWebFrame(page,call,{timeoutMs:o.timeoutMs});
      const image=await readWebImage(page),screenshot=join(dir,'background.png');
      await writeFile(screenshot,encodePng(image));
      captures.set('background',{image,screenshot,visual:imageProblems(image,{empty:true})});
      await call('view.set',{shading:'solid'});
      await waitWebFrame(page,call,{timeoutMs:o.timeoutMs});
    });
    for(const mode of modes) await stage('mode/'+mode.id,async()=>{
      console.log('[web] '+(scene?.relative||'empty')+' / '+mode.id);
      if(mode.quad) {
        // Establish each pane once. Each subsequent Solid/Off pair keeps the same
        // camera and reads cached GPU color without text, buttons or HUD pixels.
        for(const index of [0,1,2,3])await call('view.set',{index,single:false,mode:'object',shading:'solid'});
        await call('view.set',{index:0});
      } else await call('view.set',{index:0,single:true,mode:'object',shading:mode.web});
      const isRender=mode.id.startsWith('render');
      await waitWebFrame(page,call,{render:isRender,timeoutMs:o.timeoutMs});
      let view=await call('view.set');assert.equal(view.shading,mode.web,'Shading request did not take effect');
      let diag=mode.quad?null:await call('diagnostics.frame',{frames:5}),timings=diag?frameSummary(diag,{render:isRender}):null;
      let renderState=null,hdr=null;
      if(isRender) {
        renderState=await call('render.inspect');assert.ok(renderState.hasImage&&renderState.phase==='complete','Render has no settled image');
        const points=[.1,.3,.5,.7,.9].flatMap(x=>[.1,.3,.5,.7,.9].map(y=>[x,y]));
        hdr=await call('render.pixels',{view:0,linear:true,points});
        assert.equal(hdr.colors?.length,points.length,'Incomplete HDR probes');
        assert.ok(hdr.colors.every(c=>Array.isArray(c)&&c.length===4&&c.every(v=>typeof v==='number'&&Number.isFinite(v))),'Non-finite Web path-tracer radiance');
      }
      const shotPath=join(dir,mode.id+'.png');let image,layout=null;
      if(mode.quad) {
        const windows=await call('view.windows');
        const visible=windows.views.filter(v=>v.index>=0&&v.index<=3&&v.visible).map(v=>v.index).sort();
        assert.deepEqual(visible,[0,1,2,3],'view.windows does not report four visible main projections');
        assert.equal(windows.sharedDevice,true,'Quad must share one WebGPU device');
        const paneEvidence=[];
        for(const index of [0,1,2,3]) {
          // Give each complete pane pair an independent deadline too.
          clearTimeout(phaseTimer);
          phaseTimer=setTimeout(()=>abort(new Error('Quad pane '+index+' exceeded its '+o.timeoutMs+' ms deadline')),o.timeoutMs);
          const camera=await frameWebPane(page,call,index,false,o.timeoutMs);framing.push(camera);
          const paneInspect=await call('scene.inspect'),expectation=webProjectionExpectation(paneInspect);
          const solid=await readWebImage(page);
          await call('view.set',{shading:'off'});await waitWebFrame(page,call,{timeoutMs:o.timeoutMs});
          const background=await readWebImage(page),difference=diffImages(solid,background);
          await writeFile(join(dir,'quad-pane-'+index+'.png'),encodePng(solid));
          await writeFile(join(dir,'quad-pane-'+index+'-background.png'),encodePng(background));
          const visual=imageProblems(solid,{empty:!expectation.signalExpected});
          rec.check('web/'+id+'/quad/pane-'+index+'/pixels',!visual.problems.length,{...visual,expectation});
          if(expectation.signalExpected) {
            const minimum=expectation.surfaceObjects>0&&expectation.areaObjects>0?PIXEL.minChanged:1;
            rec.check('web/'+id+'/quad/pane-'+index+'/scene-signal',difference.changed>=minimum,{changed:difference.changed,minimum,expectation,reason:'Solid minus independent Off at the identical camera; excludes DOM HUD and buttons'});
          } else rec.note('web/'+id+'/quad/pane-'+index+'/scene-signal',{changed:difference.changed,expectation,reason:expectation.exception});
          paneEvidence.push({index,camera,expectation,changed:difference.changed,visual});
          await call('view.set',{shading:'solid'});await waitWebFrame(page,call,{timeoutMs:o.timeoutMs});
        }
        clearTimeout(phaseTimer);phaseTimer=setTimeout(()=>abort(new Error('Quad presentation exceeded its deadline')),o.timeoutMs);
        await call('view.set',{index:0});await pinWebFullLod(page);await waitWebFrame(page,call,{timeoutMs:o.timeoutMs});
        layout=await page.evaluate(()=>{
          const box=e=>{const r=e.getBoundingClientRect();return {x:r.x,y:r.y,width:r.width,height:r.height};};
          const panels=[...document.querySelectorAll('#vp .view[data-view]')].filter(e=>e.getBoundingClientRect().width>0&&e.getBoundingClientRect().height>0);
          return {viewport:box(document.querySelector('#vp')),panels:panels.map(e=>({index:Number(e.dataset.view),...box(e),canvases:[...e.querySelectorAll('canvas')].filter(c=>c.getBoundingClientRect().width>0&&c.getBoundingClientRect().height>0).length}))};
        });
        validateQuadDom(layout);layout.paneEvidence=paneEvidence;
        view=await call('view.set');diag=await call('diagnostics.frame',{frames:5});timings=frameSummary(diag);
        const png=await page.locator('#vp').screenshot({path:shotPath});image=decodePng(png);
      } else {
        image=await readWebImage(page);await writeFile(shotPath,encodePng(image));
        // Keep separate presentation evidence, never use HUD variation as a
        // substitute for scene signal in the GPU-only image.
        await page.locator('#vp').screenshot({path:join(dir,mode.id+'-presented.png')});
      }
      rec.check('web/'+id+'/'+mode.id+'/budgets',timings.cpuMs<=budgets.web.cpuP95Ms&&timings.gpuMs<=budgets.web.gpuP95Ms,{timings,budgets:budgets.web,statistic:timings.statistic});
      const visual=imageProblems(image,{empty:!scene});rec.check('web/'+id+'/'+mode.id+'/pixels',!visual.problems.length,visual);
      captures.set(mode.id,{image,visual,screenshot:shotPath});
      const record={mode:mode.id,apiVersion:api.version,view,adapter,rtxEvidence,timings,diag,renderState,hdr,layout,screenshot:shotPath,visual};
      modeObservations.push(record);await saveJson(join(dir,mode.id+'.json'),record);
      report.metrics.push({key:'web/'+(scene?.relative||'empty')+'/'+mode.id,engine:'web',adapter:JSON.stringify(adapter),
        width:image.width,height:image.height,window:o.webSize,dpr:1,sceneSha:scene?.sha256??'empty',
        workload:'same HASH; WebGPU renderer; full LOD; declared camera/sample policy',statistic:timings.statistic,
        gpuIndependentSamples:timings.gpuIndependentSamples,frames:5,gpuMs:timings.gpuMs,cpuMs:timings.cpuMs});
    });
    await stage('final-observations',async()=>{
      if(scene)imageComparisons(captures,rec,'web/'+scene.relative,inspect.stats.triangles>0);
      else {
        const d=diffImages(captures.get('render').image,captures.get('render-repeat').image,1);
        rec.check('web/empty-render-repeat',d.changed===0,{changed:d.changed,meanDelta:d.meanDelta,reason:'Settled empty Render must not reveal stale VRAM on repeated capture'});
      }
      await Promise.all(pending);
      const expected=report.sources.wasm.sha256;
      rec.check('web/'+id+'/wasm-loaded-bytes',observed.wasm.length>0&&observed.wasm.every(x=>x.status===200&&/^application\/wasm\b/.test(x.mime||'')&&x.sha256===expected),{responses:observed.wasm,expected});
      report.web.scenes.push({relative:scene?.relative??null,sha256:scene?.sha256??null,inspect,api,adapter,rtxEvidence,
        framing,overrides,renderSamplePolicy:'Enabled Path tracer Camera capped at 64 only when authored value is higher; no-camera default 64; source fixtures unchanged',
        initialWasm:initial.wasm,modes:modeObservations.map(x=>({mode:x.mode,timings:x.timings,screenshot:x.screenshot,stats:x.visual.stats}))});
    });
  } finally {
    clearTimeout(phaseTimer);clearTimeout(outer);clearInterval(interruption);
    if(page&&!page.isClosed()) {
      try {
        observed.validation=await boundedWebOperation(page.evaluate(async open=>{
          const h=window.__w3hGpu,d=window.frameEngine?.renderer?.device;
          if(d){await d.queue.onSubmittedWorkDone();if(open)await d.popErrorScope();}
          return {errors:h?.errors,lost:h?.lost,hookErrors:h?.hookErrors,devices:h?.devices.length};
        },scopeOpen),10000,'Web validation cleanup');
      } catch(e) {observed.validation={readbackError:e.message};}
    }
    try {await boundedWebOperation(Promise.all(pending),10000,'WASM response cleanup');}
    catch(e){observed.httpErrors.push({error:e.message});}
    rec.check('web/'+id+'/console-and-page-errors',observed.consoleErrors.length===0&&observed.pageErrors.length===0,observed);
    rec.check('web/'+id+'/network',observed.networkErrors.length===0&&observed.httpErrors.length===0,{network:observed.networkErrors,http:observed.httpErrors});
    const v=observed.validation;
    rec.check('web/'+id+'/gpu-validation',!!v&&Array.isArray(v.errors)&&v.errors.length===0&&v.lost?.length===0&&v.hookErrors?.length===0&&v.devices>=1,{validation:v});
    rec.check('web/'+id+'/deadlines',!abortError,{perStageMs:o.timeoutMs,outerLimit,aborted:observed.aborted});
    observed.framing=framing;observed.overrides=overrides;
    await saveJson(join(dir,'errors.json'),observed);
    closing=true;
    await boundedWebOperation(context.close(),10000,'Owned Web context close');
  }
}
async function runWeb(o,scenes,budgets,out,report,rec) {
  if(process.platform!=='win32')throw blocked('Live Web release qualification requires Windows RTX + Chrome; --dry-run is the Linux CPU gate');
  let chromium;
  try {({chromium}=await import('playwright'));} catch {throw blocked('Playwright unavailable; install the pinned repository dev dependency with npm ci');}
  const server=await serveRepository();let browser;
  try {
    browser=await chromium.launch({headless:!o.headed,channel:'chrome',executablePath:o.browser||process.env.FRAME_BROWSER||undefined,
      ignoreDefaultArgs:['--enable-unsafe-swiftshader'],timeout:o.timeoutMs,
      args:['--enable-unsafe-webgpu','--enable-webgpu-developer-features','--disable-background-timer-throttling','--disable-renderer-backgrounding','--disable-backgrounding-occluded-windows']});
    const cdp=await boundedWebOperation(browser.newBrowserCDPSession(),o.timeoutMs,'Chrome CDP initialization');
    let gpu;
    try {gpu=(await boundedWebOperation(cdp.send('SystemInfo.getInfo'),o.timeoutMs,'Chrome GPU inventory')).gpu;}
    finally {await boundedWebOperation(cdp.detach(),10000,'Chrome CDP detach');}
    report.web={browserVersion:browser.version(),gpu,server:server.url,scenes:[],serviceWorkers:'blocked; this is a fresh-online gate, not installed-PWA/offline qualification'};
    if(!gpu?.devices?.some(d=>/RTX/i.test(d.deviceString||'')))throw blocked('Chrome CDP reports no RTX device; active WebGPU identity is checked independently in every fixture');
    rec.check('web/RTX-inventory',true,{devices:gpu.devices,qualification:'Inventory only; each actual WebGPU adapter must match an RTX row by PCI device ID or explicit description'});
    for(const scene of [...scenes,null])await rec.run('web/'+(scene?.relative||'empty'),()=>webFixture(browser,server,scene,o,budgets,out,report,rec));
  } finally {
    try {if(browser)await boundedWebOperation(browser.close(),10000,'Owned Chrome shutdown');}
    finally {await boundedWebOperation(server.close(),10000,'Owned HTTP server shutdown');}
  }
}

function compareScenes(native,web) {
  assert.ok(native&&web,'Missing Native/Web observation');
  finite(native.count,'native count');assert.ok(Array.isArray(native.objects)&&Array.isArray(web.objects));
  const key=o=>String(o.hash||o.guid||'').toLowerCase();
  const nm=new Map(native.objects.map(o=>[key(o),o])),wm=new Map(web.objects.map(o=>[key(o),o]));
  assert.ok(!nm.has('')&&!wm.has(''),'Missing stable GUID');
  assert.equal(nm.size,native.objects.length,'Duplicate native GUID');assert.equal(wm.size,web.objects.length,'Duplicate web GUID');
  const complete=native.count===native.objects.length,problems=[];
  if(native.count!==web.objects.length)problems.push(`Authored object counts differ: native=${native.count}, web=${web.objects.length}`);
  if(complete&&[...wm.keys()].some(k=>!nm.has(k)))problems.push('Web has GUIDs absent from Native');
  let shared=0,plainMeshes=0;
  // Native summaries expose EntityKind badges, not web type names. The mapping
  // follows scene_store.hpp + SplineShapeType; unimplemented plugin types must
  // remain explicit failures rather than silently becoming ordinary Groups.
  const kinds={group:'G',mesh:'M',instance:'I',symmetry:'S',cloner:'C',infinite:'L',render:'K',spline:'P',
    extrude:'E',lathe:'R',sweep:'W',boolean:'B',spline_patch:'SP',target:'T',unite:'U',tree:'PL',car:'ST',human:'ST'};
  for(const name of ['cube','cylinder','tube','sphere','capsule','nut','washer','bolt'])kinds[name]='D';
  for(const name of ['square','circle','polyhedron','text','helix','gear','pulley'])kinds[name]='Q';
  for(const [id,n] of nm) {
    const w=wm.get(id);if(!w){problems.push(`Native GUID missing in Web: ${id}`);continue;}shared++;
    for(const field of ['name','visible','enabled'])if(n[field]!==w[field])problems.push(`${id}: ${field} differs`);
    if(w.type!==undefined&&(!kinds[w.type]||(n.kind||n.type)!==kinds[w.type]))problems.push(`${id}: unsupported/mismatched owner type native=${n.kind||n.type}, web=${w.type}`);
    if(String(n.parent||'').toLowerCase()!==String(w.parent||'').toLowerCase())problems.push(`${id}: hierarchy differs`);
    if(n.pos&&w.worldMatrix)for(let k=0;k<3;k++) {
      const a=n.pos[k]*1000,b=w.worldMatrix[12+k];
      // Native scene.inspect uses six significant digits, not full Mat4d precision.
      if(!Number.isFinite(a)||!Number.isFinite(b)||Math.abs(a-b)>Math.max(.001,Math.abs(a)*5e-6,Math.abs(b)*5e-6))problems.push(`${id}: world translation ${k} differs (m->mm)`);
    }
    if(n.mesh&&w.mesh&&!n.mesh.generated&&!w.mesh.generated) {
      plainMeshes++;
      if(n.mesh.triangles!==w.mesh.triangles)problems.push(`${id}: authored polygon triangle count differs`);
    }
  }
  return {problems,completeInventory:complete,nativeCount:native.count,webCount:web.objects.length,comparedObjects:shared,plainMeshes,
    nativeStats:native.stats,webStats:web.stats,
    generatedTriangleRatio:native.stats?.triangles>0?web.stats.triangles/native.stats.triangles:null,
    limitations:complete?['Generated tessellation/vertex aliases and CPU/GPU timings are reported, not required to match across engines']:
      ['Native scene.inspect truncates rows AND summed geometry stats at 512; full GUID/topology comparison unavailable',
       'Only full authored count plus the observed GUID subset is compared; a partial list is never treated as complete']};
}
function compareBaseline(current,previous,budgets) {
  assert.equal(previous.schema,'frame-pro-w3h-e2e-v1','Incompatible baseline schema');
  assert.equal(previous.dryRun,false,'A synthetic dry run cannot be a hardware baseline');
  assert.equal(previous.status,'PASS','Baseline must be a successful hardware run');
  const prior=new Map(previous.metrics.map(m=>[m.key,m])),checks=[];
  for(const m of current.metrics) {
    const old=prior.get(m.key);assert.ok(old,`Baseline missing ${m.key}`);
    for(const field of ['engine','adapter','width','height','sceneSha','dpr','statistic','frames','workload'])assert.deepEqual(m[field],old[field],`Baseline ${m.key}: incompatible ${field}`);
    assert.deepEqual(m.window,old.window,`Baseline ${m.key}: browser viewport changed`);
    finite(old.gpuMs,'baseline GPU ms',.000001);finite(old.cpuMs,'baseline CPU ms',.000001);
    const gpuRatio=m.gpuMs/old.gpuMs,cpuRatio=m.cpuMs/old.cpuMs,limit=1+budgets.regressionPercent/100;
    checks.push({key:m.key,pass:gpuRatio<=limit&&cpuRatio<=limit,gpuRatio,cpuRatio,limit});
  }
  assert.ok(checks.length,'No real metrics available for a baseline comparison');
  return checks;
}
function syntheticImage(width=80,height=64,color=[16,16,16,255]) {
  const rgba=Buffer.alloc(width*height*4);for(let i=0;i<rgba.length;i+=4)for(let k=0;k<4;k++)rgba[i+k]=color[k];
  return {width,height,rgba};
}
function paint(im,x,y,w,h,color) {for(let yy=y;yy<y+h;yy++)for(let xx=x;xx<x+w;xx++)for(let k=0;k<4;k++)im.rgba[(yy*im.width+xx)*4+k]=color[k];return im;}
const TELEMETRY_FIXTURE=`[DX12] Adapter: NVIDIA GeForce RTX 2080 | SM 6.6 | MeshShaders=1 | EnhancedBarriers=1 | DXR1.1=1 | Tearing=1
[Streamline] Ready: DLSS-RR DLSS-SR Reflex (DLSS-RR=1, DLSS-SR=1, Reflex=1, DLSS-FG=0)
=== FRAME NATIVE DX12 BENCHMARK (10000 OBJECTS / 10000 INSTANCES @ 1440x860) ===
Adapter:         NVIDIA GeForce RTX 2080
Avg GPU frame:   4.500 ms (222.2 GPU FPS)
Avg CPU submit:  2.000 ms
Drawn instances: 1300 (P1=1200, P2=100, OccludedRetest=6000) | VisMeshlets=2200
DXR PathTracer:  DLSS-RR Quality | 960x573 -> 1440x860 | 90 spp | Streamline: DLSS-RR DLSS-SR Reflex
`;
async function selfTests() {
  const results=[];
  const test=async(name,fn)=>{const start=performance.now();await fn();results.push({name,status:'PASS',ms:+(performance.now()-start).toFixed(2)});console.log(`[self-test PASS] ${name}`);};
  await test('CLI validates mode/frames/paths and rejects unknown options',()=>{
    const o=parseArgs(['--dry-run','--mode=native','--scene=tests/scenes/Путь с пробелами.hash','--frames=90']);
    assert.equal(o.scenes[0],'tests/scenes/Путь с пробелами.hash');assert.equal(o.dryRun,true);
    for(const args of [['--mode=cpu'],['--frames=15'],['--frames=NaN'],['--timeout-ms=Infinity'],['--native-size=0x100'],['--oops'],['--out=']])assert.throws(()=>parseArgs(args));
  });
  await test('Native plan uses actual CLI, distinct line-only/control modes, no shell quoting',()=>{
    for(const mode of MODES) {
      const a=captureArgs({scene:'C:\\Сцены с пробелами\\car.hash',mode,scriptPath:'C:\\Probe files\\run.json',shotPath:'C:\\Output\\вид.png',frames:90});
      assert.ok(a.includes('--open=C:\\Сцены с пробелами\\car.hash'));
      assert.ok(a.includes('--screenshot=C:\\Output\\вид.png'));assert.ok(!a.includes('--ai-exit'));
      assert.ok(!a.includes('--render-isoparms'));
      if(mode.id==='render-isoparms')assert.ok(a.includes('--render')&&a.includes('--render-iso'));
    }
    assert.deepEqual(MODES.find(m=>m.id==='wire').native,['--wire']);assert.deepEqual(MODES.find(m=>m.id==='solid-wire').native,['--solid-wire']);
    assert.equal(nativeScript('empty').commands[0].tool,'scene.new');assert.equal(nativeScript('stock').commands[1].args.kind,'car');
  });
  await test('All 10k/100k/500k budgets validated, missing/non-finite fields rejected',()=>{
    validateBudgets(structuredClone(DEFAULT_BUDGETS));
    const b=structuredClone(DEFAULT_BUDGETS);b.native.solid[10000].gpuMs=NaN;assert.throws(()=>validateBudgets(b));
    delete b.native.solid[500000];assert.throws(()=>validateBudgets(b));
  });
  const colored=paint(paint(syntheticImage(),20,16,30,30,[180,105,66,255]),25,20,8,8,[50,100,150,255]);
  for(const color of [2,6])for(let f=0;f<=4;f++)await test(`PNG real filters ${f}, ${color===2?'RGB':'RGBA'}, split IDAT`,()=>{
    const png=encodePng(colored,f,color,true),decoded=decodePng(png);
    assert.equal(decoded.width,colored.width);assert.deepEqual(decoded.rgba,colored.rgba);
  });
  await test('PNG rejects bad CRC, truncated bytes, invalid filter, inflation overflow, huge header',()=>{
    const png=encodePng(colored),crc=Buffer.from(png);crc[crc.length-5]^=1;assert.throws(()=>decodePng(crc),/CRC/);
    assert.throws(()=>decodePng(png.subarray(0,png.length-8)),/Truncated|exceeds/);
    const bad=encodePng(colored,5);assert.throws(()=>decodePng(bad),/filter/);
    const ihdr=Buffer.from(png.subarray(16,29));ihdr.writeUInt32BE(20000,0);ihdr.writeUInt32BE(20000,4);
    assert.throws(()=>decodePng(Buffer.concat([PNG_SIGNATURE,pngChunk('IHDR',ihdr),png.subarray(33)])),/dimensions/);
    const inflated=Buffer.concat([PNG_SIGNATURE,png.subarray(8,33),pngChunk('IDAT',deflateSync(Buffer.alloc(100000))),pngChunk('IEND',Buffer.alloc(0))]);
    assert.throws(()=>decodePng(inflated));
  });
  await test('Pixel controls reject one-color, transparent, neon and salt-and-pepper images',()=>{
    assert.deepEqual(imageProblems(colored).problems,[]);
    assert.ok(imageProblems(syntheticImage()).problems.length);
    assert.deepEqual(imageProblems(syntheticImage(),{empty:true}).problems,[]);
    assert.ok(imageProblems(syntheticImage(80,64,[0,0,0,0]),{empty:true}).problems.length);
    assert.ok(imageProblems(syntheticImage(80,64,[255,0,255,255]),{empty:true}).problems.length);
    const noisy=syntheticImage(80,64,[120,120,120,255]);
    for(let y=2;y<62;y+=3)for(let x=2;x<78;x+=3)paint(noisy,x,y,1,1,[255,255,255,255]);
    assert.ok(imageProblems(noisy).problems.some(p=>p.includes('impulses')||p.includes('corruption')));
  });
  await test('Independent wire support accepts strokes, rejects broad fill and isolated off-line changes',()=>{
    const solid=paint(syntheticImage(),15,12,50,40,[150,130,100,255]),wire=syntheticImage();
    paint(wire,15,12,50,1,[70,100,120,255]);paint(wire,15,51,50,1,[70,100,120,255]);
    paint(wire,15,12,1,40,[70,100,120,255]);paint(wire,64,12,1,40,[70,100,120,255]);
    const overlay={...solid,rgba:Buffer.from(solid.rgba)};paint(overlay,15,12,50,1,[90,90,90,255]);
    const good=overlayDifference(solid,overlay,wire);assert.ok(good.changed>=8);assert.equal(good.offLinePixels,0);
    paint(overlay,30,25,10,10,[200,200,200,255]);assert.ok(overlayDifference(solid,overlay,wire).offLinePixels>=100);
    const one={...solid,rgba:Buffer.from(solid.rgba)};paint(one,35,30,1,1,[255,255,255,255]);assert.equal(overlayDifference(solid,one,wire).offLinePixels,1);
  });
  await test('Independent background mask handles clipped strokes, dense wires and intersections',()=>{
    const background=syntheticImage(),wire=syntheticImage(),solid=paint(syntheticImage(),8,8,64,48,[150,130,100,255]);
    paint(wire,0,0,80,1,[70,100,120,255]);paint(wire,0,0,1,64,[70,100,120,255]);
    for(let x=14;x<34;x+=2)paint(wire,x,12,1,30,[70,100,120,255]);
    paint(wire,12,25,30,1,[70,100,120,255]);
    const overlay={...solid,rgba:Buffer.from(solid.rgba)};
    for(let p=0;p<wire.width*wire.height;p++)if(wire.rgba[p*4]!==16)for(let k=0;k<3;k++)overlay.rgba[p*4+k]=80;
    const good=overlayDifference(solid,overlay,wire,background);assert.equal(good.offLinePixels,0);assert.ok(good.changed>300);
    paint(overlay,55,40,4,4,[220,220,220,255]);assert.equal(overlayDifference(solid,overlay,wire,background).offLinePixels,16);
    const blank=diffImages(syntheticImage(),background);assert.equal(blank.changed,0,'A grid/background-only capture supplies no scene signal');
  });
  await test('Empty VRAM oracle rejects garbage and quad rejects a missing panel',()=>{
    const a=syntheticImage(),b=syntheticImage();paint(b,25,25,8,8,[255,10,255,255]);assert.equal(diffImages(a,b).changed,64);
    const q=syntheticImage(160,128);for(const [x,y] of [[15,12],[95,12],[15,76],[95,76]])paint(q,x,y,30,30,[160,90,50,255]);
    assert.ok(quadPanels(q).every(p=>!imageProblems(p).problems.length));
    paint(q,80,64,80,64,[16,16,16,255]);assert.ok(imageProblems(quadPanels(q)[3]).problems.length);
  });
  await test('Telemetry parses real native text and correct post-frustum Hi-Z rate',()=>{
    const t=parseTelemetry(TELEMETRY_FIXTURE,{benchmark:true});assert.equal(t.gpuMs,4.5);assert.equal(t.cpuMs,2);
    assert.equal(t.hiZPercent,100*5900/7200);assert.equal(t.rrActive,true);assert.equal(t.dxrActive,true);
    assert.deepEqual(hardwareProblems(t,{render:true}),[]);
    const progressive=parseTelemetry(TELEMETRY_FIXTURE.replace('DXR PathTracer:  DLSS-RR Quality','DXR PathTracer:  Progressive'),{benchmark:true});
    assert.ok(hardwareProblems(progressive,{render:true}).length,'Progressive fallback cannot pass RR');
  });
  await test('Telemetry rejects missing GPU/CPU/cull records, NaN, zero GPU and inconsistent counters',()=>{
    for(const text of [TELEMETRY_FIXTURE.replace(/^Avg GPU frame:.*\n/m,''),TELEMETRY_FIXTURE.replace(/^Avg CPU submit:.*\n/m,''),
      TELEMETRY_FIXTURE.replace(/^Drawn instances:.*\n/m,''),TELEMETRY_FIXTURE.replace('4.500 ms','NaN ms'),TELEMETRY_FIXTURE.replace('4.500 ms','0.000 ms'),
      TELEMETRY_FIXTURE.replace('P2=100','P2=9000'),TELEMETRY_FIXTURE.replace('1300 (P1','1301 (P1')])assert.throws(()=>parseTelemetry(text,{benchmark:true}));
    assert.ok(hardwareProblems(parseTelemetry(TELEMETRY_FIXTURE.replace(/NVIDIA GeForce RTX 2080/g,'Microsoft Basic Render Driver'),{benchmark:true})).length);
  });
  await test('Native exit 0 does not conceal failed or truncated AI receipts',()=>{
    const script=nativeScript('empty'),results=script.commands.map(c=>({ok:true,message:JSON.stringify(c.tool==='scene.inspect'?{count:0,objects:[],stats:{triangles:0}}:c.tool==='diagnostics.import'?{entities:0,entityErrors:0}:{})}));
    const receipt={ok:true,results};assert.equal(parseScriptResult('[frameAI] '+JSON.stringify(receipt),script).scene.count,0);
    receipt.results[0].ok=false;assert.throws(()=>parseScriptResult('[frameAI] '+JSON.stringify(receipt),script));
    assert.throws(()=>parseScriptResult('',script));
  });
  await test('Web timestamp gate rejects queue-wall substitutes, stale IDs, and NaN',()=>{
    const diag={timestampQueries:true,frames:[1,2,3].map(id=>({id,cpuMs:1,gpuMs:2}))};assert.equal(frameSummary(diag).gpuMs,2);
    assert.throws(()=>frameSummary({...diag,timestampQueries:false}));
    assert.throws(()=>frameSummary({...diag,frames:[diag.frames[0],diag.frames[0],diag.frames[0]]}));
    assert.throws(()=>frameSummary({...diag,frames:diag.frames.map(f=>({...f,gpuMs:NaN}))}));
    const settled=frameSummary({...diag,frames:diag.frames.map((f,i)=>({...f,source:'Path tracer',gpuMs:3+i}))},{render:true});
    assert.equal(settled.gpuMs,5);assert.equal(settled.gpuIndependentSamples,null);assert.match(settled.statistic,/last-pathtracer-dispatch/);
    assert.throws(()=>frameSummary(diag,{render:true}));
  });
  await test('Active RTX gate rejects inactive RTX, software, and redacted ambiguous identity',()=>{
    const devices=[{vendorId:0x10de,deviceId:0x1e87,deviceString:'NVIDIA GeForce RTX 2080'},
      {vendorId:0x10de,deviceId:0x1b81,deviceString:'NVIDIA GeForce GTX 1070'}];
    assert.ok(matchActiveRtxAdapter({vendor:'nvidia',device:'0x1e87',isFallbackAdapter:false},devices));
    assert.throws(()=>matchActiveRtxAdapter({vendor:'nvidia',device:'0x1b81'},devices));
    assert.throws(()=>matchActiveRtxAdapter({vendor:'nvidia',device:''},devices));
    assert.throws(()=>matchActiveRtxAdapter({vendor:'nvidia',device:'0x1e87',isFallbackAdapter:true},devices));
  });
  await test('Projection applicability distinguishes a planar face, an edge-on face and a curve',()=>{
    const item={hash:'panel',type:'mesh',visible:true,enabled:true,bounds:{min:[0,0,0],max:[10,10,0]},mesh:{visible:true,triangles:2}};
    const state={objects:[item],view:{frame:{right:[1,0,0],up:[0,1,0]}}};
    assert.equal(webProjectionExpectation(state).signalExpected,true);
    state.view.frame.up=[0,0,1];assert.equal(webProjectionExpectation(state).signalExpected,false);
    state.objects=[{...item,type:'spline',mesh:null,spline:{segments:1}}];assert.equal(webProjectionExpectation(state).signalExpected,true);
  });
  await test('Quad DOM validates real non-overlapping quadrants and missing-pane failures',()=>{
    const layout={viewport:{x:0,y:0,width:400,height:300},panels:[0,1,2,3].map(index=>({index,x:(index%2)*200,y:Math.floor(index/2)*150,width:200,height:150,canvases:1}))};
    validateQuadDom(layout);assert.throws(()=>validateQuadDom({...layout,panels:layout.panels.slice(0,3)}));
    assert.throws(()=>validateQuadDom({...layout,panels:layout.panels.map(p=>({...p,x:0,y:0}))}));
  });
  await test('Parity compares GUID/hierarchy/mm conversion and discloses native truncation',()=>{
    const n={count:1,objects:[{hash:'ab',name:'Cube',parent:null,visible:true,enabled:true,pos:[1,2,3],mesh:{triangles:12,generated:false}}],stats:{triangles:12}};
    const w={objects:[{...n.objects[0],worldMatrix:[1,0,0,0,0,1,0,0,0,0,1,0,1000,2000,3000,1]}],stats:{triangles:12}};
    assert.deepEqual(compareScenes(n,w).problems,[]);
    w.objects[0].parent='missing';assert.ok(compareScenes(n,w).problems.length);
    assert.equal(compareScenes({...n,count:600},w).completeInventory,false);
  });
  await test('Baseline requires compatible real measurements and catches performance regression',()=>{
    const metric={key:'test',engine:'native',adapter:'RTX test fixture',width:1440,height:860,workload:'test fixture',statistic:'mean',frames:90,cpuMs:1,gpuMs:2};
    const prior={schema:'frame-pro-w3h-e2e-v1',status:'PASS',dryRun:false,metrics:[metric]};
    assert.equal(compareBaseline({metrics:[{...metric,gpuMs:2.4}]},prior,DEFAULT_BUDGETS)[0].pass,true);
    assert.equal(compareBaseline({metrics:[{...metric,gpuMs:3}]},prior,DEFAULT_BUDGETS)[0].pass,false);
    assert.throws(()=>compareBaseline({metrics:[{...metric,width:2880}]},prior,DEFAULT_BUDGETS));
    assert.throws(()=>compareBaseline({metrics:[metric]},{...prior,dryRun:true},DEFAULT_BUDGETS));
  });
  await test('HTTP serves actual WASM MIME/bytes, missing files fail, encoded traversal blocked',async()=>{
    const s=await serveRepository();
    try {
      const response=await fetch(s.url+'/wasm/frame-core.wasm');assert.equal(response.status,200);assert.equal(response.headers.get('content-type'),'application/wasm');
      const bytes=Buffer.from(await response.arrayBuffer());assert.equal(digest(bytes),digest(await readFile(join(ROOT,'wasm/frame-core.wasm'))));
      assert.ok(WebAssembly.validate(bytes),'Shipped WASM is invalid');
      assert.equal((await fetch(s.url+'/not-a-frame-file-w3h')).status,404);
      assert.equal((await fetch(s.url+'/%2e%2e%2f%2e%2e%2fetc/passwd')).status,403);
      assert.equal((await fetch(s.url+'/%5c..%5csecret')).status,403);
      assert.equal((await fetch(s.url+'/favicon.ico')).status,204);
      assert.deepEqual(await (await fetch(s.url+'/__frame/gpu-memory')).json(),{gpus:null});
    } finally {await s.close();}
  });
  await test('Process supervisor preserves Unicode args/CWD and treats nonzero exit as failure',async()=>{
    const dir=await mkdtemp(join(tmpdir(),'frame-w3h-dry-'));
    try {
      const cwd=join(dir,'Пустая папка с пробелами');await mkdir(cwd);
      const arg='Путь с пробелами & $ literal';
      const r=await runProcess(process.execPath,['-e','console.log(JSON.stringify({cwd:process.cwd(),arg:process.argv[1]}))',arg],{cwd,timeoutMs:10000});
      assert.equal(processProblem(r),null);assert.deepEqual(JSON.parse(r.stdout),{cwd,arg});
      const failed=await runProcess(process.execPath,['-e','process.exit(7)'],{timeoutMs:10000});assert.ok(processProblem(failed));
    } finally {await rm(dir,{recursive:true,force:true});}
  });
  await test('Process supervisor enforces timeout without lingering child',async()=>{
    const r=await runProcess(process.execPath,['-e',
      "const {spawn}=require('node:child_process');spawn(process.execPath,['-e','setInterval(()=>{},1000)'],{stdio:['ignore',process.stdout,process.stderr]});setInterval(()=>{},1000)"],{timeoutMs:300});
    assert.equal(r.timedOut,true);assert.ok(processProblem(r));assert.equal(children.size,0);
    assert.equal(r.cleanup.requested,true);assert.equal(r.cleanup.closeObserved,true);
    assert.equal(r.cleanup.treeTerminated,true);assert.equal(r.cleanup.unresolved,false);
    assert.ok(r.ms<8500,'Timeout plus bounded tree cleanup exceeded its grace');
  });
  await test('Native environment isolates MRU/cache without changing parent environment',async()=>{
    const dir=await mkdtemp(join(tmpdir(),'frame-w3h-private-env-'));
    const before={LOCALAPPDATA:process.env.LOCALAPPDATA,TEMP:process.env.TEMP,TMP:process.env.TMP};
    try {
      const env=await nativeRuntimeEnv(dir);
      for(const key of ['LOCALAPPDATA','TEMP','TMP']) {
        assert.ok(env[key].startsWith(dir+sep));assert.ok(await exists(env[key]));
        assert.equal(Object.keys(env).filter(k=>k.toUpperCase()===key).length,1);
      }
      assert.deepEqual({LOCALAPPDATA:process.env.LOCALAPPDATA,TEMP:process.env.TEMP,TMP:process.env.TMP},before);
      const r=await runProcess(process.execPath,['-e','console.log(JSON.stringify({appdata:process.env.LOCALAPPDATA,temp:process.env.TEMP,tmp:process.env.TMP}))'],{env,timeoutMs:10000});
      assert.equal(processProblem(r),null);assert.deepEqual(JSON.parse(r.stdout),{appdata:env.LOCALAPPDATA,temp:env.TEMP,tmp:env.TMP});
    } finally {await rm(dir,{recursive:true,force:true});}
  });
  return results;
}
async function sourceIdentity() {
  const paths={index:'index.html',wasm:'wasm/frame-core.wasm',serviceWorker:'frame-sw.js',nativeMain:'native/src/app_frame/main.cpp',harness:'tests/pro-w3h-visual-e2e-harness.mjs'};
  const result={};for(const [key,p] of Object.entries(paths))result[key]={path:p,...await fileIdentity(join(ROOT,p))};
  const git=await runProcess('git',['rev-parse','HEAD'],{timeoutMs:10000});
  result.commit=git.code===0?git.stdout.trim():null;
  return result;
}
function plan(o,scenes,budgets) {
  const native=o.mode!=='web',web=o.mode!=='native';
  return {selectedMode:o.mode,sceneCount:scenes.length,sceneBytes:scenes.reduce((n,s)=>n+s.bytes,0),scenes:scenes.map(({path,...s})=>s),
    modes:MODES,nativeSceneCaptures:native?scenes.length*MODES.length:0,nativeBackgroundControls:native?scenes.length*2:0,nativeEmptyControls:native?3:0,
    nativeBenchmarks:native?COUNTS.flatMap(count=>['solid','render'].map(mode=>({count,mode,frames:o.frames}))):[],nativeColdStarts:native?['ASCII spaces','Cyrillic spaces']:[],
    webSceneCaptures:web?scenes.length*MODES.length:0,webBackgroundControls:web?scenes.length:0,webEmptyControls:web?3:0,
    nativeExpectedPhysicalSize:o.nativeSize,webCssWindow:o.webSize,webDpr:1,budgets,
    qualification:'PLAN ONLY. Synthetic CPU tests are not observations of DX12, DXR, DLSS-RR, WebGPU, DPI or deployed Pages.'};
}
async function main() {
  const o=parseArgs(process.argv.slice(2));if(o.help){help();return;}
  const budgets=validateBudgets(o.budgets?JSON.parse(await readFile(o.budgets,'utf8')):structuredClone(DEFAULT_BUDGETS));
  const scenes=await discoverScenes(o),launchPlan=plan(o,scenes,budgets);
  if(o.dryRun) {
    console.log('[dry-run] Dependency-free CPU infrastructure checks; no Playwright import or GPU launch.');
    const tests=await selfTests();
    const result={schema:'frame-pro-w3h-e2e-v1',dryRun:true,status:'PASS',selfTests:tests,plan:launchPlan,sources:await sourceIdentity(),hardwareQualification:'NOT_RUN'};
    if(o.out) {await mkdir(o.out,{recursive:true});const dir=await mkdtemp(join(o.out,'dry-run-'));await saveJson(join(dir,'report.json'),result);console.log('Dry-run report: '+join(dir,'report.json'));}
    console.log(JSON.stringify({status:result.status,dryRun:true,selfTests:tests.length,hardwareQualification:'NOT_RUN',plan:launchPlan},null,2));
    return;
  }
  const parent=o.out||tmpdir();await mkdir(parent,{recursive:true});const out=await mkdtemp(join(parent,'frame-w3h-'));
  const report={schema:'frame-pro-w3h-e2e-v1',dryRun:false,status:'BLOCKED',started:new Date().toISOString(),
    runtime:{node:process.version,platform:process.platform,arch:process.arch},options:o,budgets,plan:launchPlan,sources:await sourceIdentity(),
    checks:[],cases:[],metrics:[],parity:[],output:out,
    limitations:['PNG checks detect corruption symptoms; Native has no verified raw-HDR NaN oracle.',
      'Web raw-HDR check samples 25 points, not every radiance value.',
      'Static-cache PWA upgrades, crash recovery and 100–200% DPI interaction require the separate audit checklist.',
      'Default absolute timing ceilings are provisional smoke budgets; no historical regression measurement without --baseline.']};
  const rec=makeRecorder(report);console.log(`E2E output: ${out}\nDiscovered ${scenes.length} scenes; mode=${o.mode}`);
  const stop=()=>{interrupted=true;for(const child of children)void killTree(child);};
  process.once('SIGINT',stop);process.once('SIGTERM',stop);
  try {
    if(o.mode!=='web')await rec.run('native/matrix',()=>runNative(o,scenes,budgets,out,report,rec));
    if(o.mode!=='native')await rec.run('web/matrix',()=>runWeb(o,scenes,budgets,out,report,rec));
    if(o.mode==='all')for(const s of scenes)await rec.run('parity/'+s.relative,async()=>{
      const n=report.native?.scenes.find(x=>x.relative===s.relative),w=report.web?.scenes.find(x=>x.relative===s.relative);
      if(!n?.inspect||!w?.inspect)throw blocked('Both real engines must finish this fixture before comparing metrics');
      const comparison=compareScenes(n.inspect,w.inspect);report.parity.push({relative:s.relative,...comparison});
      rec.check('parity/'+s.relative+'/observed-contracts',comparison.problems.length===0,comparison);
      if(!comparison.completeInventory)rec.note('parity/'+s.relative+'/full-inventory',{reason:comparison.limitations[0]});
    });
    if(o.baseline)await rec.run('performance/baseline',async()=>{
      report.regressions=compareBaseline(report,JSON.parse(await readFile(o.baseline,'utf8')),budgets);
      for(const check of report.regressions)rec.check('regression/'+check.key,check.pass,check);
    });
    else report.regressions={status:'UNCALIBRATED',reason:'Absolute smoke ceilings checked; provide a prior successful report via --baseline for relative regression gates'};
    const after=await sourceIdentity();rec.check('source-stability',JSON.stringify(report.sources)===JSON.stringify(after),{before:report.sources,after});
    for(const scene of scenes)rec.check('fixture-stability/'+scene.relative,(await fileIdentity(scene.path)).sha256===scene.sha256,{sha256:scene.sha256});
    if(report.native)rec.check('native/binary-stability',(await fileIdentity(report.native.executable)).sha256===report.native.identity.sha256);
    if(report.native?.standalone)rec.check('native/standalone-binary-stability',(await fileIdentity(report.native.standalone.executable)).sha256===report.native.standalone.identity.sha256);
  } catch(e) {report.checks.push({id:'run',status:'FAIL',error:errorInfo(e)});}
  finally {
    for(const child of children)await killTree(child);
    process.removeListener('SIGINT',stop);process.removeListener('SIGTERM',stop);
    report.finished=new Date().toISOString();
    report.status=interrupted?'INTERRUPTED':report.checks.some(c=>c.status==='FAIL')?'FAIL':report.checks.some(c=>c.status==='BLOCKED')?'BLOCKED':report.checks.some(c=>c.status==='PASS')?'PASS':'BLOCKED';
    report.summary=Object.fromEntries(['PASS','FAIL','BLOCKED','NOT_APPLICABLE'].map(status=>[status,report.checks.filter(c=>c.status===status).length]));
    await saveJson(join(out,'report.json'),report);
    console.log(JSON.stringify({status:report.status,checks:report.summary,report:join(out,'report.json')},null,2));
    process.exitCode=interrupted?130:report.status==='PASS'?0:report.status==='BLOCKED'?2:1;
  }
}
if(process.argv[1]&&resolve(process.argv[1])===fileURLToPath(import.meta.url))main().catch(e=>{console.error(e.stack||e);process.exitCode=e.code==='BLOCKED'?2:1;});
