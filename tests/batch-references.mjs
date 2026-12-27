// Use the same call/raw adapters as command-contract.mjs. A preflight
// rejection is a failed call, a failed step is part of a batch receipt.
import assert from 'node:assert/strict';
import {pathToFileURL} from 'node:url';

const ref = $ref=>({$ref});
const get = {name:'authorData.get',args:{owner:'scene'},as:'before'};
const schema = (id,definition)=>({id:id.repeat(32),name:'Schema',kind:'schema',revision:0,refs:[],
  payload:{format:'json-schema',definition}});
const records = [
  schema('1',ref('#/$defs/item')),
  schema('2',{$ref:'#/$defs/item',$defs:{item:{anyOf:[ref('before.epoch'),ref('missing..path')]}}}),
  schema('3',{properties:{$ref:{type:'string'}},examples:[{$ref:42,sibling:true}]})
];
const expected = ({epoch,data})=>({epoch,revision:data.revision});
const replace = {name:'authorData.replace',args:{
  owner:ref('before.owner'),expected:{epoch:ref('0.epoch'),revision:ref('before.data.revision')},records
}};

// Every statically bad step must prevent the prefix edit, even with continuation.
export const invalidBatchInputs = [
  ['scene.create',{},'arguments.type is required'],
  ['scene.create',{type:'group',params:[]},'arguments.params must be object'],
  ['scene.create',{type:'group',params:'{}'},'arguments.params must be object'],
  ['scene.create',{type:'group',parent:null},'arguments.parent must be string'],
  ['scene.create',{type:'group',inputs:[0]},'arguments.inputs[0] must be string'],
  ['scene.create',{type:'group',inputs:Array(129).fill('X')},'arguments.inputs has invalid length'],
  ['scene.update',{id:23,params:null},'arguments.id must be string'],
  ['scene.update',{id:'missing',name:12},'arguments.name must be string'],
  ['scene.update',{id:ref('made.hash'),params:'{}'},'arguments.params must be object'],
  ['fields.write',{},'arguments.writes is required'],
  ['fields.write',{writes:'[]'},'arguments.writes must be array'],
  ['fields.write',{writes:[]},'arguments.writes has invalid length'],
  ['fields.write',{writes:[{owner:'a',field:'name',revision:0,epoch:'e'}]},'arguments.writes[0].value is required'],
  ['fields.write',{name:'tag',writes:[]},'Unknown arguments.name'],
  ['fields.read',{owner:'a'},'arguments.field is required'],
  ['fields.read',{name:'tag',owner:'a',field:'name'},'Unknown arguments.name'],
  ['fields.read',{owner:'a',field:'x'.repeat(129)},'arguments.field is too long'],
  ['fields.readBatch',{reads:[{}]},'arguments.reads[0].owner is required'],
  ['fields.readBatch',{reads:'[]'},'arguments.reads must be array'],
  ['fields.list',{},'arguments.owner is required'],
  ['fields.list',{owner:'a',entity:'b'},'Unknown arguments.entity'],
  ['authorData.replace',{owner:'scene',records:[]},'arguments.expected is required'],
  ['authorData.replace',{owner:'scene',id:'stale',payload:'text'},'arguments.expected is required'],
  ['authorData.replace',{owner:'scene',expected:{epoch:'x',revision:0},records:'[]'},'arguments.records must be array'],
  ...[1.5,-1,Number.MAX_SAFE_INTEGER].map(revision=>['authorData.replace',
    {owner:'scene',expected:{epoch:'x',revision},records:[]},
    'arguments.expected.revision '+(revision===1.5?'must be integer':'is out of range')]),
  ['authorData.get',{owner:'x'.repeat(33)},'arguments.owner is too long'],
  ['authorData.inspect',{owner:'😀'.repeat(17)},'arguments.owner is too long']
];
// Native direct fields.list({}) still enumerates legacy named fields.
export const invalidDirectInputs=invalidBatchInputs.filter(([name,args])=>
  !(name==='fields.list' && !('owner' in args)) && !args.id?.$ref);
