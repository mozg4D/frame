// G10-05 / G6-07. Run without arguments for the CPU reader, or --headless for both live hosts.
import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';
import {resolve} from 'node:path';
import {H} from './hash-codec-fixture.mjs';

const object = '1'.repeat(32), id = 'a'.repeat(32), retired = 'd'.repeat(32);
const root = {
  version:1, revision:7, retired:[retired],
  records:[
    {id, name:'Root', revision:1, kind:'opaque', refs:[],
      payload:{format:'frame.test',version:3,data:{text:'α 🎈',items:[false,2,null]}}},
    {id:'b'.repeat(32), name:'Inert', revision:2, kind:'source',
      refs:[{kind:'object',owner:object}], payload:{language:'text',text:'  keep\n'}}
  ]
};
const local = {version:1,revision:4,records:[
  {id,name:'Local',revision:3,kind:'opaque',refs:[{kind:'record',owner:'scene',id}],
    payload:{format:'frame.test',version:1,data:'unchanged'}}
]};
function expandingMap() {
  // Distinct strings exclude the repeated-string codec case G11. Keep IDs
  // canonical so the ordinary WASM validator can check the expanded size.
  const large = char => ({kind:'opaque',format:'text',data:char.repeat(1048576-91)});
  return {records:{[id]:large('x'),['b'.repeat(32)]:large('y')}};
}
const invalid = {
  'version': x => {x.version = 2;},
  'missing-revision': x => {delete x.revision;},
  'missing-records': x => {delete x.records;},
  'missing-name': x => {delete x.records[0].name;},
  'missing-data': x => {delete x.records[0].payload.data;},
  'invalid-reference': x => {x.records[0].refs = [{kind:'object',owner:'scene'}];},
  'duplicate-record': x => {x.records.push({...x.records[0],name:'overwrite'});},
  'active-retired': x => {x.retired = [id];},
  'duplicate-retired': x => {x.retired = [retired,retired];},
};
export async function fixture(sceneData, objectData, owners = [object]) {
  const {K,T,address} = H;
  const rows = [
    [K.version,T.uint32,new Uint32Array([1])], [K.all,T.ids,owners],
    [K.parameters,T.value,{version:1,frame:0,total:120,materials:[],authorData:sceneData}]
  ];
  for (const owner of new Set(owners)) rows.push(
    [address(owner,'type'),T.bytes,new Uint8Array([0])], [address(owner,'name'),T.text,'Fixture'],
    [address(owner,'parameters'),T.value,{version:1,tags:[],animation:[],authorData:objectData}]
  );
  return new Blob(await Promise.all(rows.map(async ([id,type,value]) => (await H.pack({id,type,value})).blob)));
}

const ownerSet = count => Array.from({length:count},(_,i)=>(i+1).toString(16).padStart(32,'0'));
const oneRetired = {version:1,revision:1,records:[],retired:[retired]};
async function ledgerFixture(extra) {
  // IDs are unique within an owner and intentionally reused between owners.
  // A descending wire order exercises the largest out-of-order admission.
  const full = {...oneRetired,retired:ownerSet(4096).reverse()};
  return fixture(extra ? oneRetired : null,full,ownerSet(16));
}
async function* negativeCases() {
  for (const [label,mutate] of Object.entries(invalid)) {
    for (const owner of ['scene','object']) {
      const [s,o] = structuredClone([root,local]);
      mutate(owner === 'scene' ? s : o);
      yield [owner+'/'+label,await fixture(s,o)];
    }
  }
}

