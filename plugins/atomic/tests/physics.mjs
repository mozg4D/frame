import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { launch, ready } from '../../../tools/browser.mjs';
import { printSuiteResult } from '../../../tests/test-policy.mjs';

const started = performance.now();
const s = await launch({ headless: true });
const errors = [];
s.page.on('pageerror', e => errors.push(e.stack));

try {
  await ready(s.page);
  const report = await s.page.evaluate(async () => {
    const call = (n, a = {}) => frameAI.call(n, a), gpuErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => gpuErrors.push(e.error.message));
    const results = [];
    for (const cells of [[4, 4, 4], [8, 8, 8], [16, 16, 8], [32, 16, 16]]) {
      const a = await call('plugins.create', { plugin: 'atomic' });
      const c = (operation, args = {}) => call('plugins.command', { id: a.hash, operation, args });
      await c('create-crystal', { species: 29, structure: 'fcc', lattice: 3.615, cells });
      await c('settings', { Temperature: -273.15, Damping: 0 });
      const start = performance.now();
      await c('step', { timeFs: 0.5 });
      const initMs = performance.now() - start, samples = [];
      for (let i = 0; i < 5; i++) {
        const t = performance.now(), state = await c('step', { timeFs: 1 });
        samples.push({ ms: performance.now() - t, gpuMs: state.gpuMs, steps: state.lastSubsteps, dtFs: state.dtFs });
      }
      await call('animation.seek', { frame: 0 });
      const beforePlay = (await c('status')).steps, t = performance.now();
      await call('animation.play');
      await new Promise(r => setTimeout(r, 1200));
      await call('animation.pause');
      const state = await c('status'), wallMs = performance.now() - t;
      results.push({
        atoms: state.atoms,
        initMs,
        samples,
        interactive: {
          wallMs,
          steps: state.steps - beforePlay,
          stepsPerSecond: (state.steps - beforePlay) * 1000 / wallMs,
        },
        residentMiB: state.residentBytes / 1048576,
      });
      await call('scene.delete', { ids: [a.hash] });
    }
    return { results, gpuErrors, adapter: (await call('diagnostics.frame', { frames: 1 })).adapter };
  });

  for (const [key, path] of [['indexSHA256', 'index.html'], ['pluginSHA256', 'plugins/atomic/plugin.js']]) {
    report[key] = createHash('sha256')
      .update(await readFile(new URL('../../../' + path, import.meta.url)))
      .digest('hex');
  }
  report.errors = errors;
  report.pass =
    !errors.length &&
    !report.gpuErrors.length &&
    report.results.every(r =>
      r.initMs < 15000 &&
      r.samples.every(sample => sample.ms < (r.atoms >= 32768 ? 1500 : 500)) &&
      r.interactive.stepsPerSecond > (r.atoms >= 32768 ? 5 : r.atoms >= 8192 ? 30 : 50)
    );

  const resultsDir = new URL('../../../tests/results/', import.meta.url);
  await mkdir(resultsDir, { recursive: true });
  await writeFile(new URL('atomic-physics.json', resultsDir), JSON.stringify(report, null, 2));
  printSuiteResult('atomic-physics', report, performance.now() - started);
} finally {
  await s.close();
}
