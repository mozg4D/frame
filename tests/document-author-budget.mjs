// G21-01. The old value is much larger than its replacement. Adding one ID
// must still leave a valid inverse when that ID becomes a reservation.
import assert from 'node:assert/strict';
import {checkAuthor,checkDocument,conflict,guid,history,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,retiredIds,sourceRecord} from './document-author-fixtures.mjs';

export const budgetCases=[
  {id:'G21-01-index',retired:0,offset:-2},
  {id:'G21-01-text',retired:10,offset:0},
  {id:'G21-01-text-over',retired:10,offset:1},
  {id:'G21-01-wire',wire:true,retired:127,offset:0},
  {id:'G21-01-wire-over',wire:true,retired:127,offset:1},
  {id:'G21-01-items',items:true,offset:0},
  {id:'G21-01-items-over',items:true,offset:1}
];

export function budgetInput({wire,items,retired,offset}){
  const fresh=sourceRecord(9003);
  if(items){
    // Fourteen values outside the numeric array entries. The first retired
    // ID contributes two more values on Undo, the array and the ID itself.
    const make=(length,revision)=>({id:guid(9001),revision,name:'Items',kind:'opaque',refs:[],
      payload:{format:'frame.test',version:1,data:Array(length).fill(0)}});
    const old=make(99984+offset,0),small=make(1,1);
    return {
      original:envelope(7,[old]),inverse:envelope(7,[old],[fresh.id]),
      edited:envelope(8,[small]),added:envelope(8,[small,fresh]),allowed:offset===0
    };
  }
  // Text counts object keys and string values only. The two empty source
  // records plus envelope and one retired ID use 249 UTF-16 code units.
  // The index case also fits if the array indices were counted initially,
  // but its inverse would exceed the limit by one under that old rule.
  const first=wire?'字'.repeat(698284):'x'.repeat(1048576);
  // Encoded fixture with 128 reservations has 4597 bytes outside the two
  // strings. Retiring ID 128 adds 34 bytes plus a byte for the array length.
  const second=wire?'語'.repeat(698285)+'z'.repeat(offset):
    'y'.repeat(1048576-249-32*retired+offset);
  const old=[sourceRecord(9001,[],first),sourceRecord(9002,[],second)];
  const ids=retiredIds(retired);
  const small=old.map((r,i)=>({...sourceRecord(9001+i),revision:1}));
  return {
    original:envelope(7,old,ids),inverse:envelope(7,old,[...ids,fresh.id]),
    edited:envelope(8,small,ids),added:envelope(8,[...small,fresh],ids),
    allowed:offset<=0
  };
}

const anchor=guid(9999);
async function check(call,data,name,depth,label,opened=false){
  await checkDocument(call,{rows:[[anchor,name,null]],selected:opened?[]:[anchor],depth},label);
  return checkAuthor(call,'scene',data,label);
}

async function exercise(call,{original,inverse,added,allowed},label){
  await call('scene.open',await authorFile({root:original,groups:[{hash:anchor,name:'Before'}]}));
  await call('scene.select',{ids:[anchor]});
  await call('scene.update',{id:anchor,name:'Pending'});
  await history(call,'undo');
  const pending=await check(call,original,'Before',[0,1],label+' pending');
  const action=()=>replace(call,'scene',added.records,pending);
  if(allowed){
    await action();
    await check(call,added,'Before',[1,0],label+' admitted');
    await history(call,'undo');
    const token=await check(call,inverse,'Before',[0,1],label+' inverse');
    await conflict(()=>replace(call,'scene',added.records,token));
    assert.deepEqual(await check(call,inverse,'Before',[0,1],label+' reserved'),token);
  }else{
    await assert.rejects(action,e=>e.code?e.code==='LIMIT_EXCEEDED':/author.*(?:limit|capacity)/i.test(e.message));
    assert.deepEqual(await check(call,original,'Before',[0,1],label+' refused'),pending);
  }
  const file=await save(call);
  await history(call,'redo');
  await check(call,allowed?added:original,allowed?'Before':'Pending',[1,0],label+' preserved Redo');
  await call('scene.update',{id:anchor,name:'Further'});
  await history(call,'undo');
  await check(call,allowed?added:original,allowed?'Before':'Pending',[1,1],label+' next Undo');
  return file;
}

export async function authorBudgetInterchange(web,desktop,cases=budgetCases){
  const hosts=[['Web',web],['EXE',desktop]],results=[];
  for(const fixture of cases)for(const [writer,from] of hosts){
    const {id}=fixture,input=budgetInput(fixture);
    console.log('START',id,writer);
    const file=await exercise(from,input,id+' '+writer);
    const expected=input.allowed?input.inverse:input.original;
    const edited=envelope(8,input.edited.records,expected.retired);
    for(const [reader,to] of hosts){
      const label=id+' '+writer+' to '+reader;
      await to('scene.open',file);
      const token=await check(to,expected,'Before',[0,0],label+' reopen',true);
      await replace(to,'scene',edited.records,token);
      await check(to,edited,'Before',[1,0],label+' smaller',true);
      await history(to,'undo');
      await check(to,expected,'Before',[0,1],label+' restored',true);
      await history(to,'redo');
      await from('scene.open',await save(to));
      await check(from,edited,'Before',[0,0],label+' return',true);
      results.push({id,writer,reader});
      console.log('PASS',label,'inverse budget and continued edit');
    }
  }
  for(const [,call] of hosts)await call('scene.new');
  return results;
}
