import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const require = createRequire(new URL('../../../package.json', import.meta.url));
const { chromium } = require('playwright');
const { launch, ready, root } = await import('../../../tools/browser.mjs');

const argv = process.argv.slice(2);
const argument = name => {
  const i = argv.indexOf(name);
  return i < 0 ? null : argv[i + 1];
};
if (!argument('--original')) {
  throw Error('Usage: node plugins/atomic/tests/comparison.mjs --original path/to/Atomic_sim_r47.html [--output report.json]');
}

const sourcePath = resolve(argument('--original'));
const out = resolve(
  argument('--output') || fileURLToPath(new URL('../../../tests/results/atomic-comparison.json', import.meta.url))
);
const sha = b => createHash('sha256').update(b).digest('hex');
const files = [sourcePath, resolve(root, 'index.html'), resolve(root, 'plugins/atomic/plugin.js')];
const before = Object.fromEntries(await Promise.all(files.map(async f => [f, sha(await readFile(f))])));
const source = await readFile(sourcePath);
const gitBefore = execFileSync('git', ['status', '--porcelain'], { cwd: root, encoding: 'utf8' });
await mkdir(dirname(out), { recursive: true });

const server = createServer((req, res) => {
  if (req.url === '/original.html') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
    res.end(source);
  } else {
    res.writeHead(204).end();
  }
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const url = `http://127.0.0.1:${server.address().port}/original.html`;

const report = {
  started: new Date().toISOString(),
  inputs: before,
  workload: {
    atoms: 250000,
    species: 6,
    structure: 'diamond',
    cells: [25, 25, 50],
    lattice: 3.567,
    position: [-44, -44, -89],
    temperatureK: 20,
    damping: 0.05,
    stepFs: 0.5,
    originalTargetFPS: 10,
    frameFPS: 60,
    frameTimeScaleFsPerSecond: 30,
    warmupSteps: 41,
    steadySamples: 5,
    interactiveWindowMs: 12000,
  },
  runs: [],
};

async function original(trial) {
  const browser = await chromium.launch({
    headless: true,
    channel: 'chromium',
    args: ['--enable-unsafe-webgpu', '--disable-background-timer-throttling', '--disable-renderer-backgrounding'],
  });
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 }, deviceScaleFactor: 1 });
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  try {
    await page.goto(url);
    await page.waitForFunction(
      () => window.AtomicSim?.gpu && AtomicSim.diagnostics.renderer === 'WebGPU' && !AtomicSim.diagnostics.computeBusy,
      {},
      { timeout: 120000 }
    );
    await page.evaluate(() => {
      if (!AtomicSim.paused) AtomicSim.togglePause();
    });
    await page.waitForFunction(() => !AtomicSim.diagnostics.computeBusy);
    const loaded = await page.evaluate(async () => {
      const api = AtomicSim, g = api.gpu;
      window.__comparisonGPU = [];
      g.device.addEventListener('uncapturederror', e => __comparisonGPU.push(e.error.message));
      const fcc = [[0, 0, 0], [0, 0.5, 0.5], [0.5, 0, 0.5], [0.5, 0.5, 0]];
      const basis = [...fcc, ...fcc.map(p => p.map(v => v + 0.25))], atoms = [];
      const t = performance.now();
      let id = 1;
      for (let z = 0; z < 50; z++) {
        for (let y = 0; y < 25; y++) {
          for (let x = 0; x < 25; x++) {
            for (const p of basis) {
              atoms.push({
                id: id++,
                z: 6,
                p: p.map((v, k) => (v + [x, y, z][k]) * 3.567 + [-44, -44, -89][k]),
                v: [0, 0, 0],
              });
            }
          }
        }
      }
      const generationMs = performance.now() - t;
      window.__comparisonStart = performance.now();
      await api.editLarge(() => api.loadDecoded({
        atoms,
        nextId: id,
        cam: [0, 0, 0, 0, 0, 300],
        temperatureC: -253.15,
        damping: 0.05,
        colorMode: 'elements',
      }));
      return { generationMs, loadRequestMs: performance.now() - __comparisonStart };
    });
    await page.waitForFunction(
      () =>
        AtomicSim.computeBackend !== 'GPU' ||
        (AtomicSim.gpu.n === 250000 && !AtomicSim.diagnostics.computeBusy && AtomicSim.diagnostics.sceneOnGPU === AtomicSim.revision),
      {},
      { timeout: 180000 }
    );
    const result = await page.evaluate(async info => {
      const a = AtomicSim, g = a.gpu;
      if (a.computeBackend !== 'GPU') throw Error(a.gpuReason);
      const initMs = performance.now() - __comparisonStart;
      const aInfo = g.adapterInfo;
      const adapter = {
        vendor: aInfo.vendor,
        architecture: aInfo.architecture,
        device: aInfo.device,
        description: aInfo.description,
      };
      const samples = [];
      a.simulationClock.targetFPS = 10;
      for (let i = 0; i < 46; i++) {
        g.setPaused(false);
        g.asleep = false;
        g.device.queue.writeBuffer(g.buffers[4], 4, new Uint32Array([0]));
        g.device.queue.writeBuffer(g.buffers[6], 16, new Float32Array([0.5]));
        const start = performance.now(), steps = g.stepsDone || 0, physical = g.simTime || 0;
        await g.step(1);
        g.setPaused(true);
        const sample = {
          ms: performance.now() - start,
          gpuMs: g.gpuMs,
          substeps: (g.stepsDone || 0) - steps,
          physicalFs: g.simTime - physical,
          dtFs: g.stepFs,
        };
        if (i >= 41) samples.push(sample);
        else if (i === 0) window.__comparisonFirst = sample;
      }
      return {
        kind: 'original',
        ...info,
        initMs,
        adapter,
        limits: {
          maxBuffer: g.device.limits.maxBufferSize,
          maxBinding: g.device.limits.maxStorageBufferBindingSize,
        },
        residentBytes: g.residentBytes,
        bufferSizes: g.buffers.map(b => b.size),
        neighborCapacity: g.stride,
        cacheForces: g.cacheForces,
        kernels: g.kernelModes,
        kernelProfiles: g.kernelProfiles,
        firstStep: __comparisonFirst,
        samples,
        initialClock: g.simTime,
        initialSteps: g.stepsDone,
      };
    }, loaded);

    const start = performance.now();
    await page.evaluate(() => AtomicSim.togglePause());
    await new Promise(r => setTimeout(r, 12000));
    await page.evaluate(() => {
      if (!AtomicSim.paused) AtomicSim.togglePause();
    });
    await page.waitForFunction(() => !AtomicSim.diagnostics.computeBusy, {}, { timeout: 120000 });
    result.interactive = {
      wallMs: performance.now() - start,
      ...(await page.evaluate(() => ({
        timeFs: AtomicSim.gpu.simTime,
        steps: AtomicSim.gpu.stepsDone,
        diagnostics: AtomicSim.diagnostics.playback,
      }))),
    };
    result.interactive.deltaFs = result.interactive.timeFs - result.initialClock;
    result.interactive.deltaSteps = result.interactive.steps - result.initialSteps;
    result.interactive.fsPerSecond = result.interactive.deltaFs * 1000 / result.interactive.wallMs;
    result.gpuErrors = await page.evaluate(() => __comparisonGPU);
    result.trial = trial;
    result.errors = errors;
    result.browser = browser.version();
    return result;
  } finally {
    await browser.close();
  }
}

