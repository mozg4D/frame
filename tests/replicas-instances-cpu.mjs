import {isMainModule, runCPUSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {createHash} from "node:crypto";
import {extractBetween, extractValue, hasCode, extractFunction, countCode} from "./source-extract.mjs";
import vm from "node:vm";
import {readFileSync} from "node:fs";
import {resolve} from "node:path";

// Instance spline sources
export async function instanceSplineCPUChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const supported=new Set(['cube','spline','extrude','sweep','lathe','spline_patch']),nodes=[],children=id=>nodes.filter(n=>n.parent===id),objectReference=ref=>nodes.find(n=>n.id===ref||n.nativeHash===ref||n.name===ref);
  const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
  const frameWasm=await loadActualBrowserFrameWasmCore();
  const lookup=Function(extractBetween(html,'function createFrameNodeLookup(', 'const frameLookupNode=')+';return createFrameNodeLookup;')()(()=>nodes);
  const api=Function('globalThis','frameLookupNode','nodes','children','objectReference','supported','solids','generators','node',extractBetween(html,'function inputNode(','function addGenerator(')+';return {profileSources,dependencyValid,inputNode,generatorSources,consumesInput};')({frameWasm},lookup,nodes,children,objectReference,supported,new Set(['cube']),new Set(['extrude','sweep','lathe','spline_patch']),id=>nodes.find(n=>n.id===id));
  const add=(id,type,parent=null,object)=>{const n={id,nativeHash:'h'+id,name:id,type,parent,params:{object}};nodes.push(n);return n;};
  add('stock','group');
  const source=add('source','spline','stock'), copy=add('copy','instance',null,'hsource'), extrude=add('ex','extrude'), second=add('second','instance',null,'hcopy');
  check('Direct spline, Instance and nested Instance retain one authored cage',()=>{assert.equal(api.profileSources([source],null,false)[0].node,source);assert.deepEqual(api.profileSources([copy],null,false).map(r=>[r.node.id,r.instances.map(n=>n.id)]),[['source',['copy']]]);assert.deepEqual(api.profileSources([second],null,false).map(r=>[r.node.id,r.instances.map(n=>n.id)]),[['source',['second','copy']]]);assert.equal(nodes.filter(n=>n.type==='spline').length,1);});
  check('Valid generator reparent is accepted without changing the source hierarchy',()=>{assert.ok(api.dependencyValid(new Map([['copy','ex']])));assert.equal(source.parent,'stock');});
  check('Direct self, chained Instance and generator-source cycles reject before mutation',()=>{assert.equal(api.dependencyValid(new Map(),new Map([['copy','hcopy']])),false);assert.equal(api.dependencyValid(new Map(),new Map([['copy','hsecond']])),false);assert.equal(api.dependencyValid(new Map([['copy','ex']]),new Map([['copy','hex']])),false);assert.equal(api.dependencyValid(new Map([['copy','stock']]),new Map([['copy','hstock']])),false);assert.equal(copy.parent,null);});
  check('A moved source must stay independent of its direct and nested Instances',()=>{
    for(const parent of ['copy','second'])assert.equal(api.dependencyValid(new Map([['source',parent]])),false);
    assert.equal(api.dependencyValid(new Map([['source','copy']]),new Map([['copy','']])),true);
    assert.equal(api.dependencyValid(new Map([['stock','second']])),false);
    assert.equal(source.parent,'stock');
  });
  check('Creation validates the proposed hierarchy including a new generator',()=>{const n={id:Symbol('new'),type:'extrude',parent:'stock',params:{}};assert.equal(api.dependencyValid(new Map([['copy',n.id]]),new Map([['copy','hstock']]),[n]),false);});
  add('group','group');
  add('leaf','spline','group');
  const groupCopy=add('groupCopy','instance',null,'hgroup');
  check('Only Spline Patch follows a direct Instance into a group of profile cages',()=>{
    for(const owner of [extrude,add('lathe','lathe'),add('sweep','sweep'),add('cages','spline_patch')]){
      groupCopy.parent=owner.id;
      const resolved=api.generatorSources(owner).map(r=>[r.node.id,r.instances.map(n=>n.id)]);
      assert.deepEqual(resolved,owner.type==='spline_patch'?[['leaf',['groupCopy']]]:[]);
    }
    groupCopy.parent=null;
  });
  add('mixed','group','ex');
  const solid=add('solid','cube','mixed'), profile=add('profile','spline','mixed');
  add('nestedSolid','extrude','mixed');
  const hiddenProfile=add('hiddenProfile','spline','nestedSolid');
  add('mesh','mesh','mixed');
  add('meshCopy','instance','mixed','hmesh');
  check('Extrude reads only direct children: grouped profiles, solids, surface generators and mesh Instances are ignored',()=>{assert.deepEqual(api.generatorSources(extrude).map(r=>r.node.id),[]);assert.equal(api.consumesInput(extrude,solid),false);assert.equal(api.consumesInput(extrude,profile),false);assert.equal(api.consumesInput(extrude,hiddenProfile),false);
    const direct=add('direct','spline','ex'),directSolid=add('directSolid','cube','ex');
    assert.deepEqual(api.generatorSources(extrude).map(r=>r.node.id),['direct']);assert.equal(api.consumesInput(extrude,direct),true);assert.equal(api.consumesInput(extrude,directSolid),false);
    nodes.splice(nodes.indexOf(direct),1);nodes.splice(nodes.indexOf(directSolid),1);});
  const patch=add('patch','spline_patch'),patchCage=add('patchCage','spline','patch'),patchSolid=add('patchSolid','cube','patch'),patchSolidCopy=add('patchSolidCopy','instance','patch','hpatchSolid');
  check('Patch consumes its cage while solid children and their Instances stay independent',()=>{assert.deepEqual(api.generatorSources(patch).map(r=>r.node.id),['patchCage']);assert.equal(api.consumesInput(patch,patchCage),true);assert.equal(api.consumesInput(patch,patchSolid),false);assert.equal(api.consumesInput(patch,patchSolidCopy,'hpatchSolid'),false);});
  check('A deep Instance path reaches the original spline and rejects a real cycle',()=>{
    let tip=source;
    const old=nodes.length;
    for(let i=0;i<320;i++)tip=add('link'+i,'instance',null,tip.nativeHash);
    const [result]=api.profileSources([tip],null,false);
    assert.equal(result.node,source);assert.equal(result.instances.length,320);
    nodes[old].params.object=tip.nativeHash;
    assert.throws(()=>api.profileSources([tip],null,false),/cycle/);
    nodes.length=old;
  });
  const mixedCopy=add('mixedCopy','instance',null,'hmixed');
  check('Mixed group Instance filters each leaf without duplicating or losing occurrence frames',()=>assert.deepEqual(api.profileSources([mixedCopy],null,true).map(r=>[r.node.id,r.instances.map(n=>n.id)]),[['profile',['mixedCopy']]]));
  const FM=Function('FrameWasmCore','return ('+extractValue(html,'const FM=')+')')(frameWasm),worlds=new Map(),pivots=new Map();
  const functions=extractBetween(html,'function objectRelativeFrame(','function splineInFrame(')+
    extractBetween(html,'function splineOccurrenceInFrame(','function instanceCreationFrame(');
  const getWorld=h=>worlds.get(h)||FM.I();
  const math=Function('FM','objectLocal','transformParent','poseConstraints','frameNodeByHash','objectWorld','objectPivot','objectReference',
    functions+';return {splineOccurrenceFrame:objectRelativeFrame,splineOccurrencePivot};')(
    FM,getWorld,()=>null,new Map(),h=>nodes.find(n=>n.nativeHash===h),getWorld,h=>pivots.get(h)||FM.I(),objectReference),near=(a,b)=>assert.ok(a.every((v,i)=>Math.abs(v-b[i])<1e-8),JSON.stringify({a:[...a],b:[...b]}));
  worlds.set('hsource',FM.translation([4800,200,30]));pivots.set('hsource',FM.translation([5,7,0]));worlds.set('hcopy',FM.translation([120,230,340]));worlds.set('hex',FM.translation([-10,20,30]));
  check('Source stock placement cancels, authored source pivot stays at occurrence origin',()=>{const m=math.splineOccurrenceFrame('hsource','hex',[copy]);near(FM.point(m,[5,7,0]),[130,210,310]);near(FM.point(m,[15,27,0]),[140,230,310]);});
  const shear=FM.I();shear[0]=-2;shear[4]=.4;shear[5]=3;shear[10]=.5;shear.set([120,230,340],12);worlds.set('hcopy',shear);
  check('Reflection, nonuniform scale and shear retain the complete affine mapping',()=>{const m=math.splineOccurrenceFrame('hsource','hex',[copy]);near(FM.point(m,[15,27,2]),[118,270,311]);});
  worlds.set('hsecond',FM.translation([1000,2000,3000]));pivots.set('hcopy',FM.translation([2,3,4]));
  check('Nested occurrences remove each source occurrence pivot exactly once',()=>{const m=math.splineOccurrenceFrame('hsource','hex',[second,copy]);near(FM.point(m,[15,27,2]),[1018,1997,2968]);});
  worlds.set('hgroup',FM.mul(FM.translation([500,600,700]),FM.rotation([0,0,1],.7)));pivots.set('hgroup',FM.translation([10,20,0]));worlds.set('hleaf',FM.mul(worlds.get('hgroup'),FM.translation([40,60,0])));worlds.set('hgroupCopy',FM.translation([100,200,300]));
  check('A group occurrence retains child transforms relative to its source pivot',()=>near(FM.point(math.splineOccurrenceFrame('hleaf','hex',[groupCopy]),[0,0,0]),[140,220,270]));
  for(let i=0;i<10000;i++)add('p'+i,'instance',null,'hsource');const at=performance.now();for(let i=0;i<10;i++)assert.ok(api.dependencyValid());const ms=performance.now()-at;timings.push({name:'10 full dependency validations of 10000 native Instances',ms,budget:1500});check('Dependency validation stays linear on large instance scenes',()=>assert.ok(ms<1500));
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Instance polygon cage
export async function instancePolygonCageChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),code=extractBetween(html,'const lineColors=new WeakMap();','function packedWireColor(')+extractBetween(html,'function replicaDisplay(mesh)','function splineBounds('),checks=[],timings=[];
 const I=()=>[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],mul=(a,b)=>Array.from({length:16},(_,i)=>{const row=i%4,col=i>>2;let v=0;for(let k=0;k<4;k++)v+=a[k*4+row]*b[col*4+k];return v;});
 const test=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(e){checks.push({name,pass:false,error:e.stack});}};
 const FrameWasmCore=await (await import('./wasm-browser-core.mjs')).loadActualBrowserFrameWasmCore();
 function fixture(source=code,{curve=false,selected=true,mode='polygon',shading='solid'}={}){
  const membership={builds:0,inputs:0,lookups:0};class MeasuredSet extends Set{constructor(values=[]){super();membership.builds++;for(const value of values){membership.inputs++;super.add(value);}}has(value){membership.lookups++;return super.has(value);}}
  class MeasuredMap extends Map{constructor(){super();membership.builds++;}set(key,value){membership.inputs++;return super.set(key,value);}get(key){membership.lookups++;return super.get(key);}}
  const buffers=[],groups=[],writes=[],calls=[],display={min:[0,0,0],max:[100,100,100],count:24,lines:{tag:'source-shared-line-buffer'},controlValues:new Float32Array([0,0,0]),samples:new Map()},canonical={hashId:'source',display},replica={hashId:'instance',replicaMatrix:I(),replicaSource:canonical,frameVisible:true,curve,buffers:[]},world=new Map([['instance',I()]]),pipelines=Array.from({length:2},(_,i)=>Array.from({length:3},(_,j)=>({id:`${i}:${j}`,getBindGroupLayout:()=>({id:`${i}:${j}`})})));
  const env={FrameWasmCore,frameNavigation:null,nodes:[],node:()=>null,Set:MeasuredSet,splinePipelines:pipelines,splineDisplays:new Map(),scene:{meshes:curve?[]:[replica],curveReplicas:curve?[replica]:[]},frameViewKind:()=>0,viewIndex:0,shadingMode:shading,elementMode:mode,objectSelection:selected?['instance']:[],objectWorld:h=>world.get(h)||I(),FM:{mul},transformedBox:(box,matrix)=>({box,matrix}),meshVisible:()=>true,renderer:{uniform:{tag:'camera'},device:{queue:{writeBuffer:(buffer,offset,values)=>writes.push({buffer,offset,values:Array.from(values)})},createBindGroup:desc=>{const group={desc};groups.push(group);return group;}}},meshAllocator:(_r,m)=>(label,size,usage)=>{const b={label,size,usage};buffers.push(b);m.buffers.push(b);return b;},GPUBufferUsage:{UNIFORM:64,COPY_DST:8}};
  env.Map=MeasuredMap;vm.createContext(env);vm.runInContext(source,env);
  const pass={setPipeline:p=>calls.push(['pipeline',p]),setBindGroup:(i,g)=>calls.push(['group',i,g]),draw:n=>calls.push(['draw',n])};
  return {membership,env,replica,canonical,display,world,buffers,groups,writes,calls,draw:()=>env.drawSplineDisplays(pass),draws:()=>calls.filter(x=>x[0]==='draw').length};
 }
 test('Selected generated-source instance has no extra cage pass in Polygon/Solid',()=>{const f=fixture();f.draw();assert.equal(f.draws(),0);});
 for(const curve of [false,true])for(const mode of ['object','vertex','edge','polygon'])for(const shading of ['solid','solid-wire','wireframe','isoparms','solid-isoparms'])for(const selected of [false,true])test(`${curve?'bare':'surface'} ${mode}/${shading} selected=${selected}`,()=>{const f=fixture(code,{curve,selected,mode,shading});f.draw();assert.equal(f.draws(),+(curve||['isoparms','wireframe'].includes(shading)));});
 test('Hidden instance is still hidden',()=>{const f=fixture();f.replica.frameVisible=false;f.draw();assert.equal(f.draws(),0);});
 test('Selecting source does not select independent instance',()=>{const f=fixture();f.env.objectSelection=['source'];f.draw();assert.equal(f.draws(),0);});
 test('Absent source display has no substitute geometry',()=>{const f=fixture();delete f.canonical.display;f.draw();assert.equal(f.draws(),0);assert.equal(f.buffers.length,0);});
 test('Existing source buffers and CPU arrays retain identity',()=>{const f=fixture(code,{curve:true}),lines=f.display.lines,controls=f.display.controlValues,samples=f.display.samples;f.draw();assert.equal(f.display.lines,lines);assert.equal(f.display.controlValues,controls);assert.equal(f.display.samples,samples);assert.equal(f.groups[0].desc.entries[2].resource.buffer,lines);assert.deepEqual(f.buffers.map(b=>b.size),[80]);});
 test('Repeat draw reuses metadata buffer and group',()=>{const f=fixture(code,{curve:true});f.draw();f.draw();assert.equal(f.buffers.length,1);assert.equal(f.groups.length,1);assert.equal(f.writes.length,1);const moved=I();moved[12]=2;f.world.set('instance',moved);f.draw();assert.equal(f.writes.length,2);assert.equal(f.writes[1].values[12],2);});
 test('Source line-buffer replacement invalidates only bind group',()=>{const f=fixture(code,{curve:true});f.draw();const lines={tag:'new-source-lines'};f.display.lines=lines;f.draw();assert.equal(f.buffers.length,1);assert.equal(f.groups.length,2);assert.equal(f.groups[1].desc.entries[2].resource.buffer,lines);});
 test('Shared nested source is resolved without geometry copy',()=>{const f=fixture(code,{curve:true});f.replica.replicaSource={replicaSource:f.canonical};f.draw();assert.equal(f.draws(),1);assert.equal(f.groups[0].desc.entries[2].resource.buffer,f.display.lines);});
 test('Owner transform and nonuniform negative source frame are composed',()=>{const f=fixture(code,{curve:true}),a=I(),b=I();a[12]=10;a[13]=20;a[14]=30;b[0]=-2;b[5]=3;b[10]=.5;b[12]=4;f.world.set('instance',a);f.replica.replicaMatrix=b;f.draw();assert.deepEqual(f.writes[0].values.slice(0,16),mul(a,b));assert.deepEqual(f.writes[0].values.slice(12,15),[14,20,30]);});
 test('Existing curve uniform reused without allocation',()=>{const f=fixture(code,{curve:true});const uniform={size:80};f.replica.uniform=uniform;f.draw();assert.equal(f.buffers.length,0);assert.equal(f.writes[0].buffer,uniform);});
 test('Two independent curve instances share geometry, not transform buffers',()=>{const f=fixture(code,{curve:true}),b={...f.replica,hashId:'instance2',replicaMatrix:I(),buffers:[]};f.env.scene.curveReplicas.push(b);f.env.objectSelection.push('instance2');f.world.set('instance2',I());f.draw();assert.equal(f.draws(),2);assert.equal(f.buffers.length,2);assert.equal(f.groups[0].desc.entries[2].resource.buffer,f.groups[1].desc.entries[2].resource.buffer);assert.notEqual(f.writes[0].buffer,f.writes[1].buffer);});
 for(const n of [1000,10000,100000])test(`Linear membership with ${n} independently selected instance owners`,()=>{const f=fixture(),identity=I();f.env.scene.meshes=Array.from({length:n},(_,i)=>({...f.replica,hashId:'owner'+i,replicaMatrix:identity}));f.env.objectSelection=f.env.scene.meshes.map(m=>m.hashId);f.env.objectWorld=()=>identity;f.env.meshVisible=()=>false;f.draw();assert.deepEqual(f.membership,{builds:1,inputs:0,lookups:0});assert.equal(f.buffers.length,0);});
 test('No selected-owner membership table in the solid isoparm route',()=>{const f=fixture(code,{shading:'solid-isoparms'});f.draw();assert.deepEqual(f.membership,{builds:1,inputs:0,lookups:0});});
 test('No quadratic includes remains in replica eligibility',()=>{const copies=extractBetween(code,'function drawCopy(','return;').length?code.slice(code.indexOf('function drawCopy')):code;assert.equal(hasCode(copies,'objectSelection.includes('),false);assert.equal(hasCode(copies,'new Set(objectSelection)'),false);});
 test('Surface batching and source collection are not replaced',()=>{assert.ok(hasCode(html,'scene.meshes.some(m=>m.replicaMatrix)?drawReplicaBatches'));assert.ok(hasCode(html,'curveSources=[...splineDisplays.values()].filter(d=>!rawHashes.has(d.hash))'));});
 const f=fixture(code,{curve:true});f.draw();const start=performance.now();for(let i=0;i<10000;i++){f.calls.length=0;f.writes.length=0;f.draw();}const ms=performance.now()-start;timings.push({name:'10000 one-instance cached CPU draw-path evaluations',ms,budgetMs:1000,scope:'inert GPU; not native frame time or100M lines'});test('Bounded completed CPU work',()=>{assert.ok(ms<1000);assert.equal(f.buffers.length,1);assert.equal(f.groups.length,1);});
 return {pass:checks.every(c=>c.pass),checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),native:'UNRUN',gpu:'UNRUN',highLineCountPerformance:'UNRUN'};
}

