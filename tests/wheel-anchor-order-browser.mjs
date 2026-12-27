// NAV-14. Run from a target checkout with --headless. One front-facing plane at 0 and 10 km.
// Dispatch synchronously to hold the first pick pending. This isolates grouping, not input latency.
import assert from 'node:assert/strict';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';

assert(process.argv.includes('--headless'));
const {launch, ready} = await import(pathToFileURL(resolve('tools/browser.mjs')));
const session = await launch({headless:true});
const {page} = session, errors = [];
page.on('pageerror', e => errors.push(e.message));
try {
  await ready(page);
  const result = await page.evaluate(async () => {
    const canvas = document.querySelector('#frame-engine-canvas'), box = canvas.getBoundingClientRect();
    const device = frameEngine.renderer.device, {vendor,architecture,isFallbackAdapter} = device.adapterInfo;
    const call = (name,args={}) => frameAI.call(name,args);
    const wait = async () => {
      await new Promise(r => setTimeout(r,140));
      await device.queue.onSubmittedWorkDone();
    };
    const issue = (x,y,deltaY) => {
      const e = new WheelEvent('wheel',{clientX:x,clientY:y,deltaY,bubbles:true,cancelable:true});
      if (canvas.dispatchEvent(e)) throw Error('Ignored wheel');
    };
    const cx = box.x + box.width/2, cy = box.y + box.height/2;
    const A = [cx-137,cy+52], B = [cx+106,cy-84], rows = [];
    device.pushErrorScope('validation');
    for (const x of [0,10000000.125]) {
      await call('scene.new');
      const {hash} = await call('mesh.create',{vertices:[-480,-480,0,480,-480,0,480,480,0,-480,480,0],indices:[0,2,1,0,3,2]});
      if (x) await call('transform.apply',{ids:[hash],position:[x,0,0]});
      await call('scene.select',{ids:[]});
      const camera = [0,0,1,0,0,x,0,0,x,0,-400,400];
      const reset = async () => {
        await call('view.set',{index:0,single:true,mode:'object',shading:'solid',camera});
        await wait();
      };
      await reset();
      const status = () => call('edit.history',{action:'status'});
      const start = await status();
      const project = async point => (await call('view.project',{point})).screen;
      const pick = async ([x,y]) => (await call('view.pick',{x,y})).point;
      const anchor = await pick(A), second = await pick(B);
      const diff = (p,q) => Math.hypot(...p.map((v,i)=>v-q[i]));
      if (!anchor || !second || Math.max(Math.abs(anchor[2]),Math.abs(second[2]))>.001 ||
          diff(await project(anchor), A)>.01 || diff(await project(second), B)>.01) throw Error('Invalid plane control');
      const sample = async () => {
        const view = (await call('scene.inspect')).view.camera;
        return {screen:await project([x,0,0]), eye:view.slice(8,11), scale:view[2]};
      };
      for (const [name,steps] of [
        ['same',[[A,120],[A,120],[A,-120]]],
        ['move',[[A,120],[A,120],[B,-120]]],
        ['reverse',[[A,-120],[A,-120],[B,120]]],
        ['closed',[[A,120],[B,120],[B,-120],[A,-120]]]
      ]) {
        await reset();
        let maxAnchorPx = 0, expected = [cx,cy], previous = 1;
        for (const [at,delta] of steps) {
          const world = await pick(at);
          issue(...at,delta);
          await wait();
          // In a plane parallel to the image each zoom scales all offsets about that tick's cursor.
          const {scale} = await sample();
          expected = expected.map((p,i) => at[i] + (p-at[i])*scale/previous);
          previous = scale;
          maxAnchorPx = Math.max(maxAnchorPx,diff(await project(world),at));
        }
        const serial = await sample();
        const oraclePx = diff(expected,serial.screen);
        await reset();
        for (const [at,delta] of steps) issue(...at,delta);
        await wait();
        const burst = await sample();
        rows.push({x,name,oraclePx,maxAnchorPx,serial,burst,screenPx:diff(serial.screen,burst.screen),eyeMm:diff(serial.eye,burst.eye)});
      }
      const end = await status();
      if (start.undoDepth!==end.undoDepth || start.redoDepth!==end.redoDepth) throw Error('Navigation changed history');
    }
    return {vendor,architecture,isFallbackAdapter,dpr:devicePixelRatio,box:[box.width,box.height],A,B,rows,
      validation:(await device.popErrorScope())?.message,zoomError:canvas.dataset.zoomError};
  });
  console.log(JSON.stringify(result));
  assert(result.vendor && result.isFallbackAdapter===false && result.dpr===1);
  assert.deepEqual(errors,[]);
  assert(!result.validation && !result.zoomError);
  assert(result.rows.some(r=>Math.abs(r.serial.scale-1)>.1),'Positive movement control');
  for (const row of result.rows) {
    assert(row.oraclePx < .01,'Serial movement disagrees with the projected plane');
    assert(row.maxAnchorPx < .01,'Single-tick anchor moved');
    assert(Math.abs(row.serial.scale-row.burst.scale) < 1e-9,'Wheel magnitude changed');
  }
  const changed = result.rows.filter(r=>!(r.screenPx < .01 && r.eyeMm < .01));
  assert.deepEqual(changed.map(r=>[r.name,r.x,r.screenPx,r.eyeMm]),[],'Pending pick changed the anchor sequence');
} finally { await session.close(); }
