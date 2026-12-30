import assert from 'node:assert/strict';

export function assertDocument(host,step,s,rows,selected,hash){
  assert.deepEqual(s.objects.map(o=>o.name),rows.map(r=>r[0]),host+' '+step+' authoring order');
  assert.deepEqual(s.selection.objects,selected.map(hash),host+' '+step+' selection');
  if(s.selection.nativeObjects)assert.deepEqual(s.selection.nativeObjects,s.selection.objects);
  for(const [i,[name,parent,local=0,world=local]] of rows.entries()){
    const o=s.objects[i];
    assert.equal(o.hash,hash(name),step+' identity '+name);
    assert.equal(o.parent,hash(parent),step+' parent '+name);
    assert.equal(o.selected,selected.includes(name),step+' selection flag '+name);
    assert.deepEqual(o.matrix,[1,0,0,0,1,0,0,0,1,local,0,0],step+' local '+name);
    assert.deepEqual(o.worldMatrix,[1,0,0,0,0,1,0,0,0,0,1,0,world,0,0,1],step+' world '+name);
  }
}

// A flat authoring row can precede its parent. Check that order independently
// of the displayed tree, and compare exact stable IDs again after each Undo.
export async function documentHierarchy(host,call) {
  const id=new Map(), x=42.25;
  const hash=n=>n==null?null:assertId(n);
  function assertId(n) {
    assert.ok(id.has(n),'Unknown fixture object '+n);
    return id.get(n);
  }
  const ids=(...names)=>names.map(hash);
  const select=(...names)=>call('scene.select',{ids:ids(...names)});
  const create=async (name,parent)=>{
    const o=await call('scene.create',{type:'group',name,...parent&&{parent:hash(parent)}});
    assert.equal(o.parent,hash(parent));
    assert.match(o.hash,/^[0-9a-f]{32}$/);
    id.set(name,o.hash);
  };
  let checks=0;
  const check=async (step,rows,selected)=>{
    const s=await call('scene.inspect');
    assertDocument(host,step,s,rows,selected,hash);
    checks++;
  };
  async function cycle(label,before,after) {
    await check(label,...after);
    await call('edit.history',{action:'undo'});
    await check('Undo '+label,...before);
    await call('edit.history',{action:'redo'});
    await check('Redo '+label,...after);
  }
  await call('scene.new');
  await create('P');
  const p=[['P']];
  await cycle('root',[[],[]],[p,['P']]);
  await create('A','P');
  const a=[['A','P'],...p];
  await cycle('child',[p,['P']],[a,['A']]);
  await create('B','P');
  const b=[['B','P'],...a];
  await cycle('second child',[a,['A']],[b,['B']]);
  await create('Z');
  const base=[['Z'],...b];
  await select('B','A');
  await check('select',base,['B','A']);
  await call('transform.set',{ids:ids('P'),channel:'position',axis:0,value:x,coordinates:'world'});
  const moved=[['Z'],['B','P',0,x],['A','P',0,x],['P',null,x]];
  await cycle('explicit transform',[base,['P']],[moved,['P']]);
  await call('scene.update',{id:hash('Z'),parent:hash('P')});
  const adopted=[['Z','P',-x,0],...moved.slice(1)];
  await cycle('reparent',[moved,['P']],[adopted,['P']]);
  await select('Z');
  const group=await call('scene.group',{ids:ids('A','B','A')});
  assert.match(group.hash,/^[0-9a-f]{32}$/);
  assert.equal(group.parent,hash('P'));
  assert.equal(group.worldMatrix[12],x);
  id.set('Group',group.hash);
  const grouped=[adopted[0],['Group','P',0,x],['B','Group',0,x],['A','Group',0,x],adopted.at(-1)];
  await cycle('group',[adopted,['Z']],[grouped,['Group']]);
  await call('scene.ungroup',{ids:ids('P')});
  const lifted=[...grouped.slice(2,4),['Z'],['Group',null,x]];
  await cycle('ungroup',[grouped,['Group']],[lifted,['Z','Group']]);
  await create('C','Group');
  const last=[['C','Group',0,x],...lifted];
  await cycle('child under translated parent',[lifted,['Z','Group']],[last,['C']]);
  await call('scene.ungroup',{ids:ids('Group')});
  const flat=[['Z'],['C',null,x],['B',null,x],['A',null,x]];
  await cycle('promote',[last,['C']],[flat,['C','B','A']]);
  // The cube uses the ordinary creation command and the same document order.
  await select('B','A');
  const cube=await call('scene.create',{type:'cube',name:'Solid'});
  id.set('Solid',cube.hash);
  const mixed=[['Solid'],...flat];
  await cycle('mixed insertion',[flat,['B','A']],[mixed,['Solid']]);
  console.log('PASS',host,checks,'document states, flat order, hierarchy, selection, local/world matrices, Undo and Redo');
  return checks;
}

// scene.update retains the flat insertion slot. A drop can also reorder rows.
// History snapshots the live selection on each side, including selection-only
// changes made between the assignment and Undo.
export async function parentAssignment(host,call,raw) {
  const ids=new Map(),x=42.25;
  const hash=n=>n==null?null:ids.get(n);
  const create=async(name,parent)=>{
    const o=await call('scene.create',{type:'group',name,...parent&&{parent:hash(parent)}});
    assert.match(o.hash,/^[0-9a-f]{32}$/);
    ids.set(name,o.hash);
  };
  const update=(parent,more)=>call('scene.update',{id:hash('A'),parent,...more});
  const history=action=>call('edit.history',{action});
  const select=(...names)=>call('scene.select',{ids:names.map(hash)});
  const pos=(name,value)=>call('transform.set',{ids:[hash(name)],channel:'position',axis:0,value,coordinates:'world'});
  let checks=0;
  const check=async(step,rows,selected)=>{
    const state=await call('scene.inspect');
    assertDocument(host,step,state,rows,selected,hash);
    for(const o of state.objects)if(o.pos)assert.deepEqual(o.pos,o.worldMatrix.slice(12,15));
    checks++;
  };
  await call('scene.new');
  await create('A');
  await create('Gap');
  await create('B');
  await pos('B',x);
  const selection=await select('Gap','B','Gap');
  const prefix=[['B',null,x],['Gap']],ordered=['B','Gap'];
  const root=[...prefix,['A']],child=[...prefix,['A','B',-x,0]];
  assert.deepEqual(selection.objects,ordered.map(hash));
  assert.deepEqual(selection.ids,selection.objects);
  assert.equal(selection.primary,hash('Gap'));
  await check('reverse selection',root,ordered);
  await update(hash('B'));
  await check('assign across gap',child,ordered);
  await select('A');
  if(raw){
    const invalid={id:hash('A'),name:'Rejected',parent:null};
    for(const [args,code] of [[invalid,'INVALID_ARGUMENT'],[{...invalid,parent:3},'INVALID_ARGUMENT'],
      [{...invalid,id:hash('B'),parent:hash('A')},'INVALID_ARGUMENT'],
      [{...invalid,parent:'f'.repeat(32)},'NOT_FOUND']]){
      const error=await raw('scene.update',args);
      assert.equal(error.code,code,JSON.stringify(error));
    }
    const batch=await raw('api.batch',{commands:[{name:'scene.create',args:{type:'group',name:'Rejected'}},
      {name:'scene.update',args:invalid}]});
    assert.equal(batch.code,'INVALID_ARGUMENT',JSON.stringify(batch));
    const rollback=await raw('api.batch',{atomic:true,commands:[
      {name:'scene.create',args:{type:'group',name:'Temporary'},as:'temp'},
      {name:'scene.update',args:{...invalid,parent:{$ref:'temp.hash'}}},
      {name:'scene.ungroup',args:{ids:['f'.repeat(32)]}}
    ]});
    assert.equal(rollback.failedIndex,2,JSON.stringify(rollback));
    assert.deepEqual(rollback.results.map(r=>r.ok),[true,true,false]);
    assert.equal(rollback.completed,0);
    assert.equal(rollback.rolledBack,true);
    assertDocument(host,'rollback referenced parent',await call('scene.inspect'),child,['A'],hash);
  }
  await update(hash('B'));
  await check('same parent',child,['A']);
  await history('undo');
  await check('undo with selection',root,ordered);
  await history('redo');
  await check('redo with selection',child,['A']);
  ids.set('Renamed',hash('A'));
  const detached=[...prefix,['Renamed']];
  await update('',{name:'Renamed'});
  await check('detach and rename',detached,['Renamed']);
  await history('undo');
  await check('undo detach and rename',child,['A']);
  await history('redo');
  await check('redo detach and rename',detached,['Renamed']);

  await call('scene.new');
  await create('P');
  await create('A','P');
  await create('B','P');
  await pos('A',0.25);
  await pos('B',x);
  const far=2**54;
  await pos('P',far);
  const distant=local=>[['B','P',x,far+x],local,['P',null,far]];
  const before=distant(['A','P',0.25,far]),after=distant(['A','B',-42,far]);
  await check('distant ancestor',before,['P']);
  await update(hash('B'));
  await check('preserve sub-unit placement',after,['P']);
  await history('undo');
  await check('undo precise placement',before,['P']);
  await history('redo');
  await check('redo precise placement',after,['P']);
  console.log('PASS',host,checks,'parent assignment states, ordered selection, stable row, precision and history');
  return checks;
}

// A position edit moves a stable owner and leaves the current selection
// alone on replay. The independent parent edit above swaps its selection.
export async function absolutePosition(host,call,raw) {
  const x=42.25,far=2**54,ids=new Map();
  const hash=name=>name==null?null:ids.get(name);
  const create=async(name,parent)=>{
    const row=await call('scene.create',{type:'group',name,...parent&&{parent:hash(parent)}});
    assert.match(row.hash,/^[0-9a-f]{32}$/);
    ids.set(name,row.hash);
  };
  const select=name=>call('scene.select',{ids:[hash(name)]});
  const set=async(name,value,coordinates='world')=>{
    const r=await call('transform.set',{...name&&{ids:[hash(name)]},channel:'position',axis:0,value,coordinates});
    assert.deepEqual(r.position,[value,0,0],host+' returned X '+value);
  };
  let count=0;
  const check=async(label,rows,selected)=>{
    assertDocument(host,label,await call('scene.inspect'),rows,[selected],hash);
    count++;
  };
  const cycle=async(label,from,to,live)=>{
    await call('edit.history',{action:'undo'});
    await check('undo '+label,from,live);
    await call('edit.history',{action:'redo'});
    await check('redo '+label,to,live);
  };
  await call('scene.new');
  for(const name of ['A','Gap','B'])await create(name);
  const roots=value=>[['B',null,value],['Gap'],['A']];
  const base=roots(0),placed=roots(x);
  await select('A');
  await check('prior selection',base,'A');
  await set('B',x);
  await check('explicit X',placed,'B');
  await select('Gap');
  await call('edit.history',{action:'undo'});
  await check('unrelated selection survives Undo',base,'Gap');
  await set(null,0);
  await call('edit.history',{action:'redo'});
  await check('no-op keeps Redo',placed,'Gap');
  await set('B',x);
  await cycle('repeat X',base,placed,'B');
  await set('B',far);
  await check('far position',roots(far),'B');
  await set('B',x);
  await check('absolute X from distant position',placed,'B');
  await select('Gap');
  await cycle('recover far position',roots(far),placed,'Gap');

  await create('Child','B');
  const opened=[['Child','B',0,x],...placed],world=[['Child','B',x,2*x],...placed];
  await set('Child',2*x);
  await check('world under B',world,'Child');
  await select('A');
  await cycle('world under B',opened,world,'A');
  const local=[['Child','B',-x,0],...placed];
  await set('Child',-x,'object');
  await check('object relative to B',local,'Child');
  await cycle('object relative to B',world,local,'Child');
  await select('A');
  await set(null,x);
  const moved=[...local.slice(0,-1),['A',null,x]];
  await check('implicit X',moved,'A');
  await select('B');
  await cycle('implicit X',local,moved,'B');
  if(raw){
    const rollback=await raw('api.batch',{atomic:true,commands:[
      {name:'transform.set',args:{ids:[hash('A')],channel:'position',axis:0,value:-x,coordinates:'world'}},
      {name:'scene.ungroup',args:{ids:['f'.repeat(32)]}}
    ]});
    assert.equal(rollback.failedIndex,1,JSON.stringify(rollback));
    assert.equal(rollback.rolledBack,true);
    assert.equal(rollback.completed,0);
    assertDocument(host,'rollback position',await call('scene.inspect'),moved,['B'],hash);
  }
  console.log('PASS',host,count,'absolute position states, live selection, distant origin and replay');
  return count;
}

// Authored order and the requested focus are independent. Compare the public
// result, live Browser, per-object flags and viewport after every operation.
export async function objectSelection(host,call,raw) {
  await call('scene.new');
  const ids=new Map(),x=42.25;
  for(const name of ['A','Gap','B']){
    const o=await call('scene.create',{name,type:'group'});
    ids.set(name,o.hash);
  }
  const hash=n=>n==null?null:ids.get(n);
  const rows=[['B',null,x],['Gap'],['A']],child=[...rows.slice(0,2),['A','B',-x,0]];
  const order=['B','Gap'];
  await call('transform.set',{ids:[hash('B')],coordinates:'world',axis:0,channel:'position',value:x});
  let checks=0;
  function result(s,names,focus) {
    assert.deepEqual(s.objects,names.map(hash));
    assert.deepEqual(s.ids,s.objects);
    assert.equal(s.count,names.length);
    assert.equal(s.primary,hash(focus));
    assert.equal(s.mode,'object');
    assert.equal(s.scope,'objects');
    assert.deepEqual(s.components,[]);
    if(s.nativeObjects)assert.deepEqual(s.nativeObjects,s.objects);
  }
  async function check(label,expected,names,focus){
    const state=await call('scene.inspect');
    assertDocument(host,label,state,expected,names,hash);
    assert.equal(state.selection.primary,hash(focus),host+' primary '+label);
    assert.equal(state.selection.count,names.length);
    checks++;
  }
  async function select(request,names,expected=rows){
    const args={ids:request.map(hash)};
    const reply=raw?await raw('scene.select',args):{ok:true,result:await call('scene.select',args)};
    assert.equal(reply.ok,true);
    result(reply.result,names,request[0]);
    await check('selection '+request.join(','),expected,names,request[0]);
  }
  await select(['Gap','B','Gap'],order);
  await select(['B','Gap'],order);
  await select(['Gap','B'],order);
  await select([],[]);
  await select(['A'],['A']);
  await select(['Gap','B'],order);
  await call('scene.update',{id:hash('A'),parent:hash('B')});
  await check('assignment',child,order,'Gap');
  await select(['A'],['A'],child);
  await call('edit.history',{action:'undo'});
  await check('undo recovers primary',rows,order,'Gap');
  await select(['B','Gap'],order);
  await call('edit.history',{action:'redo'});
  await check('selection change keeps Redo',child,['A'],'A');
  await call('edit.history',{action:'undo'});
  await check('replay updated primary',rows,order,'B');
  if(raw){
    const missing='f'.repeat(32);
    for(const [args,code] of [[{ids:[hash('A'),missing]},'NOT_FOUND'],[{ids:[null]},'INVALID_ARGUMENT'],
      [{ids:[],mode:'invalid'},'INVALID_ARGUMENT']]){
      const error=await raw('scene.select',args);
      assert.equal(error.code,code,JSON.stringify(error));
    }
    assert.equal((await raw('api.batch',{atomic:true,commands:[{name:'scene.select',args:{ids:[]}}]})).code,'INVALID_ARGUMENT');
    await check('rejected input',rows,order,'B');
    const batch=await raw('api.batch',{commands:[
      {name:'scene.select',as:'pick',args:{ids:[hash('Gap'),hash('B')]}},
      {name:'scene.select',args:{ids:[{$ref:'pick.primary'}]}},
      {name:'scene.select',args:{ids:{$ref:'pick.objects'}}},
      {name:'scene.select',args:{ids:{$ref:'pick.ids'}}}
    ]});
    assert.equal(batch.ok,true,JSON.stringify(batch).slice(0,450));
    result(batch.results[0].result,order,'Gap');
    result(batch.results[1].result,['Gap'],'Gap');
    for(const i of [2,3])result(batch.results[i].result,order,'B');
    await check('batch references',rows,order,'B');
  }
  console.log('PASS',host,checks,'selection states, ordered IDs, primary focus and replay');
  return checks;
}

// Target and group descriptions use the same public fields. The stable
// identity across hosts is hash. Each host keeps its own live handle.
function compareDescriptor(label,reply,expected){
  for(const key of ['id','hash','type','name','parent','visible','enabled','selected','editable',
      'sources','params','matrix','pivot','worldMatrix','bounds','tags','mesh','spline','evaluation','buildError']){
    assert.ok(Object.hasOwn(reply,key),label+' missing '+key);
    assert.deepEqual(reply[key],expected[key],label+' '+key);
  }
}

export async function solidPlacement(host,call){
  await call('scene.new');
  const history=action=>call('edit.history',{action});
  const group=(await call('scene.create',{type:'group'})).hash;
  await call('transform.set',{ids:[group],channel:'position',axis:0,coordinates:'world',value:42.25});
  const parent=(await call('scene.create',{type:'target',parent:group})).hash;
  const read=async hash=>{
    const {objects}=await call('scene.inspect');
    const target=objects.find(o=>o.hash===parent),o=objects.find(o=>o.hash===hash);
    const {undoDepth,redoDepth}=await history('status');
    return {placement:o?[o.parent,o.matrix[9],o.worldMatrix[12]]:null,sources:target.sources,
      bounds:target.bounds,depth:[undoDepth,redoDepth]};
  };
  const empty=(await read(null)).bounds;
  let checks=0;
  for(const type of ['cube','sphere','cylinder','tube','capsule','nut','washer','bolt']){
    await history('clear');
    const child=await call('scene.create',{type,parent});
    const why=host+' '+type+' placement',placement=[parent,0,42.25];
    assert.deepEqual([child.parent,child.matrix[9],child.worldMatrix[12]],placement,why);
    const after=await read(child.hash);
    assert.deepEqual(after.placement,placement,why);
    assert.deepEqual(after.sources,[child.hash],why);
    assert.deepEqual(after.depth,[1,0]);
    assert.ok((await history('undo')).changed);
    assert.deepEqual(await read(child.hash),{placement:null,sources:[],bounds:empty,depth:[0,1]},why+' Undo');
    assert.ok((await history('redo')).changed);
    assert.deepEqual(await read(child.hash),after,why+' Redo');
    await history('undo');
    checks+=3;
  }
  const root=(await call('scene.create',{type:'cube'})).hash;
  await history('clear');
  await call('scene.update',{id:root,parent});
  const moved=await read(root);
  assert.deepEqual(moved.placement,[parent,-42.25,0],host+' existing cube keeps world origin');
  await history('undo');
  assert.deepEqual((await read(root)).placement,[null,0,0]);
  await history('redo');
  assert.deepEqual(await read(root),moved);
  checks+=3;
  console.log('PASS',host,checks,'solid placement states, Target bounds and unchanged world frame on reparent');
  return checks;
}

// Re-orienting around a zero pivot must leave the origin at its authored
// position even when one world axis is much larger than the other two.
export async function targetOrigin(host,call){
  let checks=0;
  const make=async(name,type)=>(await call('scene.create',{name,type})).hash;
  const frame=([x,y,z],t=0)=>[1,0,0,0,0,Math.cos(t),Math.sin(t),0,0,-Math.sin(t),Math.cos(t),0,x,y,z,1];
  for(const [label,kind,p,offset,angle] of [
    ['near','group',[500,42.25,35.125],[0,100,0],0],
    ['target','group',[2**54,42.25,35.125],[0,100,0],0],
    ['inverse','group',[-(2**54),42.25,35.125],[0,0,100],0],
    ['diagonal','group',[2**54,42.25,35.125],[100,100,100],0],
    ['camera','render',[120,42.25,2**54],[100,0,0],.45],
    ['mixed','render',[2**54,42.25,35.125],[0,0,100],.45],
    ['small','group',[2**30,.000000125,-.000000375],[0,100,0],0],
  ]){
    await call('scene.new');
    const owner=await make('Owner',kind),goal=await make('Locator','target');
    const end=offset.map((x,i)=>p[i]+x);
    await call('transform.setLiveBatch',{coordinates:'world',items:[
      {id:owner,matrix:frame(p,angle)},{id:goal,matrix:frame(end)}]});
    const capture=async stage=>{
      const why=host+' '+label+' '+stage;
      const info=await call('scene.inspect'),row=info.objects.find(o=>o.hash===owner);
      const projected=(await call('view.project',{id:owner,point:[0,0,0]})).point;
      const active=stage==='active'||stage==='undo';
      const dir=active?offset.map(x=>x/Math.hypot(...offset)):[1,0,0];
      const local=row.matrix.slice(9,12),w=row.worldMatrix;
      assert.ok(w.slice(0,3).every((x,i)=>Math.abs(x-dir[i])<1e-12),why+' aimed X');
      assert.ok(local.every((x,i)=>Math.abs(x-p[i])<1e-18),why+' authored position');
      assert.deepEqual(w.slice(12,15),local,why+' evaluated origin');
      assert.deepEqual(projected,local,why+' projected origin');
      checks++;
    };
    await capture('free');
    await call('scene.update',{id:goal,params:{object:owner}});
    await capture('active');
    await call('edit.history',{action:'clear'});
    await call('scene.update',{id:goal,enabled:false});
    await capture('disabled');
    await call('edit.history',{action:'undo'});
    await capture('undo');
    await call('edit.history',{action:'redo'});
    await capture('redo');
  }
  assert.equal(checks,35);
  console.log('PASS',host,checks,'Target and camera origins, tiny offsets and distant coordinates');
  return checks;
}