async function frame(trial) {
  const s = await launch({ headless: true }), errors = [];
  s.page.on('pageerror', e => errors.push(e.message));
  try {
    await ready(s.page);
    const result = await s.page.evaluate(async () => {
      const call = (n, a = {}) => frameAI.call(n, a);
      const h = (await call('plugins.create', { plugin: 'atomic' })).hash;
      const c = (operation, args = {}) => call('plugins.command', { id: h, operation, args });
      window.__comparisonHash = h;
      window.__comparisonGPU = [];
      frameEngine.renderer.device.addEventListener('uncapturederror', e => __comparisonGPU.push(e.error.message));
      await c('settings', { Temperature: -253.15, Damping: 0.05, 'Time scale': 30 });
      const t = performance.now();
      await c('create-crystal', {
        species: 6,
        structure: 'diamond',
        cells: [25, 25, 50],
        lattice: 3.567,
        position: [-44, -44, -89],
      });
      const generationMs = performance.now() - t;
      await call('view.set', { single: true, index: 0, focus: h });
      await call('scene.select', { ids: [] });
      await call('diagnostics.frame', { frames: 2 });
      const start = performance.now();
      await c('inspect', { count: 1, forces: true });
      const initMs = performance.now() - start, samples = [];
      let firstStep;
      for (let i = 0; i < 46; i++) {
        const stepStart = performance.now(), state = await c('step', { timeFs: 0.5 });
        const sample = {
          ms: performance.now() - stepStart,
          gpuMs: state.gpuMs,
          substeps: state.lastSubsteps,
          physicalFs: state.lastPhysicalAdvanceFs,
          dtFs: state.dtFs,
        };
        if (i >= 41) samples.push(sample);
        else if (i === 0) firstStep = sample;
      }
      const status = await c('status'), diag = await call('diagnostics.frame', { frames: 3 });
      return {
        kind: 'frame',
        generationMs,
        initMs,
        adapter: diag.adapter,
        limits: {
          maxBuffer: frameEngine.renderer.device.limits.maxBufferSize,
          maxBinding: frameEngine.renderer.device.limits.maxStorageBufferBindingSize,
        },
        residentBytes: status.residentBytes,
        firstStep,
        samples,
        kernelModes: status.kernelModes,
        kernelProfiles: status.kernelProfiles,
        packetBudgetMs: status.packetBudgetMs,
        initialClock: status.timeFs,
        initialSteps: status.steps,
        frames: diag.frames,
      };
    });
    const c = (operation, args = {}) =>
      s.page.evaluate(([op, a]) => frameAI.call('plugins.command', { id: __comparisonHash, operation: op, args: a }), [operation, args]);
    await s.page.locator('#tlTotal').fill('60000');
    await s.page.locator('#tlTotal').press('Enter');
    const start = performance.now();
    await s.page.evaluate(() => frameAI.call('animation.play'));
    await new Promise(r => setTimeout(r, 12000));
    await s.page.evaluate(() => frameAI.call('animation.pause'));
    const state = await c('status');
    result.interactive = { wallMs: performance.now() - start, timeFs: state.timeFs, steps: state.steps };
    result.interactive.deltaFs = state.timeFs - result.initialClock;
    result.interactive.deltaSteps = state.steps - result.initialSteps;
    result.interactive.fsPerSecond = result.interactive.deltaFs * 1000 / result.interactive.wallMs;
    result.gpuErrors = await s.page.evaluate(() => __comparisonGPU);
    result.trial = trial;
    result.errors = errors;
    result.browser = s.browser.version();
    return result;
  } finally {
    await s.close();
  }
}

