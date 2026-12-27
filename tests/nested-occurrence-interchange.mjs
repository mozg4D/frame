// Synthetic matrix -> symmetry -> instance. Run with --headless on a matching pair.
import assert from 'node:assert/strict';
import {webHost,desktopHost} from './ungroup-baseline-hosts.mjs';
import {repoRoot} from './native-test-harness.mjs';
import {isMainModule} from './test-policy.mjs';

const seed = 27, spacing = 16, nx = 8, ny = 3;
const create = (call, type, args = {}) => call('scene.create', {type, ...args});
const history = (call, action) => call('edit.history', {action});

async function build(call) {
  await call('scene.new');
  const source = await create(call, 'cube', {name:'Leaf',params:{'size x':2,'size y':3,'size z':5}});
  const inst = await create(call, 'instance', {params:{object:source.hash}});
  const symmetry = await create(call, 'symmetry', {inputs:[inst.hash],params:{X:true,Y:false,Z:false}});
  const grid = await create(call, 'cloner', {inputs:[symmetry.hash],params:{
    type:'matrix','count x':nx,'count y':ny,'count z':1,'spacing x':spacing,'spacing y':32,seed
  }});
  return {source:source.hash, inst:inst.hash, symmetry:symmetry.hash, grid:grid.hash};
}

async function exportScene(call) {
  const file = await call('scene.export',{format:'hash',includeData:true});
  try {
    assert.ok(file.base64 && file.bytes === Buffer.from(file.base64,'base64').length);
    return file.base64;
  } finally {
    if (file.transfer) await call('scene.export.release',{id:file.transfer.id});
  }
}

async function inspect(call, ids, countX) {
  const {objects} = await call('scene.inspect');
  const find = hash => objects.find(o=>o.hash===hash);
  assert.equal(objects.length,4);
  assert.equal(find(ids.inst).params.object,ids.source);
  assert.equal(find(ids.source).type,'cube');
  assert.equal(find(ids.symmetry).type,'symmetry');
  assert.equal(find(ids.grid).params['count x'],countX);
  const {count,copies} = await call('diagnostics.replicas',{id:ids.grid,limit:128});
  assert.equal(count,countX*ny*2);
  assert.equal(copies.length,count);
  let reflected = 0;
  for (const {worldMatrix:m} of copies) {
    assert.equal(m.length,16);
    assert.ok(m.every(Number.isFinite));
    const det = m[0]*(m[5]*m[10]-m[6]*m[9]) - m[4]*(m[1]*m[10]-m[2]*m[9]) + m[8]*(m[1]*m[6]-m[2]*m[5]);
    assert.ok(Math.abs(Math.abs(det)-1)<1e-9);
    if (det<0) ++reflected;
  }
  assert.equal(reflected,count/2);
  const regular = copies.filter(({worldMatrix:m})=>m[0]>0).map(({worldMatrix:m})=>m[12]);
  assert.equal(Math.max(...regular)-Math.min(...regular),(countX-1)*spacing);
  return copies.map(c=>c.worldMatrix);
}

function compare(actual,expected) {
  assert.equal(actual.length,expected.length);
  for (let i=0; i<actual.length; ++i) for (let j=0; j<16; ++j)
    assert.ok(Math.abs(actual[i][j]-expected[i][j])<1e-9,
      'Occurrence '+i+' element '+j+' '+actual[i][j]+' vs '+expected[i][j]);
}

export async function nestedOccurrenceInterchange(web,native) {
  const hosts = {web,native}, fixtures = {};
  for (const [name,call] of Object.entries(hosts)) {
    const ids = await build(call);
    const matrices = await inspect(call,ids,nx);
    fixtures[name] = {ids,matrices,base64:await exportScene(call)};
  }
  compare(fixtures.web.matrices,fixtures.native.matrices);
  for (const [from,{ids,matrices,base64}] of Object.entries(fixtures)) {
    for (const [to,call] of Object.entries(hosts)) {
      const start = performance.now();
      await call('scene.new');
      await call('scene.open',{name:'nested.hash',base64});
      compare(await inspect(call,ids,nx),matrices);
      await call('scene.update',{id:ids.grid,params:{'count x':nx+1}});
      const changed = await inspect(call,ids,nx+1);
      assert.equal((await history(call,'undo')).changed,true);
      compare(await inspect(call,ids,nx),matrices);
      assert.equal((await history(call,'redo')).changed,true);
      compare(await inspect(call,ids,nx+1),changed);
      const edited = await exportScene(call);
      await call('scene.new');
      await call('scene.open',{name:'edited.hash',base64:edited});
      compare(await inspect(call,ids,nx+1),changed);
      const ms = performance.now()-start;
      assert.ok(ms<60000,'Nested assembly replay exceeded 60 s');
      console.log('PASS',from,'to',to,matrices.length,changed.length,'occurrences, full replay ms',ms);
    }
  }
}

if (isMainModule(import.meta.url)) {
  assert.ok(process.argv.includes('--headless'),'Run with --headless');
  const web = await webHost(repoRoot);
  try {
    const native = await desktopHost(repoRoot);
    try {
      const id = (await web.call('diagnostics.frame')).coreSourceId;
      assert.ok(id);
      assert.equal(id,(await native.call('diagnostics.frame')).coreSourceId);
      console.log(id,web.adapter,native.adapter,{seed});
      await nestedOccurrenceInterchange(web.call,native.call);
    } finally { await native.close(); }
  } finally { await web.close(); }
}
