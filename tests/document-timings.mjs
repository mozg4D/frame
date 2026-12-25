// Measure assignment, grouping and the corresponding inspection results.
// Use the release hosts and their actual API transports, never a trace build.
import assert from 'node:assert/strict';
import {readFileSync,writeFileSync} from 'node:fs';
import {join} from 'node:path';
import {cpus,release,totalmem} from 'node:os';
import {checkInitialPerspective,counterReader,desktopHost,digest,driver,output,webHost,withBuilds} from './ungroup-baseline-hosts.mjs';

const nested=process.argv.includes('--nested');
const branches=process.argv.includes('--target-inspect');
const history=process.argv.includes('--history');
const precision=process.argv.includes('--precision');
const parent=process.argv.includes('--parent');
const replies=process.argv.includes('--replies');
const creation=process.argv.includes('--creation');
const target=process.argv.includes('--target');
const link=process.argv.includes('--link');
const aim=process.argv.includes('--aim');
const origin=process.argv.includes('--origin');
const project=process.argv.includes('--project');
const horizon=process.argv.includes('--horizon');
const freeze=process.argv.includes('--freeze');
const hash=process.argv.includes('--hash');
const modes=[nested,branches,history,precision,parent,replies,creation,target,link,aim,origin,project,horizon,freeze,hash].filter(Boolean);
assert.ok(modes.length<=1,'Choose one fixture per measurement');
const warmup=modes.length?5:2,samples=modes.length?40:10;
const ms=x=>Number(x.toFixed(4));
const bytes=x=>Buffer.byteLength(JSON.stringify(x??null));
function stats(raw) {
  const sorted=raw.toSorted((a,b)=>a-b),n=raw.length;
  return {n,median:ms((sorted[Math.floor((n-1)/2)]+sorted[Math.floor(n/2)])/2),
    p95:sorted[Math.ceil(.95*n)-1],worst:sorted.at(-1)};
}
async function replay(call) {
  await call('scene.new');
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const p=await create('P'),a=await create('A',p),b=await create('B');
  const durations={},sizes={};
  async function time(name,args,key=name) {
    const start=performance.now();
    const result=await call(name,args);
    durations[key]=ms(performance.now()-start);
    sizes[key]={request:bytes([name,args]),reply:bytes(result)};
    return result;
  }
  await time('scene.update',{id:b,parent:p});
  const adopted=await time('scene.inspect',{},'inspect.adopted');
  assert.equal(adopted.objects.find(o=>o.hash===b).parent,p);
  const result=await time('scene.group',{ids:[a,b]});
  const grouped=await time('scene.inspect',{},'inspect.grouped');
  const wrap=grouped.objects.find(o=>![a,b,p].includes(o.hash));
  assert.equal(grouped.objects.length,4);
  assert.equal(wrap.parent,p);
  assert.deepEqual(grouped.selection.objects,[wrap.hash]);
  const names=new Map([[a,'A'],[b,'B'],[p,'P'],[wrap.hash,'Group']]);
  for(const id of [a,b]){
    const object=grouped.objects.find(o=>o.hash===id);
    assert.equal(object.parent,wrap.hash);
    assert.deepEqual(object.worldMatrix,adopted.objects.find(o=>o.hash===id).worldMatrix);
  }
  const order=s=>s.objects.map(o=>names.get(o.hash));
  const inputs=(s,h)=>s.objects.find(o=>o.hash===h).sources.map(id=>names.get(id));
  const fixture={direct:inputs(adopted,p),nested:inputs(grouped,wrap.hash),
    helpers:grouped.objects.every(o=>o.bounds?.center?.length===3),
    before:order(adopted),after:order(grouped),returnedHash:result?.hash===wrap.hash,
    camera:digest(JSON.stringify(adopted.view.camera))};
  return {durations,sizes,fixture};
}
// Time reads of one stable hierarchy. Include transport in each sample,
// with setup, warmup and verification outside the timed call.
async function prepareNested(call,checkGroups,checkTarget){
  const isTarget=i=>branches&&i%2===1;
  await call('scene.new');
  const ids=[];
  for(let i=0;i<96;i++){
    const args=isTarget(i)?{type:'target',name:'T'+i}:{type:'group',name:'G'+i};
    if(i)args.parent=ids[i-1];
    const {hash}=await call('scene.create',args);
    assert.match(hash,/^[0-9a-f]{32}$/);
    ids.push(hash);
  }
  await call('transform.set',{ids:[ids[0]],coordinates:'world',channel:'position',axis:0,value:42.25});
  return async()=>{
    const start=performance.now();
    const state=await call('scene.inspect',{});
    const elapsed=ms(performance.now()-start);
    const byId=new Map(state.objects.map(o=>[o.hash,o]));
    assert.equal(byId.size,ids.length);
    assert.equal(state.objects.length,ids.length);
    for(const [i,id] of ids.entries()){
      const o=byId.get(id);
      assert.equal(o.parent,ids[i-1]??null);
      assert.equal(o.worldMatrix[12],42.25);
      assert.equal(o.type,isTarget(i)?'target':'group');
      if(isTarget(i)?checkTarget:checkGroups){
        assert.deepEqual(o.sources,isTarget(i+1)?[]:ids.slice(i+1,i+2));
        assert.deepEqual(o.bounds.center,[42.25,0,0]);
      }
    }
    return {durations:{'inspect.nested':elapsed},sizes:{'inspect.nested':{
      request:bytes(['scene.inspect',{}]),reply:bytes(state)}},
      fixture:{groups:branches?48:ids.length,...branches&&{targets:48,projected:state.objects.filter(o=>o.type==='target'&&o.bounds).length},order:state.objects.map(o=>o.name),camera:digest(JSON.stringify(state.view.camera))}};
  };
}

