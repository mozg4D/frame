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
      'commit', 'snapshot', 'checkpoint', 'framePruneRemovedMaterials', 'frameTrimUIUndo',
      'render', 'frameReadHierarchy', 'renderTree', 'visibleRows', 'frameBrowserRowHTML',
      'renderAttributes', 'frameSyncMaterialUV', 'syncHUD', 'refreshTabActions',
      'frameRefreshAnimationUI', 'frameSyncEngineVisibility', 'frameComputeEffectiveVisibility',
      'frameAuthoring', 'frameSyncMaterials', 'frameProgramNotifyChange', 'structuredClone'
    ]) wrap(window, key);
    for (const key of ['syncObjects', 'restorePolygonVersions', 'uiFrames', 'noteUIUndo',
      'syncMaterials', 'requestLibrary', 'draw']) wrap(window.frameEngine, key, 'engine.');
    const wasm = window.frameWasm;
    window.frameWasm = Object.create(wasm);
    undo.push(() => { window.frameWasm = wasm; });
    for (const key of ['preflightFieldWrites', 'hashOwnerFields', 'hashLayout'])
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
    'render', 'frameReadHierarchy', 'renderTree', 'frameBrowserRowHTML', 'renderAttributes',
    'frameSyncEngineVisibility', 'frameComputeEffectiveVisibility', 'frameAuthoring',
    'syncNativeObjects', 'installNativeRecords', 'reserveObjects', 'reservationPlan',
    'setVisibility', 'syncReplicas', 'drawGizmo', 'syncActiveCameraAutoStart',
    'frameSyncMaterials', 'settle', 'flush', 'read', 'write', 'bounded',
    '(garbage collector)', '(idle)', '(program)'
  ]);
  const parent = new Map(), names = new Map(), tally = {};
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
      seen.add(key);
      const row = tally[key] ??= {self: 0, inclusive: 0};
      row.inclusive++;
      if (id === sample) row.self++;
    }
  }
  return {totalSamples: samples.length, maxIntervalUs: Math.max(...timeDeltas), tally};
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

if (isMainModule(import.meta.url)) {
  await runBrowserSuite('author-field-breakdown-browser', [
    {id: 'authorFieldBreakdown', run: authorFieldBreakdown}
  ], {cli: true, headless: true});
}