// Cloner copy capacity
export async function clonerCopyCapacityCPUChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const text=readFileSync(resolve(process.argv.slice(2).find(a=>!a.startsWith('--'))||'index.html'),'utf8');
function span(from,to){
 return extractBetween(text,from,to);
}
const safe=span('const frameReplicaArrayMax=', 'function surfacePlacements(');
const selection=extractFunction(text,'unionSelectionBounds');
const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
const core=await loadActualBrowserFrameWasmCore();
const {frameClonerPlacementCount,countChecked,layout,union,selectionBytes}=new Function('FrameWasmCore',`
 ${safe}${selection}
 return {frameClonerPlacementCount,countChecked:frameReplicaPlacementCount,layout:frameReplicaLayout,
   union:unionSelectionBounds,selectionBytes:frameReplicaSelectionBytes};
`)(core);

const radial=count=>({type:'radial',count});
const matrix=(x,y,z)=>({type:'matrix','count x':x,'count y':y,'count z':z});
assert.equal(frameClonerPlacementCount(radial(100001)),100001n);
assert.equal(frameClonerPlacementCount({type:'object',count:170000}),170000n);
assert.equal(frameClonerPlacementCount(matrix(500,300,1)),150000n);
assert.equal(frameClonerPlacementCount(matrix(100,100,1000)),10000000n);
assert.equal(frameClonerPlacementCount(matrix(100,100,1001)),10010000n);
assert.equal(frameClonerPlacementCount(matrix(Number.MAX_SAFE_INTEGER,2,7)),126100789566373874n);
assert.throws(()=>frameClonerPlacementCount(radial(Infinity)),/finite safe count/);
assert.throws(()=>frameClonerPlacementCount(radial(Number.MAX_SAFE_INTEGER+1)),/finite safe count/);
assert.equal(countChecked(0xffffffff),0xffffffff);
assert.throws(()=>countChecked(0x100000000),/array length/);