// Recreate the same hierarchy for each sample. The original f0c7990 web
// editor doubles B's translation on the second Redo of one wrap. Time only
// the two history calls. The correctness fixture exercises repeated replay.
async function replayHistory(call,verify){
  await call('scene.new');
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const a=await create('A'),gap=await create('Gap'),b=await create('B');
  await call('transform.set',{ids:[b],coordinates:'world',channel:'position',axis:0,value:42.25});
  const select=(...ids)=>call('scene.select',{ids});
  await select(gap,b);
  await call('scene.group',{ids:[a,b]});
  const state=await call('scene.inspect',{});
  const names=new Map([[a,'A'],[gap,'Gap'],[b,'B']]);
  const group=state.objects.find(o=>!names.has(o.hash)).hash;
  names.set(group,'Group');
  assert.equal(state.objects.find(o=>o.hash===b).worldMatrix[12],42.25);
  const camera=digest(JSON.stringify(state.view.camera));
  const durations={},sizes={},fixture={camera};
  for(const action of ['undo','redo']){
    const undo=action==='undo';
    if(undo)await select(a,gap);
    else await select(gap,b);
    const args={action},start=performance.now();
    const result=await call('edit.history',args);
    durations[action]=ms(performance.now()-start);
    sizes[action]={request:bytes(['edit.history',args]),reply:bytes(result)};
    const {objects,selection}=await call('scene.inspect',{});
    const byId=new Map(objects.map(o=>[o.hash,o]));
    assert.equal(objects.length,undo?3:4);
    assert.equal(byId.has(group),!undo);
    for(const id of [a,b,gap]){
      const row=byId.get(id);
      assert.equal(row.parent,undo||id===gap?null:group);
      assert.equal(row.worldMatrix[12],id===b?42.25:0);
    }
    const focus=fixture[action]={
      order:objects.map(o=>names.get(o.hash)),
      selected:selection.objects.map(id=>names.get(id)),
      primary:names.get(selection.primary)??null
    };
    if(verify){
      assert.deepEqual(focus.order,undo?['B','Gap','A']:['Group','B','Gap','A']);
      assert.deepEqual(focus.selected,undo?['B','Gap']:['Gap','A']);
      assert.equal(focus.primary,undo?'Gap':'A');
    }
  }
  return {durations,sizes,fixture};
}