async function cpuReader() {
  const {authorRuntime,fragment,frameWasm} = await import('./scene-data-runtime.mjs');
  const {FrameAuthorData} = authorRuntime();
  const decode = Function('FrameAuthorData','FrameHash','FramePlugins','nativeRecord','nativePlanningYield','decodeAppearancePlan',
    fragment('function frameValidateAuthoring(') + '\n' +
    fragment('    async function nativeDecodePlan(file){','    async function nativeDecodeMesh(file,o){') +
    ';return nativeDecodePlan;')(FrameAuthorData,H,{prepareAuthoring:async()=>{}},
      (id,type,value)=>({id,type,value}),()=>()=>null,async()=>({}));
  const valid = await decode(await fixture(root,local));
  assert.deepEqual(valid.records.get(H.K.parameters).value.authorData,root);
  assert.deepEqual(valid.objects[0].authoring.authorData,local);
  const duplicate = await fixture(root,local,[object,object]);
  for (let attempt = 0; attempt < 2; ++attempt) await assert.rejects(decode(duplicate),/Invalid HASH objects/);
  const empty = {version:1,revision:7,records:[]};
  const accepted = await decode(await fixture(empty,empty));
  assert.deepEqual(accepted.records.get(H.K.parameters).value.authorData,empty);
  assert.deepEqual(accepted.objects[0].authoring.authorData,empty);
  const legacy = expandingMap();
  const expanded = {version:1,revision:0,records:Object.entries(legacy.records).map(([key,r])=>({
    id:key,name:'',revision:0,kind:r.kind,refs:[],payload:{format:r.format,version:1,data:r.data}
  }))};
  const validateExpanded = () => frameWasm.authorValidate(3,H.values.encode(expanded));
  assert.match(validateExpanded(),/text limit/i);
  expanded.records[1].payload.data = expanded.records[1].payload.data.slice(16);
  assert.ok(!validateExpanded());
  const owners = ownerSet(4096).map(hash=>({hash,authoring:{authorData:oneRetired}}));
  FrameAuthorData.preflightDocument(owners,null);
  assert.throws(()=>FrameAuthorData.preflightDocument(owners,oneRetired),/reservation document limit/i);
  assert.equal((await decode(await ledgerFixture(false))).objects.length,16);
  await assert.rejects(decode(await ledgerFixture(true)),/reservation document limit/i);
  const refused = {};
  for await (const [label,blob] of negativeCases()) {
    await assert.rejects(decode(blob),e=>{
      refused[label] = e.message;
      return e.code === 'INVALID_ARGUMENT';
    },label);
  }
  console.log({host:'CPU web reader with shipped WASM',refused});
}

const base64 = async blob => Buffer.from(await blob.arrayBuffer()).toString('base64');
export async function runAuthorImport(api,{incoming,native=false}={}) {
  const call = (name,args={}) => api.call(name,args);
  const open = data => call('scene.open',{name:'author-import.hash',base64:data});
  const read = owner => call('authorData.get',{owner});
  const history = action => call('edit.history',{action});
  const check = async wanted => {
    assert.deepEqual((await read('scene')).data,wanted);
    assert.deepEqual((await read(object)).data,local);
  };
  const write = async data => {
    const {epoch,data:{revision}} = await read('scene');
    return call('authorData.replace',{owner:'scene',expected:{epoch,revision},records:data.records});
  };
  const original = await base64(await fixture(root,local));
  const edited = structuredClone(root);
  ++edited.revision;
  ++edited.records[0].revision;
  edited.records[0].name = 'Edited';
  const replay = async () => {
    await write(edited);
    await check(edited);
    await history('undo');
    await check(root);
  };
  await call('scene.new');
  await open(incoming || original);
  await check(root);
  await replay();
  const accepted = [],refused = {};
  for await (const [label,blob] of negativeCases()) {
    const before = await read('scene'), status = await history('status');
    const bytes = await base64(blob);
    let error;
    try { await open(bytes); } catch (e) { error = e; }
    if (!error) {
      accepted.push(label);
      await open(original);
      await replay();
      continue;
    }
    refused[label] = error.message;
    assert.ok(error.message,label);
    assert.deepEqual(await read('scene'),before,label);
    await check(root);
    const after = await history('status');
    assert.equal(after.undoDepth,status.undoDepth,label);
    assert.equal(after.redoDepth,status.redoDepth,label);
  }
  await write(root); // exact no-op must preserve the pending Redo
  await history('redo');
  await check(edited);
  await open(original);
  await check(root);
  await replay();
  const saved = (await call('scene.export',{includeData:true})).base64;
  assert.ok(saved);
  await call('scene.new');
  await open(saved);
  await check(root);
  if (native) {
    // The existing EXE also writes short IDs with raw opaque refs (BUG-P018).
    const legacy = structuredClone(root);
    legacy.records = [{...legacy.records[0],id:'ctrl-1',refs:[{id:'src-0'}]}];
    legacy.retired = ['rec-dead'];
    await open(await base64(await fixture(legacy,local)));
    await check(legacy);
  }
  return {saved,accepted,refused};
}

