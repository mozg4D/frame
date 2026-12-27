import assert from 'node:assert/strict';
import {isMainModule, runBrowserSuite} from './test-policy.mjs';

// Synthetic workload, independent of a user's project. Keep driver round trips,
// fixture updates and receipt checks outside the public call measurement.
async function measure({family, size, samples, warmup}) {
  const call = (name, args = {}) => frameAI.call(name, args);
  const check = (condition, message) => { if (!condition) throw Error(message); };
  const stats = values => {
    const sorted = [...values].sort((a, b) => a - b);
    const percentile = p => sorted[Math.ceil(sorted.length * p) - 1];
    return {p50: percentile(.5), p95: percentile(.95), max: sorted.at(-1), values};
  };
  // Capture one additional operation. Nested durations are inclusive, never
  // summed. Descriptor maps and structured clones count specific allocations,
  // not the process's entire JS or WASM heap.
  async function trace(name, input) {
    const counters = {}, restore = [], wasm = window.frameWasm;
    const wrap = (host, key, label = key) => {
      const original = host[key], descriptor = Object.getOwnPropertyDescriptor(host, key);
      const row = counters[label] = {calls: 0, ms: 0};
      Object.defineProperty(host, key, {configurable: !descriptor || descriptor.configurable, writable: true, value(...args) {
        const t = performance.now();
        try { return Reflect.apply(original, this, args); }
        finally {
          row.calls++;
          row.ms += performance.now() - t;
          const input = args.at(-1);
          if (ArrayBuffer.isView(input)) row.inputBytes = (row.inputBytes || 0) + input.byteLength;
        }
      }});
      restore.push(() => descriptor ? Object.defineProperty(host, key, descriptor) : delete host[key]);
    };
    try {
      window.frameWasm = Object.create(wasm);
      for (const key of ['authorValidateText', 'validateFieldText', 'authorValidate', 'authorPlanReplace', 'preflightFieldWrites'])
        wrap(window.frameWasm, key);
      for (const key of ['structuredClone', 'snapshot', 'checkpoint', 'commit', 'render', 'frameSyncEngineVisibility'])
        wrap(window, key);
      wrap(Object, 'getOwnPropertyDescriptors');
      const result = await call(name, input);
      return {counters, result};
    } finally {
      for (const undo of restore.reverse()) undo();
      window.frameWasm = wasm;
    }
  }
  const cases = [];
  async function sample(label, name, prepare, verify) {
    const times = [], dispatch = [], completion = [];
    let start, end, cold, heapPeak = 0;
    const event = ({detail}) => {
      if (detail.name !== name) return;
      if (detail.state === 'start') start = performance.now();
      if (detail.state === 'complete') end = performance.now();
    };
    window.addEventListener('frame-ai-call', event);
    const memoryBefore = frameWasm.diagnostics().memoryBytes;
    try {
      for (let i = -warmup; i < samples; i++) {
        const input = prepare();
        start = end = undefined;
        const t = performance.now(), result = await call(name, input), done = performance.now();
        check(start >= t && end >= start && done >= end, name + ' dispatch events missing');
        if (i === -warmup) cold = done - t;
        if (i >= 0) {
          times.push(done - t);
          dispatch.push(start - t);
          completion.push(end - start);
        }
        heapPeak = Math.max(heapPeak, performance.memory?.usedJSHeapSize || 0);
        verify(result, input);
      }
    } finally { window.removeEventListener('frame-ai-call', event); }
    const memoryAfter = frameWasm.diagnostics().memoryBytes;
    const input = prepare(), {counters, result} = await trace(name, input);
    verify(result, input);
    cases.push({name: family + '-' + size + '-' + label, pass: true, cold, ms: stats(times),
      toHandlerMs: stats(dispatch), handlerThroughSettleMs: stats(completion),
      memoryBefore, memoryAfter, sampledJsHeapPeak: heapPeak || null, counters});
  }

  await call('scene.new');
  const fields = family === 'fields';
  const owners = [];
  for (let i = 0; i < (fields ? size : 1); ++i)
    owners.push((await call('scene.create', {type: 'group', name: 'Probe ' + i})).hash);
  const owner = family === 'root' ? 'scene' : owners[0];
  if (fields) {
    const reads = owners.map(owner => ({owner, field: 'name'}));
    let current;
    await sample('read', 'fields.readBatch', () => ({reads}), ({items}) => {
      check(items.length === size && items.every((r, i) => r.owner === owners[i] &&
        r.availability === 'available' && r.value === 'Probe ' + i), 'field result order/value');
      current = items;
    });
    for (const edit of [false, true]) {
      await sample(edit ? 'edit' : 'noop', 'fields.write', () => ({
        writes: current.map(({owner, field, epoch, revision, value}, i) =>
          ({owner, field, epoch, revision, value: edit ? 'Test Ω ' + revision + '/' + i : value}))
      }), (rows, {writes}) => {
        check(rows.length === size && rows.every((r, i) => r.value === writes[i].value &&
          r.owner === writes[i].owner && (edit ? r.revision > writes[i].revision :
            r.revision === writes[i].revision)), 'metadata value or revision');
        current = rows;
      });
    }
  } else {
    const expected = ({epoch, data}) => ({epoch, revision: data.revision});
    let current = await call('authorData.replace', {
      owner, expected: expected(await call('authorData.get', {owner})),
      records: Array.from({length: size}, (_, i) => ({
        id: (i + 1).toString(16).padStart(32, '0'), revision: 0, name: 'Record ' + i,
        kind: 'source', refs: [{kind: 'field', owner: owners[0], field: 'name'}],
        payload: {language: 'text', text: 'Inert Ω ' + i}
      }))
    });
    await sample('get', 'authorData.get', () => ({owner}), result =>
      check(result.data.records.length === size && result.data.revision === 1, 'record count or revision'));
    await sample('inspect', 'authorData.inspect', () => ({owner}), ({references}) =>
      check(references.length === size && references.every(r => r.status === 'available' &&
        r.ref.owner === owners[0]), 'live field references'));
    for (const edit of [false, true]) {
      await sample(edit ? 'edit' : 'noop', 'authorData.replace', () => ({
        owner, expected: expected(current), records: current.data.records.map(r => edit ?
          {...r, revision: r.revision + 1, name: 'Edit ' + r.revision} : r)
      }), (result, input) => {
        check(result.data.revision === input.expected.revision + Number(edit) &&
          result.data.records.length === size && result.data.records.every((r, i) =>
            r.id === input.records[i].id && r.name === input.records[i].name &&
            r.revision === input.records[i].revision), 'author result or revision');
        current = result;
      });
    }
  }
  return cases;
}

export async function authorFieldCosts(page) {
  assert.equal(await page.evaluate(() => devicePixelRatio), 1);
  const warmup = 3, samples = 20;
  const checks = [{name: 'Workload v1', pass: true, warmup, samples, viewport: page.viewportSize(),
    browser: page.context().browser().version(), core: await page.evaluate(() => frameWasm.coreSourceId)}];
  for (const [family, size] of [['fields', 1], ['fields', 128], ['object', 1], ['object', 128], ['root', 128], ['object', 512]]) {
    console.log('Measuring ' + family + ' ' + size);
    const rows = await page.evaluate(measure, {family, size, samples, warmup});
    checks.push(...rows);
    for (const {name, ms} of rows) console.log(name, 'median/p95/max ms', ms.p50, ms.p95, ms.max);
  }
  return {checks};
}

if (isMainModule(import.meta.url)) {
  await runBrowserSuite('author-fields-cost-browser', [{id: 'authorFieldCosts', run: authorFieldCosts}],
    {cli: true, headless: true});
}