// Measure a wrap and its inverse under a large translation. Retain the
// previous builds' rounded coordinates in the report for comparison.
async function replayPrecision(call,verify){
  await call('scene.new');
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const p=await create('P'),a=await create('A',p),b=await create('B',p);
  const far=2**54;
  for(const [id,value] of [[a,.25],[b,42.25],[p,far]])
    await call('transform.set',{ids:[id],coordinates:'world',channel:'position',axis:0,value});
  const durations={},sizes={};
  async function time(name,args){
    const start=performance.now();
    const result=await call(name,args);
    durations[name]=ms(performance.now()-start);
    sizes[name]={request:bytes([name,args]),reply:bytes(result)};
    return call('scene.inspect');
  }
  const grouped=await time('scene.group',{ids:[a,b]});
  const wrap=grouped.objects.find(o=>![a,b,p].includes(o.hash));
  assert.equal(grouped.objects.length,4);
  assert.equal(wrap.parent,p);
  assert.deepEqual(grouped.selection.objects,[wrap.hash]);
  // The original desktop supports only the selection form.
  const lifted=await time('scene.ungroup',{});
  assert.equal(lifted.objects.length,3);
  const locals=(state,parent)=>[a,b].map(id=>{
    const o=state.objects.find(r=>r.hash===id);
    assert.equal(o.parent,parent);
    assert.ok(Number.isFinite(o.matrix[9]));
    return o.matrix[9];
  });
  const fixture={camera:digest(JSON.stringify(grouped.view.camera)),far,
    anchor:wrap.matrix[9],adopted:locals(grouped,wrap.hash),promoted:locals(lifted,p)};
  if(verify){
    assert.equal(fixture.anchor,42.25);
    assert.deepEqual(fixture.adopted,[-42,0]);
    assert.equal(fixture.promoted[0],.25);
    assert.equal(fixture.promoted[1],42.25);
  }
  return {durations,sizes,fixture};
}

// Each repeat starts at the same root link and replaces the Redo branch.
// Keep inspection and status reads outside the timed round trips. The
// original PWA predates status. Its history cost is intentionally absent.
async function prepareParent(call,modern){
  await call('scene.new');
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const id=await create('A'),parent=await create('B');
  for(let i=0;i<32;i++)await create('Unrelated group '+i);
  await call('transform.set',{ids:[parent],coordinates:'world',channel:'position',axis:0,value:42.25});
  await call('scene.select',{ids:[]});
  const history=action=>call('edit.history',{action});
  if(modern)await history('clear');
  const check=async attached=>{
    const s=await call('scene.inspect'),a=s.objects.find(o=>o.hash===id);
    assert.equal(s.objects.length,34);
    assert.equal(a.parent,attached?parent:null);
    assert.equal(a.matrix[9],attached?-42.25:0);
    assert.equal(a.worldMatrix[12],0);
    return digest(JSON.stringify(s.view.camera));
  };
  return async()=>{
    const durations={},sizes={},retained=[];
    const step=async (key,name,args,attached)=>{
      const start=performance.now();
      const result=await call(name,args);
      durations[key]=ms(performance.now()-start);
      sizes[key]={request:bytes([name,args]),reply:bytes(result)};
      if(modern){
        const h=await history('status');
        assert.deepEqual([h.undoDepth,h.redoDepth],attached?[1,0]:[0,1]);
        retained.push(h.historyBytes);
      }
      return check(attached);
    };
    const camera=await step('assign','scene.update',{id,parent},true);
    await step('undo','edit.history',{action:'undo'},false);
    await step('redo','edit.history',{action:'redo'},true);
    await history('undo');
    await check(false);
    return {durations,sizes,fixture:{camera,retained}};
  };
}

// Keep the same 34 unrelated rows through the entire run. A fresh owner
// replaces the pending Redo on each iteration. Collect status and inspect
// the branch outside the timed calls. Early hosts have no history status.
async function prepareCreation(call,build,backend){
  const modern=build.label!=='original',type=target?'target':'group';
  // The original EXE compensated the parent on both kinds. By U2.3i
  // only group placement was fixed. Keep the two measurements distinct.
  const previousTarget=target&&build.revision==='10a9e981688ac300dfcb00e5d5e5bdee23616eb0';
  const worldX=backend==='desktop'&&(!modern||previousTarget)?0:42.25;
  await call('scene.new');
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const parent=await create('Parent');
  for(let i=0;i<33;i++)await create('Unrelated group '+i);
  await call('transform.set',{ids:[parent],coordinates:'world',channel:'position',axis:0,value:42.25});
  await call('scene.select',{ids:[]});
  const history=action=>call('edit.history',{action});
  if(modern)await history('clear');
  return async()=>{
    const durations={},sizes={};
    let hash,camera;
    const step=async (key,name,args,present)=>{
      const start=performance.now();
      const result=await call(name,args);
      durations[key]=ms(performance.now()-start);
      if(key==='create')hash=result.hash;
      const size=sizes[key]={request:bytes([name,args]),reply:bytes(result)};
      if(modern){
        const status=await history('status');
        assert.deepEqual([status.undoDepth,status.redoDepth],present?[1,0]:[0,1]);
        size.historyBytes=status.historyBytes;
      }
      const s=await call('scene.inspect');
      assert.equal(s.objects.length,present?35:34);
      assert.equal(s.objects.find(o=>o.hash===parent).worldMatrix[12],42.25);
      if(present){
        const row=s.objects.find(o=>o.hash===hash);
        assert.equal(row.type,type);
        assert.equal(row.parent,parent);
        assert.equal(row.matrix[9],worldX-42.25);
        assert.equal(row.worldMatrix[12],worldX);
      }else assert.ok(!s.objects.some(o=>o.hash===hash));
      camera??=digest(JSON.stringify(s.view.camera));
    };
    await step('create','scene.create',{type,name:'Child',parent},true);
    await step('undo','edit.history',{action:'undo'},false);
    await step('redo','edit.history',{action:'redo'},true);
    await history('undo');
    return {durations,sizes,fixture:{camera,rows:34,worldX}};
  };
}