// Inspect records on the wire independently of authorData.get and the importer's defaults.
export async function readAuthorData(base64) {
  const blob = new Blob([Buffer.from(base64,'base64')]), index = await H.index(blob);
  const read = async key => index.has(key) ? H.read(blob,index.get(key)) : null;
  const data = new Map([['scene',(await read(H.K.parameters))?.authorData]]);
  for (const owner of await read(H.K.all)) {
    data.set(owner,(await read(H.address(owner,'parameters')))?.authorData);
  }
  return data;
}

export async function checkLocalized({base64,expected}) {
  const data = await readAuthorData(base64);
  const {occurrence,source,live,tomb,other,own,local,active,empty,witness} = expected;
  assert.deepEqual(data.get('scene'),local);
  assert.deepEqual(data.get(occurrence),own);
  assert.deepEqual(data.get(tomb),empty);
  assert.deepEqual(data.get(witness).records[0].refs,[{kind:'object',owner:occurrence}]);
  const owner = data.get(live), refs = owner.records[0].refs;
  const scoped = refs[1].owner;
  assert.notEqual(scoped,'scene');
  assert.deepEqual(data.get(other).records[0].refs,[refs[1]]);
  const content = structuredClone(active);
  content.records[0].refs = [{kind:'record',owner:live,id:source},
    {kind:'record',owner:scoped,id:refs[1].id},{kind:'object',owner:tomb}];
  if (Object.hasOwn(expected,'edited')) {
    // C1 persistEdit appends one record after reopening. Derive the whole
    // envelope independently so the edited snapshot cannot mask a bad remap.
    ++content.revision;
    content.records.push({id:'f'.repeat(32),revision:0,name:'after reopen',kind:'source',refs:[],
      payload:{language:'text',text:'after reopen'}});
    assert.deepEqual(expected.edited,content,'Unexpected change in the post-Redo snapshot');
  }
  assert.deepEqual(owner,content);
  assert.deepEqual(data.get(scoped).retired,active.retired);
  const dependency = data.get(scoped).records.find(row=>row.id===refs[1].id);
  assert.equal(dependency.payload.text,'part root');
  assert.deepEqual(dependency.refs,[{kind:'object',owner:live}]);
  const owners = [...data].filter(([,env])=>env).map(([owner])=>owner);
  assert.deepEqual(owners.sort(),['scene',occurrence,live,tomb,other,scoped,witness].sort());
  const blob = new Blob([Buffer.from(base64,'base64')]), index = await H.index(blob);
  const field = async (owner,key) => {
    const row = index.get(H.address(owner,key));
    return row && H.read(blob,row);
  };
  for (const [child,parent] of [[scoped,occurrence],[live,scoped],[tomb,live],[other,live]]) {
    assert.deepEqual(await field(child,'parent'),[parent]);
  }
  // This standalone fixture contains only groups and a cube. A surviving
  // SPL1 Instance (SplineShapeType 22) would still require a source.
  for (const owner of data.keys()) {
    if (owner === 'scene') continue;
    const params = await field(owner,'parameters');
    assert.equal(params?.fileMount,undefined);
    assert.equal(params?.fileSource,undefined);
    assert.notEqual((await field(owner,'spline'))?.[4],22);
  }
}

export async function checkSubset(api) {
  await api.call('scene.new',{});
  await api.call('scene.open',{name:'part.hash',base64:await base64(await fixture(root,local))});
  const save = async args => (await api.call('scene.export',{includeData:true,...args})).base64;
  const all = await readAuthorData(await save({}));
  assert.deepEqual(all.get('scene'),root);
  assert.deepEqual(all.get(object),local);
  const bytes = await save({ids:[object]}), part = await readAuthorData(bytes);
  const expected = {...root,records:[root.records[0]]};
  assert.deepEqual(part.get(object),local);
  assert.deepEqual(part.get('scene'),expected,'Subset keeps the reached root ID and its reservation set');
  await api.call('scene.open',{name:'part.hash',base64:bytes});
  assert.deepEqual((await api.call('authorData.get',{owner:'scene'})).data,expected);
  assert.deepEqual((await api.call('authorData.get',{owner:object})).data,local);
}

