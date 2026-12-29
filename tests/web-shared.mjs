import {option, errorInfo, sourceIdentity, saveReport, webFailureStatus} from './native-test-harness.mjs';

if (process.argv.includes('--check-adapter')) {
  const {launch, ready} = await import('../tools/browser.mjs');
  let session;
  const report = {pass: false, status: 'failed', scope: 'Active hardware WebGPU adapter only; no behavioral test acceptance'};
  try {
    session = await launch({headless: true});
    await ready(session.page);
    report.adapter = await session.page.evaluate(() => {
      const info = frameEngine.renderer.device.adapterInfo;
      if (!info) throw Error('The active renderer does not expose adapter identity');
      return {vendor: info.vendor, architecture: info.architecture, device: info.device, description: info.description, isFallbackAdapter: info.isFallbackAdapter ?? null};
    });
    if (report.adapter.isFallbackAdapter === true || /swiftshader|llvmpipe|software|lavapipe|microsoft basic render/i.test(JSON.stringify(report.adapter))) {
      report.status = 'blocked'; report.error = 'Software WebGPU adapters do not qualify hardware tests';
    } else if (![report.adapter.vendor, report.adapter.architecture, report.adapter.device, report.adapter.description].some(Boolean)) {
      report.status = 'blocked'; report.error = 'The active hardware adapter identity could not be established';
    } else {
      report.pass = true; report.status = 'passed';
    }
  } catch (error) {
    report.error = error.stack || error.message;
  } finally {
    await session?.close();
  }
  console.log(JSON.stringify(report, null, 2));
  process.exitCode = report.pass ? 0 : report.status === 'blocked' ? 77 : 1;
} else {
  const report = {schemaVersion: 1, engine: 'web-js-frameAI', qualification: 'Shared API behavior on an actual hardware WebGPU browser; not the complete native-input/visual suite', status: 'BLOCKED', started: new Date().toISOString(), errors: []};
  let session;
  try {
    report.sourcesBefore = await sourceIdentity();
    const {launch, ready} = await import('../tools/browser.mjs');
    session = await launch({headless: process.argv.includes('--headless')});
    const {page} = session;
    page.on('pageerror', error => report.errors.push(errorInfo(error)));
    page.on('console', message => { if (process.argv.includes('--verbose') && message.text().startsWith('[shared/web]')) console.log(message.text()); });
    await ready(page);
    report.hardware = await page.evaluate(() => {
      const info = frameEngine.renderer.device.adapterInfo;
      if (!info) throw Error('The active renderer does not expose its adapter identity');
      return {isFallbackAdapter: info.isFallbackAdapter ?? null, vendor: info.vendor, architecture: info.architecture, device: info.device, description: info.description};
    });
    if (report.hardware.isFallbackAdapter === true || /swiftshader|llvmpipe|software/i.test(JSON.stringify(report.hardware))) {
      throw Object.assign(Error('Hardware WebGPU is required; software adapters cannot qualify this suite'), {code: 'HARDWARE_UNAVAILABLE'});
    }
    await page.evaluate(() => {
      window.__sharedContractGpuErrors = [];
      frameEngine.renderer.device.addEventListener('uncapturederror', event => __sharedContractGpuErrors.push(event.error.message));
      frameEngine.renderer.device.pushErrorScope('validation');
    });
    report.shared = await page.evaluate(async options => {
      const {runSharedContractSuite} = await import('/tests/shared-contract-suite.mjs');
      return runSharedContractSuite(frameAI, {...options, managedPrograms:true, progress: r => console.log(`[shared/web] ${r.status} ${r.id} (${r.ms.toFixed(1)} ms, ${r.checks} assertions)`)});
    }, {filter: option('filter', ''), schemaChecks: !process.argv.includes('--no-schema')});
    if (process.argv.includes('--legacy-suite')) {
      report.legacy = await page.evaluate(async () => {
        try { await frameAI.call('scene.new'); const {runSuite} = await import('/tests/suite.js'); const r = await runSuite(frameAI); return {status: r.pass ? 'PASS' : 'FAIL', ...r}; }
        catch (error) { return {status: 'FAIL', pass: false, error: {message: error.message, stack: error.stack}}; }
      });
    }
    report.gpu = await page.evaluate(async () => ({uncaptured: __sharedContractGpuErrors, validation: (await frameEngine.renderer.device.popErrorScope())?.message || null}));
    report.status = report.shared.pass && (!report.legacy || report.legacy.pass) && !report.errors.length && !report.gpu.validation && !report.gpu.uncaptured.length ? 'PASS' : 'FAIL';
  } catch (error) {
    report.error = errorInfo(error); report.status = webFailureStatus(error, {suiteStarted: !!report.shared});
  } finally {
    try {
      await session?.close(); report.cleanup = {ownedBrowserAndServerClosed: !!session};
      report.sourcesAfter = await sourceIdentity();
      if (report.sourcesBefore && JSON.stringify(report.sourcesBefore) !== JSON.stringify(report.sourcesAfter)) { report.status = 'FAIL'; report.sourceDrift = true; }
    } catch (error) { report.cleanupError = errorInfo(error); report.status = 'FAIL'; }
    report.finished = new Date().toISOString(); await saveReport(report, 'web-shared.json');
    process.exitCode = report.status === 'PASS' ? 0 : report.status === 'BLOCKED' ? 2 : 1;
  }
}
