import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {H} from './hash-codec-fixture.mjs';
import {isMainModule, runBrowserSuite} from './test-policy.mjs';

// Make a fixed scene outside the measured editor. Loading one HASH avoids
// benchmarking thousands of creation transactions before the first read.
export async function ownerFixture(size, pattern = 'suffix') {
  // Keep the same values and references across the three identifier layouts.
  assert.ok(['suffix','prefix','mixed'].includes(pattern));
  const ids = Array.from({length: size}, (_, i) => {
    const hex = (i + 1).toString(16).padStart(32, '0');
    if (pattern === 'mixed') return createHash('sha256').update(hex).digest('hex').slice(0,32);
    return pattern === 'prefix' ? hex.match(/../g).reverse().join('') : hex;
  });
  const parts = [];
  async function add(id, type, value) {
    parts.push((await H.pack({id, type, value})).blob);
  }
  await add(H.K.version, H.T.uint32, new Uint32Array([1]));
  await add(H.K.all, H.T.ids, ids);
  const names = [];
  for (const id of ids) {
    await add(H.address(id, 'type'), H.T.bytes, new Uint8Array([0]));
    if (names.length < 128) {
      const value = 'Δ "' + names.length + '" ' + '📐'.repeat(384);
      names.push({id, value});
      await add(H.address(id, 'name'), H.T.text, value);
    }
  }
  const bytes = Buffer.from(await new Blob(parts).arrayBuffer());
  return {file: {name: 'owner-probe.hash', base64: bytes.toString('base64')},
    bytes: bytes.length, targets: ids.slice(-128), names};
}

export async function measureOwners({file, targets, names, samples, warmup}, call = (name, args = {}) => frameAI.call(name, args)) {
  const result = [];
  const check = (ok, message) => { if (!ok) throw Error(message); };
  async function sample(label, operation, args, verify) {
    const values = [];
    for (let i = -warmup; i < samples; i++) {
      const start = performance.now();
      const response = await call(operation, args);
      const ms = performance.now() - start;
      verify(response);
      if (i >= 0) values.push(ms);
    }
    const sorted = [...values].sort((a, b) => a - b);
    result.push({name: label, pass: true, values, p50: sorted[Math.ceil(samples / 2) - 1],
      p95: sorted[Math.ceil(samples * .95) - 1], max: sorted.at(-1)});
  }
  await call('scene.open', file);
  const reads = names.map(({id: owner}) => ({owner, field: 'name'}));
  const before = (await call('fields.readBatch', {reads})).items;
  const verify = items => check(items.length === names.length && items.every((r, i) =>
    r.owner === names[i].id && r.value === names[i].value && r.revision === before[i].revision),
    'Unicode names or revisions changed');
  verify(before);
  const writes = before.map(({owner, field, epoch, revision, value}) => ({owner, field, epoch, revision, value}));
  await sample('Unicode names 128 read', 'fields.readBatch', {reads}, ({items}) => verify(items));
  await sample('Unicode names 128 no-op', 'fields.write', {writes}, verify);

  const owner = 'scene';
  let state = await call('authorData.get', {owner});
  for (const [size, count] of [[0, 0], [1, 1], [128, 128], [512, 1]]) {
    const records = Array.from({length: size}, (_, i) => ({
      id: (100000 + size * 1000 + i).toString(16).padStart(32, '0'),
      revision: 0, kind: 'source', name: 'Entry ' + i, payload: {language: 'text', text: 'Inert'},
      refs: [{kind: 'field', owner: targets[i % count], field: 'name'}]
    }));
    if (size) state = await call('authorData.replace', {owner, records,
      expected: {epoch: state.epoch, revision: state.data.revision}});
    await sample('Inspect ' + size + ' refs to ' + count + ' owners', 'authorData.inspect', {owner},
      ({epoch, data, references}) => check(epoch === state.epoch && data.revision === state.data.revision &&
        data.records.length === size && references.length === size &&
        references.every((r, i) => r.record === records[i].id && r.index === 0 &&
          r.ref.owner === targets[i % count] && r.status === 'available'), 'Ordered reference state'));
  }
  await call('scene.new');
  return result;
}

export async function authorOwnerCosts(page) {
  assert.equal(await page.evaluate(() => devicePixelRatio), 1);
  const options = {size: 10000, samples: 20, warmup: 3};
  const setup = await ownerFixture(options.size);
  const checks = [{name: '10k synthetic owners', pass: true, options, bytes: setup.bytes,
    viewport: page.viewportSize(), browser: page.context().browser().version(),
    core: await page.evaluate(() => frameWasm.coreSourceId)}];
  console.log('Measuring Unicode field responses and sparse references');
  for (const row of await page.evaluate(measureOwners, {...setup, ...options})) {
    console.log(row.name, 'p50/p95/max ms', row.p50, row.p95, row.max);
    checks.push(row);
  }
  return {checks};
}

if (isMainModule(import.meta.url)) {
  if (process.argv.includes('--desktop')) {
    assert.ok(process.argv.includes('--headless'));
    const {desktopHost} = await import('./ungroup-baseline-hosts.mjs');
    const host = await desktopHost(process.cwd());
    try {
      console.log(host.adapter, (await host.call('diagnostics.frame')).coreSourceId);
      const pattern = process.argv.includes('--mixed') ? 'mixed' : process.argv.includes('--first-byte') ? 'prefix' : 'suffix';
      const setup = await ownerFixture(10000, pattern);
      for (const row of await measureOwners({...setup, samples:20, warmup:3},host.call))
        console.log(row.name, 'p50/p95/max ms including pipe', row.p50, row.p95, row.max);
    } finally { await host.close(); }
  } else await runBrowserSuite('author-owner-cost-browser', [
    {id: 'authorOwnerCosts', run: authorOwnerCosts}
  ], {cli: true, headless: true});
}
