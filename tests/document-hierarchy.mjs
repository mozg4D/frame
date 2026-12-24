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
