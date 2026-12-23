// Exercise trusted pointer and keyboard events against the real editor. Only
// fixture setup and observation use the API.
import assert from 'node:assert/strict';
import {launch,ready} from '../tools/browser.mjs';

const session=await launch({headless:true});
const {page}=session;
try{
  await ready(page);
  const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
  const gpu=await page.evaluate(()=>({vendor:frameEngine.renderer.device.adapterInfo.vendor,
    fallback:frameEngine.renderer.device.adapterInfo.isFallbackAdapter,dpr:devicePixelRatio}));
  assert.ok(gpu.vendor && !gpu.fallback && gpu.dpr===1);
  const create=name=>call('scene.create',{type:'group',name});
  const row=n=>page.locator('#row-'+n.id+' .ob-name');
  const values=async check=>{
    let s;
    const start=performance.now();
    while(performance.now()-start<3000){
      s=await call('scene.inspect');
      if(check(s))return s;
      await page.waitForTimeout(30);
    }
    assert.fail('Timed out waiting for '+String(check)+' '+JSON.stringify(s.objects.map(o=>[o.name,o.parent,o.worldMatrix[12]])));
  };
  await call('scene.new');
  await call('view.set',{mode:'object',coordinates:'world',pivot:false});
  const a=await create('A'), b=await create('B');
  await row(b).click();
  const input=page.locator('#px');
  await input.fill('42.25');
  await input.press('Enter');
  const atX=x=>s=>s.objects.find(o=>o.hash===b.hash)?.worldMatrix[12]===x;
  await values(atX(42.25));
  await row(b).click();
  await page.keyboard.press('Control+z');
  await values(atX(0));
  await page.keyboard.press('Control+y');
  await values(atX(42.25));
  console.log('PASS numeric X, keyboard Undo and Redo',gpu);
  await row(a).dragTo(row(b));
  await values(s=>s.objects.find(o=>o.hash===a.hash)?.parent===b.hash && s.objects.find(o=>o.hash===a.hash).matrix[9]===-42.25);
  await page.keyboard.press('Control+z');
  await values(s=>s.objects.every(o=>o.parent===null));
  console.log('PASS Browser drag, inverse local transform, Undo');
  for(const menu of [false,true]){
    await row(b).click();
    await row(a).click({modifiers:['Control']});
    const before=(await call('scene.inspect')).selection.objects;
    assert.deepEqual(before,[b.hash,a.hash]);
    if(menu){
      await row(b).click({button:'right'});
      await page.locator('#menu').getByRole('menuitem',{name:'Group',exact:true}).click({timeout:3000});
    }else await page.keyboard.press('Alt+g');
    const grouped=await values(s=>s.objects.length===3);
    const group=grouped.objects[0];
    assert.equal(group.name,'Group');
    assert.equal(group.worldMatrix[12],42.25);
    assert.deepEqual(grouped.objects.slice(1).map(o=>[o.parent,o.worldMatrix[12]]),[[group.hash,42.25],[group.hash,0]]);
    assert.deepEqual(grouped.selection.objects,[group.hash]);
    await page.keyboard.press('Control+z');
    assert.deepEqual((await values(s=>s.objects.length===2)).selection.objects,before);
    console.log('PASS',menu?'Browser Group menu':'Alt+G','first row frame, children, selection and one Undo');
  }
}finally{await session.close();}