// Measure the same active deletion after each Undo. Check both the local and
// the world X axis outside the measured interval.
async function prepareFreeze(call,build) {
  await call('scene.new');
  const make=async(name,type='group',parent)=>(await call('scene.create',{name,type,...parent&&{parent}})).hash;
  const outer=await make('Outer'),owner=await make('Aim','group',outer);
  for(let i=0;i<32;i++)await make('Unrelated '+i);
  const goal=await make('Goal','target');
  await call('transform.set',{ids:[goal],channel:'position',axis:1,value:100,coordinates:'world'});
  await call('scene.update',{id:goal,params:{object:owner}});
  const history=action=>call('edit.history',{action});
  const modern=build.label!=='original';
  if(modern)await history('clear');
  return async()=>{
    const durations={},sizes={};
    let camera,correct=0;
    async function step(key,name,args,deleted){
      const start=performance.now();
      const reply=await call(name,args);
      durations[key]=ms(performance.now()-start);
      const size=sizes[key]={request:bytes([name,args]),reply:bytes(reply)};
      if(modern){
        const status=await history('status');
        assert.deepEqual([status.undoDepth,status.redoDepth],deleted?[1,0]:[0,1]);
        size.historyBytes=status.historyBytes;
      }
      const s=await call('scene.inspect'),row=s.objects.find(o=>o.hash===owner);
      assert.equal(s.objects.length,deleted?34:35);
      assert.equal(s.objects.some(o=>o.hash===goal),!deleted);
      const frozen=Math.abs(row.matrix[deleted?1:0]-1)<1e-8&&Math.abs(row.worldMatrix[1]-1)<1e-8;
      if(build.label==='current')assert.ok(frozen,key+' Target freeze');
      correct+=Number(frozen);
      camera??=digest(JSON.stringify(s.view.camera));
    }
    await step('freeze','scene.delete',{ids:[goal]},true);
    await step('undo','edit.history',{action:'undo'},false);
    await step('redo','edit.history',{action:'redo'},true);
    await history('undo');
    return {durations,sizes,fixture:{camera,rows:35,correct}};
  };
}

// Re-enable a quarter turn at a distant origin. A rotation around that
// origin cannot change even the two small components of the translation.
async function prepareOrigin(call,build) {
  await call('scene.new');
  const make=async(name,type='group')=>(await call('scene.create',{name,type})).hash;
  const owner=await make('Owner'),goal=await make('Goal','target');
  for(let i=0;i<33;i++)await make('Unrelated '+i);
  const p=[2**54,42.25,35.125];
  const at=y=>[1,0,0,0,0,1,0,0,0,0,1,0,p[0],y,p[2],1];
  await call('transform.setLiveBatch',{coordinates:'world',items:[
    {id:owner,matrix:at(p[1])},{id:goal,matrix:at(p[1]+100)}]});
  await call('scene.update',{id:goal,params:{object:owner}});
  await call('scene.update',{id:goal,enabled:false});
  const history=action=>call('edit.history',{action});
  const modern=build.label!=='original';
  if(modern)await history('clear');
  return async()=>{
    const durations={},sizes={};
    let camera,correct=0;
    async function step(key,name,args,active){
      const start=performance.now();
      const reply=await call(name,args);
      durations[key]=ms(performance.now()-start);
      const size=sizes[key]={request:bytes([name,args]),reply:bytes(reply)};
      if(modern){
        const status=await history('status');
        assert.deepEqual([status.undoDepth,status.redoDepth],active?[1,0]:[0,1]);
        size.historyBytes=status.historyBytes;
      }
      const scene=await call('scene.inspect'),row=scene.objects.find(o=>o.hash===owner);
      assert.equal(scene.objects.length,35);
      assert.equal(scene.objects.find(o=>o.hash===goal).enabled,active);
      const w=row.worldMatrix;
      const kept=p.every((x,i)=>row.matrix[9+i]===x&&w[12+i]===x);
      if(build.label==='current'){
        assert.ok(kept,key+' exact pivot');
        assert.ok(Math.abs(w[0]-(active?0:1))<1e-12&&Math.abs(w[1]-(active?1:0))<1e-12);
      }
      correct+=Number(kept);
      camera??=digest(JSON.stringify(scene.view.camera));
    }
    await step('origin','scene.update',{id:goal,enabled:true},true);
    await step('undo','edit.history',{action:'undo'},false);
    await step('redo','edit.history',{action:'redo'},true);
    await history('undo');
    return {durations,sizes,fixture:{camera,rows:35,correct}};
  };
}

