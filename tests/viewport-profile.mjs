// Run from the target Git checkout. Use --headless --dir=<private-scratch> --scene=assembly
// with --create once on the baseline, then omit --create. Other scenes are far, plate and heavy.
// For dense, create the fixture on a checkout containing navigation-input-browser.mjs.
// Use --counters separately for draw calls and mesh iterator starts. Use --burst for back-to-back wheel packets.
// Optional --root=<release directory> --core=<expected source ID> --gestures=wheel --hz=60|120.
// Wheel matches end at the first geometry submission after the next observed zoom update.
// Each ms array is p50, p95, p99, max. No swap timing is inferred for an event missing Chrome feedback.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {assembly, plate} from './viewport-assembly.mjs';

const arg = key => process.argv.find(s => s.startsWith('--' + key + '='))?.slice(key.length + 3);
const burst = process.argv.includes('--burst'), hz = Number(arg('hz') || 0);
const gestures = arg('gestures') || 'all', directory = resolve(arg('root') || '.');
assert(['all','wheel'].includes(gestures) && [0,60,120].includes(hz) && !(hz && burst));
const scene = arg('scene') || 'assembly', mode = arg('mode') || 'solid-isoparms', dir = arg('dir');
const counters = process.argv.includes('--counters'), create = process.argv.includes('--create');
assert(dir && process.argv.includes('--headless') && ['assembly','far','plate','heavy','dense'].includes(scene));
assert(['solid','solid-wire','solid-isoparms','wireframe','isoparms'].includes(mode));
const {launch, ready} = await import(pathToFileURL(resolve('tools/browser.mjs')));
const sha = data => createHash('sha256').update(data).digest('hex');
const distribution = list => {
  const sorted = list.slice().sort((a,b) => a - b);
  return {n: list.length, ms: [.5,.95,.99,1].map(p => list.length ? +sorted[Math.ceil(p * list.length) - 1].toFixed(3) : null)};
};
const session = await launch({headless: true, isolated: true, directory});
const {page, browser, url} = session;
const call = (n,a = {}) => page.evaluate(([n,a]) => frameAI.call(n,a), [n,a]);
const errors = [];
page.on('pageerror', e => errors.push(e.message));

function installCounters() {
  const bundleSize = new WeakMap(), encoded = new WeakMap();
  let count;
  window.resetCounts = () => (count = {meshIterations: 0, bundles: 0, directDraws: 0, bundledDraws: 0, unknownBundles: 0});
  window.resetCounts();
  const wrap = (proto, key, fn) => {
    const original = proto[key];
    if (original) proto[key] = function(...args) {
      const result = original.apply(this, args);
      fn(this, args, result);
      return result;
    };
  };
  for (const key of ['createBuffer','createTexture','createBindGroup','createRenderBundleEncoder','createCommandEncoder'])
    wrap(GPUDevice.prototype, key, () => { count[key] = (count[key] || 0) + 1; });
  wrap(GPUQueue.prototype, 'writeBuffer', () => { count.writes = (count.writes || 0) + 1; });
  for (const k of ['draw','drawIndexed','drawIndirect','drawIndexedIndirect']) {
    wrap(GPURenderPassEncoder.prototype, k, () => count.directDraws++);
    wrap(GPURenderBundleEncoder.prototype, k, enc => encoded.set(enc, (encoded.get(enc) || 0) + 1));
  }
  wrap(GPURenderBundleEncoder.prototype, 'finish', (enc, args, bundle) => bundleSize.set(bundle, encoded.get(enc) || 0));
  wrap(GPURenderPassEncoder.prototype, 'executeBundles', (_, [bundles]) => {
    for (const b of bundles) {
      count.bundles++;
      if (bundleSize.has(b)) count.bundledDraws += bundleSize.get(b);
      else count.unknownBundles++;
    }
  });
}