const empty={meshes:2,curves:0,faces:24},a=layout(empty,{meshes:100000,curves:0,faces:1200000});
assert.deepEqual(layout(a,{meshes:50000,curves:0,faces:600000}),{meshes:150002,curves:0,faces:1800024});
assert.equal(layout(empty,{meshes:1,curves:0,faces:0xfffffffe-24}).faces,0xfffffffe);
assert.throws(()=>layout(empty,{meshes:1,curves:0,faces:0xffffffff-24}),/32-bit viewport IDs/);
const maxCar=Math.floor(0xfffffffe/1744);
assert.equal(maxCar,2462710);assert.equal(layout({meshes:0,curves:0,faces:0},{meshes:maxCar,curves:0,faces:maxCar*1744}).faces,4294966240);
assert.throws(()=>layout({meshes:0,curves:0,faces:0},{meshes:maxCar+1,curves:0,faces:(maxCar+1)*1744}),/32-bit viewport IDs/);
assert.equal(selectionBytes(33554432,{maxStorageBufferBindingSize:134217728,maxBufferSize:268435456}),134217728);
assert.throws(()=>selectionBytes(33554433,{maxStorageBufferBindingSize:134217728,maxBufferSize:268435456}),/GPU storage limit/);
assert.throws(()=>layout({meshes:0xffffffff,curves:0,faces:0},{meshes:1,curves:0,faces:0}),/array length/);