export const make={name:'scene.create',args:{type:'group',name:'Temporary'},as:'made'};

// A malformed argument is reported before the protocol checks (aliases,
// paths and atomic eligibility), even when it belongs to a later step.
const fieldFor=owner=>({name:'fields.read',args:{owner,field:'name'}});
const badField=fieldFor(1), forward=fieldFor(ref('unknown'));
export const conflictingInputs=[
  [{commands:[make,make,badField]},'arguments.owner must be string'],
  [{commands:[make,forward,badField]},'arguments.owner must be string'],
  [{commands:[{name:'fields.read',args:{owner:ref('none')}}]},'arguments.field is required'],
  [{commands:[fieldFor(ref('owner..name')),fieldFor(ref(1))]},'Malformed batch reference'],
  [{commands:[badField],atomic:true},'arguments.owner must be string'],
  [{commands:[fieldFor(ref(1))],atomic:true},'Malformed batch reference'],
  [{commands:[{name:''}]},'unknown tool: '],
  [{commands:[make,make]},'Invalid or duplicate batch result name'],
  [{commands:[make,forward]},'Invalid or forward batch reference'],
  [{commands:[fieldFor('x')],atomic:true},'Command is not allowed inside an atomic batch']
];

export async function batchData(call,raw,owner) {
  const state = ()=>call(get.name,get.args);
  const batch = (commands,options={})=>raw('api.batch',{commands,...options});
  const direct = await call(replace.name,{owner:'scene',expected:expected(await state()),records});
  assert.deepEqual(direct.data.records, records);
  // Grow the reply before borrowing a whole record array from the first
  // result. Its literal schema references remain data on the second use.
  const repeat = await batch([get,{name:get.name,args:{owner:ref('0.owner')}},
    {...replace,args:{...replace.args,records:ref('before.data.records')}}]);
  assert.equal(repeat.completed,3,JSON.stringify(repeat));
  assert.deepEqual(repeat.results.slice(1).map(row=>row.result),[direct,direct]);
  // Small projections can be bound together. Their type checks and any
  // missing paths still belong to the step that consumes them.
  const projected = await batch([get,...['0.owner','before.data.revision','0.missing','before.owner'].map(
    path=>({name:get.name,args:{owner:ref(path)}}))],{continueOnError:true});
  assert.deepEqual(projected.results.map(r=>r.ok),[true,true,false,false,true]);
  assert.deepEqual(projected.results[2].error,{code:'INVALID_ARGUMENT',message:'arguments.owner must be string'});
  assert.deepEqual(projected.results[3].error,{code:'INVALID_ARGUMENT',message:'Unknown batch result path: 0.missing'});
  assert.deepEqual(projected.results[4].result,direct);
  assert.deepEqual(await state(),direct);

  const read = {name:'fields.read',args:{owner,field:'name'},as:'field'};
  const write = {name:'fields.write',args:{writes:[{owner,field:'name',value:ref('saved.data.records.1.name'),
    epoch:ref('field.epoch'),revision:ref('field.revision')}]}};
  const updated = structuredClone(records);
  updated[1].name='From batch';
  updated[1].revision++;
  // Reuse a payload by reference, but never reinterpret the returned tree.
  updated[0].payload=ref('before.data.records.0.payload');
  const save={...replace,as:'saved',args:{...replace.args,records:updated}};
  const initial = await call(read.name,read.args);
  for (const owner of [ref('later.owner'),ref('0..owner'),ref('before.'),ref('01.owner'),
                        {$ref:'before.owner',extra:true},{$ref:1}]) {
    const reject=await batch([get,save,{...get,as:'bad',args:{owner}}, {...get,as:'later'}]);
    assert.equal(reject.code,'INVALID_ARGUMENT',JSON.stringify(reject));
    assert.deepEqual(reject.results??[],[]);
    assert.deepEqual(await state(),direct);
  }
  const mixed = await batch([get,save,read,write]);
  assert.equal(mixed.completed,4,JSON.stringify(mixed));
  const stored=await state();
  updated[0].payload=records[0].payload;
  assert.deepEqual(stored.data.records,updated);
  assert.equal(stored.data.revision,direct.data.revision+1);
  assert.equal(mixed.results[3].result[0].value,'From batch');
  assert.equal((await call(read.name,read.args)).value,'From batch');
  assert.notEqual(initial.value,'From batch');

  const bad={name:get.name,args:{owner:ref('before.missing')},as:'bad'};
  const failed={name:get.name,args:{owner:ref('bad.owner')}};
  for (const keep of [false,true]) {
    const receipt=await batch([get,bad,failed,read],{continueOnError:keep});
    assert.equal(receipt.ok,false);
    assert.equal(receipt.completed,keep?2:1);
    assert.equal(receipt.results.length,keep?4:2);
    assert.deepEqual(receipt.results[1].error,{code:'INVALID_ARGUMENT',message:'Unknown batch result path: before.missing'});
    if (keep) assert.deepEqual(receipt.results[2].error,{code:'INVALID_ARGUMENT',message:'Unknown batch result: bad'});
  }
  for(const path of ['before.data.records.length','before.owner.0','before.data.records.00.name']) {
    const receipt=await batch([get,{...bad,args:{owner:ref(path)}}]);
    assert.deepEqual(receipt.results[1].error,{code:'INVALID_ARGUMENT',message:'Unknown batch result path: '+path});
  }
  assert.deepEqual(await state(),stored);
}