function watch({root, lod, counters}) {
  const r = frameEngine.renderer, s = frameEngine.scene, el = document.querySelector('#frame-engine-canvas');
  const fp = s.meshes.find(m => m.hashId === lod && !m.replicaMatrix)?.fastPatch;
  const authors = s.meshes.filter(m => !m.replicaMatrix);
  const memory = document.querySelector('#frame-engine-memory');
  let frames, inputs, timings, count, transforms, anchors;
  const state = () => ({revision: s.topologyRevision, tier: fp?.activeLod,
    triangles: s.triangleCount, buffers: +memory.dataset.bufferBytes, targets: +memory.dataset.targetBytes,
    heap: performance.memory?.usedJSHeapSize, origin: [...s.center], geometry: r.geometryFrames,
    versions: authors.map(m => [m.geometryRevision, m.poseRevision])});
  const list = s.meshes;
  if (counters) {
    const iter = list[Symbol.iterator];
    Object.defineProperty(list, Symbol.iterator, {configurable: true, value() {
      count.meshIterations++;
      return iter.call(this);
    }});
  }
  const start = () => {
    count = counters ? window.resetCounts() : {};
    frames = []; inputs = []; anchors = []; timings = new Map(); transforms = 0;
    return state();
  };
  const input = e => { if (e.isTrusted) inputs.push([performance.now(), e.type, e.clientX, e.clientY, e.deltaY || 0]); };
  for (const type of ['pointermove','wheel']) window.addEventListener(type, input, true);
  window.addEventListener('frame-engine-transform', () => transforms++);
  new MutationObserver(records => {
    if (records.some(a => a.attributeName === 'data-zoom-screen')) anchors.push([performance.now(),inputs.length]);
    const raw = r.lastFrameRaw;
    if (raw && records.some(a => a.attributeName === 'data-frame-timing')) timings.set(raw.id, raw);
    if (records.some(a => a.attributeName === 'data-hover') && JSON.parse(el.dataset.gpuPasses).geometry)
      frames.push([performance.now(), JSON.parse(el.dataset.hover).presentations, s.topologyRevision, fp?.activeLod, anchors.length]);
  }).observe(el, {attributeFilter: ['data-hover','data-frame-timing','data-zoom-screen']});
  window.profile = {start, state, read: () => ({frames, inputs, anchors, timings: [...timings.values()], count,
    sameList: frameEngine.scene === s && s.meshes === list, transforms, errors: [el.dataset.zoomError, el.dataset.frameTimingError].filter(Boolean)})};
  return {state: {...start(), versions: undefined}, owners: s.meshes.filter(m => !m.replicaMatrix).length, slots: s.meshes.length,
    selectedRoot: root, stamps: r.device.features.has('timestamp-query')};
}

// Compare the raster and owner-local face IDs independently of publication order.
async function picture(classified) {
  const {renderer: r, scene: s} = frameEngine;
  const {device, width, height} = r;
  const stride = Math.ceil(width / 64) * 256, size = stride * height;
  const read = device.createBuffer({size: size * 2, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
  const digest = async data => Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', data)),
    n => n.toString(16).padStart(2,'0')).join('');
  try {
    const e = device.createCommandEncoder();
    const targets = classified ? [r.cachedColor,r.triangleIds] : [r.cachedColor];
    for (const [i, texture] of targets.entries())
      e.copyTextureToBuffer({texture}, {buffer: read, offset: i*size, bytesPerRow: stride}, [width,height]);
    device.queue.submit([e.finish()]);
    await read.mapAsync(GPUMapMode.READ);
    const data = read.getMappedRange(), words = new Uint32Array(data,size);
    const color = await digest(new Uint8Array(data,0,size));
    if (!classified) {
      const pixels = new Uint32Array(data,0,size/4);
      if (pixels.every(v => v === pixels[0])) throw Error('Empty Solid raster');
      return {color, sample:{x: width/2+.5,y: height/2+.5}, triangles:s.triangleCount, origin:[...s.center]};
    }
    const raw = await digest(words);
    const order = s.meshes.filter(m => !m.replicaMatrix).map(m => m.hashId);
    const rows = s.meshes.map(m => ({key: JSON.stringify([m.hashId,m.replicaSource?.hashId,m.replicaMatrix]),
      base: m.faceBase, n: m.triangleCount})).sort((a,b) => a.key < b.key ? -1 : a.key > b.key ? 1 : 0);
    let offset = 0, best = Infinity, sample, hits = 0;
    const remap = new Uint32Array(s.triangleCount+1);
    for (const row of rows) for (let i = 1; i <= row.n; i++) remap[row.base+i] = ++offset;
    for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) {
      const index = y*stride/4+x, id = words[index];
      if (!id) continue;
      if (!remap[id]) throw Error('Out-of-range face ID');
      words[index] = remap[id];
      hits++;
      const d = (x-width/2)**2 + (y-height/2)**2;
      if (d < best) { best = d; sample = {x:x+.5, y:y+.5}; }
    }
    return {color, raw, canonical: await digest(words), order: await digest(new TextEncoder().encode(order.join(','))),
      sample, hits, triangles: s.triangleCount, origin: [...s.center]};
  } finally { read.destroy(); }
}