// Request placements through the same interval and path code as a live Cloner.
const makePath=(length,step,offset,closed)=>core.createClonerPath(
 [{points:[[0,0,0],[length,0,0]],closed}], [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],step,offset,false);
for(const length of [1.27,10,23,-1+21.25])for(const step of [.125,1,2.13,60])
 for(const offset of [-102,-.3,0,2.2,20.25,1e-10])for(const closed of [false,true]){
  const expected=[],nominal=Math.max(1,Math.floor(length/step+1e-10)+(closed?0:1));
  for(let i=0;i<nominal;i++){
   const d=i*step+offset;
   if(closed)expected.push(((d%length)+length)%length);
   else if(d>=0&&d<=length+1e-9)expected.push(Math.min(length,d));
  }
  const path=makePath(length,step,offset,closed);
  try{
   assert.equal(path.length,expected.length,[length,step,offset,closed].join(','));
   const take=core.clonerPlacements({type:'spline'},{length:path.length,pathHandle:path.handle},0,1);
   for(const x of expected)assert.ok(Math.abs(take()[12]-x)<1e-9);
  }finally{path.dispose();}
 }
for(const closed of [false,true]){
 const path=makePath(15e6,1,0,closed);
 try{assert.equal(path.length,closed?15000000:15000001);}finally{path.dispose();}
}
assert.throws(()=>makePath(1,Number.MIN_VALUE,0,false),/safe integer precision/);