// Project world and local millimetre points without metre round-trip across
// all four views, single and quad layouts, eye boundaries and 2^50 mm offsets.
export async function pointProjection(host,call){
  let checks=0;
  const make=async(name,type='group',parent)=>(await call('scene.create',{name,type,...parent&&{parent}})).hash;
  const at=(x,y,z)=>[1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1];
  const place=(id,matrix)=>call('transform.setLiveBatch',{coordinates:'world',items:[{id,matrix}]});
  const points=[[36,12.3456,-3.91],[2**54-2,.25,-.125],[.000000125,-.000000375,.00000625],[0,0,0],[-2,0,0]];
  await call('scene.new');
  await call('view.set',{index:0,single:true});
  const root=await make('Root'),object=await make('Child','group',root),other=await make('Other');
  const checkExact=async(label,id)=>{
    const info=await call('scene.inspect');
    const m=id?info.objects.find(o=>o.hash===id).worldMatrix:at(0,0,0);
    for(const point of points){
      const expected=[0,1,2].map(i=>point[0]*m[i]+point[1]*m[i+4]+point[2]*m[i+8]+m[i+12]);
      const res=await call('view.project',{...id&&{id},point});
      assert.deepEqual(res.point,expected,host+' '+label+' exact mm '+JSON.stringify(point));
      checks++;
    }
  };
  await checkExact('direct');
  await checkExact('identity',object);
  // Selection independence: selecting an unrelated object never alters projection.
  await call('scene.select',{ids:[other]});
  await checkExact('selection-independent',object);
  await place(root,at(2**54,42.25,35.125));
  await checkExact('distant-parent',object);
  await place(root,[0,1,0,0,-1,.25,0,0,0,0,1,0,30,13,36,1]);
  await checkExact('sheared-parent',object);
  // Evaluated camera child keeps exact mm projection after horizon leveling.
  const camEnt=await make('Cam','render'),marker=await make('Marker','group',camEnt);
  const roll=.45,cr=Math.cos(roll),sr=Math.sin(roll);
  await place(camEnt,[1,0,0,0,0,cr,sr,0,0,-sr,cr,0,100,200,300,1]);
  await call('scene.update',{id:camEnt,enabled:false});
  await checkExact('camera-child',marker);

  // Exact screen NDC across Persp + 3 Ortho views, single and quad layouts,
  // front/behind-eye boundaries, ortho deep depths and 2^50 mm floating origin.
  const emptyPersp=[-Math.PI/4,Math.PI/6,.4,0,-34.64101615137755,-259.8076211353316,
    0,155.88457268119896,441.18477472195775,400.22586011784745,-441.1847747219578,987.2689603142601];
  const cam27=[...emptyPersp,120.5,-80.25,400,-50,75.5,300,200,-30,250,0,1,2,4,4,4];
  const tanHalf=Math.tan(Math.PI/8);
  const a=emptyPersp[0],b=emptyPersp[1],ca=Math.cos(a),sa=Math.sin(a),cb=Math.cos(b),sb=Math.sin(b);
  const R=[ca,0,-sa],U=[sb*sa,cb,sb*ca],F=[cb*sa,-sb,cb*ca],eye=emptyPersp.slice(8,11);
  const add=(p,v,s=1)=>p.map((x,i)=>x+v[i]*s);

  await call('view.set',{camera:cam27});
  let singlePerspHalfH=0;
  for(const single of [true,false]){
    await call('view.set',{index:0,single});
    const c=await call('view.project',{point:add(eye,F,500)});
    const top=await call('view.project',{point:add(add(eye,F,500),U,500*tanHalf)});
    const test=await call('view.project',{point:add(add(add(eye,F,500),R,120),U,-80)});
    assert.ok(c.visible&&top.visible&&test.visible&&c.screen&&top.screen&&test.screen,host+' persp visible single='+single);
    const halfH=c.screen[1]-top.screen[1];
    assert.ok(halfH>50,host+' positive halfH');
    if(single)singlePerspHalfH=halfH;
    else assert.ok(halfH<singlePerspHalfH*.7,host+' quad pane shrinks height');
    const ndcX=(test.screen[0]-c.screen[0])/halfH,ndcY=(c.screen[1]-test.screen[1])/halfH;
    assert.ok(Math.abs(ndcX-120/(500*tanHalf))<1e-9,host+' persp ndcX single='+single);
    assert.ok(Math.abs(ndcY-(-80)/(500*tanHalf))<1e-9,host+' persp ndcY single='+single);
    checks++;
  }
  await call('view.set',{index:0,single:true});
  // Perspective eye boundaries: 0.005 mm in front is visible; 0 mm and -10 mm behind are not visible.
  const tinyFront=await call('view.project',{point:add(add(eye,F,.005),R,.001)});
  assert.ok(tinyFront.visible&&tinyFront.screen?.every(Number.isFinite),host+' 0.005mm front visible');
  for(const d of [0,-10,-500]){
    const behind=await call('view.project',{point:add(add(eye,F,d),R,10)});
    assert.equal(behind.visible,false,host+' behind eye visible=false d='+d);
    assert.equal(behind.screen,null,host+' behind eye screen=null d='+d);
    checks++;
  }
  // All 3 Orthographic views (Top=1, Right=2, Front=3) + deep ±3001 km depth no-clip!
  const orthoSpec=[
    [1,[120.5,0,-80.25],400,[1,0,0],[0,0,1],[0,-1,0]],
    [2,[-50,75.5,0],300,[1,0,0],[0,1,0],[0,0,-1]],
    [3,[0,-30,200],250,[0,0,1],[0,1,0],[1,0,0]],
  ];
  for(const [idx,center,halfH,oR,oU,oF] of orthoSpec){
    await call('view.set',{index:idx,single:true});
    const c=await call('view.project',{point:center});
    const top=await call('view.project',{point:add(center,oU,halfH)});
    const off=await call('view.project',{point:add(add(add(center,oR,halfH*.4),oU,-halfH*.25),oF,-1001e6)});
    const deep=await call('view.project',{point:add(center,oF,3001e6)});
    assert.ok(c.visible&&top.visible&&off.visible&&deep.visible,host+' ortho visible idx='+idx);
    const pxH=c.screen[1]-top.screen[1];
    assert.ok(pxH>50,host+' ortho pxH');
    assert.ok(Math.abs((off.screen[0]-c.screen[0])/pxH-.4)<1e-9,host+' ortho ndcX idx='+idx);
    assert.ok(Math.abs((c.screen[1]-off.screen[1])/pxH-(-.25))<1e-9,host+' ortho ndcY idx='+idx);
    assert.ok(Math.hypot(deep.screen[0]-c.screen[0],deep.screen[1]-c.screen[1])<1e-9,host+' ortho deep no-clip idx='+idx);
    checks++;
  }
  // Floating-origin 2^50 mm perspective camera projection stays sub-1e-9 NDC!
  const X0=2**50,farPersp=emptyPersp.slice();
  farPersp[5]+=X0;farPersp[8]+=X0;
  await call('view.set',{camera:[...farPersp,0,0,500,0,0,500,0,0,500,0,1,2,4,4,4]});
  const farEye=farPersp.slice(8,11);
  const dot3=(u,v)=>u[0]*v[0]+u[1]*v[1]+u[2]*v[2];
  const exactNorm=pt=>{
    const rel=[pt[0]-farEye[0],pt[1]-farEye[1],pt[2]-farEye[2]];
    const vz=dot3(rel,F);
    return [dot3(rel,R)/(vz*tanHalf),dot3(rel,U)/(vz*tanHalf)];
  };
  const pA=[X0+50,25,-30],pB=[X0+50,125,-30],pC=[X0+50,25,70];
  const [fA,fB,fC]=await Promise.all([pA,pB,pC].map(point=>call('view.project',{point})));
  assert.ok(fA.visible&&fB.visible&&fC.visible&&fA.screen&&fB.screen&&fC.screen,host+' 2^50 visible');
  const [eA,eB,eC]=[pA,pB,pC].map(exactNorm);
  const fHalfH=(fA.screen[1]-fB.screen[1])/(eB[1]-eA[1]);
  assert.ok(fHalfH>50,host+' 2^50 positive halfH');
  assert.ok(Math.abs((fC.screen[0]-fA.screen[0])/fHalfH-(eC[0]-eA[0]))<1e-9,host+' 2^50 ndcX');
  assert.ok(Math.abs((fA.screen[1]-fC.screen[1])/fHalfH-(eC[1]-eA[1]))<1e-9,host+' 2^50 ndcY');
  checks++;

  // Negative cases & zero history side effects.
  await call('edit.history',{action:'clear'});
  const histBefore=await call('edit.history',{action:'status'});
  await assert.rejects(()=>call('view.project',{id:'0'.repeat(32),point:[1,2,3]}));
  await assert.rejects(()=>call('view.project',{point:[1,2]}));
  const histAfter=await call('edit.history',{action:'status'});
  assert.deepEqual([histAfter.undoDepth,histAfter.redoDepth],[histBefore.undoDepth,histBefore.redoDepth],host+' view.project zero history side effects');
  checks++;

  // Restore clean startup perspective for subsequent checks.
  await call('scene.new');
  assert.equal(checks,40);
  console.log('PASS',host,checks,'exact mm point projections, 4 views, quad, eye bounds, 2^50 mm and negative checks');
  return checks;
}

// The same bytes must give ownership to the same active transform paths.
// Author the keys once to isolate navigation from the track import adapters.
export async function cameraDependencies(web,desktop){
  const {save}=await import('./document-author-checks.mjs');
  const cases=['camera','direct','parent','parentTarget','locatorParent','nested','losing','winning','disabled','unrelated'];
  const create=async(type,name,parent,object)=>(await web('scene.create',{type,name,...parent&&{parent},
    ...object?{params:{object}}:type==='render'?{params:{renderer:'Viewport',realtime:'off'}}:{}})).hash;
  const read=async(call,expected,label)=>{
    const {view}=await call('scene.inspect');
    assert.equal(view.navigationOwnedByAnimation,expected,label+' ownership');
    const camera=[...view.camera];
    camera[8]+=33.25;
    const apply=()=>call('view.set',{index:0,camera});
    if(expected)await assert.rejects(apply,/animation/i,label);
    else await apply();
    const after=(await call('scene.inspect')).view.camera;
    if(expected)assert.deepEqual(after,view.camera,label+' stable pose');
    else assert.notDeepEqual(after,view.camera,label+' manual navigation');
  };
  for(const key of cases){
    await web('scene.new');
    const parent=await create('group','Rig'),camera=await create('render','Camera',parent);
    const arm=await create('group','Arm');
    const aim=await create('target','Preferred',arm,key==='parentTarget'?parent:camera);
    const nested=key==='nested'?await create('target','Follow',null,arm):null;
    if(['winning','losing'].includes(key))await create('target','Second',null,camera);
    await web('transform.set',{ids:[aim],channel:'position',coordinates:'world',axis:0,value:250});
    if(key==='disabled')await web('scene.update',{id:aim,enabled:false});
    const ordered=(await web('scene.inspect')).objects.filter(o=>o.type==='target');
    const id=key==='unrelated'?await create('group','Other'):
      {camera,direct:aim,parent,parentTarget:aim,locatorParent:arm,nested,disabled:aim,
        winning:ordered.at(-1).hash,losing:ordered[0].hash}[key];
    for(const [frame,value] of [[0,[250,20,100]],[30,[450,100,200]]])
      await web('animation.key',{id,path:'position',frame,value,interpolation:'hard'});
    const input=await save(web),expected=!['losing','disabled','unrelated'].includes(key);
    for(const [host,call] of [['PWA',web],['EXE',desktop]]){
      const label=host+' camera '+key;
      await call('scene.open',input);
      await read(call,expected,label);
      if(key!=='nested')continue;
      await call('scene.update',{id:aim,enabled:false});
      assert.equal((await call('scene.inspect')).view.navigationOwnedByAnimation,false,label+' disabled');
      for(const action of ['undo','redo']){
        assert.ok((await call('edit.history',{action})).changed,label+' '+action);
        assert.equal((await call('scene.inspect')).view.navigationOwnedByAnimation,action==='undo',label+' '+action);
      }
    }
  }
  console.log('PASS PWA and EXE',cases.length,'camera dependency files, effective locks, manual moves and binding history');
  return cases.length;
}

// Both editors consume the same keys. Compare sampled poses in millimetres
// across the browser vector channel and three independent desktop axes.
export async function cameraTransfers(web,hosts){
  const {save,history}=await import('./document-author-checks.mjs');
  await web('scene.new');
  const rig=(await web('scene.create',{type:'group',name:'Rig'})).hash;
  const camera=(await web('scene.create',{type:'render',name:'Eye',parent:rig,
    params:{renderer:'Viewport',realtime:'off'}})).hash;
  const key=(call,id,frame,value)=>call('animation.key',{id,path:'position',frame,value,interpolation:'hard'});
  await key(web,camera,0,[250,20,100]);
  await key(web,camera,30,[450,100,200]);
  const file=await save(web),middle=[350,60,150],edited=[710,-45,600];
  let checks=0;
  async function inspect([host,call],label,count,changed=null){
    const {view,objects}=await call('scene.inspect');
    const cameras=objects.filter(o=>o.type==='render');
    const tracks=(await call('animation.inspect')).channels, axes=host==='PWA'?1:3;
    const step=host+' '+label;
    assert.equal(cameras.length,count,step+' camera count');
    assert.equal(view.navigationOwnedByAnimation,!!count,step+' live ownership');
    assert.equal(tracks.length,count*axes,step+' no orphan channels');
    if(count){
      const ids=cameras.map(o=>o.hash);
      const sample=await call('animation.sampleTransforms',{ids,timeSec:.25});
      const frames=sample.objects?.map(o=>o.world)??sample.items.map(o=>o.matrix);
      for(const [i,{hash,enabled}] of cameras.entries()){
        assert.equal(enabled,hash===camera||!ids.includes(camera),step+' active camera');
        assert.equal(tracks.filter(t=>(t.target??t.id)===hash).length,axes,step+' live channels');
        assert.deepEqual(frames[i].slice(12,15),hash===changed?edited:middle,step+' frame 15');
      }
    }
    ++checks;
    return cameras.find(o=>o.hash!==camera)?.hash;
  }
  for(const host of hosts){
    const [name,call]=host;
    const copy=async()=>{
      await call('scene.select',{ids:[rig]});
      await call('edit.copy');
    };
    for(const op of ['scene.duplicate','edit.paste','scene.delete']){
      await call('scene.open',file);
      await inspect(host,op+' open',1);
      if(op==='edit.paste'){await copy();await call(op);}
      else await call(op,{ids:[rig]});
      const count=op==='scene.delete'?0:2;
      const other=await inspect(host,op,count);
      for(const action of ['undo','redo','undo','redo']){
        assert.ok((await history(call,action)).changed,name+' '+op+' '+action);
        const id=await inspect(host,op+' '+action,action==='undo'?1:count);
        if(action==='redo')assert.equal(id,other,name+' restored identity');
      }
      if(other){
        await key(call,other,15,edited);
        await inspect(host,op+' independent edit',2,other);
        assert.ok((await history(call,'undo')).changed);
        await inspect(host,op+' undo key',2);
        assert.ok((await history(call,'redo')).changed);
        await inspect(host,op+' redo key',2,other);
      }
      const output=await save(call);
      for(const peer of hosts){
        await peer[1]('scene.open',output);
        await inspect(peer,'reopen '+name+' '+op,count,other);
      }
    }
    await call('scene.open',file);
    await copy();
    await key(call,camera,15,edited);
    await call('edit.paste');
    await inspect(host,'frozen keys',2,camera);
    await call('scene.new');
    await call('edit.paste');
    await inspect(host,'paste into empty document',1);
  }
  console.log('PASS',checks,'animated camera transfer states, selection history and reciprocal HASH');
  return checks;
}

export async function animatedHierarchy(web,hosts,page){
  const {save,history}=await import('./document-author-checks.mjs');
  await web('scene.new');
  const group=(name,parent)=>web('scene.create',{type:'group',name,...parent&&{parent}}).then(o=>o.hash);
  const rig=await group('Rig'),slide=await group('Slide',rig),station=await group('Station');
  for(const [i,id] of [rig,slide,station].entries())for(const frame of [0,20])
    await web('animation.key',{id,path:'position',frame,value:[(i+1)*frame,0,3],interpolation:'hard'});
  const file=await save(web);
  let checks=0;
  for(const [host,call] of hosts){
    const axes=host==='PWA'?1:3;
    await call('scene.open',file);
    const inspect=async(stage,grouped,order)=>{
      const ids=(await call('scene.inspect')).objects.map(o=>o.hash);
      const channels=(await call('animation.inspect')).channels.map(c=>c.target??c.id);
      const sample=await call('animation.sampleTransforms',{ids,timeSec:1/6});
      const matrices=sample.objects?.map(o=>o.world)??sample.items.map(o=>o.matrix);
      const label=host+' animated Ungroup '+stage;
      assert.deepEqual(ids,grouped?[station,slide,rig]:[station,slide],label);
      assert.deepEqual(matrices.map(m=>m[12]),grouped?[30,30,10]:[30,20],label+' frame 10');
      assert.deepEqual([...channels].sort(),ids.flatMap(h=>Array(axes).fill(h)).sort(),label+' live channels');
      if(order)assert.deepEqual(channels,order,label+' track order');
      ++checks;
      return channels;
    };
    const before=await inspect('open',true),after=before.filter(id=>id!==rig);
    await call('scene.ungroup',{ids:[rig]});
    await inspect('release',false,after);
    for(const action of ['undo','redo','undo','redo']){
      assert.ok((await history(call,action)).changed);
      await inspect(action,action==='undo',action==='undo'?before:after);
    }
    await call('scene.open',await save(call));
    await inspect('reopen',false);
  }
  await web('scene.open',file);
  assert.deepEqual(await page.evaluate(([retired,live])=>{
    const saved={channels:frameCurves.channels,selection:frameCurves.selection,editing:frameCurves.editing};
    try{
      const id=frameNodeByHash(retired).id;
      frameCurves.channels=[{id:'gone',h:id},{id:'keep',h:frameNodeByHash(live).id}];
      frameCurves.selection=[{id:'gone',f:0},{id:'keep',f:0}];
      frameCurves.editing=true;
      frameWithdrawChannels(new Set([id]));
      return [frameCurves.editing,...frameCurves.selection.map(k=>k.id)];
    }finally{Object.assign(frameCurves,saved);}
  },[slide,station]),[true,'keep']);
  await web('scene.open',file);
  await page.evaluate(hash=>{
    // Removing the final animated attribute leaves a live, empty owner map.
    frameChannels.get(frameNodeByHash(hash).id).delete('position');
  },rig);
  await web('scene.ungroup',{ids:[rig]});
  assert.ok((await history(web,'undo')).changed);
  assert.equal(await page.evaluate(hash=>frameChannels.get(frameNodeByHash(hash).id)?.size,rig),0);
  await web('scene.open',file);
  const mesh=(await web('mesh.create',{vertices:[-60,-40,0,60,-40,0,60,40,0],indices:[0,1,2]})).hash;
  const order=(await web('scene.inspect')).objects.map(o=>o.hash);
  assert.ok(order.includes(mesh));
  // The event projection, animation maps and resident records must survive
  // prepend, withdrawal and replay without retaining withdrawn owner data.
  await page.evaluate(([hash,id])=>{
    const n=frameNodeByHash(hash),s=frameEngine.scene;
    const mesh=s.meshes.find(m=>m.hashId===id);
    window.copyProbe=[n,frameChannels.get(n.id),s.records.get(FrameHash.address(hash,'name')),mesh,s.topologyRevision];
  },[station,mesh]);
  try{
    await web('scene.duplicate',{ids:[rig]});
    const ids=(await web('scene.inspect')).objects.map(o=>o.hash),added=ids.slice(0,2);
    assert.deepEqual(ids.slice(2),order);
    for(const step of ['duplicate','undo','redo']){
      if(step!=='duplicate')assert.ok((await history(web,step)).changed);
      const present=step!=='undo';
      const actual=await page.evaluate(([hash,added])=>{
        const n=frameNodeByHash(hash),m=frameEngine.scene.records;
        const [owner,tracks,name,mesh,revision]=window.copyProbe;
        return {
          geometry:!!mesh&&frameEngine.scene.meshes.includes(mesh)&&revision===frameEngine.scene.topologyRevision,
          order:m.get(FrameHash.K.all).value,
          stable:owner===n&&tracks===frameChannels.get(n.id)&&!!name&&name===m.get(FrameHash.address(hash,'name')),
          rows:added.map(id=>['name','matrix','parameters'].map(k=>m.has(FrameHash.address(id,k))))
        };
      },[station,added]);
      assert.deepEqual(actual.order,present?ids:ids.slice(2),step+' owner list');
      assert.ok(actual.geometry,step+' keeps existing topology');
      assert.ok(actual.stable,step+' keeps the original rows');
      assert.deepEqual(actual.rows,added.map(()=>[present,present,present]),step+' copy records');
      ++checks;
    }
  }finally{await page.evaluate(()=>{delete window.copyProbe;});}
  console.log('PASS',checks,'animated hierarchy states and empty track restoration');
  return checks;
}

