// B3-U3-DUP-01. Run unchanged with the shared contract suite on each host.
export function duplicateCases({add, call, check, create, history, inspect, rejected}) {
  async function state() {
    const {objects, selection} = await inspect();
    const {undoDepth, redoDepth} = await history('status');
    return {
      rows: objects.map(n => [n.hash, n.name, n.parent || null]),
      selected: selection.objects, primary: selection.primary, undoDepth, redoDepth
    };
  }
  const same = (label, actual, expected) =>
    check(label, JSON.stringify(actual) === JSON.stringify(expected), {actual, expected});

  for (const test of ['other-selection', 'no-selection', 'empty', 'stale']) {
    add('hierarchy/B3-U3-DUP-01/' + test, 'hierarchy', async () => {
      const root = (await create('group', 'Source')).hash;
      const child = (await create('group', 'Child', {parent: root})).hash;
      const focus = (await create('group', 'Focus')).hash;
      const prior = test === 'no-selection' ? [] : [focus];
      await call('scene.select', {ids: prior});
      const before = await state();
      same('initial selection', [before.selected, before.primary], [prior, prior[0] ?? null]);

      // For refusal cases, arm Redo on the selected owner independently of explicit-target Undo.
      const nested = test === 'other-selection' || test === 'no-selection';
      await call('scene.duplicate', {ids: nested ? [child, root] : [focus]});
      const copied = await state(), originals = new Set(before.rows.map(r => r[0]));
      const added = copied.rows.filter(([hash]) => !originals.has(hash));
      const copy = added.find(row => row[2] === null && row[1] === (nested ? 'Source' : 'Focus'))?.[0];
      check('one distinct copy of the requested hierarchy', !!copy && added.length === (nested ? 2 : 1)
        && (!nested || added.some(row => row[2] === copy && row[1] === 'Child')), added);
      same('one new step selects only the copied root',
        [copied.selected, copied.primary, copied.undoDepth, copied.redoDepth],
        [[copy], copy, before.undoDepth + 1, 0]);
      await history('undo');
      const undone = await state();
      same('Undo restores prior selection, order and hierarchy', undone, {...before, redoDepth: 1});

      if (!nested) {
        await rejected('scene.duplicate', {ids: test === 'empty' ? [] : [root, copy]});
        same('refusal preserves selection, order and history', await state(), undone);
      }
      await history('redo');
      same('Redo restores exact copy and selection', await state(), copied);
    });
  }
}

// HASH row order, installation order and the caller's focus are independent.
export async function duplicateOrder(web,desktop) {
  const {default:assert}=await import('node:assert/strict');
  const {guid,history,save,checkDocument}=await import('./document-author-checks.mjs');
  const {authorFile}=await import('./document-author-fixtures.mjs');
  const {H}=await import('./hash-codec-fixture.mjs');
  const [g,a,b,c,d,e,s]=[10,11,12,13,14,15,16].map(guid);
  const rows=[[c,'C',a],[b,'B',g],[e,'E',b],[d,'D',a],[a,'A',g],[g,'G',null],[s,'Witness',null]];
  const input=await authorFile({groups:rows.map(([hash,name,parent])=>({hash,name,parent}))});
  const existing=new Set(rows.map(r=>r[0])), results=[];
  for(const [host,call,reopen] of [['PWA',web,desktop],['EXE',desktop,web]]){
    for(const [ids,keys,roots,focus] of [
      [[c,a,b],'CBEDA','BA','A'],[[a],'CDA','A','A'],
      [[a,c,b,b],'CBEDA','BA','A'],[[b,a],'CBEDA','BA','B']
    ]){
      const label=host+' duplicate '+ids.map(i=>rows.find(r=>r[0]===i)[1]).join(' ');
      await call('scene.open',input);
      await call('scene.select',{ids:[s,g]});
      const before={rows,selected:[g,s],primary:s,depth:[0,0]};
      await checkDocument(call,before,label+' before');
      const reply=await call('scene.duplicate',{ids});
      const {objects}=await call('scene.inspect');
      const copies=objects.filter(o=>!existing.has(o.hash)), mapped=new Map(copies.map(o=>[o.name,o.hash]));
      assert.equal(copies.length,keys.length,label);
      assert.equal(new Set(mapped.values()).size,keys.length,label);
      const key=name=>mapped.get(name), parent={C:key('A'),D:key('A'),E:key('B'),A:g,B:g};
      const after={rows:[...Array.from(keys,name=>[key(name),name,parent[name]]),...rows],
        selected:Array.from(roots,key),primary:key(focus),depth:[1,0]};
      assert.deepEqual(reply.objects.map(o=>o.hash),after.selected,label+' ordered result');
      assert.deepEqual(reply.objects.map(o=>o.name),[...roots],label+' root names');
      await checkDocument(call,after,label+' created');
      await call('scene.select',{ids:[s]});
      await history(call,'undo');
      await checkDocument(call,{...before,depth:[0,1]},label+' Undo');
      await call('scene.select',{ids:[g]});
      await history(call,'redo');
      await checkDocument(call,after,label+' Redo');
      const file=await save(call), blob=new Blob([Buffer.from(file.base64,'base64')]);
      const index=await H.index(blob);
      assert.deepEqual(await H.read(blob,index.get(H.K.all)),after.rows.map(r=>r[0]),label+' HASH order');
      await reopen('scene.open',file);
      const decoded=await reopen('scene.inspect');
      assert.deepEqual(decoded.objects.map(o=>[o.hash,o.name,o.parent]),after.rows,label+' opposite host');
      results.push(label);
    }
    await duplicateTransactions(host,call);
    const costs=[];
    for(const extra of [0,512]){
      const groups=rows.map(([hash,name,parent])=>({hash,name,parent}));
      for(let i=0;i<extra;i++)groups.push({hash:guid(8000+i),name:'Unrelated'});
      await call('scene.open',await authorFile({groups}));
      await call('scene.select',{ids:[s,g]});
      await call('scene.duplicate',{ids:[a]});
      const retained=[];
      for(const action of ['status','undo','redo']){
        if(action!=='status')assert.equal((await history(call,action)).changed,true);
        const {undoDepth,redoDepth,historyBytes}=await history(call,'status');
        assert.deepEqual([undoDepth,redoDepth],action==='undo'?[0,1]:[1,0]);
        assert.ok(historyBytes>0);
        retained.push(historyBytes);
      }
      costs.push(retained);
    }
    assert.deepEqual(costs[1],costs[0],host+' Duplicate history grew with unrelated groups');
    console.log('PASS',host,'Duplicate, Undo and Redo history bytes at 7 and 519 rows',costs);
    await call('scene.new');
  }
  await web('scene.new');
  return results;
}