// The indexed generator must use the exact prior global seeded sequence,
// including all draws for placements skipped by alternate source families.
const next=s=>(Math.imul(s,1664525)+1013904223)>>>0;
for(const seed of [1,7,0xfffffffe]){
 const seq=[seed];for(let i=0;i<90000;i++)seq.push(next(seq.at(-1)));
 const p={type:'matrix',seed,'random position x':1,'random position y':1,'random position z':1};
 const distribution={length:10000,grid:[10000,1,1]};
 for(const stride of [1,2,5,97])for(let first=0;first<Math.min(stride,4);first++){
  const placement=core.clonerPlacements(p,distribution,first,stride);
  for(let i=first;i<10000;i+=stride){
   const m=placement();
   for(let axis=0;axis<3;axis++)assert.equal(m[12+axis],seq[9*i+7+axis]/2147483648-1);
  }
 }
}
const boxes=Array.from({length:150000},(_,i)=>({min:[-i,0,1],max:[i,10,2]}));
assert.deepEqual(union(boxes),{min:[-149999,0,1],max:[149999,10,2],center:[0,5,1.5]});
assert.equal(union([]),null);
assert.doesNotMatch(span('    function surfacePlacements(', '    async function ensureIndependentGeometry'),/\b100000\b/);
assert.doesNotMatch(span('    function syncReplicas(', '    function syncNativeObjects'),/\b100000\b/);

