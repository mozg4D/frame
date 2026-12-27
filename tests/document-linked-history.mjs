// G22-02 / G21-01. A detached placement must remember a later reservation
// through Undo to the external link. A second placement has its own identity
// space, even though both placements originally shared a file definition.
import assert from 'node:assert/strict';
import {randomUUID} from 'node:crypto';
import {mkdtemp,rmdir,unlink,writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {address,checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,sourceRecord} from './document-author-fixtures.mjs';

const key=guid(8401),gone=guid(8402),fresh=guid(8403);
const target=sourceRecord(8401,[],'Resident');
const resident=envelope(3,[target],[gone]);
const destination={root:resident,groups:[{hash:key,name:'Resident',authorData:resident}]};
const scoped=({leaf,rootId})=>envelope(4,[
  {...sourceRecord(8401,[address(leaf,key)],'Literal '+key),id:rootId}
],[gone]);

export function leafData({scope,rootId,leaf},mode){
  const initial=sourceRecord(8401,[address(scope,rootId),address(leaf,key)],'Literal '+key);
  const extra=sourceRecord(8403,[address(leaf,key),address(scope,rootId)]);
  if(mode==='edited')return envelope(8,[initial,{...extra,name:'Reopened',revision:1}],[gone]);
  if(mode==='live')return envelope(7,[initial,extra],[gone]);
  return envelope(6,[initial],mode==='reserved'?[gone,fresh]:[gone]);
}

const external={scope:'scene',rootId:key,leaf:key};
export const linkedSeed={root:scoped(external),
  groups:[{hash:key,name:'Linked leaf',authorData:leafData(external,'initial')}]};

async function placement(call,name,file){
  await call('scene.create',{type:'instance',name,params:{file}});
  const row=(await call('scene.inspect')).objects.find(o=>o.name===name);
  assert.equal(row.type,'instance');
  return row.hash;
}

async function localize(call,owner){
  await call('scene.select',{ids:[owner]});
  await call('scene.convert',{id:owner});
  const {objects,selection}=await call('scene.inspect');
  assert.equal(objects.find(o=>o.hash===owner)?.type,'group');
  assert.deepEqual(selection.objects,[owner]);
  assert.equal(selection.primary,owner);
  const children=objects.filter(o=>o.parent===owner);
  assert.equal(children.length,1);
  const scope=children[0].hash,part=objects.filter(o=>o.parent===scope);
  assert.equal(part.length,1);
  assert.equal(part[0].name,'Linked leaf');
  const leaf=part[0].hash;
  // Web remaps the file root record on import. Desktop can keep its original
  // ID. In either namespace, freeze the exact assignment across every replay.
  const rootId=(await call('authorData.get',{owner:scope})).data.records[0].id;
  assert.match(rootId,/^[a-f0-9]{32}$/);
  assert.notEqual(rootId,gone);
  return {owner,scope,leaf,rootId};
}

async function checkGraph(call,part,mode,label){
  const {objects}=await call('scene.inspect');
  const row=id=>objects.find(o=>o.hash===id);
  assert.equal(row(part.owner)?.type,'group',label+' localized');
  assert.equal(row(part.scope)?.parent,part.owner,label+' scope');
  assert.equal(row(part.leaf)?.parent,part.scope,label+' leaf');
  await checkAuthor(call,part.scope,scoped(part),label+' file root');
  return checkAuthor(call,part.leaf,leafData(part,mode),label+' file owner');
}

async function linked(call,a,b,depth,label,mode){
  const {objects,selection}=await call('scene.inspect');
  const {undoDepth,redoDepth}=await history(call,'status');
  assert.deepEqual([undoDepth,redoDepth],depth,label+' history');
  assert.deepEqual(selection.objects,[a.owner],label+' selection');
  assert.equal(selection.primary,a.owner);
  assert.equal(objects.find(o=>o.hash===b)?.type,'instance',label+' sibling');
  if(mode)return checkGraph(call,a,mode,label);
  assert.equal(objects.find(o=>o.hash===a.owner)?.type,'instance');
  assert.ok(!objects.some(o=>[a.scope,a.leaf].includes(o.hash)),label+' no local clone');
}

async function both(call,{a,b,rows},mode,depth,label,opened=false){
  await checkDocument(call,{rows,selected:opened?[]:[b.owner],depth},label);
  await checkAuthor(call,'scene',resident,label+' local scene');
  await checkAuthor(call,key,resident,label+' local owner');
  const left=await checkGraph(call,a,'reserved',label+' first');
  const right=await checkGraph(call,b,mode,label+' second');
  return {left,right};
}

async function switchSource(call,file,label){
  await call('scene.open',await authorFile(destination));
  const name='Switch source',id=await placement(call,name,file);
  const update=params=>call('scene.update',{id,params});
  const verify=async (object,path,depth)=>{
    const rows=(await call('scene.inspect')).objects,row=rows.find(r=>r.hash===id);
    assert.equal(rows.filter(r=>r.type==='instance').length,1,label+' instance count');
    assert.deepEqual([row.name,row.params.object??'',row.params.file??''],[name,object,path],label+' source');
    const {undoDepth,redoDepth}=await history(call,'status');
    assert.deepEqual([undoDepth,redoDepth],depth,label+' history');
  };
  await history(call,'clear');
  await update({object:key});
  await verify(key,'',[1,0]);
  await history(call,'undo');
  await verify('',file,[0,1]);
  const conflict={object:key,file};
  await assert.rejects(call('scene.update',{id,name:'Rejected',params:conflict}),{code:'INVALID_ARGUMENT'});
  await assert.rejects(call('scene.create',{type:'instance',params:conflict}),{code:'INVALID_ARGUMENT'});
  await verify('',file,[0,1]);
  await history(call,'redo');
  await verify(key,'',[1,0]);
  await update({file});
  await verify('',file,[2,0]);
  await history(call,'undo');
  await verify(key,'',[1,1]);
  await history(call,'redo');
  await verify('',file,[2,0]);
  await update({object:key,file:''});
  await verify(key,'',[3,0]);
  await call('scene.open',await save(call));
  await verify(key,'',[0,0]);
  console.log('PASS',label,'one-field and explicit source changes, conflict, replay and reopen');
}

async function exercise(call,file,label){
  await call('scene.open',await authorFile(destination));
  const first=await placement(call,'First link',file),second=await placement(call,'Second link',file);
  await history(call,'clear');
  const a=await localize(call,first);
  const initial=await linked(call,a,second,[1,0],label,'initial');
  await replace(call,a.leaf,leafData(a,'live').records,initial);
  await linked(call,a,second,[2,0],label,'live');
  await history(call,'undo');
  await linked(call,a,second,[1,1],label,'reserved');
  await history(call,'undo');
  await linked(call,a,second,[0,2],label+' dormant');
  await history(call,'redo');
  const pending=await linked(call,a,second,[1,1],label+' restored','reserved');
  await conflict(()=>replace(call,a.leaf,leafData(a,'live').records,pending));
  assert.deepEqual(await linked(call,a,second,[1,1],label+' refused','reserved'),pending);
  await history(call,'redo');
  await linked(call,a,second,[2,0],label+' replay','live');
  await history(call,'undo');
  const b=await localize(call,second);
  assert.equal(new Set([key,first,second,a.scope,b.scope,a.leaf,b.leaf]).size,7);
  const {objects}=await call('scene.inspect');
  const rows=objects.map(o=>[o.hash,o.name,o.parent]);
  assert.equal(rows.length,7);
  const state={a,b,rows};
  const {right}=await both(call,state,'initial',[2,0],label+' independent');
  await replace(call,b.leaf,leafData(b,'live').records,right);
  await both(call,state,'live',[3,0],label+' same ID elsewhere');
  await history(call,'undo');
  await both(call,state,'reserved',[2,1],label+' both reserved');
  await history(call,'redo');
  await both(call,state,'live',[3,0],label+' only second live');
  return {state,file:await save(call)};
}

async function roundTrip(from,to,{file,state},label){
  const {a,b}=state;
  await to('scene.open',file);
  const {right}=await both(to,state,'live',[0,0],label+' standalone',true);
  await replace(to,b.leaf,leafData(b,'edited').records,right);
  await both(to,state,'edited',[1,0],label+' edit',true);
  await history(to,'undo');
  const pending=await both(to,state,'live',[0,1],label+' inverse',true);
  await conflict(()=>replace(to,a.leaf,leafData(a,'live').records,pending.left));
  assert.deepEqual(await both(to,state,'live',[0,1],label+' reserved',true),pending);
  await history(to,'redo');
  await both(to,state,'edited',[1,0],label+' replay',true);
  await from('scene.open',await save(to));
  await both(from,state,'edited',[0,0],label+' return',true);
}

// A fresh runtime-pair browser profile supplies the origin-private folder.
// Wait for the file watcher before admission. Never retry a mutation.
export async function authorLinkedInterchange(web,desktop,page){
  const browser=async(name,args)=>{
    await page.waitForFunction(()=>frameEngine.idle&&!frameFiles.busy,null,{timeout:15000});
    return web(name,args);
  };
  const pair=[['Web',browser],['EXE',desktop]],results=[];
  for(const [writer,from] of pair){
    const name='part-'+randomUUID()+'.hash',input=await authorFile(linkedSeed);
    const dir=writer==='EXE'?await mkdtemp(join(tmpdir(),'frame-link-')):null;
    const file=dir?join(dir,name).replaceAll('\\','/'):name;
    let saved;
    try{
      if(dir)await writeFile(file,Buffer.from(input.base64,'base64'),{flag:'wx'});
      else await page.evaluate(async({name,base64})=>{
        const folder=await navigator.storage.getDirectory();
        const handle=await folder.getFileHandle(name,{create:true}),stream=await handle.createWritable();
        await stream.write(Uint8Array.from(atob(base64),c=>c.charCodeAt(0)));
        await stream.close();
        await frameFiles.attachDirectory(folder);
      },{name,base64:input.base64});
      await switchSource(from,file,'G22-02 '+writer);
      saved=await exercise(from,file,'G22-02 '+writer);
      await from('scene.new');
    }finally{
      if(dir){
        await unlink(file).catch(e=>{if(e.code!=='ENOENT')throw e;});
        await rmdir(dir);
      }else await page.evaluate(async name=>{
        const folder=await navigator.storage.getDirectory();
        try{await folder.removeEntry(name);}catch(e){if(e.name!=='NotFoundError')throw e;}
      },name);
    }
    // No linked file remains available to satisfy any of these checks.
    for(const [reader,to] of pair){
      const label='G22-02 '+writer+' to '+reader;
      await roundTrip(from,to,saved,label);
      results.push({writer,reader});
      console.log('PASS',label,'dormant owners and independent reservations');
    }
  }
  for(const [,call] of pair)await call('scene.new');
  return results;
}
