import assert from 'node:assert/strict';
import {measureAuthorFields} from './author-fields-cost-browser.mjs';
import {isMainModule, runBrowserSuite} from './test-policy.mjs';

// Installed after fixture creation, on a different run from both the ordinary
// latency measurement and the V8 sampler. Synchronous intervals are inclusive.
function fieldHooks(start) {
  const slot = Symbol.for('Frame.B2.fieldHooks');
  if (!start) {
    const state = window[slot];
    state.restore();
    return {writes: state.writes, skipped: state.skipped};
  }
  const writes = [], skipped = [], undo = [];
  let active;
  function restore() {
    for (const f of undo.reverse()) f();
    delete window[slot];
  }
  function event({detail}) {
    if (detail.name !== 'fields.write') return;
    if (detail.state === 'start') active = {start: performance.now(), phases: {}};
    else if (active) {
      writes.push({ms: performance.now() - active.start, phases: active.phases});
      active = null;
    }
  }
  const timed = (fn, label) => function(...args) {
    if (!active) return Reflect.apply(fn, this, args);
    const entry = active, t = performance.now();
    const row = entry.phases[label] ??= {calls: 0, ms: 0, first: t - entry.start};
    try { return Reflect.apply(fn, this, args); }
    finally {
      const end = performance.now();
      row.calls++;
      row.ms += end - t;
      row.last = end - entry.start;
    }
  };
  function wrap(host, key, prefix = '') {
    const desc = host && Object.getOwnPropertyDescriptor(host, key);
    const label = prefix + key;
    if (typeof host?.[key] !== 'function' || (desc && !desc.configurable && !desc.writable)) {
      skipped.push(label);
      return;
    }
    Object.defineProperty(host, key, {
      configurable: desc?.configurable ?? true, writable: true, value: timed(host[key], label)
    });
    undo.push(() => desc ? Object.defineProperty(host, key, desc) : delete host[key]);
  }
  try {
    window[slot] = {restore, writes, skipped};
    window.addEventListener('frame-ai-call', event);
    undo.push(() => window.removeEventListener('frame-ai-call', event));
    for (const key of [
      'commit', 'snapshot', 'checkpoint', 'framePruneRemovedMaterials', 'frameTrimHistory',
      'render', 'frameReadHierarchy', 'renderTree', 'frameDrawBrowser', 'frameBrowserTarget',
      'renderAttributes', 'frameSyncMaterialUV', 'syncHUD', 'refreshTabActions',
      'frameRefreshAnimationUI', 'frameSyncEngineVisibility', 'frameComputeEffectiveVisibility',
      'frameAuthoring', 'frameSyncMaterials', 'frameProgramNotifyChange', 'structuredClone'
    ]) wrap(window, key);
    for (const key of ['syncObjects', 'restorePolygonVersions', 'uiFrames', 'releaseHostLeases',
      'syncMaterials', 'requestLibrary', 'draw']) wrap(window.frameEngine, key, 'engine.');
    const wasm = window.frameWasm;
    window.frameWasm = Object.create(wasm);
    undo.push(() => { window.frameWasm = wasm; });
    for (const key of ['preflightFieldWrites', 'hashOwnerFields', 'hashLayout', 'browserRows'])
      wrap(window.frameWasm, key, 'wasm.');
    const inner = document.getElementById('obInner');
    const html = Object.getOwnPropertyDescriptor(Element.prototype, 'innerHTML');
    if (inner && html?.set && !Object.hasOwn(inner, 'innerHTML')) {
      Object.defineProperty(inner, 'innerHTML', {configurable: true,
        get: html.get, set: timed(html.set, 'tree.innerHTML')});
      undo.push(() => { delete inner.innerHTML; });
    } else skipped.push('tree.innerHTML');
  } catch (error) {
    restore();
    throw error;
  }
}

function summarize(ms) {
  const a = [...ms].sort((x, y) => x - y);
  return {p50: a[Math.ceil(a.length * .5) - 1], p95: a[Math.ceil(a.length * .95) - 1], max: a.at(-1)};
}

