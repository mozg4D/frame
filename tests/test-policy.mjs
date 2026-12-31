// Extra plugins and DPR2 are opt-in. The normal verification scope is core + Atomic.
import {mkdir, writeFile, readFile, stat} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {resolve, join} from 'node:path';

const pluginArg = process.argv.find(arg => arg.startsWith('--plugins='));
const requestedPlugins = pluginArg ? pluginArg.slice('--plugins='.length).split(',').filter(Boolean) : [];
if (pluginArg && !requestedPlugins.length || requestedPlugins.some(id => !/^[a-z0-9-]+$/.test(id) || id === 'none')) {
  throw Error('Use --plugins=<id,...> to add plugins to Atomic, or --plugins=all');
}
const installed = JSON.parse(readFileSync(new URL('../plugins/index.json', import.meta.url), 'utf8')).map(path => path.split('/')[0]);
for (const id of requestedPlugins) {
  if (id !== 'all' && !installed.includes(id)) throw Error('Plugin is not installed: ' + id);
}
export const selectedPlugins = requestedPlugins.includes('all') ? installed : [...new Set(['atomic', ...requestedPlugins])];
export const pluginEnabled = id => selectedPlugins.includes(id);
export const extraPluginsEnabled = requestedPlugins.includes('all') && installed.some(id => id !== 'atomic');
export const testDprs = process.argv.includes('--dpr2') ? [1, 2] : [Number(process.env.FRAME_DPR || 1)];
export const excludedPluginResult = reason => ({skipped: true, reason, checks: [], timings: []});

export function createCapturedConsole(logs) {
  const verbose = process.argv.includes('--verbose');
  const format = args => args.map(a => typeof a === 'string' ? a : (() => { try { return JSON.stringify(a); } catch { return String(a); } })()).join(' ');
  return {
    ...console,
    log(...args) { logs.push(format(args)); if (verbose) console.log(...args); },
    info(...args) { logs.push(format(args)); if (verbose) console.info(...args); },
    warn(...args) { logs.push(format(args)); if (verbose) console.warn(...args); },
    error(...args) { logs.push(format(args)); if (verbose) console.error(...args); },
  };
}

export function createScopedProcess(onExitCode) {
  let localCode = 0;
  return new Proxy(process, {
    get(target, prop) {
      if (prop === 'exitCode') return localCode;
      const val = target[prop];
      return typeof val === 'function' ? val.bind(target) : val;
    },
    set(target, prop, value) {
      if (prop === 'exitCode') {
        localCode = value;
        onExitCode(value);
        return true;
      }
      target[prop] = value;
      return true;
    },
  });
}

export function finalizeCapturedScript(id, logs, exitCode) {
  const parsed = [];
  for (const line of logs) {
    const trimmed = line.trim();
    if (trimmed.startsWith('{') && trimmed.endsWith('}')) {
      try {
        const obj = JSON.parse(trimmed);
        if (obj && typeof obj === 'object') parsed.push(obj);
      } catch {}
    }
  }
  const last = parsed.findLast(o => typeof o.pass === 'boolean' || o.checks !== undefined || o.assertions !== undefined);
  const passLines = logs.filter(l => /^PASS\b/i.test(l.trim())).length;
  const failed = (exitCode !== 0 && exitCode !== undefined && exitCode !== null) || parsed.some(o => o.pass === false);
  if (failed) {
    const errObj = parsed.find(o => o.pass === false || o.error);
    return {
      pass: false,
      checks: last?.checks ?? (passLines || 1),
      error: errObj?.error || logs.slice(-5).join('\n') || `${id} set exitCode=${exitCode}`,
    };
  }
  if (last) return {pass: true, ...last, checks: last.checks ?? last.assertions ?? (passLines || 1)};
  return {pass: true, checks: passLines || 1};
}

