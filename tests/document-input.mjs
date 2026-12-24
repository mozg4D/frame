// Only setup, rejected concurrent writes and observation use the API.
// Every accepted edit below enters the real Browser, field or shortcut.
import assert from 'node:assert/strict';
import {setTimeout as delay} from 'node:timers/promises';
import {launch,ready} from '../tools/browser.mjs';
import {assertDocument} from './document-hierarchy.mjs';
import {isMainModule} from './test-policy.mjs';

export function browserInput(page){
  const row=object=>page.locator('#row-'+object.id+' .ob-name');
  const position=async object=>{
    const {x,y,width,height}=await row(object).boundingBox();
    return [x+width/2,y+height/2];
  };
  return {
    click:(object,modifier)=>row(object).click({modifiers:modifier==='shift'?['Shift']:modifier?['Control']:[]}),
    async number(cancel=false,value=42.25){
      const field=page.locator('#px');
      await field.fill(cancel?'99':String(value));
      await field.press(cancel?'Escape':'Enter');
    },
    async drag(from,to,zone=0){
      const [x,y]=await position(to);
      await page.mouse.move(...await position(from));
      await page.mouse.down();
      await page.mouse.move(x,y+6*zone,{steps:6});
    },
    release:()=>page.mouse.up(),
    key:name=>page.keyboard.press({undo:'Control+z',redo:'Control+y',group:'Alt+g'}[name]),
    async menu(object,name){
      await row(object).click({button:'right'});
      await page.locator('#menu').getByRole('menuitem',{name,exact:true}).click({timeout:3000});
    }
  };
}

export async function documentInput(host,call,input){
  await call('scene.new');
  const objects=new Map();
  for(const name of ['A','Gap','B'])
    objects.set(name,await call('scene.create',{type:'group',name}));
  const a=objects.get('A'),b=objects.get('B'),x=42.25;
  const hash=name=>name==null?null:objects.get(name).hash;
  const base=[['B'],['Gap'],['A']],moved=[['B',null,x],...base.slice(1)];
  const dropped=[moved[0],['A','B',-x,0],['Gap']];
  const grouped=[['Group',null,x],['B','Group',0,x],['Gap'],['A','Group',-x,0]];
  const lifted=[moved[0],['A'],['Gap']];
  let checks=0;
  async function check(label,rows,selection,newGroup=false,primary){
    const start=performance.now();
    for(;;){
      const state=await call('scene.inspect');
      if(newGroup && state.objects[0]?.name==='Group'){
        const group=state.objects[0];
        assert.match(group.hash,/^[0-9a-f]{32}$/);
        objects.set('Group',group);
      }
      try{
        assertDocument(host,label,state,rows,selection,hash);
        if(primary!==undefined)assert.equal(state.selection.primary,hash(primary),host+' focus '+label);
        checks++;
        break;
      }catch(error){
        if(performance.now()-start>3000)throw error;
        await delay(30);
      }
    }
  }
  await check('create',base,['B']);
  const gap=objects.get('Gap');
  await input.click(a);
  await input.click(b);
  await input.number();
  await check('numeric',moved,['B']);
  await input.click(gap);
  await input.key('undo');
  await check('undo numeric',base,['Gap']);
  await input.number(true);
  await input.click(gap);
  await check('Escape numeric',base,['Gap']);
  await input.key('redo');
  await check('redo after Escape',moved,['Gap']);
  await input.click(b,true);
  await check('reverse toggle',moved,['B','Gap'],false,'B');
  await input.click(b,true);
  await check('remove primary',moved,['Gap'],false,'Gap');
  await input.click(gap,true);
  await check('clear last',moved,[],false,null);
  await input.click(b);
  await input.click(gap,true);
  await check('focus second row',moved,['B','Gap'],false,'Gap');
  await input.click(b,true);
  await check('remove other row',moved,['Gap'],false,'Gap');
  await input.click(b);
  await check('reselect B',moved,['B']);
  await input.click(a,'shift');
  await check('range across Gap',moved,['B','Gap','A'],false,'A');
  await input.click(b);
  await check('after range',moved,['B'],false,'B');
  console.log('PASS',host,'numeric X, unrelated selection, Escape and retained Redo');
  await input.drag(a,b);
  try{
    await assert.rejects(call('scene.group',{ids:[b.hash]}),
      error=>error.code==='BUSY'||/BUSY|active editor gesture|active gesture/i.test(error.message));
  }finally{await input.release();}
  await check('drop',dropped,['A'],false,'A');
  await input.click(b);
  await check('change after drop',dropped,['B'],false,'B');
  await input.key('undo');
  await check('undo drop',moved,['A'],false,'A');
  await input.click(gap);
  await check('change after undo',moved,['Gap'],false,'Gap');
  await input.key('redo');
  await check('redo drop',dropped,['B'],false,'B');
  await input.key('undo');
  await check('restore',moved,['Gap'],false,'Gap');
  console.log('PASS',host,'Browser BUSY, drop across Gap, selection, local/world and history');
  for(const menu of [false,true]){
    const label=menu?'Browser menu':'Alt+G';
    await input.click(b);
    await input.click(a,true);
    await check('select '+label,moved,['B','A']);
    if(menu)await input.menu(b,'Group');
    else await input.key('group');
    await check(label,grouped,['Group'],true);
    await input.key('undo');
    await check('undo '+label,moved,['B','A']);
    await input.key('redo');
    await check('redo '+label,grouped,['Group']);
    if(!menu){
      await input.key('undo');
      await check('restore '+label,moved,['B','A']);
    }
  }
  await input.menu(objects.get('Group'),'Ungroup');
  await check('menu ungroup',lifted,['B','A']);
  await input.click(b);
  await check('change after ungroup',lifted,['B'],false,'B');
  await input.key('undo');
  await check('undo ungroup',grouped,['Group'],false,'Group');
  await input.key('redo');
  await check('redo ungroup',lifted,['B'],false,'B');
  console.log('PASS',host,checks,'input states including Alt+G, Group and Ungroup menus');
  return checks;
}

