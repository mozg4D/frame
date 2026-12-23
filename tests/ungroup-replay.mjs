import assert from 'node:assert/strict';

// Explicit ids must not temporarily become the selection saved for Undo.
export async function explicitUngroup(call) {
  await call('scene.new');
  const create=async (name,parent)=> (await call('scene.create',{type:'group',name,...(parent?{parent}:{})})).hash;
  const group=await create('Parent'), a=await create('A',group), b=await create('B',group);
  await call('transform.set',{ids:[group],channel:'position',axis:0,value:42.25,coordinates:'world'});
  const other=await create('Unrelated');
  await call('scene.select',{ids:[other]});
  const snapshot=async()=>{
    const {objects,selection}=await call('scene.inspect');
    if(selection.nativeObjects)assert.deepEqual(selection.nativeObjects,selection.objects,'Viewport and Browser agree after ungroup');
    return {objects:objects.map(({hash,parent,worldMatrix})=>({hash,parent,worldMatrix})),selected:selection.objects};
  };
  const before=await snapshot();
  const kids=before.objects.filter(o=>o.parent===group);
  assert.deepEqual(kids.map(o=>o.hash).sort(),[a,b].sort());
  assert.deepEqual(before.selected,[other]);
  assert.ok(kids.every(o=>Math.abs(o.worldMatrix[12]-42.25)<1e-8));
  await call('scene.ungroup',{ids:[group]});
  const after=await snapshot();
  assert.deepEqual(after.objects.map(o=>o.hash).sort(),[other,a,b].sort());
  const lifted=after.objects.filter(o=>o.hash!==other);
  assert.ok(lifted.every(o=>!o.parent));
  assert.deepEqual(lifted.map(o=>o.hash),kids.map(o=>o.hash));
  assert.deepEqual(after.objects.map(o=>o.hash),before.objects.filter(o=>!o.parent)
    .flatMap(o=>o.hash===group?kids.map(k=>k.hash):[o.hash]),'Children replace the exact parent row');
  assert.deepEqual(after.selected,kids.map(o=>o.hash));
  for(const [i,o] of lifted.entries()) {
    assert.equal(o.worldMatrix.length,16);
    o.worldMatrix.forEach((v,j)=>assert.ok(Math.abs(v-kids[i].worldMatrix[j])<1e-8));
  }
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await snapshot(),before);
  for(const ids of [[],[group,'ffffffffffffffffffffffffffffffff']]){
    await assert.rejects(()=>call('scene.ungroup',{ids}));
    assert.deepEqual(await snapshot(),before,'Reject before writing and preserve Redo');
  }
  await call('edit.history',{action:'redo'});
  assert.deepEqual(await snapshot(),after);
  await call('scene.ungroup',{ids:[other]});
  assert.deepEqual((await snapshot()).selected,[],'Removing an empty group clears the selection');
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await snapshot(),after);

  // A missing local matrix means identity. After Undo the next snapshot
  // must not reuse a child world matrix from the dissolved hierarchy.
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await snapshot(),before);
  await call('scene.select',{ids:[group]});
  const selectedParent=await snapshot();
  for(let i=0;i<3;i++){
    await call('scene.ungroup');
    assert.deepEqual(await snapshot(),after);
    await call('edit.history',{action:'undo'});
    assert.deepEqual(await snapshot(),selectedParent,'Repeated ungroup must not accumulate the parent transform');
  }
  await call('edit.history',{action:'redo'});
  assert.deepEqual(await snapshot(),after);

  const outer=await create('Outer'),inner=await create('Inner',outer),leaf=await create('Leaf',inner);
  const nonGroup=(await call('scene.create',{type:'cube',name:'Solid'})).hash;
  await call('scene.select',{ids:[other]});
  const nested=await snapshot();
  await assert.rejects(()=>call('scene.ungroup',{ids:[outer,nonGroup]}));
  assert.deepEqual(await snapshot(),nested);
  await call('scene.ungroup',{ids:[inner,outer,inner]});
  const promoted=await snapshot();
  assert.deepEqual(promoted.selected,[inner]);
  assert.ok(promoted.objects.some(o=>o.hash===inner&&!o.parent));
  assert.equal(promoted.objects.find(o=>o.hash===leaf).parent,inner);
  await call('scene.ungroup');
  assert.deepEqual((await snapshot()).selected,[leaf]);
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await snapshot(),promoted);
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await snapshot(),nested);
  return {accepted:true,children:kids.length,x:42.25,undo:true,redo:true,
    rejection:true,empty:true,nested:true,implicit:true,repeatedUndo:3};
}

export async function atomicUngroup(call) {
  // Two child splices and one publication. Failure after the first write
  // must leave the original scene and the previously published Redo intact.
  await call('scene.new');
  const create = async (name,parent)=>(await call('scene.create',{type:'group',name,...(parent?{parent}:{})})).hash;
  const a = await create('A'), x = (await call('scene.create',{type:'cube',name:'X',parent:a})).hash;
  const b = await create('B'), y = await create('Y',b);
  await call('scene.select',{ids:[a]});
  async function snapshot() {
    const {objects,selection} = await call('scene.inspect');
    if (selection.nativeObjects) assert.deepEqual(selection.nativeObjects,selection.objects);
    return {objects:objects.map(({hash,parent,worldMatrix})=>({hash,parent,worldMatrix})),selected:selection.objects};
  }
  const initial = await snapshot();
  const ungroup = id=>({name:'scene.ungroup',args:{ids:[id]}});
  async function batch(commands, rollback=false) {
    const result = await call('api.batch',{commands,atomic:true});
    assert.equal(result.ok,!rollback,JSON.stringify(result));
    assert.equal(result.rolledBack,rollback);
    assert.equal(result.completed,rollback?0:commands.length);
    if (rollback) assert.equal(result.failedIndex,1);
  }
  await batch([ungroup(a),ungroup(b)]);
  const committed = await snapshot();
  assert.deepEqual(committed.objects.map(o=>o.hash).sort(),[x,y].sort());
  assert.ok(committed.objects.every(o=>!o.parent));
  assert.deepEqual(committed.selected,[y]);
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await snapshot(),initial);
  await batch([ungroup(a),ungroup(x)],true);
  assert.deepEqual(await snapshot(),initial);
  await call('edit.history',{action:'redo'});
  assert.deepEqual(await snapshot(),committed);
  await call('edit.history',{action:'undo'});
  assert.deepEqual(await snapshot(),initial);
  return {snapshot,initial,x,b,y};
}