console.log('Exact Cloner count, real array/face capacity, spline margins, seeded random parity and 150k bounds pass.');
    return finalizeCapturedScript("clonerCopyCapacityCPU", _logs, _exitCode);
  })();
}

// Cloner copy rollback
export async function clonerCopyRollbackCPUChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const html=readFileSync(process.argv.slice(2).find(a=>!a.startsWith('--'))||'index.html','utf8');
const scope=['retainBorrowed','meshRenderGroups','connectedSeedGroup','ensureReplicaFlags','setFaceBase','replicaFrameTable','syncReplicas'].map(name=>extractFunction(html,name)).join('\n')+'\n'+extractBetween(html,'const frameReplicaArrayMax=','function surfacePlacements(');
const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
const harness=new Function('env','FrameWasmCore',`
 const {scene,nodes,track,FM}=env, noop=()=>{},pipeline={getBindGroupLayout:noop},
  renderer={pipeline,edgePipeline:pipeline,dummyTexture:{view:{}},connected:{},device:{
   createBindGroup:desc=>desc,queue:{writeBuffer:(buffer,_,data)=>track.writes.push([buffer,...data])}}},
  gpuLeases=new WeakMap(),computeGroup=(gpu,pipe,resources)=>resources,poseUniform=noop,
  splineDisplays=new Map(),replicaPlacements=new Map(),surfaceSamplers=new Map(),splineLoadBatch=false,selectionScope='objects',objectSelection=[],
  GPUBufferUsage={UNIFORM:1,COPY_DST:2,STORAGE:4,COPY_SRC:8},
  FrameSpline={generators:new Set(),states:new Map(),generatorSources:()=>[],consumesInput:()=>true},
  window={FrameSpline},FramePlugins={owner:()=>null},polygonGenerator=()=>false,
  frameSoloContains=()=>true,acknowledgeReplicaPublication=noop,
  byId=new Map(nodes.map(n=>[n.id,n])),node=id=>byId.get(id),
  objectWorld=FM.I,objectRelativeFrames=requests=>requests.map(FM.I),objectPivot=FM.I,meshLocalMatrix=m=>m?.localOrigin?[1,0,0,0,0,1,0,0,0,0,1,0,...m.localOrigin,1]:null,
  classifiedSurfaceWire=()=>false,replicaResources=()=>[],syncPoseWorld=()=>false,deferHoverMaps=noop,draw=noop,
  allocateDrawBinding=(r,m)=>meshAllocator(r,m)('triangle ID base'),
  meshAllocator=(r,m)=>(label)=>{
   if(label==='triangle ID base'&&m.hashId===env.failOwner){
    if(++track.attempts===env.failAt)throw new RangeError('Injected out of memory allocating native occurrence');
   }
   const resource={label};m.buffers.push(resource);return resource;
  },
  releaseGPU=r=>track.released.push(r),disposeMesh=m=>{track.disposed.push(m);for(const r of m.buffers)releaseGPU(r);},
  publishTopology=()=>{let base=0;for(const m of scene.meshes){m.faceBase=base;base+=m.triangleCount;}scene.triangleCount=base;},
  clearFeatureDraws=noop,clearPickGroups=noop,refreshMaterialOwners=noop,
  replicaAuthoringIndexes=()=>{const owners=nodes.filter(n=>n.type==='cloner'||n.type==='instance'||n.type==='symmetry'),ownerSet=new Set(owners),sourceChildren=new Map(),nodeByHash=new Map(nodes.map(n=>[n.nativeHash,n]));
   for(const n of nodes)if(n.parent){const group=sourceChildren.get(n.parent)||[];group.push(n);sourceChildren.set(n.parent,group);}return {owners,ownerSet,sourceChildren,nodeByHash};};
 let replicaBuilding=false,selectedMeshes=[],selectedMesh=null,appearanceSignature='';
 ${scope}
 return {syncReplicas,seed:mesh=>connectedSeedGroup(renderer,mesh,{closest:{}})};
`);
const I=()=>Array.from({length:16},(_,i)=>i%5===0?1:0);
const FM={I,inv:()=>I(),mul:(a,b)=>{const r=I();for(let k=12;k<15;k++)r[k]=a[k]+b[k];return r;},equal:(a,b)=>a.every((v,i)=>v===b[i])};
const root=(name,type,parent=null,params={})=>({id:name,nativeHash:name,type,parent,visible:true,enabled:true,params});
const matrix=(count,spacing=12)=>({type:'matrix','count x':count,'count y':1,'count z':1,'spacing x':spacing,'spacing y':0,'spacing z':0});
const A=root('A','cloner',null,matrix(2)),B=root('B','cloner',null,matrix(2)),a=root('a','mesh','A'),b=root('b','mesh','B');
const source=hash=>({hashId:hash,triangleCount:4,count:12,vertexCount:4,normalCount:4,buffers:[],replicaFlags:{size:16},connected:{workspace:{range:{label:"connected face range"}}},boundsMin:[0,0,0],boundsMax:[1,1,1],version:0,indices:{},positions:{},normals:{},renderIndices:{},edgeCounts:[6]});
const scene={meshes:[source('a'),source('b')]},track={attempts:0,disposed:[],released:[],writes:[]},
 env={scene,nodes:[A,B,a,b],track,FM,failOwner:null,failAt:Infinity},api=harness(env,await loadActualBrowserFrameWasmCore());