// Authored local scenes take priority. Automatic builds share one disposable file per fixture.
export async function localSceneFixture(name, output) {
  const candidates = output ? [output] : [new URL('scenes/' + name, import.meta.url), new URL('results/' + name, import.meta.url)];
  for (const file of candidates) {
    try {
      if (!(await stat(file)).isFile()) throw Error('Expected a scene file at ' + file);
      const url = output ? undefined : 'tests/' + (file === candidates[0] ? 'scenes/' : 'results/') + name;
      return {existing: true, path: fileURLToPath(file), url};
    } catch (error) {
      if (error.code !== 'ENOENT') throw error;
    }
  }
  if (!output) await mkdir(new URL('results/', import.meta.url), {recursive: true});
  return {existing: false, path: fileURLToPath(candidates.at(-1)), url: output ? undefined : 'tests/results/' + name};
}

export function isMainModule(metaUrl) {
  return Boolean(process.argv[1]) && resolve(process.argv[1]) === fileURLToPath(metaUrl);
}

export function countChecks(value) {
  if (!value || typeof value !== 'object') return 1;
  if (Array.isArray(value.checks)) {
    const active = value.checks.filter(c => !c?.skipped);
    return active.length || (value.pass !== false ? 1 : 0);
  }
  if (Number.isInteger(value.checks) && value.checks > 0) return value.checks;
  if (Number.isInteger(value.reportedChecks) && value.reportedChecks > 0) return value.reportedChecks;
  if (Number.isInteger(value.assertions) && value.assertions > 0) return value.assertions;
  if (Array.isArray(value.results) && value.results.length > 0) return value.results.length;
  if (Array.isArray(value.stages) && value.stages.length > 0) {
    return value.stages.reduce((sum, s) => sum + countChecks(s), 0);
  }
  return value.skipped ? 0 : 1;
}

export function printSuiteResult(suiteName, report, elapsedMs = report?.elapsedMs ?? 0, options = {}) {
  const verbose = options.json ?? (process.argv.includes('--json') || process.argv.includes('--verbose'));
  const pass = report?.pass !== false;
  if (pass) {
    if (verbose) console.log(JSON.stringify(report, null, 2));
    else console.log(`PASS ${suiteName} (${countChecks(report)} checks, ${Math.round(elapsedMs)} ms)`);
    return report;
  }
  process.exitCode = 1;
  console.error(`FAIL ${suiteName} (${Math.round(elapsedMs)} ms)`);
  if (verbose) {
    console.error(JSON.stringify(report, null, 2));
  } else {
    const failedStages = Array.isArray(report?.stages) ? report.stages.filter(s => s.pass === false) : [];
    const failedChecks = Array.isArray(report?.checks) ? report.checks.filter(c => c && typeof c === 'object' && c.pass === false) : [];
    const diag = {
      error: report?.error || undefined,
      failedStages: failedStages.length ? failedStages.map(s => ({id: s.id || s.name, error: s.error, failedChecks: Array.isArray(s.checks) ? s.checks.filter(c => c?.pass === false) : undefined})) : undefined,
      failedChecks: failedChecks.length ? failedChecks : undefined,
      errors: report?.errors?.length ? report.errors : undefined,
      consoleErrors: report?.consoleErrors?.length ? report.consoleErrors : undefined,
      gpu: report?.gpu && (report.gpu.validation || report.gpu.uncaptured?.length || report.gpu.lost) ? report.gpu : undefined,
    };
    console.error(JSON.stringify(diag, null, 2));
  }
  return report;
}

function parseOnlyArg() {
  const arg = process.argv.find(a => a.startsWith('--only='));
  return arg ? arg.slice(7).split(',').map(s => s.trim()).filter(Boolean) : null;
}

