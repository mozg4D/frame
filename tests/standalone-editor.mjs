import assert from 'node:assert/strict';
import {writeOfflineEditor} from '../tools/standalone-editor.mjs';
import {mkdtemp, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join,resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {chromium} from 'playwright';
import {ready} from '../tools/browser.mjs';
import {connectNativeBridge, option} from './native-test-harness.mjs';

const dir = await mkdtemp(join(tmpdir(),'frame-one-file-'));
const browser = await chromium.launch({headless:true, channel:'chromium',
  executablePath:process.env.FRAME_BROWSER || undefined, args:['--enable-unsafe-webgpu']});
const network = [], errors = [];
async function open(path) {
  const context = await browser.newContext({offline:true,serviceWorkers:'block',deviceScaleFactor:1});
  const page = await context.newPage();
  const url = pathToFileURL(path).href;
  page.on('pageerror', e => {errors.push(e.message);console.error(e.message);});
  page.on('request', r => {
    if (/^(file|https?):/.test(r.url()) && r.url() !== url) network.push(r.url());
  });
  await page.goto(url);
  await ready(page);
  return page;
}
try {
  const path = join(dir,'renamed editor.html');
  await writeOfflineEditor(path);
  const editor = await open(path);
  const result = await editor.evaluate(async () => {
    const info = frameEngine.renderer.device.adapterInfo;
    const {hash} = await frameAI.call('scene.create',{type:'cube',name:'Offline Cube'});
    const list = await frameAI.call('plugins.list');
    const output = await frameAI.call('scene.export',{format:'html',includeData:true});
    return {hash,base64:output.base64,id:frameWasm.coreSourceId,editor:!globalThis.frameHTMLPlayer,
      vendor:info.vendor,fallback:info.isFallbackAdapter,plugins:JSON.stringify(list).includes('atomic')};
  });
  assert.ok(result.editor && result.vendor && !result.fallback && result.plugins && result.id);
  console.log('PASS standalone editor, WASM, Atomic catalogue and Save as HTML',result.vendor,result.id);
  const segments = await editor.evaluate(async () => {
    await frameAI.call('scene.new');
    const text = '\u4e2d\u65e5\ud55c\u{2000b}';
    const created = await frameAI.call('scene.create',{type:'text',params:{text}});
    return created.spline.segments;
  });
  assert.equal(segments,94,'Offline editor must decode all four glyphs from the local font pack');
  console.log('PASS offline CJK contours and supplemental plane');
  await editor.context().close();
  await rm(path);
  const output = join(dir,'renamed player.html');
  const bytes = Buffer.from(result.base64,'base64');
  await writeFile(output,bytes);
  const player = await open(output);
  const check = await player.evaluate(async () => ({
    id:frameWasm.coreSourceId, player:!!globalThis.frameHTMLPlayer && !globalThis.frameOffline,
    hashes:(await frameAI.call('scene.inspect')).objects.map(o=>o.hash)
  }));
  assert.ok(check.player);
  assert.equal(check.id,result.id);
  assert.deepEqual(check.hashes,[result.hash]);
  assert.deepEqual(network,[]);
  assert.deepEqual(errors,[]);
  console.log('PASS isolated Player restored the scene without network or file neighbors', bytes.length);
  await player.context().close();
  await rm(output);
  const binary = option('binary','');
  if (binary) {
    const api = await connectNativeBridge({executable:resolve(binary),mode:'desktop'});
    let hash;
    try {
      await api.call('scene.new');
      ({hash} = await api.call('scene.create',{type:'cube',name:'Native Cube'}));
      const data = await api.call('scene.export',{format:'html',includeData:true});
      await writeFile(output,Buffer.from(data.base64,'base64'));
      if (data.transfer) await api.call('scene.export.release',{id:data.transfer.id});
    } finally {await api.close();}
    const native = await open(output);
    const scene = await native.evaluate(async () => ({
      id:frameWasm.coreSourceId, player:!!globalThis.frameHTMLPlayer,
      hashes:(await frameAI.call('scene.inspect')).objects.map(o=>o.hash)
    }));
    assert.deepEqual(scene,{id:result.id,player:true,hashes:[hash]});
    assert.deepEqual(network,[]);
    assert.deepEqual(errors,[]);
    console.log('PASS isolated Player exported by the packaged EXE');
  }
} finally {
  await browser.close();
  await rm(dir,{recursive:true,force:true});
}
