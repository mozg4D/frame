// Run with node tests/ui-browser.mjs [--standalone]. The standalone editor
// fetches the published pack. The exported Player must reopen entirely offline.
import assert from 'node:assert/strict';
import {mkdtemp, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import {launch, ready} from '../tools/browser.mjs';

const standalone = process.argv.includes('--standalone');
const mixed = '中日한𠀋';
const h = await launch({headless:true, isolated:true});
const {page, context} = h;
const errors = [], requests = [];
context.on('page', p => p.on('pageerror', e => errors.push(e.message)));
page.on('pageerror', e => errors.push(e.message));
context.on('request', r => { if (r.url().endsWith('/fonts/cjk.fgp')) requests.push(r.url()); });
let dir;
try {
  if (standalone) await page.goto(pathToFileURL('Frame.html').href);
  await ready(page);
  const device = await page.evaluate(async () => {
    const adapter = await navigator.gpu.requestAdapter();
    return [devicePixelRatio, adapter.info.vendor, adapter.info.isFallbackAdapter,
      performance.getEntriesByType('resource').filter(r => r.name.includes('cjk.fgp')).length];
  });
  console.log(standalone ? 'Standalone' : 'Web', device);
  assert.equal(device[0], 1);
  assert.ok(device[1] && device[1] !== 'google' && !device[2]);
  assert.equal(device[3], 0);
  const ascii = await page.evaluate(async () => {
    await frameAI.call('scene.new');
    const t = await frameAI.call('scene.create',{type:'text',params:{text:'Frame'}});
    activateTab('tabAttributes');
    const html = await frameSaveHTML('Latin');
    return [t.spline.segments,(await html.slice(0,1024*1024).text()).includes('"path":"fonts/cjk.fgp"')];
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
  await page.keyboard.press('Escape');
  await expectText(mixed,94);
  console.log('PASS composition, live splines, cancel, undo, redo and multiline input');

  const name = 'Крышка переднего узла 12 — 物体名称 한글 𠀋 — Assembly ABC xyz 1234567890';
  await page.evaluate(async name => {
    await frameAI.call('scene.new');
    await frameAI.call('scene.create',{name:'Short',type:'group'});
    await frameAI.call('scene.create',{name,type:'group'});
  },name);
  const long = page.locator('.ob-namebox').first(), short = page.locator('.ob-namebox').last();
  const tip = page.locator('#objectNameTip');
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
  assert.equal(requests.length,1);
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
  assert.ok(bytes.includes('"path":"fonts/cjk.fgp"'));
  dir = await mkdtemp(join(tmpdir(),'frame-ui-'));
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