async function fixture() {
  const path = join(dir, scene + '.hash'), meta = join(dir, scene + '.json');
  if (create) {
    await mkdir(dir, {recursive: true});
    let f;
    if (scene === 'dense') {
      const {navigationFixture} = await import(pathToFileURL(resolve('tests/navigation-input-browser.mjs')));
      const {nested,src,base64} = await page.evaluate(navigationFixture,{dense:true});
      f = {root:nested,lod:src,base64};
    } else if (scene === 'assembly' || scene === 'far') f = await assembly(page, scene === 'far');
    else f = await plate(scene === 'heavy' ? 1024 : 360);
    const bytes = f.bytes || Buffer.from(f.base64, 'base64');
    await writeFile(path, bytes, {flag: 'wx'});
    await writeFile(meta, JSON.stringify({root: f.root, lod: f.lod, digest: sha(bytes)}), {flag: 'wx'});
  }
  const info = JSON.parse(await readFile(meta, 'utf8'));
  assert.equal(sha(await readFile(path)), info.digest);
  await page.route(url + '/lab-scene.hash', req => req.fulfill({path, contentType: 'application/octet-stream'}));
  await call('scene.open', {url: url + '/lab-scene.hash'});
  return info;
}

// Chromium compositor feedback. Match only input events carrying both endpoints.
// This measures browser presentation, not physical delivery by the monitor.
async function trace() {
  const cdp = await browser.newBrowserCDPSession(), display = [], latency = [], marks = new Map(), pipeline = new Map();
  cdp.on('Tracing.dataCollected', ({value}) => {
    for (const e of value) {
      if (e.name === 'Display::FrameDisplayed') display.push(e.ts / 1000);
      if (e.name.startsWith('f27-')) marks.set(e.name, e.ts / 1000);
      if (e.name === 'PipelineReporter' && e.args.frame_reporter?.state) {
        const info = e.args.frame_reporter;
        pipeline.set([info.layer_tree_host_id,info.frame_source,info.frame_sequence].join('/'), [e.ts/1000,info.state]);
      }
      if (!['InputLatency::MouseMove','InputLatency::MouseWheel'].includes(e.name)) continue;
      const parts = e.args.chrome_latency_info?.component_info || [];
      const at = key => parts.find(p => p.component_type === 'COMPONENT_INPUT_EVENT_LATENCY_' + key)?.time_us;
      const start = at('ORIGINAL'), end = at('FRAME_SWAP');
      if (start && end && end >= start) latency.push([start/1000, (end-start)/1000, e.name]);
    }
  });
  await cdp.send('Tracing.start', {categories: 'benchmark,input,latencyInfo,blink.user_timing,cc,viz', options: 'record-continuously'});
  return async () => {
    const done = new Promise(resolve => cdp.once('Tracing.tracingComplete', resolve));
    await cdp.send('Tracing.end');
    const result = await done;
    await cdp.detach();
    assert(!result.dataLossOccurred);
    display.sort((a,b) => a-b);
    return run => {
      const begin = marks.get('f27-' + run.tag), end = marks.get('f27-' + run.tag + '-end');
      assert(end > begin);
      const times = display.filter(t => t >= begin && t <= end + 35);
      const gaps = times.slice(1).map((t,i) => t - times[i]);
      const kind = run.tag.startsWith('wheel') ? 'InputLatency::MouseWheel' : 'InputLatency::MouseMove';
      run.display = distribution(gaps);
      run.over25 = gaps.filter(ms => ms > 25).length;
      run.drops = [...pipeline.values()].filter(([t,s]) => t >= begin && t <= end && s === 'STATE_DROPPED').length;
      run.inputToSwap = distribution(latency.filter(([t,,name]) => name === kind && t >= begin && t <= end).map(row => row[1]));
    };
  };
}

