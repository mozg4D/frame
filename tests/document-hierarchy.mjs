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
  // The result schemas still differ. Check both lists without adapting a
  // command result into the other editor's representation.
  assert.deepEqual(selection.objects??selection.ids,ordered.map(hash));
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
