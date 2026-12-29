import {readFile} from 'node:fs/promises';
import {webcrypto} from 'node:crypto';
import {codecSource,keySource} from './hash-codec-fixture.mjs';
import {extractBetween,extractStatement} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';

export const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
export const frameWasm=await loadActualBrowserFrameWasmCore();
globalThis.frameWasm=frameWasm;
export function fragment(start,end='\n'){
 return end==='\n'?extractStatement(html,start):extractBetween(html,start,end);
}
export function authorRuntime({nodes=[],commit=fn=>fn(),frameSyncEngineVisibility=()=>{},definitions={},FramePlugins={owner:()=>null,referenceField:()=>false},timelineFrame=0,frameGetTrack=()=>null}={}){
 return new Function('nodes','commit','frameSyncEngineVisibility','crypto','definitions','FramePlugins','timelineFrame','frameGetTrack',codecSource+'\nconst FrameHash=createFrameHashCodec(),FrameValue=FrameHash.values;\n'+keySource+'\n'+(definitions.tree?fragment('const FramePlants='):'')+'\n'+fragment('const FrameAuthorData=','const FrameDocumentation=')+';return {FrameAuthorData,FrameFields,FrameParameters};')(nodes,commit,frameSyncEngineVisibility,webcrypto,definitions,FramePlugins,timelineFrame,frameGetTrack);
}
