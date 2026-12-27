// G22 / G21-01. Exercise the real localization catch and cancellation path.
// Requires the A2 provisional copy contract. Simulate file reads, duplication,
// renderer resources, structural changes and waits while using the real ledger.
import assert from 'node:assert/strict';
import {authorRuntime,fragment,frameWasm} from './scene-data-runtime.mjs';

const objectPivot = () => [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
const cancel = fragment('    async function cancelObjectCopy(g){','    function commitObjectCopy(g){');
const unpack = fragment('    async function unpackInstance(owner, copies){','    async function bakeCloner(n){');
const phases = ['before copy','partial','no meshes','after copy','stale failure',
  'switch before','switch copy','switch structure','switch flush','success'];

for (const phase of phases) {
  const nodes = [], {FrameAuthorData:data} = authorRuntime({nodes});
  assert.equal(typeof data.provisionalCopies,'function','Requires the A2 provisional copy contract');
  let root = null;
  data.attach(() => root, value => root = value);
  data.installed();
  const envelope = {version:1,revision:1,records:[],retired:['a'.repeat(32)]};
  const spec = hash => ({hash,authoring:{authorData:envelope}});
  const local = spec('b'.repeat(32)), prior = spec('c'.repeat(32));
  data.reserveObjects([prior])();
  const owner = {type:'instance',nativeHash:'owner',params:{file:'part.hash'}};
  const source = {type:'group',nativeHash:'source'};
  const rows = [{hash:'source',type:0,flags:1},{hash:'owner',type:0}];
  const before = {objects:rows,selection:['owner'],authorData:null,frames:{}};
  const mesh = {hashId:local.hash}, existing = {}, foreign = {};
  const live = {meshes:[existing]}, replacement = {meshes:[foreign]};
  const failure = Error(phase), events = [];
  let swap, requested = false;
  const env = {
    live, bind:fn => swap = () => fn(replacement), FrameAuthorData:data,
    FrameFileSources:{state:()=>({}),flush(){if (phase === 'switch before') swap();}},
    FrameSpline:{
      request(){requested = true; if (phase === 'after copy') throw failure;},
      flush(){if (requested && phase === 'switch flush') swap();}
    },
    replicaQueue:Promise.resolve(), snapshot:()=>before, poseObjects:()=>rows,
    objectReference:()=>source, frameNodeByHash:id=>id === 'owner' ? owner : source,
    objectDescendants:id=>[id], objectPivot,
    async duplicateGizmoObjects(g) {
      g.copyBefore = before;
      if (phase === 'before copy') throw failure;
      g.copySpecs = [local];
      g.copyMapping = new Map([['source',local.hash]]);
      const release = data.provisionalCopies(g.copySpecs);
      g.rollbackAuthor = published => { events.push('release'); release(published); };
      data.reserveObjects(g.copySpecs)();
      nodes.push({nativeHash:local.hash,authorData:envelope});
      g.copyCreated = phase === 'no meshes' ? [] : [mesh,mesh];
      if (g.copyCreated.length) live.meshes.push(mesh);
      if (phase === 'partial' || phase === 'no meshes') throw failure;
      data.setRoot(envelope);
      g.authorPublished = true;
      if (phase === 'stale failure' || phase === 'switch copy') swap();
      if (phase === 'stale failure') throw failure;
    },
    disposeMesh:m=>{assert.equal(m,mesh); events.push('dispose');},
    releaseMorphState:h=>{assert.equal(h,mesh.hashId); events.push('morph');},
    restoreStructure(objects,selection) {
      if (objects === rows) {
        assert.equal(selection,before.selection);
        events.push('restore');
        nodes.length = 0;
      } else if (phase === 'switch structure') swap();
    },
    restoreFrames:frames=>{assert.equal(frames,before.frames); events.push('frames');},
    checkpoint:()=>events.push('commit')
  };
  const run = Function(...Object.keys(env),'let scene=live; bind(next=>scene=next);\n' +
    cancel + '\n' + unpack + '\nreturn unpackInstance;')(...Object.values(env));
  if (phase === 'success') await run(owner);
  else await assert.rejects(run(owner),e => phase.startsWith('switch ') ? e.name === 'AbortError' : e === failure,phase);
  const rollback = ['partial','no meshes','after copy'].includes(phase);
  assert.deepEqual(events,rollback ? [
    ...(phase === 'no meshes' ? [] : ['dispose','morph']),'restore','release','frames'
  ] : phase === 'success' ? ['commit'] : [],phase);
  assert.deepEqual(replacement.meshes,[foreign],phase);
  assert.deepEqual(data.history(null,null,prior.hash).retired,envelope.retired,phase);
  if (rollback || phase === 'before copy') {
    assert.deepEqual(live.meshes,[existing],phase);
    assert.equal(data.history(null,null,local.hash),null,phase);
    assert.equal(data.history(null,null,'scene'),null,phase);
    assert.equal(root,null,phase);
  } else if (phase === 'success') {
    assert.deepEqual(live.meshes,[existing,mesh],phase);
    assert.deepEqual(data.history(null,null,local.hash).retired,envelope.retired,phase);
    assert.deepEqual(root,envelope,phase);
  }
}

// A successful localization uses checkpoint, not commitObjectCopy. Simulate
// the grouped Undo followed by A2's reverse-order callbacks on full rollback.
const batches = ['file','shared root','ordinary Undo','new document'];
for (const phase of batches) {
  const nodes = [], {FrameAuthorData:data} = authorRuntime({nodes});
  const id = n => n.toString(16).padStart(32,'0');
  const record = (n,refs=[]) => ({id:id(n),kind:'source',revision:0,name:'Test',
    payload:{language:'text',text:'Test'},refs});
  const envelope = (...records) => ({version:1,revision:1,records,retired:[id(3)]});
  const shared = phase !== 'file', batch = {}, copies = [];
  const original = shared ? envelope(record(1)) : null;
  let root = original, commits = 0;
  data.attach(() => root, value => root = value);
  data.installed();
  const authorData = envelope(record(2,shared ? [{kind:'record',owner:'scene',id:id(1)}] : []));
  const source = {type:'group',nativeHash:id(4),authorData};
  const env = {
    globalThis:{frameWasm,frameAtomicPending:()=>batch,frameHistorySequence:()=>commits}, FrameAuthorData:data, FrameHash:{K:{parameters:0}},
    FrameFileSources:{flush(){},state:()=>({})}, FrameSpline:{flush(){},request(){}},
    replicaQueue:Promise.resolve(), snapshot:()=>({}), objectReference:()=>source,
    poseObjects:()=>[{hash:id(4),type:0,authoring:{authorData}},{hash:id(5),type:0}],
    frameNodeByHash:hash=>hash === id(4) ? source : {}, objectDescendants:hash=>[hash],
    objectPivot, restoreStructure(){}, checkpoint(){commits++;},
    async duplicateGizmoObjects(g) {
      const hash = id(10 + commits), mapped = id(20 + commits);
      g.copyBefore = {authorData:data.root()};
      g.copyCreated = [];
      g.copySpecs = [{hash,authoring:{authorData}}];
      g.copyMapping = new Map([[id(4),hash]]);
      g.rollbackAuthor = data.provisionalCopies(g.copySpecs);
      const incoming = g.clipboard.records.get(0)?.value.authorData;
      assert.equal(!!incoming,shared,phase);
      const merged = incoming ? data.merge(data.root(),incoming,g.copyMapping,new Map([[id(1),mapped]])) : data.root();
      data.reserveObjects(g.copySpecs,merged)();
      nodes.push({nativeHash:hash,authorData});
      g.authorInverse = data.setRoot(merged);
      g.authorPublished = true;
      copies.push(hash);
    }
  };
  const run = Function(...Object.keys(env),'const scene={};\n' + unpack + '\nreturn unpackInstance;')(...Object.values(env));
  const count = shared ? 2 : 1;
  for (let i=0;i<count;i++)
    await run({nativeHash:id(5),params:shared ? {object:id(4)} : {file:'part.hash'}});
  assert.equal(commits,count,phase);
  assert.equal(batch.authorRollbacks?.length,count,phase);
  nodes.length = 0;
  data.setRoot(data.history(original,data.root()));
  for (const hash of copies) assert.ok(data.history(null,null,hash),phase);
  if (shared) assert.ok(root.retired.includes(id(20)) && root.retired.includes(id(21)),phase);
  if (phase === 'ordinary Undo') continue;
  if (phase === 'new document') {
    data.invalidateDocument();
    root = envelope(record(30));
    data.installed();
    data.reserveObjects([{hash:copies[0],authoring:{authorData:envelope(record(31))}}])();
  }
  for (const discard of batch.authorRollbacks.reverse()) discard();
  for (const hash of copies) {
    const retained = data.history(null,null,hash);
    if (phase === 'new document' && hash === copies[0]) assert.deepEqual(retained.retired,[id(3),id(31)],phase);
    else assert.equal(retained,null,phase);
  }
  assert.deepEqual(root,phase === 'new document' ? envelope(record(30)) : original,phase);
  assert.deepEqual(data.history(root,null),root,phase);
}
console.log('PASS file instance cancellation (' + (phases.length + batches.length) + ' CPU cases)');