// Replacing the document invalidates the old epoch even when both envelopes
// have revision zero. Only a new read may supply the subsequent CAS.
export async function batchReplacement(call) {
  await call('scene.new');
  const session=(await call('collab.join',{name:'Batch replacement'})).participant.id;
  try {
    const {stream,cursor:after}=await call('collab.events');
    const fresh={...replace,args:{...replace.args,
      expected:{epoch:ref('fresh.epoch'),revision:ref('fresh.data.revision')}}};
    const run=()=>call('collab.run',{session,requestId:'replacement',name:'api.batch',args:{
      continueOnError:true,commands:[get,{name:'scene.new'},replace,{...get,as:'fresh'},fresh]
    }});
    const receipt=await run();
    assert.equal(receipt.state,'complete',JSON.stringify(receipt));
    assert.notEqual(receipt.document,receipt.finalDocument);
    const {ok,completed,results}=receipt.result;
    assert.deepEqual([ok,completed,results.map(s=>s.ok)],[false,4,[true,true,false,true,true]]);
    assert.equal(results[2].error.code,'CONFLICT');
    const old=results[0].result,current=results[3].result,saved=results[4].result;
    assert.notEqual(old.epoch,current.epoch);
    assert.deepEqual([old.data.revision,current.data.revision,saved.data.revision],[0,0,1]);
    assert.deepEqual(saved.data.records,records);
    assert.deepEqual((await run()).result,receipt.result);
    assert.deepEqual(await call(get.name,get.args),saved);
    const events=(await call('collab.events',{stream,after})).events;
    assert.equal(events.filter(e=>e.type==='document.changed').length,1);
    assert.equal(events.filter(e=>e.type==='request.complete' && e.session===session).length,1);
  } finally { await call('collab.leave',{session}); }
}

// The Web FIFO can synchronously receive collab.leave between steps. The
// completed edit survives, but even continueOnError cannot run another step.
export async function batchCancellation(call,arm) {
  await call('scene.new');
  const session=(await call('collab.join',{name:'Batch cancellation'})).participant.id;
  const disarm=await arm(session);
  const run=()=>call('collab.run',{session,requestId:'cancel',name:'api.batch',args:{
    continueOnError:true,commands:[get,replace,{name:'scene.new'},{...get,as:'late'}]
  }});
  let left;
  try {
    let receipt;
    try {
      receipt=await run();
    } finally { left=await disarm(); }
    assert.equal(left?.left,true);
    assert.equal(receipt.state,'complete');
    const {ok,completed,results}=receipt.result;
    assert.deepEqual([ok,completed,results.map(s=>s.ok)],[false,2,[true,true,false,false]]);
    assert.deepEqual(results.slice(2).map(s=>s.error.code),['SESSION_EXPIRED','SESSION_EXPIRED']);
    const {cursor}=await call('collab.events');
    await assert.rejects(run(),{code:'SESSION_EXPIRED'});
    assert.equal((await call('collab.events')).cursor,cursor);
    assert.deepEqual(await call(get.name,get.args),results[1].result);
    assert.deepEqual(results[1].result.data.records,records);
  } finally {
    if(!left) await call('collab.leave',{session});
  }
}

