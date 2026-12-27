// G15-03 / G15-04. Paste captures outgoing dependencies only. Merge gets a
// file with that same graph. Refused transfers must not consume a Redo.
import assert from 'node:assert/strict';
import {mkdir,mkdtemp,rmdir,unlink,writeFile} from 'node:fs/promises';
import {join,relative,sep} from 'node:path';
import {repoRoot} from './native-test-harness.mjs';
import {address,checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,retiredIds,sourceRecord} from './document-author-fixtures.mjs';

const anchor=guid(8001),key=guid(8001),other=guid(8002);
const ref=id=>address('scene',id);
const residentData=envelope(3,[sourceRecord(8001,[],'Resident source')],[guid(2)]);
const resident={hash:anchor,name:'Resident',authorData:residentData};
const dependency=(hash,id,second)=>({...sourceRecord(8001,[
  ref(id),address(hash,key),...second?[ref(second)]:[]
],'Literal '+anchor),id,name:'Dependency',revision:3});
const local=(hash,id)=>envelope(5,[sourceRecord(8001,[
  address(hash,key),...id?[ref(id)]:[]
])],[guid(3)]);

export function transferSeed(count,paste){
  const records=[];
  if(count){
    records.push(dependency(anchor,key,count===2?other:null));
    if(count===2)records.push(sourceRecord(8002,[ref(key)]));
    if(paste)records.push(sourceRecord(8003,[ref(key),{kind:'object',owner:anchor}]));
  }
  return {root:envelope(7,records,[guid(9900)]),
    groups:[{hash:anchor,name:'Imported',authorData:local(anchor,count?key:null)}]};
}

export const transferCases=[
  // live, retired, added, expected success
  [510,0,1,true],[511,0,1,true],[512,0,1,false],[511,0,2,false],
  [1,4094,2,true],[1,4095,1,true],[1,4096,1,false],[1,4095,2,false],
  [1,1,0,true] // a retired-only source root must not overwrite the destination
];

export function transferDestination(live,retired){
  const records=Array.from({length:live},(_,i)=>sourceRecord(8001+i,[],'Resident '+i));
  return {root:envelope(17,records,retiredIds(retired)),groups:[resident]};
}

async function prepare(call,seed,paste){
  if(paste){
    await call('scene.open',await authorFile(seed));
    await call('scene.select',{ids:[anchor]});
    await call('edit.copy');
    await checkDocument(call,{rows:[[anchor,'Imported',null]],selected:[anchor],depth:[0,0]},'G15-03 Copy');
    await checkAuthor(call,'scene',seed.root,'G15-03 frozen root');
    await checkAuthor(call,anchor,seed.groups[0].authorData,'G15-03 frozen owner');
  }
}

async function withTransfers(web,desktop,run){
  const output=join(repoRoot,'tests/results/unified-core');
  await mkdir(output,{recursive:true});
  const dir=await mkdtemp(join(output,'author-transfer-')),paths=[];
  try{
    for(const count of [0,1,2]){
      const path=join(dir,'incoming-'+count+'.hash');
      const file=await authorFile(transferSeed(count,false));
      await writeFile(path,Buffer.from(file.base64,'base64'),{flag:'wx'});
      paths.push(path);
    }
    const hosts=[['Web',web],['EXE',desktop]],results=[];
    for(const paste of [true,false])for(const [writer,call] of hosts){
      const apply=count=>paste?call('edit.paste'):call('scene.merge',{
        url:writer==='Web'?'/'+relative(repoRoot,paths[count]).split(sep).join('/'):paths[count]
      });
      const id=paste?'G15-03':'G15-04';
      await run({id,writer,call,paste,apply,hosts,results});
    }
    for(const [,call] of hosts)await call('scene.new');
    return results;
  }finally{
    for(const path of paths)await unlink(path);
    await rmdir(dir);
  }
}

async function before(call,data,name,depth,label){
  await checkDocument(call,{rows:[[anchor,name,null]],selected:[anchor],depth},label);
  await checkAuthor(call,anchor,residentData,label+' resident');
  return checkAuthor(call,'scene',data,label);
}

async function destination(call,input,label){
  await call('scene.open',await authorFile(input));
  await call('scene.select',{ids:[anchor]});
  await call('scene.update',{id:anchor,name:'Pending'});
  await history(call,'undo');
  return before(call,input.root,'Resident',[0,1],label+' pending');
}

async function importedState(call,root,count,writer,label){
  const {objects,selection}=await call('scene.inspect');
  const hash=objects.find(o=>o.name==='Imported')?.hash;
  assert.match(hash,/^[0-9a-f]{32}$/);
  assert.notEqual(hash,anchor,label+' owner collision');
  // Once assigned, the exact row order and selection must survive replay.
  // The independent first-insertion order/focus check is below.
  const rows=objects.map(o=>[o.hash,o.name,o.parent]);
  assert.deepEqual([...rows].sort((a,b)=>a[1].localeCompare(b[1])),
    [[hash,'Imported',null],[anchor,'Resident',null]],label+' membership');
  const order={rows,selected:selection.objects,primary:selection.primary};
  const current=await call('authorData.get',{owner:'scene'});
  const existing=new Set(root.records.map(r=>r.id));
  const suffix=current.data.records.filter(r=>!existing.has(r.id));
  assert.equal(suffix.length,count,label+' imported root count');
  const added=suffix.map(r=>r.id);
  assert.equal(new Set(added).size,count);
  for(const id of added){
    assert.match(id,/^[0-9a-f]{32}$/);
    assert.ok(!root.retired?.includes(id),label+' root collision');
  }
  const fresh=suffix.find(r=>r.name==='Dependency')?.id;
  const second=suffix.find(r=>r.name==='Source 8002')?.id;
  assert.equal(!!fresh,count>0);
  assert.equal(!!second,count===2);
  // Each new ID is host-generated. The Web writer appends the source order.
  // Preserve resident order and require the exact initial order on replay.
  const expected=count===2?[fresh,second]:count?[fresh]:[];
  if(writer==='EXE')expected.sort();
  assert.deepEqual(added,expected,label+' ordered fresh records');
  const mapped=expected.map(id=>id===fresh?dependency(hash,fresh,second):
    {...sourceRecord(8002,[ref(fresh)]),id:second});
  const next=count?envelope(18,[...root.records,...mapped],root.retired):root;
  const inverse=count?envelope(17,root.records,[...root.retired??[],...added]):root;
  return forReader({hash,fresh,order,next,inverse,localData:local(hash,fresh),count},writer);
}