export async function checkAuthorIdentity(api) {
  const open = data => api.call('scene.open',{name:'identity.hash',base64:data});
  const get = async owner => (await api.call('authorData.get',{owner})).data;
  const save = async () => (await api.call('scene.export',{includeData:true})).base64;
  await api.call('scene.new',{});
  const reversed = {...root,records:[...root.records].reverse()};
  await open(await base64(await fixture(reversed,local)));
  const before = await get('scene'), duplicate = await base64(await fixture(root,local,[object,object]));
  let message;
  for (let attempt = 0; attempt < 2; ++attempt) {
    await assert.rejects(open(duplicate), error => {
      message ??= error.message;
      return !!message && message === error.message;
    });
    assert.deepEqual(await get('scene'),before);
    assert.deepEqual(await get(object),local);
  }
  const saved = await save(), decoded = (await readAuthorData(saved)).get('scene');
  await open(saved);
  const reopened = await get('scene');
  const order = data => data.records.map(r=>r.id);
  // Report the currently different order policies separately from lost content.
  console.log({input:order(reversed),read:order(before),saved:order(decoded),reopened:order(reopened)});
  for (const data of [before,decoded,reopened]) {
    assert.deepEqual({...data,records:[...data.records].sort((a,b)=>a.id.localeCompare(b.id))},root);
  }
  const emptyScene = {version:1,revision:7,records:[]}, emptyObject = {version:1,revision:4,records:[]};
  await open(await base64(await fixture(emptyScene,emptyObject)));
  const initial = [await get('scene'),await get(object)];
  const bytes = await save(), wire = await readAuthorData(bytes);
  await open(bytes);
  const result = {initial,wire:[wire.get('scene'),wire.get(object)],reopened:[await get('scene'),await get(object)]};
  const expected = [emptyScene,emptyObject];
  assert.deepEqual(result,{initial:expected,wire:expected,reopened:expected},'Empty records retain the authored revision');
}

export async function checkLegacy(api) {
  // This native map is the output shape of f39a200d. No version/revision was written.
  const value = {kind:'opaque',format:'text',data:'  kept α\n'};
  const map = {records:{'old-id':value}};
  const source = {records:{'old-id':{kind:'source',format:'text',source:' source\n'}}};
  const open = async (s,o) => api.call('scene.open',{name:'legacy.hash',base64:await base64(await fixture(s,o))});
  const get = owner => api.call('authorData.get',{owner});
  await api.call('scene.new',{});
  await open(map,source);
  const saved = (await api.call('scene.export',{includeData:true})).base64;
  const data = await readAuthorData(saved);
  const expected = {id:'old-id',name:'',refs:[],revision:0,kind:'opaque',
    payload:{format:'text',version:1,data:value.data}};
  assert.deepEqual(data.get('scene').records,[expected]);
  assert.deepEqual(data.get(object).records,[{...expected,kind:'source',payload:{language:'text',text:' source\n'}}]);
  await api.call('scene.open',{name:'legacy.hash',base64:saved});
  assert.deepEqual((await get('scene')).data,data.get('scene'));
  assert.deepEqual((await get(object)).data,data.get(object));
  const invalidMaps = {
    version:{...map,version:2}, overlap:{...map,retired:['old-id']},
    empty:{records:{'':value}}, reserved:{records:{constructor:value}},
    mixed:{records:{'old-id':value,[id]:root.records[0]}},
    structured:{records:{'old-id':{...value,data:{nested:1}}}},
    missing:{records:{'old-id':{kind:'opaque'}}}
  };
  const accepted = [];
  for (const [label,bad] of Object.entries(invalidMaps)) {
    const before = await get('scene');
    try { await open(bad,source); } catch (error) {
      assert.ok(error.message);
      assert.deepEqual(await get('scene'),before);
      continue;
    }
    accepted.push(label);
    await api.call('scene.open',{name:'legacy.hash',base64:saved});
  }
  assert.deepEqual(accepted,[],'Legacy map must not silently discard data');
}

