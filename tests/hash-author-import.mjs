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
async function fixture(sceneData, objectData) {
  const {K,T,address} = H;
  const rows = [
    [K.version,T.uint32,new Uint32Array([1])], [K.all,T.ids,[object]],
    [K.parameters,T.value,{version:1,frame:0,total:120,materials:[],authorData:sceneData}],
    [address(object,'type'),T.bytes,new Uint8Array([0])], [address(object,'name'),T.text,'Fixture'],
    [address(object,'parameters'),T.value,{version:1,tags:[],animation:[],authorData:objectData}]
  ];
  return new Blob(await Promise.all(rows.map(async ([id,type,value]) => (await H.pack({id,type,value})).blob)));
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
  const {authorRuntime,fragment} = await import('./scene-data-runtime.mjs');
  const {FrameAuthorData} = authorRuntime();
  const decode = Function('FrameAuthorData','FrameHash','FramePlugins','nativeRecord','nativePlanningYield','decodeAppearancePlan',
    fragment('function frameValidateAuthoring(') + '\n' +
    fragment('    async function nativeDecodePlan(file){','    async function nativeDecodeMesh(file,o){') +
    ';return nativeDecodePlan;')(FrameAuthorData,H,{prepareAuthoring:async()=>{}},
      (id,type,value)=>({id,type,value}),()=>()=>null,async()=>({}));
  const valid = await decode(await fixture(root,local));
  assert.deepEqual(valid.records.get(H.K.parameters).value.authorData,root);
  assert.deepEqual(valid.objects[0].authoring.authorData,local);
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

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  if (!process.argv.includes('--headless')) await cpuReader();
  else {
    const {webHost,desktopHost} = await import('./ungroup-baseline-hosts.mjs');
    const dir = resolve(process.argv.find(a=>a.startsWith('--dir='))?.slice(6) || '.');
    const failures = [];
    let incoming;
    for (const host of [webHost,desktopHost,webHost]) {
      const api = await host(dir);
      try {
        const {saved,accepted,refused} = await runAuthorImport(api,{incoming,native:host===desktopHost});
        console.log({adapter:api.adapter,accepted,refused});
        if (accepted.length) failures.push({host:host.name,accepted});
        incoming = saved;
      } finally { await api.close(); }
    }
    assert.deepEqual(failures,[],'Unexpectedly accepted malformed author data');
  }
}
