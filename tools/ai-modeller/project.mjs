import {readFile,writeFile,mkdir,rename,copyFile} from 'node:fs/promises';
import {dirname,resolve} from 'node:path';
import {canonicalCage,triples,sha256,stringifyExact} from './kernel.mjs';

export const SCHEMA='frame-ai-cage/1';
const finite3=(p)=>Array.isArray(p)&&p.length===3&&p.every(Number.isFinite);
export function vector(p,label='vector'){
  if(!finite3(p))throw Error(label+' must be three finite numbers.');return p;
}
export function validateProject(project,K){
  finiteJSON(project);
  if(project?.schema!==SCHEMA)throw Error('Unsupported project schema; expected '+SCHEMA);
  if(project.units!=='mm')throw Error('Projects use millimetres.');
  if(!Array.isArray(project.components))throw Error('components must be an array.');
  const seen=new Set();
  for(const c of project.components){
    if(typeof c.id!=='string'||!c.id||seen.has(c.id))throw Error('Component IDs must be unique nonempty strings.');seen.add(c.id);
    if(!c.material||!finite3(c.material.color)||c.material.color.some(v=>v<0||v>1))throw Error(c.id+': material color must be sRGB in [0,1].');
    for(const name of ['roughness','metallic'])if(c.material[name]!==undefined&&(!Number.isFinite(c.material[name])||c.material[name]<0||c.material[name]>1))throw Error(c.id+': invalid '+name);
    if(!c.cage?.vertices||!c.cage?.segments||!Array.isArray(c.cage.sequences))throw Error(c.id+': native cage is missing.');
    if(c.surface!==undefined&&typeof c.surface!=='boolean')throw Error(c.id+': surface must be boolean.');
    const counter=c.cage.next;
    if(!Number.isSafeInteger(counter)||counter<1)throw Error(c.id+': invalid native ID counter.');
    for(const id of [...Object.keys(c.cage.vertices),...Object.keys(c.cage.segments),...c.cage.sequences.map(q=>q.id)]){
      if(/^[vsq][0-9a-z]+$/.test(id)&&parseInt(id.slice(1),36)>=counter)throw Error(c.id+': native ID counter would overwrite '+id);
    }
    const angle=c.cage.approximation?.angle;
    if(!Number.isFinite(angle)||angle<1||angle>180)throw Error(c.id+': approximation angle must be in [1,180].');
    for(const [id,p] of Object.entries(c.cage.vertices))vector(p,c.id+'/'+id);
    for(const [id,s] of Object.entries(c.cage.segments)){
      if(s.id!==id||!Object.hasOwn(c.cage.vertices,s.a)||!Object.hasOwn(c.cage.vertices,s.b))throw Error(c.id+'/'+id+': invalid segment endpoints.');
      vector(s.ha,c.id+'/'+id+'.ha');vector(s.hb,c.id+'/'+id+'.hb');
      if(s.approximation?.angle!==undefined&&(!Number.isFinite(s.approximation.angle)||s.approximation.angle<1||s.approximation.angle>180))throw Error(c.id+'/'+id+': angle must be in [1,180].');
    }
    for(const [id,h]of Object.entries(c.cage.freeHandles||{})){
      if(!Object.hasOwn(c.cage.vertices,id)||!h||typeof h!=='object'||Array.isArray(h))throw Error(c.id+': invalid free handle '+id);
      for(const side of ['in','out'])if(h[side]!==undefined)vector(h[side],c.id+'/'+id+'.'+side);
    }
    const check=K.validateSpline(canonicalCage(c.cage));
    // The local authoring project may contain newly placed points before
    // their curves exist. Keep those visible; surface HASH export is stricter.
    const used=new Set(Object.values(c.cage.segments).flatMap(e=>[e.a,e.b]));
    const draftWarnings=new Set(Object.keys(c.cage.vertices).filter(id=>!used.has(id)).map(id=>'vertex '+id+' is orphaned'));
    const errors=check.errors.filter(message=>!draftWarnings.has(message));
    if(errors.length)throw Error(c.id+': '+JSON.stringify(errors));
  }
  if(project.references!==undefined&&!Array.isArray(project.references))throw Error('references must be an array.');
  for(const r of project.references||[]){
    if(typeof r.path!=='string'||!r.path||typeof r.view!=='string'||!r.view)throw Error('A reference needs a path and view.');
    if(r.opacity!==undefined&&(!Number.isFinite(r.opacity)||r.opacity<0||r.opacity>1))throw Error('Reference opacity must be in [0,1].');
    const cam=r.camera||{};
    if(cam.span!==undefined&&(!Number.isFinite(cam.span)||cam.span<=0))throw Error('Reference camera span must be positive.');
    for(const key of ['direction','target','up'])if(cam[key]!==undefined){vector(cam[key],'camera '+key);if(key!=='target'&&!Math.hypot(...cam[key]))throw Error('Camera '+key+' must be nonzero.');}
  }
  return project;
}

export async function readProject(path,K){
  const project=JSON.parse(await readFile(path,'utf8'));validateProject(project,K);return project;
}