function phaseChecks(traces, measured, {samples, warmup}) {
  const stride = warmup + samples + 1;
  assert.equal(traces.writes.length, 2 * stride);
  return ['noop', 'edit'].map((label, i) => {
    const rows = traces.writes.slice(i * stride + warmup, i * stride + warmup + samples);
    for (const {phases} of rows)
      for (const key of ['commit', 'checkpoint', 'render', 'frameSyncEngineVisibility'])
        assert.equal(phases[key]?.calls || 0, i, key + ' ' + label);
    const keys = new Set(rows.flatMap(r => Object.keys(r.phases)));
    const phases = Object.fromEntries([...keys].map(key => [key, {
      ...summarize(rows.map(r => r.phases[key]?.ms || 0)),
      calls: rows.reduce((n, r) => n + (r.phases[key]?.calls || 0), 0)
    }]));
    const total = measured.find(r => r.name.endsWith('-' + label)).ms;
    const worstIndex = total.values.indexOf(total.max);
    console.log('Hooks', label, 'inclusive p50/p95/max ms, calls over all samples', phases);
    return {name: 'Hooks ' + label, pass: true, phases, worstIndex, rows, skipped: traces.skipped};
  });
}

// Count sampled stacks. Keep names only from this list and omit URLs, source
// paths and profile payloads. A nested sample may belong to several callers.
function profileSummary({nodes, samples, timeDeltas}) {
  assert.ok(samples?.length > 0);
  const focus = new Set([
    'commit', 'snapshot', 'openSnapshot', 'checkpoint', 'encode', 'decode', 'copyJson',
    'render', 'frameReadHierarchy', 'renderTree', 'frameDrawBrowser', 'frameBrowserTarget', 'browserRows', 'renderAttributes',
    'frameSyncEngineVisibility', 'frameComputeEffectiveVisibility', 'frameAuthoring',
    'syncNativeObjects', 'installNativeRecords', 'reserveObjects', 'reservationPlan',
    'setVisibility', 'syncReplicas', 'drawGizmo', 'syncActiveCameraAutoStart',
    'syncPoseWorld', 'frameTargetRows', 'updateSceneBounds', 'objectDescendants',
    'objectBoundsUnion', 'objectSelectionBounds', 'nodeBounds', 'worldPerPixel',
    'objectWorld', 'cloudBounds', 'pluginBounds', 'splineBounds', 'replicaAuthoringIndexes',
    'frameSyncMaterials', 'settle', 'flush', 'read', 'write', 'bounded',
    '(garbage collector)', '(idle)', '(program)'
  ]);
  const parent = new Map(), names = new Map(), tally = {}, underSyncReplicas = {};
  for (const {id, children, callFrame: {functionName, url}} of nodes) {
    for (const child of children || []) parent.set(child, id);
    if (focus.has(functionName)) names.set(id, functionName);
    else if (url?.startsWith('wasm:')) names.set(id, 'WASM');
  }
  for (const sample of samples) {
    const seen = new Set();
    for (let id = sample; id !== undefined; id = parent.get(id)) {
      const key = names.get(id);
      if (!key || seen.has(key)) continue;
      if (key === 'syncReplicas')
        for (const label of seen) underSyncReplicas[label] = (underSyncReplicas[label] || 0) + 1;
      seen.add(key);
      const row = tally[key] ??= {self: 0, inclusive: 0};
      row.inclusive++;
      if (id === sample) row.self++;
    }
  }
  return {totalSamples: samples.length, maxIntervalUs: Math.max(...timeDeltas), tally, underSyncReplicas};
}

async function sampledPass(page, run) {
  const cdp = await page.context().newCDPSession(page);
  const metrics = async () => Object.fromEntries((await cdp.send('Performance.getMetrics')).metrics
    .map(({name, value}) => [name, value]));
  try {
    await cdp.send('Performance.enable');
    await cdp.send('Profiler.enable');
    const interval = 250;
    await cdp.send('Profiler.setSamplingInterval', {interval});
    const before = await metrics();
    await cdp.send('Profiler.start');
    await run();
    const {profile} = await cdp.send('Profiler.stop'), after = await metrics();
    const delta = {};
    for (const key of ['LayoutCount', 'RecalcStyleCount', 'LayoutDuration', 'RecalcStyleDuration',
      'ScriptDuration', 'TaskDuration']) {
      if (key in before && key in after) delta[key] = after[key] - before[key];
    }
    const summary = profileSummary(profile);
    console.log('V8 whole pass including warmups', summary, 'CDP counts and seconds', delta);
    return {name: 'V8 sampled stacks', pass: true, intervalUs: interval, delta, ...summary};
  } finally { await cdp.detach(); }
}

