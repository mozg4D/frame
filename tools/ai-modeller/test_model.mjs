import assert from 'node:assert/strict';
import {after,test} from 'node:test';
import {mkdtemp,readFile,rm,writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join,resolve} from 'node:path';
import {execFileSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {loadKernel,stringifyExact} from './kernel.mjs';
import {newProject,editProject} from './edit.mjs';
import {validateProject,buildProject,writeJSON,readProject} from './project.mjs';
import {createShoe} from './examples/shoe.mjs';

const {K,sourceSHA256}=await loadKernel();
const directory=await mkdtemp(join(tmpdir(),'frame-ai-model-'));
after(()=>rm(directory,{recursive:true,force:true}));
const apply=(p,ops)=>editProject(p,ops,K).project;

function wire(){
  let project=apply(newProject(),[
    {op:'component.add',component:'curve',surface:false},
    {op:'vertex.add',component:'curve',position:[-0,0,0]},
    {op:'vertex.add',component:'curve',position:[20,0,0]},
  ]);
  const [a,b]=Object.keys(project.components[0].cage.vertices);
  project=apply(project,[{op:'curve.add',component:'curve',a,b,ha:[3,8,2],hb:[-5,4,0]}]);
  return project;
}
const bezier=(p,t)=>[0,1,2].map(k=>(1-t)**3*p[0][k]+3*(1-t)**2*t*p[1][k]+3*(1-t)*t*t*p[2][k]+t**3*p[3][k]);
const close=(a,b,tolerance=1e-11)=>assert(Math.hypot(...a.map((v,k)=>v-b[k]))<tolerance);

test('incremental draft points and open curves stay editable and inspectable',()=>{
  const draft=apply(newProject(),[{op:'component.add',component:'points'},
    {op:'vertex.add',component:'points',position:[1,2,3]}]);
  const initial=buildProject(draft,K);
  assert.equal(initial.report.totals.anchors,1);
  assert.match(initial.report.components[0].warnings.join(' '),/orphaned/);
  const p=wire(),built=buildProject(p,K);
  assert.equal(built.render.parts[0].curves.length,1);
  assert.equal(built.report.totals.triangles,0);
  p.components[0].surface=true;
  const incomplete=buildProject(p,K);
  assert.match(incomplete.report.components[0].surfaceError,/cells unresolved/);
  assert.equal(incomplete.render.parts[0].curves.length,1);
});

test('native curve split preserves the original cubic at independent sample points',()=>{
  const project=wire(),d=project.components[0].cage,edge=Object.keys(d.segments)[0];
  const control=K.segmentPoints(d,edge),t=.37;
  const edited=editProject(project,[{op:'curve.split',component:'curve',segment:edge,t}],K);
  const next=edited.project.components[0].cage,{left,right}=edited.receipts[0];
  for(let i=0;i<=40;i++){
    const u=i/40,part=u<=t?left:right,local=u<=t?u/t:(u-t)/(1-t);
    close(bezier(control,u),bezier(K.segmentPoints(next,part),local));
  }
  assert.equal(Object.keys(d.vertices).length,2,'Source project is unchanged');
});

test('failed edits and nonfinite persistence preserve the previous project',async()=>{
  const project=wire(),original=structuredClone(project);
  assert.throws(()=>apply(project,[{op:'vertices.move',component:'curve',vertices:['v1'],delta:[1,0,0]},
    {op:'material.set',component:'curve',material:{color:[2,0,0]}}]),/color/);
  assert.deepEqual(project,original);
  const file=join(directory,'atomic.json');await writeFile(file,'previous good output');
  await assert.rejects(writeJSON(file,{x:Infinity},{backup:true}),/nonfinite/);
  assert.equal(await readFile(file,'utf8'),'previous good output');
});

test('signed zero and native free handles survive persistence and transforms',async()=>{
  const project=wire(),c=project.components[0];
  c.cage.vertices.v1[0]=-0; // Native add-point normalizes zero; imported sources need not.
  c.cage.freeHandles.v1={in:[-1,2,3],out:[4,-5,6]};
  const file=join(directory,'signed-zero.json');await writeJSON(file,project);
  const restored=await readProject(file,K);
  assert(Object.is(restored.components[0].cage.vertices.v1[0],-0));
  const next=apply(restored,[{op:'transform',component:'curve',translate:[8,9,10],scale:[2,3,-4]}]);
  assert.deepEqual(next.components[0].cage.freeHandles.v1,{in:[-2,6,-12],out:[8,-15,-24]});
  close(next.components[0].cage.vertices.v1,[8,9,10]);
  assert.equal(stringifyExact(restored),stringifyExact(project));
});

test('stale native counters and invalid approximation/reference values are rejected',()=>{
  const original=wire(),bad=structuredClone(original);bad.components[0].cage.next=2;
  assert.throws(()=>validateProject(bad,K),/overwrite/);
  for(const angle of [0,.5,181,NaN]){
    const p=structuredClone(original);p.components[0].cage.approximation.angle=angle;
    assert.throws(()=>validateProject(p,K),/angle|Nonfinite/);
  }
  for(const reference of [{path:'side.png',view:'right',opacity:2},
    {path:'side.png',view:'right',camera:{span:-1}},
    {path:'side.png',view:'right',camera:{target:[0,Infinity,0]}}]){
    const p=structuredClone(original);p.references=[reference];assert.throws(()=>validateProject(p,K));
  }
});

test('native primitive defaults and sparse loft produce actual surfaces',()=>{
  const square=apply(newProject(),[{op:'primitive',component:'square',type:'square'}]);
  const squareBuilt=buildProject(square,K);assert(squareBuilt.report.totals.triangles>0);
  const positions=Object.values(square.components[0].cage.vertices);
  assert(Math.max(...positions.map(p=>Math.hypot(...p)))>1);
  const rings=[[[10,0,0],[0,0,10],[-10,0,0],[0,0,-10]],[[10,30,0],[0,30,10],[-10,30,0],[0,30,-10]]];
  const loft=apply(newProject(),[{op:'loft',component:'tube',rings}]),before=stringifyExact(loft);
  const built=buildProject(loft,K,{angle:15});
  assert.equal(built.report.totals.anchors,8);assert.equal(built.report.totals.cells,4);
  assert.equal(built.report.components[0].surfaceError,null);assert(built.report.totals.triangles>0);
  assert.equal(stringifyExact(loft),before,'Preview approximation cannot mutate authoring');
});

test('CLI relocated build keeps references anchored to the source project directory',async()=>{
  const project=wire();project.references=[{view:'right',path:'images/side.png',camera:{span:40}}];
  const file=join(directory,'input','study.json'),output=join(directory,'output','scene.json');await writeJSON(file,project);
  const cli=fileURLToPath(new URL('./cli.mjs',import.meta.url));
  execFileSync(process.execPath,[cli,'build',file,'--out',output],{stdio:['ignore','pipe','pipe']});
  const built=JSON.parse(await readFile(output,'utf8'));
  assert.equal(built.references[0].path,resolve(directory,'input','images/side.png'));
});

test('shoe uses sparse source cages and exact shared upper/sole boundary curves',async()=>{
  const project=await createShoe(K),built=buildProject(project,K,{sourceSHA256});
  assert.equal(project.components.length,7);assert(built.report.totals.anchors<=160);
  assert(built.report.totals.triangles>1000);
  for(const c of built.report.components){
    assert.equal(c.surfaceError,null);assert(c.cells>0);
    for(const key of ['nonManifoldEdges','windingErrors','degenerate','duplicates'])assert.equal(c.mesh[key],0,c.id+'/'+key);
  }
  for(const c of project.components)assert(!Object.hasOwn(c.cage,'sourceCells'));
  const heart=built.render.parts.find(c=>c.id==='buckle-heart'),edges=new Set();
  for(const f of heart.faces)for(let k=0;k<3;k++)edges.add([f[k],f[(k+1)%3]].sort((a,b)=>a-b).join(':'));
  assert.equal(heart.vertices.length-edges.size+heart.faces.length,0,'Heart tube retains a genuine hole');
  const a=project.components[0].cage,b=project.components[1].cage;
  const ae=a.sequences[0].segments,be=b.sequences[0].segments;
  assert.equal(ae.length,12);assert.equal(ae.length,be.length);
  for(let i=0;i<ae.length;i++)for(let j=0;j<=8;j++)
    close(bezier(K.segmentPoints(a,ae[i]),j/8),bezier(K.segmentPoints(b,be[i]),j/8));
});