// At the viewport edge the projected depth and the distance along an
// off-axis ray disagree. Recover each hit from the requested screen offsets.
export async function navigationHits(host,call,page=null){
  const {save,history}=await import('./document-author-checks.mjs');
  const line=(a,b)=>({version:2,approximation:{angle:10},next:8,vertices:{a,b},
    segments:{s:{id:'s',a:'a',b:'b',ha:[0,0,0],hb:[0,0,0],soft:false,sequence:'q'}},
    sequences:[{id:'q',closed:false,first:'a',segments:['s']}],freeHandles:{}});
  await call('scene.new');
  const camera=[0,0,1,0,0,0,0,0,0,0,-1000,1000,0,0,400,0,0,400,0,0,400,0,1,2,4,4,4];
  const view=()=>call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',camera});
  await view();
  const project=async point=>(await call('view.project',{point})).screen;
  const [cx,cy]=await project([0,0,0]),f=(await project([500,0,0]))[0]*2-2*cx;
  assert(f>0);
  const x=Math.round(cx+Math.min(245,f*.28)),y=Math.round(cy);
  const world=(dx,z,dy=0)=>[(x+dx-cx)*(1000+z)/f,(cy-y-dy)*(1000+z)/f,z];
  const make=async(name,dx,z)=>{
    const id=(await call('scene.create',{type:'spline',name})).hash;
    await call('spline.replace',{id,data:line(world(dx,z,-40),world(dx,z,40))});
    await call('transform.setLiveBatch',{coordinates:'world',items:[{id,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]}]});
    const probe=await call('view.project',{id,point:world(dx,z)});
    assert(Math.hypot(probe.screen[0]-x-dx,probe.screen[1]-y)<1e-5,host+' fixture projection');
    return id;
  };
  let checks=0;
  function close(label,actual,expected,tolerance=1e-5){
    assert(actual&&Math.hypot(...actual.map((v,i)=>v-expected[i]))<tolerance,
      host+' '+label+' got '+actual+' expected '+expected);
    ++checks;
  }
  async function report(stage,expected,id){
    await view();
    const hit=await call('view.pick',{x,y});
    // Mesh depth is a Float32 GPU result. Allow four relative roundoffs
    // at the fixture eye distance. Curve positions stay in Float64.
    close(stage,hit.point,expected,id?1e-5:4*2**-23*(1000+expected[2]));
    if(host==='EXE'&&id)assert.equal(hit.id,id,stage+' owner');
  }
  const front=await make('Front',6,0);
  await report('single',world(6,0),front);
  const behind=await make('Behind',-2,0.5);
  await report('nearer curve',world(6,0),front);
  const triangle=z=>call('mesh.create',{vertices:[...world(-100,z,100),...world(100,z,100),...world(0,z,-100)],indices:[0,1,2]});
  await triangle(100);
  await report('both curves over mesh',world(6,0),front);
  if(page){
    const canvas=page.locator('#frame-engine-canvas');
    await canvas.evaluate(el=>{window.frameDatasetDiagnostics=true;delete el.dataset.zoomAnchor;});
    await page.mouse.move(x,y);
    await page.mouse.wheel(0,-120);
    await page.waitForFunction(()=>document.querySelector('#frame-engine-canvas').dataset.zoomAnchor);
    const [at,anchor,screen]=await canvas.evaluate(el=>['zoomAnchor','zoomWorld','zoomScreen'].map(k=>JSON.parse(el.dataset[k])));
    assert.deepEqual(at,[x,y]);
    close('wheel depth on ray',anchor,world(0,0));
    close('wheel anchor stays at cursor',screen,[x,y]);
    await view();
  }
  await history(call,'clear');
  await call('scene.update',{id:front,visible:false});
  await report('hide front',world(-2,0.5),behind);
  assert((await history(call,'undo')).changed);
  await report('undo hide',world(6,0),front);
  assert((await history(call,'redo')).changed);
  await report('redo hide',world(-2,0.5),behind);
  await call('scene.open',await save(call));
  await report('reopen',world(-2,0.5),behind);
  await call('scene.update',{id:behind,visible:false});
  await report('mesh only',world(0,100));
  await call('scene.update',{id:front,visible:true});
  await triangle(-50);
  await report('mesh occludes curve',world(0,-50));
  await call('scene.new');
  await view();
  const slope=await make('Slope',0,0);
  const a=world(-45,-500),b=world(45,1000);
  for(const [a0,b0] of [[a,b],[b,a]]){
    await call('spline.replace',{id:slope,data:line(a0,b0)});
    await report('sloped chord',world(0,-200),slope);
  }
  console.log('PASS',host,checks,'navigation hits');
  return checks;
}

// The camera's authored roll survives every evaluation. Check the live
// axes through both scene data and independent point projections.
export async function cameraHorizon(host,call){
  let checks=0;
  const delta=(a,b)=>a.map((v,i)=>v-b[i]);
  const dot=(a,b)=>a.reduce((v,x,i)=>v+x*b[i],0);
  const cross=([x,y,z],[u,v,w])=>[y*w-z*v,z*u-x*w,x*v-y*u];
  const unit=a=>a.map(x=>x/Math.hypot(...a));
  const axes=m=>[0,4,8].map(i=>m.slice(i,i+3));
  const apply=(m,p)=>[0,1,2].map(i=>m[i+12]+p[0]*m[i]+p[1]*m[i+4]+p[2]*m[i+8]);
  // Newton polar iteration separates rotation from stretch for the sheared eye.
  function rotation(m){
    let cols=axes(m);
    for(let n=0;n<12;n++){
      const co=cols.map((_,i)=>cross(cols[(i+1)%3],cols[(i+2)%3]));
      const det=dot(cols[0],co[0]);
      cols=cols.map((col,i)=>col.map((v,j)=>(v+co[i][j]/det)/2));
    }
    return cols;
  }
  const make=async(name,type='group',parent)=>(await call('scene.create',{name,type,...parent&&{parent}})).hash;
  const roll=.45,c=Math.cos(roll),s=Math.sin(roll);
  const frame=(x=0,y=0,z=0)=>[1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1];
  const turned=(x=0,y=0,z=0)=>[1,0,0,0,0,c,s,0,0,-s,c,0,x,y,z,1];
  for(const label of ['roll','inherit','shear','pole','level']){
    await call('scene.new');
    const root=await make('Rig');
    const camera=await make('Eye','render',label==='inherit'?root:null);
    const marker=await make('Mark','group',camera);
    const goal=await make('Goal','target');
    const inherited=label==='inherit',eye=label==='shear'?[1.5,.2,0,0, .125,1.2,.3,0, 0,.25,.8,0, -40,20,30,1]:
      label==='pole'?[0,1,0,0,-c,0,s,0,s,0,c,0,-40,20,30,1]:
      label==='level'||inherited?frame(-40,20,30):turned(-40,20,30);
    await call('transform.setLiveBatch',{coordinates:'world',items:[{id:camera,matrix:eye},{id:goal,matrix:frame(60,45,-90)}]});
    await call('transform.set',{ids:[marker],channel:'position',axis:1,value:10,coordinates:'object'});
    if(inherited)await call('transform.setLiveBatch',{coordinates:'world',items:[{id:root,matrix:turned()}]});
    let first;
    const capture=async stage=>{
      const why=host+' camera '+label+' '+stage;
      const close=(a,b,what)=>assert.ok(a.length===b.length&&a.every((x,i)=>Math.abs(x-b[i])<1e-8),
        why+' '+what+' expected '+b+' got '+a);
      const info=await call('scene.inspect');
      const cam=info.objects.find(o=>o.hash===camera);
      const child=info.objects.find(o=>o.hash===marker);
      const w=cam.worldMatrix;
      const origin=inherited?apply(turned(),eye.slice(12,15)):eye.slice(12,15);
      const bound=stage==='bound'||stage==='undo';
      close(cam.matrix,eye.filter((_,i)=>i%4!==3),'authored');
      close(w.slice(12,15),origin,'origin');
      const r=rotation(w);
      if(!bound&&label==='pole')close(w,eye,'pole');
      else{
        close([r[2][1]],[0],'horizon');
        if(!bound)close(r[0],rotation(eye)[0],'forward');
        else close(r[0],unit(delta([60,45,-90],origin)),'aim');
      }
      const metric=m=>axes(m).flatMap(u=>axes(m).map(v=>dot(u,v)));
      close(metric(w),metric(eye),'stretch');
      if(!bound){
        first??=w;
        close(w,first,'released');
      }
      close(child.worldMatrix.slice(12,15),apply(w,child.matrix.slice(9,12)),'marker');
      for(const row of [cam,child])for(const point of [[0,0,0],[10,0,0],[0,10,0],[0,0,10]]){
        const result=await call('view.project',{id:row.hash,point});
        close(result.point,apply(row.worldMatrix,point),'project '+row.name);
      }
      checks++;
    };
    await capture('free');
    await call('scene.update',{id:goal,params:{object:camera}});
    await capture('bound');
    await call('edit.history',{action:'clear'});
    await call('scene.update',{id:goal,enabled:false});
    await capture('off');
    await call('edit.history',{action:'undo'});
    await capture('undo');
    await call('edit.history',{action:'redo'});
    await capture('redo');
  }
  // Competing camera ownership, mixed reparent/property update, atomic rollback and no-op replay.
  {
    await call('scene.new');
    const holder=await make('Holder'),first=await make('First','render'),second=await make('Second','render');
    const history=action=>call('edit.history',{action});
    const row=(id,patch)=>({name:'scene.update',args:{id,...patch}});
    const initial=[['First',null,true,false],['Second',null,true,true]];
    const switched=[['First / 1',holder,false,true],initial[1].with(3,false)];
    const checkCam=async(label,want)=>{
      const {objects}=await call('scene.inspect');
      const actual=[first,second].map(id=>{
        const {name,parent,visible,enabled}=objects.find(o=>o.hash===id);
        return [name,parent,visible,enabled];
      });
      assert.deepEqual(actual,want,host+' camera ownership '+label);
      checks++;
    };
    await history('clear');
    await checkCam('latest camera',initial);
    const activate=row(first,{parent:holder,name:'First / 1',visible:false,enabled:true});
    await call(activate.name,activate.args);
    await checkCam('mixed activation',switched);
    await history('undo');await checkCam('undo activation',initial);
    await history('redo');await checkCam('redo activation',switched);
    await history('undo');
    const compete=row(second,{name:'Second / 2',params:{renderer:'Viewport'},enabled:true});
    let failed;
    try{failed=await call('api.batch',{atomic:true,commands:[activate,compete,row('f'.repeat(32),{name:'Missing'})]});}
    catch(error){failed={ok:false,rolledBack:true,error};}
    assert.equal(failed.ok,false,host+' failed competing camera batch');
    if(failed.failedIndex!==undefined)assert.deepEqual([failed.failedIndex,failed.completed,failed.rolledBack],[2,0,true]);
    await checkCam('rollback',initial);
    assert.equal((await history('status')).redoDepth,1,host+' camera rollback preserves Redo');
    const done=await call('api.batch',{atomic:true,commands:[activate,compete]});
    assert.equal(done.ok,true,host+' competing camera batch succeeded');
    const result=[switched[0].with(3,false),['Second / 2',null,true,true]];
    await checkCam('competing activations',result);
    await history('undo');await checkCam('batch undo',initial);
    await history('redo');await checkCam('batch redo',result);
    await call('scene.update',{id:second,visible:true,enabled:true});
    assert.equal((await history('status')).undoDepth,1,host+' no-op camera activation');
  }
  assert.equal(checks,33);
  console.log('PASS',host,checks,'Camera horizons, ownership, dependent projections, shear and pole');
  return checks;
}

// The visible frame can agree even when the local origin was rounded or
// an inactive binding overwrote the authored rotation. Inspect both.
export async function targetDeletion(host,call){
  let checks=0;
  const x=[1,0,0],y=[0,1,0],z=[0,0,1];
  const depths={before:[0,0],delete:[1,0],undo:[0,1],redo:[1,0],release:[2,0]};
  async function snapshot(label,stage,subject){
    const info=await call('scene.inspect'),row=info.objects.find(o=>o.hash===subject);
    const why=host+' '+label+' '+stage;
    const removed=stage==='delete'||stage==='redo'||stage==='release';
    const frozen=removed&&label!=='loser'&&label!=='disabled';
    const local=frozen?y:x;
    const world=label==='disabled'||(label==='loser'&&stage==='release')?x:
      label==='winner'&&removed&&stage!=='release'?z:y;
    const close=(a,b)=>assert.ok(b.every((v,i)=>Math.abs(a[i]-v)<1e-8),why+' '+a+' expected '+b);
    close(row.matrix.slice(0,3),local);
    close(row.worldMatrix.slice(0,3),world);
    assert.equal(row.matrix[9],label==='subunit'?42.25:0,why+' authored X');
    const {undoDepth,redoDepth}=await call('edit.history',{action:'status'});
    assert.deepEqual([undoDepth,redoDepth],depths[stage],why+' history');
    const survives=name=>info.objects.some(o=>o.name===name);
    assert.equal(survives('Turn'),!removed||label==='loser',why+' Turn');
    assert.equal(survives('Other'),label==='dependent'||label==='winner'||
      (!removed&&(label==='loser'||label==='both')),why+' Other');
    checks++;
  }
  const make=async(name,parent,type='group')=>(await call('scene.create',{type,name,...parent&&{parent}})).hash;
  const move=async(id,x,y,z)=>{
    for(const [axis,value] of [x,y,z].entries())if(value)
      await call('transform.set',{ids:[id],channel:'position',value,axis,coordinates:'world'});
  };
  const update=(id,patch)=>call('scene.update',{id,...patch});
  const bind=(id,object)=>update(id,{params:{object}});
  const history=action=>call('edit.history',{action});
  for(const label of ['alone','disabled','loser','winner','both','container','far','offset','dependent','subunit']){
    await call('scene.new');
    const p=await make('Parent');
    if(label==='far'||label==='offset')await move(p,label==='far'?2**54:42.25,0,0);
    const owner=await make('Aim',p);
    if(label==='subunit'){
      await move(owner,42.25,0,0);
      await move(p,2**54,0,0);
    }
    const container=label==='container'?await make('Locator group'):null;
    const t=await make('Turn',container,'target');
    if(label==='far'||label==='offset')await move(t,label==='far'?2**54:42.25,0,0);
    if(label==='subunit')await move(t,2**54+44,0,0);
    await move(t,0,100,0);
    await bind(t,owner);
    if(label==='disabled')await update(t,{enabled:false});
    let other;
    if(['loser','winner','both','dependent'].includes(label)){
      other=await make('Other',null,'target');
      await move(other,0,0,100);
      await bind(other,label==='dependent'?p:owner);
    }
    const ids=label==='loser'?[other]:label==='both'?[t,other]:[container||t];
    const check=stage=>snapshot(label,stage,owner);
    await history('clear');
    await check('before');
    await call('scene.delete',{ids});
    await check('delete');
    await history('undo');
    await check('undo');
    await history('redo');
    await check('redo');
    if(label==='loser'||label==='winner'){
      await update(label==='loser'?t:other,{enabled:false});
      await check('release');
    }
  }
  assert.equal(checks,42);
  console.log('PASS',host,checks,'Target deletions, local pivot, competing goals and exact origins');
  return checks;
}

// Compare the evaluated frame with a second public view of the same
// object. The projected point is reported in world mm before clipping.
export async function targetDependencies(host,call){
  let checks=0;
  const x=[1,0,0],y=[0,1,0],z=[0,0,1];
  function close(actual,expected,label){
    for(let i=0;i<3;i++)assert.ok(Math.abs(actual[i]-expected[i])<1e-8,
      label+' axis '+i+' expected '+expected[i]+' got '+actual[i]);
  }
  const snapshot=async(label,stage,subject,expected,pos=[0,0,0])=>{
    const row=(await call('scene.inspect')).objects.find(o=>o.hash===subject);
    const why=host+' '+label+' '+stage;
    close(row.worldMatrix.slice(0,3),expected,why+' +X');
    close(row.worldMatrix.slice(12,15),pos,why+' position');
    const point=async p=>(await call('view.project',{id:subject,point:p})).point;
    const origin=await point([0,0,0]),tip=await point(x);
    close(origin,pos,why+' origin');
    close(tip.map((v,i)=>v-origin[i]),expected,why+' projected +X');
    checks++;
  };
  const make=async(name,parent,type='group')=>(await call('scene.create',{type,name,...parent&&{parent}})).hash;
  const move=async(id,x,y,z)=>{
    for(const [axis,value] of [x,y,z].entries())if(value)
      await call('transform.set',{ids:[id],channel:'position',value,axis,coordinates:'world'});
  };
  const update=(id,patch)=>call('scene.update',{id,...patch});
  const bind=(id,object)=>update(id,{params:{object}});
  const history=action=>call('edit.history',{action});
  for(const label of ['child','locator','same'])for(const reverse of [false,true]){
    await call('scene.new');
    const outer=await make('Outer');
    const owner=label==='same'?outer:await make('Aim',label==='child'?outer:null);
    if(label==='child')await move(owner,100,0,0);
    let t,u;
    for(const kind of reverse?['b','a']:['a','b']){
      if(kind==='a'){
        t=await make('Turn',null,'target');
        await move(t,0,100,0);
      }else{
        u=await make('Goal',label==='locator'?outer:null,'target');
        if(label==='locator')await move(u,100,0,0);
        else if(label==='same')await move(u,0,0,100);
        else await move(u,100,100,0);
      }
    }
    const check=stage=>{
      const active=stage!=='off'&&stage!=='redo';
      const axis=label==='child'?(active?x:y):label==='locator'?(active?y:x):active&&!reverse?y:z;
      const pos=label==='child'?(active?[0,100,0]:[100,0,0]):[0,0,0];
      return snapshot(label+(reverse?' reverse':' forward'),stage,owner,axis,pos);
    };
    await bind(t,outer);
    await bind(u,owner);
    await check('bound');
    await history('clear');
    await update(t,{enabled:false});
    await check('off');
    await history('undo');
    await check('undo');
    await history('redo');
    await check('redo');
    await update(t,{enabled:true});
    await check('on');
  }
  for(const [label,offset,Y]of [['tiny',0,1e-8],['regular',0,25],['far',2**54,25]]){
    await call('scene.new');
    const owner=await make('Aim'),t=await make('Goal',null,'target');
    await move(owner,offset,0,0);
    await move(t,offset,Y,0);
    await bind(t,owner);
    await snapshot(label,'bound',owner,y,[offset,0,0]);
  }
  assert.equal(checks,33);
  // A constrained parent exposes its evaluated world frame. Group and
  // same-parent adoption must still retain the authored anchor and roll.
  await call('scene.new');
  const offset=(id,axis,value)=>call('transform.set',{ids:[id],channel:'position',axis,value,coordinates:'object'});
  const aim=async(name,parent,axis,value,object)=>{
    const id=await make(name,parent,'target');
    await offset(id,axis,value);
    await bind(id,object);
    return id;
  };
  const left=await make('Left'),right=await make('Right'),free=await make('Free');
  const pair=await make('Pair',left),subject=await make('Subject',pair),child=await make('Child',subject);
  const camera=await make('Camera',null,'render'),eye=await make('Eye',camera);
  await offset(child,0,42.25);await offset(child,1,17.5);await offset(eye,1,17.5);
  await offset(pair,0,4.25);await offset(free,2,8.375);
  const a=await aim('First',null,1,100,left),b=await aim('Second',null,2,-100,right);
  const goal=await aim('Goal',pair,2,100,subject);
  const c=Math.cos(.64),s=Math.sin(.64);
  await call('transform.setLiveBatch',{coordinates:'world',items:[{id:camera,matrix:[1,0,0,0,0,c,s,0,0,-s,c,0,0,0,0,1]}]});
  const read=async()=>new Map((await call('scene.inspect')).objects.map(o=>[o.hash,o]));
  const baseline=await read();
  function compare(rows,expected,label,edit=false){
    const why=host+' '+label;
    if(!edit)assert.equal(rows.size,expected.size,why+' count');
    for(const [id,o] of expected){
      const live=rows.get(id);
      assert.ok(live,why+' '+o.name);
      if(!edit)assert.equal(live.parent,o.parent,why+' parent '+o.name);
      for(const k of edit?['worldMatrix']:['worldMatrix','matrix'])assert.ok(
        live[k].length===o[k].length&&live[k].every((v,i)=>Math.abs(v-o[k][i])<1e-8),
        why+' '+k+' '+o.name+' '+live[k]+' != '+o[k]);
    }
    for(const [id,owner] of [[a,left],[b,right],[goal,subject]])
      assert.equal(rows.get(id).params.object,owner,why+' binding '+rows.get(id).name);
    checks++;
  }
  for(const [label,id,apply] of [
    ['child',child,()=>update(child,{parent:right})],
    ['camera',eye,()=>update(eye,{parent:right})],
    ['locator',goal,()=>update(goal,{parent:right})],
    ['owner',subject,()=>update(subject,{parent:right})],
    ['group',child,()=>call('scene.group',{ids:[child,free]})],
    ['anchor',subject,()=>call('scene.group',{ids:[subject]})],
    ['both',subject,()=>call('scene.group',{ids:[subject,goal]})],
    ['generator',child,()=>call('scene.create',{type:'symmetry',inputs:[child]})],
    ['same',subject,()=>call('scene.create',{type:'symmetry',parent:pair,inputs:[subject]})],
    ['subtree',pair,()=>update(pair,{parent:right})]
  ]){
    await history('clear');
    await apply();
    const after=await read(),owner=after.get(id);
    assert.notEqual(owner.parent,baseline.get(id).parent,label+' changes parent');
    compare(after,baseline,label,true);
    if(label==='same')assert.deepEqual(owner.matrix,baseline.get(id).matrix,label+' unchanged local');
    if(label==='anchor')assert.deepEqual(after.get(owner.parent).matrix,baseline.get(id).matrix,label+' authored anchor');
    await history('undo');compare(await read(),baseline,label+' undo');
    await history('redo');compare(await read(),after,label+' redo');
    if(label!=='subtree'){
      await history('undo');compare(await read(),baseline,label+' second undo');
      continue;
    }
    const saved=await call('scene.export',{format:'hash',includeData:true});
    await call('scene.new');
    await call('scene.open',{name:'constraint.hash',base64:saved.base64});
    compare(await read(),after,label+' HASH');
    await update(goal,{enabled:false});
    const released=await read();
    assert.notDeepEqual(released.get(child).worldMatrix,after.get(child).worldMatrix,'Goal release');
    await history('undo');compare(await read(),after,'undo release');
    await history('redo');compare(await read(),released,'redo release');
  }
  assert.equal(checks,75);
  console.log('PASS',host,checks,'Target dependencies, evaluated parent changes, bindings, history and HASH');
  return checks;
}