const outputs=name=>scene.meshes.filter(m=>m.hashId===name);
api.syncReplicas();
const oldA=outputs('A'),oldB=outputs('B'),oldPose=oldA.map(m=>m.replicaMatrix.slice()),oldFace=oldA.map(m=>m.faceBase);
assert.equal(oldA.length,2);assert.equal(oldB.length,2);
assert.ok([...oldA,...oldB].every(m=>m.connected.range===undefined),'Display does not allocate per-occurrence traversal ranges');
const last=oldB[1], group=api.seed(last), range=last.connected.workspace.range;
assert.equal(range.label,'connected face range');
assert.equal(group[5],range);
assert.deepEqual(track.writes.at(-1),[range,last.faceBase,last.triangleCount,0,0]);
assert.equal(api.seed(last)[5],range);
assert.ok([...oldA,oldB[0]].every(m=>m.connected.range===undefined));
A.params=matrix(4,24);env.failOwner='A';env.failAt=2;api.syncReplicas(new Set(['A']));
assert.match(A.splineError,/Injected out of memory/);assert.equal(track.attempts,2);
assert.deepEqual(outputs('A'),oldA);assert.equal(outputs('A')[0],oldA[0]);
assert.deepEqual(outputs('A').map(m=>m.replicaMatrix),oldPose);
assert.deepEqual(outputs('A').map(m=>m.faceBase),oldFace);
assert.deepEqual(outputs('B'),oldB);assert.equal(outputs('B')[0],oldB[0]);
assert.equal(track.disposed.length,2,'One successful staging allocation and the partial next row are dropped');
assert.ok(track.disposed.every(m=>!oldA.includes(m)&&!oldB.includes(m)));
assert.equal(track.released.length,1,'Only the successful new staging resource is released');

A.params=matrix(1073741824);env.failOwner=null;api.syncReplicas(new Set(['A']));
assert.match(A.splineError,/32-bit viewport IDs/);
assert.deepEqual(outputs('A').map(m=>m.replicaMatrix),oldPose);assert.equal(outputs('B')[0],oldB[0]);
A.params=matrix(3,24);api.syncReplicas(new Set(['A']));
assert.equal(A.splineError,undefined);assert.equal(outputs('A').length,3);assert.equal(outputs('B')[0],oldB[0]);
assert.deepEqual(outputs('A').map(m=>m.replicaMatrix[12]),[-24,0,24]);
console.log('Late recoverable allocation loss and exact face overflow retain both last-good Cloner owners and permit retry.');
    return finalizeCapturedScript("clonerCopyRollbackCPU", _logs, _exitCode);
  })();
}

// Cloner warning DOM
export async function clonerWarningDomCPUChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const html=readFileSync(process.argv.slice(2).find(a=>!a.startsWith('--'))||'index.html','utf8');
function part(a,b){
 return extractBetween(html,a,b);
}
const snippets=part('function bindNumber(input,o){',"FrameViewWindows.onDocument('pointerdown',e=>{if(numericSession")+
 part('const frameClonerCountFields=',"FrameViewWindows.onDocument('pointerdown',");
