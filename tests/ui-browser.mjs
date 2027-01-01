// Run with node tests/ui-browser.mjs [--standalone] [--single-source]. The standalone editor
// decodes its own pack on demand. The exported Player must reopen entirely offline.
import assert from 'node:assert/strict';
import {mkdtemp, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import {writeOfflineEditor} from '../tools/standalone-editor.mjs';
import {launch, ready} from '../tools/browser.mjs';

const standalone = process.argv.includes('--standalone');
const singleSource = process.argv.includes('--single-source');
const mixed = '中日한𠀋';
const h = await launch({headless:true, isolated:true});
const {page, context} = h;
const errors = [], requests = [];
context.on('page', p => p.on('pageerror', e => errors.push(e.message)));
page.on('pageerror', e => errors.push(e.message));
context.on('request', r => { if (r.url().endsWith('/font')) requests.push(r.url()); });
let dir;
try {
  if (singleSource) {
    // Keep the hardware adapter and withhold the optional blend feature.
    await page.addInitScript(() => {
      const request = GPUAdapter.prototype.requestDevice;
      GPUAdapter.prototype.requestDevice = function (desc = {}) {
        const requiredFeatures = [...(desc.requiredFeatures || [])].filter(f => f !== 'dual-source-blending');
        return request.call(this, {...desc, requiredFeatures});
      };
    });
    if (!standalone) await page.reload();
  }
  if (standalone) {
    dir = await mkdtemp(join(tmpdir(),'frame-ui-'));
    const editor = join(dir,'index.html');
    await writeOfflineEditor(editor);
    await page.goto(pathToFileURL(editor).href);
  }
  await ready(page);
  const device = await page.evaluate(async () => {
    const adapter = await navigator.gpu.requestAdapter();
    return [devicePixelRatio, adapter.info.vendor, adapter.info.isFallbackAdapter,
      performance.getEntriesByType('resource').filter(r => new URL(r.name).pathname.endsWith('/font')).length,
      adapter.features.has('dual-source-blending')];
  });
  console.log(standalone ? 'Standalone' : 'Web', device);
  assert.equal(device[0], 1);
  assert.ok(device[1] && device[1] !== 'google' && !device[2]);
  assert.equal(device[3], 0);
  // Check composited GPU pixels over a known gray background. Reversing
  // the stripe order must reverse the edges of neutral ink in place.
  const actual = await page.evaluate(() => FrameUI.stripeOrder);
  const stripes = async (order) => {
    const sample = await page.evaluate(order => {
      const proto = OffscreenCanvasRenderingContext2D.prototype;
      const read = proto.getImageData;
      let reads = 0;
      // Model platform rasterizers at the readback boundary, without
      // adding a mode override to Frame or changing Windows preferences.
      proto.getImageData = function(...args) {
        const data = read.apply(this,args);
        if (data.width !== 48 || data.height !== 24) return data;
        reads++;
        if (order === -1) return data;
        for (let y = 0; y < data.height; y++) {
          for (let x = 0; x < data.width; x++) {
            const i = 4*(y*data.width+x), t = x % 8;
            const g = t===2 || t===5 ? 100 : t===3 || t===4 ? 255 : 0;
            const delta = (t===2 ? 70 : t===5 ? -70 : 0)*(order===1 ? 1 : order===2 ? -1 : 0);
            data.data.set([g-delta,g,g+delta,255],i);
          }
        }
        return data;
      };
      try {
        window.dispatchEvent(new Event('focus'));
        return [FrameUI.stripeOrder,FrameUI.stripeOrder,reads];
      } finally { proto.getImageData = read; }
    }, order);
    const expected = order === -1 ? actual : order;
    assert.deepEqual(sample,[expected, expected, gpuLCD ? 1 : 0]);
    return await page.evaluate(() => {
      const c = document.createElement('canvas'), sink = document.createElement('canvas');
      sink.width=200; sink.height=36;
      const ctx=sink.getContext('2d',{willReadFrequently:true});
      FrameUI.start();
      FrameUI.add(0,0,0xff181818,0,0,0,200,36);
      FrameUI.add(1,0,0xffdedede,0,0,1,114,34,'Frame 0123 ТГ');
      FrameUI.add(2,0,0,0,116,10,16,16,'',FrameUI.asset('ICO_TREE_PLUS'));
      FrameUI.add(0,0,0xffaaaaaa,0,141,3,30,30,'',0,0,13);
      FrameUI.add(0,0,0xffffffff,0,182,3,1,30);
      try {
        FrameUI.render(c,200,36);
        ctx.drawImage(c,0,0);
      } finally {
        FrameUI.release(c);
      }
      return [[0,114],[116,16],[140,34],[179,7]].map(([x,w])=>Array.from(ctx.getImageData(x,0,w,36).data));
    });
  };
  const gpuLCD = device[4] && !singleSource;
  console.log('System sample', ['gray','RGB','BGR'][actual]);
  if(gpuLCD){
    const rgb=await stripes(1),bgr=await stripes(2),gray=await stripes(0);
    const counts=[];
    for(let k=0;k<4;k++){
      let colored=0,lit=0;
      for(let i=0;i<rgb[k].length;i+=4){
        const row=rgb[k],reverse=bgr[k],mono=gray[k];
        if(row[i]!==row[i+2])colored++;
        if(row[i+1]>65)lit++;
        assert.ok(Math.abs(row[i]-reverse[i+2])<=1 && Math.abs(row[i+2]-reverse[i])<=1);
        assert.equal(row[i+1],reverse[i+1]);
        assert.equal(mono[i],mono[i+1]);
        assert.equal(mono[i],mono[i+2]);
        assert.equal(row[i+3],255);
      }
      assert.ok(lit>0,'missing GPU artwork '+k);
      counts.push(colored);
    }
    assert.ok(counts[0]>100 && counts[1]>0 && counts[2]>8 && counts[3]===0,counts.join(','));
    assert.deepEqual(await stripes(-1),[gray,rgb,bgr][actual]);
    console.log('PASS RGB/BGR, grayscale and aligned stroke, colored edge pixel counts',counts);
  } else {
    assert.equal(actual, 0);
    const gray = await stripes(0);
    for (const row of gray) {
      let lit = 0;
      for (let i = 0; i < row.length; i += 4) {
        if (row[i+1] > 65) lit++;
        assert.equal(row[i], row[i+1]);
        assert.equal(row[i], row[i+2]);
        assert.equal(row[i+3], 255);
      }
      assert.ok(lit > 0);
    }
    console.log('PASS single-source grayscale text, icon, rounded control and aligned stroke');
  }

  const coverage = await page.evaluate(() => [
    frameWasm.splineFontNeeded(['Frame', 'Грань', 'Ω', 'Ö', '\u{323af}']),
    frameWasm.splineFontNeeded(['A'.repeat(16383), '\u{2000b}']),
    frameWasm.splineFontNeeded('A'.repeat(16383)+'文'),
    frameWasm.splineFontNeeded('한')
  ]);
  assert.deepEqual(coverage,[false,true,true,true]);
  const ascii = await page.evaluate(async () => {
    await frameAI.call('scene.new');
    const t = await frameAI.call('scene.create',{type:'text',params:{text:'Frame'}});
    activateTab('tabAttributes');
    const html = await frameSaveHTML('Latin');
    return [t.spline.segments,(await html.slice(0,1024*1024).text()).includes('"path":"font"')];
  });
  assert.deepEqual(ascii, [61,false]);
  assert.equal(requests.length, 0);

  const cdp = await context.newCDPSession(page);
  const field = page.locator('canvas.attr-ta');
  const expectText = async (text, count) => {
    await page.waitForFunction(async ([text,count]) => {
      await FrameSpline.flush();
      const n = nodes.find(n => n.type === 'text');
      const cage = n && FrameSpline.states.get(n.id)?.data;
      return n?.params.text === text && Object.keys(cage?.segments || {}).length === count;
    }, [text,count], {timeout:10000});
  };
  await field.click();
  await page.keyboard.press('Control+a');
  await page.keyboard.insertText(mixed);
  await expectText(mixed,94);
  await page.keyboard.press('Escape');
  await expectText('Frame',61);
  await field.click();
  await page.keyboard.press('Control+a');
  await cdp.send('Input.imeSetComposition',{text:'zhong',selectionStart:5,selectionEnd:5});
  await page.waitForFunction(() => document.activeElement?.value === 'zhong');
  await expectText('Frame',61);
  await cdp.send('Input.insertText',{text:mixed});
  await expectText(mixed,94);
  await page.keyboard.press('Control+Enter');
  await page.keyboard.press('Control+z');
  await expectText('Frame',61);
  await page.keyboard.press('Control+y');
  await expectText(mixed,94);
  const multiline = 'Первый вариант\nABC 漢字\n𠀋 end\nНовая строка 1';
  await field.click();
  await page.keyboard.press('Control+a');
  await page.keyboard.insertText(multiline);
  await expectText(multiline,474);
  const selection = () => page.evaluate(() => {
    const el = document.activeElement;
    return [el.selectionStart,el.selectionEnd];
  });
  await page.keyboard.press('Control+Home');
  await page.keyboard.press('ArrowDown');
  const second = multiline.indexOf('ABC');
  assert.deepEqual(await selection(),[second,second]);
  await page.keyboard.press('End');
  assert.deepEqual(await selection(),[second+6,second+6]);
  await page.keyboard.press('Home');
  await page.keyboard.press('ArrowDown');
  await page.keyboard.press('Shift+ArrowRight');
  const third = multiline.indexOf('𠀋');
  assert.deepEqual(await selection(),[third,third+2]);
  await page.keyboard.press('Escape');
  await expectText(mixed,94);
  console.log('PASS composition, live splines, cancel, undo, redo and multiline input');

  await page.locator('#btnSave').hover();
  const menu = page.locator('#menu');
  await menu.locator('canvas').waitFor({state:'visible',timeout:3000});
  assert.match(await menu.locator('[aria-current=true]').textContent(),/\.hash/);
  await page.keyboard.press('End');
  assert.match(await menu.locator('button:focus').textContent(),/\.3mf/);
  await page.keyboard.press('Escape');
  assert.equal(await menu.isVisible(),false);
  await page.locator('#btnRender').focus();
  await page.keyboard.press('ArrowDown');
  const target = menu.locator('button[aria-label=Target]');
  assert.equal((await target.boundingBox()).width,32);
  await target.click();
  await page.waitForFunction(() => nodes.some(n => n.type === 'target'),null,{timeout:3000});
  console.log('PASS Save keyboard navigation and Camera target menu');

  const name = 'Крышка переднего узла 12 — 物体名称 한글 𠀋 — Assembly ABC xyz 1234567890';
  await page.evaluate(async name => {
    await frameAI.call('scene.new');
    await frameAI.call('scene.create',{name:'Short',type:'group'});
    await frameAI.call('scene.create',{name,type:'group'});
  },name);
  const long = page.locator('.ob-namebox').first(), short = page.locator('.ob-namebox').last();
  const tip = page.locator('#objectNameTip');
  await short.locator('.ob-name').dblclick();
  const rename = page.getByRole('textbox',{name:'Object name',exact:true});
  await rename.waitFor({state:'visible',timeout:3000});
  await cdp.send('Input.imeSetComposition',{text:'zhong',selectionStart:5,selectionEnd:5});
  await rename.evaluate(el=>el.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',isComposing:true,bubbles:true})));
  assert.equal(await rename.isVisible(),true);
  await cdp.send('Input.insertText',{text:mixed});
  assert.equal(await rename.inputValue(),mixed);
  await rename.click({position:{x:34,y:8}});
  assert.deepEqual(await selection(),[2,2]);
  await page.keyboard.press('Enter');
  await rename.waitFor({state:'detached',timeout:3000});
  await page.waitForFunction(name=>nodes.some(n=>n.name===name),mixed,{timeout:3000});
  console.log('PASS Browser rename IME and double-width caret hit');
  await short.hover();
  await page.waitForTimeout(650);
  assert.equal(await tip.isVisible(), false);
  await long.hover({position:{x:198,y:9}});
  await page.waitForTimeout(165);
  assert.equal(await tip.isVisible(), false);
  await tip.waitFor({state:'visible',timeout:3000});
  assert.equal(await tip.textContent(),name);
  await short.hover();
  assert.equal(await tip.isVisible(), false);
  await long.hover();
  await page.mouse.down();
  await tip.waitFor({state:'visible',timeout:3000});
  await page.mouse.move(930,199);
  await page.mouse.up();
  await tip.waitFor({state:'hidden'});
  await page.setViewportSize({width:412,height:720});
  await long.hover();
  await tip.waitFor({state:'visible',timeout:3000});
  const b = await tip.boundingBox();
  assert.ok(b.x>=0 && b.x+b.width<=412 && b.height>24);
  await page.keyboard.press('Escape');
  assert.equal(await tip.isVisible(), false);
  console.log('PASS clipped names, dwell, mouse hold, dismissal and wrapping');

  const mobile = height => cdp.send('Emulation.setDeviceMetricsOverride',{width:412,height,deviceScaleFactor:1,mobile:true});
  const touch = async selector => {
    const r = await page.locator(selector).first().boundingBox();
    const x = r.x+r.width/2, y = r.y+r.height/2;
    await cdp.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[{x,y}]});
    await cdp.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]});
  };
  await mobile(820);
  await cdp.send('Emulation.setTouchEmulationEnabled',{enabled:true,maxTouchPoints:5});
  const id = await page.evaluate(async () => {
    await frameAI.call('scene.new');
    const t = await frameAI.call('scene.create',{type:'text',params:{text:'Frame'}});
    activateTab('tabAttributes');
    return t.hash;
  });
  await touch('canvas.attr-ta');
  await page.waitForFunction(() => document.activeElement.matches('.frame-input-bridge'));
  await page.keyboard.press('Control+a');
  await cdp.send('Input.insertText',{text:mixed});
  await expectText(mixed,94);
  await mobile(460);
  await page.waitForFunction(() => innerHeight === 460);
  assert.equal(await page.evaluate(() => document.activeElement.inputMode),'text');
  await mobile(820);
  await page.waitForFunction(() => innerHeight === 820);
  for (const selector of ['input[data-field="angle approximation"]','#px']) {
    await touch(selector);
    await page.waitForFunction(q => document.activeElement.matches(q),selector,{timeout:3000});
    assert.equal(await page.evaluate(() => document.activeElement.inputMode),'decimal');
  }
  await page.keyboard.press('Enter');
  await expectText(mixed,94);
  console.log('PASS touch input, keyboard resize and decimal fields in Chromium emulation');

  const generated = await page.evaluate(async ([id,mixed]) => {
    const counts = [];
    for (const text of ['中','語','龘','한','𠀋',mixed,mixed]) {
      const a = await frameAI.call('scene.update',{id,params:{text}});
      counts.push(a.spline.segments);
    }
    const ex = await frameAI.call('scene.create',{type:'extrude',inputs:[id],params:{offset:4}});
    const geo = await frameAI.call('diagnostics.mesh',{id:ex.hash,geometry:true});
    return {counts,triangles:geo.triangles,valid:geo.finite && geo.indicesValid};
  },[id,mixed]);
  assert.deepEqual(generated.counts,[24,60,222,30,24,94,94]);
  assert.ok(generated.valid && generated.triangles);
  assert.equal(requests.length,standalone ? 0 : 1);
  const exported = await page.evaluate(async () => {
    const blob = await frameSaveHTML('Mixed');
    const reader = new FileReader();
    return new Promise((resolve,reject) => {
      reader.onload = () => resolve(reader.result.split(',')[1]);
      reader.onerror = () => reject(reader.error);
      reader.readAsDataURL(blob);
    });
  });
  const bytes = Buffer.from(exported,'base64');
  assert.ok(bytes.includes('"path":"font"'));
  dir ??= await mkdtemp(join(tmpdir(),'frame-ui-'));
  const path = join(dir,'Mixed.html');
  await writeFile(path,bytes);
  await page.close();
  const player = await context.newPage(), network = [];
  player.on('request', r => { if (/^https?:/.test(r.url())) network.push(r.url()); });
  await context.setOffline(true);
  await player.goto(pathToFileURL(path).href);
  await ready(player);
  const loaded = await player.evaluate(async () => {
    const text = nodes.find(n => n.type === 'text');
    const cage = FrameSpline.states.get(text.id).data;
    const owner = nodes.find(n => n.type === 'extrude');
    const mesh = await frameAI.call('diagnostics.mesh',{id:owner.nativeHash,geometry:true});
    return [text.params.text,Object.keys(cage.segments).length,mesh.triangles];
  });
  assert.deepEqual(loaded,[mixed,94,generated.triangles]);
  assert.deepEqual(network,[]);
  assert.deepEqual(errors,[]);
  console.log('PASS single automatic download, Extrude and offline Player', loaded);
} finally {
  await h.close();
  if (dir) await rm(dir,{recursive:true,force:true});
}