export async function targetReplies(host,call,raw=call){
  const edit=async(name,args)=>{
    if(call===raw)return call(name,args);
    const r=await raw(name,args);
    assert.ok(r.ok&&r.result,host+' structured '+name);
    return r.result;
  };
  const create=(type,name,parent,object)=>edit('scene.create',{type,name,...parent&&{parent},...object&&{params:{object}}});
  const move=(id,value)=>call('transform.set',{ids:[id],channel:'position',coordinates:'world',axis:0,value});
  const update=(id,name)=>edit('scene.update',{id,name});
  let checks=0;
  async function check(label,hash,parent,object,sources,{reply,measure,solid,x=42.25}={}){
    const why=host+' '+label;
    const state=await call('scene.inspect');
    const o=state.objects.find(o=>o.hash===hash);
    assert.ok(o&&o.type==='target',why+' Target');
    assert.ok(o.bounds,why+' missing bounds');
    assert.deepEqual([o.parent,o.params.object,o.sources],[parent,object,sources],why+' branch');
    assert.deepEqual([o.editable,o.mesh,o.spline,o.evaluation,o.buildError,o.tags],[false,null,null,null,null,[]]);
    assert.equal(o.worldMatrix[12],x,why+' placement');
    if(reply)compareDescriptor(why,reply,o);
    if(parent){
      const owner=state.objects.find(o=>o.hash===parent);
      assert.deepEqual(owner.sources,[],why+' Target is not a generator source');
      if(solid)assert.deepEqual(owner.bounds,o.bounds,why+' propagate real geometry');
    }
    if(!solid){
      assert.deepEqual(o.bounds.center,[x,0,0],why+' helper');
      if(measure)await checkHelperPixels(why,call,o.bounds);
    }else{
      for(const [key,d] of [['min',0],['max',100],['center',50]]){
        const expected=[x+d,d,d];
        for(const [k,v] of expected.entries())
          assert.ok(Math.abs(o.bounds[key][k]-v)<3e-6,why+' cube '+key+' '+k);
      }
    }
    checks++;
    return o;
  }
  await call('scene.new');
  await call('view.set',{index:0,single:true});
  const alone=await create('target','Alone');
  await check('alone',alone.hash,null,'',[],{reply:alone,x:0,measure:true});
  await call('scene.new');
  const b=(await create('group','B')).hash,c=(await create('group','Object')).hash;
  await move(b,42.25);
  const goal=await create('target','Goal',b,c),t=goal.hash;
  await check('translated',t,b,c,[],{reply:goal,measure:true});
  const rename=await update(t,'Revised');
  assert.equal((await check('rename',t,b,c,[],{reply:rename})).name,'Revised');
  await call('view.set',{index:1,single:true});
  const ortho=await check('ortho',t,b,c,[],{measure:true});
  const child=(await create('group','Child',t)).hash;
  await move(child,200);
  const empty=await check('empty child',t,b,c,[child]);
  assert.deepEqual(empty.bounds,ortho.bounds,host+' helper cannot inflate a parent');
  const solid=(await call('scene.create',{type:'cube',name:'Solid',parent:t})).hash;
  const inputs=[solid,child];
  await check('solid',t,b,c,inputs,{solid:true});
  await call('edit.history',{action:'undo'});
  assert.deepEqual((await check('undo',t,b,c,[child])).bounds,empty.bounds);
  await call('edit.history',{action:'redo'});
  await check('redo',t,b,c,inputs,{solid:true});
  await create('target','Nested',t);
  await check('nested Target',t,b,c,inputs,{reply:await update(t,'Nested parent'),solid:true});
  const lifted=await edit('scene.ungroup',{ids:[b]});
  assert.deepEqual(lifted.objects.map(o=>o.hash),[t]);
  await check('promoted',t,null,c,inputs,{reply:lifted.objects[0],solid:true});
  const batch=await raw('api.batch',{commands:[
    {name:'scene.update',args:{id:t,name:'Final'},as:'goal'},
    {name:'scene.select',args:{ids:[{$ref:'goal.sources.0'}]}}
  ]});
  assert.equal(batch.ok,true,host+' Target source reference');
  assert.deepEqual(batch.results[0].result.sources,inputs);
  assert.deepEqual(batch.results[1].result.objects,[solid]);
  checks++;
  await call('view.set',{index:0,single:true});
  await call('scene.new');
  const far=(await create('group','Far')).hash;
  await move(far,2**54);
  const distant=await create('target','Distant',far);
  await check('distant',distant.hash,far,'',[],{reply:distant,x:2**54});
  assert.equal(checks,12);
  console.log('PASS',host,checks,'Target replies, projected helper radii, nested geometry, promotion and batch sources');
  return checks;
}

// A returned group is a public object descriptor. It is also available to
// the next command as a batch reference. Compare it with a fresh read while
// the camera, membership and world frames are unchanged.
export async function groupReplies(host,call,raw=call){
  await call('scene.new');
  await call('view.set',{index:0,single:true});
  // Hub clients expose decoded results. At the direct boundary require
  // structured data even when the old message field contains valid JSON.
  const edit=async(name,args)=>{
    if(raw===call)return call(name,args);
    const envelope=await raw(name,args);
    assert.ok(envelope.ok && envelope.result,host+' structured '+name);
    return envelope.result;
  };
  let checks=0;
  const compare=async(label,reply,hash=reply.hash)=>{
    assert.match(hash,/^[0-9a-f]{32}$/,host+' '+label+' hash');
    const s=await call('scene.inspect');
    const expected=s.objects.find(o=>o.hash===hash);
    assert.ok(expected,host+' '+label+' live identity');
    assert.equal(expected.type,'group');
    compareDescriptor(host+' '+label,reply,expected);
    checks++;
    return hash;
  };
  const create=async(name,parent)=>compare('create '+name,await edit('scene.create',{type:'group',name,...parent&&{parent}}));
  const a=await create('A'),gap=await create('Gap'),b=await create('B');
  await call('transform.set',{ids:[b],coordinates:'world',channel:'position',axis:0,value:42.25});
  await compare('parent',await edit('scene.update',{id:a,parent:b}),a);
  const c=await create('C',b);
  const wrap=async label=>{
    const group=await edit('scene.group',{ids:[gap,b]});
    await compare(label+' wrap',group);
    assert.deepEqual(group.sources,[b,gap]);
    const lifted=await edit('scene.ungroup',{ids:[group.hash]});
    assert.deepEqual(lifted.objects.map(o=>o.hash),[b,gap]);
    for(const o of lifted.objects)await compare(label+' promote '+o.name,o);
  };
  await wrap('empty');
  await call('view.set',{index:1,single:true});
  const renamed=await edit('scene.update',{id:b,name:'Renamed',enabled:false,visible:false});
  await compare('disabled',renamed,b);
  assert.deepEqual(renamed.sources,[c,a]);
  await compare('enabled',await edit('scene.update',{id:b,enabled:true,visible:true}),b);
  const solid=await call('scene.create',{type:'cube',name:'Solid',parent:a});
  await call('scene.create',{type:'target',name:'Goal',parent:a});
  const nested=await edit('scene.update',{id:a,name:'Nested'});
  await compare('exclude Target',nested,a);
  assert.deepEqual(nested.sources,[solid.hash]);
  await wrap('geometry');
  await call('transform.set',{ids:[b],coordinates:'world',channel:'position',axis:0,value:2**54});
  const distant=await edit('scene.update',{id:b,name:'Distant'});
  await compare('distant world frame',distant,b);
  assert.equal(distant.worldMatrix[12],2**54);
  {
    const action=await raw('api.batch',{commands:[
      {name:'scene.update',args:{id:b,name:'Final'},as:'owner'},
      {name:'scene.select',args:{ids:[{$ref:'owner.sources.0'}]}}
    ]});
    assert.equal(action.ok,true,host+' projected source reference '+JSON.stringify(action));
    assert.deepEqual(action.results[0].result.sources,[c,a]);
    assert.deepEqual(action.results[1].result.objects,[c]);
    assert.deepEqual((await call('scene.inspect')).selection.objects,[c]);
    checks++;
  }
  console.log('PASS',host,checks,'group replies, authored inputs, projected bounds and live handles');
  return checks;
}

// A group lists direct inputs in authored order. Bounds comprise real geometry
// through arbitrary descendants. Empty helpers are view-sized and never inflate
// a parent. Measure pixels via the public projection, independently of camera
// layout, coordinate handedness, viewport size and the implementation's units.
async function checkHelperPixels(host,call,bounds){
  const {center,min,max}=bounds;
  const r=max[1]-center[1];
  assert.ok(r>0 && Number.isFinite(r),host+' positive helper radius');
  assert.deepEqual(min,center.map(v=>v-r));
  for(let k=0;k<3;k++)assert.ok(Math.abs(max[k]-center[k]-r)<1e-11);
  const project=async (axis,d)=>(await call('view.project',{point:center.map((v,i)=>i===axis?v+d:v)})).screen;
  // At an off-axis perspective point the smaller singular value gives
  // pixels per world unit in the plane perpendicular to the view direction.
  let xx=0,xy=0,yy=0;
  for(let k=0;k<3;k++){
    const a=await project(k,-r/16),b=await project(k,r/16);
    assert.ok(a && b,host+' project visible helper');
    const x=8*(b[0]-a[0]),y=8*(b[1]-a[1]);
    xx+=x*x;xy+=x*y;yy+=y*y;
  }
  const px=Math.sqrt((xx+yy-Math.hypot(xx-yy,2*xy))/2);
  assert.ok(Math.abs(px-12)<0.02,host+' helper radius in pixels '+px);
}

export async function groupInspection(host,call,raw){
  const ids=new Map(),hash=name=>name==null?null:ids.get(name);
  const create=async(name,parent,type='group')=>{
    const o=await call('scene.create',{type,name,...parent&&{parent:hash(parent)}});
    ids.set(name,o.hash);
  };
  const roots=[['B',null,42.25],['Gap'],['A']];
  const adopted=[...roots.slice(0,2),['A','B',-42.25,0]];
  const before=['B'],selected=['B','Gap'],pivot=[1,0,0,0,1,0,0,0,1,0,0,0];
  const history=action=>call('edit.history',{action});
  const snapshots=new Map();
  let checks=0;
  async function check(label,rows,selection,focus,inputs={},solid=false,measure=false){
    const state=await call('scene.inspect');
    assertDocument(host,label,state,rows,selection,hash);
    assert.equal(state.selection.primary,hash(focus),label+' focus');
    assert.equal(state.selection.count,selection.length);
    for(const o of state.objects){
      if(o.name==='Solid'||o.name==='Goal')continue;
      const msg=host+' '+label+' '+o.name;
      assert.equal(o.type,'group',msg);
      assert.deepEqual(o.sources,(inputs[o.name]??[]).map(hash),msg+' sources');
      assert.deepEqual(o.pivot,pivot,msg+' pivot');
      for(const [key,value] of Object.entries({visible:true,enabled:true,editable:false,
          params:{},tags:[],buildError:null,mesh:null,spline:null,evaluation:null}))
        assert.deepEqual(o[key],value,msg+' '+key);
      assert.ok(o.bounds,msg+' missing bounds');
      if(solid && ['A','B'].includes(o.name)){
        for(const [key,v] of [['min',0],['center',50],['max',100]]){
          assert.equal(o.bounds[key].length,3);
          // The shipped EXE stores 100 mm as Float32 metres.
          for(const x of o.bounds[key])assert.ok(Math.abs(x-v)<0.000003,msg+' '+key+' '+x);
        }
      }else{
        assert.deepEqual(o.bounds.center,o.worldMatrix.slice(12,15),msg+' helper center');
        const key=(label.startsWith('ortho')?'ortho':'perspective')+o.bounds.center.join();
        if(measure && !snapshots.has(key))await checkHelperPixels(msg,call,o.bounds);
        if(snapshots.has(key))assert.deepEqual(o.bounds,snapshots.get(key),msg+' stable helper');
        else snapshots.set(key,o.bounds);
      }
    }
    checks++;
    return state;
  }
  await call('scene.new');
  await call('view.set',{index:0,single:true});
  await create('A');await create('Gap');await create('B');
  await call('transform.set',{ids:[hash('B')],coordinates:'world',channel:'position',axis:0,value:42.25});
  await call('scene.update',{id:hash('A'),parent:hash('B')});
  await call('scene.select',{ids:['Gap','B'].map(hash)});
  const one={B:['A']};
  await check('assignment',adopted,selected,'Gap',one,false,true);
  await check('repeat',adopted,selected,'Gap',one);
  await history('undo');
  await check('undo',roots,before,'B');
  await history('redo');
  await check('redo',adopted,selected,'Gap',one);
  await call('view.set',{index:1,single:true});
  await check('ortho view',adopted,selected,'Gap',one,false,true);
  await create('C','B');
  const more=[['C','B',0,42.25],...adopted],two={B:['C','A']};
  await check('ortho child before parent',more,['C'],'C',two);
  await create('Solid','A','cube');
  const cube=[['Solid','A'],...more],withCube={...two,A:['Solid']};
  await check('ortho real geometry',cube,['Solid'],'Solid',withCube,true);
  await history('undo');
  await check('ortho empty after Undo',more,['C'],'C',two);
  await history('redo');
  await check('ortho geometry after Redo',cube,['Solid'],'Solid',withCube,true);
  // The translated parent places its Target without consuming it as input.
  await create('Goal','B','target');
  const goal=[['Goal','B',0,42.25],...cube];
  await check('ortho excluded input',goal,['Goal'],'Goal',withCube,true);
  await call('view.set',{index:0,single:true});
  if(raw){
    const response=await raw('scene.inspect',{});
    assert.ok(response.ok && response.result?.objects,host+' structured inspection result');
    assert.deepEqual(response.result.objects.find(o=>o.name==='B').sources,two.B.map(hash));
    const rejected=await raw('api.batch',{commands:[{name:'scene.select',args:{ids:[]}},
      {name:'scene.inspect',args:{unexpected:true}}]});
    assert.equal(rejected.code,'INVALID_ARGUMENT');
    await check('preflight',goal,['Goal'],'Goal',withCube,true);
    const atomic=await raw('api.batch',{atomic:true,commands:[{name:'scene.inspect',args:{}}]});
    assert.equal(atomic.ok,true);
    assert.deepEqual(atomic.results[0].result.objects.find(o=>o.name==='A').sources,[hash('Solid')]);
    await history('undo');
    await check('read-only batch kept Undo',cube,['Solid'],'Solid',withCube,true);
  }
  console.log('PASS',host,checks,'group inspection states, direct sources, projected helpers, descendant bounds and replay');
  return checks;
}

// A hierarchy edit exchanges the selection at replay time. The primary row
// may not be the first selected row in authored order. A position edit must
// leave both alone. Check a second exchange and a cleared opposite as well.
export async function hierarchyReplay(host,call,raw){
  const x=42.25,ids=new Map();
  const hash=name=>name==null?null:ids.get(name);
  const create=async name=>ids.set(name,(await call('scene.create',{name,type:'group'})).hash);
  const pos=()=>call('transform.set',{ids:[hash('B')],coordinates:'world',channel:'position',axis:0,value:x});
  const assign=()=>call('scene.update',{id:hash('A'),parent:hash('B')});
  const select=(...names)=>call('scene.select',{ids:names.map(hash)});
  const undo=()=>call('edit.history',{action:'undo'});
  const redo=()=>call('edit.history',{action:'redo'});
  const base=[['B'],['Gap'],['A']],moved=[['B',null,x],['Gap'],['A']];
  const adopted=[moved[0],['Gap'],['A','B',-x,0]];
  const wrapped=[['Group',null,x],['B','Group',0,x],['Gap'],['A','Group',-x,0]];
  let checks=0;
  for(const [op,before,after] of [
    ['create',moved,[['New'],...moved]],
    ['group',moved,wrapped],
    ['ungroup',adopted,[['A'],['Gap']]],
    ['parent',moved,adopted],
    ['position',base,moved]
  ]){
    const exchange=op!=='position';
    const check=async (phase,rows,selection,primary)=>{
      const state=await call('scene.inspect'),label=op+' '+phase;
      assertDocument(host,label,state,rows,selection,hash);
      assert.equal(state.selection.primary,hash(primary),host+' '+label+' primary');
      assert.equal(state.selection.count,selection.length);
      checks++;
    };
    await call('scene.new');
    ids.clear();
    for(const name of ['A','Gap','B'])await create(name);
    if(exchange)await pos();
    if(op==='ungroup')await assign();
    await select('A','Gap');
    await check('before',before,['Gap','A'],'A');
    if(op==='create')await create('New');
    if(op==='group')ids.set('Group',(await call('scene.group',{ids:[hash('A'),hash('B')]})).hash);
    if(op==='ungroup')await call('scene.ungroup',{ids:[hash('B')]});
    if(op==='parent')await assign();
    if(op==='position')await pos();
    const result={create:'New',group:'Group',ungroup:'A',position:'B'}[op];
    await check('edit',after,result?[result]:['Gap','A'],result??'A');
    const atUndo=op==='ungroup'?['A','Gap']:['Gap','A'];
    await select('Gap','A');
    await check('before Undo',after,atUndo,'Gap');
    await undo();
    await check('Undo',before,['Gap','A'],exchange?'A':'Gap');
    await select('Gap','B');
    await check('before Redo',before,['B','Gap'],'Gap');
    await redo();
    await check('Redo',after,exchange?atUndo:['B','Gap'],'Gap');
    await undo();
    await check('next Undo',before,['B','Gap'],'Gap');
    await select();
    await redo();
    await check('Redo after clear',after,exchange?atUndo:[],exchange?'Gap':null);
    await select(result??'B');
    await undo();
    await check('Undo to clear',before,exchange?[]:['B'],exchange?null:'B');
    await redo();
    await check('new focus',after,[result??'B'],result??'B');
  }

  if(raw){
    await call('scene.new');
    ids.clear();
    for(const name of ['A','Gap','B'])await create(name);
    await pos();
    await select('A','Gap');
    const commands=[
      {name:'scene.create',as:'added',args:{type:'group',name:'New'}},
      {name:'scene.update',args:{id:hash('A'),parent:{$ref:'added.hash'}}}
    ];
    const done=await raw('api.batch',{atomic:true,commands});
    assert.equal(done.ok,true);
    ids.set('New',done.results[0].result.hash);
    const after=[['New'],moved[0],['Gap'],['A','New']];
    async function check(step,rows,selection,primary){
      const s=await call('scene.inspect');
      assertDocument(host,step,s,rows,selection,hash);
      assert.equal(s.selection.primary,hash(primary),host+' '+step+' primary');
      checks++;
    }
    await check('atomic edit',after,['New'],'New');
    await select('Gap','A');
    await undo();
    await check('atomic Undo',moved,['Gap','A'],'A');
    const aborted=await raw('api.batch',{atomic:true,commands:[
      ...commands,{name:'scene.ungroup',args:{ids:['f'.repeat(32)]}}
    ]});
    assert.equal(aborted.failedIndex,2);
    assert.equal(aborted.rolledBack,true);
    assert.equal(aborted.completed,0);
    await check('rollback keeps focus',moved,['Gap','A'],'A');
    await select('Gap','B');
    await redo();
    await check('retained atomic Redo',after,['Gap','A'],'Gap');
    await undo();
    await check('second atomic Undo',moved,['B','Gap'],'Gap');
  }
  console.log('PASS',host,checks,'hierarchy replay states, live membership and primary, clear and second exchange');
  return checks;
}