// Project direct world, distant parent and sheared local points without metre round-trip.
async function prepareProject(call,build) {
  await call('scene.new');
  const make=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const farRoot=await make('FarRoot'),farChild=await make('FarChild',farRoot);
  const shearRoot=await make('ShearRoot'),shearChild=await make('ShearChild',shearRoot);
  for(let i=0;i<31;i++)await make('Unrelated '+i);
  await call('transform.setLiveBatch',{coordinates:'world',items:[
    {id:farRoot,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,2**54,42.25,35.125,1]},
    {id:shearRoot,matrix:[0,1,0,0,-1,.25,0,0,0,0,1,0,30,13,36,1]},
  ]});
  const info=await call('scene.inspect');
  const camera=digest(JSON.stringify(info.view.camera));
  const farW=info.objects.find(o=>o.hash===farChild).worldMatrix;
  const shearW=info.objects.find(o=>o.hash===shearChild).worldMatrix;
  const apply=(m,p)=>[0,1,2].map(i=>p[0]*m[i]+p[1]*m[i+4]+p[2]*m[i+8]+m[i+12]);
  const ptWorld=[36,12.3456,-3.91],ptFar=[-2,.25,-.125],ptShear=[36,12.3456,-3.91];
  const expFar=apply(farW,ptFar),expShear=apply(shearW,ptShear);
  return async()=>{
    const durations={},sizes={};
    let exact=0;
    async function step(key,args,expected){
      const start=performance.now();
      const reply=await call('view.project',args);
      durations[key]=ms(performance.now()-start);
      sizes[key]={request:bytes(['view.project',args]),reply:bytes(reply)};
      const ok=reply.point.every((x,i)=>x===expected[i]);
      if(build.label==='current')assert.ok(ok,key+' exact mm point');
      exact+=Number(ok);
    }
    await step('project',{point:ptWorld},ptWorld);
    await step('distant',{id:farChild,point:ptFar},expFar);
    await step('sheared',{id:shearChild,point:ptShear},expShear);
    return {durations,sizes,fixture:{camera,rows:35,exact}};
  };
}

// Disable a Target on a rolled camera while preserving its authored basis.
async function prepareHorizon(call,build) {
  await call('scene.new');
  const initial=(await call('scene.inspect')).view.camera;
  const make=async(name,type='group')=>(await call('scene.create',{name,type})).hash;
  const eye=await make('Eye','render'),goal=await make('Goal','target');
  await call('scene.update',{id:eye,enabled:false});
  // Creating a camera can change the active perspective. Keep the viewport
  // fixed across builds while the disabled camera remains in the hierarchy.
  if(JSON.stringify((await call('scene.inspect')).view.camera)!==JSON.stringify(initial))
    await call('view.set',{camera:initial});
  for(let i=0;i<33;i++)await make('Unrelated '+i);
  const c=Math.cos(.45),s=Math.sin(.45);
  await call('transform.setLiveBatch',{coordinates:'world',items:[
    {id:eye,matrix:[1,0,0,0,0,c,s,0,0,-s,c,0,0,0,0,1]},
    {id:goal,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,100,0,0,1]}]});
  await call('scene.update',{id:goal,params:{object:eye}});
  const history=action=>call('edit.history',{action});
  const modern=build.label!=='original';
  if(modern)await history('clear');
  return async()=>{
    const durations={},sizes={};
    let camera,correct=0;
    async function step(key,name,args,disabled){
      const start=performance.now();
      const reply=await call(name,args);
      durations[key]=ms(performance.now()-start);
      const size=sizes[key]={request:bytes([name,args]),reply:bytes(reply)};
      if(modern){
        const status=await history('status');
        assert.deepEqual([status.undoDepth,status.redoDepth],disabled?[1,0]:[0,1]);
        size.historyBytes=status.historyBytes;
      }
      const scene=await call('scene.inspect'),row=scene.objects.find(o=>o.hash===eye);
      assert.equal(scene.objects.length,35);
      assert.equal(scene.objects.find(o=>o.hash===goal).enabled,!disabled);
      assert.ok(Math.abs(row.matrix[5]-s)<1e-8);
      const w=row.worldMatrix;
      const level=Math.abs(w[9])<1e-8&&Math.abs(w[5]-1)<1e-8&&Math.abs(w[0]-1)<1e-8;
      if(build.label==='current')assert.ok(level,key+' camera roll');
      correct+=Number(level);
      camera??=digest(JSON.stringify(scene.view.camera));
    }
    await step('horizon','scene.update',{id:goal,enabled:false},true);
    await step('undo','edit.history',{action:'undo'},false);
    await step('redo','edit.history',{action:'redo'},true);
    await history('undo');
    return {durations,sizes,fixture:{camera,rows:35,correct}};
  };
}

