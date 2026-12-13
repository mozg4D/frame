import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { launch, ready } from '../../../tools/browser.mjs';
import { printSuiteResult } from '../../../tests/test-policy.mjs';

const started = performance.now();
const s = await launch({ headless: true });
const errors = [];
s.page.on('pageerror', e => errors.push(e.message));
const report = { errors };

try {
  await ready(s.page);
  const call = (n, a = {}) => s.page.evaluate(([name, args]) => frameAI.call(name, args), [n, a]);
  await s.page.evaluate(() => {
    window.__millionErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => __millionErrors.push(e.error.message));
  });
  await call('scene.open', { url: 'tests/scenes/atomic-mega.hash' });
  const w = (await call('scene.inspect')).objects.find(o => o.type === 'atomic' && o.name === 'Diamond 1M');
  const c = (operation, args = {}) => call('plugins.command', { id: w.hash, operation, args });
  await call('scene.select', { ids: [w.hash] });
  await call('scene.update', { id: w.hash, enabled: true });

  const begin = performance.now();
  await c('inspect', { count: 1, forces: true });
  report.initialized = await c('status');
  report.initMs = performance.now() - begin;

  const t = performance.now();
  report.step = await c('step', { timeFs: 0.5 });
  report.stepMs = performance.now() - t;
  report.warmupSteps = 41;
  for (let i = 1; i < report.warmupSteps; i++) await c('step', { timeFs: 0.5 });

  report.steadySamples = [];
  for (let i = 0; i < 5; i++) {
    const sampleStart = performance.now();
    report.steadyStep = await c('step', { timeFs: 0.5 });
    report.steadySamples.push({ ms: performance.now() - sampleStart, gpuMs: report.steadyStep.gpuMs });
  }
  report.steadyStepMs = report.steadySamples.map(x => x.ms).sort((a, b) => a - b)[2];
  report.gpuErrors = await s.page.evaluate(() => __millionErrors);
  report.pass =
    report.initialized.atoms === 1000000 &&
    report.initMs < 90000 &&
    report.stepMs < 60000 &&
    report.step.timeFs === 0.5 &&
    report.step.steps >= 1 &&
    report.steadyStep.timeFs === 23 &&
    report.steadyStepMs < 30000 &&
    !report.steadyStep.error &&
    !report.step.error &&
    !errors.length &&
    !report.gpuErrors.length;
} catch (e) {
  report.pass = false;
  report.error = e.stack;
} finally {
  for (const [key, file] of [['indexSHA256', 'index.html'], ['pluginSHA256', 'plugins/atomic/plugin.js']]) {
    report[key] = createHash('sha256')
      .update(await readFile(new URL('../../../' + file, import.meta.url)))
      .digest('hex');
  }
  const resultsDir = new URL('../../../tests/results/', import.meta.url);
  await mkdir(resultsDir, { recursive: true });
  await writeFile(new URL('atomic-million-physics.json', resultsDir), JSON.stringify(report, null, 2));
  await s.close();
  printSuiteResult('atomic-million-physics', report, performance.now() - started);
}
