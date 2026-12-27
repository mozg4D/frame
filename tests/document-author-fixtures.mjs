// Fixture writer only. The expected graph, revisions and identity sets are
// supplied independently by each scenario and never read back from this codec.
import {H} from './hash-codec-fixture.mjs';
import {guid} from './document-author-checks.mjs';

export const sourceRecord=(n,refs=[],text='Inert')=>({
  id:guid(n),revision:0,name:'Source '+n,kind:'source',refs,payload:{language:'text',text}
});
export const envelope=(revision,records,retired=[])=>({
  version:1,revision,records,...retired.length?{retired}:{}
});
export const retiredIds=count=>Array.from({length:count},(_,i)=>guid(i+1));

// A small synthetic scene can start at a reservation boundary without a
// long history of unrelated inserts and deletions. Every object is a group.
export async function authorFile({root,groups,documentation}){
  const {K,T,address}=H;
  const rows=[
    [K.version,T.uint32,Uint32Array.of(1)],
    [K.all,T.ids,groups.map(o=>o.hash)]
  ];
  if(root||documentation!==undefined)rows.push([K.parameters,T.value,{
    version:1,frame:0,total:120,materials:[],...root?{authorData:root}:{},
    ...documentation!==undefined?{documentation}:{}
  }]);
  for(const {hash,name,parent,authorData} of groups){
    rows.push([address(hash,'type'),T.bytes,Uint8Array.of(0)],[address(hash,'name'),T.text,name]);
    if(parent)rows.push([address(hash,'parent'),T.ids,[parent]]);
    if(authorData)rows.push([address(hash,'parameters'),T.value,{version:1,tags:[],animation:[],authorData}]);
  }
  const parts=await Promise.all(rows.map(async([id,type,value])=>(await H.pack({id,type,value})).blob));
  return {name:'author-fixture.hash',base64:Buffer.from(await new Blob(parts).arrayBuffer()).toString('base64')};
}