export async function runCPUSuite(suiteName, stages, {cli = false, reportFile = null} = {}) {
  const started = performance.now();
  const only = cli ? parseOnlyArg() : null;
  const selected = only ? stages.filter(s => only.includes(s.id)) : stages;
  if (only && !selected.length) throw Error(`No stages in ${suiteName} matched --only=${only.join(',')}`);
  const rows = [];
  const allChecks = [];
  let pass = true;
  for (const stage of selected) {
    if (stage.requireExtraPlugins && !extraPluginsEnabled) {
      rows.push({id: stage.id, pass: true, skipped: true, reason: 'Other-plugin checks are opt-in', checks: 0, ms: 0});
      continue;
    }
    const t0 = performance.now();
    try {
      const out = (await stage.run()) ?? {pass: true};
      const stagePass = out?.pass !== false;
      const n = countChecks(out);
      if (Array.isArray(out?.checks)) {
        for (const c of out.checks) {
          allChecks.push(typeof c === 'string' ? {name: `${stage.id}: ${c}`, pass: true} : {...c, name: `${stage.id}: ${c.name || 'check'}`});
        }
      } else {
        for (let i = 0; i < n; i++) allChecks.push({name: `${stage.id}#${i + 1}`, pass: stagePass});
      }
      if (!stagePass) pass = false;
      rows.push({id: stage.id, pass: stagePass, checks: n, ms: performance.now() - t0, ...(out?.error ? {error: out.error} : {})});
    } catch (error) {
      pass = false;
      const msg = error?.stack || String(error);
      allChecks.push({name: stage.id, pass: false, error: msg});
      rows.push({id: stage.id, pass: false, checks: 1, ms: performance.now() - t0, error: msg});
    }
  }
  const elapsedMs = performance.now() - started;
  const report = {
    pass,
    suite: suiteName,
    native: false,
    reportedChecks: allChecks.length,
    checks: allChecks,
    stages: rows,
    elapsedMs,
  };
  if (reportFile) {
    const outDir = fileURLToPath(new URL('./results/', import.meta.url));
    await mkdir(outDir, {recursive: true});
    await writeFile(join(outDir, reportFile), JSON.stringify(report, null, 2));
  }
  if (cli) printSuiteResult(suiteName, report, elapsedMs);
  return report;
}

