// G11-01 / G11-06. Equal-size inputs can have very different wire sizes.
// Exercise both writers and each reader without sharing a value decoder.
import assert from 'node:assert/strict';
import {address,checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';

export const authorValueCases=[
  {id:'G11-01-distinct',item:i=>'A'.repeat(4093)+String(i).padStart(3,'0')},
  {id:'G11-01-repeat',item:()=>'A'.repeat(4093)+'000'},
  {id:'G11-01-empty',item:()=>''},
  {id:'G11-01-unicode',item:()=>'🔩'.repeat(256)},
  {id:'G11-01-nested',item:()=>({value:'A'.repeat(512)})},
  // 4,186,112 bytes of UTF-16 values. Leave room for keys and envelope text.
  {id:'G11-06-near-limit',item:()=>'A'.repeat(8176),object:true}
];

export function valueRecord(fixture,refs=[]){
  return {id:guid(1),revision:0,name:'Probe',kind:'opaque',refs,
    payload:{format:'frame.test',version:1,data:Array.from({length:256},(_,i)=>fixture.item(i))}};
}

export function editValue(record){
  const data=record.payload.data.slice();
  data[128]='Changed 🔩';
  return {...record,revision:1,payload:{...record.payload,data}};
}

async function source(call,fixture,label){
  await call('scene.new');
  const {hash}=await call('scene.create',{type:'group',name:'Anchor'});
  const owner=fixture.object?hash:'scene',other=fixture.object?'scene':hash;
  // Same local ID in different namespaces. Each record points at the other.
  const record=valueRecord(fixture,[address(other,guid(1))]);
  const peer={id:guid(1),revision:0,name:'Link',kind:'source',refs:[address(owner,record.id)],
    payload:{language:'text',text:'inert'}};
  await replace(call,other,[peer]);
  const rows=[[hash,'Anchor',null]];
  try{
    await replace(call,owner,[record]);
  }catch(e){
    await checkDocument(call,{rows,depth:[2,0],selected:[hash]},label+' failed write');
    await checkAuthor(call,owner,{revision:0,records:[]},label+' failed write');
    await checkAuthor(call,other,{revision:1,records:[peer],statuses:['missing-record']},label+' failed write');
    throw e;
  }
  const check=async(target,value,depth,selected,step)=>{
    await checkDocument(target,{rows,depth,selected},step);
    await checkAuthor(target,other,{revision:1,records:[peer]},step+' peer');
    return checkAuthor(target,owner,{revision:value.revision+1,records:[value]},step);
  };
  await check(call,record,[3,0],[hash],label+' before save');
  const file=await save(call);
  await check(call,record,[3,0],[hash],label+' after save');
  return {file,owner,hash,record,check};
}

async function reopen(from,to,{file,owner,hash,record,check},label){
  await to('scene.open',file);
  const initial=await check(to,record,[0,0],[],label+' reopen');
  await to('scene.select',{ids:[hash]});
  const edited=editValue(record);
  await replace(to,owner,[edited],initial);
  await check(to,edited,[1,0],[hash],label+' edit');
  await history(to,'undo');
  const pending=await check(to,record,[0,1],[hash],label+' undo');
  assert.notEqual(pending.epoch,initial.epoch,label+' ABA fence');
  await conflict(()=>replace(to,owner,[edited],initial));
  assert.deepEqual(await check(to,record,[0,1],[hash],label+' stale edit'),pending);
  await replace(to,owner,[record],pending);
  assert.deepEqual(await check(to,record,[0,1],[hash],label+' no-op'),pending);
  await history(to,'redo');
  await check(to,edited,[1,0],[hash],label+' redo');
  const second=await save(to);
  await check(to,edited,[1,0],[hash],label+' second save');
  await from('scene.open',second);
  await check(from,edited,[0,0],[],label+' return');
}

// Called with throwing Frame API adapters from the isolated pair harness.
// Save once per writer so self and cross reads consume exactly the same bytes.
export async function authorValueInterchange(web,desktop,cases=authorValueCases){
  const hosts=[['Web',web],['EXE',desktop]],results=[];
  for(const fixture of cases)for(const [writer,from] of hosts){
    const sourceLabel=fixture.id+' '+writer;
    console.log('START',sourceLabel);
    const input=await source(from,fixture,sourceLabel);
    for(const [reader,to] of hosts){
      const label=sourceLabel+' to '+reader;
      await reopen(from,to,input,label);
      results.push({id:fixture.id,writer,reader,bytes:Buffer.from(input.file.base64,'base64').length});
      console.log('PASS',label,'edit, Undo, stale CAS, no-op, Redo and return save');
    }
  }
  for(const [,call] of hosts)await call('scene.new');
  return results;
}