// A Ctrl-click makes A primary while the first selected root is a different
// row. A successful move focuses the first root. A no-op keeps the live
// primary, including when another drop can still be redone.
export async function multiRowDrop(host,call,input){
  const x=42.25,base=[['B',null,x],['Gap'],['A']];
  let checks=0;
  for(const zone of [-1,0,1]){
    await call('scene.new');
    const obj={};
    for(const name of ['A','Gap','B'])obj[name]=await call('scene.create',{type:'group',name});
    const hash=name=>name==null?null:obj[name].hash;
    const first=zone===1?'B':'Gap',target=zone===1?'Gap':'B',selection=[first,'A'];
    const moved=zone<0?[base[1],base[2],base[0]]:zone>0?[base[1],base[0],base[2]]:
      [base[0],['Gap','B',-x,0],['A','B',-x,0]];
    const check=async(step,rows,primary,undo,redo)=>{
      const start=performance.now(),label=host+' multi-row '+zone+' '+step;
      for(;;){
        const s=await call('scene.inspect'),h=await call('edit.history',{action:'status'});
        try{
          assertDocument(host,label,s,rows,selection,hash);
          assert.equal(s.selection.count,2,label+' count');
          assert.equal(s.selection.primary,hash(primary),label+' primary');
          assert.deepEqual([h.undoDepth,h.redoDepth],[undo,redo],label+' history');
          checks++;
          break;
        }catch(e){
          if(performance.now()-start>3000)throw e;
          await delay(30);
        }
      }
    };
    const drop=async z=>{
      await input.drag(obj.A,obj[target],z);
      await input.release(obj[target],z);
    };
    await call('transform.set',{ids:[hash('B')],coordinates:'world',channel:'position',axis:0,value:x});
    await input.click(obj[first]);
    await input.click(obj.A,true);
    await call('edit.history',{action:'clear'});
    await check('start',base,'A',0,0);
    await drop(zone);
    await check('drop',moved,first,1,0);
    await input.key('undo');
    await check('undo',base,'A',0,1);
    if(zone!==1){
      await drop(1);
      await check('unchanged',base,'A',0,1);
    }
    await input.key('redo');
    await check('redo',moved,first,1,0);
    await input.key('undo');
    await check('second undo',base,'A',0,1);
  }
  console.log('PASS',host,checks,'multi-row Browser focus, order, placement and retained Redo states');
  return checks;
}

