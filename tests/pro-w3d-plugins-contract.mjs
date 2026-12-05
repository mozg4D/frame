#!/usr/bin/env node
/**
 * Frame W3D: strict, CPU-only plugin contracts. Run from any working directory:
 *   node tests/pro-w3d-plugins-contract.mjs
 *   FRAME_NATIVE_CORE_BRIDGE=/path/frame_core_bridge node tests/pro-w3d-plugins-contract.mjs
 *   node tests/pro-w3d-plugins-contract.mjs --bridge=C:\\path\\frame_core_bridge.exe --json=/tmp/w3d.json
 *   node tests/pro-w3d-plugins-contract.mjs --section=web,cam,simulation,fields
 *
 * Node >=22, builtins only. The real production HTML host/validators, plugin
 * modules and C++ bridge execute; extracted bodies are not alternative solvers.
 * CPU document/GPU-registration adapters cannot certify browser, native UI or GPU
 * behavior. GPU-only solves are explicit SKIP, never green substitutes. Actual
 * contract violations are FAIL and cause exit 1. No baseline/xfail suppression.
 * Native bridge absence is FAIL unless the caller explicitly omits that section.
 * No production files or tests/results are written. Disposable native discovery
 * fixtures live under os.tmpdir() and are removed in finally. --json is opt-in.
 */
import assert from 'node:assert/strict';
import {readFile,writeFile,readdir,stat,mkdtemp,mkdir,rm} from 'node:fs/promises';
import {join,resolve,relative,dirname,delimiter,isAbsolute} from 'node:path';
import {fileURLToPath,pathToFileURL} from 'node:url';
import {tmpdir} from 'node:os';
import {createHash} from 'node:crypto';
import {spawn,spawnSync} from 'node:child_process';
import {createInterface} from 'node:readline';
import {connectNativeBridge} from './native-bridge.mjs';

const SELF=fileURLToPath(import.meta.url),ROOT=resolve(dirname(SELF),'..');
const IDS=['3d-printer','atomic','cfd','circuit','cut','magneto','mill','optics','rf','structural','thermal'];
const SECTIONS=['web','cam','simulation','fields','native'];
const argv=process.argv.slice(2),value=key=>argv.find(a=>a.startsWith('--'+key+'='))?.slice(key.length+3);
const bridgeArgument=value('bridge')||process.env.FRAME_NATIVE_CORE_BRIDGE;
const checkFiles=IDS.flatMap(id=>['AGENTS.md','plugin.json','plugin.js','icon.svg'].map(f=>'plugins/'+id+'/'+f));
const IDENTITY_FILES=['AGENTS.md','plugins/AGENTS.md','plugins/index.json','plugins/icons.json','index.html',
  'native/AGENTS.md','native/tests/frame_core_bridge.cpp','native/src/editor/plugin_host.cpp',
  'native/src/editor/plugin_host.hpp','native/src/editor/frame_ai_tools.cpp',...checkFiles];
const hash=bytes=>createHash('sha256').update(bytes).digest('hex');

async function findBridge() {
  if(bridgeArgument) {
    const path=resolve(bridgeArgument);
    assert.ok((await stat(path).catch(()=>null))?.isFile(),'Configured native bridge does not exist: '+path);
    return path;
  }
  const names=process.platform==='win32'?['frame_core_bridge.exe','frame_core_bridge']:['frame_core_bridge'];
  const directories=['native/build/cpu','native/build/Debug','native/build/RelWithDebInfo','native/build/Release',
    'native/build','native/build/asan','build/cpu','build'];
  for(const directory of directories)for(const name of names){const path=join(ROOT,directory,name);if((await stat(path).catch(()=>null))?.isFile())return path;}
  // Bounded discovery covers multi-config and caller-chosen build subdirectories.
  const visit=async(directory,depth)=>{
    const rows=await readdir(directory,{withFileTypes:true}).catch(()=>[]);
    for(const row of rows.sort((a,b)=>a.name.localeCompare(b.name)))if(row.isFile()&&names.includes(row.name))return join(directory,row.name);
    if(depth)for(const row of rows)if(row.isDirectory()&&!['CMakeFiles','_deps','meshoptimizer','.git'].includes(row.name)){
      const found=await visit(join(directory,row.name),depth-1);if(found)return found;
    }
    return null;
  };
  for(const root of ['native/build','build']){const found=await visit(join(ROOT,root),4);if(found)return found;}
  for(const directory of (process.env.PATH||'').split(delimiter).filter(Boolean))for(const name of names){const path=join(directory,name);if((await stat(path).catch(()=>null))?.isFile())return path;}
  throw Error('frame_core_bridge is required. Build the real CPU target or set FRAME_NATIVE_CORE_BRIDGE / --bridge=<path>. No native checks were executed.');
}

async function childMain(section) {
  assert.ok(SECTIONS.includes(section),'Unknown section: '+section);
  const cases=[],test=(name,options,fn)=>{
    if(typeof options==='function'){fn=options;options={};}
    assert.equal(typeof fn,'function',name);cases.push({name,options:options||{},fn});
  };
  let cleanup=async()=>{};
  const report=result=>console.log('W3D_RESULT '+JSON.stringify({section,...result}));
  try {
    const registrars={web:registerWebTests,cam:registerCamTests,simulation:registerSimulationTests,fields:registerFieldTests,native:registerNativeTests};
    cleanup=await registrars[section]({test,assert,ROOT})||cleanup;
    for(const item of cases){
      if(item.options.skip){report({name:item.name,status:'SKIP',reason:item.options.skip});continue;}
      const start=performance.now();
      try {const detail=await item.fn();report({name:item.name,status:'PASS',elapsedMs:performance.now()-start,...detail?{detail}:{}});}
      catch(error){report({name:item.name,status:'FAIL',elapsedMs:performance.now()-start,error:String(error.message||error),stack:error.stack});}
    }
  } catch(error){report({name:section+' / setup',status:'FAIL',error:String(error.stack||error)});}
  finally {try{await cleanup();}catch(error){report({name:section+' / cleanup',status:'FAIL',error:String(error.stack||error)});}}
}

async function runSection(section) {
  const fixtureRoot=section==='native'?await mkdtemp(join(tmpdir(),'frame-w3d-plugins-')):null;
  try {return await new Promise(resolveSection=>{
    const command=[SELF,'--child='+section,...bridgeArgument?['--bridge='+resolve(bridgeArgument)]:[]];
    const child=spawn(process.execPath,command,{cwd:ROOT,windowsHide:true,stdio:['ignore','pipe','pipe'],detached:process.platform!=='win32',
      env:{...process.env,FRAME_W3D_FIXTURE_ROOT:fixtureRoot||''}});
    const rows=[],lines=createInterface({input:child.stdout,crlfDelay:Infinity});let stderr='',timedOut=false;
    lines.on('line',line=>{
      if(!line.startsWith('W3D_RESULT ')){stderr+='Unexpected stdout: '+line.slice(0,2000)+'\n';return;}
      try{const row=JSON.parse(line.slice(11));assert.ok(['PASS','FAIL','SKIP'].includes(row.status));rows.push(row);
        console.log(`${row.status.padEnd(4)} ${row.name}${row.reason?' — '+row.reason:row.status==='FAIL'?' — '+row.error.split('\n')[0]:''}`);
      }catch(error){stderr+='Malformed child result: '+String(error)+'\n';}
    });
    child.stderr.on('data',data=>{stderr=(stderr+data.toString()).slice(-32000);});
    const killOwnedTree=()=>{
      if(process.platform==='win32'){
        const result=spawnSync('taskkill',['/PID',String(child.pid),'/T','/F'],{encoding:'utf8',windowsHide:true,timeout:10000});
        if(result.status!==0)child.kill();
      }else try{process.kill(-child.pid,'SIGKILL');}catch{child.kill();}
    };
    const timeout=setTimeout(()=>{timedOut=true;killOwnedTree();},180000);
    child.once('error',error=>{clearTimeout(timeout);rows.push({section,name:section+' / process',status:'FAIL',error:String(error)});resolveSection(rows);});
    child.once('close',(code,signal)=>{
      clearTimeout(timeout);lines.close();
      if(code!==0||timedOut||!rows.length||stderr.trim())rows.push({section,name:section+' / process isolation',status:'FAIL',error:`code=${code} signal=${signal} timeout=${timedOut}; ${stderr.trim()}`});
      resolveSection(rows);
    });
  });}finally{if(fixtureRoot)await rm(fixtureRoot,{recursive:true,force:true});}
}

async function main() {
  if(argv.includes('--help')) {console.log('Usage: node tests/pro-w3d-plugins-contract.mjs [--bridge=<executable>] [--section='+SECTIONS.join(',')+'] [--json=<report>]');return;}
  const allowed=['bridge','section','json','child'];
  for(const arg of argv)assert.ok(allowed.some(k=>arg.startsWith('--'+k+'=')),'Unknown option: '+arg);
  if(value('child'))return childMain(value('child'));
  const sections=value('section')?value('section').split(','):SECTIONS;
  assert.ok(sections.length&&new Set(sections).size===sections.length&&sections.every(s=>SECTIONS.includes(s)),'Invalid or repeated --section');
  const sources={};for(const path of IDENTITY_FILES)sources[path]=hash(await readFile(join(ROOT,path)));
  const git=spawnSync('git',['rev-parse','HEAD'],{cwd:ROOT,encoding:'utf8',windowsHide:true,timeout:10000});
  const startedAt=new Date().toISOString();console.log(`Frame plugin contracts: ${process.platform}/${process.arch}, ${process.version}; sections=${sections.join(',')}`);
  const checks=[];for(const section of sections)checks.push(...await runSection(section));
  for(const [path,digest]of Object.entries(sources))if(hash(await readFile(join(ROOT,path)))!==digest)checks.push({section:'infrastructure',name:'Source remained unchanged: '+path,status:'FAIL',error:'Production input changed during audit'});
  const counts=Object.fromEntries(['PASS','FAIL','SKIP'].map(status=>[status,checks.filter(c=>c.status===status).length]));
  const report={schemaVersion:1,suite:'pro-w3d-plugins-contract',startedAt,finishedAt:new Date().toISOString(),
    platform:process.platform,arch:process.arch,node:process.version,baseCommit:git.status===0?git.stdout.trim():null,
    sections,qualification:{cpu:true,browser:false,webgpu:false,dx12:false,windowsExecuted:process.platform==='win32'},
    counts,checks,sources};
  if(value('json'))await writeFile(resolve(value('json')),JSON.stringify(report,null,2)+'\n');
  console.log(`TOTAL ${counts.PASS} PASS / ${counts.FAIL} FAIL / ${counts.SKIP} SKIP`);
  if(counts.FAIL)process.exitCode=1;
}