export async function writeJSON(path,data,{backup=false,space=2}={}){
  const text=stringifyExact(data,space)+'\n';
  path=resolve(path);await mkdir(dirname(path),{recursive:true});
  if(backup){try{await copyFile(path,path+'.previous');}catch(e){if(e.code!=='ENOENT')throw e;}}
  const tmp=path+'.tmp-'+process.pid;
  await writeFile(tmp,text);await rename(tmp,path);
}

function finiteJSON(x,path='project'){
  if(typeof x==='number'&&!Number.isFinite(x))throw Error('Nonfinite value at '+path);
  if(x&&typeof x==='object')for(const [k,v]of Object.entries(x))finiteJSON(v,path+'.'+k);
}

export function meshAudit(vertices,faces){
  const edges=new Map(),signatures=new Set();let degenerate=0,duplicates=0,windingErrors=0;
  for(const face of faces){
    if(face.length!==3||face.some(i=>!Number.isInteger(i)||i<0||i>=vertices.length))throw Error('Invalid triangle index.');
    const [a,b,c]=face.map(i=>vertices[i]),u=b.map((v,k)=>v-a[k]),v=c.map((x,k)=>x-a[k]);
    const cross=[u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]];
    if(!Math.hypot(...cross))degenerate++;
    const sig=face.slice().sort((a,b)=>a-b).join(',');if(signatures.has(sig))duplicates++;signatures.add(sig);
    for(let k=0;k<3;k++){const a=face[k],b=face[(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b),e=edges.get(key)||{count:0,sum:0};e.count++;e.sum+=a<b?1:-1;edges.set(key,e);}
  }
  for(const e of edges.values())if(e.count===2&&e.sum)windingErrors++;
  const values=[...edges.values()];
  return {triangles:faces.length,vertices:vertices.length,degenerate,duplicates,windingErrors,
    boundaryEdges:values.filter(e=>e.count===1).length,nonManifoldEdges:values.filter(e=>e.count>2).length};
}

export function buildProject(project,K,{sourceSHA256=null,angle}={}){
  validateProject(project,K);finiteJSON(project);
  if(angle!==undefined&&(!Number.isFinite(angle)||angle<1||angle>180))throw Error('Preview angle must be in [1,180].');
  const start=performance.now(),parts=[],materials=[],components=[];
  for(const c of project.components){
    const cage=canonicalCage(c.cage);
    if(angle!==undefined){cage.approximation={angle};for(const e of Object.values(cage.segments))e.approximation={angle};}
    const begin=performance.now();
    let mesh={positions:[],indices:[],cells:[]},surfaceError=null;
    if(c.surface!==false&&Object.keys(cage.segments).length){
      try{mesh=(K.modellerBuildSplineSurface||K.buildSplineSurface)(cage);}catch(error){surfaceError=error.message;}
    }
    const vertices=triples(mesh.positions??mesh.vertices??[]),faces=triples(mesh.indices??[]);
    const audit=meshAudit(vertices,faces),check=K.validateSpline(cage);
    const material=materials.length;materials.push(structuredClone(c.material));
    const curves=Object.entries(cage.segments).map(([id,e])=>({id,a:e.a,b:e.b,ha:e.ha,hb:e.hb,boundary:!!e.boundary,
      points:K.sampleSplineSegment(cage,id).map(s=>s.position)}));
    const cornerNormals=mesh.cornerNormals?Array.from({length:faces.length},(_,i)=>triples(mesh.cornerNormals.subarray(i*9,i*9+9))):undefined;
    parts.push({id:c.id,name:c.name||c.id,material,vertices,faces,curves,controls:cage.vertices,freeHandles:cage.freeHandles,surface:c.surface!==false,surfaceError,cornerNormals,normalReport:mesh.normalReport});
    components.push({id:c.id,name:c.name||c.id,anchors:Object.keys(cage.vertices).length,segments:curves.length,
      handles:Object.values(cage.segments).reduce((n,e)=>n+Number(e.ha.some(Boolean))+Number(e.hb.some(Boolean)),0),
      cells:mesh.cells?.length??0,closed:mesh.report?.closed??false,mesh:audit,
      resolver:mesh.report?.status??(c.surface===false?'wire-only':'incomplete'),surfaceError,normalReport:mesh.normalReport,warnings:[...check.warnings,...check.errors],buildMs:performance.now()-begin});
  }
  const report={name:project.name,projectSHA256:sha256(project),sourceSHA256,cpuOnly:true,components,
    totals:components.reduce((a,c)=>({anchors:a.anchors+c.anchors,segments:a.segments+c.segments,handles:a.handles+c.handles,cells:a.cells+c.cells,triangles:a.triangles+c.mesh.triangles}),{anchors:0,segments:0,handles:0,cells:0,triangles:0}),
    elapsedMs:performance.now()-start,
    limitations:['Triangle incidence is checked; this is not a self-intersection certificate.','CPU diagnostic/studio lighting is a preview and does not reproduce Frame WebGPU materials.']};
  return {render:{name:project.name,units:'mm',sourceSHA256,projectSHA256:report.projectSHA256,materials,parts,references:structuredClone(project.references||[])},report};
}