// The moving branch is interleaved in authored order. Its parent is
// visible at Browser row three on both hosts. Only the pointer performs
// the drop, with platform shortcuts for four subsequent exchanges.
export async function branchDrop(host,call,input,observe=null){
  const history=action=>call('edit.history',{action});
  const rows=[];
  let states=0;
  for(const extra of [0,32])for(const zone of [-1,0]){
    await call('scene.new');
    const create=(name,parent)=>call('scene.create',{type:'group',name,...parent&&{parent:parent.hash}});
    for(let i=0;i<extra;i++)await create('Unrelated '+i);
    const keep=await create('Keep'),leaf=await create('Leaf',keep);
    const a=await create('A'),gap=await create('Gap'),c=await create('C',a),b=await create('B');
    await call('transform.set',{ids:[b.hash],coordinates:'world',channel:'position',axis:0,value:42.25});
    await input.click(a);
    await history('clear');
    const charges=[];
    const check=async (applied,focus,step)=>{
      const start=performance.now(),label=host+' branch '+zone+' '+extra+' '+step;
      for(;;){
        const s=await call('scene.inspect'),h=await history('status');
        try{
          const order=applied?(zone?[c,a,b,gap]:[b,c,a,gap]):[b,c,gap,a];
          assert.deepEqual(s.objects.slice(0,6).map(n=>n.hash),[...order,leaf,keep].map(n=>n.hash),label);
          const byID=new Map(s.objects.map(n=>[n.hash,n]));
          const root=byID.get(a.hash),child=byID.get(c.hash);
          assert.equal(root.parent,applied&&!zone?b.hash:null,label);
          assert.equal(root.matrix[9],applied&&!zone?-42.25:0,label);
          assert.equal(child.parent,a.hash,label);
          assert.deepEqual([root.worldMatrix[12],child.worldMatrix[12],byID.get(b.hash).worldMatrix[12]],[0,0,42.25],label);
          assert.equal(s.objects.length,extra+6,label);
          assert.deepEqual(s.selection.objects,[focus.hash],label);
          assert.equal(s.selection.primary,focus.hash,label);
          assert.deepEqual([h.undoDepth,h.redoDepth],step==='start'?[0,0]:applied?[1,0]:[0,1],label);
          if(step!=='start')charges.push(h.historyBytes);
          states++;
          return;
        }catch(error){
          if(performance.now()-start>3000)throw error;
          await delay(30);
        }
      }
    };
    await check(false,a,'start');
    await input.drag(a,b,zone);
    await input.release(b,zone);
    await check(true,a,'drop');
    await call('scene.select',{ids:[gap.hash]});
    for(const action of ['undo','redo','undo','redo']){
      const back=action==='undo';
      const verify=await observe?.(keep,back);
      await input.key(action);
      await check(!back,back?a:gap,action);
      await verify?.();
    }
    if(extra)assert.deepEqual(charges,rows.find(q=>q.zone===zone).charges,host+' unrelated drop charge');
    rows.push({extra,zone,charges});
  }
  console.log('PASS',host,states,'interleaved branch, parent, position, focus and history',rows);
  return {states,rows};
}

export const liveDropNeighbor=page=>async(keep,folded)=>{
  await page.evaluate(([hash,folded])=>{
    const n=window.savedDropNeighbor=frameNodeByHash(hash);
    if(n.folded!==folded)toggleFold(n);
  },[keep.hash,folded]);
  return async()=>{
    const result=await page.evaluate(hash=>{
      const n=frameNodeByHash(hash);
      const state=[n===window.savedDropNeighbor,n.folded];
      delete window.savedDropNeighbor;
      return state;
    },keep.hash);
    assert.deepEqual(result,[true,folded],'unrelated Browser row changed on replay');
  };
};

