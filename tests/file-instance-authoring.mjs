// G22-01 / G22-02. Run with --headless (PWA), --desktop --binary=Frame.exe
// or --binary=<frame_core_bridge>. --save=<new file> and --read=<file> exchange
// a synthetic standalone document and its oracle between isolated hosts.
// --save-edited=<new file> writes the second save after an edit, Undo and Redo.
// --lifecycle runs the nested file, missing dependency and rollback controls.
// --stale removes a previously loaded source, then restores it.
// --capacity checks growth after scoping using the shared hash-author-import fixture.
// Add --cpu for the standalone admission oracle only.
// --ledger leaves one document identity free before localizing several owners.
// --ledger-rollback admits the file, cancels a batch and spends all spare identities.
// --shared-rollback checks two object instances that reference a shared scene record.
// --group-rollback fails the last of three conversions in one Connect command.
// --unresolved checks that an inert reference cannot pull a host object into the copy.
import assert from 'node:assert/strict';
import {isDeepStrictEqual} from 'node:util';
import {mkdtemp, readFile, rm, rmdir, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {connectNativeBridge, option} from './native-test-harness.mjs';

const binary = option('binary'), desktop = process.argv.includes('--desktop');
const oracle = process.argv.includes('--capacity') && process.argv.includes('--cpu');
const host = oracle ? 'cpu-web-admission' : desktop ? 'desktop' : binary ? 'cpu-core' : 'web';
const errors = [], timings = [];
let session, folder, checks = 0;
function compare(label, actual, expected) {
  checks++;
  if (!isDeepStrictEqual(actual, expected)) errors.push({label, actual, expected});
}
const record = (id, name, refs = []) => ({
  id, name, revision:0, kind:'source', refs, payload:{language:'text', text:name}
});
const ref = (owner, id) => ({kind:'record', owner, id});
const rootId = 'a'.repeat(32), retiredId = 'b'.repeat(32), localId = 'c'.repeat(32);
const part = 'g22-part.hash';
const assembly = 'g22-assembly.hash', broken = 'g22-broken.hash', staging = 'g22-base.hash';

function boundary(kind) {
  // Two distinct strings avoid dictionary aliases. Both original envelopes
  // fit the 4 MiB contract. Replacing "scene" by a GUID adds 27 characters.
  const [a,b] = kind === 'encoded' ? ['字'.repeat(699004),'語'.repeat(699004)+'yyyyy'] :
    ['x'.repeat(1048452),'j'.repeat(kind === 'below' ? 1048388 : 1048452)+'y'];
  const first = record('c'.repeat(32),'a',[ref('scene',rootId)]), second = record('d'.repeat(32),'b');
  first.payload.text = a;
  second.payload.text = b;
  first.revision = second.revision = 1;
  return {version:1,revision:1,records:[first,second]};
}

async function admissionOracle() {
  const {authorRuntime} = await import('./scene-data-runtime.mjs');
  const {FrameAuthorData:author} = authorRuntime();
  for (const kind of ['text','encoded','below']) {
    const original = author.envelope(boundary(kind));
    const fileRoot = 'e'.repeat(32), ids = new Map([[rootId,rootId]]);
    const expected = structuredClone(original);
    expected.records[0].refs[0].owner = fileRoot;
    const scope = () => author.remap(original,new Map([['scene',fileRoot]]),ids);
    if (kind === 'below') assert.deepEqual(structuredClone(author.envelope(scope())),expected);
    else {
      assert.throws(() => author.envelope(expected),new RegExp(kind + ' limit'));
      assert.throws(scope,{code:'LIMIT_EXCEEDED'});
    }
    checks += 2;
  }
}

async function ledgerDestination(free) {
  const {H} = await import('./hash-codec-fixture.mjs');
  const {K,T,address} = H, chunks = [];
  const id = n => n.toString(16).padStart(32,'0');
  const owners = Array.from({length:16},(_,i) => id(i + 1));
  const retired = Array.from({length:4096},(_,i) => id(i + 1));
  const add = async (id,type,value) => chunks.push((await H.pack({id,type,value})).blob);
  await add(K.version,T.uint32,new Uint32Array([1]));
  await add(K.all,T.ids,owners);
  await add(K.parameters,T.value,{version:1,frame:0,total:120,materials:[]});
  for (const owner of owners) {
    await add(address(owner,'type'),T.bytes,new Uint8Array([0]));
    await add(address(owner,'name'),T.text,'Reserved ' + owner);
    const data = {version:1,revision:1,records:[],retired:owner === owners.at(-1) ? retired.slice(free) : retired};
    await add(address(owner,'parameters'),T.value,{version:1,tags:[],animation:[],authorData:data});
  }
  return Buffer.from(await new Blob(chunks).arrayBuffer()).toString('base64');
}

async function exercise(call, install) {
  const objects = async () => (await call('scene.inspect')).objects;
  const create = async (type, name, args = {}) => {
    await call('scene.create', {type, name, ...args});
    const obj = (await objects()).find(o => o.name === name);
    assert.ok(obj?.hash, 'Missing test owner ' + name);
    return obj.hash;
  };
  const get = owner => call('authorData.get', {owner});
  const data = async owner => (await get(owner)).data;
  const replace = async (owner, records) => {
    const previous = await get(owner);
    return call('authorData.replace', {owner, records,
      expected:{epoch:previous.epoch, revision:previous.data.revision}});
  };
  const history = action => call('edit.history', {action});
  const cancelConversion = async link => {
    const rollback = await call('api.batch',{atomic:true,commands:[
      {name:'scene.convert',args:{id:link}},
      {name:'scene.update',args:{id:'f'.repeat(32),name:'Missing owner'}}
    ]});
    compare('First step actually localized', rollback.results?.[0]?.ok, true);
    compare('Failure follows localization', rollback.failedIndex, 1);
    compare('Later refusal rolls back', rollback.rolledBack, true);
  };
  const save = async () => (await call('scene.export', {format:'hash', includeData:true})).base64;
  const depths = async () => {
    const {undoDepth,redoDepth} = await history('status');
    assert.ok(Number.isInteger(undoDepth) && Number.isInteger(redoDepth));
    return [undoDepth,redoDepth];
  };
  if (process.argv.includes('--placement')) {
    const {H}=await import('./hash-codec-fixture.mjs'), {authorFile}=await import('./document-author-fixtures.mjs');
    const source='1'.repeat(32), parent='2'.repeat(32);
    const seed=await authorFile({groups:[{hash:source,name:'Pivot source'},{hash:parent,name:'Far parent'}]});
    const pivot=[-1,0,0, .5,1,0, 0,0,1, 17.125,-4,10], inverse=[-1,0,0, .5,1,0, 0,0,1, 19.125,4,-10];
    const frame=async (id,name,values)=>(await H.pack({id:H.address(id,name),type:H.T.float64,value:Float64Array.from(values)})).blob;
    const file=new Blob([Buffer.from(seed.base64,'base64'),await frame(source,'pivot',pivot),
      await frame(parent,'matrix',[1,0,0, 0,1,0, 0,0,1, 2**50,0,0])]);
    await call('scene.open',{name:seed.name,base64:Buffer.from(await file.arrayBuffer()).toString('base64')});
    const {hash:link}=await call('scene.create',{type:'instance',parent,params:{object:source}});
    const before=(await objects()).find(o=>o.hash===link);
    compare('Distant parent',before.parent,parent);
    compare('Imported pivot',(await objects()).find(o=>o.hash===source).pivot,pivot);
    const {children:[{hash:clone}]}=await call('scene.convert',{id:link});
    const verify=async()=>{
      const rows=await objects(), placement=rows.find(o=>o.hash===link), copy=rows.find(o=>o.hash===clone);
      compare('Same placement frame',placement.matrix,before.matrix);
      compare('Localized child',copy.parent,link);
      compare('Cancel only the source pivot',copy.matrix.map(n=>n===0?0:n),inverse);
    };
    await verify();
    await history('undo');
    compare('Undo restores Instance',(await objects()).find(o=>o.hash===link).type,'instance');
    await history('redo');
    await verify();
    const base64=await save();
    await call('scene.new');
    await call('scene.open',{name:seed.name,base64});
    await verify();
    return;
  }
  if (process.argv.includes('--capacity')) {
    const {fixture} = await import('./hash-author-import.mjs');
    const root = {version:1,revision:1,records:[{...record(rootId,'small'),revision:1}]};
    for (const [kind,name] of [['text',part],['encoded',assembly],['below',broken]]) {
      await call('scene.new');
      const blob = await fixture(root,boundary(kind));
      const file = await install(Buffer.from(await blob.arrayBuffer()).toString('base64'),name);
      const link = await create('instance','Boundary',{params:{file}});
      const probe = await create('group','Before');
      await call('scene.update',{id:probe,name:'After'});
      await history('undo');
      const before = await depths();
      const graph = async () => (await objects()).map(o => [o.hash,o.type,o.parent]).sort();
      const original = await graph();
      const outcome = await call('scene.convert',{id:link}).then(() => 'accepted',() => 'refused');
      if (kind === 'below') {
        compare('Smaller scoped envelope',outcome,'accepted');
        compare('Smaller placement', (await objects()).find(o => o.hash === link)?.type,'group');
        continue;
      }
      compare(kind + ' scoped overflow', outcome, 'refused');
      compare(kind + ' graph', await graph(), original);
      compare(kind + ' history', await depths(), before);
      if (outcome === 'refused') {
        await history('redo');
        compare(kind + ' subsequent Redo', (await objects()).find(o => o.hash === probe)?.name,'After');
      }
    }
    return;
  }
  async function verify(label, expected) {
    const {occurrence, source, live, tomb, active, empty, own, local, other, witness} = expected;
    const rows = await objects(), row = hash => rows.find(o => o.hash === hash);
    compare(label + ' occurrence keeps identity', row(occurrence)?.type, 'group');
    if (row(occurrence)) compare(label + ' occurrence data', await data(occurrence), own);
    compare(label + ' local scene untouched', await data('scene'), local);
    compare(label + ' local witness', (await call('authorData.inspect',{owner:witness})).references[0]?.status, 'available');
    compare(label + ' active owner cloned', live !== source, true);
    compare(label + ' authored parent', row(tomb)?.parent, live);
    compare(label + ' retired-only envelope', await data(tomb), empty);
    const state = await call('authorData.inspect',{owner:live}), item = state.data.records.find(r => r.id === source);
    compare(label + ' envelope revision', state.data.revision, expected.edited?.revision ?? active.revision);
    compare(label + ' active record revision', item?.revision, active.records[0].revision);
    compare(label + ' tombstones', state.data.retired, active.retired);
    compare(label + ' payload is literal', item?.payload, active.records[0].payload);
    compare(label + ' only owner remapped', item?.refs[0], ref(live, source));
    compare(label + ' available refs', state.references.map(r => r.status), ['available','available','available']);
    const scope = item?.refs[1]?.owner;
    compare(label + ' scoped root owner', !!scope && scope !== 'scene' && row(scope)?.parent === occurrence, true);
    if (scope && scope !== 'scene' && row(scope)) {
      const root = await data(scope), dependency = root.records.find(r => r.id === item.refs[1].id);
      compare(label + ' shared dependency', (await data(other)).records[0]?.refs[0], item.refs[1]);
      compare(label + ' dependency payload', dependency?.payload.text, 'part root');
      compare(label + ' dependency back-reference', dependency?.refs[0], {kind:'object', owner:live});
      compare(label + ' root tombstone', root.retired, [retiredId]);
    }
  }
  async function persistEdit(owner) {
    const previous = await data(owner);
    const next = [...previous.records, record('f'.repeat(32),'after reopen')];
    await replace(owner, next);
    const written = await data(owner);
    compare('next edit', written.records.length, previous.records.length + 1);
    await history('undo');
    compare('next edit Undo', (await data(owner)).records, previous.records);
    await history('redo');
    compare('next edit Redo', await data(owner), written);
    const base64 = await save();
    await call('scene.new');
    await call('scene.open',{name:'g22-edited.hash',base64});
    compare('next edit persisted after replay',await data(owner),written);
    return {base64,written};
  }
  async function reopen({base64, expected, origin}) {
    await call('scene.new');
    await call('scene.open', {name:'g22-local.hash',base64});
    await verify(origin + ' to ' + host, expected);
    if (expected.edited) {
      compare('transferred late edit',await data(expected.live),expected.edited);
      return;
    }
    const edited = await persistEdit(expected.live);
    const after = {...expected,edited:edited.written};
    await verify('Edited reopen',after);
    if (option('save-edited')) await writeFile(option('save-edited'),
      JSON.stringify({base64:edited.base64,expected:after,origin:host}),{flag:'wx'});
  }
  if (option('read')) return reopen(JSON.parse(await readFile(option('read'),'utf8')));
  await call('scene.new');
  const grouped = process.argv.includes('--group-rollback');
  if (grouped || process.argv.includes('--shared-rollback')) {
    const source = await create('group','Root consumer');
    await replace('scene',[record(retiredId,'Previously retired')]);
    await replace('scene',[record(rootId,'Shared root')]);
    await replace(source,[record(localId,'Consumer',[ref('scene',rootId)])]);
    const links = [];
    for (let i=0;i<2;i++) {
      const before = new Set((await objects()).map(o=>o.hash));
      await call('scene.create',{type:'instance',params:{object:source}});
      const added = (await objects()).filter(o=>!before.has(o.hash) && o.type==='instance');
      assert.equal(added.length,1);
      links.push(added[0].hash);
    }
    const unbound = grouped ? await create('instance','No source',{params:{object:''}}) : null;
    const child = await create('group','Placement child',{parent:links[0]});
    await replace(links[0],[record(localId,'Placement')]);
    await call('scene.select',{ids:[source]});
    await call('scene.update',{id:links[0],name:'Pending rename'});
    await history('undo');
    const prior = await data('scene'), consumer = await data(source), before = await depths();
    const originalOwners = (await objects()).map(o=>o.hash).sort();
    assert.deepEqual(prior.retired,[retiredId]);
    if (grouped) {
      const before = (await call('scene.inspect')).selection;
      await assert.rejects(call('scene.connect',{ids:[...links,unbound]}),e=>!/busy/i.test(e.message));
      compare('Failed Connect keeps the previous focus',(await call('scene.inspect')).selection,before);
    } else {
      const receipt = await call('api.batch',{atomic:true,commands:[
        ...links.map(id=>({name:'scene.convert',args:{id}})),
        {name:'scene.update',args:{id:'f'.repeat(32),name:'Missing owner'}}
      ]});
      compare('Both localizations completed',receipt.results?.map(r=>r.ok),[true,true,false]);
      compare('Failure follows two localizations',receipt.failedIndex,2);
      compare('Complete rollback',receipt.rolledBack,true);
    }
    compare('No roots or tombstones leaked',await data('scene'),prior);
    compare('Source retains its reference',await data(source),consumer);
    const rows = await objects();
    compare('No copies left',rows.map(o=>o.hash).sort(),originalOwners);
    compare('Both links restored',links.map(id=>rows.find(o=>o.hash===id)?.type),['instance','instance']);
    compare('History preserved',await depths(),before);
    await history('redo');
    compare('Pending Redo survived',(await objects()).find(o=>o.hash===links[0])?.name,'Pending rename');
    compare('No leaked IDs after replay',await data('scene'),prior);
    // The refusal probe intentionally had no source. Repair it before the positive save.
    if (grouped) await call('scene.update',{id:unbound,params:{object:source}});
    const placement = await data(links[0]), original = grouped && await save();
    const verifyCopy = async (owner,id) => {
      const {objects} = await call('scene.inspect');
      compare('Placement becomes editable',objects.find(o=>o.hash===owner)?.type,'group');
      const fresh = objects.filter(o=>o.parent===owner && o.hash!==child);
      compare('One cloned source',fresh.length,1);
      const clone = await data(fresh[0].hash);
      compare('Detached record link',clone.records[0].refs,[ref('scene',id)]);
      compare('Preserve the old local child',objects.find(o=>o.hash===child)?.parent,links[0]);
      compare('Keep the placement namespace',await data(links[0]),placement);
      compare('Source unchanged',await data(source),consumer);
      return fresh[0].hash;
    };
    await call('scene.select',{ids:[source]});
    const focus = async () => (await call('scene.inspect')).selection.primary;
    const converted = await call('scene.convert',{id:links[0]});
    compare('Convert returns the placement',[converted.hash,converted.type],[links[0],'group']);
    const merged = await data('scene'), copied = merged.records.find(r=>r.id!==rootId);
    assert.ok(copied,'A committed localization must copy the shared root record');
    compare('Exactly one copied root',merged.records.length,2);
    const clone = await verifyCopy(links[0],copied.id);
    compare('Convert exposes original and cloned children',converted.children.map(o=>o.hash).sort(),[child,clone].sort());
    compare('Focus on localized placement',await focus(),links[0]);
    await history('undo');
    compare('Undo restores focus',await focus(),source);
    compare('Undo restores both links',(await objects()).map(o=>o.hash).sort(),originalOwners);
    const undo = await data('scene');
    compare('Undo restores the original records',undo.records,prior.records);
    compare('Undo reserves the committed copy',[...undo.retired].sort(),[retiredId,copied.id].sort());
    await history('redo');
    compare('Redo restores the same root ID',await data('scene'),merged);
    compare('Redo restores focus',await focus(),links[0]);
    compare('Same localized owner',await verifyCopy(links[0],copied.id),clone);
    const persisted = await save();
    await call('scene.new');
    await call('scene.open',{name:'instance-local.hash',base64:persisted});
    compare('Reopen restores both root records',await data('scene'),merged);
    compare('Reopen preserves localized owner',await verifyCopy(links[0],copied.id),clone);
    if (grouped) {
      await call('scene.new');
      await call('scene.open',{name:'two-links.hash',base64:original});
      await call('scene.select',{ids:[source]});
      const connected = await call('scene.connect',{ids:links});
      compare('Connect returns the ordered placements',connected.objects.map(o=>o.hash),links);
      const both = await data('scene'), ids = both.records.filter(r=>r.id!==rootId).map(r=>r.id);
      compare('Two independent root copies',new Set(ids).size,2);
      const checkBoth = async () => {
        compare('One Connect step',await depths(),[1,0]);
        compare('First placement is primary',await focus(),links[0]);
        compare('Both placements selected',(await call('scene.inspect')).selection.objects,links);
        const hashes = [];
        for (let i=0;i<2;i++) hashes.push(await verifyCopy(links[i],ids[i]));
        return hashes;
      };
      const hashes = await checkBoth();
      await history('undo');
      compare('One Undo restores both',(await objects()).map(o=>o.hash).sort(),originalOwners);
      compare('Undo grouped focus',await focus(),source);
      compare('Keep both committed reservations',(await data('scene')).retired.slice().sort(),[retiredId,...ids].sort());
      await history('redo');
      compare('Redo restores both copies',await checkBoth(),hashes);
    }
    return;
  }
  if (process.argv.includes('--unresolved')) {
    const foreign = await create('group','Unrelated host object');
    await replace(foreign,[record(localId,'Host only')]);
    const destination = await save();
    await call('scene.new');
    const source = await create('group','External owner');
    const edge = {kind:'object',owner:foreign,unresolved:true};
    await replace(source,[record(localId,'Do not follow',[edge])]);
    const partBytes = await save();
    await call('scene.open',{name:'g22-host.hash',base64:destination});
    const link = await create('instance','Selected file',{params:{file:await install(partBytes)}});
    const current = async label => {
      const rows = await objects();
      const live = rows.find(o => o.name === 'External owner');
      assert.ok(live?.hash && live.hash !== source);
      const state = await call('authorData.inspect',{owner:live.hash});
      compare(label + ' inert owner retained',state.data.records[0]?.refs[0],edge);
      compare(label + ' inert status',state.references[0]?.status,'unresolved-reference');
      compare(label + ' original placement',rows.find(o => o.hash === link)?.type,'group');
      compare(label + ' host object data',(await data(foreign)).records[0]?.name,'Host only');
      return live.hash;
    };
    await call('scene.convert',{id:link});
    await current('Localized');
    await history('undo');
    compare('Undo restores linked placement',(await objects()).find(o => o.hash === link)?.type,'instance');
    await history('redo');
    await current('Redo');
    const standalone = await save(), {H} = await import('./hash-codec-fixture.mjs');
    const blob = new Blob([Buffer.from(standalone,'base64')]), index = await H.index(blob);
    const read = key => index.has(key) ? H.read(blob,index.get(key)) : null;
    const duplicates = [];
    for (const id of await read(H.K.all)) {
      const params = await read(H.address(id,'parameters'));
      if (params?.authorData?.records.some(r => r.name === 'Host only')) duplicates.push(id);
    }
    compare('No copy of foreign object in saved HASH',duplicates,[foreign]);
    await call('scene.open',{name:'g22-isolated.hash',base64:standalone});
    await persistEdit(await current('Reopen'));
    await current('Edited reopen');
    return;
  }
  const source = await create('group','G22 authored');
  const gone = await create('group','G22 retired',{parent:source});
  const child = await create('group','G22 shared',{parent:source});
  await create('cube','G22 shape',{parent:child});
  const obsolete = record(retiredId,'removed');
  for (const owner of ['scene',source,gone]) await replace(owner,[obsolete]);
  await replace(gone,[]);
  await replace('scene',[record(rootId,'part root',[{kind:'object',owner:source}])]);
  await replace(source,[record(source,'literal ' + source,[ref(source,source),ref('scene',rootId),{kind:'object',owner:gone}])]);
  await replace(child,[record(localId,'peer',[ref('scene',rootId)])]);
  const active = await data(source), empty = await data(gone);
  assert.deepEqual(empty.retired,[retiredId]);
  assert.deepEqual(active.retired,[retiredId]);
  const bytes = await save();
  await call('scene.new');
  // Six identities for the imported definition and six for a local copy.
  const cancel = process.argv.includes('--ledger-rollback');
  const free = cancel ? 12 : process.argv.includes('--ledger') ? 1 : 0;
  if (free) {
    await call('scene.open',{name:'g22-ledger.hash',base64:await ledgerDestination(free)});
    let reserved = 0;
    for (const o of await objects()) reserved += (await data(o.hash)).retired.length;
    assert.equal(reserved,65536-free);
  }
  const file = await install(bytes);
  if (free) {
    const link = await create('instance','Document limit',{params:{file}});
    await call('scene.update',{id:link,name:'Redo probe'});
    await history('undo');
    const before = await depths();
    if (cancel) await cancelConversion(link);
    else await assert.rejects(call('scene.convert',{id:link}),e => !/busy|finish the native/i.test(e.message));
    compare('Document limit preserves placement', (await objects()).find(o => o.hash === link)?.type,'instance');
    compare('Document limit preserves history',await depths(),before);
    await history('redo');
    compare('Document limit preserves pending Redo',(await objects()).find(o => o.hash === link)?.name,'Redo probe');
    await call('scene.delete',{ids:[link]});
    const ids = Array.from({length:free},(_,i) => (i+1).toString(16).padStart(32,'a'));
    await replace('scene',ids.map(id => record(id,'Available identity')));
    const replacements = async () => (await data('scene')).records.map(r => r.id).sort();
    compare('Refusal consumes no identities',await replacements(),ids);
    await history('undo');
    await history('redo');
    compare('Final identities survive replay',await replacements(),ids);
    return;
  }
  if (process.argv.includes('--stale')) {
    const link = await create('instance','Last complete source',{params:{file}});
    const row = async () => (await objects()).find(o => o.hash === link);
    const original = await row();
    const waitForSource = async status => {
      await session.page.evaluate(() => frameFiles.check());
      await session.page.waitForFunction(([hash,status]) => {
        const owner = frameNodeByHash(hash);
        return owner?.type === 'instance' && frameFiles.state(owner).status === status;
      },[link,status],{timeout:10000});
    };
    if (folder) {
      await rm(join(folder,part));
    } else {
      assert.equal(original.file?.status,'ready');
      await session.page.evaluate(async name => (await navigator.storage.getDirectory()).removeEntry(name),part);
      await waitForSource('error');
      compare('Keep cached display definition', (await row()).file?.root,original.file.root);
    }
    const before = await depths();
    const outcome = await call('scene.convert',{id:link}).then(() => 'accepted',e => {
      if (/busy|finish the native/i.test(e.message)) throw e;
      return 'refused';
    });
    compare('Do not localize a stale cached file', outcome,'refused');
    compare('Missing source preserves placement', (await row())?.type,'instance');
    compare('Missing source preserves history', await depths(), before);
    if (outcome === 'accepted') return;
    await install(bytes);
    if (!folder) await waitForSource('ready');
    await call('scene.convert',{id:link});
    compare('Recovered source localizes', (await row())?.type,'group');
    await history('undo');
    compare('Recovered source Undo', (await row())?.type,'instance');
    await history('redo');
    compare('Recovered source Redo', (await row())?.type,'group');
    return;
  }
  if (process.argv.includes('--lifecycle')) {
    // Store two relative occurrences under the same outer file. Include a
    // missing third part only in the negative control, after the valid ones.
    if (folder) await call('scene.saveAs',{path:join(folder,staging),createOnly:true});
    await create('instance','First nested',{params:{file:part}});
    const nested = await create('instance','Second nested',{params:{file:part}});
    await call('transform.apply',{ids:[nested],position:[75,0,0]});
    const valid = await install(await save(),assembly);
    await create('instance','Unavailable',{params:{file:'g22-absent.hash'}});
    const invalid = await install(await save(),broken);
    await call('scene.new');
    // Prepare local authoring on a settled source. An invalid assembly can
    // rebuild temporary children on every flush and invalidate a CAS epoch.
    const link = await create('instance','Outer',{params:{file:valid}});
    const sourceStatus = async status => {
      if (!folder) await session.page.waitForFunction(([hash,status]) => {
        const owner = frameNodeByHash(hash);
        return owner && frameEngine.idle && !frameFiles.busy && frameFiles.state(owner).status === status;
      },[link,status],{timeout:15000});
    };
    await sourceStatus('ready');
    const dependent = await create('group','Local child',{parent:link});
    await call('transform.apply',{ids:[dependent],position:[1.25,2.5,3.75]});
    const owner = await create('group','Local witness');
    await replace(owner,[record(localId,'incoming',[{kind:'object',owner:link}])]);
    await replace(link,[record(localId,'placement')]);
    const row = async hash => (await objects()).find(o => o.hash === hash);
    const placement = await data(link), childMatrix = (await row(dependent)).matrix;
    const checkLocal = async (label, type) => {
      compare(label + ' placement', (await row(link))?.type, type);
      compare(label + ' occurrence data', await data(link), placement);
      compare(label + ' child parent', (await row(dependent))?.parent, link);
      compare(label + ' child frame', (await row(dependent))?.matrix, childMatrix);
      compare(label + ' witness', (await call('authorData.inspect',{owner})).references[0]?.status, 'available');
    };
    await call('scene.update',{id:link,params:{file:invalid}});
    await sourceStatus('error');
    await call('scene.update',{id:owner,name:'Redo probe'});
    await history('undo');
    const before = await depths();
    await assert.rejects(call('scene.convert',{id:link}));
    await checkLocal('Missing nested source','instance');
    compare('Refusal preserves pending Redo', await depths(), before);
    await history('redo');
    compare('Redo still works', (await row(owner)).name, 'Redo probe');
    await call('scene.update',{id:link,params:{file:valid}});
    await sourceStatus('ready');
    await call('scene.update',{id:owner,name:'Rollback probe'});
    await history('undo');
    const ready = await depths();
    await cancelConversion(link);
    await checkLocal('Cancelled localization','instance');
    compare('Rollback preserves pending Redo', await depths(), ready);
    await history('redo');
    compare('Redo after rollback', (await row(owner)).name, 'Rollback probe');
    await call('scene.connect',{ids:[link]});
    await checkLocal('After replacement','group');
    const capture = async edited => {
      const rows = await objects();
      const ids = rows.filter(o => o.name === 'G22 authored').map(o => o.hash).sort();
      // Web can share a local definition. Native can expand each placement.
      assert.ok(ids.length > 0);
      for (const id of ids) {
        const s = await call('authorData.inspect',{owner:id});
        compare('Nested owner revision', s.data.revision, id === edited?.owner ? edited.revision : active.revision);
        compare('Nested self edge', s.data.records.find(r => r.id === source)?.refs[0], ref(id,source));
        compare('Nested root and related owners', s.references.map(r => r.status), ['available','available','available']);
      }
      const rowsByName = rows.filter(o => ['First nested','Second nested'].includes(o.name));
      compare('Both nested placements retained', rowsByName.length, 2);
      compare('No remaining external dependencies', rows.some(o => o.params?.file), false);
      return ids;
    };
    const localized = await capture();
    await history('undo');
    await checkLocal('Undo localization','instance');
    await history('redo');
    await checkLocal('Redo localization','group');
    compare('Redo preserves cloned identities', await capture(), localized);
    const unpacked = await save();
    await call('scene.new');
    await call('scene.open',{base64:unpacked,name:'g22-unpacked.hash'});
    await checkLocal('Standalone reopen','group');
    compare('Reopen preserves cloned identities', await capture(), localized);
    const {written} = await persistEdit(localized[0]);
    await checkLocal('Edited reopen','group');
    compare('Late edit preserves other occurrences',
      await capture({owner:localized[0],revision:written.revision}),localized);
    return;
  }
  const occurrence = await create('instance','G22 selected',{params:{file}});
  const sibling = await create('instance','G22 sibling',{params:{file}});
  const witness = await create('group','G22 witness');
  await replace(witness,[record(localId,'incoming',[{kind:'object',owner:occurrence}])]);
  await replace('scene',[record(rootId,'local root')]);
  await replace(occurrence,[record(localId,'local owner')]);
  const own = await data(occurrence), local = await data('scene');
  const siblingBefore = (await objects()).find(o => o.hash === sibling).params;
  const start = performance.now();
  await call('scene.convert',{id:occurrence});
  const elapsed = performance.now() - start;
  timings.push({name:'scene.convert',ms:elapsed});
  compare('conversion within shared command budget', elapsed < 60000, true);
  const rows = await objects(), named = name => rows.find(o => o.name === name)?.hash;
  const expected = {occurrence, witness, source, live:named('G22 authored'), tomb:named('G22 retired'),
    other:named('G22 shared'), active, empty, own, local};
  assert.ok(expected.live && expected.tomb && expected.other, 'Missing localized entities');
  await verify('localized', expected);
  compare('sibling remains linked',rows.find(o => o.hash === sibling)?.params,siblingBefore);
  await history('undo');
  compare('Undo restores external owner',(await objects()).find(o => o.hash === occurrence)?.type,'instance');
  compare('Undo restores local data',await data(occurrence),own);
  compare('Undo removes cloned owner',(await objects()).some(o => o.hash === expected.live),false);
  await history('redo');
  await verify('Redo',expected);
  await call('scene.delete',{ids:[sibling]});
  const standalone = {base64:await save(), expected, origin:host};
  if (option('save')) await writeFile(option('save'), JSON.stringify(standalone), {flag:'wx'});
  await reopen(standalone);
}

try {
  if (oracle) {
    await admissionOracle();
  } else if (host === 'web') {
    assert.ok(process.argv.includes('--headless'), 'Pass --headless for isolated WebGPU');
    const {launch, ready} = await import('../tools/browser.mjs');
    session = await launch({headless:true});
    const {page} = session;
    page.on('pageerror', error => errors.push({error:error.message}));
    await ready(page);
    const adapter = await page.evaluate(() => {
      const device = frameEngine.renderer.device, info = device.adapterInfo;
      device.pushErrorScope('validation');
      return [info.vendor,info.architecture,info.device,info.description,info.isFallbackAdapter];
    });
    assert.ok(adapter.slice(0,4).some(Boolean) && !adapter[4] && !/swiftshader|llvmpipe|software|basic render|lavapipe/i.test(adapter.join(' ')));
    console.log({adapter});
    await exercise((tool,args={}) => page.evaluate(async ([t,a]) => {
      // A linked file may start a nested read just after the previous call.
      // Wait for admission before dispatching. Never replay a mutation.
      const start = performance.now();
      while (!frameEngine.idle || frameFiles.busy) {
        if (performance.now() - start > 15000) throw Error('Editor still busy before ' + t);
        await new Promise(requestAnimationFrame);
      }
      return frameAI.call(t,a);
    }, [tool,args]),
      (bytes,name=part) => page.evaluate(async ({name,bytes,attach}) => {
        const dir = await navigator.storage.getDirectory();
        const handle = await dir.getFileHandle(name,{create:true}), writer = await handle.createWritable();
        await writer.write(Uint8Array.from(atob(bytes), c => c.charCodeAt(0)));
        await writer.close();
        if (attach) await frameFiles.attachDirectory(dir);
        return name;
      },{name,bytes,attach:name===part || process.argv.includes('--capacity')}));
    compare('GPU validation',await page.evaluate(async () => (await frameEngine.renderer.device.popErrorScope())?.message || null),null);
  } else {
    session = await connectNativeBridge({executable:binary,mode:host,onDiagnostic:line=>console.error(line)});
    // A failed atomic batch still returns the structured rollback receipt.
    const call = (tool,args={}) => tool === 'api.batch' ?
      session.request({op:'call',tool,args}) : session.call(tool,args);
    await exercise(call, async (bytes,name=part) => {
      folder ??= await mkdtemp(join(tmpdir(),'frame-g22-'));
      const path = join(folder,name);
      await writeFile(path,Buffer.from(bytes,'base64'),{flag:'wx'});
      return path.replaceAll('\\','/');
    });
  }
} catch (error) {
  errors.push({error:error.stack});
} finally {
  const exit = await session?.close();
  if (exit) compare('native host exit',exit.code,0);
  if (folder) {
    for (const name of [part,assembly,broken,staging]) await rm(join(folder,name),{force:true});
    await rmdir(folder);
  }
}
console.log(JSON.stringify({host,checks,timings,errors},null,2));
if (errors.length) process.exitCode = 1;
