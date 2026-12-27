// G20-01 / G12-02 / G19-02. The same spelling appears in batch paths,
// schema examples, typed references, documentation lines and ordinary prose.
// Use the documentHash adapters from runtime-pair.mjs so EXE batch replies
// retain their top-level completed count and per-step results.
import assert from 'node:assert/strict';
import {mkdir,mkdtemp,rmdir,unlink,writeFile} from 'node:fs/promises';
import {join,relative,sep} from 'node:path';
import {repoRoot} from './native-test-harness.mjs';
import {address,checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,sourceRecord} from './document-author-fixtures.mjs';

const id=guid(8201),retired=guid(8202),path=$ref=>({$ref});
const resident='Target\nObject: '+id;
const divider='\n\n--- Imported scene documentation ---\n';
const note=(hash,mark)=>mark+' incoming\n\tObject: '+hash+'\t\r\nLiteral '+id;
const ref=(line,hash,status='present')=>({line,hash,status});

const schema=(hash,revision)=>({
  id,name:['Initial','Stored','Continued'][revision],kind:'schema',revision,
  refs:[address(hash,id),{kind:'object',owner:hash}],
  payload:{format:'json-schema',definition:{
    $defs:{local:{const:id}},
    oneOf:[path('#/$defs/local'),path('before.owner'),path('doc.version')],
    examples:[{owner:id,description:'Object: '+id}]
  }}
});
const data=(hash,revision)=>envelope(3+revision,[schema(hash,revision)],[retired]);
export const batchSeed={
  groups:[{hash:id,name:'Source',authorData:data(id,0)}],documentation:note(id,'😀')
};

// The owner in the record refs is dynamic. The identical path in the
// definition remains literal, even when it names a real earlier step.
export function editBatch(hash,revision,start,expected,text){
  return {commands:[
    {name:'docs.get',args:{},as:'doc'},
    {name:'authorData.get',args:{owner:hash},as:'before'},
    {name:'authorData.replace',args:{
      owner:path('before.owner'),
      expected:{epoch:path('before.epoch'),revision:path('1.data.revision')},
      records:[schema(path('before.owner'),revision)]
    }},
    {name:'docs.replace',args:{start,end:start+expected.length,expected,text,version:path('doc.version')}}
  ]};
}

async function docs(call,text,references,label){
  const current=await call('docs.get'),summary=await call('docs.inspect');
  assert.equal(current.text,text,label+' text');
  assert.equal(summary.version,current.version,label+' Doc version');
  assert.equal(summary.length,text.length,label+' UTF-16 length');
  assert.deepEqual(summary.references,references,label+' Doc references');
  return current.version;
}

async function observe(call,state,depth,revision,mark,label){
  const {hash,rows,selected,primary,prefix,refs}=state;
  await checkDocument(call,{rows,selected,primary,depth},label);
  const token=await checkAuthor(call,hash,data(hash,revision),label);
  const version=await docs(call,prefix+note(hash,mark),refs,label);
  return {token,version};
}

async function apply(call,state,step,label){
  const {hash,prefix}=state;
  const {start,revision,from,to}=step;
  const before=await observe(call,state,[start,0],revision-1,from,label+' initial');
  const batch=await call('api.batch',editBatch(hash,revision,prefix.length,from,to));
  assert.equal(batch.completed,4,label+' batch');
  assert.deepEqual(batch.results[2].result.data,data(hash,revision),label+' real paths and literals');
  await observe(call,state,[start+1,0],revision,to,label+' changed');
  await history(call,'undo');
  // Doc edits have their own history. Only the record operation is undone.
  const pending=await observe(call,state,[start,1],revision-1,to,label+' pending');
  assert.notEqual(pending.version,before.version);
  assert.notEqual(pending.token.epoch,before.token.epoch);
  const unchanged=async name=>assert.deepEqual(
    await observe(call,state,[start,1],revision-1,to,label+' '+name),pending);
  await conflict(()=>call('docs.update',{version:before.version,text:'late'}));
  await unchanged('stale Doc');
  await conflict(()=>replace(call,hash,[schema(hash,revision)],before.token));
  await unchanged('stale record');
  await conflict(()=>replace(call,hash,[schema(hash,revision-1),sourceRecord(8202)],pending.token));
  await unchanged('reserved ID');
  await history(call,'redo');
  await observe(call,state,[start+1,0],revision,to,label+' Redo');
  return save(call);
}