// A drop expands its destination. That particular fold change belongs to
// the edit and has to reverse with it. No change to a second row belongs
// to the drop. An order-only record also depends on the original neighbor.
export async function dropAdmission(page){
  const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
  const input=browserInput(page);
  const create=(name,parent)=>call('scene.create',{type:'group',name,...parent&&{parent:parent.hash}});
  const history=action=>call('edit.history',{action});
  let states=0;
  for(const folded of [true,false]){
    await call('scene.new');
    const a=await create('A'),gap=await create('Gap');
    if(!folded)await create('C',a);
    const b=await create('B');
    if(folded){
      await create('D',b);
      await page.evaluate(hash=>toggleFold(frameNodeByHash(hash)),b.hash);
    }
    await input.click(a);
    await history('clear');
    const check=async applied=>{
      const start=performance.now();
      for(;;){
        const h=await history('status');
        if(h.undoDepth===+applied&&h.redoDepth===+!applied)break;
        if(performance.now()-start>3000)assert.fail('Drop did not settle');
        await delay(20);
      }
      const status=await page.evaluate(([a,b])=>{
        const owner=frameNodeByHash(a),target=frameNodeByHash(b);
        return [owner.parent===target.id,target.folded,nodes.indexOf(owner)<nodes.indexOf(target)];
      },[a.hash,b.hash]);
      assert.deepEqual(status,[folded&&applied,folded&&!applied,!folded&&applied]);
      states++;
    };
    await input.drag(a,b,folded?0:-1);
    await input.release();
    await check(true);
    if(!folded){
      const change=value=>page.evaluate(([id,value])=>{
        const row=node(id),prior=row.nativeHash;
        row.nativeHash=value??FrameHash.newId();
        return prior;
      },[gap.id,value]);
      const prior=await change(null);
      const read=async()=>[await history('status'),await page.evaluate(()=>({
        rows:nodes.map(n=>[n.id,n.nativeHash,n.parent]),focusId,members:[...selected],poses:frameEngine.poseSnapshot()
      }))];
      const before=await read();
      for(let i=0;i<2;i++){
        const code=await page.evaluate(()=>frameAI.call('edit.history',{action:'undo'}).then(()=>null,e=>e.code));
        assert.equal(code,'HISTORY_CONFLICT');
        assert.deepEqual(await read(),before);
      }
      await change(prior);
    }
    await input.key('undo');
    await check(false);
    await input.key('redo');
    await check(true);
  }
  console.log('PASS PWA',states,'destination fold and order-only rejection with repaired retry');
  return states;
}

// Both directions depend on the next untouched row. Replace its handle,
// move it to the end and verify that the same GUID determines the splice.
export async function dropAnchorReplay(page){
  const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
  const input=browserInput(page);
  const history=action=>call('edit.history',{action});
  const create=(name,parent)=>call('scene.create',{type:'group',name,...parent&&{parent:parent.hash}});
  let checks=0;
  for(const zone of [-1,0])for(const action of ['undo','redo']){
    await call('scene.new');
    const a=await create('A'),gap=await create('Gap'),c=await create('C',a),b=await create('B');
    await call('transform.set',{ids:[b.hash],coordinates:'world',channel:'position',axis:0,value:42.25});
    await input.click(a);
    await history('clear');
    await input.drag(a,b,zone);
    await input.release(b,zone);
    const start=performance.now();
    while((await history('status')).undoDepth!==1){
      if(performance.now()-start>3000)assert.fail('Drop did not settle');
      await delay(20);
    }
    const redo=action==='redo',anchor=zone&&redo?b:gap;
    if(redo)await history('undo');
    await page.evaluate(hash=>{frameNodeByHash(hash).nativeHash=FrameHash.newId();},anchor.hash);
    const read=async()=>[await history('status'),await page.evaluate(()=>({
      rows:nodes.map(n=>[n.id,n.nativeHash,n.parent]),focusId,members:[...selected],poses:frameEngine.poseSnapshot()
    }))];
    const before=await read();
    for(let i=0;i<2;i++){
      assert.equal(await page.evaluate(action=>frameAI.call('edit.history',{action}).then(()=>null,e=>e.code),action),
        'HISTORY_CONFLICT');
      assert.deepEqual(await read(),before);
    }
    const prior=await page.evaluate(([name,hash])=>{
      const row=nodes.find(n=>n.name===name);
      row.nativeHash=hash;
      row.id='repaired-row';
      nodes=[...nodes.filter(n=>n!==row),row];
      return nodes.map(n=>n.nativeHash);
    },[anchor===b?'B':'Gap',anchor.hash]);
    const expected=(!redo?[b,c,gap,a]:zone?[gap,c,a,b]:[b,c,a,gap]).map(n=>n.hash);
    for(const step of [action,redo?'undo':'redo',action]){
      assert.equal((await history(step)).changed,true);
      const s=await call('scene.inspect');
      assert.deepEqual(s.objects.map(n=>n.hash),step===action?expected:prior);
      const root=s.objects.find(n=>n.hash===a.hash),child=s.objects.find(n=>n.hash===c.hash);
      const parent=zone===0&&step==='redo';
      assert.deepEqual([root.parent,child.parent],[parent?b.hash:null,a.hash]);
      assert.deepEqual([root.matrix[9],root.worldMatrix[12],child.worldMatrix[12]],[parent?-42.25:0,0,0]);
      assert.equal(s.selection.primary,a.hash);
      checks++;
    }
  }
  console.log('PASS PWA',checks,'drop exchanges with a repaired neighbor at a different position');
  return checks;
}