// A session-local ID is a string usable both as a scene owner and as data.
// The desktop transport's numeric entity handle is outside the public result.
export async function batchOwnerPaths(call) {
  await call('scene.new');
  const paths=['made.hash','made.id','made.entity','snap.objects.0.id','snap.objects.0.hash'];
  const result=await call('api.batch',{continueOnError:true,commands:[
    make,{name:'scene.inspect',as:'snap'},
    ...paths.map((path,i)=>({name:'scene.update',args:{id:ref(path),name:i===4?ref('made.id'):'Bound'+i}}))
  ]});
  const [made,snap,...rows]=result.results;
  assert.equal(typeof made.result.id,'string');
  assert.equal(snap.result.objects[0].id,made.result.id);
  assert.deepEqual(rows.map(r=>r.ok),[true,true,false,true,true]);
  assert.equal(result.completed,6);
  assert.deepEqual(rows[2].error,{code:'INVALID_ARGUMENT',message:'Unknown batch result path: made.entity'});
  for(const {ok,result:owner} of rows)if(ok)assert.equal(owner.hash,made.result.hash);
  assert.equal(rows.at(-1).result.name,made.result.id);
}

// A successful update returns the current object descriptor even for a
// non-branch owner. A later change must not mutate the earlier step result.
export async function batchObjectResults(call,raw) {
  await call('scene.new');
  const cube=await call('scene.create',{type:'cube',name:'Before'});
  const rename={name:'scene.update',args:{id:cube.hash,name:'After'},as:'updated'};
  const read={name:'fields.read',args:{owner:ref('updated.hash'),field:'name'}};
  const receipt=await raw('api.batch',{commands:[rename,read,
    {name:'scene.update',args:{id:ref('0.hash'),name:'Final'}}]});
  assert.equal(receipt.completed,3,JSON.stringify(receipt));
  const [first,field,last]=receipt.results.map(s=>s.result);
  assert.deepEqual([first.hash,first.name,field.value,last.hash,last.name],
                   [cube.hash,'After','After',cube.hash,'Final']);
  const direct=await call('scene.update',{id:cube.hash,name:'Direct'});
  assert.deepEqual([direct.hash,direct.name],[cube.hash,'Direct']);
}