const settle = async () => {
  await page.waitForTimeout(300);
  await page.waitForFunction(() => {
    const s = frameEngine.scene;
    return !s.lodFrameTimer && !s.checkPatchLod && !(s.lodMotionUntil > performance.now()) && !frameEngine.renderer.wheelSurfacePick;
  }, null, {timeout: 8000});
  await page.evaluate(() => frameEngine.renderer.device.queue.onSubmittedWorkDone());
};
try {
  await ready(page);
  await page.evaluate(() => { window.frameDatasetDiagnostics = true; });
  const adapter = await page.evaluate(() => {
    const d = frameEngine.renderer.device, a = d.adapterInfo;
    d.pushErrorScope('validation');
    return {vendor:a.vendor, architecture:a.architecture, fallback:a.isFallbackAdapter, dpr:devicePixelRatio};
  });
  assert(adapter.vendor && adapter.fallback === false && adapter.dpr === 1 && !/software|swiftshader|llvmpipe/i.test(JSON.stringify(adapter)));
  if (counters) await page.evaluate(installCounters);
  const {root,lod,digest} = await fixture();
  await call('scene.select', {ids: [root], mode: 'object'});
  const near = (await call('view.set', {index: 0, single: true, focus: scene === 'dense' ? lod : root, shading: mode})).camera;
  await settle();
  const box = await page.locator('#frame-engine-canvas').boundingBox();
  const mouse = page.mouse, x = Math.round(box.x + .61 * box.width), y = Math.round(box.y + .36 * box.height);
  await mouse.move(x, y);
  const checkpoint = async name => {
    await call('view.set', {index:0, camera: near});
    await settle();
    // Plain Solid omits the line-classification target. Use its color and live ray pick.
    const snap = await page.evaluate(picture, mode !== 'solid');
    if (mode !== 'solid') assert(snap.hits && snap.sample);
    const {point} = await call('view.pick', {x:box.x+snap.sample.x,y:box.y+snap.sample.y});
    assert(point?.length === 3 && point.every(Number.isFinite));
    console.log(JSON.stringify({name,...snap,point}));
  };
  if (mode.startsWith('solid')) await checkpoint('before');
  const warm = await call('diagnostics.frame', {frames: 8});
  if (arg('core')) assert.equal(warm.coreSourceId,arg('core'));
  const base = await page.evaluate(watch, {root, lod, counters});
  console.log(JSON.stringify({scene,mode,digest,index:sha(await readFile(join(directory,'index.html'))),coreSourceId:warm.coreSourceId,adapter,browser:browser.version(),box,counters,burst,base,near,warm:warm.frames.length}));
  assert(base.state.triangles > 0);
  const move = async (dx,dy,steps) => mouse.move(x+dx,y+dy,{steps});
  const wheel = burst || hz ? await page.context().newCDPSession(page) : null;
  const runs = [];
  const stop = counters ? null : await trace();
  const mark = name => page.evaluate(key => performance.mark('f27-' + key).startTime, name);
  for (let pass = 0; pass < (counters ? 1 : 2); pass++) {
    for (const [name,button] of [['orbit','left'],['pan','middle'],['zoom','right'],['wheel',null]]) {
      if (button && gestures === 'wheel') continue;
      await call('view.set', {index: 0, camera: near});
      await mouse.move(x,y);
      await settle();
      const before = await page.evaluate(() => profile.start());
      const tag = name + pass;
      if (button) {
        await mouse.down({button});
        await page.waitForTimeout(80);
      }
      const begin = await mark(tag), feed = [];
      if (button) {
        await move(96,40,16);
        await move(32,-24,12);
      } else if (hz) {
        const jobs = [], start = performance.now();
        for (let i = 0; i < hz; i++) {
          const delay = start + i * (1000/hz) - performance.now();
          if (delay > 0) await new Promise(r => setTimeout(r,delay));
          feed.push(performance.now() - start);
          jobs.push(wheel.send('Input.dispatchMouseEvent',{type:'mouseWheel',x,y,deltaX:0,
            deltaY:(i < hz/2 ? 1 : -1) * (hz === 60 ? 138 : 69)}));
        }
        await Promise.all(jobs);
      } else {
        for (const sign of [1,-1]) {
          if (wheel) await Promise.all(Array.from({length:16}, () => wheel.send('Input.dispatchMouseEvent',
            {type:'mouseWheel', x, y, deltaX:0, deltaY:sign*260})));
          else for (let i = 0; i < 16; i++) await mouse.wheel(0,sign*260);
        }
      }
      const end = await mark(tag + '-end');
      await page.waitForTimeout(320);
      const held = await page.evaluate(() => profile.state());
      await page.waitForTimeout(620);
      const rest = await page.evaluate(() => profile.state());
      if (button) await mouse.up({button});
      await settle();
      const {frames,inputs,anchors,timings,count,sameList,transforms,errors} = await page.evaluate(() => profile.read());
      assert(sameList && !transforms && !errors.length && inputs.length && frames.length);
      const camera = (await call('view.set',{index:0})).camera;
      const active = frames.filter(f => f[0] >= begin && f[0] <= end + 35);
      const ids = new Set(active.map(f => f[1]));
      const samples = timings.filter(t => ids.has(t.id));
      const gaps = active.slice(1).map((f,i) => f[0] - active[i][0]);
      const submit = inputs.map(input => active.find(f => f[0] >= input[0])?.[0] - input[0]).filter(Number.isFinite);
      const result = {tag, n: inputs.length, frames: active.length, cpu: distribution(samples.map(t => t.cpuMs)),
        gpu: base.stamps ? distribution(samples.map(t => t.gpuMs)) : null, submissions: distribution(gaps),
        inputToSubmit: distribution(submit), extraHeld: rest.geometry - held.geometry,
        tiers: [...new Set(frames.map(f => f[3]))], revisions: rest.revision - before.revision,
        changedAuthors: rest.versions.filter((v,i) => v.some((n,j) => n !== before.versions[i][j])).length,
        eye: camera.slice(8,11), buffers: rest.buffers, heap: rest.heap, count: counters ? count : undefined,
        inputDigest: sha(JSON.stringify(inputs.map(i => i.slice(1))))};
      if (!button) {
        const applied = [], anchored = [], waits = [], packets = [];
        let j = 0, f = 0;
        for (const [i,input] of inputs.entries()) {
          if (input[1] !== 'wheel') continue;
          packets.push(input);
          while (j < anchors.length && anchors[j][1] <= i) j++;
          if (j === anchors.length) continue;
          while (f < frames.length && frames[f][4] <= j) f++;
          if (f === frames.length) continue;
          applied.push(frames[f][0] - input[0]);
          anchored.push(anchors[j][0] - input[0]);
          waits.push(frames[f][0] - anchors[j][0]);
        }
        const gaps = a => distribution(a.slice(1).map((v,i) => v-a[i]));
        result.updates = anchors.length;
        result.hz = hz;
        result.delivery = gaps(packets.map(p => p[0]));
        result.feed = gaps(feed);
        result.changedFrameGap = gaps(frames.filter((r,i) => r[4] > (frames[i-1]?.[4] || 0)).map(f => f[0]));
        result.matchedInputCount = applied.length;
        result.toAnchor = distribution(anchored);
        result.anchorToSubmit = distribution(waits);
        result.applied = distribution(applied);
        result.deltas = packets.map(i => i[4]);
        result.ratio = camera[2] / near[2];
      }
      runs.push(result);
    }
  }
  await wheel?.detach();
  const attach = await stop?.();
  for (const run of runs) {
    attach?.(run);
    console.log(JSON.stringify(run));
  }
  for (const ids of [[],[root]]) {
    await call('scene.select', {ids,mode:'object'});
    await settle();
    assert.deepEqual((await call('scene.inspect')).selection.objects, ids);
  }
  if (mode.startsWith('solid')) await checkpoint('restored');
  const far = near.slice();
  far[8] += 500000.25;
  for (const [name,camera] of [['distant',far],['return',near]]) {
    await page.evaluate(() => profile.start());
    await call('view.set', {index:0, camera});
    await settle();
    const {state, count} = await page.evaluate(() => ({state:profile.state(),count:profile.read().count}));
    const actual = (await call('view.set',{index:0})).camera;
    assert.deepEqual(actual.slice(0,12),camera.slice(0,12));
    console.log(JSON.stringify({name, tier:state.tier, triangles:state.triangles, center:state.origin, eye:actual.slice(8,11),
      buffers:state.buffers, count:counters ? count : undefined}));
  }
  if (mode.startsWith('solid')) await checkpoint('recentered');
  assert.deepEqual(errors, []);
  assert.equal(await page.evaluate(async () => (await frameEngine.renderer.device.popErrorScope())?.message || null), null);
} finally {
  await session.close();
}