// New and explicit deselection have the same object scope. Check the real
// mesh flags separately because the hosts expose different component lists.
export async function emptySelectionScope(host,call){
  let checks=0;
  const check=(s,scope,mode,id)=>{
    assert.deepEqual([s.scope,s.mode,s.count,s.primary,s.objects],
      [scope,mode,id?1:0,id,id?[id]:[]],host+' selection '+checks);
    if(!id)assert.deepEqual(s.components,[]);
    ++checks;
  };
  const inspect=async(...args)=>check((await call('scene.inspect')).selection,...args);
  const emptyHistory=async(action,...args)=>{
    const reply=await call('edit.history',{action});
    assert.equal(reply.changed,false);
    check(reply,...args);
  };
  const empty=['objects','object',null];
  await call('scene.new');
  await inspect(...empty);
  await emptyHistory('undo',...empty);
  await emptyHistory('redo',...empty);
  const {hash}=await call('mesh.create',{vertices:[-60,-40,0,60,-40,0,60,40,0,-60,40,0],indices:[0,1,2,0,2,3]});
  await call('scene.select',{ids:[hash],mode:'vertex',components:[0]});
  await inspect('components','vertex',hash);
  await emptyHistory('redo','components','vertex',hash);
  await call('selection.soft',{enabled:true,radius:10});
  try{
    const result=await call('diagnostics.softSelection',{id:hash,vertices:[0,1,2,3]});
    assert.deepEqual(result.weights,[1,0,0,0],host+' vertex 0');
  }finally{await call('selection.soft',{enabled:false});}
  await call('scene.select',{ids:[hash],mode:'object'});
  await inspect('objects','object',hash);
  await call('scene.select',{ids:[],mode:'object'});
  await inspect(...empty);
  await emptyHistory('redo',...empty);
  await call('scene.new');
  await inspect(...empty);
  console.log('PASS',host,checks,'object and vertex selection scopes, vertex 0 weights');
  return checks;
}

// Require the real transport result. A success message, a missing inverse or
// a no-op that moves the other stack are three different failures.
export async function historyReplies(host,call,raw){
  let checks=0;
  const history=async action=>{
    if(!raw)return call('edit.history',{action});
    const reply=await raw('edit.history',{action});
    assert.deepEqual(Object.keys(reply).sort(),['ok','result'],JSON.stringify(reply));
    assert.equal(reply.ok,true);
    return reply.result;
  };
  const depth=async (undo,redo,action='status')=>{
    const result=await history(action);
    assert.deepEqual([result.undoDepth,result.redoDepth],[undo,redo],host+' '+action);
    assert.ok(Number.isSafeInteger(result.historyBytes) && result.historyBytes>=0);
    for(const [key,n] of [['lastUndo',undo],['lastRedo',redo]]){
      assert.equal(typeof result[key],'string');
      assert.equal(!!result[key],!!n);
    }
    ++checks;
    return result;
  };
  const step=async (action,changed,objects,primary)=>{
    const result=await history(action);
    const {selection}=await call('scene.inspect');
    for(const field of ['mode','scope','count','objects','primary','components'])
      assert.deepEqual(result[field],selection[field],host+' '+action+' '+field);
    assert.deepEqual([result.changed,result.objects,result.count,result.primary],
      [changed,objects,objects.length,primary],host+' '+action);
    ++checks;
  };
  await call('scene.new');
  await step('undo',false,[],null);
  await step('redo',false,[],null);
  await depth(0,0);
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const a=await create('A'),b=await create('B');
  await call('transform.set',{ids:[b],channel:'position',coordinates:'world',axis:0,value:42.25});
  const wrapper=(await call('scene.group',{ids:[a,b]})).hash;
  await call('scene.select',{ids:[a,b]});
  await depth(4,0);
  await step('undo',true,[b],b);
  const saved=await depth(3,1);
  assert.deepEqual(await depth(3,1,'inspect'),saved);
  // A failed import never earned ownership of the document. Check a
  // compound redo alongside both UI and position inverses, then replay it.
  const live=await call('scene.inspect');
  await assert.rejects(call('scene.open',{name:'truncated.stl',base64:'AAECAwQ='}),/STL file is too short/);
  assert.deepEqual(await depth(3,1),saved);
  const retained=await call('scene.inspect');
  assert.deepEqual(retained.objects,live.objects);
  assert.deepEqual(retained.selection,live.selection);

  if(raw){
    for(const args of [{},{action:'bad'},{action:1},{action:'redo',extra:true}]){
      assert.equal((await raw('edit.history',args)).code,'INVALID_ARGUMENT');
    }
    for(const atomic of [false,true]){
      const result=await raw('api.batch',{atomic,commands:[
        {name:'scene.create',args:{type:'group',name:'Forbidden'}},
        {name:'edit.history',args:{action:atomic?'clear':'unknown'}}
      ]});
      assert.equal(result.code,'INVALID_ARGUMENT');
    }
    assert.deepEqual(await depth(3,1),saved);
  }
  await step('redo',true,[b,a],a);
  await step('redo',false,[b,a],a);
  await depth(4,0);
  assert.ok((await call('scene.inspect')).objects.some(o=>o.hash===wrapper));
  await step('undo',true,[b],b);
  const before=await call('scene.inspect');
  await depth(0,0,'clear');
  await step('undo',false,[b],b);
  await step('redo',false,[b],b);
  assert.deepEqual((await call('scene.inspect')).objects,before.objects);
  const result=await (raw??call)('api.batch',{atomic:true,commands:[1,2].map(value=>({
    name:'transform.set',args:{ids:[b],channel:'position',axis:0,value,coordinates:'world'}
  }))});
  assert.equal(result.ok,true);
  await depth(1,0);
  await step('undo',true,[b],b);
  await depth(0,1);
  assert.equal((await call('scene.inspect')).objects.find(o=>o.hash===b).worldMatrix[12],42.25);
  await step('redo',true,[b],b);
  await depth(1,0);
  const batch=await (raw??call)('api.batch',{commands:[
    {name:'edit.history',args:{action:'undo'},as:'back'},
    {name:'scene.select',args:{ids:[{$ref:'back.primary'}]}}
  ]});
  assert.equal(batch.ok,true);
  assert.equal(batch.results[0].result.changed,true);
  assert.equal(batch.results[1].result.primary,b);
  await depth(0,1);
  console.log('PASS',host,checks,'history replies, empty branches, rejected STL, status, clear and batch');
  return checks;
}

// B disappears in the middle of the transaction. Undo must recreate B
// before the earlier links can consume it. Never use a dense index as ID.
export async function parentTransaction(host,call,raw){
  await call('scene.new');
  const rows=new Map();
  const hash=name=>name?rows.get(name):null;
  for(const name of ['A','B','Gap'])rows.set(name,(await call('scene.create',{type:'group',name})).hash);
  await call('transform.set',{ids:[hash('B')],coordinates:'world',channel:'position',axis:0,value:42.25});
  const history=action=>call('edit.history',{action});
  await history('clear');
  const move=(name,to)=>({name:'scene.update',args:{id:hash(name),parent:hash(to)??''}});
  const commands=[move('A','B'),move('B','Gap'),{name:'scene.ungroup',args:{ids:[hash('B')]}},move('A',null)];
  let states=0;
  const check=async (phase,applied)=>{
    const doc=await call('scene.inspect'),h=await history('status');
    assertDocument(host,phase,doc,applied?[['Gap'],['A']]:[['Gap'],['B',null,42.25],['A']],
      applied?['A']:['B'],hash);
    assert.deepEqual([h.undoDepth,h.redoDepth],applied?[1,0]:[0,1]);
    states++;
  };
  const result=await (raw||call)('api.batch',{commands,atomic:true});
  assert.equal(result.ok,true,JSON.stringify(result));
  await check('atomic removal',true);
  for(let i=0;i<2;i++){
    assert.equal((await history('undo')).changed,true);
    await check('restore parent',false);
    if(raw&&!i){
      const failure=await raw('api.batch',{atomic:true,commands:[...commands,
        {name:'scene.ungroup',args:{ids:['f'.repeat(32)]}}]});
      assert.deepEqual([failure.failedIndex,failure.completed,failure.rolledBack],[4,0,true]);
      await check('rollback preserves Redo',false);
    }
    assert.equal((await history('redo')).changed,true);
    await check('remove parent again',true);
  }
  console.log('PASS',host,states,'atomic parent states, ordered replay and disappearing GUID');
  return states;
}

// Keep the changed link and selection identical. An unrelated row should
// not appear in the history cost of a single assignment or its inverse.
export async function parentHistoryBytes(host,call){
  const history=action=>call('edit.history',{action});
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const results=[];
  for(const extra of [0,32]){
    await call('scene.new');
    const id=await create('A'),parent=await create('B');
    for(let i=0;i<extra;i++)await create('Unrelated group '+i);
    await call('scene.select',{ids:[]});
    await history('clear');
    await call('scene.update',{id,parent});
    const retained=[];
    for(const action of [null,'undo','redo']){
      if(action)assert.equal((await history(action)).changed,true);
      const s=await history('status'),doc=await call('scene.inspect');
      assert.equal(doc.objects.find(o=>o.hash===id).parent,action==='undo'?null:parent);
      assert.deepEqual([s.undoDepth,s.redoDepth],action==='undo'?[0,1]:[1,0]);
      assert.ok(s.historyBytes>0);
      retained.push(s.historyBytes);
    }
    results.push(retained);
  }
  assert.deepEqual(results[1],results[0],host+' parent history grew with unrelated objects');
  console.log('PASS',host,'parent edit, Undo and Redo bytes at 2 and 34 rows',results);
  return results;
}

// A source exchange retains only identity and editor context. The new
// endpoint, current selection and unrelated rows must survive every replay.
export async function instanceHistoryBytes(host,call){
  const history=action=>call('edit.history',{action}),results=[];
  for(const extra of [0,32]){
    await call('scene.new');
    const create=async(type,params={},name=type)=>(await call('scene.create',{type,params,name})).hash;
    const a=await create('cube',{'size x':18},'A'),b=await create('cube',{'size x':57},'B');
    const id=await create('instance',{object:a},'Copy'),outer=await create('instance',{object:id},'Nested');
    for(let i=0;i<extra;i++)await create('group');
    await call('scene.select',{ids:[outer]});
    await history('clear');
    const update=object=>call('scene.update',{id,params:{object}});
    const verify=async source=>{
      const {objects}=await call('scene.inspect'),row=h=>objects.find(o=>o.hash===h);
      assert.equal(row(id).params.object,source,host+' Instance endpoint');
      assert.equal(row(outer).params.object,id);
      assert.equal(row(id).name,'Copy');
      assert.equal(objects.length,extra+4);
    };
    await update('B');
    const retained=[];
    for(const action of [null,'undo','redo']){
      if(action)assert.equal((await history(action)).changed,true);
      if(action==='undo')await update(a); // a no-op cannot consume Redo
      await verify(action==='undo'?a:b);
      const s=await history('status');
      assert.deepEqual([s.undoDepth,s.redoDepth],action==='undo'?[0,1]:[1,0]);
      assert.ok(s.historyBytes>0);
      retained.push(s.historyBytes);
    }
    results.push(retained);
    await update('');
    await verify('');
    await history('undo');
    await verify(b);
    const saved=await call('scene.export',{format:'hash',includeData:true});
    await call('scene.new');
    await call('scene.open',{name:'binding.hash',base64:saved.base64});
    await verify(b);
  }
  assert.deepEqual(results[1],results[0],host+' binding history grew with unrelated rows');
  console.log('PASS',host,'Instance edit, Undo and Redo bytes at 4 and 36 rows',results);
  return results;
}

// Change one live authoring link outside history, as in testReplayAdmission.
// Keep the destination present. A stale edge must not be silently repaired by
// replacing the whole document or by writing the first sibling of a wrap.
export async function parentReplayAdmission(page){
  const call=(tool,args={})=>page.evaluate(([name,a])=>frameAI.call(name,a),[tool,args]);
  const history=action=>call('edit.history',{action});
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const state=async()=>({
    journal:await history('status'),
    ...await page.evaluate(()=>({
      links:nodes.map(n=>[n.nativeHash,n.parent,n.params?.object,n.params?.file]),
      author:[FrameAuthorData.epoch,FrameAuthorData.generation,FrameAuthorData.fileRevision],
      selected:[...selected],primary:focusId,poses:frameEngine.poseSnapshot()
    }))
  });
  const relink=([a,p])=>page.evaluate(([h,parent])=>{
    const owner=frameNodeByHash(h),prior=node(owner.parent)?.nativeHash??null;
    owner.parent=parent?frameNodeByHash(parent).id:null;
    return prior;
  },[a,p]);
  let count=0;
  for(const op of ['assign','wrap','promote','rename'])for(const action of ['undo','redo']){
    await call('scene.new');
    const a=await create('A'),b=await create('B'),gap=await create('Gap');
    await call('transform.set',{ids:[b],coordinates:'world',channel:'position',axis:0,value:42.25});
    if(op==='promote')await call('scene.update',{id:a,parent:b});
    await history('clear');
    if(op==='wrap')await call('scene.group',{ids:[a,b]});
    else if(op==='promote')await call('scene.ungroup',{ids:[b]});
    else await call('scene.update',{id:a,parent:b,...op==='rename'&&{name:'renamed'}});
    if(action==='redo')await history('undo');
    await call('scene.select',{ids:[gap]});
    const prior=await relink([a,gap]),before=await state();
    for(let i=0;i<2;i++){
      const result=await page.evaluate(async action=>{
        try{return await frameAI.call('edit.history',{action});}catch(e){return e.code;}
      },action);
      assert.equal(result,'HISTORY_CONFLICT',op+' '+action+' stale source');
      assert.deepEqual(await state(),before);
    }
    await relink([a,prior]);
    assert.equal((await history(action)).changed,true);
    const after=await history('status');
    assert.deepEqual([after.undoDepth,after.redoDepth],action==='undo'?[0,1]:[1,0]);
    count++;
  }
  // The valid edge must stay untouched when the second edge in replay
  // order is stale, including when a full metadata record separates them.
  for(const metadata of [false,true])for(const action of ['undo','redo']){
    await call('scene.new');
    const a=await create('A'),b=await create('B'),c=await create('C'),gap=await create('Gap');
    await history('clear');
    const attach=(id,parent)=>({name:'scene.update',args:{id,parent}});
    const commands=[attach(a,b)];
    if(metadata)commands.push({name:'scene.update',args:{id:gap,name:'Changed'}});
    commands.push(attach(b,c));
    assert.equal((await call('api.batch',{atomic:true,commands})).ok,true);
    if(action==='redo')await history('undo');
    const owner=action==='undo'?a:b;
    const prior=await relink([owner,gap]),before=await state();
    const result=await page.evaluate(async action=>{
      try{return await frameAI.call('edit.history',{action});}catch(e){return e.code;}
    },action);
    assert.equal(result,'HISTORY_CONFLICT','atomic '+action);
    assert.deepEqual(await state(),before,'atomic conflict must precede the first write');
    await relink([owner,prior]);
    assert.equal((await history(action)).changed,true);
    const doc=await call('scene.inspect'),parent=id=>doc.objects.find(o=>o.hash===id).parent;
    assert.deepEqual([parent(a),parent(b)],action==='undo'?[null,null]:[b,c]);
    count++;
  }
  for(const action of ['undo','redo'])for(const stale of ['source','cycle','file']){
    await call('scene.new');
    const a=await create('A'),b=await create('B'),gap=await create('Gap');
    const id=(await call('scene.create',{type:'instance',params:{object:a}})).hash;
    await history('clear');
    await call('scene.update',{id,params:{object:b}});
    if(action==='redo')await history('undo');
    const target=action==='undo'?a:b,live=action==='undo'?b:a;
    const change=repair=>page.evaluate(({id,target,live,stale,gap,repair})=>{
      const owner=frameNodeByHash(id);
      if(stale==='cycle')owner.parent=repair?null:frameNodeByHash(target).id;
      else if(stale==='source')owner.params.object=repair?live:gap;
      else owner.params.file=repair?'':'Ref.hash';
    },{id,target,live,stale,gap,repair});
    await change(false);
    const before=await state();
    for(let i=0;i<2;i++){
      const code=await page.evaluate(async action=>{
        try{return await frameAI.call('edit.history',{action});}catch(e){return e.code;}
      },action);
      assert.equal(code,'HISTORY_CONFLICT',action+' stale Instance '+stale);
      assert.deepEqual(await state(),before);
    }
    await change(true);
    assert.equal((await history(action)).changed,true);
    assert.equal((await call('scene.inspect')).objects.find(o=>o.hash===id).params.object,target);
    count++;
  }
  console.log('PASS PWA',count,'stale parent and Instance replay cases, repeat rejection and repair');
  return count;
}

// Create a wrapper and a new child, then promote that child while removing
// both the wrapper and a pre-existing empty group. The intermediate GUID is
// present only within the transaction, including during replay and rollback.
export async function groupLifetime(host,call,raw=call){
  await call('scene.new');
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const p=await create('P'),a=await create('A',p),b=await create('B',p),gap=await create('Gap',p);
  const history=action=>call('edit.history',{action});
  await call('transform.set',{ids:[p],coordinates:'world',channel:'position',axis:0,value:42.25});
  await call('scene.select',{ids:[a]});
  await history('clear');
  const ref={$ref:'wrapper.hash'};
  const commands=[
    {name:'scene.group',args:{ids:[a,b]},as:'wrapper'},
    {name:'scene.create',args:{type:'group',name:'Added',parent:ref}},
    {name:'scene.ungroup',args:{ids:[gap,ref]}}
  ];
  const result=await raw('api.batch',{commands,atomic:true});
  assert.ok(result.ok,host+' '+JSON.stringify(result));
  const [wrapper,added,promoted]=result.results.map(r=>r.result);
  assert.equal(added.parent,wrapper.hash);
  assert.deepEqual(promoted.objects.map(o=>o.hash),[added.hash,b,a]);
  let states=0;
  const check=async applied=>{
    const {objects,selection}=await call('scene.inspect');
    assert.deepEqual(objects.map(o=>o.hash),[applied?added.hash:gap,b,a,p],host+' flat row lifetime');
    assert.deepEqual(objects.map(o=>o.parent),[p,p,p,null]);
    assert.deepEqual(objects.find(o=>o.hash===p).sources,[applied?added.hash:gap,b,a]);
    for(const o of objects)assert.equal(o.worldMatrix[12],42.25);
    assert.deepEqual(selection.objects,applied?[added.hash,b,a]:[a]);
    assert.equal(selection.primary,applied?added.hash:a);
    const s=await history('status');
    assert.deepEqual([s.undoDepth,s.redoDepth],applied?[1,0]:[0,1]);
    states++;
  };
  await check(true);
  for(let n=0;n<2;n++){
    assert.ok((await history('undo')).changed);
    await check(false);
    if(!n){
      const failed=await raw('api.batch',{atomic:true,commands:[...commands,
        {name:'scene.ungroup',args:{ids:['f'.repeat(32)]}}]});
      assert.deepEqual([failed.failedIndex,failed.completed,failed.rolledBack],[3,0,true]);
      await check(false);
    }
    assert.ok((await history('redo')).changed);
    await check(true);
  }
  console.log('PASS',host,states,'transient wrapper, promoted and restored GUIDs and retained Redo');
  return states;
}

