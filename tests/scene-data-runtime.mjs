import {readFile} from 'node:fs/promises';
import {webcrypto} from 'node:crypto';
import {codecSource,FrameValue,keySource} from './hash-codec-fixture.mjs';
import {extractBetween,extractStatement} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';

export const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
export const frameWasm=await loadActualBrowserFrameWasmCore();
globalThis.frameWasm=frameWasm;
export function fragment(start,end='\n'){
 return end==='\n'?extractStatement(html,start):extractBetween(html,start,end);
}
const sessionOwnerCounts=new WeakMap();
export function createSessionFields({FrameFields,nodes,wasm=()=>globalThis.frameWasm}){
 const getWasm=typeof wasm==='function'?wasm:()=>wasm;
 const getNodes=typeof nodes==='function'?nodes:()=>nodes;
 let syncedHandle=0,syncedList=null,syncedLen=-1,syncedHead='',syncedTail='',syncedHashes=null;
 function syncOwners(force=false){
  const core=getWasm(),h=core.editorSession(),list=getNodes(),len=list.length;
  const head=len?(list[0]?.nativeHash||''):'',tail=len?(list[len-1]?.nativeHash||''):'';
  if(!force&&syncedHandle===h&&syncedList===list&&syncedLen===len&&syncedHead===head&&syncedTail===tail){
   if(!syncedHashes)return h;
   let same=true;
   for(let i=0;i<len;i++){if((list[i]?.nativeHash||'')!==syncedHashes[i]){same=false;break;}}
   if(same)return h;
  }
  const prevCount=sessionOwnerCounts.get(core)||0;
  if(prevCount>1024&&len<prevCount){
   core.editorSessionHost(h,10,{sectionMask:4,flags:1,entities:[]},FrameValue);
  }
  const owners=new Array(len),hashes=len<=4096?new Array(len):null;
  for(let i=0;i<len;i++){
   const hash=list[i]?.nativeHash||'';
   owners[i]={hash,parentHash:''};
   if(hashes)hashes[i]=hash;
  }
  if(len||prevCount<=1024)core.editorSessionHost(h,1,{owners},FrameValue);
  sessionOwnerCounts.set(core,len);
  syncedHandle=h;syncedList=list;syncedLen=len;syncedHead=head;syncedTail=tail;syncedHashes=hashes;
  return h;
 }
 function exec(name,args){
  const core=getWasm(),h=syncOwners();
  let step;
  try{step=core.editorSessionExec(h,0,{name,args},FrameValue);}
  catch(err){throw err?.code?err:Object.assign(Error(err?.message||String(err)),{code:'INVALID_ARGUMENT'});}
  while(step.status===1){
   const replies=step.requests.map(({slot,kind,params})=>{
    try{
     const data=params?.phase==='apply'?FrameFields.apply(params):FrameFields.query(params);
     return {slot,kind,ok:true,data};
    }catch(err){
     return {slot,kind,ok:false,errorCode:typeof err?.code==='string'?err.code:'COMMAND_FAILED',errorMessage:err?.message||String(err)};
    }
   });
   step=core.editorSessionExec(h,1,{execId:step.execId,replies},FrameValue);
  }
  if(!step.ok)throw Object.assign(Error(step.message||'Field error'),{code:step.code||'INVALID_ARGUMENT'});
  return step.data;
 }
 return {
  sync:()=>syncOwners(true),
  list:owner=>exec('fields.list',{owner}),
  read:(owner,field)=>exec('fields.read',{owner,field}),
  readBatch:(reads,epoch)=>exec('fields.readBatch',epoch===undefined?{reads}:{reads,epoch}),
  write:writes=>exec('fields.write',{writes})
 };
}
export function authorRuntime({nodes=[],commit=fn=>fn(),frameSyncEngineVisibility=()=>{},definitions={},FramePlugins={owner:()=>null,referenceField:()=>false},timelineFrame=0,frameGetTrack=()=>null}={}){
 const rt=new Function('nodes','commit','frameSyncEngineVisibility','crypto','definitions','FramePlugins','timelineFrame','frameGetTrack',codecSource+'\nconst FrameHash=createFrameHashCodec(),FrameValue=FrameHash.values;\n'+keySource+'\n'+(definitions.tree?fragment('const FramePlants='):'')+'\n'+fragment('const FrameAuthorData=','const FrameDocumentation=')+';return {FrameAuthorData,FrameFields,FrameParameters};')(nodes,commit,frameSyncEngineVisibility,webcrypto,definitions,FramePlugins,timelineFrame,frameGetTrack);
 return {...rt,fields:createSessionFields({FrameFields:rt.FrameFields,nodes})};
}