// A native legacy map can fit the reader yet expand to an invalid canonical
// envelope when saved. Refuse it before replacement if it cannot round-trip.
export async function checkLegacyRoundtrip(api) {
  const open = base64 => api.call('scene.open',{name:'legacy.hash',base64});
  const save = async () => (await api.call('scene.export',{includeData:true})).base64;
  const get = owner => api.call('authorData.get',{owner});
  const map = value => ({records:{'old-id':value}});
  const good = {kind:'data',format:'x'.repeat(128),data:'  inert α\n'};
  await api.call('scene.new',{});
  await open(await base64(await fixture(map(good),local)));
  const control = await save();
  await open(control);
  assert.deepEqual((await get('scene')).data.records[0].payload,{format:good.format,version:1,data:good.data});

  // 4,194,178 UTF-16 bytes before conversion, 4,194,336 after (32 over).
  const cases = {
    schema:map({kind:'schema',format:'json-schema',data:'{}'}),
    binding:map({kind:'binding',data:'0'}),
    format:map({...good,kind:'opaque',format:'x'.repeat(129)}),
    expanded:expandingMap()
  };
  const accepted = {};
  for (const [label,env] of Object.entries(cases)) {
    const before = [await get('scene'),await get(object)];
    const input = await base64(await fixture(env,local));
    try { await open(input); } catch (error) {
      assert.ok(error.message);
      assert.deepEqual([await get('scene'),await get(object)],before,label);
      continue;
    }
    let stage = 'save';
    try {
      const serialized = await save();
      stage = 'reopen';
      await open(serialized);
      accepted[label] = 'reopened';
    } catch (error) { accepted[label] = stage+' failed: '+error.message; }
    await open(control);
  }
  assert.deepEqual(accepted,{},'Do not admit a native map that cannot produce a valid canonical envelope');
}

export async function checkLedger(api) {
  const open = async blob => api.call('scene.open',{name:'ledger.hash',base64:await base64(blob)});
  const get = owner => api.call('authorData.get',{owner});
  const exact = await ledgerFixture(false), over = await ledgerFixture(true), original = await fixture(root,local);
  await api.call('scene.new',{});
  await open(exact);
  const expected = ownerSet(4096);
  for (const owner of ownerSet(16)) assert.deepEqual((await get(owner)).data.retired.sort(),expected);
  await open(original);
  const before = [await get('scene'),await get(object)];
  const repeated = expected.slice().reverse();
  repeated[4095] = repeated[0];
  const corrupt = await fixture(null,{...oneRetired,retired:repeated});
  for (const rejected of [over,corrupt]) {
    await assert.rejects(open(rejected),/author|invalid|limit|hash|retired/i);
    assert.deepEqual([await get('scene'),await get(object)],before);
  }
  await open(exact);
  assert.equal((await get(ownerSet(1)[0])).data.retired.length,4096);
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const localized = process.argv.find(a=>a.startsWith('--localized='));
  if (localized) {
    const {readFile} = await import('node:fs/promises');
    await checkLocalized(JSON.parse(await readFile(localized.slice(12),'utf8')));
    console.log('Localized author data verified in HASH records');
  } else if (!process.argv.includes('--headless')) await cpuReader();
  else {
    const {webHost,desktopHost} = await import('./ungroup-baseline-hosts.mjs');
    const dir = resolve(process.argv.find(a=>a.startsWith('--dir='))?.slice(6) || '.');
    const failures = [];
    let incoming;
    const probe = process.argv.includes('--ledger') ? checkLedger :
      process.argv.includes('--legacy-roundtrip') ? checkLegacyRoundtrip :
      process.argv.includes('--legacy') ? checkLegacy :
      process.argv.includes('--subset') ? checkSubset : process.argv.includes('--identity') ? checkAuthorIdentity : null;
    const hosts = [checkLegacy,checkLegacyRoundtrip].includes(probe) ? [desktopHost] :
      probe ? [webHost,desktopHost] : [webHost,desktopHost,webHost];
    for (const host of hosts) {
      const api = await host(dir);
      try {
        if (probe) {
          await probe(api);
          console.log(probe.name+' passed',api.adapter);
          continue;
        }
        const {saved,accepted,refused} = await runAuthorImport(api,{incoming,native:host===desktopHost});
        console.log({adapter:api.adapter,accepted,refused});
        if (accepted.length) failures.push({host:host.name,accepted});
        incoming = saved;
      } finally { await api.close(); }
    }
    assert.deepEqual(failures,[],'Unexpectedly accepted malformed author data');
  }
}
