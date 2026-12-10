import assert from 'node:assert/strict';
import {readFile, mkdtemp, writeFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {spawnSync} from 'node:child_process';
import {isMainModule, printSuiteResult} from './test-policy.mjs';

export async function syntax(root = new URL('../', import.meta.url)) {
  const [html, worker] = await Promise.all([
    readFile(new URL('index.html', root), 'utf8'),
    readFile(new URL('frame-sw.js', root), 'utf8'),
  ]);
  const metaVersions = [...html.matchAll(/<meta\s+name="frame-version"\s+content="([^"]+)">/g)];
  assert.equal(metaVersions.length, 1, 'Expected single <meta name="frame-version"> in index.html');
  const version = metaVersions[0][1];
  const swVersions = [...worker.matchAll(/\bconst\s+VERSION\s*=\s*'([^']+)'/g)];
  assert.equal(swVersions.length, 1, 'Expected single const VERSION in frame-sw.js');
  assert.equal(swVersions[0][1], version, 'index.html frame-version must match frame-sw.js VERSION');
  assert.equal(html.split('<title>Frame</title>').length - 1, 1, 'Expected single <title>Frame</title> in index.html');
  assert.ok(!/\buniteMeshes\b|prepareVolume|frame-volume|volumeBakeShader|volumeQueryShader|volumeJob|volumeBinary/i.test(html), 'Removed legacy volume symbols present in index.html');
  assert.ok(!worker.includes('kernels/'), 'Removed legacy kernels/ path present in frame-sw.js');

  const swCheck = spawnSync(process.execPath, ['--check', fileURLToPath(new URL('frame-sw.js', root))], {encoding: 'utf8'});
  if (swCheck.status !== 0) throw Error(swCheck.stderr);

  const folder = await mkdtemp(join(tmpdir(), 'frame-syntax-'));
  try {
    let count = 0, lazy = 0, total = 0;
    for (const [, attributes, source] of html.matchAll(/<script([^>]*)>([\s\S]*?)<\/script>/g)) {
      const inert = /type=["'](?:text\/plain|application\/)/.test(attributes);
      if (inert && !/id=["']frame-(?:spline-kernel|spline-worker|geometry-kernel|retopo-kernel|patch-solver|boolean-worker|unite-worker|bvh-worker|pathtracer|documentation-editor)["']/.test(attributes)) continue;
      if (inert) lazy++; else count++;
      const file = join(folder, `script-${total++}.js`);
      await writeFile(file, source);
      const result = spawnSync(process.execPath, ['--check', file], {encoding: 'utf8'});
      if (result.status !== 0) throw Error(result.stderr);
    }
    if (count !== 3) throw Error(`Expected three executable script blocks, found ${count}`);
    return {
      pass: true,
      scripts: count,
      lazyScripts: lazy,
      version,
      checks: count + lazy + 5,
    };
  } finally {
    await rm(folder, {recursive: true, force: true});
  }
}

if (isMainModule(import.meta.url)) {
  const started = performance.now();
  try {
    const report = await syntax();
    printSuiteResult('syntax', report, performance.now() - started);
  } catch (error) {
    printSuiteResult('syntax', {pass: false, error: error.stack || error.message}, performance.now() - started);
  }
}
