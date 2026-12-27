import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import vm from 'node:vm';
import {extractFunction} from './source-extract.mjs';
import {isMainModule} from './test-policy.mjs';

// Use a manual clock so a slow test machine cannot turn a held drag into
// released input. Actual browser presentation is covered by navigationLod.
export async function navigationLodCPU() {
  const source = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  const begin = source.indexOf('function createFrameMeter(');
  const code = ['draw', 'requestPatchLodFrame'].map(n => extractFunction(source, n, begin)).join('\n');
  const checks = [];
  function fixture() {
    let now = 100;
    const timers = [], frames = [];
    const gpu = {device: {queue: {onSubmittedWorkDone: () => Promise.resolve()}}};
    const space = {lodMotionUntil: 220};
    const env = {
      performance: {now: () => now}, scene: space, renderer: gpu, patchLodDelay: 120,
      surfaceProbeUI: {}, single: true, viewRevision: 0, splineLoadBatch: false,
      cameraFrameRequested: false, sceneFrameDirty: false, pendingFrame: null,
      drag: {navigated: true}, touchNavigation: null, wheelBusy: false,
      setTimeout(fn, ms) { timers.push({fn, at: now + ms}); return timers.length; },
      FrameViewWindows: {size: 0, frame: fn => frames.push(fn)},
    };
    vm.runInNewContext(code, env);
    return {env, space, gpu, timers, frames,
      request: () => env.requestPatchLodFrame(gpu, space, 120),
      advance(t) {
        now = t;
        while (timers.length && timers[0].at <= t) timers.shift().fn();
      }};
  }
  const check = (name, run) => { run(fixture()); checks.push({name, pass: true}); };
  for (const cause of ['scene', 'device', 'retired']) {
    check('No scheduled draw after replacing ' + cause, ({env, gpu, request, advance, frames}) => {
      request();
      if (cause === 'scene') env.scene = {};
      if (cause === 'device') env.renderer = {};
      if (cause === 'retired') gpu.dead = true;
      advance(240);
      assert.equal(frames.length, 0);
    });
  }
  check('Only the last motion deadline is observed', ({space, request, advance, frames, timers}) => {
    request();
    space.lodMotionUntil = 320;
    request();
    assert.equal(timers.length, 1);
    advance(240);
    assert.equal(frames.length, 0);
    advance(320);
    assert.equal(frames.length, 1);
    assert.equal(space.lodFrameTimer, 0);
  });
  check('Camera settlement does not create input or force a geometry draw',
    ({env, space, request, advance, frames}) => {
      request();
      advance(220);
      assert.equal(frames.length, 1);
      assert.equal(space.lodMotionUntil, 220, 'A held pointer must not rearm motion');
      assert.equal(env.sceneFrameDirty, false);
    });
  return {pass: true, checks};
}

if (isMainModule(import.meta.url)) {
  const {checks} = await navigationLodCPU();
  console.log('PASS navigation-lod-cpu (' + checks.length + ' checks)');
}