// Measure the retained payload separately from the compact GUID pairs.
// Each operation gets its own one-entry history at the same initial size.
// A create record has one new row. Existing rows can acquire UI changes
// while that entry is on either stack. Resolve its parent by live GUID.
export async function groupCreationScope(page){
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const history=action=>call('edit.history',{action});
  await call('scene.new');
  const p=await create('P'),gap=await create('Gap'),leaf=await create('Leaf',gap);
  await call('transform.set',{ids:[p],channel:'position',axis:0,coordinates:'world',value:42.25});
  await call('scene.select',{ids:[gap,p]});
  const initial=(await call('scene.inspect')).selection;
  await history('clear');
  const added=await create('New group',p);
  // Inject an exact frame and pivot without adding a separate history step.
  const saved=await page.evaluate(added=>{
    const {matrix,pivot}=frameEngine.poseSnapshot([added]).poses[added];
    matrix[3]=2**-42;
    matrix[9]=0.25;
    pivot[10]=-13.5;
    frameEngine.restoreUIFrames([{hash:added,matrix,pivot}]);
    return {id:frameNodeByHash(added).id,matrix,pivot};
  },added);
  const remember=folded=>page.evaluate(([gap,folded])=>{
    window.savedGap=frameNodeByHash(gap);
    if(window.savedGap.folded!==folded)toggleFold(window.savedGap);
    if(window.savedGap.folded!==folded)throw Error('Browser fold did not change');
  },[gap,folded]);
  const check=async (present,folded)=>{
    const {objects,selection}=await call('scene.inspect');
    assert.deepEqual(objects.map(o=>o.hash),present?[added,leaf,gap,p]:[leaf,gap,p]);
    assert.deepEqual(await page.evaluate(gap=>{
      const n=frameNodeByHash(gap);
      return [n===window.savedGap,n.folded];
    },gap),[true,folded],'an unrelated Browser row must stay live');
    if(present){
      assert.equal(objects[0].name,'New group');
      assert.equal(objects[0].parent,p);
      assert.equal(objects[0].worldMatrix[12],42.5);
      const pose=await page.evaluate(h=>frameEngine.poseSnapshot([h]).poses[h],added);
      assert.deepEqual(pose.matrix,saved.matrix);
      assert.deepEqual(pose.pivot,saved.pivot);
      assert.deepEqual(selection.objects,[added]);
      assert.equal(selection.primary,added);
    }else assert.deepEqual(selection,initial);
  };
  await remember(true);
  await history('undo');
  await check(false,true);
  const swap=id=>page.evaluate(([h,id])=>{
    const n=frameNodeByHash(h),old=n.id;
    n.id=id;
    return old;
  },[leaf,id]);
  const old=await swap(saved.id),before=await history('status');
  for(let i=0;i<2;i++){
    const code=await page.evaluate(()=>frameAI.call('edit.history',{action:'redo'}).then(()=>null,e=>e.code));
    assert.equal(code,'HISTORY_CONFLICT');
    assert.deepEqual(await history('status'),before);
  }
  await swap(old);
  await remember(false);
  await page.evaluate(p=>{
    const row=frameNodeByHash(p);
    const id=row.id;
    row.id='live-parent';
    if(selected.delete(id))selected.add(row.id);
    if(focusId===id)focusId=anchorId=row.id;
  },p);
  await history('redo');
  await check(true,false);
  assert.equal(await page.evaluate(added=>frameNodeByHash(added).parent,added),'live-parent');
  await history('undo');
  await check(false,false);
  await history('redo');
  await check(true,false);
  await page.evaluate(()=>{delete window.savedGap;});
  console.log('PASS PWA 4 creation exchanges keep unrelated Browser rows and use the live parent handle');
  return 4;
}

// A reference makes the constrained object depend on the Target. Test the
// requested parent and reference as one graph, including mixed old/new cycles.
export async function targetLinks(host,call,raw=call){
  const history=action=>call('edit.history',{action});
  const snapshot=async()=>{
    const {objects,selection}=await call('scene.inspect');
    const {undoDepth,redoDepth}=await history('status');
    return {rows:objects.map(o=>[o.hash,o.name,o.parent,o.params.object??null,o.matrix,o.worldMatrix]),
      selected:selection.objects,primary:selection.primary,depth:[undoDepth,redoDepth]};
  };
  const empty='f'.repeat(32);
  const counts={rejected:0,changed:0,unchanged:0,rollback:0};
  for(const create of [true,false]){
    await call('scene.new');
    const make=async(type,name,parent,object)=>(await call('scene.create',{
      type,name,...parent&&{parent},...object&&{params:{object}}
    })).hash;
    const a=await make('group','A'),b=await make('group','B',a),c=await make('group','C');
    const d=await make('group','D'),e=await make('group','E'),t=await make('target','T',c,a);
    const owner=create?null:await make('target','Owner',b);
    await history('clear');
    const pending=await make('group','Pending');
    assert.ok((await history('undo')).changed);
    const before=await snapshot();
    assert.deepEqual(before.depth,[0,1]);
    const name=create?'scene.create':'scene.update';
    const base=create?{type:'target',parent:b}:{id:owner};
    const command=(object,changes={})=>({...base,name:'Edited',params:{object},...changes});
    for(const [reason,object,changes] of [
      ['missing',empty],['wrong type',42],['parent',b],['ancestor',a],['target',t],['indirect',c],
      ...create?[]:[['self',owner],['combined',d,{parent:d}]]
    ]){
      const args=command(object,changes);
      const error=await raw('api.batch',{commands:[{name,args}]});
      const why=host+' '+name+' '+reason;
      assert.equal(error.ok,false,why);
      assert.equal(error.completed,0,why);
      assert.deepEqual(await snapshot(),before,why+' before any write');
      counts.rejected++;
    }
    assert.ok((await history('redo')).changed);
    assert.equal((await snapshot()).rows[0][0],pending);
    assert.ok((await history('undo')).changed);
    if(!create){
      await call(name,{id:owner,params:{object:''}});
      assert.deepEqual(await snapshot(),before,host+' clearing an empty link keeps Redo');
      counts.unchanged++;
    }
    const rejected=await raw('api.batch',{atomic:true,commands:[
      {name,args:command(d)},{name,args:command(c)}
    ]});
    assert.deepEqual([rejected.failedIndex,rejected.completed,rejected.rolledBack],[1,0,true]);
    assert.deepEqual(await snapshot(),before,host+' failed atomic link edit');
    counts.rollback++;
    const result=await call(name,command('D'));
    const hash=create?result.hash:owner,edited=await snapshot();
    const row=s=>s.rows.find(x=>x[0]===hash);
    assert.deepEqual(row(edited).slice(1,4),['Edited',b,d],host+' canonical object reference');
    assert.deepEqual(edited.depth,[1,0]);
    assert.ok((await history('undo')).changed);
    assert.deepEqual(await snapshot(),before,host+' prior state after Undo');
    assert.ok((await history('redo')).changed);
    assert.deepEqual(await snapshot(),edited,host+' canonical link after Redo');
    counts.changed++;
    // The old link D would forbid a move under D. The new one E permits it.
    // Moving back to B and aiming at D also requires simultaneous replacement.
    for(const [parent,object] of [[d,e],[b,d],[b,'']]){
      const start=await snapshot();
      await call('scene.update',{id:hash,parent,params:{object}});
      const end=await snapshot();
      assert.deepEqual(row(end).slice(2,4),[parent,object]);
      assert.deepEqual(end.depth,[start.depth[0]+1,0]);
      assert.ok((await history('undo')).changed);
      assert.deepEqual(await snapshot(),{...start,depth:[start.depth[0],1]});
      assert.ok((await history('redo')).changed);
      assert.deepEqual(await snapshot(),end);
      counts.changed++;
    }
  }
  assert.deepEqual(counts,{rejected:14,changed:8,unchanged:1,rollback:2});
  console.log('PASS',host,'Target references, parent cycles and combined replay',counts);
  return counts;
}

// A child starts in its parent's frame. Reparenting an existing row keeps
// the world placement. Compare both operations with the same translated B.
export async function targetCreation(host,call,raw=call){
  const history=action=>call('edit.history',{action});
  const create=(type,name,parent)=>call('scene.create',{type,...name===undefined?{}:{name},...parent&&{parent}});
  const move=(hash,value)=>call('transform.set',{ids:[hash],channel:'position',axis:0,coordinates:'world',value});
  const identity=[1,0,0,0,1,0,0,0,1,0,0,0];
  let states=0;
  for(const [label,x,depth,name] of [
    ['child',42.25,1,'Goal'],['default',-16.5,1],['blank',1.25,1,''],
    ['root',42.25,0],['nested',42.25,2,'\ufeffTarget Ω'],['distant',2**54,1,'Far']
  ]){
    await call('scene.new');
    const b=(await create('group','B')).hash,other=(await create('group','Other')).hash;
    await move(b,x);
    const nested=depth===2?(await create('group','Child',b)).hash:null;
    const parent=nested||(depth===1?b:null),world=parent?x:0;
    const order=[...nested?[nested]:[],other,b];
    await call('scene.select',{ids:[other]});
    await history('clear');
    const row=await create('target',name,parent),hash=row.hash;
    const why=host+' '+label;
    assert.match(hash,/^[0-9a-f]{32}$/);
    const expected=[1,0,0,0,0,1,0,0,0,0,1,0,world,0,0,1];
    function target(o){
      assert.deepEqual([o.type,o.hash,o.parent,o.name,o.visible,o.enabled,o.selected],
        ['target',hash,parent,name??'Target',true,true,true],why);
      assert.deepEqual(o.matrix,identity,why+' local origin');
      assert.deepEqual(o.worldMatrix,expected,why+' world placement');
      assert.deepEqual(o.pivot,identity,why+' pivot');
      assert.equal(o.params.object,'',why+' empty binding');
    }
    target(row);
    async function check(present){
      const {objects,selection}=await call('scene.inspect'),selected=present?hash:other;
      assert.deepEqual(objects.map(o=>o.hash),present?[hash,...order]:order,why+' order');
      assert.deepEqual(selection.objects,[selected],why+' selection');
      assert.equal(selection.primary,selected,why+' primary');
      assert.equal(objects.find(o=>o.hash===b).worldMatrix[12],x);
      if(present)target(objects[0]);
      const {undoDepth,redoDepth}=await history('status');
      assert.deepEqual([undoDepth,redoDepth],present?[1,0]:[0,1],why+' history');
      states++;
    }
    await check(true);
    assert.ok((await history('undo')).changed);
    await check(false);
    if(label==='child'){
      const failed=await raw('api.batch',{atomic:true,commands:[
        {name:'scene.create',args:{type:'target',name:'Transient',parent}},
        {name:'scene.ungroup',args:{ids:['f'.repeat(32)]}}]});
      assert.deepEqual([failed.failedIndex,failed.completed,failed.rolledBack],[1,0,true]);
      await check(false);
    }
    assert.ok((await history('redo')).changed);
    await check(true);
    if(label==='root'){
      await call('scene.update',{id:hash,parent:b});
      const {objects}=await call('scene.inspect'),moved=objects.find(o=>o.hash===hash);
      assert.equal(moved.parent,b);
      assert.equal(moved.matrix[9],-x);
      assert.deepEqual(moved.worldMatrix,expected,why+' world placement after reparent');
      states++;
    }
  }
  console.log('PASS',host,states,'Target placement, prior focus, Undo, rejection, Redo and reparent');
  return states;
}

// Child creation must see parents introduced by earlier records of the
// same command. The selection and transform may live on different stacks.
export async function nestedCreation(host,call,raw=call){
  const history=action=>call('edit.history',{action});
  await call('scene.new');
  const p=(await call('scene.create',{type:'group',name:'P'})).hash;
  await call('transform.set',{ids:[p],channel:'position',axis:0,coordinates:'world',value:0.25});
  await history('clear');
  const commands=[
    {name:'scene.create',as:'first',args:{type:'group',name:'A',parent:p}},
    {name:'scene.create',as:'next',args:{type:'group',name:'B',parent:{$ref:'first.hash'}}},
    {name:'scene.create',as:'last',args:{type:'group',name:'C',parent:{$ref:'next.hash'}}},
    {name:'transform.set',args:{ids:[{$ref:'first.hash'}],coordinates:'world',channel:'position',axis:0,value:42.25}}
  ];
  const result=await raw('api.batch',{commands,atomic:true});
  assert.ok(result.ok,host+' '+JSON.stringify(result));
  const [a,b,c]=result.results.slice(0,3).map(r=>r.result.hash);
  let states=0;
  const check=async applied=>{
    const {objects,selection}=await call('scene.inspect');
    assert.deepEqual(objects.map(o=>[o.hash,o.parent,o.worldMatrix[12]]),applied?
      [[c,b,42.25],[b,a,42.25],[a,p,42.25],[p,null,0.25]]:[[p,null,0.25]]);
    assert.deepEqual(selection.objects,applied?[a]:[p]);
    assert.equal(selection.primary,applied?a:p);
    const status=await history('status');
    assert.deepEqual([status.undoDepth,status.redoDepth],applied?[1,0]:[0,1]);
    states++;
  };
  await check(true);
  for(let i=0;i<2;i++){
    assert.ok((await history('undo')).changed);
    await check(false);
    if(!i){
      const failed=await raw('api.batch',{commands:[...commands,
        {name:'scene.ungroup',args:{ids:['f'.repeat(32)]}}],atomic:true});
      assert.deepEqual([failed.failedIndex,failed.completed,failed.rolledBack],[4,0,true]);
      await check(false);
    }
    assert.ok((await history('redo')).changed);
    await check(true);
  }
  console.log('PASS',host,states,'nested creations, world matrix, selection and retained Redo');
  return states;
}

// The caller mutates only a private scratch document between two commands.
export async function groupAnchorReplay(page){
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const history=action=>call('edit.history',{action});
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  let states=0;
  for(const kind of ['wrap','empty','promote','multi'])for(const redo of [false,true]){
    const wrap=kind==='wrap',empty=kind==='empty',multi=kind==='multi';
    if(wrap&&!redo||empty&&redo)continue;
    await call('scene.new');
    const tail=await create('Tail'),g=wrap?null:await create('G');
    const a=empty?null:await create('A',g),h=multi?await create('H'):null;
    const gap=await create('Gap'),b=empty?null:await create('B',g);
    if(multi)await create('C',h);
    await call('scene.select',{ids:[]});
    await history('clear');
    let wrapper;
    if(wrap)wrapper=(await call('scene.group',{ids:[a,b]})).hash;
    else await call('scene.ungroup',{ids:multi?[g,h]:[g]});
    if(redo)await history('undo');
    const anchor=wrap?b:empty||redo?tail:gap;
    const id=await page.evaluate(hash=>{
      const n=frameNodeByHash(hash);n.nativeHash=FrameHash.newId();return n.id;
    },anchor);
    const read=async()=>[await history('status'),await page.evaluate(()=>({
      rows:nodes.map(n=>[n.id,n.nativeHash,n.parent]),focusId,members:[...selected],poses:frameEngine.poseSnapshot()
    }))];
    const action=redo?'redo':'undo',prior=await read();
    for(let i=0;i<2;i++){
      const code=await page.evaluate(action=>frameAI.call('edit.history',{action}).then(()=>null,e=>e.code),action);
      assert.equal(code,'HISTORY_CONFLICT');
      assert.deepEqual(await read(),prior);
    }
    const live=await page.evaluate(([id,hash,first])=>{
      const row=node(id);
      row.nativeHash=hash;row.id='repaired-anchor';
      const rest=nodes.filter(n=>n!==row);
      nodes=first?[row,...rest]:[...rest,row];
      return nodes.map(n=>n.nativeHash);
    },[id,anchor,anchor===tail]);
    const expected=wrap?'Gap A Tail G B':empty?'G Tail Gap':multi?
      redo?'C B A Tail Gap':'H A G Tail C B Gap':
      redo?'B A Tail Gap':'A G Tail B Gap';
    for(const step of [action,redo?'undo':'redo',action]){
      assert.equal((await history(step)).changed,true);
      const {objects}=await call('scene.inspect');
      if(step===action)assert.equal(objects.map(n=>n.hash===wrapper?'G':n.name).join(' '),expected,kind+' '+step);
      else assert.deepEqual(objects.map(n=>n.hash),live,kind+' opposite');
      states++;
    }
  }
  console.log('PASS PWA',states,'group exchanges around repaired order anchors');
  return states;
}

// Charge an unrelated reservation without allocating a GiB. The binary
// receipts, mixed selection, inverse sizes and memory policy are production.
export async function historyInverseBoundary(page){
  const {rows,cold}=await page.evaluate(async()=>{
    const call=(n,a={})=>frameAI.call(n,a),history=action=>call('edit.history',{action});
    const rows=[];
    let cold;
    for(const kind of ['name','create','group','position','copy','mesh']){
      await call('scene.new');
      const {hash:id}=kind==='mesh'
        ?await call('mesh.create',{vertices:[0,0,0,2,0,0,0,2,0],indices:[0,1,2]})
        :await call('scene.create',{type:'group',name:'A'});
      await history('clear');
      const name={name:'scene.update',args:{id,name:'Long '+'Y'.repeat(80)}};
      const create={name:'scene.create',args:{type:'group',name:'B'}};
      const edit=kind==='copy'||kind==='mesh'?{name:'scene.duplicate',args:{ids:[id]}}:
        {name:'transform.set',args:{ids:[id],channel:'position',axis:0,coordinates:'world',value:42.25}};
      if(kind==='name'||kind==='create'){
        const op=kind==='name'?name:create;
        await call(op.name,op.args);
      }else{
        const result=await call('api.batch',{atomic:true,commands:kind==='group'?[name,create]:[name,edit,create]});
        if(!result.ok)throw Error(JSON.stringify(result));
      }
      const read=async()=>{
        const {objects,selection}=await call('scene.inspect'),status=await history('status');
        const uiSeq=bk=>(frameSessionHistory(22,{branchKind:bk})?.rows||[]).filter(r=>r.kind===1).map(r=>r.leaseId);
        return {objects:objects.map(n=>[n.hash,n.parent,n.name,n.worldMatrix]),selection,status,
          sequences:[uiSeq(1),uiSeq(0)],pins:frameHistoryPins.size,
          epoch:FrameAuthorData.epoch,generation:FrameAuthorData.generation,revision:FrameAuthorData.fileRevision};
      };
      const charge=async(action,bytes)=>{
        const original=window.frameUIUndoBytes,notices=[];
        const events=['frameProgramNotifyHistory','frameProgramNotifyChange'],saved=events.map(k=>window[k]);
        events.forEach((k,i)=>window[k]=(...args)=>{notices.push(k);return saved[i]?.(...args);});
        window.frameUIUndoBytes=()=>original()+frameHistoryBudget.bytes-bytes;
        try{return {result:(await history(action)).changed,notices};}
        catch(e){return {result:e.code||e.message,notices};}
        finally{window.frameUIUndoBytes=original;events.forEach((k,i)=>window[k]=saved[i]);}
      };
      if(kind==='mesh'){
        // Admit the 48-byte readback, then reject the longer name.
        const before=await read(),buffers=new Map(frameEngine.scene.meshes.map(m=>[m,m.positions]));
        const refused=await charge('undo',before.status.historyBytes+160);
        const active=frameEngine.scene.meshes;
        cold={before,after:await read(),refused,count:buffers.size,
          original:active.length===buffers.size&&active.every(m=>buffers.has(m)&&buffers.get(m)===m.positions)};
      }
      await history('undo');
      const inverse=await read();
      await history('redo');
      const forward=await read();
      for(const action of ['undo','redo']){
        const target=action==='undo'?inverse:forward,limit=target.status.historyBytes;
        const before=await read(),sources=frameRetainedSnapshots(),attempts=[];
        for(let i=0;i<2;i++){
          const refused=await charge(action,limit-1),after=await read();
          const stack=frameRetainedSnapshots();
          attempts.push({refused,after,same:sources.length===stack.length&&stack.every((s,i)=>sources[i]===s)});
        }
        const exact=await charge(action,limit),after=await read();
        rows.push({kind,action,before,attempts,exact,after,target});
      }
    }
    return {rows,cold};
  });
  assert.deepEqual(cold.refused,{result:'HISTORY_BUDGET',notices:[]});
  assert.deepEqual(cold.after,cold.before);
  assert.equal(cold.count,2);
  assert.equal(cold.original,true);
  for(const {kind,action,before,attempts,exact,after,target} of rows){
    const label=kind+' '+action;
    for(const a of attempts){
      assert.deepEqual(a.refused,{result:'HISTORY_BUDGET',notices:[]},label);
      assert.deepEqual(a.after,before,label);
      assert.ok(a.same,label+' keeps both original binary stacks');
    }
    assert.equal(exact.result,true,label);
    const notices=kind==='name'||kind==='create'?exact.notices.filter(k=>k==='frameProgramNotifyHistory'):exact.notices;
    assert.deepEqual(notices,['frameProgramNotifyHistory'],label);
    for(const field of ['objects','selection','sequences','status','pins'])assert.deepEqual(after[field],target[field],label+' '+field);
    assert.notEqual(after.epoch,before.epoch,label+' publishes once admitted');
  }
  console.log('PASS PWA',rows.length*2+1,'refused inverse reservations and',rows.length,'exact exchanges with cold GPU rollback');
  return rows.length;
}

