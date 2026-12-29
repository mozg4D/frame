import {createServer} from 'node:http';
import {readFile,stat} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import {resolve,extname,sep} from 'node:path';
import {chromium} from 'playwright';
export const root=resolve(fileURLToPath(new URL('../',import.meta.url)));
export async function serve(directory=root){
  const root=resolve(directory);
  const server=createServer(async(req,res)=>{try{const url=new URL(req.url,'http://127.0.0.1');if(url.pathname==='/favicon.ico'){res.writeHead(204).end();return;}if(url.pathname==='/__frame/gpu-memory'){res.writeHead(200,{'Content-Type':'application/json'}).end('{"gpus":null}');return;}const path=resolve(root,'.'+decodeURIComponent(url.pathname==='/'?'/index.html':url.pathname));if(!path.startsWith(root+sep)&&path!==resolve(root,'index.html')){res.writeHead(403).end();return;}if(req.method!=='GET'){res.writeHead(405).end();return;}if(!(await stat(path)).isFile()){res.writeHead(404).end();return;}const type={'.html':'text/html; charset=utf-8','.js':'text/javascript','.mjs':'text/javascript','.wasm':'application/wasm','.json':'application/json','.md':'text/plain; charset=utf-8','.webp':'image/webp','.png':'image/png','.svg':'image/svg+xml'}[extname(path)]||'application/octet-stream';res.writeHead(200,{'Content-Type':type,'Cache-Control':'no-store'});res.end(await readFile(path));}catch{res.writeHead(404).end();}});
  await new Promise((ok,no)=>{server.once('error',no);server.listen(0,'127.0.0.1',ok);});return {url:`http://127.0.0.1:${server.address().port}`,close:()=>new Promise(ok=>server.close(ok))};
}
export const isolateHub = context=>context.addInitScript(()=>Object.defineProperty(window,'WebSocket',{value:undefined,configurable:true}));
export async function launch({headless=false,isolated=false,directory=root,serviceWorkers=isolated?'block':'allow'}={}){
  const server=await serve(directory);
  let browser;
  try{
    browser=await chromium.launch({headless,channel:"chromium",executablePath:process.env.FRAME_BROWSER||undefined,
      ignoreDefaultArgs:isolated?['--enable-unsafe-swiftshader']:undefined,
      args:['--enable-unsafe-webgpu','--disable-background-timer-throttling','--disable-renderer-backgrounding']});
    const context=await browser.newContext({viewport:{width:1280,height:900},deviceScaleFactor:Number(process.env.FRAME_DPR||1),
      serviceWorkers});
    // Isolate hardware profiles from the user's running Hub and from background update checks.
    if(isolated)await isolateHub(context);
    const page=await context.newPage();
    await page.goto(server.url+'/index.html');
    return {browser,context,page,url:server.url,owned:true,close:async()=>{await browser.close();await server.close();}};
  }catch(e){await browser?.close();await server.close();throw e;}
}
export async function ready(page){await page.waitForFunction(()=>window.frameAI&&['true','error'].includes(document.querySelector('#frame-engine-canvas')?.dataset.ready),{},{timeout:60000});const status=await page.locator('#frame-engine-canvas').getAttribute('data-ready');if(status!=='true')throw Error('Frame WebGPU startup failed: '+await page.locator('#frame-engine-canvas').getAttribute('data-operation-error'));}
// Only suites that inspect or observe the legacy DOM reports need this mode.
export async function readyWithDiagnostics(page){
  await ready(page);
  await page.evaluate(()=>{window.frameDatasetDiagnostics=true;});
}

export async function hardwareAdapter(page) {
  const adapter = await page.evaluate(() => {
    const a = frameEngine.renderer.device.adapterInfo;
    return a ? {vendor: a.vendor, architecture: a.architecture, device: a.device, description: a.description, isFallbackAdapter: a.isFallbackAdapter ?? null} : null;
  });
  if (!adapter || adapter.isFallbackAdapter === true || /swiftshader|llvmpipe|software/i.test(JSON.stringify(adapter))) {
    throw Error('Hardware WebGPU adapter is required: ' + JSON.stringify(adapter));
  }
  return adapter;
}
