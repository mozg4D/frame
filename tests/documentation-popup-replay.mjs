// G19-02. In a real isolated Frame popup, replay a scene merge while the
// textarea has an unpublished draft. No wall-clock race with an autosave.
import assert from 'node:assert/strict';
import {mkdir,mkdtemp,rm,writeFile} from 'node:fs/promises';
import {join,relative,sep} from 'node:path';
import {launch,ready,root} from '../tools/browser.mjs';
import {H} from './hash-codec-fixture.mjs';

assert.ok(process.argv.includes('--headless'),'Use --headless');
const before='Original line.\nStable tail.', incoming='Imported Ω';
const after=before+'\n\n--- Imported scene documentation ---\n'+incoming;
const prefix='Δ ', timeout=6000;
const session=await launch({headless:true});
const {page}=session, failures=[], errors=[];
let popup,dir;
const observe=p=>p.on('pageerror',error=>errors.push(error.message));
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
const text=async()=>(await call('docs.get')).text;
const set=async text=>call('docs.update',{text,version:(await call('docs.get')).version});
const save=async()=>{
  const {base64}=await call('scene.export',{format:'hash',includeData:true});
  return Buffer.from(base64,'base64');
};
const persisted=async()=>{
  const blob=new Blob([await save()]), row=(await H.index(blob)).get(H.K.parameters);
  return (await H.read(blob,row)).documentation;
};
async function blocked(name){
  const code=await page.evaluate(async n=>{
    try { await frameAI.call(n,{}); return 'accepted'; }
    catch(error){ return error.code; }
  },name);
  assert.equal(code,'DOCS_PENDING',name);
}
async function settled(expected){
  await page.waitForFunction(s=>frameDocumentation.get().text===s,expected,{timeout});
  await popup.waitForFunction(s=>{
    const a=document.querySelector('textarea');
    return a.value===s&&!a.readOnly&&!a.disabled&&!sessionStorage.getItem('frame-docs-draft-v1');
  },expected,{timeout});
  assert.equal(await text(),expected);
}
async function retained(draft){
  await popup.waitForFunction(()=>{
    const a=document.querySelector('textarea'),status=document.querySelector('output');
    return a.readOnly&&!a.disabled&&!status.hidden&&status.dataset.error==='true';
  },null,{timeout});
  assert.equal(await popup.locator('textarea').inputValue(),draft);
  assert.match(await popup.locator('output').textContent(),/overlap/i);
  const raw=await popup.evaluate(()=>sessionStorage.getItem('frame-docs-draft-v1'));
  assert.ok(raw);
  assert.equal(raw.slice(raw.indexOf('\n')+1),draft);
}
async function replay(action){
  const start=performance.now();
  assert.equal((await call('edit.history',{action})).changed,true);
  const result=await call('scene.inspect');
  assert.equal(result.objects.length,action==='undo'?0:1);
  assert.ok(performance.now()-start<timeout,action+' and inspection exceeded the interaction budget');
}
async function openPopup(expected){
  const opening=page.waitForEvent('popup',{timeout});
  await page.locator('#btnDocs').click({timeout});
  popup=await opening;
  observe(popup);
  await popup.locator('textarea').waitFor({state:'visible',timeout});
  await settled(expected);
  return popup.locator('textarea');
}
async function test(label,run){
  try {
    await call('scene.new');
    await set(before);
    await run();
    console.log('PASS',label);
  } catch(error){
    failures.push({label,message:error.message});
    console.error('FAIL',label,error.stack);
  } finally {
    await popup?.close();
    popup=undefined;
  }
}
try {
  observe(page);
  await ready(page);
  const gpu=await page.evaluate(()=>{
    const {vendor,description,isFallbackAdapter}=frameEngine.renderer.device.adapterInfo;
    return {vendor,description,isFallbackAdapter,dpr:devicePixelRatio};
  });
  assert.equal(gpu.dpr,1);
  assert.ok(gpu.vendor&&gpu.isFallbackAdapter===false&&!/software|swiftshader|llvmpipe/i.test(JSON.stringify(gpu)));
  console.log(session.browser.version(),gpu);
  await call('scene.new');
  await call('scene.create',{type:'group',name:'Doc fixture'});
  await set(incoming);
  const output=join(root,'tests/results');
  await mkdir(output,{recursive:true});
  dir=await mkdtemp(join(output,'doc-popup-'));
  const path=join(dir,'incoming.hash');
  await writeFile(path,await save());
  const merge=()=>call('scene.merge',{url:'/'+relative(root,path).split(sep).join('/')});

  await test('local Doc history across merge and scene Undo/Redo',async()=>{
    const area=await openPopup(before);
    await area.press('Control+Home');
    await area.press('p');
    await settled('p'+before);
    await merge();
    await settled('p'+after);
    await replay('undo');
    await settled('p'+before);
    await replay('redo');
    await settled('p'+after);
    await area.press('Control+z');
    await settled(after);
    await area.press('Control+y');
    await settled('p'+after);
    assert.equal(await persisted(),'p'+after);
  });

  for(const action of ['undo','redo'])for(const overlap of [false,true]){
    await test(action+' with '+(overlap?'overlapping':'disjoint')+' unsent draft',async()=>{
      await merge();
      const undo=action==='undo', reverse=undo?'redo':'undo';
      if(!undo)await replay('undo');
      const original=undo?after:before, target=undo?before:after;
      const area=await openPopup(original);
      // Change only the DOM. The real child must capture it before processing
      // the parent's next snapshot. No synthetic input event or mocked port.
      const draft=overlap?(undo?after.replace(incoming,'Retain me 😀'):before+' draft'):prefix+original;
      await area.evaluate((a,s)=>{a.value=s;},draft);
      assert.equal(await text(),original);
      await replay(action);
      if(overlap){
        await retained(draft);
        assert.equal(await text(),target);
        for(const name of ['scene.export','scene.new'])await blocked(name);
        await retained(draft);
        assert.equal(await text(),target);
        await replay(reverse);
        assert.equal(await text(),original);
        await retained(draft);
      } else {
        const rebased=prefix+target;
        await settled(rebased);
        assert.equal(await persisted(),rebased);
        await replay(reverse);
        await settled(rebased);
        await replay(action);
        await settled(rebased);
        assert.equal(await persisted(),rebased);
      }
    });
  }
  assert.deepEqual(errors,[]);
  assert.deepEqual(failures,[]);
} finally {
  await session.close();
  if(dir)await rm(dir,{recursive:true,force:true,maxRetries:3});
}