// A copied GUID may be absent at admission and present at a later step.
// Both hosts must bind exactly the same ordered reply before replay starts.
export async function duplicateTransactions(host,call){
  const {default:assert}=await import('node:assert/strict');
  const {guid,history}=await import('./document-author-checks.mjs');
  const {authorFile}=await import('./document-author-fixtures.mjs');
  const [a,b,c]=[21,22,23].map(guid);
  const input=await authorFile({groups:[{hash:c,name:'Child',parent:a},{hash:a,name:'Source'},{hash:b,name:'Witness'}]});
  const copy={name:'scene.duplicate',args:{ids:[c,a,a]},as:'copy'};
  const id={$ref:'copy.objects.0.hash'};
  const move=ids=>({name:'transform.set',args:{...ids&&{ids},channel:'position',coordinates:'world',axis:0,value:42.25}});
  const steps={
    selected:move(),ref:move([id]),
    intoCopy:{name:'scene.update',args:{id:b,parent:id}},
    underParent:{name:'scene.update',args:{id,parent:b}},
    createChild:{name:'scene.create',args:{type:'group',name:'Born',parent:id}},
    groupCopy:{name:'scene.group',args:{ids:[id,b]}},
    reference:{name:'scene.create',args:{type:'instance',params:{object:id}}},
    repeat:{name:'scene.duplicate',args:{ids:[id]}}
  };
  const state=async()=>{
    const {objects,selection}=await call('scene.inspect');
    const {undoDepth,redoDepth}=await history(call,'status');
    return {rows:objects.map(o=>[o.hash,o.name,o.parent,o.matrix,o.params?.object]),
      selected:selection.objects,primary:selection.primary,depth:[undoDepth,redoDepth]};
  };
  for(const [name,step] of Object.entries(steps)){
    const label=host+' atomic Duplicate '+name;
    await call('scene.open',input);
    await call('scene.select',{ids:[b]});
    const initial=await state();
    const receipt=await call('api.batch',{atomic:true,commands:[copy,step]});
    assert.equal(receipt.ok,true,label);
    const result=receipt.results[0].result;
    assert.ok(Array.isArray(result.objects),label+' returned objects');
    assert.deepEqual(result.objects.map(o=>o.name),['Source'],label+' root');
    const hash=result.objects[0].hash,applied=await state();
    const parent=h=>applied.rows.find(r=>r[0]===h)?.[2];
    assert.ok(hash&&![a,b,c].includes(hash)&&applied.rows.some(r=>r[1]==='Child'&&r[2]===hash),label+' new branch');
    if(name==='selected'||name==='ref')assert.equal(applied.rows.find(r=>r[0]===hash)[3][9],42.25,label);
    if(name==='intoCopy')assert.equal(parent(b),hash,label);
    if(name==='underParent')assert.equal(parent(hash),b,label);
    if(name==='createChild')assert.equal(parent(receipt.results[1].result.hash),hash,label);
    if(name==='groupCopy')assert.ok(parent(hash)&&parent(hash)===parent(b),label);
    if(name==='reference')assert.ok(applied.rows.some(r=>r[4]===hash),label);
    if(name==='repeat')assert.equal(applied.rows.length,7,label);
    assert.deepEqual(applied.depth,[1,0],label);
    for(let i=0;i<2;i++){
      assert.equal((await history(call,'undo')).changed,true,label);
      assert.deepEqual(await state(),{...initial,depth:[0,1]},label+' Undo');
      assert.equal((await history(call,'redo')).changed,true,label);
      assert.deepEqual(await state(),applied,label+' Redo');
    }
  }
  await call('scene.open',input);
  await call('scene.select',{ids:[b]});
  await call('transform.set',move([b]).args);
  await history(call,'undo');
  const prior=await state();
  const missing={name:'scene.update',args:{id:'f'.repeat(32),name:'Missing'}};
  const rejected=await call('api.batch',{atomic:true,commands:[copy,steps.ref,missing]});
  assert.deepEqual([rejected.ok,rejected.failedIndex,rejected.rolledBack],[false,2,true],host+' Duplicate rollback');
  assert.deepEqual(await state(),prior,host+' rollback kept Redo');
  assert.equal((await history(call,'redo')).changed,true);
  assert.equal((await state()).rows.find(r=>r[0]===b)[3][9],42.25);
  await call('scene.new');
  console.log('PASS',host,Object.keys(steps).length,'atomic Duplicate references, two replay cycles and rollback');
}
