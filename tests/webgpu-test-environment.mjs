// An actual active adapter is required before older browser suites are admitted.
// CPU emulation, an installed browser, and WGSL source inspection are insufficient.
import {launch, ready} from '../tools/browser.mjs';
let session;
const report = {pass: false, status: 'failed', scope: 'Active hardware WebGPU adapter only; no behavioral test acceptance'};
try {
  session = await launch({headless: true});
  await ready(session.page);
  report.adapter = await session.page.evaluate(() => {
    const info = frameEngine.renderer.device.adapterInfo;
    if (!info) throw Error('The active renderer does not expose adapter identity');
    return {vendor: info.vendor, architecture: info.architecture, device: info.device,
      description: info.description, isFallbackAdapter: info.isFallbackAdapter ?? null};
  });
  if (report.adapter.isFallbackAdapter === true || /swiftshader|llvmpipe|software|lavapipe|microsoft basic render/i.test(JSON.stringify(report.adapter))) {
    report.status = 'blocked'; report.error = 'Software WebGPU adapters do not qualify hardware tests';
  } else if (![report.adapter.vendor, report.adapter.architecture, report.adapter.device, report.adapter.description].some(Boolean)) {
    report.status = 'blocked'; report.error = 'The active hardware adapter identity could not be established';
  } else {report.pass = true; report.status = 'passed';}
} catch (error) {report.error = error.stack || error.message;}
finally {await session?.close();}
console.log(JSON.stringify(report, null, 2));
process.exitCode = report.pass ? 0 : report.status === 'blocked' ? 77 : 1;