export async function batchReferences(host,call,raw) {
  const batch=(commands,options={})=>raw('api.batch',{commands,...options});
  const edit=action=>call('edit.history',{action});
  const snapshot=async()=>{
    const {objects,selection}=await call('scene.inspect');
    const {undoDepth,redoDepth}=await edit('status');
    return {objects:objects.map(o=>[o.hash,o.name,o.parent]),selection,undoDepth,redoDepth};
  };
  await call('scene.new');
  const {hash}=await call('scene.create',{type:'group',name:'Initial'});
  await edit('clear');
  await batchData(call,raw,hash);
  assert.equal((await snapshot()).undoDepth,3); // direct, changed record, name
  const after=await snapshot();
  await edit('undo');
  const before=await snapshot();
  assert.equal(before.objects[0][1],'Initial');
  assert.equal(before.redoDepth,1);
  for(const [name,args,message] of invalidDirectInputs){
    const direct=await raw(name,args).catch(({code,message})=>({code,message}));
    assert.deepEqual([direct.code,direct.message],['INVALID_ARGUMENT',message],host+' direct '+name);
    assert.deepEqual(await snapshot(),before);
  }
  for(const [name,args,message] of invalidBatchInputs){
    const refused=await batch([make,{name,args}],{continueOnError:true});
    assert.deepEqual([refused.code,refused.message,refused.results??[]],['INVALID_ARGUMENT',message,[]],host+' '+name);
    assert.deepEqual(await snapshot(),before);
  }
  for(const [args,message] of conflictingInputs) {
    const refused=await raw('api.batch',args);
    assert.deepEqual([refused.code,refused.message,refused.results??[]],['INVALID_ARGUMENT',message,[]]);
    assert.deepEqual(await snapshot(),before);
  }
  // Owner lookup belongs to the step, after resolving its arguments. It
  // follows the command's order even when JSON keys arrive in reverse order.
  const missing='f'.repeat(32),other='e'.repeat(32);
  for(const [name,args,key] of [
    ['scene.update',{id:'',name:'Missing'},''],
    ['scene.update',{parent:other,id:missing},missing],
    ['scene.update',{id:hash,parent:missing},missing],
    ['scene.create',{type:'group',parent:missing},missing],
    ['scene.create',{type:'symmetry',inputs:[hash,missing]},missing],
    ['scene.create',{type:'symmetry',inputs:[missing],parent:other},other],
    ['scene.create',{type:'symmetry',inputs:['']},'']
  ]) {
    const expected={code:'NOT_FOUND',message:'Object not found: '+key};
    const direct=await raw(name,args).catch(({code,message})=>({code,message}));
    assert.deepEqual({code:direct.code,message:direct.message},expected);
    const receipt=await batch([make,{name,args}],{atomic:true});
    assert.deepEqual([receipt.rolledBack,receipt.completed,receipt.failedIndex],[true,0,1]);
    assert.deepEqual(receipt.results[1].error,expected);
    assert.deepEqual(await snapshot(),before);
  }
  // A bad *resolved* value is a runtime failure, not a preflight refusal.
  const dynamic={name:'scene.update',args:{id:ref('made.hash'),params:ref('made.hash')}};
  const resolved=await batch([make,dynamic],{atomic:true});
  assert.deepEqual([resolved.rolledBack,resolved.completed,resolved.failedIndex],[true,0,1]);
  assert.deepEqual(resolved.results[1].error,{code:'INVALID_ARGUMENT',message:'arguments.params must be object'});
  assert.deepEqual(await snapshot(),before);
  const child={name:'scene.create',args:{type:'group',name:'Child',parent:ref('made.hash')}};
  const reject=await batch([make,get,replace],{atomic:true});
  assert.equal(reject.code,'INVALID_ARGUMENT');
  assert.deepEqual(await snapshot(),before);
  const invalid={name:'scene.ungroup',args:{ids:[ref('made.missing')]}};
  const rollback=await batch([make,child,invalid],{atomic:true});
  assert.deepEqual([rollback.ok,rollback.completed,rollback.rolledBack,rollback.failedIndex],[false,0,true,2]);
  assert.equal(rollback.results[2].error.code,'INVALID_ARGUMENT');
  assert.deepEqual(await snapshot(),before);
  await edit('redo');
  assert.deepEqual(await snapshot(),after);
  const success=await batch([make,child],{atomic:true});
  assert.equal(success.completed,2);
  const created=await snapshot();
  assert.equal(created.undoDepth,after.undoDepth+1);
  await edit('undo');
  assert.deepEqual(await snapshot(),{...after,redoDepth:1});
  await edit('redo');
  assert.deepEqual(await snapshot(),created);
  await edit('undo');
  const skip=alias=>({name:'scene.update',args:{id:ref(alias+'.hash'),name:'Never'}});
  const partial=await batch([make,{...invalid,as:'failed'},skip('failed'),skip('1'),child],{continueOnError:true});
  assert.deepEqual(partial.results.map(r=>r.ok),[true,false,false,false,true]);
  assert.deepEqual(partial.results.slice(2,4).map(r=>r.error.message),
    ['Unknown batch result: failed','Unknown batch result: 1']);
  assert.equal(partial.completed,2);
  assert.equal((await snapshot()).undoDepth,after.undoDepth+2);
  await edit('undo');
  await edit('undo');
  assert.deepEqual(await snapshot(),{...after,redoDepth:2});
  await batchOwnerPaths(call);
  for(const key of ['id','hash']){
    await call('scene.new');
    const stale=ref('made.'+key);
    const batchResult=await batch([make,
      {name:'scene.create',args:{type:'group',name:stale}},
      {name:'scene.delete',args:{ids:[ref('made.hash')]}},
      {name:'scene.update',args:{id:stale,name:'Wrong owner'}}
    ]);
    const [old,shadow]=batchResult.results.map(r=>r.result);
    const id=old[key], expected={code:'NOT_FOUND',message:'Object not found: '+id};
    assert.equal(batchResult.completed,3);
    assert.deepEqual(batchResult.results[3].error,expected);
    await call('scene.update',{id:shadow.hash,name:'Pending'});
    await edit('undo');
    const held=await snapshot();
    assert.deepEqual(held.objects,[[shadow.hash,id,null]]);
    assert.equal(held.redoDepth,1);
    await assert.rejects(()=>call('scene.update',{id,name:'Wrong owner'}),expected);
    assert.deepEqual(await snapshot(),held);
    await edit('redo');
    assert.deepEqual((await snapshot()).objects,[[shadow.hash,'Pending',null]]);
  }
  await batchObjectResults(call,raw);
  await batchReplacement(call);
  console.log('PASS',host,'G20-01 WG20-01 schema data, mixed CAS, partial execution, rollback and replay');
}