// A long journal retains an atomic edit. Actual byte pressure retires it
// together with the earlier operation in the other domain.
export async function historyBoundary(page,pressure=false){
  const rows=[];
  for(const journal of ['position','parent']){
    const row=await page.evaluate(async({journal,pressure})=>{
      const call=(name,args={})=>frameAI.call(name,args);
      await call('scene.new');
      const create=async name=>(await call('scene.create',{name,type:'group'})).hash;
      const a=await create('A'),b=await create('B'),o=await create('Other'),d=await create('D');
      const history=action=>call('edit.history',{action});
      const move=value=>({name:'transform.set',args:{ids:[o],channel:'position',coordinates:'world',axis:0,value}});
      const parent=id=>({name:'scene.update',args:{id:a,parent:id}});
      const read=async()=>{
        const {undoDepth,redoDepth,lastUndo}=await history('status'),{objects}=await call('scene.inspect');
        return [undoDepth,redoDepth,lastUndo,objects.find(n=>n.hash===a).parent===b,objects.find(n=>n.hash===o).worldMatrix[12]];
      };
      await history('clear');
      // The older entry belongs to the other journal. A full snapshot
      // here would also revert the evicted position if it remained live.
      if(journal==='position')await call('scene.update',{id:a,name:'Renamed'});
      else await call('transform.set',move(7).args);
      const batch=await call('api.batch',{atomic:true,commands:[parent(b),move(42.25)]});
      if(!batch.ok)throw Error(JSON.stringify(batch));
      const start=await read(),steps=pressure?1:503;
      for(let i=0;i<steps;i++){
        const cmd=journal==='position'?move(i+1):parent(i%2?b:d);
        await call(cmd.name,cmd.args);
      }
      if(pressure){
        const original=window.frameUIUndoBytes;
        const uiRows=(frameSessionHistory(22,{branchKind:1})?.rows||[]).filter(r=>r.kind===1);
        const victim=uiRows.at(journal==='parent'?0:1);
        if(!victim)throw Error('Missing mixed snapshot');
        const keepBytes=journal==='parent'?uiRows.at(-1).uiBytes:0;
        const extra=frameHistoryBudget.uiBytes-keepBytes;
        window.frameUIUndoBytes=()=>original()+extra;
        try{frameTrimHistory();}finally{window.frameUIUndoBytes=original;}
      }
      const full=await read();
      for(let i=0;i<steps;i++)if(!(await history('undo')).changed)throw Error('Missing recent edit '+i);
      const recent=await read(),changed=(await history('undo')).changed,last=await read();
      for(let i=0;i<steps+Number(changed);i++)if(!(await history('redo')).changed)throw Error('Missing recent Redo '+i);
      return {steps,journal,start,full,recent,changed,last,replayed:await read()};
    },{journal,pressure});
    const {steps,start,full,recent,changed,last,replayed}=row;
    const depth=steps+(pressure?0:2);
    assert.deepEqual(start,[2,0,'Atomic Batch',true,42.25]);
    assert.deepEqual(full,journal==='position'?[depth,0,'Position',true,steps]:[depth,0,'UI',steps%2===0,42.25]);
    assert.deepEqual(recent,pressure?[0,steps,'',true,42.25]:[2,steps,'Atomic Batch',true,42.25]);
    assert.equal(changed,!pressure);
    assert.deepEqual(last,pressure?recent:journal==='position'?[1,steps+1,'UI',false,0]:[1,steps+1,'Position',false,7]);
    assert.deepEqual(replayed,full);
    console.log('PASS PWA',steps,journal,'edits,',pressure?'complete retirement':'complete retention','and full Redo');
    rows.push(row);
  }
  return rows;
}

// The moving wrapper is absent before and after the transaction. Both
// directions must resolve it in the intermediate document by GUID.
export async function transientPosition(host,call,raw=call){
  const history=action=>call('edit.history',{action});
  await call('scene.new');
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const a=await create('A'),b=await create('B'),gap=await create('Gap');
  await history('clear');
  const ref={$ref:'wrapper.hash'};
  const commands=[
    {name:'scene.group',args:{ids:[a,b]},as:'wrapper'},
    {name:'transform.set',args:{ids:[ref],coordinates:'world',channel:'position',axis:0,value:42.25}},
    {name:'scene.ungroup',args:{ids:[ref]}}
  ];
  const result=await raw('api.batch',{atomic:true,commands});
  assert.ok(result.ok,host+' '+JSON.stringify(result));
  const wrapper=result.results[0].result.hash;
  let states=0;
  const check=async applied=>{
    const {objects,selection}=await call('scene.inspect'),s=await history('status');
    assert.deepEqual(objects.map(n=>n.hash),[gap,b,a],host+' transient rows');
    assert.ok(objects.every(n=>n.parent===null&&n.hash!==wrapper));
    for(const n of objects)assert.equal(n.worldMatrix[12],applied&&n.hash!==gap?42.25:0);
    assert.deepEqual(selection.objects,applied?[b,a]:[gap]);
    assert.equal(selection.primary,applied?b:gap);
    assert.deepEqual([s.undoDepth,s.redoDepth],applied?[1,0]:[0,1]);
    states++;
  };
  await check(true);
  for(let i=0;i<2;i++){
    assert.equal((await history('undo')).changed,true);
    await check(false);
    assert.equal((await history('redo')).changed,true);
    await check(true);
  }
  console.log('PASS',host,states,'position states on a transient group');
  return states;
}

// Inject ambiguous serials without changing either payload or its group.
// A failed preflight must leave the whole transaction available for retry.
export async function historyOrderConflict(page){
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const history=action=>call('edit.history',{action});
  const create=async name=>(await call('scene.create',{name,type:'group'})).hash;
  let blocked=0,repaired=0;
  for(const direction of ['undo','redo'])for(const parentFirst of [false,true]){
    await call('scene.new');
    const a=await create('A'),b=await create('B'),o=await create('Other');
    await history('clear');
    const link={name:'scene.update',args:{id:a,parent:b}};
    const move={name:'transform.set',args:{ids:[o],channel:'position',axis:0,coordinates:'world',value:42.25}};
    assert.ok((await call('api.batch',{atomic:true,commands:parentFirst?[link,move]:[move,link]})).ok);
    const undo=direction==='undo';
    if(!undo)assert.ok((await history('undo')).changed);
    const read=async()=>{
      const {objects,selection}=await call('scene.inspect'),status=await history('status');
      return {status,selection,rows:objects.map(r=>[r.hash,r.parent,r.localMatrix,r.worldMatrix])};
    };
    const before=await read();
    const original=await page.evaluate(undo=>{
      const rows=frameSessionHistory(22,{branchKind:undo?1:0})?.rows||[];
      const uiRow=rows.find(r=>r.kind===1);
      if(rows.length!==2||!uiRow)throw Error('Missing mixed transaction');
      globalThis.__savedConflictLease=frameHostLeases.get(uiRow.leaseId);
      frameHostLeases.delete(uiRow.leaseId);
      return uiRow.leaseId;
    },undo);
    for(let i=0;i<2;i++){
      const code=await page.evaluate(action=>frameAI.call('edit.history',{action}).then(()=>null,e=>e.code),direction);
      assert.equal(code,'HISTORY_CONFLICT');
      assert.deepEqual(await read(),before);
      blocked++;
    }
    await page.evaluate(id=>{
      frameHostLeases.set(id,globalThis.__savedConflictLease);
      delete globalThis.__savedConflictLease;
    },original);
    assert.ok((await history(direction)).changed);
    const {objects}=await call('scene.inspect'),s=await history('status');
    assert.equal(objects.find(n=>n.hash===a).parent,undo?null:b);
    assert.equal(objects.find(n=>n.hash===o).worldMatrix[12],undo?0:42.25);
    assert.deepEqual([s.undoDepth,s.redoDepth],undo?[0,1]:[1,0]);
    repaired++;
  }
  console.log('PASS PWA',blocked,'ambiguous history sequences and',repaired,'repaired exchanges');
  return {blocked,repaired};
}

// A position action can be the only owner of a GUID. Make sure that
// selection and the parent edge cannot reject the bad GUID on its behalf.
export async function positionAdmission(page){
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const history=action=>call('edit.history',{action});
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const place=(hash,value)=>({name:'transform.set',args:{ids:[hash],coordinates:'world',channel:'position',axis:0,value}});
  let blocked=0,repaired=0;
  for(const mode of ['single','positions','first','last'])for(const action of ['undo','redo']){
    await call('scene.new');
    const o=await create('Owner'),v=await create('Other'),a=await create('A'),b=await create('B');
    const select=()=>call('scene.select',{ids:[a]});
    await select();
    await history('clear');
    const pose=place(o,42.25),valid=place(v,-13.5),link={name:'scene.update',args:{id:a,parent:b}};
    const undo=action==='undo';
    if(mode==='single')await call(pose.name,pose.args);
    else{
      const commands=mode==='positions'?(undo?[pose,valid]:[valid,pose]):
        (mode==='first')===undo?[link,pose]:[pose,valid,link];
      assert.ok((await call('api.batch',{atomic:true,commands})).ok);
    }
    await select();
    if(!undo){assert.ok((await history('undo')).changed);await select();}
    const read=async()=>[await history('status'),await page.evaluate(()=>({
      rows:nodes.map(n=>[n.nativeHash,n.id,n.parent]),selected:[...selected],focusId,poses:frameEngine.poseSnapshot()
    }))];
    const change=hash=>page.evaluate(hash=>{nodes.find(n=>n.name==='Owner').nativeHash=hash??FrameHash.newId();},hash);
    await change();
    const before=await read();
    for(let i=0;i<2;i++){
      const code=await page.evaluate(action=>frameAI.call('edit.history',{action}).then(()=>null,e=>e.code),action);
      assert.equal(code,'HISTORY_CONFLICT',mode+' '+action);
      assert.deepEqual(await read(),before,mode+' '+action+' before first write');
      blocked++;
    }
    await change(o);
    assert.equal((await history(action)).changed,true);
    const {objects}=await call('scene.inspect'),get=h=>objects.find(n=>n.hash===h);
    assert.equal(get(o).worldMatrix[12],undo?0:42.25);
    assert.equal(get(a).parent,!undo&&['first','last'].includes(mode)?b:null);
    const state=await history('status');
    assert.deepEqual([state.undoDepth,state.redoDepth],undo?[0,1]:[1,0]);
    repaired++;
  }
  console.log('PASS PWA',blocked,'missing position owners and',repaired,'repaired exchanges');
  return {blocked,repaired};
}

// Position owns the translation endpoints. Independent changes to the
// basis and other owners must survive every subsequent exchange.
export async function positionLiveReplay(page){
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const history=action=>call('edit.history',{action});
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const charges=[];
  let states=0;
  for(const extra of [0,32]){
    await call('scene.new');
    const p=await create('P'),o=await create('Owner',p),c=await create('Child',o);
    for(let i=0;i<extra;i++)await create('Gap'+i);
    await history('clear');
    const rawFrames=()=>page.evaluate(()=>frameEngine.uiFrames());
    const before=await rawFrames();
    await call('transform.set',{ids:[o],coordinates:'world',channel:'position',axis:0,value:42.25});
    const after=await rawFrames();
    assert.ok((await history('undo')).changed);
    assert.deepEqual(await rawFrames(),before,'Undo releases the pivots frozen by the move');
    assert.ok((await history('redo')).changed);
    assert.deepEqual(await rawFrames(),after,'Redo restores the exact frozen defaults');
    await call('scene.select',{ids:[c]});
    const ids=[p,o,c],bytes=(await history('status')).historyBytes;
    assert.ok(bytes>0);
    charges.push(bytes);
    for(let i=0;i<4;i++){
      const undo=i%2===0;
      const wanted=await page.evaluate(([ids,i])=>{
        const frames=ids.map((hash,k)=>{
          const {matrix,pivot}=frameEngine.poseSnapshot([hash]).poses[hash];
          matrix[3]=2**-42+i+k;matrix[8]=1.25+i+k;
          pivot[11]=-8.25-i-k;
          if(k!==1)matrix[9]=7+i+k;
          return {hash,matrix,pivot};
        });
        frameEngine.restoreUIFrames(frames);
        return frames;
      },[ids,i]);
      wanted[1].matrix[9]=undo?0:42.25;
      assert.ok((await history(undo?'undo':'redo')).changed);
      const actual=await page.evaluate(ids=>ids.map(hash=>{
        const {matrix,pivot}=frameEngine.poseSnapshot([hash]).poses[hash];
        return {hash,matrix,pivot};
      }),ids);
      assert.deepEqual(actual,wanted);
      const {objects,selection}=await call('scene.inspect'),s=await history('status');
      assert.deepEqual(ids.map(hash=>objects.find(n=>n.hash===hash).parent),[null,p,o]);
      assert.deepEqual(selection.objects,[c]);
      assert.equal(selection.primary,c);
      assert.deepEqual([s.undoDepth,s.redoDepth,s.historyBytes],undo?[0,1,bytes]:[1,0,bytes]);
      states++;
    }
  }
  assert.equal(charges[0],charges[1]);
  console.log('PASS PWA',states,'live position exchanges, history bytes',charges);
  return {states,charges};
}

export async function groupPayloadReplay(page){
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const history=action=>call('edit.history',{action});
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  let count=0;
  for(const kind of ['create','wrap','promote','empty','multi']){
    await call('scene.new');
    const created=kind==='create'||kind==='wrap',multi=kind==='multi';
    const parent=await create('P');
    let g=created?null:await create('Wrapper',parent);
    const h=multi?await create('Other',parent):null;
    const a=await create('A',created||kind==='empty'?parent:g);
    const b=await create('B',multi?h:created||kind==='empty'?parent:g);
    await history('clear');
    if(kind==='create')g=await create('New',parent);
    else if(kind==='wrap')g=(await call('scene.group',{ids:[a,b]})).hash;
    else{
      await call('scene.ungroup',{ids:multi?[g,h]:[g]});
      await history('undo');
    }
    const ids=multi?[g,h]:[g];
    const read=()=>page.evaluate(ids=>ids.map(hash=>{
      const n=frameNodeByHash(hash),{matrix,pivot}=frameEngine.poseSnapshot([hash]).poses[hash];
      return {hash,name:n.name,visible:n.visible,enabled:n.enabled,parent:node(n.parent).nativeHash,matrix,pivot};
    }),ids);
    for(let cycle=0;cycle<2;cycle++){
      await page.evaluate(([ids,cycle])=>{
        const frames=ids.map((hash,i)=>{
          const n=frameNodeByHash(hash),{matrix,pivot}=frameEngine.poseSnapshot([hash]).poses[hash];
          n.name=(i?'H':'G')+(cycle?'x':'y').repeat(31+cycle*41);
          n.visible=!!cycle;n.enabled=!cycle;
          matrix[3]=2**-42;matrix[9]=i?42.25:0.25+cycle;pivot[10]=-13.5-cycle;
          return {hash,matrix,pivot};
        });
        frameEngine.restoreUIFrames(frames);
      },[ids,cycle]);
      const before=await read();
      assert.equal((await history(created?'undo':'redo')).changed,true);
      assert.equal((await history(created?'redo':'undo')).changed,true);
      assert.deepEqual(await read(),before,kind+' group payload cycle '+cycle);
      count+=ids.length;
    }
  }
  console.log('PASS PWA',count,'live group payloads after a full exchange');
  return count;
}

export async function groupKindConflict(page){
  let rejected=0;
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  const history=action=>call('edit.history',{action});
  for(const reparent of [false,true])for(const redo of [false,true]){
    await call('scene.new');
    const other=await create('Other');
    const parent=reparent?await create('B'):null;
    let g=redo?await create('G'):null;
    await history('clear');
    const pose={name:'transform.set',args:{ids:[other],coordinates:'world',channel:'position',axis:0,value:42.25}};
    const createStep={name:'scene.create',as:'wrapper',args:{name:'G',type:'group'}};
    const removeStep={name:'scene.ungroup',args:{ids:[g]}};
    const links=reparent?[{name:'scene.update',args:{id:redo?g:{$ref:'wrapper.hash'},parent}}]:[];
    const commands=redo?[pose,...links,removeStep]:[createStep,...links,pose];
    assert.ok((await call('api.batch',{atomic:true,commands})).ok);
    if(redo)await history('undo');
    else g=(await call('scene.inspect')).objects.find(o=>o.name==='G').hash;
    await page.evaluate(g=>{frameNodeByHash(g).type='mesh';},g);
    const read=async()=>[await history('status'),await page.evaluate(()=>({
      kinds:nodes.map(n=>[n.nativeHash,n.type,n.name,n.parent]),selected:[...selected],focusId,poses:frameEngine.poseSnapshot()
    }))];
    const before=await read(),action=redo?'redo':'undo';
    for(let i=0;i<2;i++){
      const code=await page.evaluate(action=>frameAI.call('edit.history',{action}).then(()=>null,e=>e.code),action);
      assert.equal(code,'HISTORY_CONFLICT');
      assert.deepEqual(await read(),before);
      rejected++;
    }
    await page.evaluate(g=>{frameNodeByHash(g).type='group';},g);
    assert.equal((await history(action)).changed,true);
    const {objects}=await call('scene.inspect');
    assert.ok(!objects.some(n=>n.hash===g));
    assert.equal(objects.find(n=>n.hash===other).worldMatrix[12],redo?42.25:0);
  }
  console.log('PASS PWA',rejected,'group kind conflicts before the first pose write');
  return rejected;
}