async function makeWebHarness(ROOT) {
  const html=await readFile(join(ROOT,'index.html'),'utf8');
  const fragment=(start,end)=>{
    const a=html.indexOf(start),b=html.indexOf(end,a+start.length);
    assert.ok(a>=0&&b>a,`Missing production source boundary: ${start} -> ${end}`);
    return html.slice(a,b);
  };
  const {H}=await import(pathToFileURL(join(ROOT,'tests/hash-codec-fixture.mjs')).href);
  const requests=[],listeners=[],stats={commits:0,owners:0,selects:0,submissions:0,buffers:0,deviceDestroyed:0,draws:0,pipelines:0};
  const saved=new Map();
  const setGlobal=(key,value)=>{saved.set(key,Object.getOwnPropertyDescriptor(globalThis,key));Object.defineProperty(globalThis,key,{configurable:true,writable:true,value});};
  const nodes=[],definitions={},tagDefinitions={},selected=new Set();
  const I=()=>[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
  const math={I,pack:m=>[...m.slice(0,3),...m.slice(4,7),...m.slice(8,11),...m.slice(12,15)]};
  const device={
    limits:{maxBufferSize:268435456,maxStorageBufferBindingSize:134217728},
    createShaderModule:()=>({getCompilationInfo:async()=>({messages:[]})}),
    createBindGroupLayout:()=>({}),createPipelineLayout:()=>({}),
    createRenderPipelineAsync:async()=>{stats.pipelines++;return {};},
    createComputePipelineAsync:async()=>{stats.pipelines++;return {};},
    createBuffer(){stats.buffers++;throw Error('GPU buffer allocation outside CPU activation scope');},
    createCommandEncoder(){throw Error('GPU work is unavailable in this CPU suite');},
    queue:{submit(){stats.submissions++;throw Error('GPU submit is unavailable in this CPU suite');}},
    destroy(){stats.deviceDestroyed++;throw Error('A plugin may not destroy the borrowed device');}
  };
  const window={frameCore:{},frameAI:{call(){throw Error('Serialized frameAI call inside plugin activation');}},
    addEventListener:(name,fn)=>listeners.push([name,fn]),removeEventListener:(name,fn)=>{const i=listeners.findIndex(x=>x[0]===name&&x[1]===fn);if(i>=0)listeners.splice(i,1);},
    frameEngine:{renderer:{device},pluginMath:math,pluginCameraWGSL:'',pluginAuthoringStamp:()=>Object.freeze({epoch:'w3d',revision:0}),
      preparePluginViewport:async()=>{},draw:()=>stats.draws++,pluginWorld:()=>I(),pluginLocal:()=>I(),pluginPivot:()=>I(),pluginDisplayed:()=>true,
      pluginView:()=>({instance:0,index:0,shading:'solid',rect:{left:0,top:0,width:32,height:32}}),
      pluginAnimationInputs:()=>[],pluginSampleTransforms:()=>[],setViewerMode(){}}};
  const element=()=>({dataset:{},style:{setProperty(){}},classList:{add(){},remove(){},toggle(){}},append(){},prepend(){},replaceChildren(){},querySelector:()=>null,querySelectorAll:()=>[],setAttribute(){}});
  const document={createElement:()=>element(),getElementById:()=>null};
  setGlobal('window',window);setGlobal('navigator',{gpu:{getPreferredCanvasFormat:()=> 'rgba8unorm'}});
  setGlobal('GPUShaderStage',{VERTEX:1,FRAGMENT:2,COMPUTE:4});
  setGlobal('GPUBufferUsage',{MAP_READ:1,MAP_WRITE:2,COPY_SRC:4,COPY_DST:8,INDEX:16,VERTEX:32,UNIFORM:64,STORAGE:128});
  const frameResourceURL=value=>{const url=new URL(value,'https://frame.invalid/index.html');assert.equal(url.origin,'https://frame.invalid');assert.ok(url.pathname.startsWith('/plugins/'));return pathToFileURL(join(ROOT,url.pathname.slice(1))).href;};
  const fetch=async url=>{const path=new URL(url);assert.equal(path.protocol,'file:');requests.push(path.href);const text=await readFile(path,'utf8');return {ok:true,status:200,text:async()=>text,json:async()=>JSON.parse(text)};};
  const FrameAuthorData={error:(message,code='INVALID_ARGUMENT')=>{throw Object.assign(Error(message),{code});},changed(){}};
  const create=(type,parent=null,name=definitions[type]?.[0])=>{stats.owners++;const n={id:nodes.length+1,nativeHash:(nodes.length+1).toString(16).padStart(32,'0'),type,parent,name,visible:true,enabled:true,params:Object.fromEntries(Object.entries(definitions[type][2]).map(([k,v])=>[k,Array.isArray(v)?v[0]:v])),tags:[],pluginRecords:{}};nodes.push(n);return n;};
  const defaults=fields=>Object.fromEntries(Object.entries(fields).map(([k,v])=>[k,Array.isArray(v)?v[0]:v]));
  const env={window,document,Image:class {async decode(){}},location:new URL('https://frame.invalid/index.html'),fetch,frameResourceURL,
    nodes,definitions,tagDefinitions,selected,FrameHash:H,FrameValue:H.values,FrameAuthorData,
    frameNodeByHash:hash=>nodes.find(n=>n.nativeHash===hash),current:()=>null,node:id=>nodes.find(n=>n.id===id),
    commit:fn=>{stats.commits++;return fn();},create,defaults,icons:{},$:()=>element(),activateTab(){},
    snapshot:()=>structuredClone(nodes),checkpoint:()=>structuredClone(nodes),restore(){throw Error('Unexpected restore');},render(){},renderAttributes(){},
    stop(){},showMenu(){},timelineFrame:0,playing:false,timelineStatus:()=>({frame:0,total:120}),fileOperationError:e=>{throw e;},
    frameValueKey:v=>JSON.stringify(v),frameSelectEngineObjects:async()=>{stats.selects++;},refreshSelection(){},
    frameObjectSelectionAction(){},selectedTags:new Set(),generatorTypes:[],FramePlants:{},FrameFileSources:{},FrameSpline:{},
    FrameViewWindows:{onWindow:(name,fn)=>listeners.push([name,fn])}};
  let runtime;
  try {
  const body=`let focusId=null,anchorId=null,selectedTag=null,selectionArea='objects';
    ${fragment('const FramePluginTags=','// Author data remains')}
    ${fragment('const FrameParameters=','const FrameFields=')}
    ${fragment('const FramePlugins=','// Scene-owned interfaces')}
    ${fragment('      const fail=(code,message)=>','      function validate(s,v,path=')}
    ${fragment('      function validate(s,v,path=','      const register=')}
    ${fragment('      function parameters(type,params,base={})',"      register('scene.catalogue'")}
    const tools=new Map(),register=(name,description,inputSchema,readOnly,run)=>tools.set(name,{name,description,inputSchema,readOnly,run});
    const resolve=hash=>{const n=frameNodeByHash(hash);if(!n)throw Error('Unknown fixture owner');return n;};
    ${fragment("      register('plugins.command'",'\n')}
    ${fragment('const frameObjectPalette=','\n')}
    ${fragment('function objectColor(type)','\n')}
    return {FramePlugins,FrameParameters,FramePluginTags,validate,parameters,objectColor,palette:frameObjectPalette,tools};`;
  runtime=new Function(...Object.keys(env),body)(...Object.values(env)); }
  catch(error) {for(const [k,d]of saved)d?Object.defineProperty(globalThis,k,d):delete globalThis[k];throw error;}
  return {...runtime,ROOT,html,fragment,requests,listeners,stats,nodes,create,
    async discover(){await runtime.FramePlugins.open();},
    async activate(id){const m=JSON.parse(await readFile(join(ROOT,'plugins',id,'plugin.json'),'utf8'));await runtime.FramePlugins.ensureType(m.objects[0].type);return runtime.FramePlugins.owner({type:m.objects[0].type});},
    async dispatch(hash,operation,args={}){const tool=runtime.tools.get('plugins.command');const input={id:hash,operation,args};runtime.validate(tool.inputSchema,input);return tool.run(input);},
    close(){for(const [k,d]of saved)d?Object.defineProperty(globalThis,k,d):delete globalThis[k];}
  };
}


function valueForSchema(schema,depth=0) {
  assert.ok(depth<24,'Recursive operation schema');
  if(schema.enum)return structuredClone(schema.enum[0]);
  if(schema.anyOf)return valueForSchema(schema.anyOf[0],depth+1);
  const type=Array.isArray(schema.type)?schema.type[0]:schema.type;
  if(type==='object')return Object.fromEntries(Object.entries(schema.properties||{}).map(([k,s])=>[k,valueForSchema(s,depth+1)]));
  if(type==='array')return Array.from({length:Math.max(schema.minItems||0,Math.min(1,schema.maxItems??1))},()=>valueForSchema(schema.items||{},depth+1));
  if(type==='boolean')return false;
  if(type==='null')return null;
  if(type==='number'||type==='integer'){
    let n=Math.max(0,schema.minimum??0,schema.exclusiveMinimum!==undefined?schema.exclusiveMinimum+1:0);
    if(schema.maximum!==undefined)n=Math.min(n,schema.maximum);
    if(schema.exclusiveMaximum!==undefined)n=Math.min(n,schema.exclusiveMaximum-1);
    return type==='integer'?Math.ceil(n):n;
  }
  if(type==='string')return schema.pattern==='^[0-9a-f]{32}$'?'a'.repeat(32):'x'.repeat(Math.max(1,schema.minLength||0));
  return {};
}

function schemaProbes(schema,path=[]) {
  const out=[],add=(reason,value)=>out.push({path,reason,value});
  if(schema.enum)add('outside enum','__w3d_outside_enum__');
  const type=Array.isArray(schema.type)?schema.type[0]:schema.type;
  if(type==='object'){
    for(const v of [null,[],0,'object'])add('object type',v);
    if(schema.additionalProperties===false)add('unknown property',{...valueForSchema(schema),__w3d_unknown__:true});
    for(const key of schema.required||[]){const v=valueForSchema(schema);delete v[key];add('missing '+key,v);}
    for(const [k,s]of Object.entries(schema.properties||{}))out.push(...schemaProbes(s,[...path,k]));
  }else if(type==='array'){
    add('array type',{});
    if(schema.minItems>0)add('array too short',[]);
    // Avoid allocating an entire large model merely to exercise a schema cap.
    if(schema.maxItems!==undefined&&schema.maxItems<=4096)add('array too long',Array.from({length:schema.maxItems+1},()=>valueForSchema(schema.items||{})));
    if(valueForSchema(schema).length)out.push(...schemaProbes(schema.items||{},[...path,0]));
  }else if(type==='number'||type==='integer'){
    for(const v of [NaN,Infinity,-Infinity,'1',null,{}])add('finite '+type,v);
    if(type==='integer')for(const v of [.5,Number.MAX_SAFE_INTEGER+1])add('safe integer',v);
    if(schema.minimum!==undefined)add('below minimum',schema.minimum-Math.max(1,Math.abs(schema.minimum)*.1));
    if(schema.maximum!==undefined)add('above maximum',schema.maximum+Math.max(1,Math.abs(schema.maximum)*.1));
    if(schema.exclusiveMinimum!==undefined)add('exclusive minimum',schema.exclusiveMinimum);
    if(schema.exclusiveMaximum!==undefined)add('exclusive maximum',schema.exclusiveMaximum);
  }else if(type==='string'){
    for(const v of [null,0,[]])add('string type',v);
    if(schema.minLength>0)add('minLength','');
    if(schema.maxLength!==undefined&&schema.maxLength<=32768)add('maxLength','x'.repeat(schema.maxLength+1));
    if(schema.pattern)add('pattern','not-a-native-hash');
  }else if(type==='boolean')for(const v of [0,'true',null])add('boolean type',v);
  if(schema.anyOf)add('anyOf',[]);
  return out;
}

function setSchemaPath(base,path,value) {
  if(!path.length)return value;
  const out=structuredClone(base);let parent=out;
  for(const key of path.slice(0,-1))parent=parent[key];
  parent[path.at(-1)]=value;return out;
}

function hue(hex) {
  const [r,g,b]=hex.slice(1).match(/../g).map(x=>parseInt(x,16)/255),hi=Math.max(r,g,b),lo=Math.min(r,g,b),d=hi-lo;
  if(d<.04)return null; // neutral strokes are not another family accent
  return ((hi===r?(g-b)/d+(g<b?6:0):hi===g?(b-r)/d+2:(r-g)/d+4)*60)%360;
}

async function registerWebTests({test,ROOT}) {
  const h=await makeWebHarness(ROOT),manifests=new Map(),entries=new Map();
  try {
  for(const id of IDS)manifests.set(id,JSON.parse(await readFile(join(ROOT,'plugins',id,'plugin.json'),'utf8')));
  const catalogue=JSON.parse(await readFile(join(ROOT,'plugins/index.json'),'utf8'));
  const icons=JSON.parse(await readFile(join(ROOT,'plugins/icons.json'),'utf8'));
  test('shared / all eleven packages and object/tag identities are unique',()=>{
    assert.deepEqual(catalogue.map(x=>x.split('/')[0]).sort(),IDS);
    assert.deepEqual(icons.map(x=>x.id).sort(),IDS);
    for(const kind of ['objects','tags']){
      const identities=[...manifests.values()].flatMap(m=>(m[kind]||[]).map(o=>kind==='objects'?o.type:o.kind));
      assert.equal(new Set(identities).size,identities.length,kind+' identifiers collide');
    }
  });
  test('shared / idle icon preload fetches only catalogue and SVGs, executes no plugin',async()=>{
    await h.FramePlugins.warmIcons();
    assert.equal(h.requests.length,12);
    assert.ok(h.requests.every(url=>url.endsWith('/icons.json')||url.endsWith('/icon.svg')));
    assert.deepEqual(h.FramePlugins.list(),[]);assert.equal(h.stats.owners,0);assert.equal(h.stats.pipelines,0);
  });
  test('shared / actual HTML manifest discovery is lazy, finite and complete',async()=>{
    await h.discover();const rows=h.FramePlugins.list();
    assert.deepEqual(rows.map(x=>x.id).sort(),IDS);
    assert.ok(rows.every(x=>!x.loaded&&!x.error));assert.equal(h.stats.owners,0);assert.equal(h.stats.commits,0);
  });
  for(const id of IDS) {
    const m=manifests.get(id);
    test(id+' / package manifest, lazy exported metadata and local assets',async()=>{
      const files=await readdir(join(ROOT,'plugins',id));
      assert.deepEqual(files.filter(x=>x!=='tests').sort(),['AGENTS.md','icon.svg','plugin.js','plugin.json']);
      assert.equal(m.id,id);assert.match(m.id,/^[a-z0-9][a-z0-9-]*$/);assert.ok(m.name.trim());
      assert.equal(m.module,'plugin.js');assert.equal(m.icon,'icon.svg');
      assert.equal(icons.find(x=>x.id===id).name,m.name);assert.equal(icons.find(x=>x.id===id).icon,id+'/'+m.icon);
      for(const path of [m.module,m.icon,...m.assets||[]]){
        const url=new URL(path,'https://frame.invalid/plugins/'+id+'/plugin.json');
        assert.equal(url.origin,'https://frame.invalid');assert.ok(url.pathname.startsWith('/plugins/'));
        assert.ok((await stat(join(ROOT,url.pathname.slice(1)))).isFile());
      }
      const descriptor=h.FramePlugins.list().find(x=>x.id===id);
      assert.deepEqual(descriptor.types,m.objects.map(o=>o.type));assert.equal(descriptor.name,m.name);assert.equal(descriptor.loaded,false);
      for(const o of m.objects) {
        assert.match(o.type,/^[a-z][a-z0-9_]*$/);assert.ok(o.name.trim());
        h.FrameParameters.validateOptions(o.fields,o.fieldOptions);
        for(const [k,v]of Object.entries(o.fields)){
          assert.ok(k.length&&k.length<=128);assert.ok(!['__proto__','constructor','prototype'].includes(k));
          if(Array.isArray(v)){assert.ok(v.length);assert.equal(new Set(v).size,v.length);assert.ok(v.every(x=>typeof x==='string'||typeof x==='number'&&Number.isFinite(x)));}
          else assert.ok(typeof v==='number'&&Number.isFinite(v)||typeof v==='string'||typeof v==='boolean');
        }
        for(const key of o.textFields||[])assert.equal(typeof o.fields[key],'string');
      }
      for(const tag of m.tags||[]){const spec=h.FramePluginTags.meta(tag);h.FramePluginTags.params(spec,{});}
      for(const [key,type]of Object.entries(m.recordTypes||{})){assert.match(key,/^[a-f0-9]{32}$/);assert.ok([0,3,4,5,6,7].includes(type));}
    });
    test(id+' / SVG native 32px geometry without CSS or viewBox scaling',async()=>{
      const svg=await readFile(join(ROOT,'plugins',id,'icon.svg'),'utf8'),root=svg.match(/<svg\b([^>]*)>/i)?.[1];assert.ok(root);
      const attr=name=>root.match(new RegExp('(?:^|\\s)'+name+'=["\x27]([^"\x27]*)["\x27]','i'))?.[1];
      assert.equal(Number(attr('width')),32);assert.equal(Number(attr('height')),32);
      if(attr('viewBox'))assert.deepEqual(attr('viewBox').trim().split(/[ ,]+/).map(Number),[0,0,32,32]);
      assert.doesNotMatch(svg,/<(?:script|foreignObject|image|use|style)\b|\bon[a-z]+\s*=|scale\s*\(|matrix\s*\(|\bstyle\s*=/i);
      assert.match(h.fragment('  function show(background=false)','  function warmIcons()'),/image\.width=image\.height=32/);
    });
    test(id+' / icon family accent matches actual objectColor palette selection',async()=>{
      assert.match(m.color,/^#[a-f0-9]{6}$/i);
      for(const object of m.objects)assert.equal(h.objectColor(object.type),m.color||h.palette.plugin);
      const svg=await readFile(join(ROOT,'plugins',id,'icon.svg'),'utf8'),base=hue(m.color);
      const colors=[...new Set([...svg.matchAll(/(?:fill|stroke)=["'](#[a-f0-9]{6})["']/ig)].map(x=>x[1]))];
      assert.ok(colors.some(c=>{const v=hue(c);return v!==null&&base!==null&&Math.min(Math.abs(v-base),360-Math.abs(v-base))<=15;}),`SVG has no chromatic family accent matching ${m.color}: ${colors.join(', ')}`);
    });
    test(id+' / single-family colour audit (15-degree hue heuristic, visual review)',async()=>{
      // AGENTS specifies one family hue, not a numeric boundary. This generous
      // audit heuristic permits tonal shades; a hit is a P2 visual-review item.
      const svg=await readFile(join(ROOT,'plugins',id,'icon.svg'),'utf8'),base=hue(m.color);
      const colors=[...new Set([...svg.matchAll(/(?:fill|stroke)=["'](#[a-f0-9]{6})["']/ig)].map(x=>x[1]))];
      const foreign=colors.filter(c=>{const v=hue(c);return v!==null&&base!==null&&Math.min(Math.abs(v-base),360-Math.abs(v-base))>15;});
      assert.deepEqual(foreign,[],`Creation icon has a second family hue beyond the 15-degree tonal allowance: ${foreign.join(', ')}`);
    });
    test(id+' / real module activation registers once without creating scene owners',async()=>{
      const before=structuredClone(h.nodes),counts={...h.stats},globals=Reflect.ownKeys(globalThis);
      const module=await import(pathToFileURL(join(ROOT,'plugins',id,'plugin.js')).href);assert.equal(typeof module.activate,'function');
      assert.deepEqual(Reflect.ownKeys(globalThis),globals,'Module import leaked global properties');
      const entry=await h.activate(id);entries.set(id,entry);await new Promise(setImmediate);
      assert.deepEqual(h.nodes,before);for(const key of ['commits','owners','selects','submissions','buffers','deviceDestroyed'])assert.equal(h.stats[key],counts[key],key);
      assert.ok(entry.operations.size>0);assert.ok(entry.viewport);assert.equal(typeof entry.attributes,'function');
      const operations=entry.operations,listeners=h.listeners.length,pipelines=h.stats.pipelines;
      assert.equal(await h.activate(id),entry);await new Promise(setImmediate);
      assert.equal(entry.operations,operations);assert.equal(h.listeners.length,listeners);assert.equal(h.stats.pipelines,pipelines);
      // Check metadata constants when the runtime explicitly exports them.
      const defaults=fields=>Object.fromEntries(Object.entries(fields).map(([k,v])=>[k,Array.isArray(v)?v[0]:v]));
      if(id==='cut')assert.deepEqual(module.DEFAULTS,defaults(m.objects[0].fields));
      if(id==='rf')for(const [type,key]of [['rf','rfDefaults'],['rf_terminal','terminalDefaults'],['rf_section','sectionDefaults']]){
        const expected=defaults(m.objects.find(o=>o.type===type).fields);
        for(const [field,v]of Object.entries(module[key]))assert.deepEqual(expected[field],v,type+'.'+field);
      }
      if(id==='circuit')for(const [key,model]of Object.entries(module.models))assert.deepEqual(m.objects.find(o=>o.type==='circuit_'+key).fields,{Circuit:'',...model.fields});
      return {operations:entry.operations.size,objects:m.objects.length,tags:m.tags?.length||0,shaderExecution:false};
    });
    test(id+' / every registered operation schema rejects bad arguments before handler admission',async()=>{
      const entry=entries.get(id);assert.ok(entry,'Activation must succeed');
      const owner=h.create(m.objects[0].type),failures=[];let probes=0,positive=0;
      for(const [name,op]of entry.operations){
        assert.equal(name,op.id);assert.match(name,/^[a-z][a-z0-9-]*$/);assert.ok(op.description.trim());assert.equal(typeof op.readOnly,'boolean');
        assert.equal(op.inputSchema.type,'object');assert.equal(typeof op.run,'function');
        const witness=valueForSchema(op.inputSchema);let admitted=0;
        entry.operations.set(name,{...op,run:()=>{admitted++;return {admitted:true};}});
        try {
          await h.dispatch(owner.nativeHash,name,witness);assert.equal(admitted,1,'Positive schema control '+name);positive++;
          for(const probe of schemaProbes(op.inputSchema)){
            const args=setSchemaPath(witness,probe.path,probe.value),before=structuredClone(h.nodes),commits=h.stats.commits,calls=admitted;let rejected=false;
            try{await h.dispatch(owner.nativeHash,name,args);}catch(error){rejected=error.code==='INVALID_ARGUMENT';if(!rejected)failures.push(name+' unexpected '+error.message);}
            probes++;
            if(!rejected||admitted!==calls)failures.push(name+'.'+probe.path.join('.')+' '+probe.reason+' reached handler');
            assert.deepEqual(h.nodes,before);assert.equal(h.stats.commits,commits);
          }
        } finally {entry.operations.set(name,op);}
      }
      assert.deepEqual(failures,[],`${probes} schema probes; failures: ${failures.join('; ')}`);
      return {operations:positive,negativeProbes:probes,scope:'actual HTML pre-dispatch validator; handler admission spy, not numerical execution'};
    });
    test(id+' / generic parameters reject nonfinite, wrong-type, unknown and declared out-of-range values',()=>{
      const failures=[];let probes=0;
      for(const o of m.objects){
        const base=Object.fromEntries(Object.entries(o.fields).map(([k,v])=>[k,Array.isArray(v)?v[0]:v]));
        h.parameters(o.type,{},base); // a fixture/handler that always throws cannot pass
        const numeric=Object.keys(base).find(k=>typeof base[k]==='number'&&k!=='Progress');
        if(numeric)h.parameters(o.type,{[numeric]:base[numeric]},base);
        const patches=[{__w3d_unknown__:1}];
        for(const [key,field]of Object.entries(o.fields)){
          const v=Array.isArray(field)?field[0]:field,option=o.fieldOptions?.[key]||{};
          if(typeof v==='number')for(const bad of [NaN,Infinity,-Infinity,'1',null])patches.push({[key]:bad});
          if(typeof v==='boolean')for(const bad of [0,'true',null])patches.push({[key]:bad});
          if(typeof v==='string')for(const bad of [0,null,{}])patches.push({[key]:bad});
          if(Array.isArray(field))patches.push({[key]:'__w3d_invalid_choice__'});
          if(option.minimum!==undefined)patches.push({[key]:option.minimum-Math.max(1,Math.abs(option.minimum)*.1)});
          if(option.maximum!==undefined)patches.push({[key]:option.maximum+Math.max(1,Math.abs(option.maximum)*.1)});
          if(option.integer)patches.push({[key]:.5});
        }
        for(const patch of patches){
          const before=structuredClone(h.nodes),params=structuredClone(base),commits=h.stats.commits;let rejected=false;
          try{h.parameters(o.type,patch,base);}catch(error){rejected=error.code==='INVALID_ARGUMENT';if(!rejected)failures.push(o.type+' unexpected error: '+error.message);}
          if(!rejected)failures.push(o.type+': '+Object.keys(patch).join(','));
          assert.deepEqual(base,params);assert.deepEqual(h.nodes,before);assert.equal(h.stats.commits,commits);probes++;
        }
      }
      assert.deepEqual(failures,[]);return {negativeProbes:probes,scope:'actual frameAI parameters() preflight, no caller mutation'};
    });
    test(id+' / native tag schemas validate defaults and reject invalid values without mutating inputs',()=>{
      let probes=0;
      for(const tag of m.tags||[]){
        const spec=h.FramePluginTags.meta(tag),defaults=h.FramePluginTags.params(spec,{}),before=structuredClone(spec);
        assert.deepEqual(h.FramePluginTags.params(spec,defaults),defaults);
        const patches=[{__w3d_unknown__:1}];
        for(const [key,v]of Object.entries(spec.fields)){
          if(typeof v==='number')for(const x of [NaN,Infinity,-Infinity,'1',null])patches.push({[key]:x});
          if(typeof v==='boolean')for(const x of [0,'true',null])patches.push({[key]:x});
          if(Array.isArray(v))patches.push({[key]:'__bad_choice__'});
          const o=spec.fieldOptions[key];if(o?.minimum!==undefined)patches.push({[key]:o.minimum-Math.max(1,Math.abs(o.minimum)*.1)});
          if(o?.maximum!==undefined)patches.push({[key]:o.maximum+Math.max(1,Math.abs(o.maximum)*.1)});
          if(o?.integer)patches.push({[key]:.5});
        }
        for(const patch of patches){assert.throws(()=>h.FramePluginTags.params(spec,patch));assert.deepEqual(spec,before);probes++;}
      }
      return {tags:m.tags?.length||0,negativeProbes:probes};
    });
  }
  test('3d-printer / documented physical authoring bounds reject before any scene mutation',()=>{
    const rejected=[],accepted=[],base=manifests.get('3d-printer').objects[0].fields,before=structuredClone(h.nodes);
    const patches=[{'Layer height':-1},{'Layer height':.099},{'Layer height':100.001},{'Initial layer height':0},{'Line width':0},{Perimeters:0},{Perimeters:1.5},{'Max deviation':0}];
    h.parameters('printer',{'Layer height':.3},base); // valid positive control
    for(const patch of patches){try{h.parameters('printer',patch,base);accepted.push(patch);}catch(error){assert.equal(error.code,'INVALID_ARGUMENT',error.message);rejected.push(patch);}}
    assert.deepEqual(h.nodes,before);assert.deepEqual(accepted,[],`Out-of-domain authoring admitted: ${JSON.stringify(accepted)}`);
  });
  test('atomic / generic Force Speed limit matches positive-only operation and UI contract',()=>{
    const base=manifests.get('atomic').objects.find(o=>o.type==='atomic_force').fields,before=structuredClone(h.nodes),accepted=[];
    h.parameters('atomic_force',{'Speed limit':1},base);
    for(const value of [-1,0]){try{h.parameters('atomic_force',{'Speed limit':value},base);accepted.push(value);}catch(error){assert.equal(error.code,'INVALID_ARGUMENT',error.message);}}
    assert.deepEqual(h.nodes,before);assert.deepEqual(accepted,[],'Generic parameter path admits a nonpositive speed limit');
  });
  for(const [id,type]of [['3d-printer','printer'],['mill','cnc'],['atomic','atomic_force']]){
    test(id+' / shared parameter schema exposes declared physical operation fields',()=>{
      const o=manifests.get(id).objects.find(o=>o.type===type),schema=h.FrameParameters.schema(type);
      // Progress is derived and is not required to become a writable scalar.
      const missing=Object.entries(o.fields).filter(([k,v])=>typeof v==='number'&&k!=='Progress'&&!schema[k]).map(([k])=>k);
      assert.deepEqual(missing,[],'Numeric fields have no shared operation schema/units/access: '+missing.join(', '));
    });
  }
  test('shared / activation never submits GPU work or destroys borrowed resources',()=>{
    assert.equal(h.stats.submissions,0);assert.equal(h.stats.buffers,0);assert.equal(h.stats.deviceDestroyed,0);
    return {note:'Recording-only shader/pipeline registration; no shader compilation or GPU execution was claimed',pipelines:h.stats.pipelines};
  });
  return ()=>h.close();
  } catch(error){h.close();throw error;}
}


async function registerNativeTests({test,ROOT}) {
  let canonical,adapted,temporary;
  let ownsTemporary=false;
  const close=async()=>{
    const errors=[];
    for(const bridge of [adapted,canonical].filter(Boolean)){
      try {const result=await bridge.close();assert.equal(result.code,0);assert.ok(!result.protocolError,result.protocolError);}catch(error){errors.push(error.message);}
    }
    if(temporary&&ownsTemporary)await rm(temporary,{recursive:true,force:true});
    assert.deepEqual(errors,[],'Native transport/resource cleanup');
  };
  try {
    const binary=await findBridge();
    canonical=await connectNativeBridge({executable:binary,repoRoot:ROOT,timeoutMs:15000});
    const manifests=new Map();for(const id of IDS)manifests.set(id,JSON.parse(await readFile(join(ROOT,'plugins',id,'plugin.json'),'utf8')));
    const canonicalList=await canonical.call('plugins.list',{});
    temporary=process.env.FRAME_W3D_FIXTURE_ROOT;
    if(!temporary){temporary=await mkdtemp(join(tmpdir(),'frame-w3d-plugins-'));ownsTemporary=true;}
    assert.ok(isAbsolute(temporary),'Native fixture root must be absolute');
    // Diagnostic isolation only: same manifest bytes under the filename Native
    // currently expects. Canonical discovery above is tested independently and
    // MUST fail if it misses the real packages. This never repairs the checkout.
    for(const id of IDS){
      await mkdir(join(temporary,'plugins',id),{recursive:true});
      for(const file of ['plugin.json','plugin.js','icon.svg'])await writeFile(join(temporary,'plugins',id,file),await readFile(join(ROOT,'plugins',id,file)));
      await writeFile(join(temporary,'plugins',id,'manifest.json'),await readFile(join(ROOT,'plugins',id,'plugin.json')));
    }
    for(const file of ['index.json','icons.json'])await writeFile(join(temporary,'plugins',file),await readFile(join(ROOT,'plugins',file)));
    const fixtures={
      'w3d-unimplemented':JSON.stringify({id:'w3d-unimplemented',name:'Unimplemented',commands:['calculate']}),
      'w3d-trailing':'{"id":"w3d-trailing","name":"Bad trailing"} NOT_JSON',
      'w3d-unicode':'{"id":"w3d-unicode","name":"\\u0410"}',
      'w3d-broken':'{"id":"w3d-broken",',
    };
    for(const [id,bytes]of Object.entries(fixtures)){await mkdir(join(temporary,'plugins',id));await writeFile(join(temporary,'plugins',id,'manifest.json'),bytes);}
    adapted=await connectNativeBridge({executable:binary,repoRoot:temporary,timeoutMs:15000});
    const fixtureList=await adapted.call('plugins.list',{});
    test('native / real bridge exposes plugin tools and has a positive core control',async()=>{
      for(const name of ['plugins.list','plugins.describe','plugins.create','plugins.command'])assert.ok(canonical.listTools().some(t=>t.name===name));
      const before=await canonical.call('scene.inspect',{});assert.equal(before.count,0);
      await canonical.call('scene.create',{type:'cube'});const after=await canonical.call('scene.inspect',{});
      assert.equal(after.count,1);assert.ok(after.stats.triangles>=12);
      await canonical.call('scene.new',{});assert.equal((await canonical.call('scene.inspect',{})).count,0);
      return {binary,sha256:hash(await readFile(binary)),actualNative:true,sourceDiscoveryCount:canonicalList.length};
    });
    for(const id of IDS) {
      const m=manifests.get(id);
      test(id+' / native canonical package discovery and description',async()=>{
        assert.ok(canonicalList.some(p=>p.id===id),`Native discovered ${canonicalList.length}/11 real packages; missing ${id}`);
        const info=await canonical.call('plugins.describe',{plugin:id});assert.equal(info.id||info.plugin,id);
      });
      test(id+' / native registers exact manifest bytes in isolated filename fixture',async()=>{
        assert.ok(fixtureList.some(p=>p.id===id));const info=await adapted.call('plugins.describe',{plugin:id});assert.equal(info.id,id);assert.equal(info.name,m.name);
        return {scope:'Registration/parser only; fixture filename is manifest.json, production is untouched'};
      });
      test(id+' / native preserves module, canonical object types and tag identities',async()=>{
        const info=await adapted.call('plugins.describe',{plugin:id}),issues=[];
        if(info.entry!==m.module)issues.push(`module ${JSON.stringify(m.module)} became entry ${JSON.stringify(info.entry)}`);
        if(JSON.stringify(info.objects)!==JSON.stringify(m.objects.map(o=>o.type)))issues.push('objects='+JSON.stringify(info.objects)+' expected types='+JSON.stringify(m.objects.map(o=>o.type)));
        if(JSON.stringify(info.tags)!==JSON.stringify((m.tags||[]).map(t=>t.kind)))issues.push('tags='+JSON.stringify(info.tags)+' expected='+JSON.stringify((m.tags||[]).map(t=>t.kind)));
        assert.deepEqual(issues,[],issues.join('; '));
      });
      test(id+' / native creation keeps plugin identity and loads status by owner hash',async()=>{
        await adapted.call('scene.new',{});const created=await adapted.request({op:'call',tool:'plugins.create',args:{plugin:id,type:m.objects[0].type}});
        assert.equal(created.ok,true,created.message);const scene=await adapted.call('scene.inspect',{});assert.equal(scene.count,1);
        const status=await adapted.request({op:'call',tool:'plugins.command',args:{id:created.guid,operation:'status',args:{}}});
        const issues=[];
        const object=scene.objects[0],plugin=object.plugin||object.authoring?.plugin;
        if(object.type!==m.objects[0].type&&!(plugin?.id===id&&plugin?.type===m.objects[0].type))issues.push('public scene inspection lost canonical plugin identity/type (bare '+object.type+')');
        if(!status.ok)issues.push('owner-hash status failed: '+status.message);
        assert.deepEqual(issues,[],issues.join('; '));
      });
      test(id+' / native rejects undeclared object type before scene/history mutation',async()=>{
        await adapted.call('scene.new',{});const before=await nativeSnapshot(adapted);
        const result=await adapted.request({op:'call',tool:'plugins.create',args:{plugin:id,type:'w3d_not_a_declared_type'}});
        const after=await nativeSnapshot(adapted);
        assert.ok(!result.ok&&JSON.stringify(before)===JSON.stringify(after),'Undeclared type accepted or scene/history mutated: '+JSON.stringify({ok:result.ok,before:before.scene.count,after:after.scene.count,undo:after.history.undoDepth}));
      });
    }
    test('native / undeclared plugin operation cannot dispatch a core scene mutation',async()=>{
      await adapted.call('scene.new',{});await adapted.call('scene.create',{type:'cube'});const before=await nativeSnapshot(adapted);
      const result=await adapted.request({op:'call',tool:'plugins.command',args:{id:'cut',operation:'scene.new',args:{}}});
      const after=await nativeSnapshot(adapted);
      assert.ok(!result.ok&&JSON.stringify(before)===JSON.stringify(after),'Undeclared plugin operation dispatched scene.new: '+JSON.stringify({ok:result.ok,objectsBefore:before.scene.count,objectsAfter:after.scene.count}));
    });
    test('native / declared command without a registered handler must not report executed',async()=>{
      const before=await nativeSnapshot(adapted);
      const result=await adapted.request({op:'call',tool:'plugins.command',args:{id:'w3d-unimplemented',operation:'calculate',args:{}}});
      assert.deepEqual(await nativeSnapshot(adapted),before);assert.equal(result.ok,false,'No calculation handler exists, yet native returned '+result.message);
    });
    test('native / unknown or web-invalid plugin IDs reject without registration or scene mutation',async()=>{
      const failures=[];
      for(const plugin of ['w3d-not-installed','..','invalid_id']){
        await adapted.call('scene.new',{});const before=await nativeSnapshot(adapted),list=await adapted.call('plugins.list',{});
        const result=await adapted.request({op:'call',tool:'plugins.create',args:{plugin}});
        if(result.ok||JSON.stringify(await nativeSnapshot(adapted))!==JSON.stringify(before)||JSON.stringify(await adapted.call('plugins.list',{}))!==JSON.stringify(list))failures.push(plugin);
      }
      assert.deepEqual(failures,[],'Invalid IDs admitted: '+failures.join(', '));
    });
    test('native / malformed plugin calls are rejected before scene/history mutation',async()=>{
      await adapted.call('scene.new',{});await adapted.call('scene.create',{type:'cube'});
      const bad=[['plugins.describe',{}],['plugins.describe',{plugin:1}],['plugins.create',{plugin:''}],['plugins.create',{plugin:'bad/path'}],['plugins.create',{plugin:'rf',type:-1}],['plugins.create',{plugin:'rf',extra:true}],['plugins.command',{id:'rf',operation:0}],['plugins.command',{id:'rf',operation:'not-declared',args:{x:-1}}]];
      for(const [tool,args]of bad){const before=await nativeSnapshot(adapted),result=await adapted.request({op:'call',tool,args});assert.equal(result.ok,false,JSON.stringify({tool,args,result}));assert.deepEqual(await nativeSnapshot(adapted),before);}
      return {negativeProbes:bad.length,note:'NaN is tested in-memory on Web; JSON.stringify would turn NaN into null, so this is not mislabeled a native NaN test'};
    });
    test('native / incomplete manifest is rejected',()=>assert.ok(!fixtureList.some(p=>p.id==='w3d-broken')));
    test('native / manifest parser rejects trailing non-JSON bytes',()=>assert.ok(!fixtureList.some(p=>p.id==='w3d-trailing'),'Trailing garbage was accepted as a plugin manifest'));
    test('native / manifest JSON Unicode escape decodes without corruption',async()=>{
      assert.equal((await adapted.call('plugins.describe',{plugin:'w3d-unicode'})).name,'А');
    });
    return close;
  } catch(error){await close();throw error;}
}

async function nativeSnapshot(bridge) {
  return {scene:await bridge.call('scene.inspect',{}),history:await bridge.call('edit.history',{action:'status'})};
}


// CPU and lifecycle checks for the three CAM plugins. No fake GPU execution.
async function registerCamTests({test,assert,ROOT}) {
  const {readFile} = await import('node:fs/promises');
  const {pathToFileURL} = await import('node:url');
  const {join} = await import('node:path');
  const C = await import(pathToFileURL(join(ROOT,'plugins/cut/plugin.js')).href);
  const M = await import(pathToFileURL(join(ROOT,'plugins/mill/plugin.js')).href);
  const printerSource = await readFile(join(ROOT,'plugins/3d-printer/plugin.js'),'utf8');
  assert.equal((printerSource.match(/export async function activate\(/g)||[]).length,1);
  // The actual class has no exported CPU adapter. Execute its unmodified body in
  // a private function scope; remove only the ESM export modifier, never WGSL.
  const P = new Function(printerSource.replace('export async function activate(', 'async function activate(') +
    '\nreturn {LDISlicer,layerY,BUILD_BOUNDS,KEYS,MAX_LAYERS};')();
  const identity = [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
  const clone = value => structuredClone(value);
  const freeze = value => {
    if(value && typeof value === 'object' && !ArrayBuffer.isView(value)) {
      for(const v of Object.values(value)) freeze(v);
      Object.freeze(value);
    }
    return value;
  };
  const finite = (value,path='result',seen=new Set()) => {
    if(typeof value==='number') assert.ok(Number.isFinite(value),`${path} is non-finite: ${value}`);
    if(!value||typeof value!=='object'||seen.has(value)) return;
    seen.add(value);
    if(value instanceof Map) {for(const [k,v] of value) finite(v,`${path}.${k}`,seen);}
    else if(value instanceof Set) {for(const v of value) finite(v,path,seen);}
    else for(const [k,v] of Object.entries(value)) finite(v,`${path}.${k}`,seen);
  };
  const near = (a,b,tol=1e-10) => assert.ok(Math.abs(a-b)<=tol,`${a} differs from ${b}`);
  const rect = (id,x,z,w,h) => ({id,sourceHash:id,closed:true,points2D:[[x,z],[x+w,z],[x+w,z+h],[x,z+h]]});
  const cutInput = (patch={}) => ({areaW:100,areaH:100,params:{...C.DEFAULTS,Mode:'Mark',Speed:600,Passes:2},contours:[rect('rect',10,10,10,20)],avoidRegions:[],noCutRegions:[],...patch});

  test('cut / authoring rejects malformed, negative, nonfinite and Unicode values before mutation',()=>{
    assert.deepEqual(C.validate(C.DEFAULTS),C.DEFAULTS); // positive control
    const patches=[{Mode:'Laser'},{Passes:0},{Passes:1.5},{Passes:Number.MAX_SAFE_INTEGER+1},{Speed:0}];
    for(const key of ['Speed','Passes','Line width','Lead-in']) for(const value of [-1,NaN,Infinity,-Infinity,'1',null]) patches.push({[key]:value});
    for(const key of C.BLOCKS) for(const value of [false,'\ud800','x'.repeat(16385)]) patches.push({[key]:value});
    for(const patch of patches){
      const input=freeze({...C.DEFAULTS,...patch}),before=clone(input);
      assert.throws(()=>C.validate(input),e=>e.code==='INVALID_ARGUMENT',JSON.stringify(Object.keys(patch)));
      assert.deepEqual(input,before);
    }
    for(const key of C.BLOCKS){const text='; café 日本語\r\n\nG21\n';assert.equal(C.validate({...C.DEFAULTS,[key]:text})[key],text);}
  });
  test('cut / real CPU rectangle planner is deterministic, finite and preserves inputs',async()=>{
    const input=freeze(cutInput()),before=clone(input),keys=Reflect.ownKeys(globalThis);
    const first=await C.planCutContours(input),second=await C.planCutContours(input);
    assert.deepEqual(first,second);finite(first);assert.deepEqual(input,before);
    assert.deepEqual(Reflect.ownKeys(globalThis),keys);
    assert.equal(first.segments.filter(s=>s.kind==='mark').length,8);
    assert.equal(first.lineStates.length,first.lineCount);
    assert.equal(first.code.split('\n').length,first.lineCount);
    near(first.metrics.activeLengthMm,120);near(first.metrics.workSeconds,12);
    near(first.metrics.travelLengthMm,Math.sqrt(200));
    assert.equal(first.metrics.lowerBound,true);
    assert.ok(!/\b(?:M3|M5|G2|G3)\b/.test(first.code),'Empty custom blocks cannot invent spindle commands or arcs');
    assert.match(first.code,/G1 X10 Y30 F600/); // local Z goes to G-code Y, in mm
  });
  test('cut / nested closed contours complete all hole passes before outer release, clockwise',async()=>{
    const input=freeze(cutInput({params:{...C.DEFAULTS,Mode:'Cut',Speed:600,Passes:2,'Line width':0,'Lead-in':0},contours:[rect('outer',10,10,60,60),rect('hole',30,30,10,10)]}));
    const first=await C.planCutContours(input),second=await C.planCutContours(input);assert.deepEqual(first,second);finite(first);
    const active=first.segments.filter(s=>s.kind==='cut');assert.equal(active.length,16);
    const hole=active.slice(0,8),outer=active.slice(8);
    assert.ok(hole.every(s=>[...s.from,...s.to].every(v=>v>=30&&v<=40)));
    assert.ok(outer.every(s=>[...s.from,...s.to].every(v=>v>=10&&v<=70)));
    assert.ok(C.signedArea2D(hole.slice(0,4).map(s=>s.from))<0);
    assert.ok(C.signedArea2D(outer.slice(0,4).map(s=>s.from))<0);
    near(first.metrics.workLengthMm,560);near(first.metrics.workSeconds,56);
  });
  test('cut / Avoid and No-cut clip active swept width and preserve a safe travel route',async()=>{
    const avoid={id:'avoid',kind:'Avoid',sourceHash:'avoid',outer:[[40,0],[50,0],[50,60],[40,60]],holes:[]};
    const noCut={id:'tab',kind:'No-cut',sourceHash:'tab',outer:[[65,20],[70,20],[70,40],[65,40]],holes:[]};
    const input=freeze(cutInput({params:{...C.DEFAULTS,'Line width':2,'Lead-in':0},contours:[{id:'line',sourceHash:'line',closed:false,points2D:[[10,30],[90,30]]}],avoidRegions:[avoid],noCutRegions:[noCut]}));
    const before=clone(input),plan=await C.planCutContours(input);finite(plan);assert.deepEqual(input,before);
    assert.equal(plan.unsafeTravels,0);assert.ok(plan.sourceIssueHashes.has('line'));
    const active=plan.segments.filter(s=>s.kind==='cut');assert.equal(active.length,3);
    for(const s of plan.segments){assert.ok(C.segmentDistanceToRegion2D(s.from,s.to,avoid)>0);}
    for(const s of active){assert.ok(C.segmentDistanceToRegion2D(s.from,s.to,noCut)>=1-1e-4);assert.ok(C.segmentDistanceToRegion2D(s.from,s.to,avoid)>=1-1e-4);}
  });
  test('cut / physical work-frame scale changes bed dimensions without changing process units',()=>{
    const a=freeze([2,0,0,0,0,3,0,0,0,0,.5,0,10,20,30,1]),before=clone(a),frame=C.extractWorkFrame(a);
    assert.equal(frame.valid,true);assert.equal(frame.areaW,2000);assert.equal(frame.areaH,500);
    assert.deepEqual(frame.worldToCut3([50,20,45]),[40,0,15]);
    assert.deepEqual(frame.cut2ToLocal([40,15]),[20,0,30]);assert.deepEqual(a,before);
    for(const bad of [[NaN,...identity.slice(1)],[Infinity,...identity.slice(1)],[0,...identity.slice(1)],identity.slice(1)]) assert.equal(C.extractWorkFrame(bad).valid,false);
    const shear=identity.slice();shear[8]=.3;const repaired=C.extractWorkFrame(shear);assert.equal(repaired.valid,true);assert.ok(repaired.warnings.some(w=>w.code==='SHEARED_FRAME'));
  });
  test('cut / real CPU planner cancellation preserves input and publishes no result',async()=>{
    const input=freeze(cutInput()),before=clone(input);let checks=0;
    const cancelled=Object.assign(new Error('cancel fixture'),{code:'CANCELLED'});
    await assert.rejects(C.planCutContours({...input,checkCancelled:()=>{checks++;throw cancelled;}}),e=>e===cancelled);
    assert.ok(checks>0);assert.deepEqual(input,before);
  });
  test('cut / kerf uses the actual shared Outline kernel on a closed spline profile',async()=>{
    const html=await readFile(join(ROOT,'index.html'),'utf8');
    const embedded=id=>{const open=`<script id="${id}" type="text/plain">`,a=html.indexOf(open),b=html.indexOf('</script>',a);assert.ok(a>=0&&b>a,`Missing ${id}`);return html.slice(a+open.length,b);};
    const a=html.indexOf('function frameCellLoops('),b=html.indexOf('\n',a);assert.ok(a>=0&&b>a);
    const K=new Function(embedded('frame-spline-kernel')+';return FrameSplineKernel();')();
    const G=new Function('K',html.slice(a,b)+'\n'+embedded('frame-geometry-kernel')+';return FrameGeometryKernel(K);')(K);
    const cage=pts=>{const d=K.createSplineData({angle:10}),q=K.addSplineSequence(d,true),ids=pts.map(([x,z])=>K.addSplineVertex(d,[x,0,z]));for(let i=0;i<ids.length;i++)K.addSplineSegment(d,q,ids[i],ids[(i+1)%ids.length],[0,0,0],[0,0,0]);return d;};
    const sources=[rect('outer',10,10,20,20),rect('hole',17,17,6,6)];
    for(const s of sources)s.splineData2D=cage(s.points2D);
    const before=clone(sources);
    const outline=async(src,distance,isHole)=>{
      const offset=dist=>{const r=G.outline(src.splineData2D,Object.keys(src.splineData2D.segments),{distance:dist,normal:[0,1,0]});return r.generated.components.map(c=>c.segments.flatMap((id,i)=>K.sampleSplineSegment(r.data,id).slice(i?1:0).map(v=>[v.position[0],v.position[2]])));};
      let loops=offset(distance);const area=loops.reduce((s,l)=>s+Math.abs(C.signedArea2D(l)),0);
      if((!isHole&&area<src.absArea)||(isHole&&area>src.absArea))loops=offset(-distance);
      return {loops};
    };
    const input=cutInput({params:{...C.DEFAULTS,'Line width':2,'Lead-in':0},contours:sources,offsetLoop:outline});
    const p=await C.planCutContours(input),again=await C.planCutContours(input);finite(p);assert.deepEqual(p,again);assert.deepEqual(sources,before);
    const cuts=p.segments.filter(s=>s.kind==='cut');assert.equal(cuts.length,8);
    const span=rows=>{const xs=rows.flatMap(s=>[s.from[0],s.to[0]]);return Math.max(...xs)-Math.min(...xs);};
    near(span(cuts.slice(0,4)),4,1e-5);near(span(cuts.slice(4)),22,1e-5);
    near(p.metrics.workLengthMm,104,1e-5);
  });

  test('mill / Flat Ball and V analytic CPU cutters have physical millimetre profiles',()=>{
    for(const kind of ['Flat','Ball','V']){
      const params=freeze({Tool:kind,Diameter:6,Angle:90}),before=clone(params),tool=new M.MillCutter(params);
      near(tool.radius,3);near(tool.profile(0),0);assert.deepEqual(params,before);
      const expected=kind==='Flat'?0:kind==='Ball'?3-Math.sqrt(5):2;
      near(tool.profile(2),expected);assert.equal(tool.profile(4),Infinity,'Outside-tool sentinel is intentional');
      assert.deepEqual(tool.sweepRay([-10,0,-5],[10,0,-5],2,[0,0],-10,10),[-5,10]);
      const ray=tool.sweepRay([0,0,-5],[0,0,-5],0,[0,20],-10,10);finite(ray);near(ray[0],-3);near(ray[1],3);
    }
    for(const patch of [{Tool:'Cone'},{Diameter:0},{Diameter:-1},{Diameter:NaN},{Diameter:Infinity},{Angle:0},{Angle:180},{Angle:NaN}]){
      const p=freeze({Tool:'Flat',Diameter:6,Angle:90,...patch}),before=clone(p);assert.throws(()=>new M.MillCutter(p),e=>e.code==='INVALID_ARGUMENT');assert.deepEqual(p,before);
    }
  });
  test('mill / continuous cutter sweeps agree with an independent convex-distance oracle',()=>{
    let seed=0x713b29a;const random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/2**32),range=(a,b)=>a+(b-a)*random();let compared=0;
    const signed=(tool,p)=>{const r=Math.hypot(p[0],p[1]),h=p[2],R=tool.radius,a=tool.angle*Math.PI/360;return tool.kind==='Flat'?Math.max(r-R,-h):tool.kind==='Ball'?Math.hypot(r,Math.min(h-R,0))-R:Math.max(r-R,Math.cos(a)*r-Math.sin(a)*h);};
    const distance=(tool,A,B,p)=>{const f=t=>signed(tool,p.map((v,i)=>v-A[i]-(B[i]-A[i])*t));let lo=0,hi=1;for(let i=0;i<70;i++){const a=lo+(hi-lo)/3,b=hi-(hi-lo)/3;if(f(a)<f(b))hi=b;else lo=a;}return Math.min(f(0),f(1),f((lo+hi)/2));};
    const digest=[];
    for(const kind of ['Flat','Ball','V'])for(let i=0;i<70;i++){
      const t=new M.MillCutter({Tool:kind,Diameter:6,Angle:60}),A=[range(-5,5),range(-5,5),range(-8,2)],B=A.map(v=>v+range(-8,8)),axis=i%3,cross=[range(-8,8),range(-8,8)],plane=axis===0?[1,2]:axis===1?[0,2]:[0,1],args=freeze([A,B,axis,cross,-20,30]),before=clone(args),hit=t.sweepRay(...args);
      assert.deepEqual(hit,t.sweepRay(...args));assert.deepEqual(args,before);finite(hit);digest.push(hit);
      for(let j=0;j<8;j++){const v=hit&&j<4?hit[j%2]+(j<2?-.0001:.0001):range(-20,30),p=[0,0,0];p[axis]=v;plane.forEach((a,k)=>p[a]=cross[k]);const d=distance(t,A,B,p);if(v>=-20&&v<=30&&Math.abs(d)>1e-6){assert.equal(!!hit&&v>=hit[0]&&v<=hit[1],d<0,`${kind} sample ${i}/${j}: ${d}`);compared++;}}
    }
    assert.ok(compared>1000);assert.ok(digest.some(Boolean));
  });
  test('mill / motion stream keeps Feed and vertical Plunge units, exact G-code order and known time',()=>{
    const params=freeze({Tool:'Flat',Diameter:6,Angle:90,Feed:1000,Plunge:80}),before=clone(params);
    const run=()=>{const s=new M.MillMotionStream({home:[-10,-10,0],tolerance:.02});s.setSpindle(-12000);s.motion([0,0,0],{mode:'rapid',params});s.motion([12,0,-5],{mode:'cut',params,entry:'ramp'});s.dwell(.25);s.pause();s.motion([12,0,0],{mode:'feed',params});s.motion(s.home,{mode:'rapid',params});s.setSpindle(0);return {events:s.events,estimate:s.estimate(),gcode:s.gcode()};};
    const a=run(),b=run();assert.deepEqual(a,b);finite(a);assert.deepEqual(params,before);
    const events=a.events.filter(e=>e.type==='motion');
    for(const m of events.filter(e=>e.mode!=='rapid')){assert.ok(m.feed<=params.Feed);assert.ok(m.feed*Math.abs(m.b[2]-m.a[2])/m.distance<=params.Plunge+1e-10);near(m.seconds,m.distance/m.feed*60);}
    const lines=a.gcode.split('\n').filter(l=>/^G[01] /.test(l));assert.equal(lines.length,events.length);
    lines.forEach((l,i)=>{const words=Object.fromEntries([...l.matchAll(/([XYZF])(-?\d+(?:\.\d+)?)/g)].map(([,k,v])=>[k,Number(v)]));assert.deepEqual(['X','Y','Z'].map(k=>words[k]),events[i].b);});
    assert.match(a.gcode,/G21 G90 G17 G94 G40 G80 G61 G54/);assert.match(a.gcode,/M4 S12000/);assert.match(a.gcode,/M5\nM30\n$/);
    near(a.estimate.seconds,events.reduce((s,e)=>s+(e.seconds||0),0)+.25);assert.equal(a.estimate.kind,'lower-bound');assert.equal(a.estimate.unknown.length,3);
  });
  test('mill / invalid motion, spindle and dwell arguments leave the CPU stream unchanged',()=>{
    const s=new M.MillMotionStream({home:[0,0,0],tolerance:.02}),params={Tool:'Flat',Diameter:6,Angle:90,Feed:1000,Plunge:80};
    s.motion([1,0,0],{mode:'cut',params});assert.equal(s.events.length,1); // positive control
    for(const p of [[NaN,0,0],[0,Infinity,0],[0,0],['1',0,0]]){const before=clone(s);assert.throws(()=>s.motion(p,{mode:'cut',params}),e=>e.code==='INVALID_ARGUMENT');assert.deepEqual({...s},before);}
    for(const value of [NaN,Infinity,-Infinity]){const before=clone(s);assert.throws(()=>s.setSpindle(value),e=>e.code==='INVALID_ARGUMENT');assert.deepEqual({...s},before);}
    for(const value of [-1,NaN,Infinity,1e-10]){const before=clone(s);assert.throws(()=>s.dwell(value),e=>e.code==='DWELL_LIMIT');assert.deepEqual({...s},before);}
    for(const value of [0,-1,NaN,Infinity]){const before=clone(s);assert.throws(()=>s.motion([2,0,0],{mode:'cut',params:{...params,Feed:value}}),e=>e.code==='FEED_LIMIT');assert.deepEqual({...s},before);}
  });
  test('mill / custom G-code rejects unsupported or malformed programs before state mutation',()=>{
    const state=freeze({position:[1,2,3],motion:null,feed:null,spindle:0}),before=clone(state);
    const block='G21 G90 G17 G94\nS9000\nG0 X10 Y-2\nF240 G1 Z1\nM4\nG4 P0.5\nM5\nM0';
    const result=M.millParseBlock(block,state);finite(result);assert.deepEqual(result,M.millParseBlock(block,state));assert.deepEqual(result.state.position,[10,-2,1]);assert.equal(result.events.filter(e=>e.type==='motion').length,2);
    for(const text of ['G91','G20','G92 X0','G53 G0 X0','G28','G43 H1','M6','M100','G2 X1 Y0 I1','G64 P0.1','M30','X2','G1 X2','G0 XNaN','G0 XInfinity','G0 X1 X2','G4 P-1','G1 F0 X1','(unterminated','G0 X1\nG80\nX2','G80 G0 X2']){assert.throws(()=>M.millParseBlock(text,state),e=>e.code==='CUSTOM_GCODE_STATE',text);assert.deepEqual(state,before);}
  });
  test('mill / equal pass spacing obeys physical Step Down and Step Over maxima',()=>{
    assert.deepEqual(M.millEvenSteps(0,-17,5),[-4.25,-8.5,-12.75,-17]);
    assert.deepEqual(M.millEvenSteps(0,11,3),[2.75,5.5,8.25,11]);
    for(const [a,b,maximum] of [[-10,-30,3],[.001,.002,.0003],[10,-10,5]]){const steps=M.millEvenSteps(a,b,maximum);finite(steps);assert.equal(steps.at(-1),b);let previous=a;for(const x of steps){assert.ok(Math.abs(x-previous)<=maximum+1e-12);previous=x;}}
  });
  test('mill / complete stock capture, native source proof and machining GPU path',{skip:'WebGPU is unavailable in Node; real CPU cutter/stream tests do not certify GPU source capture, stock subtraction or final CAM surface accuracy.'},()=>{});

  test('3d-printer / actual layer arithmetic respects mm initial/subsequent heights',()=>{
    const slicer=new P.LDISlicer({}),params=freeze({'Line width':1,'Initial layer height':.6,'Layer height':.3}),before=clone(params),o=slicer.config({params});
    assert.deepEqual(o,{width:1,height:.3,initial:.6});
    const ys=Array.from({length:8},(_,i)=>P.layerY(i,o));finite(ys);near(ys[0],.3);near(ys[1],.75);near(ys[7],2.55);
    for(let i=2;i<ys.length;i++)near(ys[i]-ys[i-1],.3);
    assert.deepEqual(ys,Array.from({length:8},(_,i)=>P.layerY(i,o)));assert.deepEqual(params,before);
    assert.deepEqual(P.BUILD_BOUNDS,{min:[-500,0,-500],max:[500,1000,500]});
  });
  test('3d-printer / invalid slice settings reject before replacing a completed job',()=>{
    let snapshot;const context={scene:{capture:()=>snapshot}},slicer=new P.LDISlicer(context),old={state:'complete',result:{resources:[{destroy(){throw Error('Prior output was disposed before validation');}}]}};
    slicer.jobs.set('printer',old);
    for(const key of ['Line width','Layer height','Initial layer height'])for(const value of [-1,0,.099,100.001,NaN,Infinity,-Infinity]){
      snapshot=freeze({params:{'Line width':1,'Layer height':.3,'Initial layer height':.6,[key]:value}});const before=clone(snapshot);
      assert.throws(()=>slicer.start('printer'),e=>e.code==='INVALID_ARGUMENT');assert.equal(slicer.jobs.get('printer'),old);assert.equal(slicer.serial,0);assert.deepEqual(snapshot,before);
    }
  });
  test('3d-printer / capture and signature use identical local build bounds and hidden-source policy',()=>{
    const calls=[],snapshot={params:{'Line width':1,'Layer height':.3,'Initial layer height':.6},signature:'s'},slicer=new P.LDISlicer({scene:{capture:(...args)=>{calls.push(['capture',...args]);return snapshot;},signature:(...args)=>{calls.push(['signature',...args]);return 's';}}});
    assert.equal(slicer.capture('p'),snapshot);assert.equal(slicer.signature('p'),'s');
    assert.deepEqual(calls[0].slice(1),calls[1].slice(1));assert.equal(calls[0][3].includeHidden,true);assert.deepEqual(calls[0][3].bounds,P.BUILD_BOUNDS);
  });
  test('3d-printer / owned-result retirement releases each resource and never touches borrowed source',()=>{
    const counts=new Map(),resource=name=>({destroy(){counts.set(name,(counts.get(name)||0)+1);}}),borrowed=resource('borrowed-source');
    const result={resources:[resource('ldi'),resource('coverage')],paths:{resources:[resource('graph')]},preview:{resources:[resource('segments')]},previewBuild:{resources:[resource('pending')]},borrowed};
    const slicer=new P.LDISlicer({});slicer.disposeResult(result);assert.equal(result.retired,true);
    assert.deepEqual([...counts.entries()].sort(),['coverage','graph','ldi','pending','segments'].map(k=>[k,1]));assert.equal(counts.has('borrowed-source'),false);
    slicer.disposeResult(null);assert.equal(counts.size,5);
  });
  test('3d-printer / shader compilation failure rejects activation and does not escape unhandled',async()=>{
    // Failure injection tests the real activation promise; it does not pretend
    // to execute WGSL. Isolate Node's unhandled-rejection event from other tests.
    const {spawnSync}=await import('node:child_process');
    const script=`
      const {activate}=await import(process.argv[1]);
      const unhandled=[];process.on('unhandledRejection',e=>unhandled.push(e.message));
      const c={version:1,device:{createShaderModule(){return {async getCompilationInfo(){return {messages:[{type:'error',message:'test shader compilation failure'}]};}};}},operations:{register(){}},attributes:{register(){}},editor:{register(){}},viewport:{cameraWGSL:'',async register(){}},requestDraw(){}};
      let rejected=false;try{await activate(c);}catch(e){rejected=e.message.includes('test shader compilation failure');}
      await new Promise(resolve=>setImmediate(resolve));
      console.log(JSON.stringify({rejected,unhandled}));
    `;
    const child=spawnSync(process.execPath,['--input-type=module','-e',script,pathToFileURL(join(ROOT,'plugins/3d-printer/plugin.js')).href],{encoding:'utf8',timeout:10000,windowsHide:true});
    assert.equal(child.status,0,child.error?.message||child.stderr);
    const result=JSON.parse(child.stdout);assert.deepEqual(result,{rejected:true,unhandled:[]},'Shared plugin contract requires failed compilation to reject activation, allowing the host to retry');
  });
  test('3d-printer / real LDI section/perimeter solver on valid triangles',{skip:'The production LDI, shell handling, layer reconstruction and perimeter solver are WGSL-only; no CPU fallback exists. Node tests above execute authoring/layer/lifecycle code, not a simulated solver.'},()=>{});
}



// CPU scope: real production helpers and operation callbacks with a bounded document adapter.
// This is not a GPU solver, native history, browser lifecycle, or heap-leak qualification.
async function registerSimulationTests({test,assert,ROOT,validateSchema}) {
  const {readFile}=await import('node:fs/promises');
  const {join}=await import('node:path');
  const {pathToFileURL}=await import('node:url');
  const load=relative=>import(pathToFileURL(join(ROOT,relative)).href);
  const cfd=await load('plugins/cfd/plugin.js');
  const circuit=await load('plugins/circuit/plugin.js');
  const {H}=await load('tests/hash-codec-fixture.mjs');
  const manifests=Object.fromEntries(await Promise.all(['atomic','cfd','circuit'].map(async id=>[id,JSON.parse(await readFile(join(ROOT,'plugins',id,'plugin.json'),'utf8'))])));
  const finite=(v,label='value')=>{
    if(typeof v==='number')assert.ok(Number.isFinite(v),label+' must be finite');
    else if(ArrayBuffer.isView(v)||Array.isArray(v))Array.from(v).forEach((x,i)=>finite(x,label+'['+i+']'));
    else if(v&&typeof v==='object')for(const [k,x] of Object.entries(v))finite(x,label+'.'+k);
  };
  const I=()=>new Float64Array([1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]);
  const M={I,pack:m=>[...m.slice(0,3),...m.slice(4,7),...m.slice(8,11),...m.slice(12,15)],
    point:(m,p)=>[0,1,2].map(a=>m[12+a]+m[a]*p[0]+m[4+a]*p[1]+m[8+a]*p[2]),
    mul:(a,b)=>Float64Array.from({length:16},(_,i)=>{const r=i%4,c=Math.floor(i/4);return [0,1,2,3].reduce((s,k)=>s+a[4*k+r]*b[4*c+k],0);}),
    determinant:m=>m[0]*(m[5]*m[10]-m[9]*m[6])-m[4]*(m[1]*m[10]-m[9]*m[2])+m[8]*(m[1]*m[6]-m[5]*m[2])};
  // Use the exact shipped frameAI validator, not a more capable test-only JSON-schema library.
  if(!validateSchema){
    const html=await readFile(join(ROOT,'index.html'),'utf8'),start=html.indexOf("function validate(s,v,path='arguments'){");
    const end=html.indexOf('const register=',start);
    assert.ok(start>=0&&end>start,'shipped frameAI validator extraction anchors');
    validateSchema=Function('fail',html.slice(start,end)+';return validate;')((code,message)=>{throw Object.assign(Error(message),{code});});
  }
  const defaults=object=>Object.fromEntries(Object.entries(object.fields??{}).map(([k,v])=>[k,Array.isArray(v)?v[0]:v]));
  const parameterProperties=(manifest,type)=>{
    const object=manifest.objects.find(o=>o.type===type);assert.ok(object,type+' manifest definition');
    return Object.fromEntries(Object.entries(object.fields??{}).map(([key,value])=>{
      const options=object.fieldOptions?.[key]??{},schema=Array.isArray(value)?{type:typeof value[0],enum:[...value]}:{type:typeof value};
      for(const field of ['minimum','maximum','exclusiveMinimum','exclusiveMaximum'])if(field in options)schema[field]=options[field];
      if(options.integer)schema.type='integer';return [key,schema];
    }));
  };
  function adapter(id){
    const registrations={},counters={transactions:0,records:0,creates:0,removes:0,pauses:0,draws:0,attributes:0,deviceReads:0},manifest=manifests[id];let nextID=1;
    const D={codec:H.values,nodes:[],selected:[],playing:false,frame:0,exporting:false,
      records:hash=>D.nodes.find(n=>n.nativeHash===hash)?.pluginRecords??{},
      setRecord:(hash,key,type,value)=>{const node=D.nodes.find(n=>n.nativeHash===hash);assert.ok(node,'record owner');(node.pluginRecords??={})[key]={type,value};counters.records++;},
      create:(type,parent=null,name=type)=>{const def=manifest.objects.find(o=>o.type===type);assert.ok(def,type);const serial=nextID++,node={id:serial,nativeHash:serial.toString(16).padStart(32,'0'),type,parent:D.nodes.find(n=>n.nativeHash===parent)?.id??null,name,params:defaults(def),enabled:true,visible:true,tags:[]};D.nodes.push(node);counters.creates++;registrations.editor?.created?.(node);return node;},
      remove:hash=>{D.nodes=D.nodes.filter(n=>n.nativeHash!==hash);counters.removes++;},
      transaction:fn=>{counters.transactions++;return fn();},select:(hash)=>{D.selected=[hash];},
      world:()=>I(),pivot:()=>I(),materialize:()=>{},material:()=>({color:[.5,.5,.5],custom:false}),
      pause:()=>{D.playing=false;counters.pauses++;},refresh:()=>{},changed:()=>{}};
    const context={version:1,hash:H,document:D,math:M,
      requestAttributes:()=>{counters.attributes++;},requestDraw:()=>{counters.draws++;},
      parameters:{schema:type=>parameterProperties(manifest,type)},
      operations:{register:ops=>{registrations.operations=new Map(ops.map(o=>[o.id,o]));assert.equal(registrations.operations.size,ops.length);}},
      editor:{register:hooks=>{registrations.editor=hooks;},selectOwner:async()=>{},componentsChanged:()=>{}},
      attributes:{register:fn=>{registrations.attributes=fn;}},
      viewport:{register:async descriptor=>{registrations.viewport=descriptor;}},
      animation:{timeline:()=>({frame:D.frame,total:60})},fields:{authoringStamp:()=>Object.freeze({epoch:1,revision:counters.transactions})}};
    Object.defineProperty(context,'device',{get(){counters.deviceReads++;throw Error('CPU test must not acquire a GPU device');}});
    return {D,context,registrations,counters,snapshot:()=>structuredClone(D.nodes),
      async call(operation,hash,args={}){const op=registrations.operations.get(operation);assert.ok(op,'registered '+operation);validateSchema(op.inputSchema,args);return op.run(hash,args);}};
  }
  // Keep the entire plugin's lexical environment. The sole source instrumentation
  // exposes existing CPU closures at the end of activate; it does not replace them.
  const atomicSource=await readFile(join(ROOT,'plugins/atomic/plugin.js'),'utf8');
  const atomicMarker='export async function activate(context) {';
  assert.equal(atomicSource.split(atomicMarker).length,2,'Atomic activation extraction must be unique');
  const atomicTail=atomicSource.lastIndexOf('}');
  const atomicInstrumented=atomicSource.slice(0,atomicTail)+
    '\nreturn {atomRecords,list,addAtoms,removeAtoms,bounds,world,status,elements};\n'+atomicSource.slice(atomicTail);
  const makeAtomic=Function('window',atomicInstrumented.replace(atomicMarker,'async function activate(context) {')+'\nreturn activate;');
  async function atomicFixture(){const f=adapter('atomic'),listeners=[];f.cpu=await makeAtomic({addEventListener:(...a)=>listeners.push(a)})(f.context);f.listeners=listeners;return f;}
  async function cfdFixture(){const f=adapter('cfd');await cfd.activate(f.context);return f;}
  async function circuitFixture(){const f=adapter('circuit');await circuit.activate(f.context);return f;}
  const mutationCount=f=>[f.counters.transactions,f.counters.records,f.counters.creates,f.counters.removes];
  const invalidCall=async(f,op,hash,args,code='INVALID_ARGUMENT')=>{
    const before=f.snapshot(),counts=mutationCount(f);let error;
    try{await f.call(op,hash,args);}catch(e){error=e;}
    assert.ok(error,'must reject '+op+' '+String(args));if(code)assert.equal(error.code,code,error.message);
    assert.deepEqual(f.snapshot(),before,'invalid '+op+' must preserve all owners/records');
    assert.deepEqual(mutationCount(f),counts,'invalid '+op+' must precede transactions');
  };

  test('atomic / activation and zero-time step are lazy, deterministic and owner-isolated',async()=>{
    const f=await atomicFixture();assert.equal(f.D.nodes.length,0);assert.equal(f.counters.deviceReads,0);
    const a=f.D.create('atomic'),b=f.D.create('atomic'),before=f.snapshot(),events=f.listeners.length;
    const first=await f.call('status',a.nativeHash),second=await f.call('status',a.nativeHash);assert.deepEqual(first,second);
    const zero=await f.call('step',a.nativeHash,{timeFs:0});assert.equal(zero.atoms,0);assert.equal(zero.timeFs,0);assert.equal(zero.steps,0);assert.equal(zero.residentBytes,0);
    assert.deepEqual(await f.call('status',b.nativeHash),first);assert.deepEqual(f.snapshot(),before);
    assert.equal(f.counters.deviceReads,0);assert.equal(f.listeners.length,events);assert.equal(f.counters.transactions,0);finite(first);
  });
  test('atomic / actual CPU atom-record path preserves angstrom coordinates, stable IDs and detached reads',async()=>{
    const f=await atomicFixture(),a=f.D.create('atomic'),b=f.D.create('atomic'),other=structuredClone(b);
    const atoms=[{species:8,position:[0,0,0]},{species:1,position:[.9572,0,0]},{species:1,position:[-.239987,.926627,0]}],input=structuredClone(atoms);
    assert.deepEqual(f.cpu.addAtoms(a,atoms),[1,2,3]);assert.deepEqual(atoms,input);assert.deepEqual(b,other);
    const rows=f.cpu.list(a);assert.deepEqual(rows.map(v=>v.p),atoms.map(v=>v.position));assert.deepEqual(rows.map(v=>v.z),[8,1,1]);
    assert.ok(Math.abs(Math.hypot(...rows[1].p)-.9572)<1e-14,'O-H bond remains in angstroms');finite(rows);
    rows[0].p[0]=999;assert.equal(f.cpu.list(a)[0].p[0],0);
    const before=f.snapshot(),bounds=f.cpu.bounds(a);finite(bounds);assert.ok(bounds.min[0]<-.239987&&bounds.max[0]>.9572);
    for(let i=0;i<30;i++)assert.deepEqual(f.cpu.bounds(a),bounds);assert.deepEqual(f.snapshot(),before);
    const positions=f.cpu.atomRecords(a).positions;f.cpu.removeAtoms(a,[2]);assert.equal(positions.length,9,'published old array must remain immutable');
    assert.deepEqual(f.cpu.list(a).map(v=>v.id),[1,3]);assert.deepEqual(f.cpu.addAtoms(a,[{species:6,position:[-2,3,-4]}]),[4]);
    assert.deepEqual(b,other);assert.equal(f.counters.deviceReads,0);
  });
  test('atomic / malformed atoms and records reject before CPU authoring mutation',async()=>{
    const f=await atomicFixture(),a=f.D.create('atomic');f.cpu.addAtoms(a,[{species:6,position:[0,0,0]}]);
    for(const atoms of [null,[{species:-1,position:[0,0,0]}],[{species:119,position:[0,0,0]}],[{species:6,position:[1,2]}],
      ...[NaN,Infinity,-Infinity,'1'].map(v=>[{species:6,position:[v,0,0]}])]){
      const before=f.snapshot(),counts=mutationCount(f);assert.throws(()=>f.cpu.addAtoms(a,atoms));assert.deepEqual(f.snapshot(),before);assert.deepEqual(mutationCount(f),counts);
    }
    const p='eaa47c0b3e81468b9453150574320001',saved=a.pluginRecords[p];
    for(const value of [[NaN,0,0],[0,0]]){a.pluginRecords[p]={type:6,value};const before=f.snapshot();assert.throws(()=>f.cpu.atomRecords(a),/Invalid Atomic records/);assert.deepEqual(f.snapshot(),before);}a.pluginRecords[p]=saved;
  });
  test('atomic / command schemas reject invalid, negative and NaN inputs before dispatch',async()=>{
    const f=await atomicFixture(),a=f.D.create('atomic');
    const probes=[['step',{timeFs:-1}],['step',{timeFs:NaN}],['step',{timeFs:Infinity}],['step',{timeFs:'0'}],
      ['create-crystal',{species:6,lattice:0}],['create-crystal',{species:6,lattice:-1}],['create-crystal',{species:6,lattice:NaN}],
      ['create-crystal',{species:6,lattice:3,cells:[1,-1,1]}],['create-crystal',{species:6,lattice:3,cells:[1,1]}],
      ['create-atoms',{atoms:[{species:6,position:[0,NaN,0]}]}],['create-atoms',{atoms:[{species:-1,position:[0,0,0]}]}],
      ['settings',{Temperature:-274}],['settings',{Damping:-1}],['settings',{'Time scale':NaN}],['settings',{Confinement:-1}],
      ['selection',{selection:'test',params:{'Speed limit':0}}]];
    for(const [operation,args]of probes)await invalidCall(f,operation,a.nativeHash,args);
    assert.equal(f.counters.pauses,0);assert.equal(f.counters.deviceReads,0);
  });
  test('atomic / NEP4 ZBL integration, force and energy on nonempty worlds require real WebGPU',
    {skip:'No WebGPU device in Node: CPU records/zero-time gates above are not NEP force or energy qualification.'},()=>{});

  test('cfd / lazy activation, detached status and retire do not allocate or alter the scene',async()=>{
    const f=await cfdFixture();assert.equal(f.D.nodes.length,0);const a=f.D.create('cfd'),b=f.D.create('cfd');b.params.Speed=35;
    const before=f.snapshot(),status=await f.call('status',a.nativeHash);assert.equal(status.geometryEvaluated,false);assert.equal(status.resultsAvailable,false);
    status.parameters.Speed=100;status.localBox.min[0]=100;
    assert.equal((await f.call('status',a.nativeHash)).parameters.Speed,20);assert.equal((await f.call('status',b.nativeHash)).parameters.Speed,35);
    assert.deepEqual(await f.call('results',a.nativeHash),{state:'dirty',job:null,result:null});
    for(let i=0;i<30;i++)assert.equal((await f.call('status',a.nativeHash)).localBox.min[0],-500);
    f.registrations.viewport.retire(a.nativeHash);assert.deepEqual(f.snapshot(),before);assert.equal(f.counters.deviceReads,0);assert.equal(f.counters.transactions,0);
  });
  test('cfd / production helper geometry and affine physical metric preserve millimetre-to-metre units',()=>{
    const points=cfd.helperLines(),prior=points.slice();assert.equal(points.length,90);finite(points);assert.deepEqual(cfd.helperLines(),points);
    assert.deepEqual([...points.slice(72,78)],[-500,500,0,500,500,0]);points[0]=999;assert.deepEqual(cfd.helperLines(),prior);
    const world=I();world[0]=2;world[4]=.5;world[5]=3;world[8]=.3;world[9]=.4;world[10]=-4;world[12]=10000;
    const saved=world.slice(),axes=cfd.boxAxes(world),metric=cfd.boxMetric(world);finite(metric);
    for(let a=0;a<3;a++)for(let b=0;b<3;b++)assert.ok(Math.abs(axes[a].reduce((s,v,k)=>s+v*axes[b][k],0)-Number(a===b))<1e-12);
    const local=[100,200,300],physical=M.point(metric,local),linearWorld=M.point(world,local).map((v,k)=>(v-world[12+k])*.001),recovered=cfd.vectorInWorld(physical,axes);
    recovered.forEach((v,k)=>assert.ok(Math.abs(v-linearWorld[k])<1e-12));assert.deepEqual(world,saved);
    for(const medium of ['Air','Water'])for(const altitude of [-500,0,11000,50000])finite(cfd.mediumProperties(medium,altitude));
    const air=cfd.mediumProperties('Air',0),water=cfd.mediumProperties('Water',0);assert.equal(air.pressurePa,101325);assert.ok(Math.abs(air.rho-1.225)<1e-5);assert.equal(water.rho,998.2);assert.equal(water.nu,.001002/998.2);
  });
  test('cfd / production pressure-axis CPU solve is finite, deterministic and satisfies an independent residual',()=>{
    for(const widths of [[.25,.25,.25,.25],[.03,.04,.08,.14,.26]])for(const [left,right]of [[true,true],[true,false],[false,true],[false,false]]){
      const before=[...widths],out=cfd.pressureAxis(widths,left,right),n=widths.length;finite(out);assert.deepEqual(cfd.pressureAxis(widths,left,right),out);assert.deepEqual(widths,before);
      const A=Array.from({length:n},()=>new Float64Array(n));
      for(let i=0;i<n;i++){
        for(const j of [i-1,i+1])if(j>=0&&j<n){const g=2/(widths[i]*(widths[i]+widths[j]));A[i][i]+=g;A[i][j]-=g;}
        if(i===0&&left)A[i][i]+=2/widths[i]**2;if(i===n-1&&right)A[i][i]+=2/widths[i]**2;
      }
      for(let k=0;k<n;k++)for(let i=0;i<n;i++){
        const lhs=A[i].reduce((s,v,j)=>s+v*out.backward[j*n+k],0),rhs=out.eig[k]*out.backward[i*n+k];
        assert.ok(Math.abs(lhs-rhs)<2e-6*Math.max(1,...A[i].map(Math.abs)),'manufactured eigenmode residual');
      }
      if(left||right){
        const exact=Array.from({length:n},(_,i)=>.3+i*.7),rhs=A.map(row=>row.reduce((s,v,j)=>s+v*exact[j],0));
        const amplitudes=Array.from({length:n},(_,k)=>rhs.reduce((s,v,j)=>s+out.forward[k*n+j]*widths[j]*v,0)/out.eig[k]);
        const solution=Array.from({length:n},(_,i)=>amplitudes.reduce((s,v,k)=>s+out.backward[i*n+k]*v,0));
        solution.forEach((v,i)=>assert.ok(Math.abs(v-exact[i])<3e-6,'manufactured pressure solution'));finite(solution);
      }else assert.equal(out.eig[0],0,'sealed pressure gauge');
    }
    for(const value of [0,-1,NaN,Infinity]){const widths=[.1,value,.3],before=[...widths];assert.throws(()=>cfd.pressureAxis(widths,true,false));assert.deepEqual(widths,before);}
  });
  test('cfd / graded physical grid and shaft rates are finite, deterministic and retain input arrays',()=>{
    const args=[-1,2,-.1,.3,.04,.16],axis=cfd.gradedAxis(...args);finite(axis);assert.deepEqual(cfd.gradedAxis(...args),axis);
    assert.equal(axis[0],-1);assert.equal(axis.at(-1),2);assert.equal((axis.length-1)%8,0);
    for(let i=1;i<axis.length;i++)assert.ok(axis[i]>axis[i-1]);
    for(const pitch of [0,-1,NaN,Infinity])assert.throws(()=>cfd.gradedAxis(-1,2,-.1,.3,pitch,.16));
    const track={keys:[[0,{v:[0,0,0],interp:'hard'}],[60,{v:[720,0,0],interp:'hard'}]]},before=structuredClone(track);
    const rate=cfd.axialTrackRate(track,60);assert.ok(Math.abs(rate.omega-4*Math.PI)<1e-12,'120 rpm = 4pi rad/s');assert.deepEqual(track,before);assert.deepEqual(cfd.axialTrackRate(track,60),rate);
    assert.equal(cfd.axialTrackRate(track,NaN),null);assert.equal(cfd.axialTrackRate({keys:[[0,{v:[0,0,0]}],[1,{v:[NaN,0,0]}]]},60),null);
  });
  test('cfd / valid cube capture borrows resources, transforms mm to SI and rejects stale geometry',()=>{
    const frame=I(),device={},positions={},indices={},cube={hash:'cube',matrix:I(),bounds:{min:[-100,200,-50],max:[100,400,50]},positions,indices,triangleCount:12};
    let signature='s1',captureOptions,signatureOptions;const source={device,meshes:[cube],signature:'s1',contentSignature:'cube-v1',params:{Speed:20,Medium:'Air',Altitude:0,Ground:'None'}};
    const before=structuredClone(source),ctx={device,math:M,document:{world:()=>frame},scene:{capture:(_h,_k,o)=>{captureOptions=o;return source;},signature:(_h,_k,o)=>{signatureOptions=o;return signature;}}};
    const captured=cfd.captureFlowSurfaces(device,ctx,'box');assert.deepEqual(captured.meshes[0].bounds,{min:[-.1,.2,-.05],max:[.1,.4,.05]});finite(captured.meshes[0].matrix);
    assert.equal(captured.meshes[0].positions,positions);assert.equal(captured.meshes[0].indices,indices);captured.assertCurrent();assert.deepEqual(captureOptions,signatureOptions);
    assert.deepEqual(source,before);signature='s2';assert.throws(()=>captured.assertCurrent(),e=>e.code==='STALE_CFD_GEOMETRY');signature='s1';frame[0]=2;assert.throws(()=>captured.assertCurrent(),e=>e.code==='STALE_CFD_GEOMETRY');
  });
  test('cfd / invalid commands and parameter changes reject before authoring or geometry work',async()=>{
    const f=await cfdFixture(),a=f.D.create('cfd');
    const probes=[['solve-frame',{fidelityBudget:'invalid'}],['solve-frame',{pairedWithJob:-1}],['solve-frame',{pairedWithJob:NaN}],['solve-frame',{warmStart:0}],
      ['solve-frame',{pairedWithJob:1,refineFromJob:2}],['solve-animation',{firstFrame:2,lastFrame:1}],['solve-animation',{firstFrame:-1}],
      ['wall-motion',{pointsWorldM:[[0,NaN,0]]}],['wall-motion',{pointsWorldM:[[1,2]]}],['wall-motion',{pointsWorldM:Array(65).fill([0,0,0])}],
      ['flow-lines',{density:-1}],['flow-lines',{density:NaN}],['shape-gradient',{occurrence:0,firstVertex:0,count:-1}],['probe',{occurrence:0,triangle:Infinity}]];
    for(const [op,args]of probes)await invalidCall(f,op,a.nativeHash,args);
    for(const change of [{Speed:-1},{Speed:NaN},{Speed:Infinity},{Altitude:NaN},{Medium:'Oil'},{Ground:'Moving'}]){const before=f.snapshot();assert.throws(()=>f.registrations.editor.parameters(a,change),e=>e.code==='INVALID_ARGUMENT');assert.deepEqual(f.snapshot(),before);}
    assert.equal(f.counters.deviceReads,0);assert.equal(f.counters.pauses,0);
  });
  test('cfd / finite-volume flow, SST, field readback and physical force qualification require real WebGPU',
    {skip:'CPU pressure-axis solver and geometry capture are exercised; the production WebGPU finite-volume solver cannot execute on this CPU-only Node host.'},()=>{});

  test('circuit / activation is lazy and native binary authoring produces deterministic detached connectivity',async()=>{
    const f=await circuitFixture();assert.equal(f.D.nodes.length,0);assert.equal(f.counters.deviceReads,0);
    const a=f.D.create('circuit'),b=f.D.create('circuit'),r=await f.call('create-resistor',a.nativeHash),c=await f.call('create-capacitor',a.nativeHash);
    assert.equal(r.parameters.Resistance,1000);assert.equal(c.parameters.Capacitance,1e-6);
    await f.call('assign-net',r.hash,{pin:r.pins[0].id,name:'  VDD  '});await f.call('assign-net',c.hash,{pin:c.pins[0].id,name:'VDD'});
    const net=(await f.call('inspect',a.nativeHash)).nets[0];await f.call('set-ground',a.nativeHash,{net:net.id});
    const before=f.snapshot(),counts=mutationCount(f),topology=await f.call('topology',a.nativeHash);finite(topology);
    assert.equal(topology.authoringOnly,true);assert.equal(topology.numericalAvailable,false);assert.equal(topology.components.length,2);
    const pins=topology.components.flatMap(q=>q.pins);assert.equal(pins.filter(p=>p.node==='0').length,2);assert.equal(new Set(pins.filter(p=>p.net===null).map(p=>p.node)).size,2);
    for(let i=0;i<30;i++)assert.deepEqual(await f.call('topology',a.nativeHash),topology);
    topology.components[0].pins[0].position[0]=1234;assert.deepEqual(f.snapshot(),before);assert.deepEqual(mutationCount(f),counts);assert.equal((await f.call('topology',b.nativeHash)).components.length,0);
    const status=await f.call('status',a.nativeHash);assert.equal(status.settings.historyBytes,500000000);assert.equal(status.settings.timeScaleSecondsPerSecond,.001);
    assert.ok(f.D.nodes.every(n=>n.pluginRecords[circuit.RECORD].type===0));
    for(const n of f.D.nodes){const value=n.pluginRecords[circuit.RECORD].value;assert.deepEqual(H.values.encode(H.values.decode(new Uint8Array(value))),value);}
    assert.equal(f.counters.deviceReads,0);
  });
  test('circuit / malformed pins, references and names reject with no authoring transaction',async()=>{
    const f=await circuitFixture(),a=f.D.create('circuit'),r=await f.call('create-resistor',a.nativeHash);
    for(const args of [{kind:'unknown'},{kind:'custom',pins:[{label:'P',position:[NaN,0,0]}]},
      {kind:'custom',pins:[{label:'P',position:[1e7,0,0]}]},{kind:'custom',pins:[{label:'P',position:[0,0]}]},
      {kind:'custom',pins:[{label:'P',position:[0,0,0]},{label:'P',position:[1,0,0]}]}])await invalidCall(f,'create-component',a.nativeHash,args);
    for(const name of [-1,NaN,'a\u0000b','x'.repeat(129)])await invalidCall(f,'create-net',a.nativeHash,{name});
    await invalidCall(f,'set-ground',a.nativeHash,{net:'f'.repeat(32)});
    await invalidCall(f,'assign-net',r.hash,{pin:'f'.repeat(32),name:'X'});
    assert.equal(f.counters.deviceReads,0);
  });
  test('circuit / declared nonempty component name must reject before scene mutation (P1)',async()=>{
    const f=await circuitFixture(),a=f.D.create('circuit');
    assert.equal(f.registrations.operations.get('create-component').inputSchema.properties.name.minLength,1);
    const before=f.snapshot(),counts=mutationCount(f);let rejected=false;
    try{await f.call('create-component',a.nativeHash,{kind:'resistor',name:''});}catch(e){rejected=e.code==='INVALID_ARGUMENT';}
    assert.ok(rejected&&JSON.stringify(f.snapshot())===JSON.stringify(before)&&JSON.stringify(mutationCount(f))===JSON.stringify(counts),
      'Expected INVALID_ARGUMENT before mutation; HTML validate ignores minLength and create-component currently creates a resistor for name:""');
  });
  test('circuit / all numerical endpoints fail closed without invented electrical fields',async()=>{
    const f=await circuitFixture(),a=f.D.create('circuit'),r=await f.call('create-resistor',a.nativeHash),before=f.snapshot(),counts=mutationCount(f);
    for(const operation of ['solve','transient','ac','reset','scope','controller','results','export-netlist'])await invalidCall(f,operation,a.nativeHash,{},'CIRCUIT_AUTHORING_ONLY');
    const inspected=await f.call('inspect',r.hash);assert.ok(inspected.pins.every(p=>p.voltage===null&&p.availability==='solver-unavailable'));
    assert.deepEqual(f.snapshot(),before);assert.deepEqual(mutationCount(f),counts);assert.equal(f.counters.deviceReads,0);
  });
  test('circuit / all CPU symbol meshes and network trees are finite, bounded and deterministic',()=>{
    for(const kind of Object.keys(circuit.models)){
      const symbol=circuit.symbol(kind),bounds=circuit.bounds(kind);assert.ok(symbol.length>0&&symbol.length%6===0&&symbol.length<1000);finite(symbol);assert.deepEqual(circuit.symbol(kind),symbol);
      for(let i=0;i<symbol.length;i++)assert.ok(symbol[i]>=bounds.min[i%3]&&symbol[i]<=bounds.max[i%3]);
      symbol[0]=12345;assert.notEqual(circuit.symbol(kind)[0],12345);
    }
    const points=[[0,0,0],[10,0,0],[20,0,10]],before=structuredClone(points),tree=circuit.tree(points);assert.equal(tree.length,12);finite(tree);assert.deepEqual(circuit.tree(points),tree);assert.deepEqual(points,before);
  });
  test('circuit / electrical solve availability',
    {skip:'The plugin explicitly ships only authoring/connectivity. CIRCUIT_AUTHORING_ONLY is tested; no DC/AC/transient solver or physical voltages/currents are claimed.'},()=>{});
}


// Actual production CPU exports are used below. The host fixture only owns
// authoring records/registration; it never implements a physics algorithm.
async function registerFieldTests({test, assert, ROOT}) {
  const {readFile} = await import('node:fs/promises');
  const {resolve} = await import('node:path');
  const {pathToFileURL} = await import('node:url');
  const cache = new Map();
  const mod = id => {
    if (!cache.has(id)) cache.set(id, import(pathToFileURL(resolve(ROOT, 'plugins', id, 'plugin.js')).href));
    return cache.get(id);
  };
  const identity = (scale = 1, xyz = [0, 0, 0]) => [scale,0,0,0, 0,scale,0,0, 0,0,scale,0, ...xyz,1];
  const bits = (count, predicate) => {
    const b = new Uint32Array(Math.ceil(count / 32));
    for (let i = 0; i < count; i++) if (predicate(i)) b[i >>> 5] |= 1 << (i & 31);
    return b;
  };
  const close = (actual, expected, tolerance = 1e-10, label = 'value') => {
    assert.ok(Number.isFinite(actual), `${label}: nonfinite ${actual}`);
    assert.ok(Math.abs(actual - expected) <= tolerance * Math.max(1, Math.abs(expected)), `${label}: ${actual} != ${expected}`);
  };
  const finite = (value, path = 'result', seen = new Set()) => {
    if (typeof value === 'number') { assert.ok(Number.isFinite(value), `${path} is ${value}`); return; }
    if (!value || typeof value !== 'object' || seen.has(value)) return;
    seen.add(value);
    if (value instanceof Map) { for (const [k,v] of value) finite(v, `${path}.${String(k)}`, seen); return; }
    for (const [k,v] of Object.entries(value)) finite(v, `${path}.${k}`, seen);
  };
  const explicitRejection = (error, stage) => {
    assert.ok(error instanceof Error && error.message?.length, `${stage}: rejection needs a diagnostic`);
    const domainCode = typeof error.code === 'string' && !error.code.startsWith('ERR_');
    const plainValidation = error.name === 'Error' && /invalid|outside|range|overflow|finite|material|parameter/i.test(error.message);
    assert.ok(domainCode || plainValidation, `${stage}: unexpected runtime failure is not safe rejection: ${error.stack || error}`);
  };
  let actualTagCodec = null;
  async function materialAuthoring(id, kind, patch) {
    if (!actualTagCodec) {
      const html = await readFile(resolve(ROOT, 'index.html'), 'utf8');
      const start = html.indexOf('const FramePluginTags='), end = html.indexOf('// Author data remains', start);
      assert.ok(start >= 0 && end > start, 'Actual FramePluginTags production boundaries must exist');
      actualTagCodec = new Function(html.slice(start, end) + ';return FramePluginTags;')();
    }
    const manifest = JSON.parse(await readFile(resolve(ROOT, 'plugins', id, 'plugin.json'), 'utf8'));
    const declaration = manifest.tags.find(tag => tag.kind === kind);
    assert.ok(declaration, `Missing material tag declaration: ${id}.${kind}`);
    const spec = actualTagCodec.meta(declaration), defaults = actualTagCodec.params(spec, {});
    assert.deepEqual(actualTagCodec.params(spec, defaults), defaults, 'Positive shared-validator control');
    const before = structuredClone({spec, patch});
    let result, error;
    try { result = actualTagCodec.params(spec, patch); } catch (e) { error = e; }
    assert.deepEqual({spec, patch}, before, 'Shared tag validation mutated its inputs');
    if (error) { explicitRejection(error, `${id} tag preflight`); return null; }
    for (const [key, value] of Object.entries(patch)) assert.equal(result[key], value, 'API must reject unsupported values, never silently clamp authoring');
    return result;
  }
  const rejectsUnchanged = async (call, snapshot, expectedCode = null) => {
    const before = snapshot();
    let caught;
    try { await call(); } catch (e) { caught = e; }
    assert.deepEqual(snapshot(), before, 'Rejected input changed authoring/record/transaction state');
    assert.ok(caught instanceof Error, 'Invalid input must reject');
    assert.ok(caught.message?.length, 'Rejection must include a diagnostic');
    if (expectedCode) assert.equal(caught.code, expectedCode);
  };
  const closedMesh = mesh => {
    assert.ok(mesh?.vertices?.length > 0 && mesh?.indices?.length > 0, 'Nonempty extracted mesh');
    finite(mesh.vertices, 'mesh.vertices');
    assert.equal(mesh.vertices.length % 3, 0);
    assert.equal(mesh.indices.length % 3, 0);
    const edges = new Map(); let signedVolume = 0;
    for (let i = 0; i < mesh.indices.length; i += 3) {
      const tri = Array.from(mesh.indices.slice(i, i + 3));
      assert.equal(new Set(tri).size, 3, 'No degenerate index triples');
      for (const v of tri) assert.ok(Number.isInteger(v) && v >= 0 && v < mesh.vertices.length / 3, 'Index in range');
      const [a,b,c] = tri.map(v => Array.from(mesh.vertices.slice(3*v, 3*v+3)));
      const u = b.map((v,k) => v-a[k]), v = c.map((w,k) => w-a[k]);
      const cross = [u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]];
      assert.ok(Math.hypot(...cross) > 0, 'No zero-area geometric triangle');
      signedVolume += (a[0]*(b[1]*c[2]-b[2]*c[1])+a[1]*(b[2]*c[0]-b[0]*c[2])+a[2]*(b[0]*c[1]-b[1]*c[0]))/6;
      for (let k = 0; k < 3; k++) {
        const a = tri[k], b = tri[(k + 1) % 3], key = a < b ? `${a}:${b}` : `${b}:${a}`;
        const edge = edges.get(key) || {count:0, balance:0};
        edge.count++; edge.balance += a < b ? 1 : -1; edges.set(key, edge);
      }
    }
    for (const [key, e] of edges) {
      assert.equal(e.count, 2, `Edge ${key} is not manifold`);
      assert.equal(e.balance, 0, `Edge ${key} has inconsistent winding`);
    }
    assert.ok(Number.isFinite(signedVolume) && signedVolume > 0, 'Extracted exterior mesh encloses positive finite volume');
  };
  async function host(id) {
    const manifest = JSON.parse(await readFile(resolve(ROOT, 'plugins', id, 'plugin.json'), 'utf8'));
    const nodes = [], records = new Map(), frames = new Map(), ops = new Map();
    let serial = 0, transactions = 0, selections = 0, hooks = null, attributes = null, viewport = null;
    const snapshot = () => ({nodes: structuredClone(nodes), records: structuredClone([...records]), frames: structuredClone([...frames]), transactions, selections});
    const document = {
      nodes, frame: 0, pause() {}, world: hash => frames.get(hash) || identity(), local: hash => frames.get(hash) || identity(),
      records: hash => Object.fromEntries([...records].filter(([k]) => k.startsWith(hash + ':')).map(([k,v]) => [k.slice(33),v])),
      setRecord(hash, key, type, value) { records.set(`${hash}:${key}`, {type, value: new Uint8Array(value)}); },
      transaction(fn) { transactions++; return fn(); }, select() { selections++; },
      create(type, parentHash = null, name = type) {
        const spec = manifest.objects.find(o => o.type === type);
        assert.ok(spec, `Fixture cannot invent type ${type}`);
        const n = {id: 'n' + (++serial), nativeHash: serial.toString(16).padStart(32, '0'), type, name,
          parent: nodes.find(q => q.nativeHash === parentHash)?.id || null, enabled: true, visible: true,
          params: Object.fromEntries(Object.entries(spec.fields || {}).map(([k,v]) => [k, Array.isArray(v) ? v[0] : v])), tags: []};
        nodes.push(n); frames.set(n.nativeHash, identity()); hooks?.created?.(n); return n;
      }
    };
    const context = {
      version: 1, device: null, document,
      math: {I: () => identity(), pack: m => [m[0],m[1],m[2],m[4],m[5],m[6],m[8],m[9],m[10],m[12],m[13],m[14]],
        point: (m,p) => [m[0]*p[0]+m[4]*p[1]+m[8]*p[2]+m[12],m[1]*p[0]+m[5]*p[1]+m[9]*p[2]+m[13],m[2]*p[0]+m[6]*p[1]+m[10]*p[2]+m[14]],
        inv: m => { assert.deepEqual(m, identity(), 'Fixture inverse is only valid for identity'); return identity(); }},
      hash: {values: {key: v => JSON.stringify(v)}},
      operations: {register(items) { for (const op of items) { assert.ok(!ops.has(op.id), `Duplicate operation ${op.id}`); ops.set(op.id,op); } }},
      editor: {register(h) { hooks = h; }, selectOwner: async () => { selections++; }},
      attributes: {register(fn) { attributes = fn; }},
      viewport: {register: async v => { viewport = v; }, isVisible: () => true, cameraWGSL: ''},
      animation: {timeline: () => ({frame:0,total:60,fps:60}), inspect: () => ({channels:[]}), seek: async () => {}},
      scene: {signature: () => 'unchanged', capture: () => ({occurrences:[]})},
      requestDraw() {}, requestAttributes() {},
      update(hash, patch) { const n = nodes.find(q => q.nativeHash === hash); hooks?.parameters?.(n,patch); document.transaction(() => Object.assign(n.params,patch)); hooks?.documentChanged?.(); }
    };
    await (await mod(id)).activate(context);
    return {context, document, nodes, records, frames, ops, snapshot, get hooks() { return hooks; },
      get attributes() { return attributes; }, get viewport() { return viewport; }, get transactions() { return transactions; }};
  }

  for (const id of ['magneto','optics','rf','structural','thermal']) {
    test(`${id} / activation registers closed operation schemas without creating owners`, async () => {
      const h = await host(id);
      assert.equal(h.nodes.length, 0);
      assert.equal(h.transactions, 0);
      assert.ok(h.ops.size > 0);
      for (const [name, op] of h.ops) {
        assert.equal(typeof op.run, 'function', name);
        assert.equal(typeof op.description, 'string', name);
        assert.equal(typeof op.readOnly, 'boolean', name);
        assert.equal(op.inputSchema.type, 'object', name);
        assert.equal(op.inputSchema.additionalProperties, false, name);
      }
      assert.equal(typeof h.hooks.parameters, 'function');
      assert.equal(typeof h.attributes, 'function');
      assert.equal(typeof h.viewport.retire, 'function');
      const n = h.document.create(id);
      const before = h.snapshot();
      const a = h.ops.get('status').run(n.nativeHash, {}), b = h.ops.get('status').run(n.nativeHash, {});
      assert.deepEqual(a, b, 'Stable initial status'); finite(a);
      assert.deepEqual(h.snapshot(), before, 'Read-only status changed authoring');
      await rejectsUnchanged(() => h.ops.get('status').run('f'.repeat(32), {}), h.snapshot, 'INVALID_OWNER');
      h.viewport.retire(n.nativeHash); h.viewport.retire(n.nativeHash);
      assert.deepEqual(h.snapshot(), before, 'Idempotent retirement changed authoring');
      await assert.rejects(() => (mod(id)).then(m => m.activate({...h.context, version: 0})), {code:'API_VERSION'});
      assert.deepEqual(h.snapshot(), before, 'API-version rejection changed authoring');
    });
    test(`${id} / full GPU solver, voxelization and renderer`, {skip:'No WebGPU device in Node CPU audit; CPU exports below do not qualify GPU submission, rendering or resource retirement.'}, () => {});
  }

  for (const id of ['magneto','rf','structural','thermal']) {
    test(`${id} / mm to SI domain, reflection, shear and malformed inputs`, async () => {
      const m = await mod(id), frame = identity(1,[123,-45,67]);
      const before = structuredClone(frame), d = m.computeManualDomain(frame, 10);
      assert.deepEqual(frame,before);
      assert.deepEqual(d.cells,[10,10,10]); close(d.spacingM[0],0.01); close(d.lengthsM[0],0.1);
      const center = m.gridPointToWorldMm(d,5,5,5);
      center.forEach((v,k) => close(v,[123,-45,67][k]));
      const p = [1.25,4.5,8.75]; const round = m.worldMmToGrid(d,m.gridPointToWorldMm(d,...p));
      round.forEach((v,k) => close(v,p[k]));
      const reflected = identity(); reflected[10] = -1;
      assert.equal(m.computeManualDomain(reflected,10).reflected,true);
      const shear = identity(); shear[4] = 0.25;
      assert.throws(() => m.computeManualDomain(shear,10), {code:'SHEARED_DOMAIN'});
      for (const bad of [0,-1,NaN,Infinity,-Infinity]) assert.throws(() => m.computeManualDomain(frame,bad));
      for (const bad of [NaN,Infinity,-Infinity]) { const f = identity(); f[12] = bad; assert.throws(() => m.computeManualDomain(f,10)); }
      const flat = identity(); flat[0] = 0;
      assert.throws(() => m.computeManualDomain(flat,10));
      assert.throws(() => m.computeManualDomain(frame,0.001), {code:'GRID_CAPACITY'});
    });
    test(`${id} / real owner parameter hooks reject bad values before writes`, async () => {
      const h = await host(id), n = h.document.create(id);
      for (const value of [-1,0,NaN,Infinity,-Infinity,'2']) {
        await rejectsUnchanged(() => h.hooks.parameters(n,{'Voxel size':value}), h.snapshot, 'INVALID_ARGUMENT');
      }
      for (const value of [0,1,'true',null]) await rejectsUnchanged(() => h.hooks.parameters(n,{'Auto size':value}),h.snapshot,'INVALID_ARGUMENT');
      const before = h.snapshot(); h.hooks.parameters(n,{'Voxel size':0.5,'Auto size':true});
      assert.deepEqual(h.snapshot(),before,'Validation itself must not write even valid values');
      if (id === 'structural') for (const value of [0,-1,101,NaN,Infinity])
        await rejectsUnchanged(() => h.hooks.parameters(n,{'Material (%)':value}),h.snapshot,'INVALID_ARGUMENT');
      if (id === 'thermal') {
        for (const key of ['Ambient','Initial']) for (const value of [-273.151,NaN,Infinity])
          await rejectsUnchanged(() => h.hooks.parameters(n,{[key]:value}),h.snapshot,'INVALID_ARGUMENT');
        for (const value of [0,-1,NaN]) await rejectsUnchanged(() => h.hooks.parameters(n,{'Time scale':value}),h.snapshot,'INVALID_ARGUMENT');
        h.hooks.parameters(n,{Ambient:-100,Initial:-100}); // Negative Celsius is physically valid.
      }
    });
  }

  test('magneto / Current and Probe relations, signed current and one creation transaction', async () => {
    const h = await host('magneto'), n = h.document.create('magneto');
    const created = await h.ops.get('create-current').run(n.nativeHash,{});
    assert.equal(h.transactions,1);
    const current = h.nodes.find(x => x.nativeHash === created.hash);
    assert.equal(current.params.Magneto,n.nativeHash);
    for (const value of [NaN,Infinity,-Infinity,'1']) await rejectsUnchanged(() => h.hooks.parameters(current,{'Current Density':value}),h.snapshot,'INVALID_ARGUMENT');
    await rejectsUnchanged(() => h.hooks.parameters(current,{Magneto:'f'.repeat(32)}),h.snapshot,'INVALID_ARGUMENT');
    const before=h.snapshot(); h.hooks.parameters(current,{'Current Density':-2}); assert.deepEqual(h.snapshot(),before);
    const probe = await h.ops.get('create-probe').run(n.nativeHash,{});
    assert.equal(h.transactions,2); assert.equal(h.nodes.find(x=>x.nativeHash===probe.hash).params.Magneto,n.nativeHash);
    await rejectsUnchanged(() => h.ops.get('create-current').run(probe.hash,{}),h.snapshot,'INVALID_OWNER');
  });

  const magnetModel = async (sign = '+Z') => {
    const m=await mod('magneto'), domain=m.computeManualDomain(identity(0.4),4);
    let activeCount=0;
    const occupancy=bits(domain.count,i=>{
      const x=i%10,y=(i/10|0)%10,z=i/100|0;
      const yes=(x-4.5)**2+(y-4.5)**2+(z-4.5)**2 <= 2.5**2;
      if(yes) activeCount++; return yes;
    });
    const body={hash:'a'.repeat(32),name:'magnet',material:m.resolveMaterialProps({Material:'NdFeB N52',Magnetization:sign}),worldMatrix:identity(),occupancy,activeCount,volumeM3:activeCount*0.004**3};
    const sourceBefore=structuredClone(body);
    const model=m.buildMagnetoModel({domain,bodies:[body],probes:[{hash:'b'.repeat(32),worldMm:[0,0,0]}]});
    assert.deepEqual(body,sourceBefore,'Building CPU model mutated source body');
    return {m,model,body,sourceBefore};
  };
  test('magneto / real nonlinear CPU solve is deterministic, finite and preserves source inputs', async () => {
    const {m,model,body,sourceBefore}=await magnetModel();
    const modelBefore=structuredClone(model);
    const a=m.solveMagnetoCPU(model,null,{tolerance:1e-7,maxIterations:300}), b=m.solveMagnetoCPU(model,null,{tolerance:1e-7,maxIterations:300});
    finite(a); assert.deepEqual(a,b); assert.deepEqual(model,modelBefore); assert.deepEqual(body,sourceBefore);
    assert.ok(a.iterations>0 && a.relResidual<1e-5);
    const ev=m.evaluateMagnetoFields(model,a); finite(ev);
    assert.ok(ev.maxBT>0.1 && ev.maxBT<2,'Tesla field must have a physical magnet scale');
    assert.ok(ev.energyJ>0); assert.ok(ev.probes[0].inside);
    const reversed=await magnetModel('-Z'), neg=m.solveMagnetoCPU(reversed.model,null,{tolerance:1e-7,maxIterations:300});
    for(let i=0;i<a.B.length;i++) if(i%4!==3) close(neg.B[i],-a.B[i],3e-6,'Reversed B');
    close(m.MU0,4*Math.PI*1e-7,1e-15,'H/m');
  });
  test('magneto / empty excitation current path is finite, pure and constitutive units are SI', async () => {
    const {m,model}=await magnetModel(), before=structuredClone(model);
    const currents=m.solveConductorCurrents(model); finite(currents);
    assert.equal(currents.sourceCount,0); assert.ok(currents.cellJ.every(v=>v===0));
    assert.deepEqual(model,before);
    const c=m.resolveMaterialProps({Material:'Custom',Permeability:1,Saturation:0,Remanence:0,Coercivity:123,Conductivity:58});
    close(c.Hcj,123000); close(c.sigma,58e6);
    close(m.hysteresisSwitch(1000,1000),0.5);
    close(m.softMuR(0,2000,1e6),2000);
    assert.ok(m.softMuR(1e9,2000,1e6)<1.01);
  });
  test('magneto / real current continuity and Biot-Savart preserve amperes and right-hand orientation',async()=>{
    const m=await mod('magneto'),domain=m.computeManualDomain(identity(),10);
    const occupancy=bits(domain.count,i=>{const x=i%10,y=(i/10|0)%10;return x>=4&&x<=5&&y>=4&&y<=5;});
    const model=m.buildMagnetoModel({domain,bodies:[{hash:'a'.repeat(32),material:m.resolveMaterialProps({Material:'Copper'}),worldMatrix:identity(),occupancy,activeCount:40,volumeM3:40*0.01**3}],
      currentPlanes:[{hash:'b'.repeat(32),currentDensityAmm2:2.5,world:identity(),invWorldMm:identity(),scales:[1,1,1],normalWorld:[0,0,1],normalGrid:[0,0,1]}],
      probes:[{hash:'c'.repeat(32),worldMm:[25,0,0]}]});
    const before=structuredClone(model),a=m.solveConductorCurrents(model),b=m.solveConductorCurrents(model);
    assert.deepEqual(a,b);finite(a);assert.deepEqual(model,before);
    assert.equal(a.planeResults[0].mode,'open-busbar');close(a.planeResults[0].cutAreaMm2,400);
    close(a.planeResults[0].totalCurrentA,2.5*400);close(a.maxJAmm2,2.5);assert.equal(a.sourceCount,40);
    const ev=m.evaluateMagnetoFields(model,m.solveMagnetoCPU(model,a),a);finite(ev);
    assert.ok(ev.probes[0].BVecT[1]>0,'+Z current produces +Y B field at +X');
    close(ev.probes[0].BmT,ev.probes[0].BT*1000);assert.deepEqual(model,before);
  });
  test('magneto / finite custom material values must not overflow CPU field arrays', async () => {
    const m=await mod('magneto'), input=await materialAuthoring('magneto','magneto',{Material:'Custom',Permeability:1e40,Saturation:1,Remanence:0,Coercivity:0,Conductivity:0});
    if (!input) return; // A future manifest/host validation fix is a valid outcome.
    const before=structuredClone(input);
    let material; try { material=m.resolveMaterialProps(input); } catch(e) { explicitRejection(e,'Magneto material'); assert.deepEqual(input,before); return; }
    assert.deepEqual(input,before);
    const domain=m.computeManualDomain(identity(0.1),5);
    let model; try { model=m.buildMagnetoModel({domain,bodies:[{hash:'a'.repeat(32),material,worldMatrix:identity(),occupancy:bits(domain.count,()=>true),activeCount:domain.count,volumeM3:0.01**3}]}); } catch(e) { explicitRejection(e,'Magneto model'); return; }
    assert.equal(model.cellMuR0?.length,domain.count);
    finite(model.cellMuR0,'cellMuR0');
  });

  test('thermal / helper links and fan profile reject NaN/negative inputs without mutation', async () => {
    const h=await host('thermal'), n=h.document.create('thermal');
    const created=await h.ops.get('create-fan').run(n.nativeHash,{}), fan=h.nodes.find(q=>q.nativeHash===created.hash);
    assert.equal(h.transactions,1); assert.equal(fan.params.Thermal,n.nativeHash);
    for(const key of ['Shutoff pressure','Free flow']) for(const value of [-1,NaN,Infinity,'0.5'])
      await rejectsUnchanged(()=>h.hooks.parameters(fan,{[key]:value}),h.snapshot,'INVALID_ARGUMENT');
    await rejectsUnchanged(()=>h.hooks.parameters(fan,{'Free flow':0}),h.snapshot,'INVALID_ARGUMENT');
    for(const patch of [{Thermal:'f'.repeat(32)},{Direction:'Sideways'},{surprise:1}])
      await rejectsUnchanged(()=>h.hooks.parameters(fan,patch),h.snapshot,'INVALID_ARGUMENT');
    const before=h.snapshot(); h.hooks.parameters(fan,{'Shutoff pressure':0,'Free flow':0.01}); assert.deepEqual(h.snapshot(),before);
    const probe=await h.ops.get('create-probe').run(n.nativeHash,{}); assert.equal(h.transactions,2);
    assert.equal(h.nodes.find(q=>q.nativeHash===probe.hash).params.Thermal,n.nativeHash);
  });
  const thermalModel=async materialOverride=>{
    const m=await mod('thermal'), domain=m.computeManualDomain(identity(0.4),10), occupancy=bits(domain.count,()=>true);
    const material=materialOverride || m.resolveMaterialProps({Material:'Copper'});
    const bodies=[{hash:'a'.repeat(32),material,fixedTempC:null,occupancy,activeCount:domain.count,volumeM3:0.04**3}];
    const heaters=[{ownerHash:'a'.repeat(32),uid:'b'.repeat(32),powerW:8,occupancy,totalVolumeM3:0.04**3},{ownerHash:'a'.repeat(32),uid:'c'.repeat(32),powerW:-2,occupancy,totalVolumeM3:0.04**3}];
    const before=structuredClone({bodies,heaters});
    const model=m.buildThermalModel({domain,mediumName:'Air',ambientC:20,initialC:20,solidBodies:bodies,heaterSources:heaters});
    assert.deepEqual({bodies,heaters},before);
    return {m,model};
  };
  test('thermal / real CPU assembly conserves signed heater watts and deterministic fields',async()=>{
    const {m,model}=await thermalModel(), second=await thermalModel(); assert.deepEqual(model,second.model);
    finite(model.cellK); finite(model.cellRhoCp); finite(model.cellPowerW);
    close(model.stats.totalHeaterPowerW,6); close(Array.from(model.cellPowerW).reduce((a,b)=>a+b,0),6);
    const theta=Float32Array.from({length:model.domain.count},(_,i)=>(i%4+0.5)*10);
    const before=structuredClone({theta,cellPowerW:model.cellPowerW,cellK:model.cellK});
    const a=m.evaluateThermalFields(model,theta,null,[{hash:'d'.repeat(32),worldMm:[0,0,0]}]);
    const b=m.evaluateThermalFields(model,theta,null,[{hash:'d'.repeat(32),worldMm:[0,0,0]}]);
    assert.deepEqual(a,b); finite(a); assert.deepEqual({theta,cellPowerW:model.cellPowerW,cellK:model.cellK},before);
    // At an interior cell, dT/dx = 10 K / 0.01 m. q = k * grad(T), in W/m^2.
    close(a.fluxWPerM2[1+4*(1+4*1)],398*1000,1e-6,'Fourier heat flux');
    close(a.tempsC[0],25); assert.ok(a.probes[0].inside); close(a.probes[0].tempC,40);
    assert.equal(m.samplePointReading(model,a.tempsC,a.fluxWPerM2,null,[1000,0,0]).inside,false);
  });
  test('thermal / finite custom conductivity must not overflow CPU field arrays',async()=>{
    const m=await mod('thermal'), input=await materialAuthoring('thermal','thermal_material',{Material:'Custom',Conductivity:1e40,Density:1000,'Specific heat':1000,Emissivity:0.5});
    if (!input) return;
    const before=structuredClone(input); let material;
    try { material=m.resolveMaterialProps(input); } catch(e) { explicitRejection(e,'Thermal material'); assert.deepEqual(input,before); return; }
    assert.deepEqual(input,before);
    let value; try { value=await thermalModel(material); } catch(e) { explicitRejection(e,'Thermal model'); return; }
    assert.equal(value.model.cellK?.length,value.model.domain.count);
    finite(value.model.cellK,'cellK');
  });

  function barModel(m) {
    const domain=m.computeAutoDomain({min:[0,0,0],max:[40,20,20]},10), [nx,ny,nz]=domain.cells;
    domain.cutBoundaryEnabled=true;
    const occupancy=bits(domain.count,()=>true), cutFaces=new Uint8Array(domain.count);
    for(let z=0;z<nz;z++) for(let y=0;y<ny;y++) cutFaces[nx*(y+ny*z)]=1;
    const body={hash:'a'.repeat(32),solid:0,material:'Steel',occupancy,cutFaces}; const before=structuredClone(body);
    const model=m.buildMechanicalModel({domain,materialBodies:[body],fixtureMask:null,preserveMask:null,optSpaceMask:null,forceSources:[],includeGravity:false});
    assert.deepEqual(body,before);
    // Sliding lateral constraints admit the exact uniaxial solution and remove rigid modes.
    model.fixedPermanent.fill(0);
    for(let n=0;n<model.nodeCount;n++) for(let a=0;a<3;a++) if(Math.abs(model.nodePositionsM[3*n+a])<1e-10) model.fixedPermanent[3*n+a]=1;
    const loads=new Float64Array(model.dofs), endElems=[];
    for(let e=0;e<model.elemCount;e++) if(model.elemCell[e]%nx===nx-1) endElems.push(e);
    for(const e of endElems) for(let a=0;a<8;a++) {const n=model.elemNodes[8*e+a]; if(Math.abs(model.nodePositionsM[3*n]-0.04)<1e-10) loads[3*n]+=100/(4*endElems.length);}
    return {model,loads};
  }
  test('structural / actual Hex8 CPU PCG matches axial displacement, stress and mass in SI',async()=>{
    const m=await mod('structural'),{model,loads}=barModel(m),before=structuredClone({model,loads});
    const a=m.solveHex8CPU(model,{loads,tolerance:1e-10}),b=m.solveHex8CPU(model,{loads,tolerance:1e-10});
    finite(a);assert.deepEqual(a,b);assert.deepEqual({model,loads},before);
    assert.ok(a.iterations>0);assert.ok(a.relativeResidual<1e-8);
    const ev=m.evaluateElements(model,a.u);finite(ev);
    const E=m.MATERIALS.Steel.young,area=0.02*0.02,expected=100*0.04/(E*area);
    for(let n=0;n<model.nodeCount;n++) if(Math.abs(model.nodePositionsM[3*n]-0.04)<1e-10) close(a.u[3*n],expected,expected*1e-6,'FL/EA');
    close(ev.maxStressMPa,100/area*1e-6,1e-6,'MPa');
    close(ev.massKg,0.04*area*m.MATERIALS.Steel.density);close(ev.massG,ev.massKg*1000);
    close(ev.safetyFactor,m.MATERIALS.Steel.yieldStrength/(100/area),1e-6);
  });
  test('structural / invalid material and unconstrained body reject without source mutation',async()=>{
    const m=await mod('structural'),base={young:1e9,poisson:0.3,yieldStrength:1e6,density:1000};
    for(const key of ['young','yieldStrength','density']) for(const value of [-1,0,NaN,Infinity]) assert.throws(()=>m.materialElasticity({...base,[key]:value}),{code:'INVALID_MATERIAL'});
    for(const value of [-1,0.5,NaN,Infinity]) assert.throws(()=>m.materialElasticity({...base,poisson:value}),{code:'INVALID_MATERIAL'});
    const d=m.computeAutoDomain({min:[0,0,0],max:[20,20,20]},10),body={hash:'a'.repeat(32),solid:0,material:'Steel',occupancy:bits(d.count,()=>true)};
    const before=structuredClone(body);
    assert.throws(()=>m.buildMechanicalModel({domain:d,materialBodies:[body],fixtureMask:null,preserveMask:null,optSpaceMask:null,forceSources:[]}),{code:'UNCONSTRAINED_RIGID_BODY'});
    assert.deepEqual(body,before);
  });
  test('structural / CPU region wrench conserves world force and torque',async()=>{
    const m=await mod('structural'),{model}=barModel(m),force=[10,-20,30],torque=[1,2,-3],pivot=[0.02,0.01,0.01];
    const w=m.regionWrench(model.nodePositionsM,model.elemNodes,Array.from({length:model.elemCount},(_,i)=>i),{force,torque,pivot});finite(w);
    const f=[0,0,0],t=[0,0,0];
    for(const [n,v] of w.loads){const r=[0,1,2].map(a=>model.nodePositionsM[3*n+a]-pivot[a]);for(let a=0;a<3;a++)f[a]+=v[a];t[0]+=r[1]*v[2]-r[2]*v[1];t[1]+=r[2]*v[0]-r[0]*v[2];t[2]+=r[0]*v[1]-r[1]*v[0];}
    f.forEach((v,k)=>close(v,force[k],1e-9,'N'));t.forEach((v,k)=>close(v,torque[k],1e-9,'Nm'));
  });
  test('structural / actual extracted topology is deterministic, finite and manifold',async()=>{
    const m=await mod('structural'),{model}=barModel(m),mask=new Uint8Array(model.elemCount).fill(1),before=structuredClone({model,mask});
    const a=m.extractOptimizedMesh(model,mask),b=m.extractOptimizedMesh(model,mask);
    closedMesh(a);assert.deepEqual(a,b);assert.deepEqual({model,mask},before);
  });
  test('structural / deformation state is activation-owned and absent from authoring',async()=>{
    const a=await host('structural'),n=a.document.create('structural'),before=a.snapshot();
    a.ops.get('deformation').run(n.nativeHash,{scale:7});assert.deepEqual(a.snapshot(),before);
    assert.equal(a.ops.get('status').run(n.nativeHash).deformationScale,7);
    const b=await host('structural'),n2=b.document.create('structural');assert.equal(b.ops.get('status').run(n2.nativeHash).deformationScale,1);
    a.viewport.retire(n.nativeHash);assert.equal(a.ops.get('status').run(n.nativeHash).deformationScale,1);
  });

  test('rf / actual Terminal settings reject malformed domains and leave authoring intact',async()=>{
    const h=await host('rf'),owner=h.document.create('rf'),created=await h.ops.get('add-terminal').run(owner.nativeHash,{}),n=h.nodes.find(q=>q.nativeHash===created.hash);
    assert.equal(h.transactions,1);assert.equal(n.params.RF,owner.nativeHash);
    for(const key of ['Power','Load resistance','Reference impedance']) for(const value of [-1,NaN,Infinity,'5'])
      await rejectsUnchanged(()=>h.ops.get('settings').run(n.nativeHash,{[key]:value}),h.snapshot,'INVALID_ARGUMENT');
    for(const value of ['', '0','-1','3-2','NaN','Infinity','2,,3']) await rejectsUnchanged(()=>h.ops.get('settings').run(n.nativeHash,{Bands:value}),h.snapshot,'INVALID_BANDS');
    await rejectsUnchanged(()=>h.ops.get('settings').run(n.nativeHash,{RF:'f'.repeat(32)}),h.snapshot,'INVALID_ARGUMENT');
    await rejectsUnchanged(()=>h.ops.get('settings').run(n.nativeHash,{unknown:1}),h.snapshot,'INVALID_ARGUMENT');
    await h.ops.get('settings').run(n.nativeHash,{Power:0,Phase:-30,'Load reactance':-5});assert.equal(h.transactions,2);
    assert.equal(n.params.Phase,-30);assert.equal(n.params.Power,0);
  });
  const rfModel=async materialOverride=>{
    const m=await mod('rf'),domain=m.computeManualDomain(identity(0.4),4),occupancy=bits(domain.count,i=>{const x=i%10,y=(i/10|0)%10,z=i/100|0;return x>=3&&x<=6&&y>=3&&y<=6&&z>=3&&z<=6;});
    const material=materialOverride||m.resolveMaterialProps({Material:'FR-4'}),body={hash:'a'.repeat(32),material,occupancy};
    const terminal={hash:'b'.repeat(32),name:'Port',params:{...m.terminalDefaults},worldMatrix:identity()};
    const before=structuredClone({body,terminal}),plan=m.buildFrequencyPlan([terminal]);
    const model=m.buildYeeModel(domain,[body],[terminal],[],[],[],plan);
    assert.deepEqual({body,terminal},before);return {m,model};
  };
  test('rf / actual Yee model and coefficients are deterministic, finite and respect GHz/SI',async()=>{
    const {m,model:a}=await rfModel(),{model:b}=await rfModel();assert.deepEqual(a,b);
    finite(a);assert.equal(a.stats.dielectricCount,64);assert.equal(a.portSpecs.length,1);
    close(a.freqPlan.fMinHz,2.4e9);close(a.freqPlan.fMaxHz,2.5e9);
    assert.ok(a.dt>0 && a.dt<0.004/(m.C0*Math.sqrt(3)));
    assert.ok(a.Ca.every(v=>v>=0&&v<=1));assert.ok(a.Cb.every(v=>v>=0));assert.ok(a.Cb.some(v=>v>0));
    close(m.EPS0*m.MU0*m.C0*m.C0,1,1e-12);
    const air=m.computeETDCoeffs(1,0,a.dt);close(air.ca,1);close(air.cb,a.dt/m.EPS0);
    assert.deepEqual(m.computeETDCoeffs(1,Infinity,a.dt,true),{ca:0,cb:0});
    const cpml=m.computeCPMLProfile(8,0.004,a.dt,a.freqPlan.fCenterHz);finite(cpml);
    assert.ok(cpml.eB.every(v=>v>0&&v<1));assert.ok(cpml.hB.every(v=>v>0&&v<1));
  });
  test('rf / exact port DFT and wave network use ohms and watts',async()=>{
    const m=await mod('rf'),f=2.45e9,dt=3.5e-12,steps=400,samples=new Float32Array(2*steps);
    for(let n=0;n<steps;n++){samples[2*n]=Math.cos(2*Math.PI*f*(n+1)*dt);samples[2*n+1]=Math.cos(2*Math.PI*f*(n+0.5)*dt)/50;}
    const before=samples.slice(),dft=m.dftPortTimeSeries(samples,steps,1,dt,[2.45]);assert.deepEqual(samples,before);finite(dft);
    const s=m.extractPortSParams([{Z0:50}],[{portIndex:0,dft}],[2.45]);finite(s);
    close(s.Z[0][0][0],50,0.001,'Matched port ohms');assert.ok(s.s11Db[0][0]<-50);
    const matched=m.evaluateLoadedRxPower([2,0],50,true,50,0),mismatch=m.evaluateLoadedRxPower([2,0],50,false,200,0);
    close(matched,2);close(mismatch/matched,0.64);
    const p=m.computeHuygensRadiatedPower([{faceCode:1,area:0.01}],new Float32Array([1,0,0,0,0,0,1/m.ETA0,0]),1);
    close(p[0],0.5*0.01/m.ETA0,1e-12,'Poynting watts');
  });
  test('rf / real optimized Surface Nets mesh is finite, deterministic and manifold',async()=>{
    const m=await mod('rf'),d=m.computeManualDomain(identity(),10),mask=Uint8Array.from({length:d.count},(_,i)=>{const x=i%10,y=(i/10|0)%10,z=i/100|0;return +(x>=3&&x<=6&&y>=3&&y<=6&&z>=3&&z<=6);});
    const before=mask.slice(),a=m.extractOptimizedMesh(d,mask),b=m.extractOptimizedMesh(d,mask);
    closedMesh(a);assert.deepEqual(a,b);assert.deepEqual(mask,before);
  });
  test('rf / finite custom permittivity must not overflow CPU field arrays',async()=>{
    const m=await mod('rf'),input=await materialAuthoring('rf','rf_material',{Material:'Custom',Permittivity:1e40,'Loss tangent':0,Conductivity:0});
    if (!input) return;
    const before=structuredClone(input);let material;
    try{material=m.resolveMaterialProps(input);}catch(e){explicitRejection(e,'RF material');assert.deepEqual(input,before);return;}
    assert.deepEqual(input,before);
    let value;try{value=await rfModel(material);}catch(e){explicitRejection(e,'RF model');return;}
    assert.equal(value.model.cellEpsR?.length,value.model.domain.count);
    assert.equal(value.model.Ca?.length,value.model.domain.totalCells*4);assert.equal(value.model.Cb?.length,value.model.domain.totalCells*4);
    finite(value.model.cellEpsR,'cellEpsR');finite(value.model.Ca,'Ca');finite(value.model.Cb,'Cb');
  });

  test('optics / actual helper operations preserve explicit owner and reject foreign links',async()=>{
    const h=await host('optics'),n=h.document.create('optics'),second=h.document.create('optics');
    const src=await h.ops.get('add-source').run(n.nativeHash,{}),target=await h.ops.get('add-target').run(n.nativeHash,{}),screen=await h.ops.get('add-screen').run(n.nativeHash,{});
    assert.equal(h.transactions,3);
    for(const item of [src,target,screen])assert.equal(h.nodes.find(q=>q.nativeHash===item.hash).params.Optics,n.nativeHash);
    const t=h.nodes.find(q=>q.nativeHash===target.hash);h.hooks.parameters(t,{Source:src.hash});
    await rejectsUnchanged(()=>h.hooks.parameters(t,{Optics:second.nativeHash,Source:src.hash}),h.snapshot,'INVALID_ARGUMENT');
    await rejectsUnchanged(()=>h.hooks.parameters(t,{Optics:'f'.repeat(32)}),h.snapshot,'INVALID_ARGUMENT');
    await rejectsUnchanged(()=>h.hooks.parameters(t,{Source:second.nativeHash}),h.snapshot,'INVALID_ARGUMENT');
    await rejectsUnchanged(()=>h.ops.get('add-source').run(src.hash,{}),h.snapshot,'INVALID_OWNER');
  });
  test('optics / actual set-mask command rejects malformed pixels before one authoring transaction',async()=>{
    const h=await host('optics'),owner=h.document.create('optics'),target=await h.ops.get('add-target').run(owner.nativeHash,{}),op=h.ops.get('set-mask');
    for(const value of [-1,NaN,Infinity]){const pixels=Array(64).fill(1);pixels[10]=value;await rejectsUnchanged(()=>op.run(target.hash,{width:8,height:8,pixels}),h.snapshot,'INVALID_ARGUMENT');}
    for(const args of [{width:8,height:8,pixels:[1]},{width:7,height:8,pixels:Array(56).fill(1)},{}])await rejectsUnchanged(()=>op.run(target.hash,args),h.snapshot,'INVALID_ARGUMENT');
    const pixels=Array.from({length:64},(_,i)=>i%2),before=pixels.slice(),tx=h.transactions;
    const r=await op.run(target.hash,{width:8,height:8,pixels});assert.equal(h.transactions,tx+1);assert.equal(r.bytes,68);assert.deepEqual(pixels,before);
    const m=await mod('optics'),decoded=m.decodeMaskRecord(h.document.records(target.hash)[m.MASK_RECORD_KEY]);
    assert.equal(decoded.width,8);assert.equal(decoded.sum,32);finite(decoded);
    const saved=structuredClone(h.document.records(target.hash));decoded.data.fill(0);assert.deepEqual(h.document.records(target.hash),saved,'Decoder output does not alias authoring');
  });
  test('optics / spectral Fresnel, Snell and absorption CPU physics use nm/mm/SI correctly',async()=>{
    const m=await mod('optics'),r=m.evalDielectricInterface([0,0,1],[0,0,-1],1,1.5);finite(r);
    close(r.reflectance,0.04);close(r.transmittance,0.96);assert.deepEqual(r.transmitted,[0,0,1]);
    const angle=Math.PI/3,tir=m.evalDielectricInterface([Math.sin(angle),0,Math.cos(angle)],[0,0,-1],1.5,1);
    assert.equal(tir.tir,true);assert.equal(tir.reflectance,1);assert.equal(tir.transmittance,0);
    const a=m.resolveMaterialSpec({Material:'Custom Dielectric',IOR:1.5,'Abbe Vd':55,Absorption:1000});
    close(a.alphaPerMm,1);close(m.refractiveIndexAt(a,587.56),1.5,1e-10);
    for(const Spectrum of ['Monochromatic','White LED','RGB']) {const bins=m.spectrumBins({Spectrum,Wavelength:550});finite(bins);close(bins.reduce((s,b)=>s+b.weight,0),1);}
    const helpers=m.helperGeometry();finite(helpers);assert.deepEqual(helpers.target.bounds.min,[-50,-50,0]);assert.deepEqual(helpers.target.bounds.max,[50,50,10]);
  });
  test('optics / real CPU SDF extraction and BVH are deterministic, finite and manifold',async()=>{
    const m=await mod('optics'),n=14,occ=Uint8Array.from({length:n*n*n},(_,i)=>{const x=i%n,y=(i/n|0)%n,z=i/(n*n)|0;return +(Math.hypot(x-6.5,y-6.5,z-6.5)<=4);});
    const before=occ.slice(),sdf=m.computeSignedDistanceFromOccupancy(occ,n,n,n);finite(sdf);assert.deepEqual(occ,before);
    const sdfBefore=sdf.slice(),a=m.extractSmoothSDFMesh(sdf,n,n,n,[-14,-14,-14],2,1),b=m.extractSmoothSDFMesh(sdf,n,n,n,[-14,-14,-14],2,1);
    closedMesh(a);assert.deepEqual(a,b);assert.deepEqual(sdf,sdfBefore);assert.ok(a.volumeMm3>1000&&a.volumeMm3<4000);
    const tri=new Float32Array(a.triangleCount*24);
    for(let t=0;t<a.triangleCount;t++)for(let axis=0;axis<3;axis++){const v=a.vertices[3*a.indices[3*t]+axis];tri[24*t+axis]=v;tri[24*t+4+axis]=a.vertices[3*a.indices[3*t+1]+axis]-v;tri[24*t+8+axis]=a.vertices[3*a.indices[3*t+2]+axis]-v;}
    const triBefore=tri.slice(),bvh=m.buildOpticalBVH(tri,a.triangleCount);assert.equal(bvh.triCount,a.triangleCount);assert.ok(bvh.nodeCount>0);
    assert.deepEqual(bvh,m.buildOpticalBVH(tri,a.triangleCount));assert.deepEqual(tri,triBefore);
    finite(bvh.tris,'BVH triangles');assert.equal(bvh.nodes.length,bvh.nodeCount*8);
    // BVH slots 3/7 contain integer bit patterns; only its actual bounds are floats.
    for(let n=0;n<bvh.nodeCount;n++)for(let axis=0;axis<3;axis++) {
      const lo=bvh.nodes[n*8+axis],hi=bvh.nodes[n*8+4+axis];finite(lo,'BVH min');finite(hi,'BVH max');assert.ok(lo<=hi);
    }
  });
  test('optics / production five-channel power ledger conserves watts',async()=>{
    const m=await mod('optics'),sources=[{hash:'a'.repeat(32),emittedWatts:10}],terminals=[{sourceHash:'a'.repeat(32),usefulWatts:6,unwantedWatts:1,absorbedWatts:1,escapedWatts:1,unresolvedWatts:1}],before=structuredClone({sources,terminals});
    const a=m.summarizePowerLedger(sources,terminals),b=m.summarizePowerLedger(sources,terminals);assert.deepEqual(a,b);finite(a);assert.equal(a.balanced,true);close(a.totals.efficiency,0.6);assert.deepEqual({sources,terminals},before);
    assert.equal(m.summarizePowerLedger(sources,[{...terminals[0],usefulWatts:5}]).balanced,false);
  });
  for(const [label,value] of [['negative',-1],['NaN',NaN]])test(`optics / production ledger must not certify a ${label} power channel`,async()=>{
    const m=await mod('optics'),sources=[{hash:'a'.repeat(32),emittedWatts:10}],terminals=[{sourceHash:'a'.repeat(32),usefulWatts:10,unwantedWatts:0,absorbedWatts:value,escapedWatts:0,unresolvedWatts:0}],before=structuredClone({sources,terminals});
    let result;try{result=m.summarizePowerLedger(sources,terminals);}catch(e){assert.ok(e.code||e.message);assert.deepEqual({sources,terminals},before);return;}
    assert.deepEqual({sources,terminals},before);assert.equal(result.balanced,false,'Malformed source power must reject or fail conservation certification');
  });
}


await main().catch(error=>{console.error(error.stack||error);process.exitCode=1;});
