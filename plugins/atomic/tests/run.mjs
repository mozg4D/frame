import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { launch, ready, hardwareAdapter } from '../../../tools/browser.mjs';
import { printSuiteResult } from '../../../tests/test-policy.mjs';
import { pluginChecks } from './index.mjs';

const started = performance.now();
const s = await launch({ headless: !process.argv.includes('--visible'), isolated: true });
const errors = [];

try {
  await ready(s.page);
  const adapter = await hardwareAdapter(s.page);
  s.page.on('pageerror', e => errors.push(e.stack));
  s.page.on('console', m => {
    if (m.type() === 'error') errors.push(m.text());
  });
  await s.page.evaluate(() => {
    window.__atomicGPU = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => __atomicGPU.push(e.error.message));
  });
  const result = await pluginChecks(s.page);
  result.indexSHA256 = createHash('sha256')
    .update(await readFile(new URL('../../../index.html', import.meta.url)))
    .digest('hex');
  result.pluginSHA256 = createHash('sha256')
    .update(await readFile(new URL('../plugin.js', import.meta.url)))
    .digest('hex');
  result.errors = errors;
  const uncaptured = await s.page.evaluate(() => __atomicGPU);
  result.gpu = { adapter, uncaptured };
  result.pass &&= !errors.length && !uncaptured.length;
  result.elapsedMs = performance.now() - started;
  const resultsDir = new URL('../../../tests/results/', import.meta.url);
  await mkdir(resultsDir, { recursive: true });
  await writeFile(new URL('atomic.json', resultsDir), JSON.stringify(result, null, 2));
  printSuiteResult('atomic', result, result.elapsedMs);
} finally {
  await s.close();
}
