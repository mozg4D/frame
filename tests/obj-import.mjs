import {readFile,writeFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {launch,ready} from '../tools/browser.mjs';
const sha=b=>createHash('sha256').update(b).digest('hex');
// Independent source reader; runtime parser/triangulator is never used as the oracle.
function reference(bytes){
 const original=[],positions=[],used=new Map();let triangles=0,uvCorners=0;
 const lines=bytes.toString().replace(/\\\r?\n/g,' ').replace(/#[^\n]*/g,'').split(/\r?\n/);
 for(const line of lines){const t=line.trim().split(/\s+/);if(t[0]==='v')original.push(t.slice(1,4).map(Number));
  if(t[0]==='f'){triangles+=t.length-3;for(const token of t.slice(1)){const x=Number(token.split('/')[0]),id=x<0?original.length+x:x-1;if(!used.has(id)){used.set(id,positions.length/3);positions.push(...original[id]);}if(token.split('/')[1])uvCorners++;}}
 }return {positions:Float32Array.from(positions),triangles,uvCorners};
}
export async function objImportChecks(page){
 const expectedConsoleErrors=[],requestedLibraries=[];
 const noteRequest=request=>{if(new URL(request.url()).pathname.endsWith('.mtl'))requestedLibraries.push(request.url());};
 page.on('request',noteRequest);
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const t=performance.now(),result=await fn(),ms=performance.now()-t;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return result;};
 try{
  const sources=JSON.parse(await readFile(new URL('scenes/obj-import/sources.json',import.meta.url)));
  check('At least ten distinct upstream OBJ files',sources.length>=10&&new Set(sources.map(f=>f.sha256)).size>=10);
  const companions={
   'box.obj':['box.mtl','Material'], 'capsule.obj':['capsule.mtl','material0'],
   'fuze.obj':['fuze.obj.mtl','a-super-duper-material'], 'ico4uv.obj':['ico4uv.mtl','None'], 'rabbit.obj':['rabbit.mtl','default'],
  };
  const missing={'chair_model.obj':'model.mtl','polygonfaces.obj':'surface.mtl','quadknot.obj':'quadknot.obj.mtl'};
  for(const f of sources){
   const bytes=await readFile(new URL('scenes/obj-import/'+f.name,import.meta.url)),expected=reference(bytes);check(f.name+' unmodified upstream digest',sha(bytes)===f.sha256);
   const url=new URL('tests/scenes/obj-import/'+f.name,page.url()),companion=companions[f.name],library=companion?.[0]||missing[f.name];
   const requestStart=requestedLibraries.length;
   const response=library?page.waitForResponse(r=>r.url()===new URL(library,url).href&&r.request().method()==='GET',{timeout:8000}):null;
   const [opened,mtl]=await Promise.all([measure(f.name+' import',8000,()=>call('scene.open',{url:url.href})),response]);
   const n=opened.objects.find(n=>n.mesh),g=await call('diagnostics.mesh',{id:n.hash,geometry:true});
   if(companion){
    const {materials}=await call('scene.inspect'),names=n.tags.filter(t=>t.kind==='material').map(t=>materials[t.material]?.name);
    check(f.name+' imports the assigned upstream materials',mtl.status()===200&&companion.slice(1).every(name=>names.includes(name)),{names,status:mtl.status()});
    if(f.name==='box.obj'){
     // The upstream MTL defines two identical PBR records on separate face ranges.
     const {materials:bindings}=await call('diagnostics.appearance',{id:n.hash,faces:[0,7,8,11]});
     check('Equal OBJ materials share one PBR resource and retain both face ranges',names.length===2&&new Set(n.tags.filter(t=>t.kind==='material').map(t=>t.material)).size===1&&bindings.length===2&&bindings.some(b=>b.triangles===8&&b.samples.map(s=>+s.selected).join('')==='1100')&&bindings.some(b=>b.triangles===4&&b.samples.map(s=>+s.selected).join('')==='0011'),{names,bindings});
    }
   }else if(mtl){
    check(f.name+' recovers from its missing upstream material library',mtl.status()===404&&n.tags.every(t=>t.kind!=='material'),{url:mtl.url(),status:mtl.status(),tags:n.tags});
    expectedConsoleErrors.push({text:'Failed to load resource: the server responded with a status of 404 (Not Found)',url:mtl.url(),count:1});
   }else if(f.name==='wallhole.obj'){
    check('An OBJ without assigned faces skips its unused material library',requestedLibraries.length===requestStart&&n.tags.every(t=>t.kind!=='material'),requestedLibraries.slice(requestStart));
   }
   check(f.name+' independent source geometry',g.finite&&g.indicesValid&&g.positionsSHA256===sha(Buffer.from(expected.positions.buffer))&&g.triangles===expected.triangles,{vertices:g.vertices,triangles:g.triangles,expected:expected.triangles});
   const appearance=await call('diagnostics.appearance',{id:n.hash});check(f.name+' corner UV ownership',expected.uvCorners?appearance.uv?.corners===g.triangles*3:!appearance.uv,appearance.uv);
  }
  const mixed='v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\nvt 0.25 0.75\nvt 0.5 0.5\nvt 0.75 0.25\nf 1 2 3\nf 1/1 3/2 4/3\nf 1 4 2\n',n=(await call('scene.open',{name:'mixed.obj',base64:Buffer.from(mixed).toString('base64')})).objects[0],uv=await call('diagnostics.appearance',{id:n.hash,corners:[0,1,2,3,4,5,6,7,8]});
  check('Mixed OBJ retains supplied UV and initializes missing corners',uv.uv?.corners===9&&JSON.stringify(uv.uv.samples.map(s=>s.value))===JSON.stringify([[0,0],[0,0],[0,0],[0.25,0.25],[0.5,0.5],[0.75,0.75],[0,0],[0,0],[0,0]]),uv.uv);
  const hash=await call('scene.export',{includeData:true}),reopened=await call('scene.open',{name:'mixed.hash',base64:hash.base64}),after=await call('diagnostics.appearance',{id:reopened.objects[0].hash});check('Mixed UV persists in native HASH',uv.uv.sha256===after.uv.sha256);
  return {pass:true,checks,timings,models:sources.length,expectedConsoleErrors};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}finally{page.off('request',noteRequest);}
}
if(process.argv[1]===fileURLToPath(import.meta.url)){const s=await launch({headless:process.argv.includes('--headless')}),errors=[];try{await ready(s.page);s.page.on('pageerror',e=>errors.push(e.message));await s.page.evaluate(()=>{window.__objGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__objGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});const result=await objImportChecks(s.page);result.gpu=await s.page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:__objGPU}));result.errors=errors;result.pass&&=!errors.length&&!result.gpu.validation&&!result.gpu.uncaptured.length;result.indexSHA256=sha(await readFile(new URL('../index.html',import.meta.url)));await writeFile(new URL('results/obj-import.json',import.meta.url),JSON.stringify(result,null,2));console.log(JSON.stringify({pass:result.pass,checks:result.checks.length,models:result.models,error:result.error,gpu:result.gpu,errors},null,2));process.exitCode=result.pass?0:1;}finally{await s.close();}}