// Enabling the parent's constraint moves the child's origin onto the Y
// axis. Its own goal must still point along +X after parent propagation.
async function prepareAim(call,build) {
  await call('scene.new');
  const make=async(name,type='group',parent)=>(await call('scene.create',{name,type,...parent&&{parent}})).hash;
  const outer=await make('Outer'),owner=await make('Aim','group',outer);
  const goal=await make('Goal','target'),turn=await make('Turn','target');
  for(let i=0;i<31;i++)await make('Unrelated '+i);
  const move=(id,axis)=>call('transform.set',{ids:[id],channel:'position',axis,value:100,coordinates:'world'});
  await move(owner,0);
  await move(goal,0);
  await move(goal,1);
  await move(turn,1);
  await call('scene.update',{id:goal,params:{object:owner}});
  await call('scene.update',{id:turn,params:{object:outer}});
  await call('scene.update',{id:turn,enabled:false});
  const history=action=>call('edit.history',{action});
  const modern=build.label!=='original';
  if(modern)await history('clear');
  return async()=>{
    const durations={},sizes={};
    let camera,correct=0;
    async function step(key,name,args,active){
      const start=performance.now();
      const reply=await call(name,args);
      durations[key]=ms(performance.now()-start);
      const size=sizes[key]={request:bytes([name,args]),reply:bytes(reply)};
      if(modern){
        const status=await history('status');
        assert.deepEqual([status.undoDepth,status.redoDepth],active?[1,0]:[0,1]);
        size.historyBytes=status.historyBytes;
      }
      const s=await call('scene.inspect'),m=s.objects.find(o=>o.hash===owner).worldMatrix;
      assert.equal(s.objects.length,35);
      const x=active?1:0,y=1-x;
      assert.ok(Math.abs(m[12]-100*y)<1e-8&&Math.abs(m[13]-100*x)<1e-8);
      const aimed=Math.abs(m[0]-x)<1e-8&&Math.abs(m[1]-y)<1e-8;
      if(build.label==='current')assert.ok(aimed,key+' child orientation');
      correct+=Number(aimed);
      camera??=digest(JSON.stringify(s.view.camera));
    }
    await step('aim','scene.update',{id:turn,enabled:true},true);
    await step('undo','edit.history',{action:'undo'},false);
    await step('redo','edit.history',{action:'redo'},true);
    await history('undo');
    return {durations,sizes,fixture:{camera,rows:35,correct}};
  };
}

// Keep the same target, parent and two constrained owners. Reset to the
// first link outside the measured calls, with the previous Redo pending.
async function prepareLink(call,build) {
  await call('scene.new');
  const group=async name=>(await call('scene.create',{type:'group',name})).hash;
  const parent=await group('Parent'),a=await group('First'),b=await group('Next');
  for(let i=0;i<31;i++)await group('Unrelated '+i);
  const hash=(await call('scene.create',{type:'target',name:'Aim',parent,params:{object:a}})).hash;
  const history=action=>call('edit.history',{action});
  const modern=build.label!=='original';
  if(modern)await history('clear');
  return async()=>{
    const durations={},sizes={};
    let camera;
    async function step(key,name,args,active){
      const start=performance.now();
      const reply=await call(name,args);
      durations[key]=ms(performance.now()-start);
      const size=sizes[key]={request:bytes([name,args]),reply:bytes(reply)};
      if(modern){
        const status=await history('status');
        assert.deepEqual([status.undoDepth,status.redoDepth],active?[1,0]:[0,1]);
        size.historyBytes=status.historyBytes;
      }
      const s=await call('scene.inspect'),row=s.objects.find(o=>o.hash===hash);
      assert.equal(s.objects.length,35);
      assert.equal(row.parent,parent);
      assert.equal(row.params.object,active?b:a);
      camera??=digest(JSON.stringify(s.view.camera));
    }
    await step('link','scene.update',{id:hash,params:{object:b}},true);
    await step('undo','edit.history',{action:'undo'},false);
    await step('redo','edit.history',{action:'redo'},true);
    await history('undo');
    return {durations,sizes,fixture:{camera,rows:35}};
  };
}