const numericCore=await (await import('./wasm-browser-core.mjs')).loadActualBrowserFrameWasmCore();
const setup=new Function('stat','FrameWasmCore',`
 const FrameDock={invalidate(){}};
 ${snippets}
 class Control extends EventTarget {
   constructor(){super();this.open=false;this.textContent='Cancel';this.dataset={};this.style={};this.value='';}
   close(){if(this.open){this.open=false;this.dispatchEvent(new Event('close'));}}
   showModal(){this.open=true;stat.dialogs++;}
   closest(){return null;}
   focus(){if(document.activeElement!==this){document.activeElement=this;this.fire('focus');}}
   blur(){if(document.activeElement===this){document.activeElement=null;this.fire('blur');}}
   fire(name,detail={}){const e=new Event(name,{cancelable:true});Object.assign(e,detail);this.dispatchEvent(e);}
   setPointerCapture(){}
   hasPointerCapture(){return false;}
 }
 const controls=new Map(['dialog','dialogTitle','dialogBody','dialogOK','dialogCancel'].map(id=>[id,new Control()]));
 const $=id=>controls.get(id),escapeHTML=x=>x,FrameViewWindows={placeUI(){}},
  document={activeElement:null,body:{classList:{add(){},remove(){}}}},framePointerLock=null,
  unitMillimeters=[1,10],displayUnitIndex=1;
 let numericSession=null;
 const selected=new Set(['local']),owner={id:'local',nativeHash:'owner',type:'cloner',
  params:{count:15,step:25}},node=id=>id===owner.id?owner:null;
 const engine={scene:{},clonerDraftFits(hashes,changes){
   stat.estimates.push({hashes,changes});
   if(stat.stale)engine.scene={};
   if(stat.capacity)throw Object.assign(new RangeError('capacity'),{frameReplicaCapacity:true});
   if(stat.otherError)throw Error('unrelated failure');
   return !stat.reject;
 }};
 const window={frameEngine:engine},frameValueKey=JSON.stringify;
 const snapshot=()=>({...owner.params}),checkpoint=s=>stat.history.push(s),
   restore=()=>stat.restored++,resumeAttributesAfterNumber=()=>{},fileOperationError=e=>stat.errors.push(e.message),
   compactNumberText=String,numericExpressionValue=x=>x.trim()!==''&&Number.isFinite(+x)?+x:null,
   frameEdgePointer=()=>{},getSelection=()=>null;
 const make=(key,opts={})=>{const input=new Control();
   bindNumber(input,{...opts,get:()=>owner.params[key],set:value=>{owner.params[key]=value;stat.attempts.push({key,value});},
    deferText:true,stage:(value,apply)=>frameClonerApplyDraft(owner,key,value,apply)});
   return input;
 };
 return {owner,selected,engine,controls,make};
`);
const fresh=x=>{const stat={estimates:[],history:[],attempts:[],dialogs:0,restored:0,errors:[],...x};return {stat,...setup(stat,numericCore)};};
const turn=()=>new Promise(resolve=>setImmediate(resolve));
const type=(input,value)=>{input.focus();input.value=String(value);input.fire('input');};
const key=(input,name)=>input.fire('keydown',{key:name});
for(const value of [9999999,10000000,10000001]){
 const f=fresh(),input=f.make('count',{int:true,min:1});
 type(input,value);assert.equal(f.owner.params.count,15);assert.equal(f.stat.estimates.length,0);
 key(input,'Enter');await turn();
 assert.deepEqual(f.stat.attempts,[{key:'count',value}]);
 assert.deepEqual(f.stat.history,[{count:15,step:25}]);assert.equal(f.stat.dialogs,0);
}
for(const blocked of [{reject:true},{capacity:true},{stale:true},{otherError:true}]){
 const f=fresh(blocked),input=f.make('count',{int:true});
 type(input,10000001);key(input,'Enter');await turn();
 assert.deepEqual(f.stat.attempts,[]);assert.deepEqual(f.stat.history,[]);assert.equal(input.value,'15');
 assert.equal(f.stat.dialogs,0);assert.deepEqual(f.stat.errors,blocked.otherError?['unrelated failure']:[]);
}
{
 const f=fresh(),input=f.make('step',{length:true});
 type(input,1);key(input,'Enter');await turn();assert.equal(f.stat.dialogs,0);
 assert.deepEqual(f.stat.estimates,[{hashes:['owner'],changes:{step:10}}]);
 assert.deepEqual(f.stat.attempts,[{key:'step',value:10}]);
 type(input,7);key(input,'Escape');await turn();assert.equal(f.stat.attempts.length,1);
}
assert.equal(countCode(html,'frameClonerApplyDraft('),2,'Only numeric Attributes call the UI gate');
const renderer=new Function('notice',`
 const section={dataset:{},querySelector:()=>notice},frameViewElement=()=>section,canvas={dataset:{}},viewIndex=0;
 ${part('function frameReplicaViewportStale','function prepareOrderedReplicaFrame')}
 return {error:frameOrderedReplicaError,stale:frameReplicaViewportStale,canvas};
`);
const notice={hidden:false,textContent:'Unrelated detach notice',dataset:{}},r=renderer(notice);
r.error(Object.assign(new RangeError('GPU replica frame capacity'),{frameReplicaCapacity:true}));
assert.equal(notice.textContent,'Unrelated detach notice');assert.equal(notice.hidden,false);
assert.equal(r.canvas.dataset.replicaDrawError,'GPU replica frame capacity');assert.ok(r.stale());
r.error(null);assert.equal(notice.textContent,'Unrelated detach notice');assert.equal(r.stale(),null);
const blank={hidden:true,textContent:'',dataset:{}},q=renderer(blank);
q.error(Object.assign(new RangeError('GPU replica frame capacity'),{frameReplicaCapacity:true}));assert.equal(blank.hidden,true);
q.error(new RangeError('unexpected range'));assert.equal(blank.hidden,false);assert.match(blank.textContent,/unexpected range/);
q.error(null);assert.equal(blank.hidden,true);
console.log('Quiet capacity: staged numeric DOM model, no warning below/at/above 10M, no attempt/history on real refusal; quiet renderer leaves stale guard.');
    return finalizeCapturedScript("clonerWarningDomCPU", _logs, _exitCode);
  })();
}

export const replicasInstancesCpuStages = [
  {id: "instanceSplineCPU", run: instanceSplineCPUChecks},
  {id: "instancePolygonCageCPU", run: instancePolygonCageChecks},
  {id: "clonerCopyCapacityCPU", run: clonerCopyCapacityCPUChecks},
  {id: "clonerCopyRollbackCPU", run: clonerCopyRollbackCPUChecks},
  {id: "clonerWarningDomCPU", run: clonerWarningDomCPUChecks},
];

export const replicasInstancesCpuChecks = (options = {}) => runCPUSuite("replicas-instances-cpu", replicasInstancesCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("replicas-instances-cpu", replicasInstancesCpuStages, {cli: true, reportFile: "replicas-instances-cpu.json"}));
}