try {
  const schedule = process.argv.includes('--frame-only')
    ? [['frame', 1], ['frame', 2]]
    : [['original', 1], ['frame', 1], ['frame', 2], ['original', 2]];
  for (const [kind, trial] of schedule) {
    console.log('Starting', kind, trial);
    let r;
    try {
      r = await (kind === 'original' ? original : frame)(trial);
    } catch (e) {
      r = { kind, trial, error: e.stack };
    }
    report.runs.push(r);
    await writeFile(out, JSON.stringify(report, null, 2));
    console.log(JSON.stringify({
      kind,
      trial,
      error: r.error,
      initMs: r.initMs,
      samples: r.samples?.map(s => s.ms),
      interactive: r.interactive,
      residentBytes: r.residentBytes,
    }));
  }
  report.finished = new Date().toISOString();
  report.after = Object.fromEntries(await Promise.all(files.map(async f => [f, sha(await readFile(f))])));
  report.unchanged =
    JSON.stringify(before) === JSON.stringify(report.after) &&
    gitBefore === execFileSync('git', ['status', '--porcelain'], { cwd: root, encoding: 'utf8' });
  report.pass = report.unchanged && report.runs.every(r =>
    !r.error &&
    !r.errors?.length &&
    !r.gpuErrors?.length &&
    r.samples.every(s => s.substeps === 1 && Math.abs(s.physicalFs - 0.5) < 1e-5)
  );
  if (report.pass) {
    const median = a => {
      a.sort((x, y) => x - y);
      const i = Math.floor(a.length / 2);
      return a.length % 2 ? a[i] : (a[i - 1] + a[i]) / 2;
    };
    report.summary = {};
    for (const kind of ['original', 'frame']) {
      const runs = report.runs.filter(r => r.kind === kind);
      if (!runs.length) continue;
      report.summary[kind] = {
        stepMedianMs: median(runs.flatMap(r => r.samples.map(s => s.ms))),
        interactiveFsPerSecond:
          runs.reduce((n, r) => n + r.interactive.deltaFs, 0) * 1000 /
          runs.reduce((n, r) => n + r.interactive.wallMs, 0),
        residentBytes: runs[0].residentBytes,
      };
    }
    if (report.summary.original && report.summary.frame) {
      report.relative = {
        stepSpeedup: report.summary.original.stepMedianMs / report.summary.frame.stepMedianMs,
        playbackSpeedup: report.summary.frame.interactiveFsPerSecond / report.summary.original.interactiveFsPerSecond,
      };
      report.pass = report.relative.stepSpeedup >= 0.95 && report.relative.playbackSpeedup >= 0.95;
    }
  }
  report.methodology = {
    warmup: '41 physical steps followed by five samples per trial, ABBA run order',
    timing:
      'Completed-operation wall time; original public GPU diagnostic API versus Frame supported step API. ' +
      'Separate native interactive playback comparison: original display target 10 fps; Frame shared timeline ' +
      '60 fps with 30 fs/s, so each completed Frame output interval is 0.5 fs. Both wait for completed physical work.',
    initialization:
      'initMs excludes original startup GPU compilation but includes Frame lazy solver creation, so it is not a comparable cold-start measurement.',
    memory: 'Solver resident-buffer counters, not whole-browser VRAM.',
    gpuTiming: 'GPU timestamp spans may include scheduling gaps.',
  };
  await writeFile(out, JSON.stringify(report, null, 2));
  console.log('FINISHED', report.pass, JSON.stringify(report.summary), JSON.stringify(report.relative));
  if (!report.pass) process.exitCode = 1;
} finally {
  await new Promise(r => server.close(r));
}