// Time complete API round trips. The previous EXE has no group result on
// update and incomplete groups on creation, wrap and promotion. Keep it in
// the comparison and record each payload size, including those differences.
async function replayReplies(call,verify){
  await call('scene.new');
  const durations={},sizes={},complete={};
  async function time(name,args){
    const start=performance.now();
    const result=await call(name,args);
    durations[name]=ms(performance.now()-start);
    sizes[name]={request:bytes([name,args]),reply:bytes(result)};
    return result;
  }
  const a=await time('scene.create',{type:'group',name:'A'});
  const b=await call('scene.create',{type:'group',name:'B'});
  const update=await time('scene.update',{id:a.hash,name:'Updated'});
  const wrap=await time('scene.group',{ids:[a.hash,b.hash]});
  const promoted=await time('scene.ungroup',{});
  const s=await call('scene.inspect');
  assert.equal(s.objects.length,2);
  assert.equal(s.objects.find(o=>o.hash===a.hash).name,'Updated');
  const projected=o=>!!o?.bounds && Array.isArray(o.sources) && o.buildError===null;
  complete.create=projected(a);
  complete.update=projected(update);
  complete.group=projected(wrap) && wrap.sources.length===2;
  complete.ungroup=promoted?.objects?.length===2 && promoted.objects.every(projected);
  if(verify){
    assert.ok(Object.values(complete).every(Boolean));
    assert.equal(update.hash,a.hash);
    assert.deepEqual(wrap.sources,[b.hash,a.hash]);
    assert.deepEqual(promoted.objects.map(o=>o.hash),[b.hash,a.hash]);
  }
  return {durations,sizes,fixture:{camera:digest(JSON.stringify(s.view.camera)),complete}};
}

// Save the custom order each time. Reusing a reopened document as the
// next source would hide the previous desktop writer's change to K.all.
async function replayHash(call,verify) {
  await call('scene.new');
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const p=await create('P'),a=await create('A',p),b=await create('B',p),z=await create('Z');
  await call('transform.set',{ids:[p],coordinates:'world',channel:'position',axis:0,value:42.25});
  await call('scene.update',{id:z,parent:p});
  await call('scene.group',{ids:[a,b]});
  const before=await call('scene.inspect');
  const durations={},sizes={};
  async function time(name,args) {
    const start=performance.now(),result=await call(name,args);
    durations[name]=ms(performance.now()-start);
    sizes[name]={request:bytes([name,args]),reply:bytes(result)};
    return result;
  }
  const saved=await time('scene.export',{format:'hash',transfer:true});
  const id=saved.transfer.id;
  let chunk;
  try {
    chunk=await time('scene.export.read',{id,offset:0,length:1048576});
    assert.ok(chunk.eof && chunk.bytes===saved.bytes);
  } finally {
    assert.ok((await call('scene.export.release',{id})).released);
  }
  sizes['scene.export'].file=saved.bytes;
  await time('scene.open',{name:'timed.hash',base64:chunk.base64});
  const after=await call('scene.inspect');
  const order=s=>s.objects.map(o=>o.name);
  const fixture={camera:digest(JSON.stringify(before.view.camera)),before:order(before),after:order(after)};
  if(verify){
    assert.deepEqual(fixture.before,['Z','Group','B','A','P']);
    const rows=s=>s.objects.map(o=>[o.hash,o.parent,o.matrix,o.worldMatrix,o.pivot]);
    assert.deepEqual(rows(after),rows(before));
    assert.equal(after.objects.find(o=>o.hash===a).worldMatrix[12],42.25);
  }
  return {durations,sizes,fixture};
}

