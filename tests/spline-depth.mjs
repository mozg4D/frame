// Source and CPU contracts only. No adapter is requested; this is not WGSL compilation.
import {checkCageUniformColors} from './spline-palette.mjs';
import {extractEntry,extractFunction,findCode,hasCode,replaceCode} from './source-extract.mjs';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import {createHash} from 'node:crypto';

const f=Math.fround,levels=2**24-1;
const depth=(z,n,far,bias=0,ortho=false)=>{z=f(z);n=f(n);far=f(far);const p=ortho?f(f(z-n)/f(far-n)):f(f(f(far*z)-f(n*far))/f(far-n)),w=ortho?1:z;return Math.round(f(f(p-f(f(bias)*w))/w)*levels);};
const lineOf=s=>s.slice(s.indexOf('@vertex fn line('),s.indexOf('@vertex fn point('));
const contract=s=>{const line=lineOf(s);assert.ok(line.includes('var p=project(vec3f(points[i*3u],points[i*3u+1u],points[i*3u+2u]));'));assert.ok(line.includes('return Out(p,vec2f(0),'));assert.ok(!/p(?:\.[xyzw]|\[)[^;]*=/.test(line));assert.ok(hasCode(s,"depthWriteEnabled:false,depthCompare:point===1?'always':'less-equal'"));};

export async function splineCageShaderSource(html){
 const match=html.match(/const\s+CAMERA_RELATIVE_WGSL\s*=\s*`([\s\S]*?)`;/);assert.ok(match,'Missing reviewed camera helper');const helper=match[1];
 assert.equal(createHash('sha256').update(helper).digest('hex'),'caaa0268ee18b666e186c8beda691e21abbc0de606bf117d1b914a3c27b00a2a','Camera helper differs from reviewed source');
 const body=extractFunction(html,'ensureSplinePipelines');let code;
 const renderer={lineTargets:[],device:{createShaderModule:spec=>{assert.equal(spec.label,'spline cage display');code=spec.code;return spec;},createRenderPipelineAsync:async spec=>spec}};
 await Function('renderer','CAMERA_RELATIVE_WGSL','let splinePipelines=null,splinePipelinePromise=null;'+body+';return ensureSplinePipelines();')(renderer,helper);
 assert.equal(typeof code,'string');assert.ok(!code.includes('${'),'Unresolved cage shader interpolation');assert.equal(code.split(helper).length-1,1,'Cage shader must include the reviewed helper once');return code;
}

export async function splineDepthChecks(html){
 html??=await readFile(new URL('../index.html',import.meta.url),'utf8');const checks=[],cases=[],timings=[],warnings=[];
 const check=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(error){checks.push({name,pass:false,error:error.stack});}};
 const body=extractFunction(html,'ensureSplinePipelines');let module,descriptors=[];const device={createShaderModule:o=>(module=o),createRenderPipelineAsync:async o=>(descriptors.push(o),o)},renderer={device,lineTargets:[{format:'bgra8unorm'}]};
 const helper=html.match(/const\s+CAMERA_RELATIVE_WGSL\s*=\s*`([\s\S]*?)`;/)?.[1];assert.ok(helper);
 const start=performance.now();await Function('renderer','CAMERA_RELATIVE_WGSL','let splinePipelines=null,splinePipelinePromise=null;'+body+';return ensureSplinePipelines();')(renderer,helper);timings.push({name:'Execute actual pipeline construction with inert device',ms:performance.now()-start,budgetMs:250});
 check('Native cage shader keeps geometric depth and less-equal testing',()=>contract(body));
 check('Native pipeline builder emits six unchanged roles, no additional depth pass/resource',()=>{assert.equal(descriptors.length,6);assert.equal(module.label,'spline cage display');for(let i=0;i<6;i++){const d=descriptors[i],point=i%3;assert.equal(d.vertex.entryPoint,point?'point':'line');assert.equal(d.depthStencil.format,'depth24plus');assert.equal(d.depthStencil.depthCompare,point===1?'always':'less-equal');assert.equal(d.primitive.topology,point?'triangle-list':'line-list');assert.equal(d.vertex.constants.orthographic,i>=3);}assert.ok(timings[0].ms<250);});
 check('Control-dot bias remains unchanged and is not included in this fix',()=>{assert.equal((body.match(/p\.z-=2e-6\*p\.w/g)||[]).length,1);assert.ok(body.slice(body.indexOf('@vertex fn point(')).includes('else{p.z-=2e-6*p.w;}'));});
 check('Opaque surfaces retain writes and precede original and replica cage draw',()=>{const r=extractFunction(html,'renderGeometry'),draw=extractFunction(html,'issueOpaqueMesh');assert.ok(hasCode(draw,'pass.drawIndexed(row.count)'));const issueAt=findCode(r,'issueOpaqueMesh(pass,opaqueMeshDraw(r,mesh),mesh)'),cageAt=findCode(r,'drawSplineDisplays(pass)');assert.ok(issueAt&&cageAt&&issueAt.start<cageAt.start);assert.ok(hasCode(html,"depthWriteEnabled:true,depthCompare:'less'"));const r2=extractFunction(html,'drawSplineDisplays')+'\n'+extractFunction(html,'encodeSplineDisplays');assert.ok(hasCode(r2,'group(pipelines[0],d.lines)')&&hasCode(r2,'pass.setBindGroup(0,cache.group);')&&hasCode(r2,'pass.draw(d.count)'));assert.ok(hasCode(r2,'scene.curveReplicas'));});
 check('Legacy 34-step and two-step pulls and disabled depth test fail source contracts',()=>{for(const bias of ['2e-6','1.1920929e-7'])assert.throws(()=>contract(body.replace('return Out(p,vec2f(0),color);',`p.z-=${bias}*p.w;return Out(p,vec2f(0),color);`)));assert.throws(()=>contract(replaceCode(body,"point===1?'always':'less-equal'","'always'")));});
 check('Fixed-ratio near/far and camera-distance sweep resolves ordinary front/rear pairs',()=>{for(const ratio of [5000,10000,100000])for(const far of [4,16,100,1000])for(const fraction of [.01,.1,.25,.5,.9]){const near=far/ratio,z=far*fraction,gap=z*.02,face=depth(z,near,far),rear=depth(z+gap,near,far),front=depth(z-gap,near,far),coplanar=depth(z,near,far);assert.ok(rear>=face&&front<=face);assert.equal(coplanar,face);cases.push({kind:'perspective fixed',ratio,near,far,z,gap,front,face,rear,coplanar,resolved:rear>face&&front<face,legacyRear:depth(z+gap,near,far,2e-6)});}assert.ok(cases.filter(c=>c.legacyRear<=c.face&&c.rear>c.face).length>=8);});
 check('Two-step thin-cover negative control leaks where zero lift remains occluded',()=>{for(const gap of [.005,.008]){const face=depth(8,.001,10),rear=depth(8+gap,.001,10),twoStep=depth(8+gap,.001,10,1.1920929e-7);assert.ok(rear>face&&twoStep<=face);cases.push({kind:'thin cover',near:.001,far:10,z:8,gap,face,rear,twoStep});}});
 check('Adaptive-near depth and orthographic depth retain front/rear order at distance',()=>{for(const z of [4,10,2500,100000])for(const ortho of [false,true]){const near=z*.6,far=z*1.4,gap=z*1e-5,face=depth(z,near,far,0,ortho),rear=depth(z+gap,near,far,0,ortho),front=depth(z-gap,near,far,0,ortho);assert.ok(front<face&&face<rear);cases.push({kind:ortho?'orthographic':'adaptive near',near,far,z,gap,face,rear,front});}});
 check('Large guide far with scene-safe close near retains local depth separation',()=>{for(const [near,far,z,gap]of [[1.12e-6,1020.001,.001,5e-6],[1.12e-6,1020.001,.005,5e-6],[1.12e-6,1020.001,.009,5e-6],[.0495,1020.05,.05,5e-6]]){const face=depth(z,near,far),rear=depth(z+gap,near,far),front=depth(z-gap,near,far);assert.ok(front<face&&face<rear);cases.push({kind:'scene-safe near under large guides',near,far,ratio:far/near,z,gap,front,face,rear});}const distantFace=depth(1000,1.12e-6,1020.001),distantRear=depth(1000.01,1.12e-6,1020.001);assert.equal(distantFace,distantRear);});
 check('Near/far clip boundaries remain geometric; no pull changes clip-space membership',()=>{for(const near of [.001,1,1465]){const far=near*10000;for(const ortho of [false,true]){assert.ok(depth(near*.99,near,far,0,ortho)<0);assert.equal(depth(near,near,far,0,ortho),0);assert.ok(Math.abs(depth(far,near,far,0,ortho)-levels)<=2);assert.ok(depth(far*1.01,near,far,0,ortho)>levels);}}});
 check('Coplanar and subprecision ties are explicitly unresolved, not reported as occluded',()=>{const face=depth(8,.001,10),same=depth(8,.001,10),subprecision=depth(8+1e-8,.001,10);assert.equal(face,same);assert.equal(face,subprecision);});
 check('Native dim palette and Enable artwork preserve shape and highlights',()=>{assert.ok(checkCageUniformColors(html));const entry=extractEntry(html,'"ICO_TREE_ENABLE":');const icon=JSON.parse(entry.slice(entry.indexOf(':')+1));assert.ok(icon.includes('width="9" height="9" rx="1" fill="#396d39"'));assert.ok(icon.includes('viewBox="0 0 16 16"'));assert.ok(!/(?:opacity|filter|transform)=/.test(icon));for(const s of ['vec4f(.396,.929,.525,1)','vec4f(.541,1,.671,1)'])assert.ok(hasCode(html,s));});
 check('100000 float32 projections fit completed CPU budget',()=>{const start=performance.now();let sum=0;for(let i=0;i<100000;i++)sum+=depth(4+(i%100)/100,.001,10);const ms=performance.now()-start;assert.ok(Number.isFinite(sum)&&ms<500);timings.push({name:'100000 float32 projections',ms,budgetMs:500});});
 check('Clipping planes preserve scene-safe close near formula',()=>{
  const clipFn=extractFunction(html,'calculateClippingPlanes');
  assert.ok(hasCode(clipFn,'return [orthographic?front:Math.min(Math.max(back/10000,front-padding),sceneNear),back];'));
 });
 return {pass:checks.every(c=>c.pass),indexSHA256:createHash('sha256').update(html).digest('hex'),checks,cases,timings,warnings,shaderValidation:'Source contract and inert builder validated. No WGSL compiler or GPU executed.'};
}
if(process.argv[1]===fileURLToPath(import.meta.url)){const r=await splineDepthChecks();console.log(JSON.stringify(r,null,2));process.exitCode=r.pass?0:1;}