// Use the actual numeric controls for both writes after setup. A successful
// Redo must reach 12, and a one-bit edit must block it on either host.
export async function numericPositionRedo(host,call,input){
  let checks=0;
  for(const [initial,next,parent] of [[.25,.25,42.25],[-2.39,-2.39,-.43],
      [-1.9600000000000002,-1.9600000000000004],[-1.9600000000000004,-1.9600000000000002]]){
    await call('scene.new');
    const create=async name=>(await call('scene.create',{type:'group',name})).hash;
    const a=await create('A');
    const set=(id,value)=>call('transform.set',{ids:[id],channel:'position',axis:0,coordinates:'world',value});
    await set(a,initial);
    if(parent!=null){
      const b=await create('B');
      await set(b,parent);
      await call('scene.update',{id:a,parent:b});
      await call('scene.ungroup',{ids:[b]});
    }
    const base=parent==null?2:6;
    const check=async(label,x,undo,redo)=>{
      const start=performance.now();
      for(;;){
        const state=await call('scene.inspect');
        const h=await call('edit.history',{action:'status'});
        try{
          assertDocument(host,label,state,[['A',null,x]],['A'],n=>n==null?null:a);
          assert.equal(state.selection.primary,a);
          assert.deepEqual([h.undoDepth,h.redoDepth],[undo,redo],host+' '+label);
          ++checks;
          return;
        }catch(error){
          if(performance.now()-start>3000)throw error;
          await delay(30);
        }
      }
    };
    await check('before typing',initial,base,0);
    await input.number(false,12);
    await check('typed 12',12,base+1,0);
    await input.key('undo');
    await check('keyboard Undo',initial,base,1);
    await input.number(false,next);
    const repeat=initial===next;
    await check('typed '+next,next,base+Number(!repeat),Number(repeat));
    await input.key('redo');
    await check('keyboard Redo',repeat?12:next,base+1,0);
  }
  console.log('PASS',host,checks,'numeric field and keyboard Redo states');
  return checks;
}

if(isMainModule(import.meta.url)){
  const session=await launch({headless:true});
  const {page}=session;
  try{
    await ready(page);
    const gpu=await page.evaluate(()=>({vendor:frameEngine.renderer.device.adapterInfo.vendor,
      fallback:frameEngine.renderer.device.adapterInfo.isFallbackAdapter,dpr:devicePixelRatio}));
    assert.ok(gpu.vendor && !gpu.fallback && gpu.dpr===1);
    console.log('PWA',gpu);
    const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
    await documentInput('PWA',call,browserInput(page));
    await multiRowDrop('PWA',call,browserInput(page));
    await branchDrop('PWA',call,browserInput(page),liveDropNeighbor(page));
    await dropAdmission(page);
    await dropAnchorReplay(page);
    await numericPositionRedo('PWA',call,browserInput(page));
  }finally{await session.close();}
}
