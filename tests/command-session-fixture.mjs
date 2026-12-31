import {extractBetween,extractFunction} from './source-extract.mjs';

// Run command admission, scheduling, collaboration, host requests and batch replay
// through the editor. A fixture supplies only the host resources it actually owns.
export function commandSessionSource(html,host='',clock='Date.now') {
 const ai=extractFunction(html,'initializeFrameAI');
 return `
 ${extractBetween(ai,'const fail = (code, message) =>','const runTagSet =')}
 ${extractBetween(ai,'const runFieldsList =','const runDiagnosticsSoftSelection =')}
 ${extractFunction(html,'createFrameSessionBridge')}
 ${extractFunction(html,'bindFrameCommands')}
 ${extractFunction(html,'createFrameCollaboration')}
 ${extractFunction(ai,'call')}
 const fixtureDoc=()=>({id:FrameAuthorData.documentToken,epoch:FrameAuthorData.epoch,
   revision:FrameAuthorData.generation,ready:FrameAuthorData.ready});
 const collaboration=createFrameCollaboration({getDocument:fixtureDoc,clock:${clock},
   invoke:(name,args,guard)=>call(name,args,null,guard)});
 const sessionBridge=createFrameSessionBridge({
   commandCatalog,Admission,fail,getNodes:()=>nodes,nodeByRef:id=>nodes.find(n=>n.nativeHash===id||n.id===id),
   syncCollabStamp:h=>FrameWasmCore.editorSessionHost(h,0,{document:fixtureDoc(),nowMs:(${clock})()},FrameValue),
   syncCollabOwners:h=>FrameWasmCore.editorSessionHost(h,1,{owners:nodes.map(n=>({hash:n.nativeHash,
     parentHash:nodes.find(p=>p.id===n.parent)?.nativeHash||''}))},FrameValue),
   ${extractBetween(ai,'syncAuthorScope: (owner, inspectRefs)','augmentCatalogue: out =>')}
   hostOps:{'fields.list':runFieldsList,'fields.read':runFieldsRead,
     'fields.readBatch':runFieldsReadBatch,'fields.write':runFieldsWrite,
     'authorData.replace':({owner,data})=>{FrameAuthorData.commitReplaced(owner,data);return {ok:true};},${host}}
 });
 bindFrameCommands(commandCatalog,tools,collaboration,sessionBridge.exec,runBatch);
 `;
}

// Exercise the live transfer loop. These fixtures have no device, geometry
// leases, in-flight gestures or plugin history storage.
export function uiHistorySource(html){
 return `
 async function replayUiFixture(back){
   const editDrag=null,gizmoSession=null,editFinishing=false,nativeIOBusy=false;
   let undoBusy=false,coreNumeric=null,replayingHistoryGroup=null,undoBytes=0;
   const syncHostReservations=()=>{},projectGroupLeases=()=>null,selectionQueue=Promise.resolve();
   const frameHistoryPins=new Set(),frameRetainedUiBytes=()=>0,FramePluginRecords={bytes:()=>0};
   const frameRefreshProperties=()=>{},FramePlugins={flushHistoryEvents(){}},undoReservedBytes=0;
   const RAM_UNDO_LIMIT=frameHistoryBudget.bytes,window={};
   ${extractFunction(html,'transferHistory')}
   return transferHistory(back);
 }
 `;
}
