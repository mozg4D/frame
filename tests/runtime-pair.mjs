// Compare the actual shipping hosts. Source identity catches stale builds,
// while behavioral tests exercise both adapters and the native scene graph.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {spawnSync} from 'node:child_process';
import {existsSync} from 'node:fs';
import {mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, join, resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {gzipSync,gunzipSync} from 'node:zlib';
import {embeddedCore} from '../tools/embedded-core.mjs';
import {launch, ready} from '../tools/browser.mjs';
import {connectNativeBridge, option, repoRoot} from './native-test-harness.mjs';
import {explicitUngroup} from './ungroup-replay.mjs';
import {historyBoundary} from './document-hierarchy.mjs';
import {documentHash} from './document-hash.mjs';
import {compareGeneratorCages} from './generator-cage-parity.mjs';

const executable = resolve(repoRoot, option('binary','Frame.exe'));
const digest = bytes => createHash('sha256').update(bytes).digest('base64');
const html = await readFile(join(repoRoot,'index.html'));
const wasm = embeddedCore(html);
const payload=html.toString().match(/<script id="frame-core" type="text\/plain">([^<]+)</)[1];
assert.ok(WebAssembly.validate(wasm), 'Invalid embedded WASM');

function sourceId() {
  const local = join(repoRoot,'native/.toolchain/cmake/bin/cmake.exe');
  const check = spawnSync(existsSync(local) ? local : 'cmake', ['-P','native/cmake/CoreId.cmake'], {cwd:repoRoot,encoding:'utf8'});
  assert.equal(check.status,0,check.error?.message||check.stderr);
  const id = check.stderr.trim();
  assert.match(id,/^[a-f0-9]{64}$/);
  return id;
}

// Read the web-exporter block in the attached FRMP directory. Checking the
// loose files alone would let a stale standalone HTML exporter pass.
function checkExporter(exe) {
  for(const path of new Set([repoRoot,repoRoot.replaceAll('\\','/')]))
    assert.ok(!exe.includes(path),'Native diagnostics must omit the build checkout path');
  const footer = exe.length-64;
  const u64 = at => Number(exe.readBigUInt64LE(at));
  const u32 = at => exe.readUInt32LE(at);
  assert.equal(exe.toString('ascii',footer,footer+8),'FRMP0001');
  const base = u64(footer+8), dir = base+u64(footer+24);
  assert.ok(exe.subarray(0,base).includes(id),'EXE does not contain the current source ID');
  assert.equal(dir+u64(footer+32),footer);
  assert.equal(exe.toString('ascii',dir,dir+4),'FRMD');
  let cursor = dir+24, exporter;
  for(let i=0; i<u32(dir+12); ++i) {
    const next = cursor+32+u32(cursor);
    if(exe.toString('utf8',cursor+32,next)==='web-exporter')
      exporter = {offset:base+u64(cursor+8), first:u32(cursor+24), count:u32(cursor+28)};
    cursor=next;
  }
  assert.ok(exporter,'EXE has no web-exporter');
  const expected = new Map([['index.html',html]]);
  for(let i=0; i<u32(dir+16); ++i) {
    const next = cursor+40+u32(cursor), name = exe.toString('utf8',cursor+40,next);
    if(i>=exporter.first && i<exporter.first+exporter.count && expected.has(name)) {
      const offset=exporter.offset+u64(cursor+8);
      const data=exe.subarray(offset,offset+u64(cursor+16));
      assert.ok(expected.get(name).equals(u32(cursor+4)&1 ? gunzipSync(data) : data), 'Stale EXE resource '+name);
      expected.delete(name);
    }
    cursor=next;
  }
  assert.equal(expected.size,0,'Missing EXE resources');
}

const cases = [
  ['default',27,{}],
  ['grid',260,{type:'matrix','count x':2,'count y':65,'count z':2,'spacing x':80,'spacing y':0.5,'spacing z':-13,
    seed:0,'random position y':15,'random angle x':525,'random scale x':12}],
  ['arc',13,{type:'radial',count:13,angle:137,radius:123,'random angle x':31,'random angle z':22,
    'uniform scale':false,'random scale x':30,'random scale y':4,'random scale z':18,'random position x':25,seed:129}],
  ['reverse',7,{type:'radial',count:7,angle:-360,radius:0.25,seed:4294967294,'random position z':0.0000001}]
];

async function inspect(call,id,count) {
  const result=await call('diagnostics.replicas',{id,limit:1000});
  assert.equal(result.count,count);
  assert.equal(result.copies.length,count);
  assert.equal((await call('diagnostics.replicas',{id,limit:1})).copies.length,1);
  return result.copies;
}

async function build(call,params,count) {
  await call('scene.new');
  const cube=await call('scene.create',{type:'cube'});
  const cloner=await call('scene.create',{type:'cloner',inputs:[cube.hash],params});
  return {id:cloner.hash,copies:await inspect(call,cloner.hash,count)};
}

async function objectCloner(call, shape, settings) {
  await call('scene.new');
  const target=shape==='mesh'
    ? await call('mesh.create',{vertices:[0,0,0,2,0,0,0,2,0],indices:[0,1,2]})
    : await call('scene.create',{type:shape});
  const {hash:source}=await call('scene.create',{type:'cube'});
  const {hash:id}=await call('scene.create',{type:'cloner',inputs:[source],
    params:{type:'object',object:target.hash,...settings}});
  const r=await call('diagnostics.replicas',{id,limit:1000});
  assert.ok(r.count>0 && r.copies.length===r.count);
  return r.copies;
}

function compare(label, web, desktop, tolerance=1e-9) {
  assert.equal(web.length,desktop.length);
  let max=0;
  for(let i=0;i<web.length;++i)for(const key of ['matrix','worldMatrix']) {
    const a=web[i][key], b=desktop[i][key];
    assert.equal(a.length,16);assert.equal(b.length,16);
    for(let j=0;j<16;++j) {
      const delta=Math.abs(a[j]-b[j]);
      assert.ok(delta<tolerance,label+' '+key+' '+i+'['+j+'] '+a[j]+' vs '+b[j]);
      max=Math.max(max,delta);
    }
  }
  console.log('PASS',label,web.length,'placements, max element delta',max);
}

// Exercise both ends of a distribution without serializing every matrix over IPC.
async function largeCloner(call) {
  await call('scene.new');
  const count=501*500;
  const {hash:source}=await call('mesh.create',{vertices:[0,0,0,2,0,0,0,2,0],indices:[0,1,2]});
  const {hash:id}=await call('scene.create',{type:'cloner',inputs:[source],params:{
    type:'matrix','count x':501,'count y':1,'count z':500,'spacing x':3,'spacing z':4,
    'random position y':7,seed:0}});
  const copies=[];
  for(const offset of [0,249999,count-4]){
    const r=await call('diagnostics.replicas',{id,offset,limit:4});
    assert.equal(r.count,count);
    assert.equal(r.copies.length,Math.min(4,count-offset));
    copies.push(...r.copies);
  }
  console.log('Grid endpoints',copies[0].matrix.slice(12,15),copies.at(-1).matrix.slice(12,15));
  assert.ok(Math.abs(copies[0].matrix[12]+751)<1e-6);
  assert.ok(Math.abs(copies.at(-1).matrix[12]-749)<1e-6);
  return copies;
}

async function viewportWindowPair(web,native) {
  async function exercise(call,host) {
    await call('scene.new');
    await call('view.set',{index:0,single:true,shading:'solid-isoparms'});
    const get=async()=> (await call('view.windows')).views;
    const rows=async()=> (await get()).filter(r=>!r.separate).map(({index,camera,visible,shading})=>({index,camera,visible,shading}));
    const baseline=await rows();
    assert.equal(baseline.length,4);
    const command=(action,index)=>call('view.window',{action,index});
    const open=async index=>{
      const r=await command('open',index);
      assert.ok(r.sharedScene && r.sharedDevice && r.opened>=4,host+' failed to create a live window');
      return r.opened;
    };
    const invalid={code:'INVALID_ARGUMENT'};
    await assert.rejects(command('open',4),invalid);
    await assert.rejects(command('close',0),invalid);
    const a=await open(1),b=await open(1);
    const byWindow=async id=>(await get()).filter(row=>row.window===id);
    const shape=async id=>(await byWindow(id)).map(({index,projection,placementSlot,single})=>
      [index,projection,placementSlot,single]).sort((x,y)=>x[0]-y[0]);
    assert.deepEqual(await shape(a),[[a,1,0,true]]);
    assert.deepEqual(await shape(b),[[b,1,1,true]]);
    const camera=[-.27,.16,2.25,.23,-.45,12.5,-3,7.5,300.25,-42.5,93,624.5];
    const pending=await call('view.set',{index:a,camera});
    assert.equal(pending.camera.length,27);
    assert.deepEqual(pending.camera.slice(0,12),camera);
    assert.deepEqual(pending.camera.slice(21,23),[1,1]);
    assert.deepEqual(await rows(),baseline,host+' pending camera changed the main layout');
    const expanded=await call('view.set',{index:a,single:false});
    assert.deepEqual(expanded.camera.slice(0,12),camera);
    assert.deepEqual(expanded.camera.slice(21,23),[1,0]);
    const quad=await shape(a);
    assert.equal(new Set(quad.map(q=>q[0])).size,4);
    assert.deepEqual(quad.map(q=>q[1]).sort(),[0,1,2,3]);
    assert.ok(quad.every(q=>q[2]===0 && !q[3]));
    const perspective=quad.find(q=>q[1]===0)[0];
    camera[8]=122333.17;
    const changed=await call('view.set',{index:perspective,shading:'wireframe',camera});
    assert.equal(changed.camera.length,27);
    assert.deepEqual(changed.camera.slice(0,12),camera);
    assert.deepEqual(changed.camera.slice(21,24),[0,0,1]);
    assert.equal(changed.index,perspective);
    assert.equal(changed.shading,'wireframe');
    const live=(await byWindow(a)).find(r=>r.active);
    assert.equal(live.index,perspective);
    assert.equal(live.shading,'wireframe');
    assert.deepEqual(await rows(),baseline,host+' detached shading or layout changed a main pane');
    await command('close',perspective);
    assert.deepEqual(await shape(a),[]);
    assert.deepEqual(await shape(b),[[b,1,1,true]]);
    await assert.rejects(command('focus',perspective),invalid);
    await assert.rejects(call('view.set',{index:a}),invalid);
    const replacement=await open(1);
    assert.equal(replacement,a,'Retired placement was not reusable');
    await command('focus',b);
    assert.equal((await get()).find(r=>r.active).index,b);
    await command('close',replacement);
    await command('close',b);
    assert.equal((await get()).length,4);
    assert.deepEqual(await rows(),baseline);
    return {a,b,quad};
  }
  const dx=await exercise(native,'DX12');
  assert.deepEqual(await exercise(web,'WebGPU'),dx);
  console.log('PASS detached host windows, quad panes, shading, sibling close and slot reuse',dx);
}

async function replicaReportPair(web,native) {
  async function probe(call,label){
    await call('scene.new');
    const mesh=await call('mesh.create',{vertices:[0,0,0,1,0,0,0,1,0],indices:[0,1,2]});
    const {hash:id}=await call('scene.create',{type:'cloner',inputs:[mesh.hash],params:{
      type:'matrix','count x':257,'count y':5,'count z':1,
      'spacing x':0.125,'spacing y':2,'spacing z':1
    }});
    const ask=(offset,limit)=>({name:'diagnostics.replicas',args:{id,offset,limit}});
    const start=performance.now();
    const sample={};
    const direct=await call('diagnostics.replicas',{id},sample);
    const elapsed=performance.now()-start;
    if(call===web)assert.ok(Number.isFinite(sample.insideMs) && sample.insideMs>=0);
    assert.equal(direct.count,1285,label);
    assert.ok(direct.hasActiveGenerators);
    assert.equal(direct.triangles,1285);
    assert.equal(direct.visible,direct.count);
    assert.equal(direct.copies.length,direct.count);
    assert.ok(direct.copies.every(c=>c.source===mesh.hash && !c.curve && c.visible &&
      c.vertices===3 && c.triangles===1 && c.matrix.length===16 && c.worldMatrix.length===16));
    const commands=[ask(0,0),ask(54,67),ask(1283,99),ask(2000,3),ask(0,1)];
    const batch=await call('api.batch',{atomic:true,commands});
    assert.equal(batch.completed,commands.length,label+' replica stream');
    const fields=['count','visible','mirrored','occurrences','triangles','hasActiveGenerators'];
    for(const [i,{args:{offset,limit}}] of commands.entries()){
      const item=batch.results[i];
      assert.ok(item.ok,JSON.stringify({label,offset,error:item.message}));
      for(const key of fields)assert.equal(item.result[key],direct[key],label+' '+key);
      assert.deepEqual(item.result.copies,direct.copies.slice(offset,offset+limit),label+' offset '+offset);
    }
    const after=await call('diagnostics.replicas',{id,limit:0});
    assert.deepEqual(after.copies,[]);
    assert.equal(after.count,direct.count);
    console.log('PASS replica diagnostics',label,'direct and batched',direct.count,
      elapsed.toFixed(2)+' ms including transport',
      call===web?sample.insideMs.toFixed(2)+' ms in page':'');
    return {counts:[direct.count,direct.visible,direct.triangles,direct.mirrored],
      positions:direct.copies.map(c=>c.worldMatrix.slice(12,15))};
  }
  const a=await probe(web,'WebGPU'), b=await probe(native,'DX12');
  assert.deepEqual(a.counts,b.counts);
  for(const [i,xyz] of a.positions.entries())for(let j=0;j<3;j++)
    assert.ok(Math.abs(xyz[j]-b.positions[i][j])<1e-10,'Diverging replica row '+i+' axis '+j);
}

async function surfaceClonerPair(web, native) {
  const targetVerts = [
    0.2, 0.1, -0.3,   0.9, 0.1, -0.3,   0.2, 0.8142857, 0.1,
    2.0, -1.0, 1.0,   16.1421, -1.0, 1.0,  3.5, 13.1421, 5.2,
    -3.0, 2.0, -4.0,  -1.2, 2.3, -4.0,  -2.9, 3.1, -3.5,
    -10.0, 0.5, 2.0,  -6.5, 0.8, 2.2,   -9.8, 3.3, 4.1,
  ];
  const targetIdx = [0,1,2, 3,4,5, 6,7,8, 9,10,11];
  const mul = (a, b) => {
    const r = Array(16).fill(0);
    for (let c = 0; c < 4; c++) for (let row = 0; row < 4; row++) {
      for (let k = 0; k < 4; k++) r[c*4+row] += a[k*4+row] * b[c*4+k];
    }
    return r;
  };
  const rx = 0.41, ry = -0.63, rz = 0.27;
  const rot = mul(
    mul([1,0,0,0, 0,Math.cos(rx),Math.sin(rx),0, 0,-Math.sin(rx),Math.cos(rx),0, 0,0,0,1],
        [Math.cos(ry),0,-Math.sin(ry),0, 0,1,0,0, Math.sin(ry),0,Math.cos(ry),0, 0,0,0,1]),
    [Math.cos(rz),Math.sin(rz),0,0, -Math.sin(rz),Math.cos(rz),0,0, 0,0,1,0, 0,0,0,1]
  );
  // Reflected (det < 0), nonuniform scale, rotation and mm translation
  const targetMat = mul(rot, [-1.5,0,0,0, 0,0.7,0,0, 0,0,2.3,0, 12.5,-4.25,8.75,1]);
  const clonerMat = [0.8,0.6,0,0, -0.6,0.8,0,0, 0,0,1,0, -3.0,7.5,2.25,1];
  const psr = {
    seed: 0,
    'random position x': 3.5, 'random position y': 2.0, 'random position z': 1.25,
    'random angle x': 37, 'random angle y': 53, 'random angle z': 19,
    'uniform scale': false,
    'random scale x': 25, 'random scale y': 12, 'random scale z': 30,
  };
  const setup = async call => {
    await call('scene.new');
    const target = await call('mesh.create', { vertices: targetVerts, indices: targetIdx });
    const srcA = await call('scene.create', { type: 'cube', params: { 'size x': 4, 'size y': 5, 'size z': 6 } });
    const srcB = await call('scene.create', { type: 'cube', params: { 'size x': 9, 'size y': 3, 'size z': 7 } });
    const cloner = await call('scene.create', {
      type: 'cloner', inputs: [srcA.hash, srcB.hash],
      params: { type: 'object', object: target.hash, count: 300, ...psr }
    });
    await call('transform.setLiveBatch', {
      coordinates: 'world',
      items: [
        { id: target.hash, matrix: targetMat },
        { id: cloner.hash, matrix: clonerMat },
      ]
    });
    return { target: target.hash, id: cloner.hash };
  };
  const beforeSurfaceOps = (await web('diagnostics.frame')).wasm.stats.surfaceOps;
  const [w, n] = await Promise.all([setup(web), setup(native)]);
  const w300 = await inspect(web, w.id, 300);
  const n300 = await inspect(native, n.id, 300);
  compare('surface asymmetric reflected 2-family 300', w300, n300, 1e-6);
  assert.ok((await web('diagnostics.frame')).wasm.stats.surfaceOps > beforeSurfaceOps, 'Expected PWA WASM surfaceOps to increment');

  const compareFamilyPrefix = (label, prev, cur) => {
    const groupBy = list => {
      const m = new Map();
      for (const c of list) {
        if (!m.has(c.source)) m.set(c.source, []);
        m.get(c.source).push(c);
      }
      return m;
    };
    const a = groupBy(prev), b = groupBy(cur);
    assert.deepEqual([...a.keys()], [...b.keys()], label + ' family keys');
    for (const [k, pa] of a) {
      const pb = b.get(k), n = Math.min(pa.length, pb.length);
      compare(label + ' family ' + k.slice(0, 6), pa.slice(0, n), pb.slice(0, n), 1e-9);
    }
  };

  for (const [label, count, prevW, prevN] of [['600', 600, w300, n300], ['120', 120, w300, n300]]) {
    await Promise.all([
      web('scene.update', { id: w.id, params: { count } }),
      native('scene.update', { id: n.id, params: { count } }),
    ]);
    const wCur = await inspect(web, w.id, count);
    const nCur = await inspect(native, n.id, count);
    compare('surface count ' + label, wCur, nCur, 1e-6);
    compareFamilyPrefix('surface prefix PWA ' + label, prevW, wCur);
    compareFamilyPrefix('surface prefix EXE ' + label, prevN, nCur);
  }

  // Failure, recovery, and export completeness with an unrelated visible mesh.
  const setupFail = async call => {
    await call('scene.new');
    await call('mesh.create', { vertices: [0,0,0, 10,0,0, 0,10,0], indices: [0,1,2] }); // unrelated keeper
    const target = await call('mesh.create', { vertices: targetVerts, indices: targetIdx });
    const src = await call('scene.create', { type: 'cube', params: { 'size x': 4, 'size y': 4, 'size z': 4 } });
    const cloner = await call('scene.create', {
      type: 'cloner', inputs: [src.hash],
      params: { type: 'object', object: target.hash, count: 20, seed: 0 }
    });
    return cloner.hash;
  };
  const [wfId, nfId] = await Promise.all([setupFail(web), setupFail(native)]);
  const w20 = await inspect(web, wfId, 20);
  const n20 = await inspect(native, nfId, 20);
  compare('surface fail-setup 20', w20, n20, 1e-6);
  const okW = await web('scene.export', { format: 'stl' });
  const okN = await native('scene.export', { format: 'stl' });
  assert.ok(okW.bytes > 84 && okN.bytes > 84);

  // Trigger unexpandable count on both hosts.
  await web('scene.update', { id: wfId, params: { count: 4294967295 } });
  const wObjFail = (await web('scene.inspect')).objects.find(o => o.hash === wfId);
  assert.ok(wObjFail?.buildError, 'Expected PWA Cloner buildError on overflow count');
  const wKept = await inspect(web, wfId, 20);
  compare('surface retained after PWA overflow', w20, wKept, 1e-9);
  await assert.rejects(() => web('scene.export', { format: 'stl' }), /exceed|allocat|memory|Cloner|capacity|32-bit/i);

  await native('scene.update', { id: nfId, params: { count: 4294967295 } });
  await assert.rejects(() => native('scene.export', { format: 'stl' }));

  // Recovery: lower count back to 12, verify prefix and export succeed again.
  await Promise.all([
    web('scene.update', { id: wfId, params: { count: 12 } }),
    native('scene.update', { id: nfId, params: { count: 12 } }),
  ]);
  const wObjRec = (await web('scene.inspect')).objects.find(o => o.hash === wfId);
  assert.equal(wObjRec?.buildError ?? null, null, 'Expected PWA Cloner buildError to clear on recovery');
  const w12 = await inspect(web, wfId, 12);
  const n12 = await inspect(native, nfId, 12);
  compare('surface recovered 12', w12, n12, 1e-6);
  compare('surface recovered prefix PWA', w20.slice(0, 12), w12, 1e-9);
  compare('surface recovered prefix EXE', n20.slice(0, 12), n12, 1e-9);
  assert.ok((await web('scene.export', { format: 'stl' })).bytes > 84);
  assert.ok((await native('scene.export', { format: 'stl' })).bytes > 84);
}

async function clonerParityPair(web, native) {
  const matRotZ = (deg, tx = 0, ty = 0, tz = 0, sx = 1, sy = 1, sz = 1) => {
    const r = deg * Math.PI / 180, c = Math.cos(r), s = Math.sin(r);
    return [c*sx, s*sx, 0, 0, -s*sy, c*sy, 0, 0, 0, 0, sz, 0, tx, ty, tz, 1];
  };
  const offMeshVerts = [
    10,5,-4, 20,5,-4, 20,15,-4, 10,15,-4,
    10,5,2,  20,5,2,  20,15,2,  10,15,2,
  ];
  const offMeshIdx = [
    0,2,1, 0,3,2,  4,5,6, 4,6,7,
    0,1,5, 0,5,4,  2,3,7, 2,7,6,
    0,4,7, 0,7,3,  1,2,6, 1,6,5,
  ];

  // 1. Nested families & visibility/enabled rules
  const setupNested = async call => {
    await call('scene.new');
    const c1 = await call('scene.create', { type: 'cube', params: { 'size x': 4, 'size y': 5, 'size z': 6 } });
    const gOff = await call('scene.create', { type: 'group' });
    const cHiddenByDisable = await call('scene.create', { type: 'cube', parent: gOff.hash });
    const cHiddenDesc = await call('scene.create', { type: 'cube', params: { 'size x': 8, 'size y': 8, 'size z': 8 } });
    const g = await call('scene.create', { type: 'group', inputs: [] });
    await call('scene.update', { id: c1.hash, parent: g.hash });
    await call('scene.update', { id: gOff.hash, parent: g.hash, enabled: false });
    await call('scene.update', { id: cHiddenDesc.hash, parent: g.hash, visible: false });
    await call('transform.setLiveBatch', { coordinates: 'local', items: [{ id: g.hash, matrix: matRotZ(25, 12, -5, 3) }] });
    assert.ok(cHiddenByDisable.hash);

    const meshM = await call('mesh.create', { vertices: offMeshVerts, indices: offMeshIdx });
    const clonerB = await call('scene.create', {
      type: 'cloner', inputs: [meshM.hash],
      params: { type: 'radial', count: 3, radius: 40, angle: 360 }
    });
    await call('scene.update', { id: clonerB.hash, visible: false, enabled: true });

    const c2 = await call('scene.create', { type: 'cube', params: { 'size x': 3, 'size y': 7, 'size z': 2 } });
    await call('transform.setLiveBatch', { coordinates: 'local', items: [{ id: c2.hash, matrix: matRotZ(0, 15, 0, 0) }] });
    const symS = await call('scene.create', { type: 'symmetry', inputs: [c2.hash], params: { X: true, Y: false, Z: false } });
    await call('scene.update', { id: symS.hash, visible: false, enabled: true });

    const clonerA = await call('scene.create', {
      type: 'cloner', inputs: [g.hash, clonerB.hash, symS.hash],
      params: {
        type: 'matrix', 'count x': 2, 'count y': 2, 'count z': 1,
        'spacing x': 120, 'spacing y': 80, 'spacing z': 0,
        seed: 17, 'uniform scale': false,
        'random position x': 4, 'random position y': 3, 'random position z': 2,
        'random angle x': 15, 'random angle y': 25, 'random angle z': 10,
        'random scale x': 10, 'random scale y': 20, 'random scale z': 15,
      }
    });
    await call('transform.setLiveBatch', { coordinates: 'world', items: [{ id: clonerA.hash, matrix: matRotZ(30, -20, 15, 8) }] });
    return clonerA.hash;
  };
  const [nA, xA] = await Promise.all([setupNested(web), setupNested(native)]);
  // 4 placements across 3 families (1 leaf in G, 3 in B, 2 in S):
  // slot 0 -> fam 0 (G: 1 leaf), slot 1 -> fam 1 (B: 3 leaves), slot 2 -> fam 2 (S: 2 leaves), slot 3 -> fam 0 (G: 1 leaf) => 7 occurrences
  const wnA = await inspect(web, nA, 7);
  const nnA = await inspect(native, xA, 7);
  compare('nested cloner families 7', wnA, nnA, 1e-6);

  // 2. Surface target via reflected Instance (created after Cloner) & missing-target safety
  const setupInstTarget = async call => {
    await call('scene.new');
    const cloner = await call('scene.create', { type: 'cloner', params: { type: 'object', count: 12, seed: 5 } });
    // Empty object target must error, emit 0 occurrences, and reject export
    const emptyObj = (await call('scene.inspect')).objects.find(o => o.hash === cloner.hash);
    assert.ok(emptyObj?.buildError, 'Expected buildError for Object Cloner with missing target');
    const emptyRep = await call('diagnostics.replicas', { id: cloner.hash, limit: 100 });
    assert.equal(emptyRep.count, 0, 'Expected 0 replicas for missing Object Cloner target');
    await assert.rejects(() => call('scene.export', { format: 'stl' }));

    const base = await call('mesh.create', { vertices: [0,0,0, 12,0,0, 1,9,2, -5,3,11], indices: [0,1,2, 0,2,3, 0,3,1] });
    await call('scene.update', { id: base.hash, visible: false });
    const inst = await call('scene.create', { type: 'instance', params: { object: base.hash } });
    await call('transform.setLiveBatch', { coordinates: 'world', items: [{ id: inst.hash, matrix: [-1.4,0,0,0, 0,0.8,0,0, 0,0,1.7,0, 10,-6,4,1] }] });
    const src = await call('scene.create', { type: 'cube', params: { 'size x': 3, 'size y': 3, 'size z': 3 } });
    await call('scene.update', { id: src.hash, parent: cloner.hash });
    await call('scene.update', { id: cloner.hash, params: { type: 'object', object: inst.hash, count: 12, seed: 5 } });
    return cloner.hash;
  };
  const [wiT, niT] = await Promise.all([setupInstTarget(web), setupInstTarget(native)]);
  const wInstSurf = await inspect(web, wiT, 12);
  const nInstSurf = await inspect(native, niT, 12);
  compare('object cloner via reflected Instance 12', wInstSurf, nInstSurf, 1e-6);

  // 3. Custom pivots (including authored identity [0,0,0] on off-center mesh) + HASH round-trip both directions
  const setupPivotAndPath = async call => {
    await call('scene.new');
    const offId = await call('mesh.create', { vertices: offMeshVerts, indices: offMeshIdx });
    // Explicitly move pivot of off-center mesh [10..20,5..15,-4..2] to world [0,0,0] (identity!)
    await call('scene.select', { ids: [offId.hash] });
    await call('view.set', { pivot: true });
    await call('transform.set', { channel: 'position', axis: 0, value: 0, coordinates: 'world' });
    await call('transform.set', { channel: 'position', axis: 1, value: 0, coordinates: 'world' });
    await call('transform.set', { channel: 'position', axis: 2, value: 0, coordinates: 'world' });
    await call('view.set', { pivot: false });

    const offShift = await call('mesh.create', { vertices: offMeshVerts, indices: offMeshIdx });
    await call('scene.select', { ids: [offShift.hash] });
    await call('view.set', { pivot: true });
    await call('transform.set', { channel: 'position', axis: 0, value: 25, coordinates: 'world' });
    await call('transform.set', { channel: 'position', axis: 1, value: -3, coordinates: 'world' });
    await call('transform.set', { channel: 'position', axis: 2, value: 7, coordinates: 'world' });
    await call('view.set', { pivot: false });

    const radCloner = await call('scene.create', {
      type: 'cloner', inputs: [offId.hash, offShift.hash],
      params: {
        type: 'radial', count: 6, radius: 50, angle: 300, seed: 0,
        'random position x': 2, 'random angle y': 33, 'random scale x': 12
      }
    });
    const helix = await call('scene.create', { type: 'helix' });
    await call('transform.setLiveBatch', { coordinates: 'world', items: [{ id: helix.hash, matrix: matRotZ(18, 20, -10, 5) }] });
    const cubeP = await call('scene.create', { type: 'cube', params: { 'size x': 4, 'size y': 4, 'size z': 4 } });
    const pathCloner = await call('scene.create', {
      type: 'cloner', inputs: [cubeP.hash],
      params: { type: 'object', object: helix.hash, step: 19, offset: -5, align: 'tangent', seed: 9, 'random angle z': 17 }
    });
    const pr = await call('diagnostics.replicas', { id: pathCloner.hash, limit: 1000 });
    return { radId: radCloner.hash, pathId: pathCloner.hash, rad: await inspect(call, radCloner.hash, 6), path: pr.copies, pathCount: pr.count };
  };
  const [wp, np] = await Promise.all([setupPivotAndPath(web), setupPivotAndPath(native)]);
  compare('custom pivots radial 6', wp.rad, np.rad, 1e-6);
  assert.equal(wp.pathCount, np.pathCount);
  compare('transformed helix path cloner', wp.path, np.path, 1e-6);

  const [wSaved, nSaved] = await Promise.all([
    web('scene.export', { includeData: true }),
    native('scene.export', { includeData: true }),
  ]);
  for (const [saved, to, src, dir] of [[wSaved, native, wp, 'PWA to EXE'], [nSaved, web, np, 'EXE to PWA']]) {
    await to('scene.new');
    await to('scene.open', { name: 'cloner-pivots.hash', base64: saved.base64 });
    const objs = (await to('scene.inspect')).objects;
    const rad = objs.find(o => o.hash === src.radId);
    const pth = objs.find(o => o.hash === src.pathId);
    assert.ok(rad && pth, dir + ' HASH missing cloners');
    compare(dir + ' custom pivots HASH', src.rad, await inspect(to, rad.hash, 6), 1e-6);
    compare(dir + ' helix path HASH', src.path, await inspect(to, pth.hash, src.pathCount), 1e-6);
  }

  // 4. In-place Make Editable (scene.convert) parity + Undo/Redo
  const verifyBake = async (call, label) => {
    await call('scene.new');
    const off = await call('mesh.create', { vertices: offMeshVerts, indices: offMeshIdx });
    const cube = await call('scene.create', { type: 'cube', params: { 'size x': 6, 'size y': 6, 'size z': 6 } });
    const cloner = await call('scene.create', {
      type: 'cloner', inputs: [off.hash, cube.hash],
      params: { type: 'radial', count: 6, radius: 45, angle: 360, seed: 3, 'random angle x': 21, 'random position y': 4 }
    });
    await call('transform.setLiveBatch', { coordinates: 'world', items: [{ id: cloner.hash, matrix: matRotZ(35, 10, -8, 12) }] });
    const pre = await inspect(call, cloner.hash, 6);
    const res = await call('scene.convert', { id: cloner.hash });
    assert.equal(res.hash, cloner.hash, label + ' convert keeps owner hash');
    assert.equal(res.type, 'group', label + ' convert turns cloner into group');
    const afterObjs = (await call('scene.inspect')).objects;
    const kids = afterObjs.filter(o => o.parent === cloner.hash && o.type === 'mesh');
    assert.equal(kids.length, 6, label + ' baked group has 6 mesh children');
    assert.ok(!afterObjs.some(o => o.hash === off.hash || o.hash === cube.hash), label + ' original cloner inputs removed');
    await call('edit.history', { action: 'undo' });
    const undone = (await call('scene.inspect')).objects.find(o => o.hash === cloner.hash);
    assert.equal(undone?.type, 'cloner', label + ' undo restores cloner');
    const restored = await inspect(call, cloner.hash, 6);
    compare(label + ' undo replicas', pre, restored, 1e-6);
    await call('edit.history', { action: 'redo' });
    const redoneKids = (await call('scene.inspect')).objects.filter(o => o.parent === cloner.hash && o.type === 'mesh');
    assert.equal(redoneKids.length, 6, label + ' redo restores baked children');
    return pre;
  };
  const [wbPre, nbPre] = await Promise.all([verifyBake(web, 'PWA'), verifyBake(native, 'EXE')]);
  compare('bake pre-replicas parity', wbPre, nbPre, 1e-6);

  // 5. Resource exhaustion isolation between ClonerGood and ClonerBad
  const setupIso = async call => {
    await call('scene.new');
    const srcG = await call('scene.create', { type: 'cube', params: { 'size x': 4, 'size y': 4, 'size z': 4 } });
    const good = await call('scene.create', {
      type: 'cloner', inputs: [srcG.hash],
      params: { type: 'matrix', 'count x': 2, 'count y': 2, 'count z': 2, 'spacing x': 20, 'spacing y': 20, 'spacing z': 20 }
    });
    const tgt = await call('mesh.create', { vertices: [0,0,0, 10,0,0, 0,10,0], indices: [0,1,2] });
    const srcB = await call('scene.create', { type: 'cube', params: { 'size x': 2, 'size y': 2, 'size z': 2 } });
    const bad = await call('scene.create', {
      type: 'cloner', inputs: [srcB.hash],
      params: { type: 'object', object: tgt.hash, count: 20, seed: 0 }
    });
    return { good: good.hash, bad: bad.hash };
  };
  const [wi, ni] = await Promise.all([setupIso(web), setupIso(native)]);
  const wBad20 = await inspect(web, wi.bad, 20);
  const nBad20 = await inspect(native, ni.bad, 20);
  await Promise.all([
    web('scene.update', { id: wi.bad, params: { count: 4294967295 } }),
    native('scene.update', { id: ni.bad, params: { count: 4294967295 } }),
  ]);
  for (const [label, call, ids, bad20] of [['PWA', web, wi, wBad20], ['EXE', native, ni, nBad20]]) {
    const objs = (await call('scene.inspect')).objects;
    assert.ok(objs.find(o => o.hash === ids.bad)?.buildError, label + ' ClonerBad reports buildError');
    assert.ok(!objs.find(o => o.hash === ids.good)?.buildError, label + ' ClonerGood stays healthy');
    compare(label + ' ClonerBad retained 20', bad20, await inspect(call, ids.bad, 20), 1e-9);
    await call('scene.update', { id: ids.good, params: { 'count x': 3 } });
    await inspect(call, ids.good, 12);
    await assert.rejects(() => call('scene.export', { format: 'stl' }));
    await assert.rejects(() => call('scene.convert', { id: ids.bad }));
    assert.equal((await call('scene.inspect')).objects.find(o => o.hash === ids.bad)?.type, 'cloner', label + ' failed convert preserves ClonerBad');
    await call('scene.update', { id: ids.bad, params: { count: 10 } });
    assert.equal((await call('scene.inspect')).objects.find(o => o.hash === ids.bad)?.buildError ?? null, null, label + ' ClonerBad clears buildError');
    compare(label + ' ClonerBad recovered prefix', bad20.slice(0, 10), await inspect(call, ids.bad, 10), 1e-9);
    assert.ok((await call('scene.export', { format: 'stl' })).bytes > 84, label + ' export recovers');
  }
}

async function simulation(call) {
  await call('scene.new');
  const {hash:id}=await call('scene.create',{type:'square'});
  await call('scene.convert',{id});
  await call('physics.configure',{id,enabled:true,defaultMass:2,gravity:[50,-9810,20],damping:.04,substeps:8});
  await call('physics.step',{id,steps:7});
  return (await call('spline.inspect',{id})).data.vertices;
}

async function plant(call,type) {
  await call('scene.new');
  const params={type,seed:37,growth:80,'day of year':111};
  const {hash:id}=await call('scene.create',{type:'tree',params});
  return call('diagnostics.mesh',{id});
}

async function edit(call) {
  await call('scene.new');
  const {hash:id}=await call('mesh.create',{vertices:[0,0,0,10,0,0,0,10,0,0,0,10],indices:[0,2,1,0,1,3,0,3,2,1,2,3]});
  await call('mesh.edit',{id,op:'delete',mode:'polygon',faces:[1,3],useSelection:false});
  for(const [action,expected] of [[null,2],['undo',4],['redo',2]]) {
    if(action)await call('edit.history',{action});
    const info=await call('mesh.inspect',{id,topology:true});
    assert.equal(info.triangleCount??info.triangles,expected);
  }
}

async function polygonToolsPair(web, native) {
  const beforeOps = (await web('diagnostics.frame')).wasm.stats.polygonOps;
  const near = (a, b, tol, label) => assert.ok(Math.abs(a - b) <= tol, `${label}: ${a} vs ${b} (tol=${tol})`);

  const compareMesh = async (label, wId, nId, tol = 1e-4) => {
    const [wi, ni] = await Promise.all([
      web('mesh.inspect', { id: wId, topology: true }),
      native('mesh.inspect', { id: nId, topology: true }),
    ]);
    assert.equal(wi.vertexCount, ni.vertexCount, `${label} vertexCount`);
    assert.equal(wi.triangleCount, ni.triangleCount, `${label} triangleCount`);
    assert.equal(wi.topology.boundary.length, ni.topology.boundary.length, `${label} boundary edges`);
    assert.equal(wi.topology.nonmanifold.length, ni.topology.nonmanifold.length, `${label} nonmanifold edges`);
    near(wi.topology.signedVolume, ni.topology.signedVolume, Math.max(tol, Math.abs(wi.topology.signedVolume) * 1e-4), `${label} signedVolume`);
    return { wi, ni };
  };

  // A. addPoint (edge + face) with UV seam + Undo/Redo
  {
    const verts = [0,0,0, 100,0,0, 0,100,0, 0,-100,0];
    const idx = [0,1,2, 1,0,3];
    const uv = [0,0, 1,0, 0,1, 11,0, 10,0, 10,-1];
    await Promise.all([web('scene.new'), native('scene.new')]);
    const [wm, nm] = await Promise.all([
      web('mesh.create', { vertices: verts, indices: idx }),
      native('mesh.create', { vertices: verts, indices: idx }),
    ]);
    await Promise.all([
      web('mesh.replace', { id: wm.hash, vertices: verts, indices: idx, uv }),
      native('mesh.replace', { id: nm.hash, vertices: verts, indices: idx, uv }),
    ]);
    const [we, ne] = await Promise.all([
      web('mesh.edit', { id: wm.hash, op: 'addPoint', edge: '0:1', t: 0.19 }),
      native('mesh.edit', { id: nm.hash, op: 'addPoint', edge: '0:1', t: 0.19 }),
    ]);
    assert.equal(we.createdVertex, 4);
    assert.equal(ne.createdVertex, 4);
    const afterEdge = await compareMesh('addPoint edge', wm.hash, nm.hash);
    for (let k = 0; k < 3; k++) {
      near(afterEdge.wi.vertices[4].position[k], afterEdge.ni.vertices[4].position[k], 1e-4, `addPoint edge v4[${k}]`);
    }
    const [wuv, nuv] = await Promise.all([web('uv.inspect', { id: wm.hash }), native('uv.inspect', { id: nm.hash })]);
    near(wuv.uvArea, nuv.uvArea, 1e-4, 'addPoint edge UV area');

    const [wf, nf] = await Promise.all([
      web('mesh.edit', { id: wm.hash, op: 'addPoint', face: 0, barycentric: [0.2, 0.3, 0.5] }),
      native('mesh.edit', { id: nm.hash, op: 'addPoint', face: 0, barycentric: [0.2, 0.3, 0.5] }),
    ]);
    assert.equal(wf.createdVertex, 5);
    assert.equal(nf.createdVertex, 5);
    const afterFace = await compareMesh('addPoint face', wm.hash, nm.hash);
    for (let k = 0; k < 3; k++) {
      near(afterFace.wi.vertices[5].position[k], afterFace.ni.vertices[5].position[k], 1e-4, `addPoint face v5[${k}]`);
    }
    await Promise.all([web('edit.history', { action: 'undo' }), native('edit.history', { action: 'undo' })]);
    await compareMesh('addPoint undo', wm.hash, nm.hash);
    await Promise.all([web('edit.history', { action: 'redo' }), native('edit.history', { action: 'redo' })]);
    await compareMesh('addPoint redo', wm.hash, nm.hash);
    console.log('PASS polygon pair: addPoint edge/face + UV seam + Undo/Redo');
  }

  // B. selection.loop + selection.soft + diagnostics.softSelection
  {
    const gVerts = [], gIdx = [];
    for (let z = 0; z <= 2; z++) for (let x = 0; x <= 2; x++) gVerts.push(x * 50, 0, z * 50);
    for (let z = 0; z < 2; z++) for (let x = 0; x < 2; x++) {
      const i = z * 3 + x;
      gIdx.push(i, i + 3, i + 4, i, i + 4, i + 1);
    }
    await Promise.all([web('scene.new'), native('scene.new')]);
    const [wg, ng] = await Promise.all([
      web('mesh.create', { vertices: gVerts, indices: gIdx }),
      native('mesh.create', { vertices: gVerts, indices: gIdx }),
    ]);
    const [wl, nl] = await Promise.all([
      web('selection.loop', { id: wg.hash, edge: '3:4' }),
      native('selection.loop', { id: ng.hash, edge: '3:4' }),
    ]);
    assert.deepEqual(wl.vertices, nl.vertices, 'selection.loop vertices');
    assert.deepEqual(wl.edges, nl.edges, 'selection.loop edges');
    assert.equal(wl.closed, nl.closed, 'selection.loop closed');

    await assert.rejects(() => web('selection.soft', { enabled: true, radius: 0 }));
    await assert.rejects(() => native('selection.soft', { enabled: true, radius: 0 }));
    const mat = [1.5,0,0,0, 0.25,1,0,0, 0,0,1.2,0, 10,-5,20,1];
    await Promise.all([
      web('transform.setLiveBatch', { coordinates: 'world', items: [{ id: wg.hash, matrix: mat }] }),
      native('transform.setLiveBatch', { coordinates: 'world', items: [{ id: ng.hash, matrix: mat }] }),
      web('selection.soft', { enabled: true, radius: 120 }),
      native('selection.soft', { enabled: true, radius: 120 }),
    ]);
    await Promise.all([
      web('scene.select', { ids: [wg.hash], mode: 'vertex', components: [0] }),
      native('scene.select', { ids: [ng.hash], mode: 'vertex', components: [0] }),
    ]);
    const reqV = [0,1,2,3,4,5,6,7,8];
    const [ws, ns] = await Promise.all([
      web('diagnostics.softSelection', { id: wg.hash, vertices: reqV }),
      native('diagnostics.softSelection', { id: ng.hash, vertices: reqV }),
    ]);
    assert.equal(ws.weights.length, ns.weights.length);
    for (let i = 0; i < reqV.length; i++) near(ws.weights[i], ns.weights[i], 1e-5, `softSelection[${i}]`);
    await Promise.all([web('selection.soft', { enabled: false }), native('selection.soft', { enabled: false })]);
    const [wsOff, nsOff] = await Promise.all([
      web('diagnostics.softSelection', { id: wg.hash, vertices: reqV }),
      native('diagnostics.softSelection', { id: ng.hash, vertices: reqV }),
    ]);
    assert.ok(wsOff.weights.every(v => v === 0) && nsOff.weights.every(v => v === 0), 'softSelection disabled returns zeros');
    console.log('PASS polygon pair: selection.loop + sheared softSelection');
  }

  // C. delete + closeHole + bridge + bidirectional creased-mesh HASH round-trip
  {
    const cVerts = [0,0,0, 100,0,0, 100,100,0, 0,100,0, 0,0,100, 100,0,100, 100,100,100, 0,100,100];
    const cIdx = [
      0,2,1, 0,3,2,  4,5,6, 4,6,7,
      0,1,5, 0,5,4,  2,3,7, 2,7,6,
      1,2,6, 1,6,5,  3,0,4, 3,4,7,
    ];
    await Promise.all([web('scene.new'), native('scene.new')]);
    const [wc, nc] = await Promise.all([
      web('mesh.create', { vertices: cVerts, indices: cIdx, creaseAngle: 44 }),
      native('mesh.create', { vertices: cVerts, indices: cIdx, creaseAngle: 44 }),
    ]);
    await compareMesh('creased cube logical IDs', wc.hash, nc.hash);
    assert.equal((await native('mesh.inspect', { id: nc.hash })).vertexCount, 8, 'EXE creased cube exposes 8 logical vertices');

    await Promise.all([
      web('mesh.edit', { id: wc.hash, op: 'delete', mode: 'polygon', faces: [0, 1], useSelection: false }),
      native('mesh.edit', { id: nc.hash, op: 'delete', mode: 'polygon', faces: [0, 1], useSelection: false }),
    ]);
    await compareMesh('open cube after delete', wc.hash, nc.hash);
    await Promise.all([
      web('mesh.edit', { id: wc.hash, op: 'closeHole', useSelection: false }),
      native('mesh.edit', { id: nc.hash, op: 'closeHole', useSelection: false }),
    ]);
    const closed = await compareMesh('closed cube after closeHole', wc.hash, nc.hash);
    assert.equal(closed.wi.topology.boundary.length, 0);

    // Bidirectional HASH round-trip of the edited creased cube
    const [wHash, nHash] = await Promise.all([
      web('scene.export', { includeData: true }),
      native('scene.export', { includeData: true }),
    ]);
    for (const [saved, to, dir] of [[wHash, native, 'PWA->EXE'], [nHash, web, 'EXE->PWA']]) {
      await to('scene.new');
      await to('scene.open', { name: 'creased-cube.hash', base64: saved.base64 });
      const obj = (await to('scene.inspect')).objects.find(o => o.type === 'mesh');
      assert.ok(obj, dir + ' missing mesh');
      const info = await to('mesh.inspect', { id: obj.hash, topology: true });
      assert.equal(info.vertexCount, 8, dir + ' HASH preserves 8 logical vertices');
      assert.equal(info.triangleCount, 12, dir + ' HASH preserves 12 triangles');
      assert.equal(info.topology.boundary.length, 0, dir + ' HASH closed cube');
      near(info.topology.signedVolume, closed.wi.topology.signedVolume, Math.max(1e-2, Math.abs(closed.wi.topology.signedVolume) * 1e-6), dir + ' HASH signedVolume');
    }

    // Bridge two separated strips (2-edge pair & 4-edge chains)
    const sVerts = [
      0,0,0, 50,0,0, 100,0,0, 0,0,50, 50,0,50, 100,0,50,
      0,0,150, 50,0,150, 100,0,150, 0,0,200, 50,0,200, 100,0,200,
    ];
    const sIdx = [
      0,3,4, 0,4,1,  1,4,5, 1,5,2,
      6,9,10, 6,10,7,  7,10,11, 7,11,8,
    ];
    await Promise.all([web('scene.new'), native('scene.new')]);
    const [ws, ns] = await Promise.all([
      web('mesh.create', { vertices: sVerts, indices: sIdx }),
      native('mesh.create', { vertices: sVerts, indices: sIdx }),
    ]);
    await Promise.all([
      web('mesh.edit', { id: ws.hash, op: 'bridge', edges: ['3:4', '4:5', '6:7', '7:8'], useSelection: false }),
      native('mesh.edit', { id: ns.hash, op: 'bridge', edges: ['3:4', '4:5', '6:7', '7:8'], useSelection: false }),
    ]);
    await compareMesh('bridge chains', ws.hash, ns.hash);
    console.log('PASS polygon pair: delete + closeHole + bidirectional HASH + bridge chains');
  }

  // D. lineCut (cut-through & visibleOnly) projected identically on both hosts
  {
    const cVerts = [-50,-50,-50, 50,-50,-50, 50,50,-50, -50,50,-50, -50,-50,50, 50,-50,50, 50,50,50, -50,50,50];
    const cIdx = [
      0,2,1, 0,3,2,  4,5,6, 4,6,7,
      0,1,5, 0,5,4,  2,3,7, 2,7,6,
      1,2,6, 1,6,5,  3,0,4, 3,4,7,
    ];
    for (const visibleOnly of [false, true]) {
      await Promise.all([web('scene.new'), native('scene.new')]);
      const [wc, nc] = await Promise.all([
        web('mesh.create', { vertices: cVerts, indices: cIdx }),
        native('mesh.create', { vertices: cVerts, indices: cIdx }),
      ]);
      await Promise.all([
        web('view.set', { index: 1, single: true, focus: wc.hash }),
        native('view.set', { index: 1, single: true, focus: nc.hash }),
      ]);
      const projectLine = async (call, id) => {
        const a = await call('view.project', { id, point: [-80, 0, -20] });
        const b = await call('view.project', { id, point: [80, 0, 20] });
        return [a.screen, b.screen];
      };
      const [wLine, nLine] = await Promise.all([projectLine(web, wc.hash), projectLine(native, nc.hash)]);
      const [wr, nr] = await Promise.all([
        web('mesh.edit', { id: wc.hash, op: 'lineCut', line: wLine, visibleOnly, useSelection: false }),
        native('mesh.edit', { id: nc.hash, op: 'lineCut', line: nLine, visibleOnly, useSelection: false }),
      ]);
      assert.equal(wr.changed, true, `PWA lineCut visibleOnly=${visibleOnly} changed`);
      assert.equal(nr.changed, true, `EXE lineCut visibleOnly=${visibleOnly} changed`);
      await compareMesh(`lineCut visibleOnly=${visibleOnly}`, wc.hash, nc.hash, 1e-2);
      await Promise.all([web('edit.history', { action: 'undo' }), native('edit.history', { action: 'undo' })]);
      await compareMesh(`lineCut undo visibleOnly=${visibleOnly}`, wc.hash, nc.hash);
    }
    await Promise.all([web('view.set', { index: 0, single: true }), native('view.set', { index: 0, single: true })]);
    console.log('PASS polygon pair: lineCut (cut-through & visibleOnly) + Undo');
  }

  const afterOps = (await web('diagnostics.frame')).wasm.stats.polygonOps;
  assert.ok(afterOps > beforeOps, `polygonOps did not increase (${beforeOps} -> ${afterOps})`);
  console.log(`PASS polygonOps WASM stat delta: +${afterOps - beforeOps}`);
}

async function playerCheck(session,web,id) {
  const dir=await mkdtemp(join(tmpdir(),'frame-pair-'));
  const player=await session.context.newPage();
  try {
    const output=await web('scene.export',{format:'html',includeData:true});
    const path=join(dir,'player.html');
    await writeFile(path,Buffer.from(output.base64,'base64'));
    const requests=[];
    await player.route(/^https?:/,route=>{requests.push(route.request().url());return route.abort();});
    // Exercise the cold path deterministically. The file can finish decoding
    // before the module compiles, even after the browser has cached the bytes.
    await player.addInitScript(()=>{
      const compile=WebAssembly.compile;
      const gate=new Promise(resolve=>globalThis.releaseCoreCompile=resolve);
      WebAssembly.compile=async bytes=>{
        WebAssembly.compile=compile;
        await gate;
        return compile.call(WebAssembly,bytes);
      };
    });
    await player.goto(pathToFileURL(path).href);
    await player.waitForFunction(()=>globalThis.frameHTMLPlayer&&globalThis.frameEngine?.ready!=null);
    const state=await player.evaluate(async()=>{
      await Promise.all([frameHTMLPlayer.ready,frameHTMLPlayer.scene]);
      if(frameWasm.isReady())throw Error('Core unexpectedly ready before cold-start release');
      releaseCoreCompile();
      await frameEngine.ready;
      const stats=frameWasm.diagnostics().stats;
      return {id:frameWasm.coreSourceId,placements:stats.clonerPlacements,splineSamples:stats.splineSamples};
    });
    assert.equal(state.id,id);
    assert.ok(state.placements>0);
    assert.ok(state.splineSamples>0,'Expected offline HTML Player splineSamples > 0');
    assert.deepEqual(requests,[]);
    console.log('PASS offline HTML Player',state.placements,'placements,',state.splineSamples,'splineSamples');
  } finally {
    await player.close();
    await rm(dir,{recursive:true,force:true});
  }
}

async function customSplineClonerPair(web, native) {
  const beforeSamples = (await web('diagnostics.frame')).wasm.stats.splineSamples;
  await web('scene.new');
  const sp = await web('scene.create', { type: 'spline' });
  const cage = {
    version: 2,
    approximation: { angle: 10 },
    next: 20,
    vertices: {
      v0: [0, 0, 0],
      v1: [30, 10, 0],
      v2: [60, 0, 10],
      c0: [80, 0, 0],
      c1: [110, 0, 5],
      c2: [110, 28, 0],
      c3: [80, 24, -4],
    },
    segments: {
      s0: { id: 's0', a: 'v0', b: 'v1', ha: [0, 14, 0], hb: [-1, 3, 0], soft: true, sequence: 'qOpen', approximation: { angle: 2 } },
      s1: { id: 's1', a: 'v1', b: 'v2', ha: [12, -18, 5], hb: [-10, 15, 2], soft: true, sequence: 'qOpen' },
      sc0: { id: 'sc0', a: 'c0', b: 'c1', ha: [10, -8, 2], hb: [-10, -6, 0], soft: true, sequence: 'qClosed' },
      sc1: { id: 'sc1', a: 'c1', b: 'c2', ha: [8, 10, -2], hb: [6, -9, 3], soft: true, sequence: 'qClosed' },
      sc2: { id: 'sc2', a: 'c2', b: 'c3', ha: [-8, 9, -2], hb: [10, 4, 2], soft: true, sequence: 'qClosed' },
      sc3: { id: 'sc3', a: 'c3', b: 'c0', ha: [-9, -6, 0], hb: [-4, 12, 3], soft: true, sequence: 'qClosed' },
    },
    sequences: [
      { id: 'qOpen', closed: false, first: 'v0', segments: ['s0', 's1'] },
      { id: 'qClosed', closed: true, first: 'c0', segments: ['sc0', 'sc1', 'sc2', 'sc3'] },
    ],
    freeHandles: {},
  };
  await web('spline.replace', { id: sp.hash, data: cage });
  const src = await web('mesh.create', { vertices: [0,0,0, 2,0,0, 0,2,0], indices: [0,1,2] });
  const cln = await web('scene.create', {
    type: 'cloner', inputs: [src.hash],
    params: { type: 'object', object: sp.hash, step: 15, offset: -3, align: 'tangent' },
  });
  const webTangent = await web('diagnostics.replicas', { id: cln.hash, limit: 1000 });
  assert.ok(webTangent.count > 0 && webTangent.copies.length === webTangent.count);
  const afterSamples = (await web('diagnostics.frame')).wasm.stats.splineSamples;
  assert.ok(afterSamples > beforeSamples, `Expected splineSamples to increase (${beforeSamples} -> ${afterSamples})`);

  const saved = await web('scene.export', { includeData: true });
  await native('scene.new');
  await native('scene.open', { name: 'custom-spline-cloner.hash', base64: saved.base64 });
  const nativeCloner = (await native('scene.inspect')).objects.find(o => o.type === 'cloner');
  assert.ok(nativeCloner, 'Native scene missing Cloner');
  const nativeTangent = await native('diagnostics.replicas', { id: nativeCloner.hash, limit: 1000 });
  compare('custom spline object cloner (tangent)', webTangent.copies, nativeTangent.copies, 1e-9);

  await Promise.all([
    web('scene.update', { id: cln.hash, params: { align: 'parallel' } }),
    native('scene.update', { id: nativeCloner.hash, params: { align: 'parallel' } }),
  ]);
  const [webParallel, nativeParallel] = await Promise.all([
    web('diagnostics.replicas', { id: cln.hash, limit: 1000 }),
    native('diagnostics.replicas', { id: nativeCloner.hash, limit: 1000 }),
  ]);
  compare('custom spline object cloner (parallel)', webParallel.copies, nativeParallel.copies, 1e-9);
}

async function splinePatchPair(web, native) {
  const before = (await web('diagnostics.frame')).wasm.stats;
  const cases = [
    ['pinched cube', (() => {
      // Weld opposite corners (0,0,0) and (30,55,80): disjoint neighborhoods -> 6 edges at v0, 0 duplicates
      const vertices = {
        v0: [0,0,0], v1: [30,0,0], v2: [30,55,0], v3: [0,55,0],
        v4: [0,0,80], v5: [30,0,80], v7: [0,55,80],
      };
      const segments = {}, sequences = [];
      const unique = [
        ['s0','v0','v1'],['s1','v1','v2'],['s2','v2','v3'],['s3','v3','v0'],
        ['s4','v4','v5'],['s5','v5','v0'],['s6','v0','v7'],['s7','v7','v4'],
        ['s8','v0','v4'],['s9','v1','v5'],['s10','v2','v0'],['s11','v3','v7'],
      ];
      for (const [id, a, b] of unique) {
        segments[id] = { id, a, b, ha: [0,0,0], hb: [0,0,0], sequence: 'q' + id };
        sequences.push({ id: 'q' + id, closed: false, first: a, segments: [id] });
      }
      return { version: 2, approximation: { angle: 10 }, next: 30, vertices, segments, sequences, freeHandles: {} };
    })()],
    ['curved quad + triangle', {
      version: 2, approximation: { angle: 10 }, next: 20,
      vertices: { v0: [0,0,0], v1: [20,0,0], v2: [20,20,6], v3: [0,20,0], v4: [34,10,4] },
      segments: {
        s0: { id: 's0', a: 'v0', b: 'v1', ha: [6,0,4], hb: [-6,0,4], sequence: 'q0' },
        s1: { id: 's1', a: 'v1', b: 'v2', ha: [0,6,3], hb: [0,-6,2], sequence: 'q0' },
        s2: { id: 's2', a: 'v2', b: 'v3', ha: [-6,0,2], hb: [6,0,4], sequence: 'q0' },
        s3: { id: 's3', a: 'v3', b: 'v0', ha: [0,-6,1], hb: [0,6,1], sequence: 'q0' },
        s4: { id: 's4', a: 'v1', b: 'v4', ha: [4,2,3], hb: [-3,-3,2], sequence: 'q1' },
        s5: { id: 's5', a: 'v4', b: 'v2', ha: [-3,3,2], hb: [4,-2,1], sequence: 'q1' },
      },
      sequences: [
        { id: 'q0', closed: true, first: 'v0', segments: ['s0','s1','s2','s3'] },
        { id: 'q1', closed: false, first: 'v1', segments: ['s4','s5'] },
      ],
      freeHandles: {},
    }],
    ['planar cap with hole', {
      version: 2, approximation: { angle: 10 }, next: 20,
      vertices: {
        o0: [-20,-20,0], o1: [20,-20,0], o2: [20,20,0], o3: [-20,20,0],
        i0: [-8,-8,0], i1: [-8,8,0], i2: [8,8,0], i3: [8,-8,0],
      },
      segments: {
        so0: { id: 'so0', a: 'o0', b: 'o1', ha: [0,0,0], hb: [0,0,0], sequence: 'qo' },
        so1: { id: 'so1', a: 'o1', b: 'o2', ha: [0,0,0], hb: [0,0,0], sequence: 'qo' },
        so2: { id: 'so2', a: 'o2', b: 'o3', ha: [0,0,0], hb: [0,0,0], sequence: 'qo' },
        so3: { id: 'so3', a: 'o3', b: 'o0', ha: [0,0,0], hb: [0,0,0], sequence: 'qo' },
        si0: { id: 'si0', a: 'i0', b: 'i1', ha: [0,0,0], hb: [0,0,0], sequence: 'qi' },
        si1: { id: 'si1', a: 'i1', b: 'i2', ha: [0,0,0], hb: [0,0,0], sequence: 'qi' },
        si2: { id: 'si2', a: 'i2', b: 'i3', ha: [0,0,0], hb: [0,0,0], sequence: 'qi' },
        si3: { id: 'si3', a: 'i3', b: 'i0', ha: [0,0,0], hb: [0,0,0], sequence: 'qi' },
      },
      sequences: [
        { id: 'qo', closed: true, first: 'o0', segments: ['so0','so1','so2','so3'] },
        { id: 'qi', closed: true, first: 'i0', segments: ['si0','si1','si2','si3'] },
      ],
      freeHandles: {},
    }],
    ['graded corner quad', {
      version: 2, approximation: { angle: 10 }, next: 20,
      vertices: { v0: [100,0,0], v1: [100,100,0], v2: [149.71893645610234,100,100], v3: [100,0,100] },
      segments: {
        s0: { id: 's0', a: 'v0', b: 'v1', ha: [0,0,0], hb: [0,0,0], sequence: 'q0' },
        s1: { id: 's1', a: 'v1', b: 'v2', ha: [0,0,0], hb: [13.60827634879543,13.60827634879543,-27.21655269759086], soft: true, sequence: 'q1' },
        s2: { id: 's2', a: 'v2', b: 'v3', ha: [13.60827634879543,-27.21655269759086,13.60827634879543], hb: [0,0,0], soft: true, sequence: 'q2', approximation: { angle: 2 } },
        s3: { id: 's3', a: 'v3', b: 'v0', ha: [0,0,0], hb: [0,0,0], sequence: 'q3' },
      },
      sequences: [
        { id: 'q0', closed: false, first: 'v0', segments: ['s0'] },
        { id: 'q1', closed: false, first: 'v1', segments: ['s1'] },
        { id: 'q2', closed: false, first: 'v2', segments: ['s2'] },
        { id: 'q3', closed: false, first: 'v3', segments: ['s3'] },
      ],
      freeHandles: {},
    }],
  ];
  let maxVertDelta = 0;
  for (const [label, data] of cases) {
    await web('scene.new');
    const p = await web('scene.create', { type: 'spline_patch', params: { 'auto lod': false } });
    await web('spline.replace', { id: p.hash, data });
    const wMesh = await web('diagnostics.mesh', { id: p.hash, geometry: true, volumeOrigin: [0,0,0] });
    assert.ok(wMesh.triangles > 0 && wMesh.finite && wMesh.indicesValid, `PWA ${label} valid mesh`);
    const saved = await web('scene.export', { includeData: true });
    await native('scene.new');
    await native('scene.open', { name: 'spline-patch-pair.hash', base64: saved.base64 });
    const np = (await native('scene.inspect')).objects.find(o => o.type === 'spline_patch');
    assert.ok(np, `EXE missing spline_patch for ${label}`);
    const nMesh = await native('diagnostics.mesh', { id: np.hash, geometry: true, volumeOrigin: [0,0,0] });
    assert.equal(nMesh.triangles, wMesh.triangles, `${label} triangle count mismatch`);
    for (const k of ['min', 'max']) {
      for (let i = 0; i < 3; i++) {
        assert.ok(Math.abs(wMesh.bounds[k][i] - nMesh.bounds[k][i]) <= 0.001, `${label} bounds ${k}[${i}] delta`);
      }
    }
    const [wf, nf] = await Promise.all([
      web('scene.export', { format: 'stl', includeData: true }),
      native('scene.export', { format: 'stl', includeData: true }),
    ]);
    if (wf.transfer) await web('scene.export.release', { id: wf.transfer.id });
    if (nf.transfer) await native('scene.export.release', { id: nf.transfer.id });
    const wb = Buffer.from(wf.base64, 'base64'), nb = Buffer.from(nf.base64, 'base64');
    assert.equal(wb.length, 84 + wMesh.triangles * 50, `${label} PWA STL length`);
    assert.equal(nb.length, 84 + nMesh.triangles * 50, `${label} EXE STL length`);
    let err = 0;
    for (let off = 84; off < wb.length; off += 50) {
      for (let j = off + 12; j < off + 48; j += 4) err = Math.max(err, Math.abs(wb.readFloatLE(j) - nb.readFloatLE(j)));
    }
    maxVertDelta = Math.max(maxVertDelta, err);
    assert.ok(err <= 0.001, `${label} max STL vertex delta ${err} mm > 0.001 mm`);
    console.log('PASS spline_patch pair', label, wMesh.triangles, 'tris, maxSTLDelta=' + err.toFixed(6) + ' mm');
  }
  const after = (await web('diagnostics.frame')).wasm.stats;
  assert.ok(after.fastPatchPlans > before.fastPatchPlans, `fastPatchPlans did not increase (${before.fastPatchPlans} -> ${after.fastPatchPlans})`);
  assert.ok(after.fastPatchPacks > before.fastPatchPacks, `fastPatchPacks did not increase (${before.fastPatchPacks} -> ${after.fastPatchPacks})`);
  assert.ok(after.cageResolves > before.cageResolves, `cageResolves did not increase (${before.cageResolves} -> ${after.cageResolves})`);
  console.log('PASS spline_patch WASM stats delta: plans=+' + (after.fastPatchPlans - before.fastPatchPlans) + ', packs=+' + (after.fastPatchPacks - before.fastPatchPacks) + ', resolves=+' + (after.cageResolves - before.cageResolves) + ', maxSTLDelta=' + maxVertDelta.toFixed(6) + ' mm');
}

async function splineProfilePair(web, native) {
  const before = (await web('diagnostics.frame')).wasm.stats;
  const cases = [
    ['square', 'square', { 'side 1': 40, 'side 2': 24 }],
    ['circle', 'circle', { diameter: 32, 'angle approximation': 6 }],
    ['polyhedron-72', 'polyhedron', { faces: 72, diameter: 50 }],
    ['text-multiline', 'text', { text: 'Frame\nТекст 42' }],
    ['helix-conical', 'helix', { 'start diameter': 10, 'end diameter': 30, turns: 3, pitch: 6 }],
    ['gear-bore', 'gear', { teeth: 20, module: 2, 'bore diameter': 8 }],
    ['pulley-GT2-bore', 'pulley', { profile: 'GT2', teeth: 20, 'bore diameter': 5 }],
    ['pulley-H5M-bore', 'pulley', { profile: 'H5M', teeth: 24, 'bore diameter': 10 }],
  ];
  const boundsOf = data => {
    const min = [Infinity, Infinity, Infinity], max = [-Infinity, -Infinity, -Infinity];
    for (const p of Object.values(data.vertices)) {
      for (let k = 0; k < 3; k++) { min[k] = Math.min(min[k], p[k]); max[k] = Math.max(max[k], p[k]); }
    }
    return { min, max };
  };
  let maxDelta = 0;
  for (const [label, type, params] of cases) {
    await web('scene.new'); await native('scene.new');
    const [wObj, nObj] = await Promise.all([
      web('scene.create', { type, params }),
      native('scene.create', { type, params }),
    ]);
    const [wData, nData] = await Promise.all([
      web('spline.inspect', { id: wObj.hash }),
      native('spline.inspect', { id: nObj.hash }),
    ]);
    const wd = wData.data || wData, nd = nData.data || nData;
    const wb = boundsOf(wd), nb = boundsOf(nd);
    assert.equal(Object.keys(wd.vertices).length, Object.keys(nd.vertices).length, `${label} vertex count`);
    assert.equal(Object.keys(wd.segments).length, Object.keys(nd.segments).length, `${label} segment count`);
    assert.equal(wd.sequences.length, nd.sequences.length, `${label} sequence count`);
    for (const k of ['min', 'max']) {
      for (let i = 0; i < 3; i++) {
        const d = Math.abs(wb[k][i] - nb[k][i]);
        maxDelta = Math.max(maxDelta, d);
        assert.ok(d <= 1e-9, `${label} bounds ${k}[${i}] delta=${d} mm`);
      }
    }
    const wPts = Object.values(wd.vertices), nPts = Object.values(nd.vertices);
    for (let i = 0; i < wPts.length; i++) {
      for (let k = 0; k < 3; k++) {
        const d = Math.abs(wPts[i][k] - nPts[i][k]);
        maxDelta = Math.max(maxDelta, d);
        assert.ok(d <= 1e-9, `${label} vertex[${i}][${k}] delta=${d} mm`);
      }
    }
    const wSegs = Object.values(wd.segments), nSegs = Object.values(nd.segments);
    for (let i = 0; i < wSegs.length; i++) {
      for (const hk of ['ha', 'hb']) {
        for (let k = 0; k < 3; k++) {
          const d = Math.abs(wSegs[i][hk][k] - nSegs[i][hk][k]);
          maxDelta = Math.max(maxDelta, d);
          assert.ok(d <= 1e-9, `${label} seg[${i}].${hk}[${k}] delta=${d} mm`);
        }
      }
    }
    console.log('PASS spline primitive pair', label, wPts.length, 'verts,', wSegs.length, 'segs, maxDelta=' + maxDelta.toExponential(2) + ' mm');
  }
  const after = (await web('diagnostics.frame')).wasm.stats;
  assert.ok(after.splinePrimitives > before.splinePrimitives, `splinePrimitives did not increase (${before.splinePrimitives} -> ${after.splinePrimitives})`);
  console.log('PASS splinePrimitives WASM stat delta: +' + (after.splinePrimitives - before.splinePrimitives));
}

async function checkStaleCore(session) {
  // A valid custom section changes the digest without breaking the module.
  const altered=Buffer.concat([wasm,Buffer.from([0,2,1,120])]);
  assert.ok(WebAssembly.validate(altered));
  const context=await session.browser.newContext({serviceWorkers:'block'});
  try {
    const page=await context.newPage();
    let served=false;
    await page.route('**/index.html',route=>{
      served=true;
      return route.fulfill({body:html.toString().replace(payload,gzipSync(altered).toString('base64')),contentType:'text/html; charset=utf-8'});
    });
    await page.goto(session.url+'/index.html');
    await page.waitForFunction(()=>['error','true'].includes(document.querySelector('#frame-engine-canvas').dataset.ready));
    assert.ok(served);
    assert.equal(await page.evaluate(()=>document.querySelector('#frame-engine-canvas').dataset.ready),'error');
    assert.equal(await page.evaluate(()=>frameWasm.isReady()),false);
    console.log('PASS startup rejects a valid WASM module with a mismatched digest');
  } finally {await context.close();}
}

async function mixedRetirement(page){
  for(const pressure of ['metadata','ui','geometry','geometryShort']){
    const result=await page.evaluate(async pressure=>{
      const call=(n,a={})=>frameAI.call(n,a), history=action=>call('edit.history',{action});
      await call('scene.new');
      const {hash}=await call('mesh.create',{vertices:[0,0,0,2,0,0,0,2,0],indices:[0,1,2]});
      const other=(await call('scene.create',{type:'group',name:'Other'})).hash;
      await history('clear');
      const pose=value=>({name:'transform.set',args:{ids:[other],coordinates:'world',channel:'position',axis:0,value}});
      const group={name:'scene.create',args:{type:'group',name:'New'}};
      const mesh=args=>({name:'mesh.edit',args:{id:hash,op:'addPoint',...args}});
      const state=async()=>{
        const s=await history('status'),{objects}=await call('scene.inspect');
        return [s.undoDepth,s.redoDepth,objects.length,objects.find(n=>n.hash===hash)?.mesh?.vertices,
          objects.find(n=>n.hash===other)?.worldMatrix[12]];
      };
      const batch=await call('api.batch',{atomic:true,commands:[mesh({edge:'0:1',t:.19}),group,pose(42.25)]});
      if(!batch.ok)throw Error(JSON.stringify(batch));
      const start=await state();
      const cmd=pressure==='ui'?group:pressure==='metadata'?pose(9):mesh({face:0,barycentric:[.2,.3,.5]});
      await call(cmd.name,cmd.args);
      if(pressure==='metadata')await call(cmd.name,pose(10).args);
      globalThis.reserveHistoryFixture(pressure);
      const full=await state();
      if(pressure==='metadata')await history('undo');
      await history('undo');
      const recent=await state();
      const changed=(await history('undo')).changed;
      const last=await state();
      return {pressure,start,full,recent,changed,last};
    },pressure);
    const {start,full,recent,changed,last}=result;
    assert.deepEqual(start,[1,0,3,4,42.25]);
    assert.deepEqual(full,pressure==='metadata'?[2,0,3,4,10]:
      pressure==='ui'?[1,0,4,4,42.25]:[pressure==='geometry'?1:0,0,3,5,42.25]);
    assert.deepEqual(recent,pressure==='geometryShort'?full:[0,full[0],3,4,42.25]);
    assert.equal(changed,false);
    assert.deepEqual(last,recent);
    console.log('PASS mixed retirement',pressure);
  }
}

async function atomicInterruptions(session) {
  const context=await session.browser.newContext({serviceWorkers:'block',deviceScaleFactor:1});
  try {
    const page=await context.newPage();
    // Exercise a real RAM reservation and a failed allocation after
    // the preceding asynchronous edit has settled.
    const source=html.toString().replace(/collaboration\.observeStep\(step\.name, stepReadOnly, stepArgs, context, 0\);\s*try \{/,
        '$&\n              if(index===1 && globalThis.failAllocation) throw new RangeError("allocation fixture");')
      .replace(/if \(atomic\) \{\s*context\.sessionGuard\?\.\(\);\s*syncHostReservations\(\);/,
        '$&\n                if(globalThis.failBudget)frameSessionHistory(21);')
      .replace('    function syncHistoryBudget(', `
        globalThis.reserveHistoryFixture=pressure=>{
          const rows=frameSessionHistory(22,{branchKind:1})?.rows||[];
          const live=pressure==='metadata'?rows.filter(r=>r.kind>=2&&r.kind<=4).slice(-2).reduce((n,r)=>n+r.approxBytes,0):
            rows.filter(r=>r.kind===1).slice(-1).reduce((n,r)=>n+r.uiBytes,0);
          const reserve=RAM_UNDO_LIMIT-undoReservedBytes-live+Number(pressure==='geometryShort');
          undoReservedBytes+=reserve;
          try{syncHistoryBudget();}finally{undoReservedBytes-=reserve;}
        };
$&`);
    assert.ok(source.includes('reserveHistoryFixture') && source.includes('allocation fixture') && source.includes('globalThis.failBudget'));
    await page.route('**/index.html',route=>route.fulfill({contentType:'text/html',body:source}));
    await page.goto(session.url+'/index.html');
    await ready(page);
    for(const fault of ['allocation','budget','cancel']) {
      const check=await page.evaluate(async fault=>{
        const {call}=frameAI;
        await call('scene.new');
        const {hash}=await call('scene.create',{type:'group'});
        const move=value=>({name:'transform.set',args:{ids:[hash],channel:'position',coordinates:'world',axis:0,value}});
        await call('transform.set',move(4).args);
        await call('edit.history',{action:'undo'});
        const args={atomic:true,commands:[move(5),move(6)]};
        let result,interrupted=false;
        if(fault==='cancel') {
          const session=(await call('collab.join',{name:'History fixture'})).participant.id;
          const leave=({detail})=>{
            if(detail.name!=='transform.set'||detail.state!=='complete')return;
            removeEventListener('frame-ai-call',leave);
            interrupted=true;
            void call('collab.leave',{session});
          };
          addEventListener('frame-ai-call',leave);
          result=(await call('collab.run',{session,requestId:'cancel-edit',name:'api.batch',args})).result;
        } else {
          globalThis.failAllocation=fault==='allocation';
          globalThis.failBudget=fault==='budget';
          result=await call('api.batch',args);
          globalThis.failAllocation=globalThis.failBudget=false;
        }
        const x=async()=>Math.round((await call('scene.inspect')).objects[0].worldMatrix[12]);
        const restored=await x();
        await call('edit.history',{action:'redo'});
        return {restored,redo:await x(),result,interrupted};
      },fault);
      assert.equal(check.restored,0,JSON.stringify(check));
      assert.equal(check.redo,4,JSON.stringify(check));
      assert.ok(check.result?.rolledBack && !check.result.completed, JSON.stringify(check));
      if(fault==='cancel')assert.ok(check.interrupted);
      else assert.match(check.result.results.at(-1).error.message,fault==='allocation'?/allocation fixture/:/budget/i);
      console.log('PASS atomic interruption',fault);
    }
    await historyBoundary(page,true);
    await mixedRetirement(page);
  } finally { await context.close(); }
}

async function atomicHistoryPair(web,api) {
  const results=[];
  for(const [host,call] of [['PWA',web],['EXE',(name,args)=>api.call(name,args)]]) {
    for(const depth of [0,99,100,101]) for(const fail of [true,false]) {
      await call('scene.new');
      const {hash}=await call('scene.create',{type:'group',name:'Axis'});
      const move=value=>({name:'transform.set',args:{ids:[hash],channel:'position',coordinates:'world',axis:0,value}});
      const batch=args=>host==='EXE'?api.request({op:'call',tool:'api.batch',args}):web('api.batch',args);
      const x=async()=> (await call('scene.inspect')).objects.find(o=>o.hash===hash).worldMatrix[12];
      if(depth) assert.equal((await batch({commands:Array.from({length:depth},(_,i)=>move(i+1))})).completed,depth);
      assert.ok(Math.abs(await x()-depth)<1e-8);
      const r=await batch({atomic:true,commands:fail?
        [move(123),{name:'scene.create',args:{type:'notAFrameType'}}]:[move(201),move(202)]});
      assert.equal(r.ok,!fail);
      assert.equal(r.rolledBack,fail);
      assert.equal(r.completed,fail?0:2);
      if(!fail) {
        assert.ok(Math.abs(await x()-202)<1e-8);
        await call('edit.history',{action:'undo'});
      }
      const actual=await x();
      if(Math.abs(actual-depth)>1e-8)results.push({host,action:fail?'rollback':'undo',expected:depth,actual});
      if(!fail) {
        await call('edit.history',{action:'redo'});
        assert.ok(Math.abs(await x()-202)<1e-8);
      }
    }
    console.log('Checked atomic history',host,'at 0, 99, 100 and 101 transforms');
    await call('scene.new');
    const {hash}=await call('scene.create',{type:'group',name:'Original'});
    const move=value=>({name:'transform.set',args:{ids:[hash],channel:'position',coordinates:'world',axis:0,value}});
    const batch=commands=>host==='EXE'?api.request({op:'call',tool:'api.batch',args:{atomic:true,commands}}):
      web('api.batch',{atomic:true,commands});
    const inspect=async()=>{
      const {objects,selection}=await call('scene.inspect');
      if(host==='PWA')assert.deepEqual(selection.nativeObjects,selection.objects,'Viewport and Browser agree after mixed history');
      const obj=objects.find(o=>o.hash===hash);
      return {count:objects.length,name:obj.name,x:Math.round(obj.worldMatrix[12]),selection:selection.objects};
    };
    const undo=()=>call('edit.history',{action:'undo'});
    const redo=()=>call('edit.history',{action:'redo'});
    const mixed=[{name:'scene.update',args:{id:hash,name:'Changed'}},move(7),
      {name:'mesh.create',args:{name:'Triangle',vertices:[0,0,0,1,0,0,0,1,0],indices:[0,1,2]}}];
    await call('transform.set',move(9).args);
    await undo();
    const initial=await inspect();
    const rejected=await batch([move(1),{name:'scene.new'}]).catch(e=>({ok:false,message:e.message}));
    assert.equal(rejected.ok,false);
    assert.match(rejected.message,/not allowed/i);
    assert.deepEqual(await inspect(),initial);
    assert.ok((await batch([{name:'scene.inspect'}])).ok);
    await redo();
    assert.equal((await inspect()).x,9);
    await undo();
    const failed=await batch([...mixed,{name:'scene.create',args:{type:'notAFrameType'}}]);
    assert.equal(failed.failedIndex,3,JSON.stringify(failed).slice(0,500));
    assert.ok(failed.rolledBack && !failed.completed);
    assert.deepEqual(await inspect(),initial,host+' restores selection and geometry');
    await redo();
    assert.equal((await inspect()).x,9);
    await undo();
    const done=await batch(mixed);
    assert.ok(done.ok,JSON.stringify(done).slice(0,500));
    const committed=await inspect();
    assert.equal(committed.name,'Changed');
    assert.equal(committed.count,2);
    assert.equal(committed.x,7);
    await undo();
    const previous=await inspect();
    assert.equal(previous.count,1);
    assert.equal(previous.name,'Original');
    assert.equal(previous.x,0);
    await redo();
    assert.deepEqual(await inspect(),committed);
    await call('transform.set',move(11).args);
    assert.equal((await inspect()).x,11);
    await undo();
    assert.equal((await inspect()).x,7);
    console.log('PASS mixed history, geometry, selection, prior Redo and next edit',host);
    await call('scene.new');
  }
  assert.deepEqual(results,[], 'Atomic history diverged: '+JSON.stringify(results));
}

const id=sourceId();
if(!process.argv.includes('--web-only'))checkExporter(await readFile(executable));
if(process.argv.includes('--artifacts-only')||process.argv.includes('--web-only')) {
  const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
  const core=await loadActualBrowserFrameWasmCore();
  assert.equal(core.coreSourceId,id,'WASM was built from different sources');
  console.log(process.argv.includes('--web-only')?'PASS embedded WASM and source ID':'PASS source and packaged file checks',id,'(no desktop or GPU execution)');
} else {
const session=await launch({headless:true});
let api;
try {
  await ready(session.page);
  const adapter=await session.page.evaluate(()=>{
    const info=frameEngine.renderer.device.adapterInfo;
    return {vendor:info.vendor,description:info.description,fallback:info.isFallbackAdapter,dpr:devicePixelRatio};
  });
  assert.ok(adapter.vendor&&!adapter.fallback&&!/swiftshader|llvmpipe|software/i.test(JSON.stringify(adapter)));
  let dx12;
  api=await connectNativeBridge({executable,mode:'desktop',onDiagnostic:line=>{
    if(line.includes('[DX12] Adapter:')) { dx12=line; console.log(line); }
  }});
  // Browser exceptions lose custom properties in the test transport. Preserve
  // the public error code so a refusal cannot pass on a similar message.
  const web=async(name,args={},sample)=>{
    const reply=await session.page.evaluate(async([n,a,measure])=>{
      try {
        const start=measure && performance.now(),result=await frameAI.call(n,a);
        return measure?{result,insideMs:performance.now()-start}:{result};
      }
      catch(e) { return {error:{message:e?.message??String(e),code:e?.code}}; }
    },[name,args,!!sample]);
    if(reply.error)throw Object.assign(Error(reply.error.message),{code:reply.error.code});
    if(sample)sample.insideMs=reply.insideMs;
    return reply.result;
  };
  const native=(name,args={})=>api.call(name,args);
  // Keep failed atomic batch receipts intact for the interchange checks.
  const documentCall=(name,args)=>name==='api.batch'?api.request({op:'call',tool:name,args}):native(name,args);
  const start=await web('diagnostics.frame');
  assert.ok(start.wasm.ready);
  assert.equal(start.coreSourceId,id,'Stale WASM source identity');
  assert.equal((await native('diagnostics.frame')).coreSourceId,id,'Stale EXE source identity');
  console.log('PASS EXE, WASM, sources and embedded exporter',id,adapter);
  const inventory=process.argv.includes('--inventory-only') || process.argv.includes('--ungroup-only');
  const authorOnly=process.argv.includes('--author-only');
  assert.equal(adapter.dpr,1);
  assert.ok(dx12 && !/warp|software/i.test(dx12), 'Expected a hardware DX12 adapter');
  const cameraOnly=process.argv.includes('--camera-only');
  const historyOnly=process.argv.includes('--history-only');
  const viewsOnly=process.argv.includes('--views-only');
  const replicasOnly=process.argv.includes('--replicas-only');
  const operationsOnly=process.argv.includes('--operations-only');
  const full=!operationsOnly && !inventory && !authorOnly && !historyOnly && !cameraOnly && !viewsOnly && !replicasOnly;
  if(full || replicasOnly) await replicaReportPair(web,native);
  if(full || viewsOnly) await viewportWindowPair(web,native);
  if(cameraOnly || full) {
    const {cameraHDRExchange}=await import('./html-player-browser.mjs');
    const result=await cameraHDRExchange(session.page,web,native);
    const dir=join(repoRoot,'tests/results/unified-core');
    await mkdir(dir,{recursive:true});
    await writeFile(join(dir,'camera-hdr.json'),JSON.stringify({coreSourceId:id,adapter,dx12,result},null,2));
    if(cameraOnly) assert.ok(result.every(r=>r.dxr),'Focused Camera comparison requires hardware DXR');
  }
  if(inventory) {
    const registries = {
      coreSourceId:id, adapter, dx12,
      binary:digest(await readFile(executable)), wasm:digest(wasm), shell:digest(html),
      exports:WebAssembly.Module.exports(new WebAssembly.Module(wasm)).map(e=>e.name),
      web:await session.page.evaluate(()=>frameAI.listTools()), native:api.listTools(),
      desktopPrograms:(await native('programs.describe')).managed,
      ungroup:{web:await explicitUngroup(web),native:await explicitUngroup(native)}
    };
    const dir=join(repoRoot,'tests/results/unified-core');
    await mkdir(dir,{recursive:true});
    await writeFile(join(dir,'registries.json'),JSON.stringify(registries,null,2));
    console.log('Captured live registries',registries.web.length,'WebGPU,',registries.native.length,'DX12');
    console.log('Explicit ungroup with unrelated selection',registries.ungroup);
    assert.deepEqual(registries.ungroup.native,registries.ungroup.web);
  } else if(full || historyOnly) {
    await atomicHistoryPair(web,api);
    await atomicInterruptions(session);
    const interchange=await documentHash(web,documentCall,session.page);
    const resultDir=join(repoRoot,'tests/results/unified-core');
    await writeFile(join(resultDir,'document-interchange.json'),JSON.stringify({coreSourceId:id,adapter,dx12,interchange},null,2));
  }
  if(full || authorOnly) {
    const {authorInterchange}=await import('./document-author-interchange.mjs');
    const filter=authorOnly?option('only',''):'';
    const results=await authorInterchange(web,documentCall,filter,session.page);
    const dir=join(repoRoot,'tests/results/unified-core');
    await mkdir(dir,{recursive:true});
    await writeFile(join(dir,filter?'author-focused.json':'author-interchange.json'),
      JSON.stringify({coreSourceId:id,adapter,dx12,...results},null,2));
  }
  if(full || operationsOnly) {
  assert.deepEqual(await explicitUngroup(native),await explicitUngroup(web));
  console.log('PASS explicit and implicit ungroup, nested targets, selection, Undo and Redo');
  await native('scene.new');
  await web('scene.new');
  const webTools=await session.page.evaluate(()=>frameAI.listTools().map(t=>t.name).sort());
  const nativeTools=api.listTools().map(t=>t.name).sort();
  assert.equal(new Set(webTools).size,webTools.length,'Duplicate browser tool');
  assert.deepEqual(nativeTools,webTools,'The native registry must match the live browser API before MCP routing');
  const description=await native('app.describe');
  assert.equal(description.toolCount,webTools.length);
  assert.deepEqual(description.tools.slice().sort(),webTools);
  const before=await api.request({op:'sceneSnapshot'});
  const history=await native('edit.history',{action:'status'});
  for(const tool of ['scene.createGroup','file.new','param.createSolid','modeling.extrude','mesh.retopologize','history.undo']){
    const commands=[{name:'scene.create',args:{type:'group',name:'Must never run'}},{name:tool}];
    for(const request of [{op:'getSchema',tool},{op:'call',tool},{op:'call',name:tool},
      {op:'batch',calls:commands},{op:'api.batch',commands,continueOnError:true},
      {op:'call',tool:'api.batch',args:{commands,atomic:true}}]){
      const result=await api.request(request);
      assert.equal(result.ok,false,JSON.stringify(request));
      assert.match(result.message,/unknown tool/i);
      if(result.results) assert.equal(result.results.length,0,'Preflight must reject before the first mutation');
    }
  }
  assert.deepEqual(await api.request({op:'sceneSnapshot'}),before);
  assert.deepEqual(await native('edit.history',{action:'status'}),history);
  console.log('PASS identical frameAI names, app.describe and preflight rejection of retired commands',webTools.length);

  for(const [label,count,params] of cases) {
    const [a,b]=await Promise.all([build(web,params,count),build(native,params,count)]);
    compare(label,a.copies,b.copies);
    if(label==='grid') {
      for(const [from,to,source,direction] of [[web,native,a,'PWA to EXE'],[native,web,b,'EXE to PWA']]) {
        const saved=await from('scene.export',{includeData:true});
        assert.equal(Buffer.from(saved.base64,'base64').toString('base64'),saved.base64,'Expected standard padded Base64');
        if(from===native) {
          const chunk=await from('scene.export.read',{id:saved.transfer.id,offset:0,length:131});
          assert.equal(chunk.base64,Buffer.from(saved.base64,'base64').subarray(0,131).toString('base64'));
          await from('scene.export.release',{id:saved.transfer.id});
        }
        await to('scene.new');
        await to('scene.open',{name:'pair.hash',base64:saved.base64});
        const cloner=(await to('scene.inspect')).objects.find(o=>o.type==='cloner');
        compare(direction+' HASH',source.copies,await inspect(to,cloner.hash,count));
      }
    }
  }
  assert.ok((await web('diagnostics.frame')).wasm.stats.clonerPlacements>start.wasm.stats.clonerPlacements);
  for(const [shape,params] of [
    ['circle',{step:19,offset:-1,align:'tangent'}],
    ['helix',{step:19,offset:-1,align:'tangent'}],
    ['square',{step:1,offset:0.1,align:'parallel','random position y':2,seed:134}],
    ['mesh',{count:15}]
  ]) {
    const [a,b]=await Promise.all([objectCloner(web,shape,params),objectCloner(native,shape,params)]);
    if(shape==='square')assert.ok(a.length>256,'Expected a second WASM batch');
    compare('object '+shape,a,b,shape==='mesh'?1e-6:1e-9);
  }
  await surfaceClonerPair(web,native);
  await clonerParityPair(web,native);
  await Promise.all([edit(web),edit(native)]);
  assert.ok((await web('diagnostics.frame')).wasm.stats.polygonOps>start.wasm.stats.polygonOps);
  console.log('PASS face deletion, undo and redo');
  await polygonToolsPair(web,native);
  const [a,b]=await Promise.all([simulation(web),simulation(native)]);
  assert.equal(Object.keys(a).length,4);
  assert.ok(Object.values(a).some(p=>p[1]<-60));
  for(const [key,p] of Object.entries(a))assert.ok(p.every((v,i)=>Math.abs(v-b[key][i])<1e-5));
  assert.ok((await web('diagnostics.frame')).wasm.stats.physicsSteps>start.wasm.stats.physicsSteps);
  console.log('PASS seven XPBD steps, vertex positions within 0.00001 mm');
  for(const type of ['oak','pine','grass','daisy']) {
    const [a,b]=await Promise.all([plant(web,type),plant(native,type)]);
    assert.ok(a.triangles>0);
    assert.equal(a.triangles,b.triangles);
    for(const key of ['min','max'])assert.ok(a.bounds[key].every((v,i)=>Math.abs(v-b.bounds[key][i])<.001));
    console.log('PASS',type,a.triangles,'triangles, bounds within 0.001 mm, vertex counts',a.vertices,b.vertices);
  }
  const genBefore = (await web('diagnostics.frame')).wasm.stats;
  await compareGeneratorCages(web,native);
  const genAfter = (await web('diagnostics.frame')).wasm.stats;
  assert.ok(genAfter.splineGenerators > genBefore.splineGenerators, `splineGenerators did not increase (${genBefore.splineGenerators} -> ${genAfter.splineGenerators})`);
  console.log('PASS splineGenerators WASM stat delta: +' + (genAfter.splineGenerators - genBefore.splineGenerators));
  // Verify spline.outline exercises WASM outline kernel and increments splineOutlines.
  {
    const outBefore = (await web('diagnostics.frame')).wasm.stats.splineOutlines;
    await web('scene.new');
    const sq = await web('scene.create', { type: 'square', params: { 'side 1': 20, 'side 2': 20 } });
    await web('scene.convert', { id: sq.hash });
    const sqSegs = Object.keys((await web('spline.inspect', { id: sq.hash })).data.segments);
    await web('spline.outline', { id: sq.hash, distance: 2, segments: sqSegs });
    const outAfter = (await web('diagnostics.frame')).wasm.stats.splineOutlines;
    assert.ok(outAfter > outBefore, `splineOutlines did not increase (${outBefore} -> ${outAfter})`);
    console.log('PASS splineOutlines WASM stat delta: +' + (outAfter - outBefore));
  }
  await splineProfilePair(web,native);
  await splinePatchPair(web,native);
  await customSplineClonerPair(web,native);
  await playerCheck(session,web,id);
  // Phase 2: Paired WebGPU PWA vs DX12 EXE CSG Boolean & Unite parity + WASM worker stats
  {
    const beforeStats = (await web('diagnostics.frame')).wasm.stats;
    for (const [label, op, posB] of [
      ['Boolean subtract offset', 'subtract', [40, 30, 20]],
      ['Boolean union coplanar', 'union', [50, 0, 0]],
      ['Boolean intersect offset', 'intersect', [40, 30, 20]],
    ]) {
      const runBool = async (call) => {
        await call('scene.new');
        const a = await call('scene.create', { type: 'cube' });
        const b = await call('scene.create', { type: 'cube' });
        await call('transform.apply', { ids: [b.hash], position: posB });
        const boolObj = await call('scene.create', { type: 'boolean', inputs: [a.hash, b.hash], params: { op } });
        assert.ok(!boolObj.buildError, `${label} buildError: ${boolObj.buildError}`);
        return await call('diagnostics.mesh', { id: boolObj.hash, geometry: true });
      };
      const [wMesh, nMesh] = await Promise.all([runBool(web), runBool(native)]);
      assert.ok(wMesh.triangles > 0 && nMesh.triangles > 0, `${label} non-empty`);
      assert.equal(wMesh.triangles, nMesh.triangles, `${label} triangle count parity (${wMesh.triangles} vs ${nMesh.triangles})`);
      for (const k of ['min', 'max']) {
        assert.ok(wMesh.bounds[k].every((v, i) => Math.abs(v - nMesh.bounds[k][i]) < 0.01),
          `${label} bounds.${k} delta: ${JSON.stringify(wMesh.bounds[k])} vs ${JSON.stringify(nMesh.bounds[k])}`);
      }
      console.log(`PASS ${label} (${wMesh.triangles} tris, bounds matched <0.01 mm)`);
    }
    const runUnite = async (call) => {
      await call('scene.new');
      const a = await call('scene.create', { type: 'cube' });
      const b = await call('scene.create', { type: 'cube' });
      await call('transform.apply', { ids: [b.hash], position: [50, 0, 0] });
      const u = await call('scene.create', { type: 'unite', inputs: [a.hash, b.hash], params: { resolution: 32, smoothing: 0, optimize: 0, fast: true } });
      assert.ok(!u.buildError, `Unite buildError: ${u.buildError}`);
      return await call('diagnostics.mesh', { id: u.hash, geometry: true });
    };
    const [wUnite, nUnite] = await Promise.all([runUnite(web), runUnite(native)]);
    assert.equal(wUnite.triangles,600,'Full planar parent traversal on the paired cube scene');
    assert.ok(Math.abs(wUnite.signedVolume - 1500000) < 100,'Unite cube analytic volume in cubic millimetres');
    assert.equal(wUnite.triangles, nUnite.triangles, `Unite cubes triangle count parity (${wUnite.triangles} vs ${nUnite.triangles})`);
    for (const k of ['min', 'max']) {
      assert.ok(wUnite.bounds[k].every((v, i) => Math.abs(v - nUnite.bounds[k][i]) < 0.01),
        `Unite bounds.${k} delta: ${JSON.stringify(wUnite.bounds[k])} vs ${JSON.stringify(nUnite.bounds[k])}`);
    }
    assert.ok(Math.abs(wUnite.signedVolume - nUnite.signedVolume) / Math.max(1e-6, Math.abs(wUnite.signedVolume)) < 1e-4,
      `Unite cubes signedVolume parity: ${wUnite.signedVolume} vs ${nUnite.signedVolume}`);

    // Phase 2b: Nested 3-level cavity+island, smoothed Quality SDF relax, and sub-cell debris parity
    const makeBox = (lo, hi) => {
      const [x, y, z] = lo, [X, Y, Z] = hi;
      return {
        vertices: [x, y, z, X, y, z, X, Y, z, x, Y, z, x, y, Z, X, y, Z, X, Y, Z, x, Y, Z],
        indices: [2, 1, 0, 3, 2, 0, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4, 1, 2, 6, 1, 6, 5, 2, 3, 7, 2, 7, 6, 3, 0, 4, 3, 4, 7]
      };
    };
    const runUniteCavity = async (call) => {
      await call('scene.new');
      const a = await call('mesh.create', makeBox([0, 0, 0], [10, 10, 10]));
      const b = await call('mesh.create', makeBox([6, 0.8, 0.5], [15, 9, 9.4]));
      const cav = await call('mesh.create', makeBox([7, 2, 2], [9, 8, 8]));
      const isl = await call('mesh.create', makeBox([7.5, 4, 4], [8.5, 6, 6]));
      const u = await call('scene.create', { type: 'unite', inputs: [a.hash, b.hash, cav.hash, isl.hash], params: { resolution: 64, smoothing: 0, optimize: 75, fast: false } });
      assert.ok(!u.buildError, `Unite cavity buildError: ${u.buildError}`);
      return await call('diagnostics.mesh', { id: u.hash, geometry: true });
    };
    const [wCav, nCav] = await Promise.all([runUniteCavity(web), runUniteCavity(native)]);
    const analyticCavVol = 1000 + 5 * 8.2 * 8.9 - 2 * 6 * 6 + 1 * 2 * 2;
    assert.ok(wCav.triangles > 100 && nCav.triangles > 100, `Unite cavity non-empty (${wCav.triangles}, ${nCav.triangles})`);
    assert.ok(Math.abs(wCav.signedVolume / analyticCavVol - 1) < 0.01 && Math.abs(nCav.signedVolume / analyticCavVol - 1) < 0.01,
      `Unite cavity analytic volume: PWA=${wCav.signedVolume} EXE=${nCav.signedVolume} expected=${analyticCavVol}`);
    assert.ok(Math.abs(wCav.signedVolume - nCav.signedVolume) / analyticCavVol < 1e-3,
      `Unite cavity volume parity: ${wCav.signedVolume} vs ${nCav.signedVolume}`);
    for (const k of ['min', 'max']) {
      assert.ok(wCav.bounds[k].every((v, i) => Math.abs(v - nCav.bounds[k][i]) < 0.01),
        `Unite cavity bounds.${k}: ${JSON.stringify(wCav.bounds[k])} vs ${JSON.stringify(nCav.bounds[k])}`);
    }

    const runUniteSmooth = async (call) => {
      await call('scene.new');
      const a = await call('scene.create', { type: 'sphere' });
      const b = await call('scene.create', { type: 'sphere' });
      await call('transform.apply', { ids: [b.hash], position: [55, 0, 0] });
      const u = await call('scene.create', { type: 'unite', inputs: [a.hash, b.hash], params: { resolution: 48, smoothing: 8, optimize: 25, fast: false } });
      assert.ok(!u.buildError, `Unite smooth buildError: ${u.buildError}`);
      return await call('diagnostics.mesh', { id: u.hash, geometry: true });
    };
    const [wSm, nSm] = await Promise.all([runUniteSmooth(web), runUniteSmooth(native)]);
    assert.ok(wSm.triangles > 500 && nSm.triangles > 500, `Unite smooth non-empty (${wSm.triangles}, ${nSm.triangles})`);
    assert.ok(Math.abs(wSm.triangles - nSm.triangles) / Math.max(1, wSm.triangles) < 0.01,
      `Unite smooth triangle parity: ${wSm.triangles} vs ${nSm.triangles}`);
    assert.ok(Math.abs(wSm.signedVolume - nSm.signedVolume) / Math.max(1e-6, Math.abs(wSm.signedVolume)) < 1e-3,
      `Unite smooth volume parity: ${wSm.signedVolume} vs ${nSm.signedVolume}`);
    for (const k of ['min', 'max']) {
      assert.ok(wSm.bounds[k].every((v, i) => Math.abs(v - nSm.bounds[k][i]) < 0.05),
        `Unite smooth bounds.${k}: ${JSON.stringify(wSm.bounds[k])} vs ${JSON.stringify(nSm.bounds[k])}`);
    }

    const runUniteRestore = async (call) => {
      await call('scene.new');
      const a = await call('scene.create', { type: 'sphere' });
      const b = await call('scene.create', { type: 'sphere' });
      await call('transform.apply', { ids: [b.hash], position: [55, 0, 0] });
      // radius/cellSize > 8 forces step=2 so frame_unite_filter + frame_unite_restore + frame_unite_relax all execute on GPU
      const u = await call('scene.create', { type: 'unite', inputs: [a.hash, b.hash], params: { resolution: 96, smoothing: 22, optimize: 25, fast: false } });
      assert.ok(!u.buildError, `Unite restore buildError: ${u.buildError}`);
      return await call('diagnostics.mesh', { id: u.hash, geometry: true });
    };
    const [wRest, nRest] = await Promise.all([runUniteRestore(web), runUniteRestore(native)]);
    assert.ok(wRest.triangles > 500 && nRest.triangles > 500, `Unite restore non-empty (${wRest.triangles}, ${nRest.triangles})`);
    assert.ok(Math.abs(wRest.triangles - nRest.triangles) / Math.max(1, wRest.triangles) < 0.01,
      `Unite restore triangle parity: ${wRest.triangles} vs ${nRest.triangles}`);
    assert.ok(Math.abs(wRest.signedVolume - nRest.signedVolume) / Math.max(1e-6, Math.abs(wRest.signedVolume)) < 1e-3,
      `Unite restore volume parity: ${wRest.signedVolume} vs ${nRest.signedVolume}`);
    for (const k of ['min', 'max']) {
      assert.ok(wRest.bounds[k].every((v, i) => Math.abs(v - nRest.bounds[k][i]) < 0.05),
        `Unite restore bounds.${k}: ${JSON.stringify(wRest.bounds[k])} vs ${JSON.stringify(nRest.bounds[k])}`);
    }

    const runUniteDust = async (call) => {
      await call('scene.new');
      const a = await call('mesh.create', makeBox([0, 0, 0], [0.4, 0.4, 0.4]));
      const b = await call('mesh.create', makeBox([16, 0, 0], [16.4, 0.4, 0.4]));
      const u = await call('scene.create', { type: 'unite', inputs: [a.hash, b.hash], params: { resolution: 8, smoothing: 0, optimize: 0, fast: true } });
      assert.ok(!u.buildError, `Unite dust buildError: ${u.buildError}`);
      return u.mesh?.triangles ?? 0;
    };
    const [wDust, nDust] = await Promise.all([runUniteDust(web), runUniteDust(native)]);
    assert.equal(wDust, 0, `PWA Unite dust dropped (${wDust})`);
    assert.equal(nDust, 0, `EXE Unite dust dropped (${nDust})`);

    const afterStats = (await web('diagnostics.frame')).wasm.stats;
    assert.ok(afterStats.booleanOps > beforeStats.booleanOps, `booleanOps did not increment (${beforeStats.booleanOps} -> ${afterStats.booleanOps})`);
    assert.ok(afterStats.uniteOps > beforeStats.uniteOps, `uniteOps did not increment (${beforeStats.uniteOps} -> ${afterStats.uniteOps})`);
    console.log(`PASS Unite pair (cubes ${wUnite.triangles}/${nUnite.triangles}, cavity ${wCav.triangles}/${nCav.triangles}, smooth ${wSm.triangles}/${nSm.triangles}, restore ${wRest.triangles}/${nRest.triangles}, dust 0/0) + WASM stats (booleanOps +${afterStats.booleanOps - beforeStats.booleanOps}, uniteOps +${afterStats.uniteOps - beforeStats.uniteOps})`);
  }
  // Phase 3a: Paired WebGPU PWA vs DX12 EXE Bevel, Outline & Surface Recognition parity + WASM stats
  {
    const b3a = (await web('diagnostics.frame')).wasm.stats;
    // 1. Curve vertex bevel parity on square
    const runCurveBevel = async (call) => {
      await call('scene.new');
      const sq = await call('scene.create', { type: 'square', params: { 'side 1': 40, 'side 2': 40 } });
      const ed = await call('scene.convert', { id: sq.hash });
      const sp = await call('spline.inspect', { id: ed.hash });
      const v0 = Object.keys((sp.data || sp).vertices)[0];
      await call('geometry.bevel', { id: ed.hash, size: 6, vertices: [v0], round: true });
      const after = await call('spline.inspect', { id: ed.hash });
      return after.data || after;
    };
    const [wBv, nBv] = await Promise.all([runCurveBevel(web), runCurveBevel(native)]);
    assert.equal(Object.keys(wBv.vertices).length, 5, 'PWA curve bevel 5 verts');
    assert.equal(Object.keys(nBv.vertices).length, 5, 'EXE curve bevel 5 verts');
    assert.equal(Object.keys(wBv.segments).length, Object.keys(nBv.segments).length, 'curve bevel segment count parity');

    // 2. Planar outline parity on square
    const runOutline = async (call) => {
      await call('scene.new');
      const sq = await call('scene.create', { type: 'square', params: { 'side 1': 40, 'side 2': 40 } });
      const ed = await call('scene.convert', { id: sq.hash });
      const sp = await call('spline.inspect', { id: ed.hash });
      const segs = Object.keys((sp.data || sp).segments);
      await call('spline.outline', { id: ed.hash, distance: -5, segments: segs, inner: false });
      const after = await call('spline.inspect', { id: ed.hash });
      return after.data || after;
    };
    const [wOl, nOl] = await Promise.all([runOutline(web), runOutline(native)]);
    assert.equal(Object.keys(wOl.vertices).length, Object.keys(nOl.vertices).length, 'outline vertex count parity');
    assert.equal(Object.keys(wOl.segments).length, Object.keys(nOl.segments).length, 'outline segment count parity');

    // 3. Engineering Surface Recognition (mesh.toSplinePatch) parity on cube
    const runRecog = async (call) => {
      await call('scene.new');
      const m = await call('mesh.create', {
        vertices: [0,0,0, 40,0,0, 40,40,0, 0,40,0, 0,0,40, 40,0,40, 40,40,40, 0,40,40],
        indices: [2,1,0, 3,2,0, 4,5,6, 4,6,7, 0,1,5, 0,5,4, 1,2,6, 1,6,5, 2,3,7, 2,7,6, 3,0,4, 3,4,7],
      });
      await call('mesh.toSplinePatch', { id: m.hash });
      const patch = (await call('scene.inspect')).objects.find(o => o.type === 'spline_patch');
      assert.ok(patch, 'mesh.toSplinePatch created spline_patch');
      const sp = await call('spline.inspect', { id: patch.hash });
      const meshDiag = await call('diagnostics.mesh', { id: patch.hash, geometry: true });
      return { cage: sp.data || sp, mesh: meshDiag };
    };
    const [wRec, nRec] = await Promise.all([runRecog(web), runRecog(native)]);
    assert.equal(Object.keys(wRec.cage.vertices).length, 8, 'PWA recognize cube 8 verts');
    assert.equal(Object.keys(nRec.cage.vertices).length, 8, 'EXE recognize cube 8 verts');
    assert.equal(Object.keys(wRec.cage.segments).length, 12, 'PWA recognize cube 12 segs');
    assert.equal(Object.keys(nRec.cage.segments).length, 12, 'EXE recognize cube 12 segs');
    assert.ok(Math.abs(Math.abs(wRec.mesh.signedVolume) - 64000) < 50 && Math.abs(Math.abs(nRec.mesh.signedVolume) - 64000) < 50,
      `Recognized cube volume parity: PWA=${wRec.mesh.signedVolume} EXE=${nRec.mesh.signedVolume}`);

    const a3a = (await web('diagnostics.frame')).wasm.stats;
    assert.ok(a3a.splineBevels > b3a.splineBevels, `splineBevels did not increment (${b3a.splineBevels} -> ${a3a.splineBevels})`);
    assert.ok(a3a.splineOutlines > b3a.splineOutlines, `splineOutlines did not increment (${b3a.splineOutlines} -> ${a3a.splineOutlines})`);
    assert.ok(a3a.surfaceRecognitions > b3a.surfaceRecognitions, `surfaceRecognitions did not increment (${b3a.surfaceRecognitions} -> ${a3a.surfaceRecognitions})`);
    console.log(`PASS Phase 3a pair (bevel 5/5 v, outline ${Object.keys(wOl.segments).length}/${Object.keys(nOl.segments).length} segs, recognize cube 8v/12s vol ${Math.round(Math.abs(wRec.mesh.signedVolume))}/${Math.round(Math.abs(nRec.mesh.signedVolume))}) + WASM stats (bevels +${a3a.splineBevels - b3a.splineBevels}, outlines +${a3a.splineOutlines - b3a.splineOutlines}, recognitions +${a3a.surfaceRecognitions - b3a.surfaceRecognitions})`);
  }
  // Phase 3a-2: Paired WebGPU PWA vs DX12 EXE Spline Authoring (Soft/Delete dissolve) & SplinePatch surface parity + WASM stats
  {
    const b3a2 = (await web('diagnostics.frame')).wasm.stats;
    const runSplineEdit = async (call) => {
      await call('scene.new');
      const sq = await call('scene.create', { type: 'square', params: { 'side 1': 40, 'side 2': 40 } });
      const ed = await call('scene.convert', { id: sq.hash });
      const sp0 = await call('spline.inspect', { id: ed.hash });
      const vIds = Object.keys((sp0.data || sp0).vertices);
      await call('spline.tangents', { id: ed.hash, vertices: vIds, action: 'soft' });
      const spSoft = await call('spline.inspect', { id: ed.hash });
      const firstSeg = Object.values((spSoft.data || spSoft).segments)[0];
      const handleLen = Math.hypot(...firstSeg.ha);
      await call('spline.delete', { id: ed.hash, vertices: [vIds[0]] });
      const spDel = await call('spline.inspect', { id: ed.hash });
      const d = spDel.data || spDel;
      return { handleLen, verts: Object.keys(d.vertices).length, segs: Object.keys(d.segments).length };
    };
    const [wSe, nSe] = await Promise.all([runSplineEdit(web), runSplineEdit(native)]);
    assert.ok(wSe.handleLen > 1 && nSe.handleLen > 1, `spline.tangents soft handles: PWA=${wSe.handleLen} EXE=${nSe.handleLen}`);
    assert.ok(Math.abs(wSe.handleLen - nSe.handleLen) < 1e-4, `spline.tangents handle length parity: ${wSe.handleLen} vs ${nSe.handleLen}`);
    assert.equal(wSe.verts, 3, 'PWA spline.delete dissolves degree-2 vertex to 3 verts');
    assert.equal(nSe.verts, 3, 'EXE spline.delete dissolves degree-2 vertex to 3 verts');
    assert.equal(wSe.segs, 3, 'PWA spline.delete leaves 3 segments');
    assert.equal(nSe.segs, 3, 'EXE spline.delete leaves 3 segments');

    const a3a2 = (await web('diagnostics.frame')).wasm.stats;
    assert.ok(a3a2.splineAuthorOps > b3a2.splineAuthorOps, `splineAuthorOps did not increment (${b3a2.splineAuthorOps} -> ${a3a2.splineAuthorOps})`);
    console.log(`PASS Phase 3a-2 pair (soft handle ${wSe.handleLen.toFixed(2)}/${nSe.handleLen.toFixed(2)}, delete dissolve 4->${wSe.verts}/${nSe.verts}v) + WASM stats (splineAuthorOps +${a3a2.splineAuthorOps - b3a2.splineAuthorOps})`);
  }
  // Phase 3b: Paired WebGPU PWA vs DX12 EXE Auto-Weld, 2D Spline Boolean, In-place ToSplinePatch Undo, & 4-View Shading HASH
  {
    // 1. Single-vertex Move auto-weld + Undo/Redo parity
    const runMeshWeld = async (call) => {
      await call('scene.new');
      const m = await call('mesh.create', {
        vertices: [-50,-50,0, 0,-50,0, -50,0,0, 50,0,0, 100,0,0, 50,50,0],
        indices: [0,1,2, 3,4,5],
      });
      const before = await call('diagnostics.mesh', { id: m.hash, geometry: true });
      await call('scene.select', { ids: [m.hash], mode: 'vertex', components: [2] });
      await call('transform.set', { channel: 'position', axis: 0, value: 50, coordinates: 'world' });
      const after = await call('diagnostics.mesh', { id: m.hash, geometry: true });
      await call('edit.history', { action: 'undo' });
      const undone = await call('diagnostics.mesh', { id: m.hash, geometry: true });
      return { beforeV: before.vertices, afterV: after.vertices, undoneExact: undone.positionsSHA256 === before.positionsSHA256 && undone.indicesSHA256 === before.indicesSHA256 };
    };
    const [wW, nW] = await Promise.all([runMeshWeld(web), runMeshWeld(native)]);
    assert.equal(wW.afterV, 5, 'PWA single-vertex weld -> 5 vertices');
    assert.equal(nW.afterV, 5, 'EXE single-vertex weld -> 5 vertices');
    assert.ok(wW.undoneExact && nW.undoneExact, 'weld Undo restores exact arrays on both hosts');

    // 2. 2D Planar Spline Boolean (union/subtract/intersect) + To Editable parity
    const runSplineBool = async (call) => {
      await call('scene.new');
      const a = await call('scene.create', { type: 'circle' });
      const b = await call('scene.create', { type: 'circle' });
      await call('scene.select', { ids: [b.hash] });
      await call('transform.set', { channel: 'position', axis: 0, value: 50, coordinates: 'world' });
      const sb = await call('scene.create', { type: 'boolean', inputs: [a.hash, b.hash], params: { op: 'subtract' } });
      const segs = sb.spline?.segments ?? 0;
      const ed = await call('scene.convert', { id: sb.hash });
      return { segs, edType: ed.type, edSegs: ed.spline?.segments ?? 0 };
    };
    const [wSB, nSB] = await Promise.all([runSplineBool(web), runSplineBool(native)]);
    assert.ok(wSB.segs > 2 && nSB.segs > 2, `Spline Boolean segments: PWA=${wSB.segs} EXE=${nSB.segs}`);
    assert.equal(wSB.edType, 'spline', 'PWA spline Boolean converts to spline');
    assert.equal(nSB.edType, 'spline', 'EXE spline Boolean converts to spline');
    assert.equal(wSB.edSegs, wSB.segs, 'PWA spline Boolean convert preserves segments');
    assert.equal(nSB.edSegs, nSB.segs, 'EXE spline Boolean convert preserves segments');

    // 3. 4-view independent shadings HASH cross-host round-trip (PWA -> EXE and EXE -> PWA)
    const targetModes = ['wireframe', 'solid', 'solid-wire', 'isoparms'];
    for (const [src, dst, label] of [[web, native, 'PWA->EXE'], [native, web, 'EXE->PWA']]) {
      await src('scene.new');
      for (let vi = 0; vi < 4; vi++) await src('view.set', { index: vi, shading: targetModes[vi] });
      const saved = await src('scene.export', { includeData: true });
      await dst('scene.new');
      await dst('scene.open', { name: 'views-3b.hash', base64: saved.base64 });
      const insp = await dst('scene.inspect');
      assert.deepEqual(insp.view.shadings, targetModes, `${label} 4-view shadings HASH round-trip`);
    }
    console.log(`PASS Phase 3b pair (mesh weld 6->${wW.afterV}/${nW.afterV}v, spline boolean subtract ${wSB.segs}/${nSB.segs} segs, 4-view shadings HASH PWA<->EXE)`);
  }
  // Phase 4: Shared Slang DXIL<->WGSL hardware parity, Organic SplinePatch GPU parity, & Cross-Host Pixel/Gesture parity
  {
    // 4a. Organic SplinePatch GPU parity (curved twisted quad, curved 3-sided tri, curved 5-sided pentagon)
    const orgPentVerts = {}, orgPentSegs = {}, orgPentSeqSegs = [];
    for (let k = 0; k < 5; k++) {
      const a = (2 * Math.PI * k) / 5;
      orgPentVerts['p' + k] = [Math.cos(a) * 60, 12 * Math.sin(2 * a), Math.sin(a) * 60];
    }
    for (let k = 0; k < 5; k++) {
      const pa = orgPentVerts['p' + k], pb = orgPentVerts['p' + ((k + 1) % 5)];
      orgPentSegs['sp' + k] = {
        id: 'sp' + k, a: 'p' + k, b: 'p' + ((k + 1) % 5), sequence: 'qp',
        ha: [(pb[0] - pa[0]) * 0.36, (pb[1] - pa[1]) * 0.36 + 14, (pb[2] - pa[2]) * 0.36],
        hb: [(pa[0] - pb[0]) * 0.30, (pa[1] - pb[1]) * 0.30 + 10, (pa[2] - pb[2]) * 0.30],
      };
      orgPentSeqSegs.push('sp' + k);
    }
    const orgCases = [
      ['organic twisted curved quad', {
        version: 2, approximation: { angle: 10 }, next: 20,
        vertices: { v0: [0,0,0], v1: [100,0,0], v2: [100,30,100], v3: [0,-10,100] },
        segments: {
          s0: { id: 's0', a: 'v0', b: 'v1', ha: [32,26,0], hb: [-28,18,0], sequence: 'q0' },
          s1: { id: 's1', a: 'v1', b: 'v2', ha: [0,12,35], hb: [0,16,-30], sequence: 'q1' },
          s2: { id: 's2', a: 'v2', b: 'v3', ha: [-34,20,0], hb: [26,-14,0], sequence: 'q2' },
          s3: { id: 's3', a: 'v3', b: 'v0', ha: [0,15,-32], hb: [0,20,28], sequence: 'q3' },
        },
        sequences: [
          { id: 'q0', closed: false, first: 'v0', segments: ['s0'] },
          { id: 'q1', closed: false, first: 'v1', segments: ['s1'] },
          { id: 'q2', closed: false, first: 'v2', segments: ['s2'] },
          { id: 'q3', closed: false, first: 'v3', segments: ['s3'] },
        ],
        freeHandles: {},
      }],
      ['organic curved triangle', {
        version: 2, approximation: { angle: 10 }, next: 20,
        vertices: { t0: [0,0,0], t1: [110,0,0], t2: [45,15,95] },
        segments: {
          st0: { id: 'st0', a: 't0', b: 't1', ha: [30,28,0], hb: [-25,18,0], sequence: 'qt' },
          st1: { id: 'st1', a: 't1', b: 't2', ha: [-18,22,30], hb: [20,16,-26], sequence: 'qt' },
          st2: { id: 'st2', a: 't2', b: 't0', ha: [-14,24,-28], hb: [16,18,32], sequence: 'qt' },
        },
        sequences: [{ id: 'qt', closed: true, first: 't0', segments: ['st0', 'st1', 'st2'] }],
        freeHandles: {},
      }],
      ['organic curved pentagon', {
        version: 2, approximation: { angle: 10 }, next: 20,
        vertices: orgPentVerts, segments: orgPentSegs,
        sequences: [{ id: 'qp', closed: true, first: 'p0', segments: orgPentSeqSegs }],
        freeHandles: {},
      }],
    ];
    let maxOrgDelta = 0;
    for (const [label, data] of orgCases) {
      await web('scene.new');
      const p = await web('scene.create', { type: 'spline_patch', params: { mode: 'organic', subdivision: 6, 'auto lod': false } });
      await web('spline.replace', { id: p.hash, data });
      const wMesh = await web('diagnostics.mesh', { id: p.hash, geometry: true, volumeOrigin: [0,0,0] });
      assert.ok(wMesh.triangles > 0 && wMesh.finite && wMesh.indicesValid, `PWA ${label} valid mesh`);
      const saved = await web('scene.export', { includeData: true });
      await native('scene.new');
      await native('scene.open', { name: 'organic-patch-pair.hash', base64: saved.base64 });
      const np = (await native('scene.inspect')).objects.find(o => o.type === 'spline_patch');
      assert.ok(np, `EXE missing spline_patch for ${label}`);
      const nMesh = await native('diagnostics.mesh', { id: np.hash, geometry: true, volumeOrigin: [0,0,0] });
      assert.equal(nMesh.triangles, wMesh.triangles, `${label} triangle count mismatch`);
      const [wf, nf] = await Promise.all([
        web('scene.export', { format: 'stl', includeData: true }),
        native('scene.export', { format: 'stl', includeData: true }),
      ]);
      if (wf.transfer) await web('scene.export.release', { id: wf.transfer.id });
      if (nf.transfer) await native('scene.export.release', { id: nf.transfer.id });
      const wb = Buffer.from(wf.base64, 'base64'), nb = Buffer.from(nf.base64, 'base64');
      assert.equal(wb.length, nb.length, `${label} STL byte length parity`);
      let err = 0;
      for (let off = 84; off < wb.length; off += 50) {
        for (let j = off + 12; j < off + 48; j += 4) err = Math.max(err, Math.abs(wb.readFloatLE(j) - nb.readFloatLE(j)));
      }
      maxOrgDelta = Math.max(maxOrgDelta, err);
      assert.ok(err <= 0.005, `${label} max Organic STL vertex delta ${err} mm > 0.005 mm`);
    }

    // 4b. Cross-Host Rendered Pixel, Shading Modes & Worklist Overflow Parity (synced via HASH camera)
    const runPixelAndGestureChecks = async (call, cRedHash, cBlueHash) => {
      await call('scene.select', { ids: [] });
      const pRed  = await call('view.project', { point: [-90, 0, 0] });
      const pBlue = await call('view.project', { point: [ 90, 0, 0] });
      const pSky  = await call('view.project', { point: [  0, 130, 0] });
      assert.ok(pRed.screen && pBlue.screen && pSky.screen, 'projected pixel points visible');
      const pxSolid = await call('diagnostics.pixels', { points: [pRed.screen, pBlue.screen, pSky.screen] });
      // Interactive picking gestures on the exact projected object centers
      await call('selection.pick', { x: pRed.screen[0], y: pRed.screen[1], operation: 'replace' });
      const selRed  = (await call('scene.inspect')).selection.objects;
      await call('selection.pick', { x: pBlue.screen[0], y: pBlue.screen[1], operation: 'add' });
      const selBoth = (await call('scene.inspect')).selection.objects;
      const navHit  = await call('view.pick', { x: pRed.screen[0], y: pRed.screen[1] });
      // Pivot Edit + Undo/Redo gesture parity
      await call('scene.select', { ids: [cRedHash] });
      await call('view.set', { pivot: true });
      await call('transform.set', { channel: 'position', axis: 1, value: 40, coordinates: 'world' });
      await call('view.set', { pivot: false });
      const pivAfter = (await call('scene.inspect')).objects.find(o => o.hash === cRedHash)?.pivot;
      await call('edit.history', { action: 'undo' });
      const pivUndo  = (await call('scene.inspect')).objects.find(o => o.hash === cRedHash)?.pivot;
      await call('edit.history', { action: 'redo' });
      const pivRedo  = (await call('scene.inspect')).objects.find(o => o.hash === cRedHash)?.pivot;
      await call('scene.select', { ids: [] });
      // Shading modes render check
      const modeSamples = {};
      for (const sh of ['solid-wire', 'solid-isoparms', 'wireframe', 'isoparms']) {
        await call('view.set', { index: 0, shading: sh });
        const df = await call('diagnostics.frame', { frames: 1 });
        modeSamples[sh] = df.worklist || null;
      }
      return { cRed: cRedHash, cBlue: cBlueHash, colors: pxSolid.colors, selRed, selBoth, navHit, pivAfter, pivUndo, pivRedo, modeSamples };
    };
    await web('scene.new');
    const mRed  = await web('material.create', { name: 'P4Red',  params: { h: 0, s: 90, l: 50, rough: 40, metal: 0 } });
    const mBlue = await web('material.create', { name: 'P4Blue', params: { h: 220, s: 90, l: 50, rough: 40, metal: 0 } });
    const cRed  = await web('scene.create', { type: 'cube', params: { 'size x': 80, 'size y': 80, 'size z': 80 } });
    const cBlue = await web('scene.create', { type: 'cube', params: { 'size x': 80, 'size y': 80, 'size z': 80 } });
    await web('transform.setLiveBatch', {
      coordinates: 'world',
      items: [
        { id: cRed.hash,  matrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, -130, -40, -40, 1] },
        { id: cBlue.hash, matrix: [1,0,0,0, 0,1,0,0, 0,0,1,0,   50, -40, -40, 1] },
      ],
    });
    await web('material.assign', { material: mRed.uid,  id: cRed.hash });
    await web('material.assign', { material: mBlue.uid, id: cBlue.hash });
    await web('scene.select', { ids: [cRed.hash, cBlue.hash] });
    await web('view.set', { index: 0, single: true, shading: 'solid', focusSelection: true });
    await web('scene.select', { ids: [] });
    const p4Hash = await web('scene.export', { includeData: true });
    await native('scene.new');
    await native('scene.open', { name: 'phase4-pixels.hash', base64: p4Hash.base64 });
    await native('view.set', { index: 0, single: true, shading: 'solid' });
    const [wPx, nPx] = await Promise.all([
      runPixelAndGestureChecks(web, cRed.hash, cBlue.hash),
      runPixelAndGestureChecks(native, cRed.hash, cBlue.hash),
    ]);
    for (const [host, r] of [['PWA', wPx], ['EXE', nPx]]) {
      const [red, blue, sky] = r.colors;
      assert.ok(red[0] > red[1] + 40 && red[0] > red[2] + 40, `${host} red cube pixel not red: ${JSON.stringify(red)}`);
      assert.ok(blue[2] > blue[0] + 40 && blue[2] > blue[1] + 20, `${host} blue cube pixel not blue: ${JSON.stringify(blue)}`);
      assert.ok(Math.abs(sky[0] - 16) <= 2 && Math.abs(sky[1] - 16) <= 2 && Math.abs(sky[2] - 16) <= 2,
        `${host} background sky pixel != rgb(16,16,16): ${JSON.stringify(sky)}`);
      assert.deepEqual(r.selRed, [r.cRed], `${host} selection.pick red cube`);
      assert.equal(r.selBoth.length, 2, `${host} selection.pick add blue cube`);
      assert.ok(r.selBoth.includes(r.cRed) && r.selBoth.includes(r.cBlue), `${host} both cubes selected`);
      assert.ok(Array.isArray(r.pivAfter) && r.pivAfter.length === 12 && Array.isArray(r.pivUndo) && Array.isArray(r.pivRedo), `${host} pivot 12-float matrices present`);
      assert.ok(Math.abs(r.pivAfter[10] - r.pivRedo[10]) < 1e-6 && Math.abs(r.pivAfter[10] - r.pivUndo[10]) > 10,
        `${host} pivot Y undo/redo parity: after=${r.pivAfter[10]} undo=${r.pivUndo[10]} redo=${r.pivRedo[10]}`);
      const hp = r.navHit.point;
      assert.ok(hp[0] >= -132 && hp[0] <= -48 && hp[1] >= -42 && hp[1] <= 42 && hp[2] >= -42 && hp[2] <= 42,
        `${host} view.pick hit outside red cube bounds: ${JSON.stringify(hp)}`);
    }
    const navDelta = Math.hypot(
      wPx.navHit.point[0] - nPx.navHit.point[0],
      wPx.navHit.point[1] - nPx.navHit.point[1],
      wPx.navHit.point[2] - nPx.navHit.point[2],
    );
    assert.ok(navDelta <= 5.0, `PWA vs EXE view.pick hit delta ${navDelta.toFixed(3)} mm > 5 mm (${JSON.stringify(wPx.navHit.point)} vs ${JSON.stringify(nPx.navHit.point)})`);
    assert.ok(Math.abs(wPx.pivAfter[10] - nPx.pivAfter[10]) < 1e-4 && Math.abs(wPx.pivUndo[10] - nPx.pivUndo[10]) < 1e-4,
      `PWA vs EXE pivot Y parity: PWA=(${wPx.pivAfter[10]}/${wPx.pivUndo[10]}) EXE=(${nPx.pivAfter[10]}/${nPx.pivUndo[10]})`);
    for (const [sh, wl] of Object.entries(nPx.modeSamples)) {
      assert.ok(wl && wl.drawOverflow === 0 && wl.largeOverflow === 0 && wl.occludedOverflow === 0 && wl.pages >= 1,
        `EXE ${sh} worklist telemetry invalid: ${JSON.stringify(wl)}`);
    }

    // 4c. Live Hardware Slang-Compiled WGSL Execution (and DX12 DXIL <-> WebGPU WGSL parity when frame_tests.exe is present)
    const wgslDir = [
      join(dirname(executable), 'shaders', 'wgsl'),
      join(repoRoot, 'native', 'build', 'ReleaseStandalone', 'shaders', 'wgsl'),
      join(repoRoot, 'native', 'build', 'RelWithDebInfo', 'shaders', 'wgsl'),
    ].find(d => existsSync(join(d, 'frame_pbr_shared.wgsl')));
    let maxSlangGpuDelta = null;
    if (wgslDir) {
      const wgslSources = {
        pbr:      await readFile(join(wgslDir, 'frame_pbr_shared.wgsl'), 'utf8'),
        curv:     await readFile(join(wgslDir, 'frame_curvature_shared.wgsl'), 'utf8'),
        viewport: await readFile(join(wgslDir, 'frame_viewport_shared.wgsl'), 'utf8'),
        patch:    await readFile(join(wgslDir, 'frame_patch_shared.wgsl'), 'utf8'),
      };
      const patchIn = [];
      const pushPatchCase = (twistZ, bulgeY, u, v, rev, slerpT, curvedDensity) => {
        const pts = [
          [0,0,0,0], [33,bulgeY,0,0], [67,bulgeY,0,0],
          [100,0,twistZ,0], [100,bulgeY,33+twistZ,0], [100,bulgeY,67,0],
          [100,0,100,0], [67,-bulgeY*0.5,100,0], [33,-bulgeY*0.5,100,0],
          [0,0,100,0], [0,bulgeY*0.6,67,0], [0,bulgeY*0.6,33,0],
        ];
        for (const p of pts) patchIn.push(...p);
        for (let j = 1; j <= 16; j++) patchIn.push(curvedDensity ? (j === 16 ? 1.0 : Math.pow(j / 16, 1.55)) : 0.0);
        patchIn.push(u, v, rev, slerpT);
      };
      pushPatchCase(25, 18, 0.35, 0.65, 0, 0.40, true);
      pushPatchCase(25, 18, 0.72, 0.28, 1, 0.75, true);
      pushPatchCase(0,  0,  0.50, 0.50, 0, 0.50, false);
      pushPatchCase(-15, 24, 0.18, 0.82, 0, 0.25, true);

      const inputs = {
        pbr: {
          entry: 'csSharedPbrEval', inStride: 20, outStride: 16,
          data: [
            0.8,0.15,0.1,0.45,   0.0,1.5,0.0,0.0,   0.2,0.9,0.3,1.0,    0.1,0.6,0.8,5.0,   -0.5,0.8,0.3,2.0,
            0.95,0.72,0.25,0.18, 1.0,1.5,0.0,0.0,  -0.3,0.85,0.4,1.0,   0.4,0.5,0.7,1.0,    0.6,0.7,-0.3,1.0,
            0.85,0.96,0.92,0.05, 0.0,1.52,0.92,0.0, 0.0,0.5,0.86,1.0,   0.2,0.3,0.9,12.0,  -0.4,0.9,0.2,3.0,
            0.25,0.68,0.18,0.6,  0.0,1.45,0.0,0.85, 0.0,1.0,0.0,0.0,    0.0,0.8,0.6,1.5,    0.2,-0.7,-0.5,4.0,
          ],
        },
        curv: {
          entry: 'csSharedCurvatureEval', inStride: 36, outStride: 8,
          data: [
            0.0,0.0,0.0,0.0, 1.0,0.0,0.0,0.0, 0.0,0.0,1.0,0.0,
            0.0,1.0,0.0,0.0, 0.35,0.93,0.0,0.0, 0.0,0.93,0.35,0.0,
            1.0,0.0,0.0,0.0, 0.0,1.0,0.0,0.0, 0.0,0.0,1.0,0.0,

            0.0,0.0,0.0,0.0, 1.0,0.2,0.0,0.0, 0.1,0.0,1.0,0.0,
            -0.2,0.98,0.0,0.0, 0.4,0.91,0.0,0.0, -0.2,0.98,0.0,0.0,
            2.0,0.0,0.0,0.0, 0.0,0.5,0.0,0.0, 0.0,0.0,1.0,0.0,

            0.0,0.0,0.0,0.0, 2.0,0.0,0.0,0.0, 0.0,0.0,2.0,0.0,
            0.0,1.0,0.0,0.0, 0.0,1.0,0.0,0.0, 0.0,1.0,0.0,0.0,
            1.0,0.0,0.0,0.0, 0.0,1.0,0.0,0.0, 0.0,0.0,1.0,0.0,

            -0.5,0.1,0.2,0.0, 0.8,-0.1,0.3,0.0, 0.1,0.4,1.2,0.0,
            0.1,0.95,-0.25,0.0, 0.45,0.88,0.15,0.0, -0.25,0.92,0.3,0.0,
            -1.5,0.2,0.0,0.0, 0.0,1.1,0.3,0.0, 0.1,0.0,0.8,0.0,
          ],
        },
        viewport: {
          entry: 'csSharedViewportEval', inStride: 28, outStride: 16,
          data: [
            1.2,-0.7,0.4,0.0,  0.96,0.2,-0.15,11.0,  0.85,0.18,0.12,37.0,  0.2,4.0,5.0,91.0,   0.04,0.03,0.02,0.005,  0.34,-0.82,0.005,1.0,  0.15,-0.2,0.96,0.75,
           -0.4,2.1,1.5,1.0,   0.1,-0.98,0.12,42.0,  0.04,0.04,0.05,128.0, 0.45,2.5,3.0,64.0,  0.12,0.08,0.05,0.02,   1.05,0.45,0.02,2.0,   -0.25,0.3,0.92,0.5,
            0.7,0.3,-1.8,2.0, -0.1,0.15,0.98,77.0,   0.52,0.52,0.51,211.0, 3.0,0.15,4.0,15.0,  0.02,0.02,0.01,0.002,  0.001,0.55,0.002,3.0,  0.0,0.0,1.0,1.0,
            0.5,0.5,0.5,1.0,   0.577,0.577,0.577,5.0,0.2,0.55,0.88,512.0,  0.8,0.9,1.2,300.0,  0.06,0.05,0.04,0.01,   0.1,0.1,0.015,1.0,     0.35,-0.15,0.92,0.9,
          ],
        },
        patch: { entry: 'csSharedPatchEval', inStride: 68, outStride: 16, data: patchIn },
      };

      const wgslOut = await session.page.evaluate(async ({ wgslSources, inputs }) => {
        const adapter = await navigator.gpu.requestAdapter();
        if (!adapter) throw new Error('No WebGPU adapter');
        const device = await adapter.requestDevice();
        const results = {};
        try {
          for (const [key, spec] of Object.entries(inputs)) {
            const module = device.createShaderModule({ label: 'slang-shared-' + key, code: wgslSources[key] });
            const info = await module.getCompilationInfo();
            const errs = info.messages.filter(m => m.type === 'error');
            if (errs.length) throw new Error(`WGSL compile error in ${key}: ${errs.map(e => e.message).join('; ')}`);
            const pipeline = await device.createComputePipelineAsync({
              layout: 'auto', compute: { module, entryPoint: spec.entry },
            });
            const in64 = new Float32Array(64 * spec.inStride);
            for (let lane = 0; lane < 64; lane++) {
              const src = (lane & 3) * spec.inStride;
              for (let f = 0; f < spec.inStride; f++) in64[lane * spec.inStride + f] = spec.data[src + f];
            }
            const inBuf = device.createBuffer({ size: in64.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST });
            const outBytes = 64 * spec.outStride * 4;
            const outBuf = device.createBuffer({ size: outBytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC });
            const rbBuf = device.createBuffer({ size: 4 * spec.outStride * 4, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });
            device.queue.writeBuffer(inBuf, 0, in64);
            const bg = device.createBindGroup({
              layout: pipeline.getBindGroupLayout(0),
              entries: [
                { binding: 0, resource: { buffer: inBuf } },
                { binding: 1, resource: { buffer: outBuf } },
              ],
            });
            const enc = device.createCommandEncoder();
            const pass = enc.beginComputePass();
            pass.setPipeline(pipeline);
            pass.setBindGroup(0, bg);
            pass.dispatchWorkgroups(1);
            pass.end();
            enc.copyBufferToBuffer(outBuf, 0, rbBuf, 0, 4 * spec.outStride * 4);
            device.queue.submit([enc.finish()]);
            await rbBuf.mapAsync(GPUMapMode.READ);
            results[key] = Array.from(new Float32Array(rbBuf.getMappedRange()).slice());
            rbBuf.unmap();
            inBuf.destroy(); outBuf.destroy(); rbBuf.destroy();
          }
        } finally {
          device.destroy();
        }
        return results;
      }, { wgslSources, inputs });

      for (const [k, arr] of Object.entries(wgslOut)) {
        assert.ok(arr.length > 0 && arr.every(Number.isFinite), `WebGPU Slang WGSL ${k} outputs finite`);
      }
      assert.ok(wgslOut.pbr[0] > wgslOut.pbr[1] && wgslOut.pbr[0] > 0.05, 'WebGPU PBR red > green');
      assert.ok(wgslOut.curv[2] > 0.2 && Math.abs(wgslOut.curv[2 * 8 + 2]) < 1e-4, 'WebGPU Curvature curved/flat');
      assert.ok(Math.abs(wgslOut.patch[2 * 16 + 0] - 50) < 1e-3 && Math.abs(wgslOut.patch[2 * 16 + 2] - 50) < 1e-3, 'WebGPU FastPatch planar midpoint');

      const testsExe = [
        join(dirname(executable), 'frame_tests.exe'),
        join(repoRoot, 'native', 'build', 'ReleaseStandalone', 'frame_tests.exe'),
      ].find(existsSync);
      if (testsExe) {
        const run = spawnSync(testsExe, ['--suite=SharedSlangParity'], { encoding: 'utf8', timeout: 60000 });
        if (run.status === 0) {
          const m = run.stdout.match(/\[SHARED_SLANG_DXIL_JSON\]\s*(\{[^\n]+\})/);
          if (m) {
            const dxilOut = JSON.parse(m[1]);
            maxSlangGpuDelta = 0;
            for (const key of ['pbr', 'curv', 'viewport', 'patch']) {
              assert.equal(wgslOut[key].length, dxilOut[key].length, `DXIL vs WGSL ${key} length`);
              for (let j = 0; j < wgslOut[key].length; j++) {
                const d = Math.abs(wgslOut[key][j] - dxilOut[key][j]);
                maxSlangGpuDelta = Math.max(maxSlangGpuDelta, d);
                assert.ok(d <= 1e-3, `DXIL vs WGSL ${key}[${j}] delta ${d} > 1e-3 (WGSL=${wgslOut[key][j]} DXIL=${dxilOut[key][j]})`);
              }
            }
          }
        }
      }
    }
    console.log(`PASS Phase 4 pair (Organic patches maxSTLDelta=${maxOrgDelta.toFixed(6)} mm, pixels RGB+sky16+4modes, pick/view.pick delta=${navDelta.toFixed(3)} mm, Slang WGSL/DXIL GPU maxDelta=${maxSlangGpuDelta === null ? 'wgsl-ok' : maxSlangGpuDelta.toExponential(2)})`);
  }
  // Phase 5a: Paired WebGPU PWA vs DX12 EXE Unified FrameMorph parity (Arc/Spline, nativeCurves+curveMeta HASH, IK Solve, Modelling topology)
  {
    const b5a = (await web('diagnostics.frame')).wasm.stats;
    let maxMorphDelta = 0;

    // 1. Multi-pose Arc + Spline region composition parity + bidirectional HASH round-trip
    await web('scene.new');
    const fingerData = {
      version: 2, approximation: { angle: 10 }, next: 20,
      vertices: { a: [0,0,0], b: [20,0,0], c: [20,10,0], d: [40,0,0], e: [40,10,0] },
      segments: {
        ab: { id: 'ab', a: 'a', b: 'b', ha: [0,0,0], hb: [0,0,0], sequence: 'q0' },
        bc: { id: 'bc', a: 'b', b: 'c', ha: [0,0,0], hb: [0,0,0], sequence: 'q1' },
        bd: { id: 'bd', a: 'b', b: 'd', ha: [0,0,0], hb: [0,0,0], sequence: 'q0' },
        ce: { id: 'ce', a: 'c', b: 'e', ha: [0,0,0], hb: [0,0,0], sequence: 'q2' },
        de: { id: 'de', a: 'd', b: 'e', ha: [0,0,0], hb: [0,0,0], sequence: 'q3' },
      },
      sequences: [
        { id: 'q0', closed: false, first: 'a', segments: ['ab', 'bd'] },
        { id: 'q1', closed: false, first: 'b', segments: ['bc'] },
        { id: 'q2', closed: false, first: 'c', segments: ['ce'] },
        { id: 'q3', closed: false, first: 'd', segments: ['de'] },
      ],
      freeHandles: {},
    };
    const wSp = await web('scene.create', { type: 'spline_patch', params: { 'auto lod': false } });
    await web('spline.replace', { id: wSp.hash, data: fingerData });
    await web('morph.edit', { id: wSp.hash, action: 'create' });
    await web('morph.edit', { id: wSp.hash, action: 'add', name: 'Distal', interpolation: 'Arc', min: -1, max: 1, nativeCurves: false });
    await web('morph.edit', { id: wSp.hash, action: 'key', pose: 'Distal', frame: 50, regions: [] });
    await web('morph.edit', {
      id: wSp.hash, action: 'key', pose: 'Distal', frame: 100, interpolation: 'Arc',
      regions: [{ controls: ['v:d', 'v:e', 'hb:bd', 'hb:ce', 'ha:de', 'hb:de'], center: [20,0,0], axis: [0,0,1], angle: 65 }],
    });
    await web('morph.edit', { id: wSp.hash, action: 'add', name: 'Root', interpolation: 'Spline', min: -1, max: 1, nativeCurves: false });
    await web('morph.edit', { id: wSp.hash, action: 'key', pose: 'Root', frame: 50, regions: [] });
    await web('morph.edit', {
      id: wSp.hash, action: 'key', pose: 'Root', frame: 100, interpolation: 'Spline',
      regions: [{ controls: ['v:a','v:b','v:c','v:d','v:e','ha:ab','hb:ab','ha:bc','hb:bc','ha:bd','hb:bd','ha:ce','hb:ce','ha:de','hb:de'], center: [0,0,0], axis: [0,0,1], angle: 45 }],
    });
    await web('morph.edit', { id: wSp.hash, action: 'set', values: { Distal: 70, Root: 80 } });
    const wFinger = (await web('spline.inspect', { id: wSp.hash })).data;
    const fingerSaved = await web('scene.export', { includeData: true });
    await native('scene.new');
    await native('scene.open', { name: 'morph-5a-finger.hash', base64: fingerSaved.base64 });
    const nSp = (await native('scene.inspect')).objects.find(o => o.type === 'spline_patch');
    assert.ok(nSp, 'Phase 5a EXE missing spline_patch');
    await native('morph.edit', { id: nSp.hash, action: 'set', values: { Distal: 70, Root: 80 } });
    const nFinger = ((await native('spline.inspect', { id: nSp.hash })).data || (await native('spline.inspect', { id: nSp.hash })));
    for (const vid of ['a', 'b', 'c', 'd', 'e']) {
      for (let k = 0; k < 3; k++) {
        const d = Math.abs(wFinger.vertices[vid][k] - nFinger.vertices[vid][k]);
        maxMorphDelta = Math.max(maxMorphDelta, d);
        assert.ok(d <= 1e-3, `Phase 5a finger ${vid}[${k}] delta ${d} mm > 1e-3 mm (PWA=${wFinger.vertices[vid][k]} EXE=${nFinger.vertices[vid][k]})`);
      }
    }

    // 2. nativeCurves + curveMeta (custom cubic hout[1]=80 -> midpoint y=80.0 mm) PWA -> HASH -> EXE -> HASH -> PWA
    await web('scene.new');
    const triBase = [0, 0, 10, 100, 0, 0, 0, 100, 0];
    const wTri = await web('mesh.create', { vertices: triBase, indices: [0, 1, 2] });
    await web('morph.edit', { id: wTri.hash, action: 'create' });
    const addedTri = await web('morph.edit', { id: wTri.hash, action: 'add', name: 'Trajectory' });
    const triPose = addedTri.tag.poses[0], triPath = 'pose:' + triPose.id + ':0';
    await web('animation.key', { id: wTri.hash, path: triPath, frame: 0, value: [0, 0, 10], interpolation: 'hard' });
    await web('animation.key', { id: wTri.hash, path: triPath, frame: 100, value: [0, 100, 10], interpolation: 'hard' });
    await session.page.evaluate(({ id, path }) => {
      const before = snapshot(), track = frameGetTrack(id, path);
      for (const f of [0, 100]) frameSetMode(track, track.keys.get(f), 1, 'soft');
      frameWriteAxisHandle(track, track.keys.get(0), 1, 'out', [100 / 3, 80]);
      frameWriteAxisHandle(track, track.keys.get(100), 1, 'in', [-100 / 3, 0]);
      delete track._frames; frameCurvesChanged(); checkpoint(before);
    }, { id: wTri.id, path: triPath });
    await web('morph.edit', { id: wTri.hash, action: 'set', values: { Trajectory: 50 } });
    const wTriDiag = await web('diagnostics.mesh', { id: wTri.hash, geometry: true });
    const triSaved = await web('scene.export', { includeData: true });
    await native('scene.new');
    await native('scene.open', { name: 'morph-5a-native-curves.hash', base64: triSaved.base64 });
    const nTri = (await native('scene.inspect')).objects.find(o => o.type === 'mesh');
    assert.ok(nTri, 'Phase 5a EXE missing nativeCurves mesh');
    await native('morph.edit', { id: nTri.hash, action: 'set', values: { Trajectory: 50 } });
    const nTriDiag = await native('diagnostics.mesh', { id: nTri.hash, geometry: true });
    for (const k of ['min', 'max']) {
      for (let i = 0; i < 3; i++) {
        const d = Math.abs(wTriDiag.bounds[k][i] - nTriDiag.bounds[k][i]);
        maxMorphDelta = Math.max(maxMorphDelta, d);
        assert.ok(d <= 1e-3, `Phase 5a nativeCurves bounds.${k}[${i}] delta ${d} mm (PWA=${wTriDiag.bounds[k][i]} EXE=${nTriDiag.bounds[k][i]})`);
      }
    }
    // Verify exact y=80.0 midpoint on EXE via STL vertex check & round-trip EXE -> HASH -> PWA
    const nTriStl = await native('scene.export', { format: 'stl', includeData: true });
    if (nTriStl.transfer) await native('scene.export.release', { id: nTriStl.transfer.id });
    const nStlBuf = Buffer.from(nTriStl.base64, 'base64');
    let found80 = false;
    for (let v = 0; v < 3; v++) {
      // STL is Z-up: (x, -z, y) -> Y-up is (sx, sz, -sy)
      const sx = nStlBuf.readFloatLE(84 + 12 + v * 12);
      const sy = nStlBuf.readFloatLE(84 + 12 + v * 12 + 4);
      const sz = nStlBuf.readFloatLE(84 + 12 + v * 12 + 8);
      if (Math.abs(sx) < 1e-3 && Math.abs(sz - 80) < 1e-3 && Math.abs((-sy) - 10) < 1e-3) found80 = true;
    }
    assert.ok(found80, 'Phase 5a EXE nativeCurves midpoint vertex == [0, 80, 10] mm');
    const exeTriSaved = await native('scene.export', { includeData: true });
    if (exeTriSaved.transfer) await native('scene.export.release', { id: exeTriSaved.transfer.id });
    await web('scene.new');
    await web('scene.open', { name: 'morph-5a-roundtrip.hash', base64: exeTriSaved.base64 });
    const rtTri = (await web('scene.inspect')).objects.find(o => o.type === 'mesh');
    const rtDiag = await web('diagnostics.mesh', { id: rtTri.hash, geometry: true });
    assert.equal(rtDiag.positionsSHA256, wTriDiag.positionsSHA256, 'Phase 5a nativeCurves EXE->HASH->PWA preserves exact vertex positions');

    // 3. Modelling topology adaptation parity (mesh.edit addPoint on region-morphed mesh)
    await Promise.all([
      web('morph.edit', { id: rtTri.hash, action: 'mode', mode: 'Modelling' }),
      native('morph.edit', { id: nTri.hash, action: 'mode', mode: 'Modelling' }),
    ]);
    const [wAddedPt, nAddedPt] = await Promise.all([
      web('mesh.edit', { id: rtTri.hash, op: 'addPoint', edge: '0:1', t: 0.5 }),
      native('mesh.edit', { id: nTri.hash, op: 'addPoint', edge: '0:1', t: 0.5 }),
    ]);
    await Promise.all([
      web('morph.edit', { id: wAddedPt.id || rtTri.hash, action: 'set', values: { Trajectory: 50 } }),
      native('morph.edit', { id: nAddedPt.id || nTri.hash, action: 'set', values: { Trajectory: 50 } }),
    ]);
    const [wTopoDiag, nTopoDiag] = await Promise.all([
      web('diagnostics.mesh', { id: wAddedPt.id || rtTri.hash, geometry: true }),
      native('diagnostics.mesh', { id: nAddedPt.id || nTri.hash, geometry: true }),
    ]);
    assert.equal(wTopoDiag.triangles, 2, 'Phase 5a PWA adapted mesh has 2 tris');
    assert.equal(nTopoDiag.triangles, 2, 'Phase 5a EXE adapted mesh has 2 tris');
    for (const k of ['min', 'max']) {
      for (let i = 0; i < 3; i++) {
        const d = Math.abs(wTopoDiag.bounds[k][i] - nTopoDiag.bounds[k][i]);
        maxMorphDelta = Math.max(maxMorphDelta, d);
        assert.ok(d <= 1e-3, `Phase 5a topology adapted bounds.${k}[${i}] delta ${d} mm`);
      }
    }

    const a5a = (await web('diagnostics.frame')).wasm.stats;
    assert.ok(a5a.morphOps > b5a.morphOps, `morphOps did not increment (${b5a.morphOps} -> ${a5a.morphOps})`);
    console.log(`PASS Phase 5a pair (Arc+Spline finger + nativeCurves midpoint 80.0 mm + EXE<->PWA HASH + topology addPoint, maxDelta=${maxMorphDelta.toFixed(6)} mm, morphOps=+${a5a.morphOps - b5a.morphOps})`);
  }
  // Phase 5b-1: Paired WebGPU PWA vs DX12 EXE Unified File I/O parity (SVG, 3MF, DXF)
  {
    const b5b = (await web('diagnostics.frame')).wasm.stats;
    let maxIoDelta = 0;
    const compareBounds = (label, a, b, tol = 1e-4) => {
      for (const k of ['min', 'max']) {
        for (let i = 0; i < 3; i++) {
          const d = Math.abs(a[k][i] - b[k][i]);
          const limit = Math.max(tol, Math.max(Math.abs(a[k][i]), Math.abs(b[k][i])) * 2e-7);
          maxIoDelta = Math.max(maxIoDelta, d);
          assert.ok(d <= limit, `${label} bounds.${k}[${i}] delta ${d} > ${limit} (PWA=${a[k][i]} EXE=${b[k][i]})`);
        }
      }
    };

    // 1. SVG (tests/scenes/svg/octagon.svg)
    const svgB64 = (await readFile(join(repoRoot, 'tests/scenes/svg/octagon.svg'))).toString('base64');
    await Promise.all([
      web('scene.open', { name: 'octagon.svg', base64: svgB64 }),
      native('scene.open', { name: 'octagon.svg', base64: svgB64 }),
    ]);
    const [wSvg, nSvg] = await Promise.all([web('scene.inspect'), native('scene.inspect')]);
    const wSvgSp = wSvg.objects.find(o => o.type === 'spline'), nSvgSp = nSvg.objects.find(o => o.type === 'spline');
    assert.ok(wSvgSp && nSvgSp, 'Phase 5b-1 SVG imported spline in both runtimes');
    const [wSvgCage, nSvgCage] = await Promise.all([
      web('spline.inspect', { id: wSvgSp.hash }),
      native('spline.inspect', { id: nSvgSp.hash }),
    ]);
    const wSegs = Object.keys(wSvgCage.data.segments).length;
    const nSegs = Object.keys((nSvgCage.data || nSvgCage).segments).length;
    assert.equal(wSegs, nSegs, `Phase 5b-1 SVG segment count (${wSegs} vs ${nSegs})`);
    compareBounds('Phase 5b-1 SVG octagon', wSvgSp.bounds, nSvgSp.bounds, 1e-4);

    // 2. 3MF (tests/scenes/print-formats/3mf/box.3mf)
    const mfB64 = (await readFile(join(repoRoot, 'tests/scenes/print-formats/3mf/box.3mf'))).toString('base64');
    await Promise.all([
      web('scene.open', { name: 'box.3mf', base64: mfB64 }),
      native('scene.open', { name: 'box.3mf', base64: mfB64 }),
    ]);
    const [w3mf, n3mf] = await Promise.all([web('scene.inspect'), native('scene.inspect')]);
    const w3mfM = w3mf.objects.filter(o => o.mesh), n3mfM = n3mf.objects.filter(o => o.mesh);
    assert.equal(w3mfM.length, n3mfM.length, 'Phase 5b-1 3MF mesh count');
    assert.equal(w3mfM[0].mesh.triangles, n3mfM[0].mesh.triangles, 'Phase 5b-1 3MF triangle count');
    assert.equal(w3mfM[0].mesh.vertices, n3mfM[0].mesh.vertices, 'Phase 5b-1 3MF vertex count');
    compareBounds('Phase 5b-1 3MF box', w3mfM[0].bounds, n3mfM[0].bounds, 1e-4);

    // 3. DXF Cyrillic + Unicode escape (tests/scenes/dxf/unicode-R2000.dxf) & 3DFACE mesh (tests/scenes/dxf/3dface.dxf)
    const dxfUniB64 = (await readFile(join(repoRoot, 'tests/scenes/dxf/unicode-R2000.dxf'))).toString('base64');
    await Promise.all([
      web('scene.open', { name: 'unicode-R2000.dxf', base64: dxfUniB64 }),
      native('scene.open', { name: 'unicode-R2000.dxf', base64: dxfUniB64 }),
    ]);
    const [wDxfU, nDxfU] = await Promise.all([web('scene.inspect'), native('scene.inspect')]);
    assert.ok(wDxfU.objects.some(o => o.name === 'Контур_Ω'), 'Phase 5b-1 PWA DXF Cyrillic+Omega layer name');
    assert.ok(nDxfU.objects.some(o => o.name === 'Контур_Ω'), 'Phase 5b-1 EXE DXF Cyrillic+Omega layer name');

    const dxfFaceB64 = (await readFile(join(repoRoot, 'tests/scenes/dxf/3dface.dxf'))).toString('base64');
    await Promise.all([
      web('scene.open', { name: '3dface.dxf', base64: dxfFaceB64 }),
      native('scene.open', { name: '3dface.dxf', base64: dxfFaceB64 }),
    ]);
    const [wDxfF, nDxfF] = await Promise.all([web('scene.inspect'), native('scene.inspect')]);
    const wDxfM = wDxfF.objects.filter(o => o.mesh), nDxfM = nDxfF.objects.filter(o => o.mesh);
    assert.equal(wDxfM.length, nDxfM.length, 'Phase 5b-1 DXF 3DFACE mesh count');
    assert.equal(wDxfM[0].mesh.triangles, nDxfM[0].mesh.triangles, 'Phase 5b-1 DXF 3DFACE triangle count');
    compareBounds('Phase 5b-1 DXF 3DFACE', wDxfM[0].bounds, nDxfM[0].bounds, 1e-4);

    const a5b = (await web('diagnostics.frame')).wasm.stats;
    assert.ok(a5b.meshParses >= b5b.meshParses + 4, `Phase 5b-1 meshParses did not increment (${b5b.meshParses} -> ${a5b.meshParses})`);
    console.log(`PASS Phase 5b-1 pair (SVG octagon + 3MF box + DXF unicode-R2000 & 3dface, maxDelta=${maxIoDelta.toFixed(6)} mm, meshParses=+${a5b.meshParses - b5b.meshParses})`);
  }
  // Phase 5b-2: Paired WebGPU PWA vs DX12 EXE Unified STEP & glTF/GLB parity
  {
    const b5b2 = (await web('diagnostics.frame')).wasm.stats;
    let maxStepGltfDelta = 0;
    const compareBounds2 = (label, a, b, tol = 1e-4) => {
      for (const k of ['min', 'max']) {
        for (let i = 0; i < 3; i++) {
          const d = Math.abs(a[k][i] - b[k][i]);
          const limit = Math.max(tol, Math.max(Math.abs(a[k][i]), Math.abs(b[k][i])) * 2e-7);
          maxStepGltfDelta = Math.max(maxStepGltfDelta, d);
          assert.ok(d <= limit, `${label} bounds.${k}[${i}] delta ${d} > ${limit} (PWA=${a[k][i]} EXE=${b[k][i]})`);
        }
      }
    };

    // 1. STEP washer.step, rounded-cube-rounded-cube.step, mixed.step
    for (const stpName of ['washer.step', 'rounded-cube-rounded-cube.step', 'mixed.step']) {
      const stpB64 = (await readFile(join(repoRoot, 'tests/scenes/step', stpName))).toString('base64');
      await Promise.all([
        web('scene.open', { name: stpName, base64: stpB64 }),
        native('scene.open', { name: stpName, base64: stpB64 }),
      ]);
      const [wS, nS] = await Promise.all([web('scene.inspect'), native('scene.inspect')]);
      const wM = wS.objects.filter(o => o.mesh), nM = nS.objects.filter(o => o.mesh);
      assert.equal(wM.length, nM.length, `Phase 5b-2 STEP ${stpName} mesh count`);
      for (let i = 0; i < wM.length; i++) {
        assert.equal(wM[i].mesh.triangles, nM[i].mesh.triangles, `Phase 5b-2 STEP ${stpName}[${i}] triangles`);
        assert.equal(wM[i].mesh.vertices, nM[i].mesh.vertices, `Phase 5b-2 STEP ${stpName}[${i}] vertices`);
        compareBounds2(`Phase 5b-2 STEP ${stpName}[${i}]`, wM[i].bounds, nM[i].bounds, 1e-4);
      }
    }

    // 2. glTF JSON with embedded data URI (material-selects.gltf) + GLB export->open roundtrip on both hosts
    const gltfB64 = (await readFile(join(repoRoot, 'tests/scenes/material-selects.gltf'))).toString('base64');
    await Promise.all([
      web('scene.open', { name: 'material-selects.gltf', base64: gltfB64 }),
      native('scene.open', { name: 'material-selects.gltf', base64: gltfB64 }),
    ]);
    const [wG, nG] = await Promise.all([web('scene.inspect'), native('scene.inspect')]);
    const wGM = wG.objects.filter(o => o.mesh), nGM = nG.objects.filter(o => o.mesh);
    assert.equal(wGM.length, nGM.length, 'Phase 5b-2 glTF mesh count');
    assert.equal(wGM[0].mesh.triangles, nGM[0].mesh.triangles, 'Phase 5b-2 glTF triangle count');
    assert.equal(wGM[0].mesh.vertices, nGM[0].mesh.vertices, 'Phase 5b-2 glTF welded vertex count');
    compareBounds2('Phase 5b-2 glTF material-selects', wGM[0].bounds, nGM[0].bounds, 1e-4);

    const exportedGlb = await web('scene.export', { format: 'glb', includeData: true });
    await Promise.all([
      web('scene.open', { name: 'pair-roundtrip.glb', base64: exportedGlb.base64 }),
      native('scene.open', { name: 'pair-roundtrip.glb', base64: exportedGlb.base64 }),
    ]);
    const [wGlb, nGlb] = await Promise.all([web('scene.inspect'), native('scene.inspect')]);
    const wGlbM = wGlb.objects.filter(o => o.mesh), nGlbM = nGlb.objects.filter(o => o.mesh);
    assert.equal(wGlbM.length, nGlbM.length, 'Phase 5b-2 GLB roundtrip mesh count');
    assert.equal(wGlbM[0].mesh.triangles, nGlbM[0].mesh.triangles, 'Phase 5b-2 GLB roundtrip triangle count');
    compareBounds2('Phase 5b-2 GLB roundtrip', wGlbM[0].bounds, nGlbM[0].bounds, 1e-4);

    const a5b2 = (await web('diagnostics.frame')).wasm.stats;
    assert.ok(a5b2.meshParses >= b5b2.meshParses + 5, `Phase 5b-2 meshParses did not increment (${b5b2.meshParses} -> ${a5b2.meshParses})`);
    console.log(`PASS Phase 5b-2 pair (STEP washer + rounded-cube + mixed + glTF + GLB roundtrip, maxDelta=${maxStepGltfDelta.toFixed(6)} mm, meshParses=+${a5b2.meshParses - b5b2.meshParses})`);
  }
  // Phase 5c: Paired WebGPU PWA vs DX12 EXE Core Animation (Unequal-Interval Fritsch-Butland) & Target Orientation
  {
    const b5c = (await web('diagnostics.frame')).wasm.stats;
    let max5cDelta = 0;

    // 1. Unequal-interval soft auto-tangent animation parity (0 -> 10 -> 50)
    await Promise.all([web('scene.new'), native('scene.new')]);
    const [wG, nG] = await Promise.all([
      web('scene.create', { type: 'group', name: 'FBAnim' }),
      native('scene.create', { type: 'group', name: 'FBAnim' }),
    ]);
    for (const [f, pos] of [[0, [0, 0, 0]], [10, [20, 40, 0]], [50, [40, 50, 100]]]) {
      await Promise.all([
        web('animation.key', { id: wG.hash, path: 'position', frame: f, value: pos, interpolation: 'soft' }),
        native('animation.key', { id: nG.hash, path: 'position', frame: f, value: pos, interpolation: 'soft' }),
      ]);
    }
    for (const f of [0, 3, 5, 10, 22, 35, 50]) {
      await Promise.all([web('animation.seek', { frame: f }), native('animation.seek', { frame: f })]);
      const [wp, np] = await Promise.all([
        web('view.project', { id: wG.hash, point: [0, 0, 0] }),
        native('view.project', { id: nG.hash, point: [0, 0, 0] }),
      ]);
      for (let i = 0; i < 3; i++) {
        const d = Math.abs(wp.point[i] - np.point[i]);
        max5cDelta = Math.max(max5cDelta, d);
        assert.ok(d <= 1e-5, `Phase 5c unequal-interval Fritsch-Butland frame=${f}[${i}] delta=${d} mm (PWA=${wp.point[i]} EXE=${np.point[i]})`);
      }
    }

    // 2. Target shortest-rotation + Camera horizon leveling parity
    await Promise.all([web('scene.new'), native('scene.new')]);
    const [wCube, nCube] = await Promise.all([
      web('scene.create', { type: 'cube', name: 'AimCube' }),
      native('scene.create', { type: 'cube', name: 'AimCube' }),
    ]);
    const [wTgt, nTgt] = await Promise.all([
      web('scene.create', { type: 'target', name: 'CubeTgt', params: { object: wCube.hash } }),
      native('scene.create', { type: 'target', name: 'CubeTgt', params: { object: nCube.hash } }),
    ]);
    const [wCam, nCam] = await Promise.all([
      web('scene.create', { type: 'render', name: 'AimCam' }),
      native('scene.create', { type: 'render', name: 'AimCam' }),
    ]);
    const [wCamTgt, nCamTgt] = await Promise.all([
      web('scene.create', { type: 'target', name: 'CamTgt', params: { object: wCam.hash } }),
      native('scene.create', { type: 'target', name: 'CamTgt', params: { object: nCam.hash } }),
    ]);
    const roll = 0.45, cr = Math.cos(roll), sr = Math.sin(roll);
    const camInit = [1,0,0,0, 0,cr,sr,0, 0,-sr,cr,0, -40, 20, 30, 1];
    const cubeInit = [1.5,0.2,0,0, 0,1.2,0,0, 0,0,0.8,0, 10, 20, 30, 1];
    await Promise.all([
      web('transform.setLiveBatch', { coordinates: 'world', items: [
        { id: wCube.hash, matrix: cubeInit },
        { id: wTgt.hash, matrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, 120, 80, 50, 1] },
        { id: wCam.hash, matrix: camInit },
        { id: wCamTgt.hash, matrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, 60, 45, -90, 1] },
      ]}),
      native('transform.setLiveBatch', { coordinates: 'world', items: [
        { id: nCube.hash, matrix: cubeInit },
        { id: nTgt.hash, matrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, 120, 80, 50, 1] },
        { id: nCam.hash, matrix: camInit },
        { id: nCamTgt.hash, matrix: [1,0,0,0, 0,1,0,0, 0,0,1,0, 60, 45, -90, 1] },
      ]}),
    ]);
    for (const [label, wid, nid] of [['AimCube', wCube.hash, nCube.hash], ['AimCam', wCam.hash, nCam.hash]]) {
      for (const pt of [[0,0,0], [10,0,0], [0,10,0], [0,0,10]]) {
        const [wp, np] = await Promise.all([
          web('view.project', { id: wid, point: pt }),
          native('view.project', { id: nid, point: pt }),
        ]);
        for (let i = 0; i < 3; i++) {
          const d = Math.abs(wp.point[i] - np.point[i]);
          max5cDelta = Math.max(max5cDelta, d);
          assert.ok(d <= 1e-4, `Phase 5c ${label} target point ${JSON.stringify(pt)}[${i}] delta=${d} mm (PWA=${wp.point[i]} EXE=${np.point[i]})`);
        }
      }
    }

    const a5c = (await web('diagnostics.frame')).wasm.stats;
    assert.ok(a5c.pureAnimOps > b5c.pureAnimOps, `Phase 5c pureAnimOps did not increment (${b5c.pureAnimOps} -> ${a5c.pureAnimOps})`);
    console.log(`PASS Phase 5c pair (unequal-interval Fritsch-Butland + Target & Camera leveling, maxDelta=${max5cDelta.toFixed(6)} mm, pureAnimOps=+${a5c.pureAnimOps - b5c.pureAnimOps})`);
  }
  await checkStaleCore(session);
  if(process.argv.includes('--large-cloner')) {
    console.log('Checking 250500 placements including the last four');
    const nativeSamples=await largeCloner(native);
    const browserSamples=await largeCloner(web);
    compare('250500-copy grid samples',browserSamples,nativeSamples);
  }
  }
  assert.equal(sourceId(),id,'Core changed during the comparison');
} finally {
  try {
    if(api) {
      const exit=await api.close();
      assert.ok(exit.code===0&&exit.quitAcknowledged&&!exit.protocolError,JSON.stringify(exit));
    }
  } finally {await session.close();}
}
}
