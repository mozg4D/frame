// F27 C0. Reproduce the same wheel ticks in different readback groups.
// Run from the tested checkout with node tests/wheel-coalescing-browser.mjs --headless.
import assert from 'node:assert/strict';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
assert(process.argv.includes('--headless'));
const {launch,ready} = await import(pathToFileURL(resolve('tools/browser.mjs')));
const session = await launch({headless:true}), {page} = session;
const errors = [];
page.on('pageerror', e => errors.push(e.message));
try {
  await ready(page);
  const results = await page.evaluate(async () => {
    const call = (name,args={}) => frameAI.call(name,args);
    await call('scene.new');
    const {hash} = await call('scene.create', {type:'cube', params:{'size x':100,'size y':100,'size z':100}});
    const near = (await call('view.set', {index:0,single:true,shading:'solid',focus:hash})).camera;
    const canvas = document.querySelector('#frame-engine-canvas'), {x,y,width,height} = canvas.getBoundingClientRect();
    const device = frameEngine.renderer.device, {vendor,architecture,isFallbackAdapter} = device.adapterInfo;
    const wait = async () => {
      await device.queue.onSubmittedWorkDone();
      await new Promise(r => setTimeout(r, 200));
    };
    // A synchronous group reaches the editor before its first async surface pick can resume.
    const ticks = async (count,deltaY) => {
      for (let i=0;i<count;i++) {
        const ev = new WheelEvent('wheel',{bubbles:true,cancelable:true,clientX:x+width/2,clientY:y+height/2,deltaY});
        if (canvas.dispatchEvent(ev)) throw Error('Viewport did not consume a wheel tick');
      }
      await wait();
    };
    const rows = [];
    device.pushErrorScope('validation');
    for (const [step,split] of [[250,true],[260,false],[260,true],[-260,true]]) {
      await call('view.set', {index:0,camera:near});
      await wait();
      await ticks(5,step);
      const mid = (await call('view.set',{index:0})).camera;
      await ticks(split?4:5,-step);
      if (split) await ticks(1,-step);
      const after = (await call('view.set',{index:0})).camera;
      rows.push({step,split,mid:mid[2],ratio:after[2]/near[2],eye:after.slice(8,11),
        drift:Math.hypot(...after.slice(8,11).map((v,i)=>v-near[i+8]))});
    }
    return {vendor,architecture,isFallbackAdapter,dpr:devicePixelRatio,near,rows,
      validation:(await device.popErrorScope())?.message,zoomError:canvas.dataset.zoomError};
  });
  console.log(JSON.stringify(results));
  assert(results.vendor && results.isFallbackAdapter === false && results.dpr === 1);
  assert(!results.validation && !results.zoomError);
  assert.deepEqual(errors,[]);
  for (const row of results.rows) {
    assert(Math.abs(row.mid/results.near[2]-1) > .1,'Positive movement control');
    assert(Math.abs(row.ratio-1) < 1e-9 && row.drift < .001,'Changing only wheel grouping changed the final camera');
  }
} finally { await session.close(); }