export async function authorFieldBreakdown(page) {
  assert.equal(await page.evaluate(() => devicePixelRatio), 1);
  const options = {family: 'fields', size: 128, samples: 20, warmup: 3, clean: true};
  const checks = [{name: '128 fields, independent passes', pass: true, options,
    viewport: page.viewportSize(), browser: page.context().browser().version(),
    core: await page.evaluate(() => frameWasm.coreSourceId)}];
  const setup = () => page.evaluate(measureAuthorFields, {...options, setupOnly: true});
  const run = preparedOwners => page.evaluate(measureAuthorFields, {...options, preparedOwners});

  console.log('Ordinary field completions');
  const ordinary = await run(await setup());
  for (const row of ordinary) {
    console.log(row.name, 'p50/p95/max ms', row.ms.p50, row.ms.p95, row.ms.max);
    checks.push(row);
  }
  console.log('Synchronous phases on a fresh fixture');
  const owners = await setup();
  let measured, traces;
  await page.evaluate(fieldHooks, true);
  try { measured = await run(owners); }
  finally { traces = await page.evaluate(fieldHooks, false); }
  checks.push(...measured.map(r => ({...r, name: 'Instrumented ' + r.name})),
    ...phaseChecks(traces, measured, options));

  console.log('V8 sample counts on a third fixture');
  const sampled = await setup();
  checks.push(await sampledPass(page, () => run(sampled)));
  return {checks};
}

// Record no source locations or raw traces. Measure the native reads and tree
// replacement on an independent fixture with the normal call path intact.
function installLayoutMarks(start) {
  const key = Symbol.for('Frame.B2.layout'), prefix = 'F27B2.';
  if (!start) {
    const {rows, restore} = window[key];
    restore();
    return rows;
  }
  const undo = [], rows = [], marks = [];
  let row;
  function mark(id) {
    const name = prefix + id;
    performance.mark(name);
    marks.push(name);
  }
  function event({detail}) {
    if (detail.name !== 'fields.write') return;
    if (detail.state === 'start') {
      row = {id: String(rows.length), reads: [], sets: [], widths: []};
      rows.push(row);
      mark(row.id + '.start');
    } else if (row) {
      mark(row.id + '.end');
      row = null;
    }
  }
  function hook(target, property, op, list) {
    let host = target, descriptor;
    while (host && !(descriptor = Object.getOwnPropertyDescriptor(host, property)))
      host = Object.getPrototypeOf(host);
    const fn = descriptor?.[op];
    if (typeof fn !== 'function' || host === target && !descriptor.configurable)
      throw Error('Cannot measure ' + property);
    Object.defineProperty(target, property, {...descriptor, configurable: true, [op]: function(...args) {
      if (!row) return Reflect.apply(fn, this, args);
      const item = {id: row.id + '.' + list + row[list].length};
      row[list].push(item);
      mark(item.id + '.start');
      const t = performance.now();
      try { return Reflect.apply(fn, this, args); }
      finally {
        item.ms = performance.now() - t;
        mark(item.id + '.end');
        if (list !== 'sets') {
          const stack = new Error().stack || '';
          item.stack = ['worldPerPixel', 'nodeBounds', 'objectSelectionBounds', 'objectBoundsUnion',
            'syncPoseWorld', 'syncReplicas', 'syncNativeObjects', 'drawGizmo', 'frameSyncEngineVisibility',
            'frameDrawBrowser', 'renderTree', 'frameReadHierarchy', 'renderAttributes', 'syncHUD']
            .filter(name => stack.includes(name + ' ('));
        }
      }
    }});
    undo.push(() => host === target ? Object.defineProperty(target, property, descriptor) : delete target[property]);
  }
  function restore() {
    for (const f of undo.reverse()) f();
    for (const name of marks) performance.clearMarks(name);
    delete window[key];
  }
  try {
    window[key] = {rows, restore};
    window.addEventListener('frame-ai-call', event);
    undo.push(() => window.removeEventListener('frame-ai-call', event));
    hook(HTMLCanvasElement.prototype, 'clientHeight', 'get', 'reads');
    hook(document.getElementById('obInner'), 'innerHTML', 'set', 'sets');
    hook(document.getElementById('obScroll'), 'clientWidth', 'get', 'widths');
  } catch (error) {
    restore();
    throw error;
  }
}

