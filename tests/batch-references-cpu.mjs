// G20-01 / WG20-01. Real FIFO, batch, authoring and WASM handlers. No GPU or UI.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {execFileSync} from 'node:child_process';
import {batchData,batchReplacement,batchCancellation,conflictingInputs,invalidBatchInputs,invalidDirectInputs,make} from './batch-references.mjs';
import {authorRuntime, frameWasm, html} from './scene-data-runtime.mjs';
import {extractBetween, extractFunction, extractStatement} from './source-extract.mjs';
import {FrameValue} from './hash-codec-fixture.mjs';

const ai = extractFunction(html, 'initializeFrameAI');
const header=await readFile(new URL('../native/src/editor/command_service.hpp',import.meta.url),'utf8');
const path=header.match(/batchLiteralPath\[\]\s*=\s*\{([^{}]+)\};/)[1];
assert.deepEqual(JSON.parse(ai.match(/const batchLiteralPath=(.+?);/)[1]),JSON.parse('['+path+']'));
// Reuse the build-time reader. The shipping-pair test also compares this
// projection with the native schema emitter compiled from the same rules.
const python=process.env.FRAME_PYTHON || (process.platform==='win32'?'python':'python3');
const catalogue=JSON.parse(execFileSync(python,['-c',
  "import json, pathlib, command_catalog; print(json.dumps(command_catalog.read_catalog("+
  "pathlib.Path('../src/editor/command_catalog.cpp').read_text(encoding='utf-8'))))"],
  {cwd:new URL('../native/cmake/',import.meta.url),encoding:'utf8'}));
const projection=Function(extractStatement(ai,'const commandCatalog=')+';return commandCatalog;')();
let checked=0;
for(const [,name,flags,description,schema] of catalogue){
  const [op,help,input,readOnly]=projection[name];
  assert.equal(op,++checked);
  assert.equal(help,description);
  assert.deepEqual(input,schema);
  assert.equal(readOnly,flags.includes('ReadOnly'));
}
assert.equal(checked,153);
assert.equal(Object.keys(projection).length,checked);
const part = (a,b) => extractBetween(ai,a,b);
const A = 'a'.repeat(32);
const nodes = [{id:'a',nativeHash:A,type:'group',name:'Initial',visible:true,enabled:true,params:{},tags:[]}];
let root, commits = 0;
const runtime = authorRuntime({nodes,commit(fn){fn(); commits++;}});
runtime.FrameAuthorData.attach(()=>root,value=>{root=value;});
runtime.FrameAuthorData.installed();
const reset=()=>{
  runtime.FrameAuthorData.invalidateDocument();
  root=null;
  nodes.length=0;
  runtime.FrameAuthorData.installed();
  return {new:true};
};
const hooks={};
const {call,preflightBatch} = new Function('FrameWasmCore','runtime','reset','nodes','hooks','FrameValue',`
  const {FrameAuthorData,FrameFields}=runtime, tools=new Map(), copy=structuredClone;
  const api={transforming:false}, heldPointers=new Set(), scene={}, docs={get:()=>({version:'d:0'})};
  const window={dispatchEvent(e){hooks.listener?.(e.detail);}};
  const CustomEvent=class {constructor(type,{detail}){this.detail=detail;}};
  const settle=async()=>{},settleDocument=settle;
  const frameHostLeases=new Map(), frameApplySessionEvictions=()=>{}, syncHostReservations=()=>{};
  const frameSessionHistory=(op,opts)=>FrameWasmCore.editorSessionHistory(FrameWasmCore.editorSession(),op,opts);
  const frameTrimHistory=()=>{}, frameRefreshProperties=()=>{}, reportUndo=()=>{};
  let tail=Promise.resolve(), sequence=0, nativeIOBusy=false, undoBusy=false, frameUITransaction=0, frameBatchContext=null;
  let numericSession=null, treeGesture=null, boxDrag=null, drag=null;
  ${part('let documentationWindow=null;', 'async function settleDocument')}
  ${part('const fail=(code,message)=>', "register('tag.list'")}
  ${part("register('authorData.get'", "register('app.describe'")}
  ${extractFunction(ai,'call')}
  ${extractStatement(ai,"register('scene.create'")}
  ${extractStatement(ai,"register('scene.update'")}
  register('scene.new',reset);
  ${extractFunction(html,'frameRetainedBytes')}
  ${extractFunction(html,'createFrameCollaboration')}
  ${part('const collaboration=createFrameCollaboration(', 'const listTools=')}
  const preflightBatch=a=>{
    const r=FrameWasmCore.editorSessionBatch(FrameWasmCore.editorSession(),4,{commands:a.commands,atomic:!!a.atomic},FrameValue);
    if(!r.ok||!r.valid)fail('INVALID_ARGUMENT',r.error||r.message||'Invalid batch');
    return r;
  };
  return {call,preflightBatch};
`)(frameWasm,runtime,reset,nodes,hooks,FrameValue);
const raw = async(name,args)=>{
  try { return await call(name,args); }
  catch({code,message}) { return {ok:false,code,message}; }
};
for (const [name,args,message] of invalidDirectInputs) {
  assert.deepEqual(await raw(name,args),{ok:false,code:'INVALID_ARGUMENT',message});
}
for (const [args,message] of conflictingInputs) {
  assert.throws(()=>preflightBatch(args),{code:'INVALID_ARGUMENT',message});
}
for (const [name,args,message] of invalidBatchInputs) {
  assert.throws(()=>preflightBatch({commands:[make,{name,args}],continueOnError:true}),{code:'INVALID_ARGUMENT',message});
}
assert.doesNotThrow(()=>preflightBatch({commands:[make,
  {name:'scene.update',args:{id:refId(),params:refId()}},
  {name:'authorData.replace',args:{owner:'😀'.repeat(16),expected:{epoch:'',revision:Number.MAX_SAFE_INTEGER-1},records:[]}}
]}));
function refId(){return {$ref:'made.hash'};}
await batchData(call,raw,A);
assert.equal(commits,3);
await batchReplacement(call);
assert.equal(commits,4);
await batchCancellation(call,session=>{
  let left;
  hooks.listener=({name,state})=>{
    if(name==='authorData.replace' && state==='complete' && !left)
      left=call('collab.leave',{session});
  };
  return ()=>{hooks.listener=null;return left;};
});
assert.equal(commits,5);
console.log('PASS D0-03 document replacement, request retry and cancellation');
console.log('PASS G20-01 / WG20-01 direct and batched JSON Schema, mixed writes, invalid references, no-op');
