// Release hosts only. No injected JS, private WASM or instrumented EXE.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {spawn,spawnSync} from 'node:child_process';
import {readFileSync,mkdirSync} from 'node:fs';
import {join,resolve} from 'node:path';
import {embeddedCore} from '../tools/embedded-core.mjs';
import {createInterface} from 'node:readline';
import {chromium} from 'playwright';
import {serve,ready} from '../tools/browser.mjs';
import {repoRoot,connectNativeBridge} from './native-test-harness.mjs';

export const digest = x=>createHash('sha256').update(x).digest('hex');
export const output = join(repoRoot,'tests/results/unified-core');
export function checkInitialPerspective(builds,build,backend,camera) {
  const {revision}=builds.find(b=>b.label===build);
  assert.equal(camera,'ed3733e717ffb66f8c668c94e3fd57fadb01e37ffaa119a5e3b1397790d17379',
    'Unexpected startup camera on '+backend+' at '+revision);
}

function command(bin,args,cwd=repoRoot) {
  const result = spawnSync(bin,args,{cwd,windowsHide:true,encoding:'utf8'});
  assert.equal(result.status,0,result.error?.message || result.stderr);
  return (result.stdout || result.stderr).trim();
}
function describe(dir,label) {
  const git = (...args)=>command('git',args,dir);
  const revision=git('rev-parse','HEAD'), files={};
  const coreSourceId=command(join(repoRoot,'native/.toolchain/cmake/bin/cmake.exe'),['-P','native/cmake/CoreId.cmake'],dir);
  assert.match(coreSourceId,/^[a-f0-9]{64}$/);
  for (const path of ['Frame.exe','index.html','frame-sw.js','Frame.html']) {
    const file=join(dir,path), bytes=readFileSync(file);
    files[path]={sha256:digest(bytes),bytes:bytes.length};
    if (path==='Frame.exe') {
      assert.ok(!bytes.includes('testBypass'));
      assert.ok(bytes.includes(coreSourceId),'EXE source mismatch in '+dir);
      continue;
    }
    if (path!=='Frame.html')
      assert.equal(git('hash-object','--no-filters',file),git('rev-parse',revision+':'+path),path+' differs from Git');
    if (path==='index.html') {
      const wasm=embeddedCore(bytes);
      assert.ok(!WebAssembly.Module.exports(new WebAssembly.Module(wasm)).some(e=>e.name.startsWith('frame_test_')));
      files.core={sha256:digest(wasm),bytes:wasm.length};
    }
  }
  command(process.execPath,['tools/standalone-editor.mjs','--check'],dir);
  return {dir,revision,label,files,coreSourceId};
}
export async function withBuilds(run) {
  mkdirSync(output,{recursive:true});
  const builds=[];
  if(process.env.FRAME_BASELINE_DIR)builds.push(describe(resolve(process.env.FRAME_BASELINE_DIR),'accepted'));
  builds.push(describe(repoRoot,'current'));
  await run(builds);
}

export async function webHost(dir) {
  const server = await serve(dir);
  let browser;
  const close = async()=>{await browser?.close(); await server.close();};
  try {
    const start = performance.now();
    browser = await chromium.launch({headless:true,channel:'chromium',executablePath:process.env.FRAME_BROWSER||undefined,
      args:['--enable-unsafe-webgpu','--disable-background-timer-throttling','--disable-renderer-backgrounding']});
    const page = await browser.newPage({viewport:{width:1280,height:900},deviceScaleFactor:1,serviceWorkers:'block'});
    await page.goto(server.url+'/index.html');
    await ready(page);
    const startup = performance.now()-start;
    const cdp = await browser.newBrowserCDPSession();
    const adapter = await page.evaluate(()=>{
      const a=frameEngine.renderer.device.adapterInfo;
      return {vendor:a.vendor,description:a.description,fallback:a.isFallbackAdapter,dpr:devicePixelRatio};
    });
    assert.ok(adapter.vendor && !adapter.fallback && !/software|swiftshader|llvmpipe/i.test(JSON.stringify(adapter)));
    assert.equal(adapter.dpr,1);
    return {startup,close,adapter:{...adapter,browser:browser.version()},
      pids:async()=> (await cdp.send('SystemInfo.getProcessInfo')).processInfo.map(p=>p.id).sort((a,b)=>a-b),
      call:(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),
      transfers:()=>page.evaluate(()=>performance.getEntries()
        .filter(e=>['navigation','resource'].includes(e.entryType) && e.name.startsWith(location.origin+'/'))
        .map(e=>({file:new URL(e.name).pathname,body:e.encodedBodySize,transfer:e.transferSize})))
    };
  } catch (error) { await close(); throw error; }
}

export async function desktopHost(dir) {
  let adapter;
  const start = performance.now();
  const api = await connectNativeBridge({executable:join(dir,'Frame.exe'),mode:'desktop',repoRoot:dir,
    onDiagnostic:line=>{if(line.includes('[DX12] Adapter:')) adapter=line;}});
  if (!adapter || /warp|software/i.test(adapter)) { await api.close(); throw Error('Expected hardware DX12'); }
  return {adapter,startup:performance.now()-start,pids:async()=>[api.pid],
    call:(name,args={})=>name==='api.batch'?api.request({op:'call',tool:name,args}):api.call(name,args),
    close:async()=>{const result=await api.close(); assert.ok(result.quitAcknowledged && result.code===0);}
  };
}

export function counterReader() {
  const script=readFileSync(new URL('./ungroup-counters.ps1',import.meta.url),'utf8');
  const child=spawn('powershell.exe',['-NoProfile','-NonInteractive','-Command',script],
    {stdio:['pipe','pipe','inherit'],windowsHide:true});
  const lines=createInterface({input:child.stdout})[Symbol.asyncIterator]();
  return {read:async ids=>{
    child.stdin.write(ids.join(',')+'\n');
    const row=await lines.next();
    assert.ok(!row.done,'Windows counters unavailable');
    return JSON.parse(row.value);
  },close:()=>child.stdin.end()};
}

export const driver=()=>command('nvidia-smi',['--query-gpu=name,driver_version,memory.total','--format=csv,noheader,nounits']);
