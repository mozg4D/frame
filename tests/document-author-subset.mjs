// G7-03. Exporting one group must follow outgoing dependencies, including
// scene -> object -> scene edges. An incoming link does not imply ownership.
import assert from 'node:assert/strict';
import {address,checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,sourceRecord} from './document-author-fixtures.mjs';

const parent=guid(7001),child=guid(7002),external=guid(7003);
const sceneRef=n=>address('scene',guid(n));
const first=sourceRecord(7001,[sceneRef(7001),sceneRef(7002),{kind:'object',owner:external}]);
const second=sourceRecord(7002,[sceneRef(7001),address(child,first.id)]);
const third=sourceRecord(7003,[sceneRef(7001)]);
const incoming=sourceRecord(7004,[sceneRef(7001),{kind:'object',owner:parent}]);
const retired=guid(7999);
const root=envelope(11,[first,second,third],[retired]);
const groups=[
  {hash:parent,name:'Assembly',authorData:envelope(5,[sourceRecord(7001,[sceneRef(7001)])])},
  {hash:child,name:'Shared',parent,authorData:envelope(6,[sourceRecord(7001,[sceneRef(7001)])],[retired])},
  {hash:external,name:'External',authorData:envelope(7,[sourceRecord(7001,[sceneRef(7003)])])}
];
export const subsetSeed={
  root:envelope(11,[first,second,third,incoming],[retired]),
  groups:[...groups,{hash:guid(7004),name:'Outside',authorData:envelope(1,[sourceRecord(7001,[sceneRef(7004)])])}]
};

async function check(call,data,owners,depth,selected,label){
  const rows=owners.map(o=>[o.hash,o.name,o.parent??null]);
  await checkDocument(call,{rows,selected,depth},label);
  for(const o of owners)await checkAuthor(call,o.hash,o.authorData,label+' '+o.name);
  return checkAuthor(call,'scene',data,label);
}

export async function authorSubsetInterchange(web,desktop){
  const hosts=[['Web',web],['EXE',desktop]],results=[];
  for(const [writer,from] of hosts){
    await from('scene.open',await authorFile(subsetSeed));
    await from('scene.select',{ids:[parent]});
    const initial=await check(from,subsetSeed.root,subsetSeed.groups,[0,0],[parent],'G7-03 '+writer+' start');
    const file=await save(from,{ids:[parent]});
    assert.deepEqual(await check(from,subsetSeed.root,subsetSeed.groups,[0,0],[parent],'G7-03 after export'),initial);
    for(const [reader,to] of hosts){
      const label='G7-03 '+writer+' to '+reader;
      console.log('START',label);
      await to('scene.open',file);
      const token=await check(to,root,groups,[0,0],[],label+' subset');
      const edited=envelope(12,[first,second,{...third,name:'Continued',revision:1}],[retired]);
      await replace(to,'scene',edited.records,token);
      await check(to,edited,groups,[1,0],[],label+' edit');
      await history(to,'undo');
      const pending=await check(to,root,groups,[0,1],[],label+' undo');
      await conflict(()=>replace(to,'scene',[...root.records,sourceRecord(7999)],pending));
      assert.deepEqual(await check(to,root,groups,[0,1],[],label+' reserved'),pending);
      await history(to,'redo');
      await check(to,edited,groups,[1,0],[],label+' redo');
      await from('scene.open',await save(to));
      await check(from,edited,groups,[0,0],[],label+' return');
      results.push({id:'G7-03',writer,reader});
      console.log('PASS',label,'outgoing closure, reservations, replay and return');
    }
  }
  for(const [,call] of hosts)await call('scene.new');
  return results;
}