const initial={hash:id,rows:[[id,'Source',null]],selected:[],prefix:'',refs:[ref(2,id)]};
const continuation={revision:2,from:'Ω',to:'β'};
const hosts=(web,desktop)=>[['Web',web],['EXE',desktop]];

async function source(call,label){
  await call('scene.open',await authorFile(batchSeed));
  await call('scene.select',{ids:[id]});
  return apply(call,{...initial,selected:[id]},{start:0,revision:1,from:'😀',to:'Ω'},label);
}

export async function authorBatchInterchange(web,desktop){
  const pair=hosts(web,desktop),results=[];
  for(const [writer,from] of pair){
    const file=await source(from,'G20-01 '+writer);
    for(const [reader,to] of pair){
      const label='G20-01 '+writer+' to '+reader;
      console.log('START',label);
      await to('scene.open',file);
      const saved=await apply(to,initial,{start:0,...continuation},label);
      await from('scene.open',saved);
      await observe(from,initial,[0,0],2,'β',label+' return');
      results.push({writer,reader});
      console.log('PASS',label,'batch and Doc continuity');
    }
  }
  for(const [,call] of pair)await call('scene.new');
  return results;
}

async function merged(call,url,label){
  await call('scene.open',await authorFile({groups:[{hash:id,name:'Resident'}],documentation:resident}));
  await call('scene.select',{ids:[id]});
  await call('scene.merge',{url});
  const {objects,selection}=await call('scene.inspect');
  const hash=objects.find(o=>o.name==='Source')?.hash;
  assert.match(hash,/^[a-f0-9]{32}$/);
  assert.notEqual(hash,id);
  const rows=objects.map(o=>[o.hash,o.name,o.parent]);
  assert.deepEqual([...rows].sort((a,b)=>a[1].localeCompare(b[1])),
    [[id,'Resident',null],[hash,'Source',null]],label+' collision');
  const state={hash,rows,selected:selection.objects,primary:selection.primary,
    prefix:resident+divider,refs:[ref(2,id),ref(6,hash)]};
  const {version}=await observe(call,state,[1,0],1,'Ω',label+' merged');
  // Retain the imported mention through an independent edit. When the
  // owner disappears and returns, its reference must follow that liveness.
  await call('docs.replace',{version,start:0,end:6,expected:'Target',text:'Draft'});
  state.prefix='Draft'+state.prefix.slice(6);
  await history(call,'undo');
  await checkDocument(call,{rows:[[id,'Resident',null]],selected:[id],depth:[0,1]},label+' no imported owner');
  await docs(call,state.prefix+note(hash,'Ω'),[ref(2,id),ref(6,hash,'missing')],label+' detached Doc');
  await history(call,'redo');
  return {state,file:await apply(call,state,{start:1,...continuation},label)};
}

export async function authorBatchMerge(web,desktop){
  const pair=hosts(web,desktop),results=[];
  const output=join(repoRoot,'tests/results/unified-core');
  await mkdir(output,{recursive:true});
  for(const [writer,from] of pair){
    const saved=await source(from,'G19-02 '+writer);
    const dir=await mkdtemp(join(output,'doc-batch-')),file=join(dir,'source.hash');
    try{
      await writeFile(file,Buffer.from(saved.base64,'base64'),{flag:'wx'});
      for(const [reader,to] of pair){
        const label='G19-02 '+writer+' to '+reader;
        console.log('START',label);
        const url=reader==='Web'?'/'+relative(repoRoot,file).split(sep).join('/'):file;
        const result=await merged(to,url,label);
        await from('scene.open',result.file);
        await observe(from,{...result.state,selected:[],primary:null},[0,0],2,'β',label+' return');
        results.push({writer,reader});
        console.log('PASS',label,'owner remap and detached Doc');
      }
    }finally{
      await unlink(file).catch(e=>{if(e.code!=='ENOENT')throw e;});
      await rmdir(dir);
    }
  }
  for(const [,call] of pair)await call('scene.new');
  return results;
}