// Undo and Redo retain a neighboring Browser row, including changes made
// after the edit. The group's children straddle the unrelated branch.
export async function groupBranchScope(page){
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const history=action=>call('edit.history',{action});
  const move=(id,value)=>call('transform.set',{ids:[id],channel:'position',coordinates:'world',axis:0,value});
  const read=async()=>{
    const s=await call('scene.inspect');
    return {rows:s.objects.map(n=>[n.hash,n.parent,n.name,n.matrix,n.worldMatrix,n.sources]),selection:s.selection};
  };
  let states=0;
  for(const kind of ['wrap','promote','empty','multi']){
    await call('scene.new');
    const p=await create('Parent'),wrap=kind==='wrap',multi=kind==='multi';
    const target=wrap?p:await create('Wrapper',p);
    const a=kind!=='empty'?await create('A',target):null;
    const other=multi?await create('Second',p):null;
    const gap=await create('Gap',p),leaf=await create('Leaf',gap);
    const b=a?await create('B',target):null;
    const c=other?await create('C',other):null;
    const empty=multi?await create('Empty',p):null;
    await move(p,42.25);
    if(a){await move(a,0.25);await move(b,-13.5);}
    if(c)await move(c,2**-42);
    await call('scene.select',{ids:[gap,p]});
    await history('clear');
    const before=await read();
    const group=wrap?(await call('scene.group',{ids:[a,b]})).hash:target;
    if(!wrap)await call('scene.ungroup',{ids:multi?[other,empty,target]:[target]});
    const after=await read();
    assert.deepEqual(after.rows.map(r=>r[0]),wrap?[group,b,leaf,gap,a,p]:multi?[leaf,gap,c,b,a,p]:
      a?[leaf,gap,b,a,p]:[leaf,gap,p],kind+' flat order');
    if(kind==='promote'){
      // B was immediately before Leaf. Its original insertion point must
      // survive or the whole exchange must wait until the anchor is back.
      const leafId=await page.evaluate(hash=>frameNodeByHash(hash).id,leaf);
      const replace=hash=>page.evaluate(([id,hash])=>{
        const row=node(id),old=row.nativeHash;
        row.nativeHash=hash??FrameHash.newId();
        return old;
      },[leafId,hash]);
      const old=await replace(null);
      const readFault=async()=>[await history('status'),await page.evaluate(()=>({
        rows:nodes.map(n=>[n.id,n.nativeHash,n.parent]),selected:[...selected],focusId,poses:frameEngine.poseSnapshot()
      }))];
      const prior=await readFault();
      for(let i=0;i<2;i++){
        const code=await page.evaluate(()=>frameAI.call('edit.history',{action:'undo'}).then(()=>null,e=>e.code));
        assert.equal(code,'HISTORY_CONFLICT');
        assert.deepEqual(await readFault(),prior);
      }
      await replace(old);
    }
    for(const action of ['undo','redo','undo','redo']){
      const folded=action==='undo';
      await page.evaluate(([hash,fold])=>{
        const row=window.neighbor=frameNodeByHash(hash);
        if(row.folded!==fold)toggleFold(row);
      },[gap,folded]);
      assert.equal((await history(action)).changed,true);
      assert.deepEqual(await read(),folded?before:after,kind+' '+action+' order, links, frames and selection');
      assert.deepEqual(await page.evaluate(hash=>{
        const n=frameNodeByHash(hash);
        return [n===window.neighbor,n.folded];
      },gap),[true,folded],kind+' '+action+' replaced the neighboring row');
      const status=await history('status');
      assert.deepEqual([status.undoDepth,status.redoDepth],folded?[0,1]:[1,0]);
      states++;
    }
  }
  await page.evaluate(()=>{delete window.neighbor;});
  console.log('PASS PWA',states,'wrap, promotion, empty and multi-group replay with a live neighboring branch');
  return states;
}

export async function groupHistoryBytes(host,call){
  const history=action=>call('edit.history',{action});
  const create=name=>call('scene.create',{type:'group',name});
  const rows=[];
  for(const extra of [0,32]){
    await call('scene.new');
    const a=await create('A'),b=await create('B');
    for(let i=0;i<extra;i++)await create('Unrelated '+i);
    const measure=async (operation,edit,removed)=>{
      await call('scene.select',{ids:[]});
      await history('clear');
      const result=await edit(),bytes=[];
      for(const action of [null,'undo','redo']){
        if(action)assert.equal((await history(action)).changed,true);
        const h=await history('status');
        assert.deepEqual([h.undoDepth,h.redoDepth],action==='undo'?[0,1]:[1,0]);
        assert.ok(h.historyBytes>0);
        bytes.push(h.historyBytes);
      }
      const handleBytes=host==='PWA'?(removed??result).id.length:0;
      if(extra){
        const prior=rows.find(r=>r.operation===operation);
        // The record restoring the group carries its local UI handle.
        const delta=handleBytes-prior.handleBytes;
        assert.deepEqual(bytes,prior.bytes.map((value,i)=>value+((i===1)!==!!removed?delta:0)),
          host+' '+operation+' history grew with unrelated rows');
      }
      rows.push({extra,operation,bytes,handleBytes});
      return result;
    };
    await measure('create',()=>create('Life'));
    await history('undo');
    const wrap=await measure('group',()=>call('scene.group',{ids:[a.hash,b.hash]}));
    await measure('ungroup',()=>call('scene.ungroup',{ids:[wrap.hash]}),wrap);
    assert.deepEqual((await call('scene.inspect')).objects.slice(-2).map(o=>o.hash),[b.hash,a.hash]);
  }
  console.log('PASS',host,'group edit, Undo and Redo bytes with zero or 32 unrelated rows',rows);
  return rows;
}

// A lifetime record must consume the exact owned row, or insert into an
// empty GUID with the original parent still present. Use an isolated page
// to inject out-of-journal changes without publishing them to the renderer.
export async function lifetimeAdmission(page){
  const call=(tool,args={})=>page.evaluate(([name,a])=>frameAI.call(name,a),[tool,args]);
  const history=action=>call('edit.history',{action});
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const read=async()=>[await history('status'),await page.evaluate(()=>({
    links:nodes.map(n=>[n.id,n.nativeHash,n.parent,n.name]),primary:focusId,selection:[...selected],
    poses:frameEngine.poseSnapshot()
  }))];
  let count=0;
  for(const kind of ['create','wrap','promote','empty','multi','mixed','metadata','copy','copyMove'])for(const action of ['undo','redo']){
    const compoundCopy=kind==='copyMove',mixed=kind==='mixed'||kind==='metadata'||compoundCopy;
    const creating=mixed||kind==='create'||kind==='wrap'||kind==='copy',insert=creating===(action==='redo');
    const faults=insert?['collision','missing parent']:['missing owner','changed parent'];
    if(compoundCopy&&!insert)faults.push('foreign child');
    for(const fault of faults){
      const label=[kind,action,fault].join(' ');
      await call('scene.new');
      const p=await create('P'),gap=await create('Gap'),other=await create('Other');
      let owner=creating?null:await create('Life',p),source;
      if(kind==='copy'||compoundCopy){
        source=(await call('scene.create',{type:'target',name:'Copy',parent:p})).hash;
        await create('Within',source);
      }
      const makeChild=['wrap','promote','multi'].includes(kind);
      const a=makeChild?await create('A',owner??p):null;
      const b=kind==='wrap'?await create('B',p):null;
      const second=kind==='multi'?await create('Second',p):null;
      await call('scene.select',{ids:[other]});
      await history('clear');
      if(mixed){
        const commands=[compoundCopy?{name:'scene.duplicate',args:{ids:[source]}}:
          {name:'scene.create',args:{type:'group',name:'Life',parent:p}},
          {name:'transform.set',args:{ids:[other],coordinates:'world',channel:'position',axis:0,value:42.25}}];
        if(kind==='metadata')commands.splice(1,0,{name:'scene.update',args:{id:other,name:'Renamed'}});
        if(action==='redo')commands.reverse();
        const batch=await call('api.batch',{atomic:true,commands});
        assert.equal(batch.ok,true);
        owner=compoundCopy?batch.results.find(r=>r.name==='scene.duplicate').result.objects[0].hash:
          batch.results.find(r=>r.name==='scene.create').result.hash;
      }else if(kind==='copy'){
        await call('scene.duplicate',{ids:[source]});
        owner=(await call('scene.inspect')).selection.primary;
        assert.ok(owner&&owner!==source);
      }else if(kind==='create')owner=await create('Life',p);
      else if(kind==='wrap')owner=(await call('scene.group',{ids:[a,b]})).hash;
      else await call('scene.ungroup',{ids:second?[second,owner]:[owner]});
      if(action==='redo')assert.equal((await history('undo')).changed,true);
      await call('scene.select',{ids:[other]});
      const mutate=prior=>page.evaluate(({owner,p,gap,fault,prior})=>{
        const n=prior?node(prior.id):frameNodeByHash(fault==='collision'||fault==='foreign child'?gap:fault==='missing parent'?p:owner);
        const old={id:n.id,hash:n.nativeHash,parent:n.parent};
        if(prior){n.nativeHash=prior.hash;n.parent=prior.parent;}
        else if(fault==='foreign child')n.parent=frameNodeByHash(owner).id;
        else if(fault==='changed parent')n.parent=frameNodeByHash(gap).id;
        else n.nativeHash=fault==='collision'?owner:FrameHash.newId();
        return old;
      },{owner,p,gap,fault,prior});
      const saved=await mutate(),before=await read();
      const stamp=()=>page.evaluate(()=>[FrameAuthorData.epoch,FrameAuthorData.fileRevision]);
      const initial=await stamp();
      for(let i=0;i<2;i++){
        const code=await page.evaluate(async action=>{
          try{return (await frameAI.call('edit.history',{action})).changed;}catch(error){return error.code;}
        },action);
        assert.equal(code,'HISTORY_CONFLICT',label);
        assert.deepEqual(await read(),before,label+' no partial transfer');
        assert.deepEqual(await stamp(),initial,label+' admission preserved the document stamp');
      }
      await mutate(saved);
      assert.equal((await history(action)).changed,true,label+' repaired retry');
      const {objects}=await call('scene.inspect');
      assert.equal(objects.some(o=>o.hash===owner),insert,label);
      if(insert)assert.equal(objects.find(o=>o.hash===owner).parent,p,label);
      if(a)assert.equal(objects.find(o=>o.hash===a).parent,insert?owner:p,label);
      if(second)assert.equal(objects.some(o=>o.hash===second),insert,label);
      if(mixed)assert.equal(objects.find(o=>o.hash===other).worldMatrix[12],action==='redo'?42.25:0,label);
      if(kind==='metadata')assert.equal(objects.find(o=>o.hash===other).name,action==='redo'?'Renamed':'Other',label);
      const h=await history('status');
      assert.deepEqual([h.undoDepth,h.redoDepth],action==='undo'?[0,1]:[1,0],label);
      count++;
    }
  }
  console.log('PASS PWA',count,'group and copy lifetime conflicts, atomic rejection and repaired replay');
  return count;
}

// Simulate a changed UI handle and then a recycled one. A history record
// must still find the original GUID or reject before transferring a step.
export async function selectionAdmission(page){
  const call=(tool,args={})=>page.evaluate(([name,a])=>frameAI.call(name,a),[tool,args]);
  const history=action=>call('edit.history',{action});
  const create=async name=>(await call('scene.create',{type:'group',name})).hash;
  let checks=0;
  for(const recycled of [false,true])for(const batch of [false,true])for(const action of ['undo','redo']){
    await call('scene.new');
    const a=await create('A'),b=await create('B'),c=await create('C'),gap=await create('Gap');
    const select=ids=>call('scene.select',{ids});
    const update=(id,parent)=>({name:'scene.update',args:{id,parent}});
    await select([gap,a]);
    await history('clear');
    if(batch){
      // In replay order the valid position step precedes the stale
      // selection. Only the parent operation owns a UI journal entry.
      const commands=[update(a,b),{name:'transform.set',args:{ids:[c],coordinates:'world',channel:'position',axis:0,value:42.25}}];
      if(action==='redo')commands.reverse();
      assert.equal((await call('api.batch',{atomic:true,commands})).ok,true);
    }else await call('scene.update',{id:a,parent:b});
    if(action==='redo'){
      await select([gap,a]);
      await history('undo');
    }
    await select([c]);
    const change=(field,value)=>page.evaluate(([field,value])=>{
      const n=nodes.find(n=>n.name==='Gap');
      const old=n[field];
      n[field]=value??(field==='id'?'new-gap-handle':FrameHash.newId());
      return old;
    },[field,value]);
    const field=recycled?'nativeHash':'id';
    const prior=await change(field);
    if(recycled){
      const read=async()=>[await history('status'),await page.evaluate(()=>({
        links:nodes.map(n=>[n.id,n.nativeHash,n.parent]),primary:focusId,selection:[...selected],
        poses:frameEngine.poseSnapshot()
      }))];
      const before=await read();
      for(let i=0;i<2;i++){
        const code=await page.evaluate(async action=>{
          try{return (await frameAI.call('edit.history',{action})).changed;}catch(error){return error.code;}
        },action);
        assert.equal(code,'HISTORY_CONFLICT','recycled handle '+action);
        assert.deepEqual(await read(),before,'no selection or stack transfer on conflict');
      }
      await change(field,prior);
    }
    assert.equal((await history(action)).changed,true);
    const s=await call('scene.inspect');
    assert.deepEqual(s.selection.objects,[gap,a]);
    assert.equal(s.selection.primary,gap);
    assert.deepEqual(s.selection.nativeObjects,[gap,a]);
    const parent=h=>s.objects.find(o=>o.hash===h).parent;
    assert.deepEqual([parent(a),parent(b)],action==='undo'?[null,null]:[b,null]);
    assert.equal(s.objects.find(o=>o.hash===c).worldMatrix[12],batch&&action==='redo'?42.25:0);
    assert.equal((await history(action==='undo'?'redo':'undo')).changed,true);
    assert.deepEqual((await call('scene.inspect')).selection.objects,[c]);
    checks++;
  }
  console.log('PASS PWA',checks,'selection GUID, recycled handle, atomic rejection and live exchange cases');
  return checks;
}

// Submit five requests without awaiting any single call. Window shortcuts
// and API requests must observe the same chronological order.
export async function historyFifo(page){
  const states=await page.evaluate(async () => {
    await frameAI.call('scene.new');
    const create=name=>frameAI.call('scene.create',{type:'group',name});
    const inspect=()=>frameAI.call('scene.inspect');
    const a=await create('A');
    const [b,,before,,after]=await Promise.all([
      create('B'),frameEngine.undoEdit(),inspect(),frameEngine.redoEdit(),inspect()
    ]);
    const names=new Map([[a.hash,'A'],[b.hash,'B']]);
    const state=({objects,selection})=>[objects.map(o=>names.get(o.hash)),names.get(selection.primary)];
    return [state(before),state(after)];
  });
  assert.deepEqual(states,[[['A'],'A'],[['B','A'],'B']]);
  console.log('PASS browser API and window history in one FIFO, intermediate focus and restored ID');
  return states;
}

// Compare world positions as well as authored locals. A rounded world frame
// can hide a displaced child until the common parent returns to the origin.
export async function hierarchyPrecision(host,call){
  let checks=0;
  for(const ungroup of [false,true])for(const far of [0,2**54]){
    const names=new Map(),x=42.25;
    const hash=name=>name==null?null:names.get(name);
    const create=async(name,parent)=>names.set(name,(await call('scene.create',{
      type:'group',name,...parent&&{parent:hash(parent)}
    })).hash);
    const position=(name,value)=>call('transform.set',{ids:[hash(name)],coordinates:'world',channel:'position',axis:0,value});
    const history=action=>call('edit.history',{action});
    const result=ungroup?'A':'Group';
    const check=async(phase,changed,p,focus)=>{
      const step=[host,ungroup?'ungroup':'group',far,phase].join(' ');
      const state=await call('scene.inspect');
      const root=['P',null,p],b=['B','P',x,p+x];
      const rows=ungroup
        ?changed?[['A','P',.25,p+.25],root]:[b,['A','B',-42,p+.25],root]
        :changed?[['Group','P',x,p+x],['B','Group',0,p+x],['A','Group',-42,p+.25],root]
          :[b,['A','P',.25,p+.25],root];
      assertDocument(host,step,state,rows,[focus],hash);
      assert.equal(state.selection.primary,hash(focus),step+' primary');
      checks++;
    };
    await call('scene.new');
    await create('P');
    await create('A','P');
    await create('B','P');
    await position('A',.25);
    await position('B',x);
    if(far)await position('P',far);
    if(ungroup)await call('scene.update',{id:hash('A'),parent:hash('B')});
    await call('scene.select',{ids:[hash('P')]});
    await check('before',false,far,'P');
    if(ungroup)await call('scene.ungroup',{ids:[hash('B')]});
    else names.set('Group',(await call('scene.group',{ids:[hash('A'),hash('B')]})).hash);
    await check('edit',true,far,result);
    await history('undo');
    await check('Undo',false,far,'P');
    await history('redo');
    await check('Redo',true,far,result);
    if(!far)continue;
    await position('P',0);
    await check('return to origin',true,0,'P');
    await history('undo');
    await check('Undo return',true,far,'P');
    await history('undo');
    await check('Undo hierarchy again',false,far,'P');
    await history('redo');
    await check('Redo hierarchy again',true,far,'P');
    await history('redo');
    await check('Redo return',true,0,'P');
  }
  // This translation is representable, but smaller than the tolerance used
  // for comparing display poses. It must survive publication and replay.
  await call('scene.new');
  const ids=new Map(),offset=2**-42,x=1+offset,hash=n=>n==null?null:ids.get(n);
  for(const name of ['A','B']){
    const {hash:id}=await call('scene.create',{type:'group',name});
    ids.set(name,id);
    await call('transform.set',{ids:[id],coordinates:'world',channel:'position',axis:0,value:name==='A'?1:x});
  }
  const tiny=async(step,wrapped,selected)=>{
    const state=await call('scene.inspect');
    const a=state.objects.find(o=>o.hash===hash('A'));
    const local=wrapped?-offset:1;
    assert.equal(a.matrix[9],local,step+' local A');
    const rows=wrapped?[['Group',null,x],['B','Group',0,x],['A','Group',a.matrix[9],1]]:
      [['B',null,x],['A',null,1]];
    assertDocument(host,step,state,rows,selected,hash);
    assert.equal(state.selection.primary,hash(selected[0]),step+' primary');
    checks++;
  };
  await tiny('small difference',false,['B']);
  const group=await call('scene.group',{ids:[hash('A'),hash('B')]});
  ids.set('Group',group.hash);
  await tiny('retain small local',true,['Group']);
  await call('edit.history',{action:'undo'});
  await tiny('Undo small local',false,['B']);
  await call('edit.history',{action:'redo'});
  await tiny('Redo small local',true,['Group']);
  await call('scene.ungroup',{});
  await tiny('promote small local',false,['B','A']);
  console.log('PASS',host,checks,'hierarchy precision states, local position and return to origin');
  return checks;
}

// A false edit drops pending Redo, and a missed edit incorrectly preserves it.
// Check both branches against the authored coordinates at every transition.
export async function positionRedo(host,call){
  const first=-1.9600000000000002,second=-1.9600000000000004,tiny=2**-42;
  const bits=x=>new BigUint64Array(new Float64Array([x]).buffer)[0];
  assert.equal(bits(first)+1n,bits(second));
  assert.equal(first/1000,second/1000);
  assert.equal(-2.39-(-.43),first);
  let checks=0;
  async function run(x,next,route,y){
    const label=[host,route,x,next??'skip'].join(' ');
    const ids=new Map(),hash=n=>n==null?null:ids.get(n);
    const create=async name=>ids.set(name,(await call('scene.create',{type:'group',name})).hash);
    const set=async(name,value)=>{
      const result=await call('transform.set',{ids:[hash(name)],coordinates:'world',channel:'position',axis:0,value});
      assert.deepEqual(result.position,[value,0,0],label+' position reply');
    };
    const history=action=>call('edit.history',{action});
    const check=async(step,rows,selected,undo,redo=0)=>{
      const state=await call('scene.inspect'),status=await history('status');
      assertDocument(label,step,state,rows,selected,hash);
      assert.equal(state.selection.primary,hash(selected[0]),label+' '+step+' focus');
      assert.deepEqual([status.undoDepth,status.redoDepth],[undo,redo],label+' '+step);
      checks++;
    };
    await call('scene.new');
    await check('empty',[],[],0);
    await create('A');
    await check('create A',[['A']],['A'],1);
    const wrap=route==='wrap',single=route==='single',depth=single?2:6;
    const a=value=>['A',null,value],b=['B',null,y];
    const roots=value=>wrap?[b,a(value)]:[a(value)];
    if(!single){
      await create('B');
      await check('create B',[['B'],['A']],['B'],2);
    }
    await set('A',x);
    await check('place A',single?[a(x)]:[['B'],a(x)],['A'],single?2:3);
    if(!single){
      await set('B',y);
      await check('place B',[b,a(x)],['B'],4);
      const parent=wrap?'Group':'B';
      if(wrap)ids.set(parent,(await call('scene.group',{ids:[hash('A'),hash('B')]})).hash);
      else await call('scene.update',{id:hash('A'),parent:hash('B')});
      const rows=wrap?[[parent,null,y],['B',parent,0,y]]:[b];
      await check('adopt',[...rows,['A',parent,x-y,x]],[parent],5);
      await call('scene.ungroup',{ids:[hash(parent)]});
      await check('promote',roots(x),wrap?['B','A']:['A'],6);
    }
    await set('A',12);
    await check('move',roots(12),['A'],depth+1);
    assert.equal((await history('undo')).changed,true,label);
    await check('Undo',roots(x),['A'],depth,1);
    const retain=next==null||next===x;
    if(next!=null){
      await set('A',next);
      await check('re-enter',roots(next),['A'],depth+Number(!retain),Number(retain));
    }
    assert.equal((await history('redo')).changed,retain,label+' Redo');
    await check('Redo',roots(retain?12:next),['A'],depth+1);
  }
  for(const [x,y] of [[.25,42.25],[-13.5,42.25],[-2.39,-.43]])
    for(const route of ['assign','wrap'])for(const next of [null,x,x+tiny])await run(x,next,route,y);
  for(const [x,next] of [[first,first],[second,second],[first,second],[second,first],[first,first+tiny]])
    await run(x,next,'single');
  console.log('PASS',host,checks,'exact position and Redo states after assignment, wrap and adjacent inputs');
  return checks;
}
