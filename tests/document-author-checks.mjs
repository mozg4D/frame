// Helpers for synthetic author-document cases. Expectations always come from
// the input fixture. Only the two editors interpret their saved HASH files.
import assert from 'node:assert/strict';

export const guid=n=>n.toString(16).padStart(32,'0');
export const address=(owner,id)=>({kind:'record',owner,id});
export const stamp=({epoch,data})=>({epoch,revision:data.revision});
export const history=(call,action)=>call('edit.history',{action});

export async function replace(call,owner,records,expected){
  expected??=stamp(await call('authorData.get',{owner}));
  return call('authorData.replace',{owner,expected,records});
}

export async function save(call,options={}){
  const result=await call('scene.export',{format:'hash',includeData:true,...options});
  try{
    assert.ok(result.bytes>0);
    assert.equal(Buffer.from(result.base64,'base64').length,result.bytes);
    return {name:'author-document.hash',base64:result.base64};
  }finally{
    if(result.transfer)assert.ok((await call('scene.export.release',{id:result.transfer.id})).released);
  }
}

export async function checkDocument(call,{rows,selected=[],primary=selected[0]??null,depth},label){
  const {objects,selection}=await call('scene.inspect');
  const {undoDepth,redoDepth}=await history(call,'status');
  assert.deepEqual(objects.map(o=>[o.hash,o.name,o.parent]),rows,label+' ordered owners');
  assert.deepEqual(selection.objects,selected,label+' selection');
  assert.equal(selection.primary,primary,label+' focus');
  assert.deepEqual([undoDepth,redoDepth],depth,label+' history');
}

// The contract describes retired IDs as a set. Sort copies and require every
// element, including multiplicity. Keep record and reference order observable.
export async function checkAuthor(call,owner,{revision,records,retired=[],statuses},label){
  const {data,epoch,references,runtime,owner:actual}=await call('authorData.inspect',{owner});
  assert.equal(actual,owner,label+' namespace');
  assert.equal(runtime,'managed',label+' runtime');
  assert.ok(typeof epoch==='string'&&epoch.length,label+' epoch');
  assert.deepEqual({...data,retired:[...data.retired??[]].sort()},
    {version:1,revision,records,retired:[...retired].sort()},label+' envelope');
  let i=0;
  const expected=records.flatMap(r=>r.refs.map((ref,index)=>({
    record:r.id,index,ref,status:statuses?statuses[i++]:'available'
  })));
  if(statuses)assert.equal(i,statuses.length);
  assert.deepEqual(references,expected,label+' references');
  return {epoch,revision};
}

export async function conflict(action){
  // A page.evaluate error can lose its custom properties across the transport.
  await assert.rejects(action,e=>e.code?e.code==='CONFLICT':/Author data changed|identity was retired/i.test(e.message));
}
