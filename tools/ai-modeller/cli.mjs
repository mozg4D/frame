#!/usr/bin/env node
import {readFile,mkdir} from 'node:fs/promises';
import {resolve,dirname,join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {spawn} from 'node:child_process';
import {loadKernel,DEFAULT_FRAME_SOURCE,sha256} from './kernel.mjs';
import {readProject,writeJSON,buildProject,validateProject} from './project.mjs';
import {editProject,newProject} from './edit.mjs';

const HERE=dirname(fileURLToPath(import.meta.url));
function parse(argv){
  const options={},pos=[];
  for(let i=0;i<argv.length;i++){
    const arg=argv[i];if(!arg.startsWith('--')){pos.push(arg);continue;}
    const eq=arg.indexOf('=');
    if(eq>=0){options[arg.slice(2,eq)]=arg.slice(eq+1);continue;}
    const name=arg.slice(2);options[name]=argv[i+1]&&!argv[i+1].startsWith('--')?argv[++i]:true;
  }
  return {options,pos};
}
const help=`Frame AI modeller — native spline cages, CPU only

  node tools/ai-modeller/cli.mjs init --out study.cage.json
  node tools/ai-modeller/cli.mjs example shoe --out shoe.cage.json
  node tools/ai-modeller/cli.mjs inspect shoe.cage.json
  node tools/ai-modeller/cli.mjs build shoe.cage.json --out mesh.json
  node tools/ai-modeller/cli.mjs render shoe.cage.json --out previews
  node tools/ai-modeller/cli.mjs export shoe.cage.json --out shoe.hash
  node tools/ai-modeller/cli.mjs import shoe.hash --out reopened.cage.json
  node tools/ai-modeller/cli.mjs edit shoe.cage.json --ops changes.json
  node tools/ai-modeller/cli.mjs undo shoe.cage.json
  node tools/ai-modeller/cli.mjs reference shoe.cage.json --view right --image side.png --span 320

Common: --frame-source path/to/index.html. Rendering: --views front,right,back,top,three-quarter,
--width 700 --height 700 --mode shaded|cage|controls|silhouette --shading auto|flat|smooth
--lighting diagnostic|studio
--labels --handles --xray --camera-json cameras.json --angle 8 --save-depth.
Reference camera: --direction x,y,z --target x,y,z --span mm --opacity 0.35.
All paths are local. Images, references and editable project JSON are companion
files; exported HASH contains native editable cages and materials, no baked mesh.
`;
async function run(command,args){
  return new Promise((ok,bad)=>{const p=spawn(command,args,{stdio:'inherit'});p.on('error',bad);p.on('close',code=>code===0?ok():bad(Error(command+' exited '+code)));});
}
function number(options,key,fallback){
  if(options[key]===undefined)return fallback;const n=Number(options[key]);if(!Number.isFinite(n))throw Error('--'+key+' must be a number.');return n;
}
function csvVector(value){if(value===undefined)return undefined;const v=String(value).split(',').map(Number);if(v.length!==3||!v.every(Number.isFinite))throw Error('Expected x,y,z.');return v;}
function camerasFor(project,projectFile){
  const views={};for(const r of project.references||[]){
    const camera=structuredClone(r.camera||{});
    camera.reference={path:resolve(dirname(projectFile),r.path),opacity:r.opacity??0.35};views[r.view]=camera;
  }return {views};
}

export async function main(argv=process.argv.slice(2)){
  const {pos,options:o}=parse(argv),command=pos[0];
  if(!command||command==='help'||o.help){console.log(help);return;}
  const runtime=await loadKernel(o['frame-source']||DEFAULT_FRAME_SOURCE),{K,sourceSHA256}=runtime;
  const output=o.out&&resolve(o.out),input=pos[1]&&resolve(pos[1]);
  let project;
  if(command==='init'){
    if(!output)throw Error('--out is required.');project=newProject(o.name||'Spline study');await writeJSON(output,project);console.log(JSON.stringify({project:output}));return;
  }
  if(command==='example'){
    if(pos[1]!=='shoe'||!output)throw Error('Use example shoe --out project.cage.json');
    const {createShoe}=await import('./examples/shoe.mjs');project=await createShoe(K);validateProject(project,K);
    project.kernel={sourceSHA256};await writeJSON(output,project);console.log(JSON.stringify({project:output,...buildProject(project,K,{sourceSHA256}).report}));return;
  }
  if(command==='import'){
    if(!input||!output)throw Error('import requires a HASH path and --out.');
    const {importProjectHash}=await import('./hash.mjs');project=await importProjectHash(input,{frameSource:runtime.frameSource});
    validateProject(project,K);await writeJSON(output,project);console.log(JSON.stringify({project:output,...buildProject(project,K,{sourceSHA256}).report}));return;
  }
  if(!input)throw Error('A project path is required.');
  project=await readProject(input,K);
  if(command==='inspect'){
    const {report}=buildProject(project,K,{sourceSHA256});console.log(JSON.stringify(report,null,2));return;
  }
  if(command==='edit'){
    if(!o.ops)throw Error('--ops is required.');const data=JSON.parse(await readFile(o.ops,'utf8'));
    const edited=editProject(project,Array.isArray(data)?data:data.operations,K);
    const path=output||input;await writeJSON(path,edited.project,{backup:path===input});
    console.log(JSON.stringify({project:path,receipts:edited.receipts,projectSHA256:sha256(edited.project)},null,2));return;
  }
  if(command==='undo'){
    const previous=await readProject(input+'.previous',K);await writeJSON(input,previous,{backup:true});
    console.log(JSON.stringify({project:input,projectSHA256:sha256(previous),note:'Previous and current versions exchanged; run again to redo.'}));return;
  }
  if(command==='reference'){
    if(!o.view||!o.image)throw Error('reference requires --view and --image.');
    const path=output||input,camera={};
    for(const key of ['direction','target','up'])if(o[key])camera[key]=csvVector(o[key]);
    if(o.span!==undefined){camera.span=number(o,'span');if(camera.span<=0)throw Error('Span must be positive.');}
    const reference={view:o.view,path:resolve(o.image),camera,opacity:number(o,'opacity',0.35)};
    const edited=editProject(project,[{op:'reference.add',reference}],K);
    await writeJSON(path,edited.project,{backup:path===input});console.log(JSON.stringify({project:path,reference}));return;
  }
  if(command==='export'){
    if(!output)throw Error('--out is required.');
    const {exportProjectHash}=await import('./hash.mjs');const result=await exportProjectHash(project,output,{frameSource:runtime.frameSource});console.log(JSON.stringify(result,null,2));return;
  }
  if(command==='build'||command==='render'){
    if(!output)throw Error('--out is required.');
    const built=buildProject(project,K,{sourceSHA256,angle:number(o,'angle')});
    // Render JSON may live elsewhere, including with caller-supplied cameras.
    // Resolve companions against their source project before relocating it.
    for(const reference of built.render.references)reference.path=resolve(dirname(input),reference.path);
    if(command==='build'){
      await writeJSON(output,built.render,{space:0});await writeJSON(o.report||output+'.report.json',built.report);console.log(JSON.stringify(built.report,null,2));return;
    }
    await mkdir(output,{recursive:true});const scene=join(output,'scene.render.json');
    await writeJSON(scene,built.render,{space:0});await writeJSON(join(output,'geometry-report.json'),built.report);
    const args=[join(HERE,'render.py'),'--input',scene,'--output',output];
    for(const key of ['views','width','height','mode','shading','lighting','depth-bias'])if(o[key]!==undefined)args.push('--'+key,String(o[key]));
    for(const key of ['labels','handles','xray','save-depth'])if(o[key])args.push('--'+key);
    if(o['camera-json'])args.push('--camera-json',resolve(o['camera-json']));
    else if(project.references?.length){const path=join(output,'reference-cameras.json');await writeJSON(path,camerasFor(project,input));args.push('--camera-json',path);}
    await run(o.python||process.env.CODEX_PRIMARY_RUNTIME_PYTHON||'python3',args);
    console.log(JSON.stringify({directory:output,geometry:built.report}));return;
  }
  throw Error('Unknown command: '+command+' (use help).');
}

if(process.argv[1]&&resolve(process.argv[1])===fileURLToPath(import.meta.url))
  main().catch(error=>{console.error(JSON.stringify({error:error.message}));process.exitCode=1;});