async function after(call,state,depth,label,opened=false){
  const {order,hash,next,localData}=state;
  await checkDocument(call,{...order,...opened?{selected:[],primary:null}:{},depth},label);
  await checkAuthor(call,'scene',next,label+' root');
  await checkAuthor(call,anchor,residentData,label+' resident');
  return checkAuthor(call,hash,localData,label+' imported');
}

// Desktop enumerates root records by ID, including the two freshly generated
// IDs. Pin that exact order on first read and throughout all subsequent edits.
function forReader(state,reader){
  if(reader!=='EXE'||!state.count)return state;
  const records=[...state.next.records].sort((a,b)=>a.id<b.id?-1:a.id>b.id?1:0);
  return {...state,next:{...state.next,records}};
}

async function roundTrip(from,to,file,input,writer,reader,label){
  const state=forReader(input,reader);
  await to('scene.open',file);
  const token=await after(to,state,[0,0],label+' reopen',true);
  const edited={...state,localData:envelope(6,[{...state.localData.records[0],revision:1,name:'Edited'}],[guid(3)])};
  await replace(to,state.hash,edited.localData.records,token);
  await after(to,edited,[1,0],label+' edit',true);
  await history(to,'undo');
  const pending=await after(to,state,[0,1],label+' inverse',true);
  await conflict(()=>replace(to,state.hash,[...state.localData.records,sourceRecord(3)],pending));
  assert.deepEqual(await after(to,state,[0,1],label+' reserved',true),pending);
  await history(to,'redo');
  await after(to,edited,[1,0],label+' replay',true);
  await from('scene.open',await save(to));
  await after(from,forReader(edited,writer),[0,0],label+' return',true);
}

export function authorTransferInterchange(web,desktop){
  return withTransfers(web,desktop,async({id,writer,call,paste,apply,hosts,results})=>{
    for(const [live,retired,count,ok] of transferCases){
      const label=[id,writer,live,retired,count].join(' ');
      console.log('START',label);
      await prepare(call,transferSeed(count,paste),paste);
      const input=transferDestination(live,retired);
      const pending=await destination(call,input,label);
      const result={id,writer,live,retired,count,accepted:ok,readers:[]};
      if(!ok){
        // Both forms of the same input have positive controls in this suite.
        await assert.rejects(()=>apply(count),/author (?:data|record|envelope|identity|history)|retired (?:author )?IDs|Merge failed|Paste produced no nodes/i);
        assert.deepEqual(await before(call,input.root,'Resident',[0,1],label+' refused'),pending);
        await history(call,'redo');
        await before(call,input.root,'Pending',[1,0],label+' retained Redo');
        await call('scene.update',{id:anchor,name:'Further edit'});
        await history(call,'undo');
        await before(call,input.root,'Pending',[1,1],label+' continued Undo');
      }else{
        await apply(count);
        const state=await importedState(call,input.root,count,writer,label);
        await after(call,state,[1,0],label+' admitted');
        await history(call,'undo');
        const token=await before(call,state.inverse,'Resident',[0,1],label+' inverse');
        if(count){
          await conflict(()=>replace(call,'scene',[...input.root.records,{...sourceRecord(1),id:state.fresh}],token));
          assert.deepEqual(await before(call,state.inverse,'Resident',[0,1],label+' no reuse'),token);
        }
        await history(call,'redo');
        await after(call,state,[1,0],label+' replay');
        const file=await save(call);
        for(const [reader,to] of hosts){
          await roundTrip(call,to,file,state,writer,reader,label+' to '+reader);
          result.readers.push(reader);
        }
      }
      results.push(result);
      console.log('PASS',label,ok?'admission and replay':'refusal and continuation');
    }
  });
}

// Check the PWA's insertion and focus rules separately from data admission.
export function authorTransferOrder(web,desktop){
  return withTransfers(web,desktop,async({id,writer,call,paste,apply,results})=>{
    const input=transferDestination(1,0),label=id+' '+writer+' order';
    await prepare(call,transferSeed(1,paste),paste);
    await destination(call,input,label);
    await apply(1);
    const {hash}=await importedState(call,input.root,1,writer,label);
    const expected={rows:[[hash,'Imported',null],[anchor,'Resident',null]],selected:[hash],depth:[1,0]};
    await checkDocument(call,expected,label+' new root first');
    await history(call,'undo');
    await checkDocument(call,{rows:[[anchor,'Resident',null]],selected:[anchor],depth:[0,1]},label+' undo');
    await history(call,'redo');
    await checkDocument(call,expected,label+' redo');
    results.push({id,writer});
    console.log('PASS',label);
  });
}
