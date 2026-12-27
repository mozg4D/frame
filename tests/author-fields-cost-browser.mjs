import assert from 'node:assert/strict';
import {isMainModule, runBrowserSuite} from './test-policy.mjs';

// Synthetic workload, independent of a user's project. Keep driver round trips,
// fixture updates and receipt checks outside the public call measurement.
async function measure({family, size, samples, warmup, preparedOwners, setupOnly, clean}) {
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
    const input = prepare(), {counters, result} = clean ?
      {counters: {}, result: await call(name, input)} : await trace(name, input);
    verify(result, input);
    cases.push({name: family + '-' + size + '-' + label, pass: true, cold, ms: stats(times),
      toHandlerMs: stats(dispatch), handlerThroughSettleMs: stats(completion),
      memoryBefore, memoryAfter, sampledJsHeapPeak: heapPeak || null, counters});
  }

  const fields = family === 'fields', owners = preparedOwners ?? [];
  if (!preparedOwners) {
    await call('scene.new');
    for (let i = 0; i < (fields ? size : 1); ++i)
      owners.push((await call('scene.create', {type: 'group', name: 'Probe ' + i})).hash);
  }
  if (setupOnly) return owners;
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

export {measure as measureAuthorFields};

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

export async function authorFieldIsolation(page) {
  const states = await page.evaluate(async () => {
    const call = (name, args = {}) => frameAI.call(name, args);
    const history = action => call('edit.history', {action});
    const expect = ({epoch, data}) => ({epoch, revision: data.revision});
    await call('scene.new');
    const {hash: owner} = await call('scene.create', {type: 'group', name: 'Initial'});
    const read = () => call('fields.read', {owner, field: 'name'});
    const get = () => call('authorData.get', {owner});
    const write = ({epoch, revision}, value) => ({owner, field: 'name', value, epoch, revision});
    const input = write(await read(), 'Before queue');
    const fields = call('fields.write', {writes: [input]});
    input.value = 'Mutated caller';
    const [written] = await fields;
    written.value = 'Mutated receipt';
    const field = (await read()).value;
    const record = {id: '1'.repeat(32), revision: 0, name: 'Detached', kind: 'source',
      refs: [{kind: 'field', owner, field: 'name'}], payload: {language: 'text', text: 'Inert 📐'}};
    const expected = expect(await get());
    const pending = call('authorData.replace', {owner, expected, records: [record]});
    expected.revision++;
    record.refs[0].field = 'visible';
    record.payload.text = 'Mutated caller';
    const saved = await pending;
    saved.data.records[0].payload.text = 'Mutated receipt';
    const values = async () => {
      const {refs, payload} = (await get()).data.records[0];
      return [refs[0].field, payload.text];
    };
    const accepted = await values();
    let receiptClones = 0;
    const clone = window.structuredClone;
    window.structuredClone = function(value, ...args) {
      if (value?.owner === owner && value.runtime === 'managed' && value.data?.records)
        receiptClones++;
      return clone.call(this, value, ...args);
    };
    let isolated;
    try {
      const direct = await get(), inspected = await call('authorData.inspect', {owner});
      const unchanged = await call('authorData.replace', {
        owner, expected: expect(direct), records: direct.data.records
      });
      direct.data.records[0].refs[0].field = 'visible';
      inspected.references[0].ref.owner = 'f'.repeat(32);
      unchanged.data.records[0].payload.text = 'Mutated unchanged result';
      isolated = inspected.data.records[0].refs[0].field === 'name' &&
        unchanged.data.records[0].refs[0].owner === owner &&
        direct.data.records[0].payload.text === 'Inert 📐';
    } finally { window.structuredClone = clone; }
    const afterReceipts = await values();
    isolated &&= (await get()).data.records[0].refs[0].owner === owner;
    await history('undo');
    const depths = async () => {
      const {undoDepth, redoDepth} = await history('status');
      return [undoDepth, redoDepth];
    };
    const before = await depths(), old = await get(), current = await read();
    const reject = promise => promise.then(() => 'accepted', error => error.code);
    const stale = await reject(call('authorData.replace', {owner, expected: expect(saved), records: []}));
    const invalid = await reject(call('fields.write', {writes: [
      write(current, 'Partial edit'), {...write(current, 0), field: 'visible'}
    ]}));
    await call('authorData.replace', {owner, expected: expect(old), records: old.data.records});
    await call('fields.write', {writes: [write(current, current.value)]});
    const after = await depths(), intact = (await read()).value;
    await history('redo');
    return {field, accepted, receiptClones, isolated, afterReceipts, before, stale, invalid,
      after, intact, restored: await values()};
  });
  assert.equal(states.field, 'Before queue');
  assert.deepEqual(states.accepted, ['name', 'Inert 📐']);
  assert.equal(states.isolated, true);
  assert.deepEqual(states.afterReceipts, states.accepted);
  assert.equal(states.receiptClones, 0);
  assert.equal(states.before[1], 1);
  assert.equal(states.stale, 'CONFLICT');
  assert.equal(states.invalid, 'INVALID_ARGUMENT');
  assert.deepEqual(states.after, states.before);
  assert.equal(states.intact, states.field);
  assert.deepEqual(states.restored, states.accepted);
  return {checks: ['B2-03 caller and receipt isolation', 'B2-03 refusal and no-op preserve pending Redo',
    'B2-11 independent author replies without a second clone']};
}

if (isMainModule(import.meta.url)) {
  await runBrowserSuite('author-fields-cost-browser', [
    {id: 'authorFieldCosts', run: authorFieldCosts},
    {id: 'authorFieldIsolation', run: authorFieldIsolation}
  ], {cli: true, headless: true});
}
