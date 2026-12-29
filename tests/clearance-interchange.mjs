import assert from 'node:assert/strict';
import {webHost, desktopHost} from './ungroup-baseline-hosts.mjs';
import {repoRoot} from './native-test-harness.mjs';
import {isMainModule} from './test-policy.mjs';

export async function clearanceInterchange(web, desktop) {
  const wire = async call => (await call('scene.export',{format:'hash',includeData:true})).base64;
  const open = (call,base64) => call('scene.open',{name:'clearance.hash',base64});
  await web('scene.new');
  const lower = {storage:'texture',vertices:[0,0,0,64,0,0,0,64,0],indices:[0,1,2]};
  const upper = {vertices:[1,1,10,3,1,10,1,3,10],indices:[0,1,2]};
  const a = await web('mesh.create',lower), b = await web('mesh.create',upper);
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
  const c = await web('mesh.create',lower), d = await web('mesh.create',upper);
  const group = await web('scene.group',{ids:[a.hash,c.hash]});
  await web('scene.update',{id:c.hash,visible:false});
  const tied = await wire(web);
  async function checkSweep(call) {
    await open(call,tied);
    const tolerance = 1e-8;
    for (const [min,max,offset] of [[0,1e16,-1],[1e16,0,1],[-1e308,1e308,-1],[1e308,-1e308,1]]) {
      const r = await call('measure.gap',{...query,direction:[0,0,1e-18],
        from:[group.hash,a.hash,c.hash,c.hash],to:[b.hash,d.hash],excludePairs:[[b.hash,a.hash],[a.hash,b.hash]],
        sweep:{min,max,clearance:1,tolerance}});
      near(r.signedGapMm,10);
      assert.deepEqual([r.verticesA,r.verticesB],[6,6]);
      for (const part of [r.closest,r.sweep])
        assert.deepEqual([part.pairsChecked,part.excludedPairs],[3,1]);
      for (const hit of [r.closest,r.sweep.firstContact,r.sweep.minClearance])
        assert.deepEqual([hit.fromId,hit.toId],[a.hash,d.hash]);
      near(r.sweep.firstContact.travel,r.closest.distance+offset,tolerance);
      near(r.sweep.minClearance.distance,0,tolerance);
    }
    const still = {min:0,max:0};
    const hit = await call('measure.gap',{...query,from:[a.hash,c.hash],to:[c.hash,b.hash],sweep:still});
    assert.deepEqual([hit.closest.pairsChecked,hit.sweep.pairsChecked,hit.sweep.firstContact.travel],[1,4,0]);
    const omit = await call('measure.gap',{...query,from:[a.hash,c.hash],to:[b.hash,d.hash],
      exclude:[d.hash],excludePairs:[[b.hash,a.hash],[a.hash,b.hash]],sweep:{...still,exclude:[c.hash]}});
    assert.deepEqual([omit.sweep.valid,omit.sweep.pairsChecked,omit.sweep.excludedPairs],[false,0,4]);
    for (const [change,pattern] of [[{mode:'swept',direction:[0,0,1]},/sweep object/],
      [{direction:[0,0,0]},/nonzero and finite/],[{to:a.hash},/two different parts/]])
      await assert.rejects(call('measure.gap',{from:a.hash,to:b.hash,...change}),e=>
        pattern.test(e.message) && (!e.code || e.code==='INVALID_ARGUMENT'));
    const wide = await call('measure.gap',{...query,sweep:{min:0,max:1,clearance:1e9+1,tolerance:11}});
    assert.equal(wide.sweep.firstContact.travel,0);
    assert.equal(wide.sweep.clearanceMargin,1e9+1);
  }
  async function checkProjection(call) {
    await call('scene.new');
    const tri={vertices:[0,0,0,2,0,0,0,2,0],indices:[0,1,2]};
    const a=await call('mesh.create',{...tri,storage:'texture'}),b=await call('mesh.create',tri);
    for (const z of [1e8,1e11]) {
      for (const [id,h] of [[a.hash,z],[b.hash,z+10]])
        await call('transform.apply',{ids:[id],position:[1,1,h],coordinates:'world'});
      const gap=(direction,mode='projection',extra={})=>
        call('measure.gap',{from:a.hash,to:b.hash,direction,mode,...extra});
      // Both absolute heights round to the same Float32 at the second distance.
      for (const mode of ['projection','closest','all']) {
        const r=await gap([0,0,1],mode);
        near(r.signedGapMm,10);near(r.gap,10);near(r.reverseGap,-10);near(r.signedGapMeters,.01);
        near(r.from.min,z);near(r.to.max,z+10);
        assert.deepEqual([r.intervalA,r.intervalB],[[r.from.min,r.from.max],[r.to.min,r.to.max]]);
        assert.equal(r.overlap,false);assert.equal(r.projectionOverlap,0);
        if(mode!=='projection')near(r.closest.distance,10);
        const oblique=await gap([0,1,2],mode);
        near(oblique.gap,18/Math.sqrt(5),Math.max(1e-5,4*Number.EPSILON*z));
      }
      const reverse=await gap([0,0,-1e308]);
      near(reverse.gap,-10);near(reverse.reverseGap,10);
      const shared=await gap([0,Number.MIN_VALUE,0]);
      assert.equal(shared.overlap,true);near(shared.projectionOverlap,2);
      const projected=await gap([0,0,1],'projection',{sweep:{min:0,max:2}});
      near(projected.gap,10);assert.ok(projected.sweep.clear&&!projected.closest);
    }
    // The curve crosses the face. Its control points cannot certify a surface distance.
    const line=await call('scene.create',{type:'spline'});
    await call('spline.replace',{id:line.hash,data:{version:2,approximation:{angle:10},next:10,
      vertices:{a:[-5,2,2],b:[5,2,2]},segments:{ab:{id:'ab',a:'a',b:'b',ha:[0,0,0],hb:[0,0,0],sequence:'q'}},
      sequences:[{id:'q',closed:false,first:'a',segments:['ab']}],freeHandles:{}}});
    const face=x=>call('mesh.create',{vertices:[x,0,0,x,8,0,x,0,8],indices:[0,1,2]});
    const start=await face(0), end=await face(2);
    const gap=(to,extra={})=>call('measure.gap',{from:start.hash,to,mode:'all',direction:[1,0,0],...extra});
    const bare=await gap(line.hash,{sweep:{min:0,max:10}});
    near(bare.gap,-5);
    assert.ok(bare.overlap&&bare.to.conservative&&!bare.sweep.valid);
    for(const r of [bare,await call('measure.gap',{from:start.hash,to:line.hash,mode:'closest'})])
      for(const key of ['closest','distance','distanceMm','distanceMeters','a','b'])assert.ok(!(key in r),key);
    const mixed=await gap([line.hash,end.hash]);
    near(mixed.gap,-5);near(mixed.closest.distance,2);
    assert.ok(mixed.to.conservative&&mixed.closest.toId===end.hash);
    const empty=await call('scene.create',{type:'group'});
    await assert.rejects(gap(empty.hash),e=>/no measurable geometry/i.test(e.message)&&(!e.code||e.code==='NO_GEOMETRY'));
    for(const params of [{'count x':1057,'count y':1,'count z':1,'spacing x':13},{type:'radial',count:25,radius:17}]){
      const leaf=await face(0),copies=await call('scene.create',{type:'cloner',inputs:[leaf.hash],params});
      for(const direction of [[0,0,1],[-2,1,3]]) {
        const p=await gap(copies.hash,{direction,mode:'projection'}),m=await gap(copies.hash,{direction});
        near(p.gap,m.gap);near(p.reverseGap,m.reverseGap);
        assert.equal(p.verticesB,m.verticesB);
      }
    }
    const tetra=await call('mesh.create',{vertices:[0,0,0,1,0,0,0,2,0,0,0,3],
      indices:[0,1,2,0,1,3,0,2,3,1,2,3],storage:'texture'});
    await call('transform.apply',{ids:[tetra.hash],position:[8,2,3],size:[2,6,1.5],coordinates:'world'});
    const pair=await call('scene.create',{type:'symmetry',inputs:[tetra.hash],params:{X:true,Y:false,Z:false}});
    const probe=await call('mesh.create',{vertices:[-15,-50,-50,-15,50,-50,-15,0,50],indices:[0,1,2]});
    const hit=await call('measure.gap',{from:pair.hash,to:probe.hash,direction:[-1,0,0],mode:'all',
      sweep:{min:0,max:10,clearance:1,tolerance:1e-5}});
    near(hit.gap,6);near(hit.closest.distance,6);near(hit.sweep.firstContact.travel,5,1e-4);
    assert.equal(hit.verticesA,8);
  }
  for (const [source,other,name] of [[web,desktop,'Web'],[desktop,web,'EXE']]) {
    await checkProjection(source);
    await checkSweep(source);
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
    console.log('PASS',name,'clearance, long and reverse sweeps, exclusions, replay and bidirectional HASH return');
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
