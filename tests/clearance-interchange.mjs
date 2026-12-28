import assert from 'node:assert/strict';
import {webHost, desktopHost} from './ungroup-baseline-hosts.mjs';
import {repoRoot} from './native-test-harness.mjs';
import {isMainModule} from './test-policy.mjs';

export async function clearanceInterchange(web, desktop) {
  const wire = async call => (await call('scene.export',{format:'hash',includeData:true})).base64;
  const open = (call,base64) => call('scene.open',{name:'clearance.hash',base64});
  await web('scene.new');
  const a = await web('mesh.create',{storage:'texture',vertices:[0,0,0,64,0,0,0,64,0],indices:[0,1,2]});
  const b = await web('mesh.create',{vertices:[1,1,10,3,1,10,1,3,10],indices:[0,1,2]});
  const query = {from:a.hash,to:b.hash,direction:[0,0,1],mode:'all',
    sweep:{min:0,max:16,clearance:1,tolerance:1e-4}};
  const near = (actual,expected,tol=1e-5) => assert.ok(Math.abs(actual-expected)<=tol, actual+' != '+expected);
  let observations = 0;
  async function check(call,distance) {
    const history = () => call('edit.history',{action:'status'});
    const before = await history();
    assert.ok(Number.isInteger(before.undoDepth) && Number.isInteger(before.redoDepth));
    const r = await call('measure.gap',query);
    assert.equal(r.units,'mm');
    assert.deepEqual([r.closest.fromId,r.closest.toId],[a.hash,b.hash]);
    near(r.signedGapMm,distance);
    near(r.closest.distance,distance);
    near(r.closest.pointB[2]-r.closest.pointA[2],distance);
    assert.ok(!r.closest.intersecting && r.sweep.valid && !r.sweep.clear && r.sweep.firstContact.hit);
    near(r.sweep.firstContact.travel,distance-1,0.001);
    const omitted = await call('measure.gap',{...query,exclude:[b.hash]});
    assert.ok(!omitted.closest && !omitted.sweep?.firstContact?.hit);
    const after = await history();
    assert.deepEqual([after.undoDepth,after.redoDepth],[before.undoDepth,before.redoDepth]);
    observations++;
  }
  const initial = await wire(web);
  for (const [source,other,name] of [[web,desktop,'Web'],[desktop,web,'EXE']]) {
    await open(source,initial);
    await check(source,10);
    await source('transform.apply',{ids:[b.hash],position:[2,2,12],coordinates:'world'});
    await check(source,12);
    await source('edit.history',{action:'undo'});
    await check(source,10);
    await source('edit.history',{action:'redo'});
    await check(source,12);
    await open(other,await wire(source));
    await check(other,12);
    await open(source,await wire(other));
    await check(source,12);
    console.log('PASS',name,'clearance, contact, exclusions, replay and bidirectional HASH return');
  }
  return observations;
}

if (isMainModule(import.meta.url)) {
  assert.ok(process.argv.includes('--headless'));
  const web = await webHost(repoRoot);
  let desktop;
  try {
    desktop = await desktopHost(repoRoot);
    const id = (await web.call('diagnostics.frame')).coreSourceId;
    assert.ok(id);
    assert.equal((await desktop.call('diagnostics.frame')).coreSourceId,id);
    console.log(id, web.adapter, desktop.adapter);
    assert.equal(await clearanceInterchange(web.call,desktop.call),12);
  } finally {
    try { await desktop?.close(); } finally { await web.close(); }
  }
}