// Standalone focused run for a matching pair. Never attach to a live editor.
if (process.argv[1] && import.meta.url===pathToFileURL(process.argv[1]).href) {
  assert.ok(process.argv.includes('--headless'),'Use --headless with an isolated, rebuilt pair');
  const {launch,ready}=await import('../tools/browser.mjs');
  const {desktopHost}=await import('./ungroup-baseline-hosts.mjs');
  const {repoRoot}=await import('./native-test-harness.mjs');
  const browser=await launch({headless:true});
  let native;
  try {
    const {page}=browser;
    await ready(page);
    const adapter=await page.evaluate(()=>{
      const a=frameEngine.renderer.device.adapterInfo;
      return {vendor:a.vendor,description:a.description,fallback:a.isFallbackAdapter,dpr:devicePixelRatio};
    });
    assert.ok(adapter.vendor && !adapter.fallback && adapter.dpr===1 && !/software|swiftshader|llvmpipe/i.test(JSON.stringify(adapter)));
    native=await desktopHost(repoRoot);
    const web=async(name,args={})=>{
      const reply=await page.evaluate(async ([n,a])=>{
        try {return {value:await frameAI.call(n,a)};}
        catch({code,message}) {return {error:{code,message}};}
      },[name,args]);
      if(reply.error)throw Object.assign(Error(reply.error.message),reply.error);
      return reply.value;
    };
    const raw=(name,args)=>web(name,args).catch(({code,message})=>({ok:false,code,message}));
    const id=(await web('diagnostics.frame')).coreSourceId;
    assert.ok(id);
    assert.equal((await native.call('diagnostics.frame')).coreSourceId,id);
    console.log(id,adapter,native.adapter);
    await batchReferences('PWA',web,raw);
    await batchCancellation(web,async session=>{
      const handle=await page.evaluateHandle(session=>{
        let left;
        const cancel=({detail:{name,state}})=>{
          if(name==='authorData.replace' && state==='complete' && !left)
            left=frameAI.call('collab.leave',{session});
        };
        addEventListener('frame-ai-call',cancel);
        return ()=>{removeEventListener('frame-ai-call',cancel);return left;};
      },session);
      return async()=>{
        try {return await handle.evaluate(f=>f());}
        finally {await handle.dispose();}
      };
    });
    await batchReferences('EXE',native.call,native.call);
    const {authorBatchInterchange,authorBatchMerge}=await import('./document-batch-merge.mjs');
    for(const run of [authorBatchInterchange,authorBatchMerge])assert.equal((await run(web,native.call)).length,4);
  } finally {
    try {await native?.close();} finally {await browser.close();}
  }
}