async function measure(build,backend,counters) {
  const host=await (backend==='web'?webHost:desktopHost)(build.dir);
  try {
    assert.equal((await host.call('diagnostics.frame')).coreSourceId,build.coreSourceId);
    const run=hash?()=>replayHash(host.call,build.label==='current'):
      origin?await prepareOrigin(host.call,build):
      project?await prepareProject(host.call,build):
      horizon?await prepareHorizon(host.call,build):
      freeze?await prepareFreeze(host.call,build):
      aim?await prepareAim(host.call,build):
      link?await prepareLink(host.call,build):
      creation||target?await prepareCreation(host.call,build,backend):
      replies?()=>replayReplies(host.call,build.label==='current'):
      parent?await prepareParent(host.call,build.label!=='original'):
      precision?()=>replayPrecision(host.call,build.label==='current'):
      history?()=>replayHistory(host.call,build.label==='current'):
      nested||branches?await prepareNested(host.call,backend==='web'||build.label!=='original',
        backend==='web'||build.label==='current'):()=>replay(host.call);
    const {fixture,durations:coldMs}=await run();
    if(!modes.length && build.label==='current'){
      assert.deepEqual(fixture.before,['B','A','P']);
      assert.deepEqual(fixture.after,['Group','B','A','P']);
      assert.ok(fixture.returnedHash && fixture.helpers);
      assert.deepEqual(fixture.direct,['B','A']);
      assert.deepEqual(fixture.nested,['B','A']);
    }
    for(let i=0;i<warmup;i++)await run();
    const ids=await host.pids(),before=await counters.read(ids);
    const raw=Object.fromEntries(Object.keys(coldMs).map(k=>[k,[]])),sizes=[];
    for(let i=0;i<samples;i++){
      const sample=await run();
      assert.deepEqual(sample.fixture,fixture);
      sizes.push(sample.sizes);
      for(const name in raw)raw[name].push(sample.durations[name]);
    }
    const after=await counters.read(ids);
    assert.deepEqual(await host.pids(),ids,'Process set changed during measurement');
    const cpuCycles=after.cpuCycles-before.cpuCycles;
    assert.ok(Number.isSafeInteger(cpuCycles) && cpuCycles>0);
    const block={cpuCycles,cpuMs:ms(after.cpuMs-before.cpuMs),gpuEngineMs:ms(after.gpuEngineMs-before.gpuEngineMs),before,after};
    const summary=Object.fromEntries(Object.entries(raw).map(([name,r])=>[name,stats(r)]));
    const metric=hash?'scene.export':origin?'origin':project?'project':horizon?'horizon':freeze?'freeze':aim?'aim':link?'link':creation||target?'create':parent?'assign':history?'redo':nested||branches?'inspect.nested':'scene.group';
    console.log(build.label,backend,metric,'median',summary[metric].median,'ms');
    return {build:build.label,backend,adapter:host.adapter,launchMs:ms(host.startup),fixture,coldMs,raw,summary,sizes,block};
  }finally{await host.close();}
}
const machine={cpu:cpus()[0].model,threads:cpus().length,ram:totalmem(),windows:release(),node:process.version,gpu:driver()};
const source=digest(readFileSync(new URL(import.meta.url),'utf8').replaceAll('\r\n','\n'));
await withBuilds(async builds=>{
  const counters=counterReader(),runs=[],review=[];
  try {
    for(const build of [...builds,...builds.toReversed()])for(const backend of ['web','desktop'])
      runs.push(await measure(build,backend,counters));
    for(const backend of ['web','desktop']){
      const side=runs.filter(r=>r.backend===backend);
      for(const r of side){
        assert.deepEqual(r.adapter,side[0].adapter);
        checkInitialPerspective(builds,r.build,backend,r.fixture.camera);
        assert.deepEqual(r.fixture,side.find(s=>s.build===r.build).fixture);
      }
      for(const name of Object.keys(side[0].raw))for(const metric of ['median','p95','worst']){
        const values=build=>side.filter(s=>s.build===build).map(s=>s.summary[name][metric]);
        const old=values('accepted'),next=values('current');
        assert.equal(next.length,2);
        if(old.length && Math.min(...next)>Math.max(...old))
          review.push({backend,name,metric,previousHigh:Math.max(...old),currentLow:Math.min(...next)});
      }
    }
    const report={machine,source,warmup,samples,builds:builds.map(({dir,...b})=>b),runs,review};
    const name=hash?'hash':origin?'origin':project?'project':horizon?'horizon':freeze?'freeze':aim?'aim':link?'link':target?'target':creation?'creation':replies?'replies':parent?'parent':precision?'precision':history?'history':branches?'target-inspect':nested?'nested':'timings';
    writeFileSync(join(output,'document-'+name+'.json'),JSON.stringify(report,null,2)+'\n');
    console.log('PASS',name,'timing signals for review',review.length);
  }finally{counters.close();}
});