export function consumeExpectedConsoleErrors(messages, specs = []) {
  const remaining = [...messages];
  const matched = [];
  for (const spec of specs) {
    const pattern = spec instanceof RegExp ? spec : spec?.pattern instanceof RegExp ? spec.pattern : spec?.text instanceof RegExp ? spec.text : typeof spec === 'string' ? new RegExp(spec.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')) : null;
    const urlPattern = spec?.url instanceof RegExp ? spec.url : typeof spec?.url === 'string' ? new RegExp(spec.url.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')) : null;
    if (!pattern && !urlPattern) continue;
    let count = Number.isInteger(spec?.count) ? spec.count : Infinity;
    for (let i = remaining.length - 1; i >= 0 && count > 0; i--) {
      const entry = remaining[i];
      const text = typeof entry === 'string' ? entry : entry?.text || '';
      const url = typeof entry === 'string' ? '' : entry?.url || '';
      const textOk = !pattern || pattern.test(text);
      const urlOk = !urlPattern || !url || urlPattern.test(url);
      if (textOk && urlOk) {
        matched.push(remaining.splice(i, 1)[0]);
        count--;
      }
    }
  }
  return {matched, unexpected: remaining.map(e => typeof e === 'string' ? e : e?.text || String(e))};
}

export async function resetBrowserPage(page) {
  const ctx = page.context();
  await page.mouse.up().catch(() => {});
  for (const mod of ['Control', 'Shift', 'Alt', 'Meta']) {
    await page.keyboard.up(mod).catch(() => {});
  }
  await page.keyboard.press('Escape').catch(() => {});
  await page.evaluate(async () => {
    if (window.__suiteGPUDevice && typeof window.__gpuScopeDepth === 'number') {
      while (window.__gpuScopeDepth > 1) {
        try {
          const err = await window.__suiteGPUDevice.popErrorScope();
          if (err?.message) window.__suiteGPU?.push(err.message);
        } catch {
          window.__gpuScopeDepth = 1;
          break;
        }
      }
    }
    if (!window.frameAI) return;
    try { window.FrameGeometry?.endOutline?.(); } catch {}
    try { window.FrameGeometry?.endBevel?.(); } catch {}
    const btnSpline = document.getElementById('btnSpline');
    if (btnSpline && (btnSpline.classList.contains('on') || btnSpline.getAttribute('aria-pressed') === 'true')) {
      btnSpline.click();
    }
    try { await frameAI.call('render.stop'); } catch {}
    try { await frameAI.call('animation.pause'); } catch {}
    try { await frameAI.call('view.solo', {enabled: false}); } catch {}
    try { await frameAI.call('selection.soft', {enabled: false, radius: 100}); } catch {}
    try {
      const wins = await frameAI.call('view.windows');
      for (const v of wins?.views || []) {
        if (v.separate) await frameAI.call('view.window', {action: 'close', index: v.index}).catch(() => {});
      }
    } catch {}
    document.getElementById('helpDialog')?.close();
    const menu = document.getElementById('menu');
    if (menu) menu.hidden = true;
    if (document.activeElement && document.activeElement !== document.body) {
      document.activeElement.blur?.();
    }
    await frameAI.call('scene.new');
    for (const idx of [1, 2, 3]) {
      await frameAI.call('view.set', {index: idx, shading: 'isoparms'}).catch(() => {});
    }
    await frameAI.call('view.set', {
      index: 0, single: true, mode: 'object', shading: 'solid-isoparms',
      coordinates: 'object', snap: false, quantize: false, pivot: false,
    });
    window.dispatchEvent(new KeyboardEvent('keydown', {code: 'KeyE', key: 'e', bubbles: true}));
    const uBtn = document.getElementById('uBtn');
    if (uBtn && uBtn.textContent.trim() !== 'mm') {
      uBtn.click();
      const mmItem = [...document.querySelectorAll('#menu button,[role="menuitem"]')].find(el => el.textContent.trim() === 'mm');
      mmItem?.click();
    }
    document.getElementById('tabObjects')?.click();
    const obScroll = document.getElementById('obScroll');
    if (obScroll) obScroll.scrollTop = 0;
  });
  for (const p of ctx.pages()) {
    if (p !== page && !p.isClosed()) await p.close().catch(() => {});
  }
  const vp = page.viewportSize();
  if (!vp || vp.width !== 1280 || vp.height !== 900) {
    await page.setViewportSize({width: 1280, height: 900});
  }
}

export async function observePluginRoutes(context, sink) {
  context.on('request', request => {
    const match = /\/plugins\/([^/]+)\/plugin\.js$/.exec(new URL(request.url()).pathname);
    if (match) {
      const id = match[1];
      sink?.pluginRuntimeLoads?.push({id, url: request.url()});
      if (!pluginEnabled(id)) sink?.errors?.push('Unrequested plugin runtime requested: ' + id);
    }
  });
  await context.route(/\/plugins\/([^/]+)\/plugin\.js(?:\?.*)?$/, route => {
    const id = /\/plugins\/([^/]+)\/plugin\.js/.exec(route.request().url())[1];
    return pluginEnabled(id) ? route.continue() : route.abort('blockedbyclient');
  });
}

export async function runBrowserSuite(suiteName, stages, {
  cli = false,
  headless = !process.argv.includes('--visible'),
  reportFile = `${suiteName}.json`,
  existingSession = null,
} = {}) {
  const started = performance.now();
  const only = cli ? parseOnlyArg() : null;
  const selected = only ? stages.filter(s => only.includes(s.id)) : stages;
  if (only && !selected.length) throw Error(`No stages in ${suiteName} matched --only=${only.join(',')}`);

  const {launch, isolateHub, ready: readyDefault, readyWithDiagnostics: ready, root, hardwareAdapter} = await import('../tools/browser.mjs');
  const {chromium} = await import('playwright');
  const dpr = Number(process.env.FRAME_DPR || 1);
  const report = {
    pass: false,
    suite: suiteName,
    dpr,
    plugins: selectedPlugins,
    indexSHA256: createHash('sha256').update(await readFile(join(root, 'index.html'))).digest('hex'),
    pluginRuntimeLoads: [],
    stages: [],
    checks: [],
    errors: [],
    consoleErrors: [],
  };

  let ownedSession = null;
  let sharedPageReady = false;
  let sharedArmed = false;
  const trackedEvents = ['pageerror', 'console', 'request', 'response', 'dialog', 'download', 'filechooser', 'popup'];
  const snapshotListeners = page => new Map(trackedEvents.map(ev => [ev, new Set(page.listeners(ev))]));
  const restoreListeners = (page, snap) => {
    for (const [ev, set] of snap) {
      for (const fn of page.listeners(ev)) {
        if (!set.has(fn)) page.off(ev, fn);
      }
    }
  };

  const ensureSession = async () => {
    if (existingSession) return existingSession;
    if (!ownedSession) {
      // Keep the user's Hub out of editor fixtures. Offline tests exercise the real SW.
      ownedSession = await launch({headless,isolated:true,serviceWorkers:'allow'});
      for (const ctx of ownedSession.browser.contexts()) await observePluginRoutes(ctx, report);
      const origNewContext = ownedSession.browser.newContext.bind(ownedSession.browser);
      ownedSession.browser.newContext = async (opts = {}) => {
        const ctx = await origNewContext({...(opts?.viewport === null ? {} : {deviceScaleFactor: dpr}), ...opts});
        await isolateHub(ctx);
        await observePluginRoutes(ctx, report);
        return ctx;
      };
    }
    return ownedSession;
  };

  const ensureSharedPage = async () => {
    const sess = await ensureSession();
    if (!sharedPageReady) {
      sess.page.on('pageerror', e => report.errors.push(e.stack || e.message));
      sess.page.on('console', m => {
        if (m.type() === 'error') report.consoleErrors.push(m.text());
      });
      await ready(sess.page);
      report.adapter = await hardwareAdapter(sess.page);
      await sess.page.evaluate(() => {
        const d = frameEngine.renderer.device;
        window.__suiteGPUDevice = d;
        window.__suiteGPU = [];
        window.__suiteGPULost = null;
        window.__gpuScopeDepth = 0;
        const origPush = GPUDevice.prototype.pushErrorScope;
        const origPop = GPUDevice.prototype.popErrorScope;
        GPUDevice.prototype.pushErrorScope = function(...a) { if (this === d) window.__gpuScopeDepth++; return origPush.apply(this, a); };
        GPUDevice.prototype.popErrorScope = function(...a) { if (this === d && window.__gpuScopeDepth > 0) window.__gpuScopeDepth--; return origPop.apply(this, a); };
        d.lost.then(i => { window.__suiteGPULost = {reason: i.reason, message: i.message}; });
        d.addEventListener('uncapturederror', e => window.__suiteGPU.push(e.error.message));
        d.pushErrorScope('validation');
      });
      sess.page.setMaxListeners(50);
      sharedArmed = true;
      sharedPageReady = true;
    } else {
      await resetBrowserPage(sess.page);
    }
    return sess;
  };

  const runInIsolatedContext = async (stageName, fn, {nativeLock = false, delegateReload = false, datasetDiagnostics = true} = {}) => {
    const baseSession = await ensureSession();
    if (sharedPageReady) await baseSession.page.evaluate(() => window.frameAI?.call('render.stop')).catch(() => {});
    const lockSession = nativeLock && !headless ? await launch({headless:true,isolated:true}) : null;
    const activeSession = lockSession || baseSession;
    const context = await activeSession.browser.newContext({viewport: {width: 1280, height: 900}, deviceScaleFactor: dpr});
    let fixture, origReload, armed = false;
    const documents = [], fixtureConsole = [];
    try {
      if(lockSession||existingSession)await isolateHub(context);
      if (datasetDiagnostics) await context.addInitScript(() => { window.frameDatasetDiagnostics = true; });
      fixture = await context.newPage();
      fixture.on('pageerror', e => report.errors.push(`${stageName}: ${e.message}`));
      fixture.on('console', m => { if (m.type() === 'error') fixtureConsole.push({text: m.text(), url: m.location().url}); });
      const arm = async () => {
        await fixture.evaluate(() => {
          if (!window.frameEngine?.renderer?.device) return;
          const d = frameEngine.renderer.device;
          window.__fixtureGPUDevice = d;
          window.__fixtureGPU = [];
          window.__fixtureGPULost = null;
          d.addEventListener('uncapturederror', e => __fixtureGPU.push(e.error.message));
          d.lost.then(i => { window.__fixtureGPULost = {reason: i.reason, message: i.message}; });
          d.pushErrorScope('validation');
        });
        armed = await fixture.evaluate(() => Boolean(window.__fixtureGPUDevice));
      };
      const collect = async () => {
        if (!armed) return;
        armed = false;
        const doc = await fixture.evaluate(async () => {
          const d = window.__fixtureGPUDevice;
          if (!d) return null;
          let queueError = null, scopeError = null, validation = null;
          try { await d.queue.onSubmittedWorkDone(); } catch (e) { queueError = e.message; }
          try { validation = (await d.popErrorScope())?.message || null; } catch (e) { scopeError = e.message; }
          return {validation, queueError, scopeError, uncaptured: window.__fixtureGPU || [], lost: window.__fixtureGPULost, changed: Boolean(window.frameEngine?.renderer?.device && d !== frameEngine.renderer.device)};
        }).catch(() => null);
        if (doc) documents.push(doc);
      };
      const failed = d => d.validation || d.queueError || d.scopeError || d.uncaptured?.length || d.lost || d.changed;
      origReload = fixture.reload;
      fixture.reload = async (...opts) => {
        await collect();
        if (documents.length && failed(documents.at(-1))) throw Error('GPU validation before reload: ' + JSON.stringify(documents.at(-1)));
        const res = await origReload.apply(fixture, opts);
        await ready(fixture);
        await arm();
        return res;
      };
      await fixture.goto(activeSession.url + '/index.html');
      await (datasetDiagnostics ? ready : readyDefault)(fixture);
      report.adapter = await hardwareAdapter(fixture);
      await arm();
      const out = (await (delegateReload ? fn(fixture, {reloadPage: async () => { await fixture.reload(); return documents.at(-1); }, session: activeSession}) : fn(fixture, {session: activeSession}))) ?? {pass: true};
      await collect();
      const consoleCheck = consumeExpectedConsoleErrors(fixtureConsole, out.expectedConsoleErrors || []);
      report.consoleErrors.push(...consoleCheck.unexpected.map(text => `${stageName}: ${text}`));
      out.gpu = {validation: documents.map(d => d.validation).filter(Boolean).join('\n') || null, uncaptured: documents.flatMap(d => d.uncaptured || []), documents};
      if (documents.some(failed) || out.checks?.some(c => c?.pass === false)) {
        out.pass = false;
        out.error ||= JSON.stringify(out.gpu);
      }
      return out;
    } finally {
      if (fixture && origReload) fixture.reload = origReload;
      await context.close().catch(() => {});
      await lockSession?.close().catch(() => {});
    }
  };

  const makePoolHelpers = (stage) => ({
    headless,
    serve: async () => {
      const s = await ensureSession();
      return {url: s.url, close: async () => {}};
    },
    chromium: new Proxy(chromium, {
      get(target, prop) {
        if (prop === 'launch') {
          return async (launchOpts) => {
            if (launchOpts && (
              (launchOpts.headless !== undefined && Boolean(launchOpts.headless) !== Boolean(headless)) ||
              (launchOpts.channel && launchOpts.channel !== 'chromium') ||
              launchOpts.args?.some(a => a.startsWith('--window-') || a.startsWith('--screen-') || a.includes('WebMCP'))
            )) {
              return target.launch(launchOpts);
            }
            const s = await ensureSession();
            return new Proxy(s.browser, {
              get(bTarget, bProp) {
                if (bProp === 'close') return async () => {};
                const val = bTarget[bProp];
                return typeof val === 'function' ? val.bind(bTarget) : val;
              },
            });
          };
        }
        const val = target[prop];
        return typeof val === 'function' ? val.bind(target) : val;
      },
    }),
    launch: async () => {
      if (stage.isolated) {
        const s = await ensureSession();
        const ctx = await s.browser.newContext({viewport: {width: 1280, height: 900}, deviceScaleFactor: dpr});
        const p = await ctx.newPage();
        await p.goto(s.url + '/index.html');
        return {browser: s.browser, context: ctx, page: p, url: s.url, owned: false, close: async () => { await ctx.close().catch(() => {}); }};
      }
      const s = await ensureSharedPage();
      return {browser: s.browser, context: s.context, page: s.page, url: s.url, owned: false, close: async () => {}};
    },
    ready,
    root,
  });

  try {
    for (const stage of selected) {
      if (stage.requireExtraPlugins && !extraPluginsEnabled) {
        report.stages.push({id: stage.id, pass: true, skipped: true, checks: 0, ms: 0});
        continue;
      }
      const t0 = performance.now();
      let out;
      try {
        if (stage.browserOnly) {
          const s = await ensureSession();
          out = (await stage.run(s.browser, s)) ?? {pass: true};
        } else if (stage.script) {
          const snap = sharedPageReady && (existingSession || ownedSession) ? snapshotListeners((existingSession || ownedSession).page) : null;
          try {
            out = (await stage.run(makePoolHelpers(stage))) ?? {pass: true};
          } finally {
            if (snap) restoreListeners((existingSession || ownedSession).page, snap);
          }
        } else if (stage.isolated || stage.nativeLock || stage.delegateReload) {
          out = await runInIsolatedContext(stage.id, stage.run, {nativeLock: stage.nativeLock, delegateReload: stage.delegateReload, datasetDiagnostics: stage.datasetDiagnostics});
        } else {
          const s = await ensureSharedPage();
          const snap = snapshotListeners(s.page);
          const beforeConsole = report.consoleErrors.length;
          try {
            out = (await stage.run(s.page, {session: s})) ?? {pass: true};
          } finally {
            restoreListeners(s.page, snap);
          }
          if (out?.expectedConsoleErrors?.length && report.consoleErrors.length > beforeConsole) {
            const added = report.consoleErrors.splice(beforeConsole);
            const filtered = consumeExpectedConsoleErrors(added, out.expectedConsoleErrors);
            report.consoleErrors.push(...filtered.unexpected);
          }
        }
      } catch (error) {
        out = {pass: false, error: error?.stack || String(error), checks: []};
      }
      const stagePass = out?.pass !== false && !(Array.isArray(out?.checks) && out.checks.some(c => c?.pass === false));
      const n = countChecks(out);
      if (Array.isArray(out?.checks)) {
        for (const c of out.checks) {
          report.checks.push(typeof c === 'string' ? {name: `${stage.id}: ${c}`, pass: true} : {...c, name: `${stage.id}: ${c.name || 'check'}`});
        }
      } else {
        for (let i = 0; i < n; i++) report.checks.push({name: `${stage.id}#${i + 1}`, pass: stagePass});
      }
      report.stages.push({id: stage.id, pass: stagePass, checks: n, ms: performance.now() - t0, ...(out?.error ? {error: out.error} : {})});
    }

    if (sharedArmed && (ownedSession || existingSession)) {
      const s = existingSession || ownedSession;
      report.gpu = await s.page.evaluate(async () => {
        const d = window.__suiteGPUDevice;
        if (!d) return {validation: null, uncaptured: [], lost: null, changed: false};
        await d.queue.onSubmittedWorkDone();
        return {
          validation: (await d.popErrorScope())?.message || null,
          uncaptured: window.__suiteGPU || [],
          lost: window.__suiteGPULost,
          changed: Boolean(window.frameEngine?.renderer?.device && d !== frameEngine.renderer.device),
        };
      });
    }
    const gpuClean = !report.gpu || (!report.gpu.validation && !report.gpu.uncaptured?.length && !report.gpu.lost && !report.gpu.changed);
    report.pass = report.stages.every(s => s.pass !== false) && gpuClean && !report.errors.length && !report.consoleErrors.length;
    if (!gpuClean && !report.error) report.error = 'WebGPU validation/uncaptured error: ' + JSON.stringify(report.gpu);
    if ((report.errors.length || report.consoleErrors.length) && !report.error) {
      report.error = [...report.errors, ...report.consoleErrors].join('; ');
    }
  } catch (error) {
    report.pass = false;
    report.error = error?.stack || String(error);
  } finally {
    await ownedSession?.close().catch(() => {});
  }

  report.elapsedMs = performance.now() - started;
  report.reportedChecks = report.checks.length;
  if (reportFile) {
    const outDir = fileURLToPath(new URL('./results/', import.meta.url));
    await mkdir(outDir, {recursive: true});
    await writeFile(join(outDir, reportFile), JSON.stringify(report, null, 2));
  }
  if (cli) printSuiteResult(suiteName, report, report.elapsedMs);
  return report;
}