function layoutSummary(events, rows, {samples, warmup}) {
  const stride = samples + warmup + 1;
  assert.equal(rows.length, 2 * stride);
  const recorded = rows.slice(stride + warmup, stride + warmup + samples);
  const marks = new Map(events.filter(e => e.name.startsWith('F27B2.')).map(e => [e.name.slice(6), e]));
  const work = events.filter(e => e.name === 'Layout' || e.name === 'UpdateLayoutTree');
  const interval = id => {
    const a = marks.get(id + '.start'), b = marks.get(id + '.end');
    assert.ok(a && b && b.ts >= a.ts && a.tid === b.tid && a.pid === b.pid, 'Missing timeline interval ' + id);
    return work.filter(e => a.tid === e.tid && a.pid === e.pid && a.ts <= e.ts && e.ts + e.dur <= b.ts);
  };
  const summarizeWork = groups => Object.fromEntries(['Layout', 'UpdateLayoutTree'].map(name => {
    const ms = groups.map(group => group.reduce((n, e) => n + (e.name === name ? e.dur / 1000 : 0), 0));
    return [name, {...summarize(ms), totalMs: ms.reduce((s, x) => s + x, 0),
      count: groups.flat().filter(e => e.name === name).length}];
  }));
  const summary = {call: summarizeWork(recorded.map(r => interval(r.id)))};
  for (const [label, part] of [['canvasHeight', 'reads'], ['treeWidth', 'widths'], ['treeHTML', 'sets']]) {
    const items = recorded.flatMap(r => r[part]);
    const stacks = {};
    for (const {stack} of items) if (stack) {
      const label = stack.join(' <- ') || 'other';
      stacks[label] = (stacks[label] || 0) + 1;
    }
    summary[label] = {
      count: items.length, stacks,
      ms: summarize(recorded.map(r => r[part].reduce((sum, item) => sum + item.ms, 0))),
      ...summarizeWork(recorded.map(r => r[part].flatMap(item => interval(item.id))))
    };
  }
  return summary;
}

async function layoutPass(page, run, options) {
  const cdp = await page.context().newCDPSession(page);
  const events = [];
  cdp.on('Tracing.dataCollected', ({value}) => {
    for (const {name, pid, tid, ts, dur, ph} of value)
      if (name?.startsWith('F27B2.') || ph === 'X' && (name === 'Layout' || name === 'UpdateLayoutTree'))
        events.push({name, pid, tid, ts, dur});
  });
  try {
    await cdp.send('Tracing.start', {categories: 'blink.user_timing,devtools.timeline', transferMode: 'ReportEvents'});
    let rows;
    try {
      await page.evaluate(installLayoutMarks, true);
      try { await run(); }
      finally { rows = await page.evaluate(installLayoutMarks, false); }
    } finally {
      const ended = new Promise(resolve => cdp.once('Tracing.tracingComplete', resolve));
      await cdp.send('Tracing.end');
      const {dataLossOccurred} = await ended;
      assert.ok(!dataLossOccurred, 'Lost layout trace events');
    }
    return layoutSummary(events, rows, options);
  } finally { await cdp.detach(); }
}

export async function authorFieldLayout(page) {
  assert.equal(await page.evaluate(() => devicePixelRatio), 1);
  const options = {family: 'fields', size: 128, samples: 20, warmup: 3, clean: true};
  const checks = [{name: '128 field layout controls', pass: true, options, viewport: page.viewportSize(),
    browser: page.context().browser().version(), core: await page.evaluate(() => frameWasm.coreSourceId)}];
  for (const selected of [true, false]) {
    const label = selected ? 'Selected group' : 'No selection';
    console.log(label, 'independent completion, layout and V8 passes');
    const prepare = async () => {
      const preparedOwners = await page.evaluate(measureAuthorFields, {...options, setupOnly: true});
      const ids = selected ? [preparedOwners.at(-1)] : [];
      assert.deepEqual(await page.evaluate(async ids => {
        await frameAI.call('scene.select', {ids});
        return (await frameAI.call('scene.inspect')).selection.objects;
      }, ids), ids);
      return () => page.evaluate(measureAuthorFields, {...options, preparedOwners});
    };
    const run = await prepare();
    for (const row of await run()) {
      console.log(label, row.name, 'ordinary p50/p95/max ms', row.ms.p50, row.ms.p95, row.ms.max);
      checks.push({...row, name: label + ' ' + row.name});
    }
    const layout = await layoutPass(page, await prepare(), options);
    console.log(label, 'layout inside measured edits', JSON.stringify(layout));
    checks.push({name: label + ' layout', pass: true, layout});
    const cpu = await sampledPass(page, await prepare());
    checks.push({...cpu, name: label + ' ' + cpu.name});
  }
  return {checks};
}

if (isMainModule(import.meta.url)) {
  await runBrowserSuite('author-field-breakdown-browser', [
    {id: 'authorFieldBreakdown', run: authorFieldBreakdown},
    {id: 'authorFieldLayout', run: authorFieldLayout}
  ], {cli: true, headless: true});
}
