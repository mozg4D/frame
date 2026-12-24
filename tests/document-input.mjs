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
    async number(cancel=false){
      const field=page.locator('#px');
      await field.fill(cancel?'99':'42.25');
      await field.press(cancel?'Escape':'Enter');
    },
    async drag(from,to){
      await page.mouse.move(...await position(from));
      await page.mouse.down();
      await page.mouse.move(...await position(to),{steps:6});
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
  }finally{await session.close();}
}
