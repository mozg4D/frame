import {mkdir, writeFile, readFile, stat, readdir, rename} from 'node:fs/promises';
import {join} from 'node:path';
import {createHash} from 'node:crypto';
import {launch, ready, root} from '../tools/browser.mjs';
import {
  selectedPlugins, extraPluginsEnabled, excludedPluginResult,
  resetBrowserPage, observePluginRoutes, consumeExpectedConsoleErrors, printSuiteResult,
} from './test-policy.mjs';
import {syntax} from './syntax.mjs';
import {ensureHeavyScene} from './scenes/generate-heavy.mjs';
import {heavyPerformanceChecks, fixtureTransformChecks} from './performance-browser.mjs';
import {atomicDisplayBoundsChecks, atomicMaterialReadinessChecks} from '../plugins/atomic/tests/display-bounds.mjs';
import {hashSaveStreamingChecks, hashParentMembershipChecks} from './hash-cpu.mjs';
import {
  fileHostConcurrencyChecks, filePermissionChecks, projectSyncChecks, recentFileChecks,
  fileHostIdleChecks, fileHostChecks, fileBridgeCPUChecks,
} from './file-io-cpu.mjs';
import {
  filePermissionActivationChecks, fileHostLargeBrowserChecks, filePermissionBrowserChecks,
  fileHostBrowserChecks, consumeExpectedHostConsoleErrors, fileBridgeBrowserChecks,
  fileControlsChecks, filePlaybackChecks, importPerformanceChecks,
  geometryFormatChecks, objImportChecks, printFormatChecks, svgImportChecks, dxfImportChecks, stepImportChecks,
} from './file-io-browser.mjs';
import {pwaChecks, mobileReleaseChecks} from './popup-packaging.mjs';
import {splinePlanarContractChecks, textPresetChecks} from './spline-surfaces-cpu.mjs';
import {
  splineTopologyEditChecks, splineTopologyBrowserChecks, splineDisplaySampleChecks,
  splineModelingChecks, planarExtrudeChecks, extrudeMixedChildrenChecks, extrudePivotBrowserChecks,
  extrudeCapsBrowserChecks, splinePatchNormalChecks, generatorConstructionChecks, generatorRevisionChecks,
  surfaceEfficiencyChecks, surfaceCorrectnessChecks, surfaceRecognitionChecks,
  hardwareCatalogueChecks, october24LibraryChecks, october24StockChecks, handWorkflowChecks,
} from './spline-surfaces-browser.mjs';
import {polygonFeedbackChecks, deleteContextChecks, largeDeleteChecks} from './polygon-tools-browser.mjs';
import {booleanKernelChecks} from './boolean-unite-cpu.mjs';
import {
  booleanPatchFeedbackChecks, booleanIsoparmsChecks, booleanGpuGridChecks, booleanThreadingChecks,
  engineeringChecks, uniteGeneratorChecks, uniteQualityGpuChecks, removedVolumeChecks,
} from './boolean-unite-browser.mjs';
import {instancePolygonCageChecks, instanceSplineCPUChecks} from './replicas-instances-cpu.mjs';
import {
  instanceFileChecks, instanceSymmetryCopyChecks, instanceGeneratorChildrenChecks,
  instanceExtrudeChecks, symmetrySelectionChecks, replicaFeedbackChecks,
} from './replicas-instances-browser.mjs';
import {
  numericDisplayChecks, pointerReturnChecks, pointerReturnNegatives,
  selectionBoundsFlashChecks, objectMarqueeChecks, viewportConnectedRoutingChecks, livePreviewWorkChecks,
} from './viewport-gizmo-cpu.mjs';
import {
  viewportConnectedBrowserChecks, numericDisplayBrowserChecks, panelLayoutBrowserChecks,
  selectionBoundsFlashBrowserChecks, objectMarqueeBrowserChecks, objectBrowserMarqueeChecks,
  objectEnableChecks, november3Checks, october28Checks, axisConsistencyChecks,
  october26EditorChecks, workflowDetailChecks, october25Checks, componentFeedbackChecks,
  october24PrecisionChecks, october24LatencyChecks, october24EditorChecks, october24GeometryChecks,
  october24InteractionChecks, viewportFeedbackChecks, modelingViewportChecks, editorFinalChecks,
  october23Checks, gestureFeedbackChecks, octoberChecks, userFeedbackChecks, editorRevisionChecks,
  pointerLockChecks, interactionFeedbackChecks, pivotFeedbackChecks, modelingFeedbackChecks,
  followupChecks, releaseChecks, revisionChecks, feedbackChecks, uiChecks, nextInteractionChecks,
} from './viewport-gizmo-browser.mjs';
import {
  cornerScreenshotContractChecks, diagnosticPixelsContractChecks, cameraAnimationNavigationChecks,
  splineDepthChecks, cameraRelativeDepthChecks, splineShaderSourceContractChecks,
  polygonLineMaskContractChecks, splinePaletteCPUChecks, perspectiveClippingChecks,
  cameraHashCoordinateChecks, cameraViewStateChecks,
} from './camera-lines-cpu.mjs';
import {
  splineDepthBrowserChecks, plainPolygonLinesBrowserChecks, splinePaletteBrowserChecks,
  perspectiveClippingBrowserChecks, cameraHashBrowserChecks, cameraViewChecks,
  cameraAntialiasChecks, cameraPathTracerChecks, shaderCompileStatusChecks,
  lightingFeedbackChecks, viewLiveChecks,
} from './camera-lines-browser.mjs';
import {textureSlotDragChecks, textureDndSourceContractChecks} from './materials-uv-cpu.mjs';
import {
  textureSlotDragBrowserChecks, materialInteractionChecks, materialSharingChecks,
  mapsToolsChecks, materialEditorChecks, automaticNormalBrowserChecks,
  materialStartupChecks, materialsSelectionChecks,
} from './materials-uv-browser.mjs';
import {motionPathPerspectiveChecks, animationTransactionChecks, morphInputSettlementChecks} from './animation-morph-cpu.mjs';
import {animationTransactionBrowserChecks, october24CurvesChecks, animationFeedbackChecks, morphGestureChecks} from './animation-morph-browser.mjs';
import {collaborationChecks, sceneCreateNameCPUChecks, creationSanityCPUChecks} from './scene-control-ai-cpu.mjs';
import {sceneCreateNameBrowserChecks, creationSanityBrowserChecks, sceneInsertionChecks} from './scene-control-ai-browser.mjs';
import {
  pluginNavigationChecks, pluginIconAlignmentChecks, iconRasterContractCPUChecks,
  authoringStampCPUChecks, simdChecks,
} from './plugins-core-cpu.mjs';
import {
  pluginLoadingChecks, pluginWarningModeChecks, viewportPrinterRevisionChecks,
  pluginInfrastructureChecks, modelingPluginChecks, authoringStampBrowserChecks,
} from './plugins-core-browser.mjs';

const runStarted = performance.now();
const args = process.argv.slice(2), verbose = args.includes('--verbose') || args.includes('--json');
const output = join(root, 'tests/results');
await mkdir(output, {recursive: true});

const sourceHashes = async () => {
  const catalogue = JSON.parse(await readFile(join(root, 'plugins/index.json'), 'utf8'));
  const paths = [
    ...(await readdir(join(root, 'tests'))).filter(name => /\.(?:mjs|js|json)$/.test(name)).map(name => 'tests/' + name),
    'frame-sw.js', 'index.html', 'plugins/index.json',
  ];
  for (const manifest of catalogue) {
    const path = 'plugins/' + manifest, base = path.replace(/[^/]+$/, '');
    const data = JSON.parse(await readFile(join(root, path), 'utf8'));
    paths.push(path, ...[data.module, data.icon, ...(data.assets || [])].map(file => base + file));
  }
  return Object.fromEntries(await Promise.all([...new Set(paths)].map(async path => [path, createHash('sha256').update(await readFile(join(root, path))).digest('hex')])));
};

const report = {
  sources: await sourceHashes(),
  started: new Date().toISOString(),
  indexSHA256: createHash('sha256').update(await readFile(join(root, 'index.html'))).digest('hex'),
  profile: args.includes('--stress') ? 'stress' : 'standard',
  dpr: Number(process.env.FRAME_DPR || 1),
  plugins: selectedPlugins,
  pluginRuntimeLoads: [],
  stageTimings: [],
  errors: [],
  consoleErrors: [],
};
let session, timer;

const omittedStages = new Map(extraPluginsEnabled ? [] : [
  ['pluginIconAlignmentCPU', 'Other-plugin artwork is opt-in'],
  ['iconRasterContractCPU', 'Other-plugin artwork is opt-in'],
  ['pluginWarningModes', 'Other-plugin rendering is opt-in'],
]);

const runStage = async (name, fn) => {
  const started = performance.now();
  if (omittedStages.has(name)) {
    const value = excludedPluginResult(omittedStages.get(name));
    report[name] = value;
    if (verbose) console.log('[tests] SKIP ' + name + ' — ' + value.reason);
    return value;
  }
  if (verbose) console.log('[tests] START ' + name);
  await writeFile(join(output, 'progress.json'), JSON.stringify({profile: report.profile, dpr: report.dpr, plugins: selectedPlugins, started: report.started, stage: name, state: 'running', at: new Date().toISOString()}));
  const heartbeat = setInterval(() => console.log('[tests] RUNNING ' + name + ' ' + ((performance.now() - started) / 1000).toFixed(1) + 's'), 15000);
  let value;
  try { value = await fn(); } catch (error) { value = {pass: false, error: error.stack || String(error), checks: []}; }
  finally { clearInterval(heartbeat); }
  report[name] = value;
  const ms = performance.now() - started, pass = value?.pass !== false;
  report.stageTimings.push({stage: name, ms, pass});
  if (verbose || !pass) {
    console.log('[tests] ' + (pass ? 'PASS ' : 'FAIL ') + name + ' ' + (ms / 1000).toFixed(1) + 's' + (Array.isArray(value?.checks) ? ' ' + value.checks.filter(c => typeof c === 'string' || c.pass === true).length + '/' + value.checks.filter(c => !c.skipped).length + ' checks' : ''));
  }
  if (!pass) console.error(value.error || JSON.stringify(value.checks?.filter(c => c.pass === false)));
  await writeFile(join(output, 'progress.json'), JSON.stringify({profile: report.profile, dpr: report.dpr, plugins: selectedPlugins, started: report.started, stage: name, state: pass ? 'passed' : 'failed', at: new Date().toISOString()}));
  await writeFile(join(output, 'partial.json'), JSON.stringify(report, null, 2));
  return value;
};

if (verbose) {
  console.log('[tests] Scope: core + ' + selectedPlugins.join(',') + '; DPR ' + report.dpr + '; profile ' + report.profile + '; large fixtures ' + args.includes('--fixtures'));
}

try {
  // CPU contract stages
  report.pluginNavigationCPU = await runStage('pluginNavigationCPU', pluginNavigationChecks);
  report.hashSaveStreamingCPU = await runStage('hashSaveStreamingCPU', hashSaveStreamingChecks);
  report.numericDisplayCPU = await runStage('numericDisplayCPU', () => numericDisplayChecks());
  report.sceneCreateNameCPU = await runStage('sceneCreateNameCPU', () => sceneCreateNameCPUChecks());
  report.textureDndSourceContract = await runStage('textureDndSourceContract', () => textureDndSourceContractChecks());
  report.textureSlotDragCPU = await runStage('textureSlotDragCPU', () => textureSlotDragChecks());
  report.pluginIconAlignmentCPU = await runStage('pluginIconAlignmentCPU', () => pluginIconAlignmentChecks());
  report.iconRasterContractCPU = await runStage('iconRasterContractCPU', () => iconRasterContractCPUChecks());
  report.splineDepthCPU = await runStage('splineDepthCPU', () => splineDepthChecks());
  report.polygonLineMaskCPU = await runStage('polygonLineMaskCPU', polygonLineMaskContractChecks);
  report.cameraRelativeDepthCPU = await runStage('cameraRelativeDepthCPU', () => cameraRelativeDepthChecks());
  report.splineShaderSourceContractCPU = await runStage('splineShaderSourceContractCPU', () => splineShaderSourceContractChecks());
  report.splinePaletteCPU = await runStage('splinePaletteCPU', () => splinePaletteCPUChecks());
  report.instancePolygonCageCPU = await runStage('instancePolygonCageCPU', () => instancePolygonCageChecks());
  report.viewportConnectedRouting = await runStage('viewportConnectedRouting', () => viewportConnectedRoutingChecks());
  report.selectionBoundsFlashCPU = await runStage('selectionBoundsFlashCPU', () => selectionBoundsFlashChecks());
  report.objectMarqueeCPU = await runStage('objectMarqueeCPU', () => objectMarqueeChecks());
  report.perspectiveClippingCPU = await runStage('perspectiveClippingCPU', () => perspectiveClippingChecks());
  report.filePermissionActivation = await runStage('filePermissionActivation', () => filePermissionActivationChecks({executablePath: process.env.FRAME_BROWSER}));
  report.fileHostConcurrency = await runStage('fileHostConcurrency', () => fileHostConcurrencyChecks());
  report.filePermissionCPU = await runStage('filePermissionCPU', () => filePermissionChecks());
  report.projectSyncCPU = await runStage('projectSyncCPU', () => projectSyncChecks());
  report.recentFilesCPU = await runStage('recentFilesCPU', () => recentFileChecks());
  report.fileHostIdle = await runStage('fileHostIdle', () => fileHostIdleChecks());
  report.fileHostCPU = await runStage('fileHostCPU', () => fileHostChecks());
  report.fileBridgeCPU = await runStage('fileBridgeCPU', () => fileBridgeCPUChecks());
  report.instanceSplineCPU = await runStage('instanceSplineCPU', () => instanceSplineCPUChecks());
  report.cameraHashCoordinates = await runStage('cameraHashCoordinates', () => cameraHashCoordinateChecks());
  report.livePreviewWorkCPU = await runStage('livePreviewWorkCPU', () => livePreviewWorkChecks());
  report.atomicMaterialReadinessCPU = await runStage('atomicMaterialReadinessCPU', () => atomicMaterialReadinessChecks());
  report.atomicDisplayBoundsCPU = await runStage('atomicDisplayBoundsCPU', () => atomicDisplayBoundsChecks());
  report.aiCollaborationCPU = await runStage('aiCollaborationCPU', () => collaborationChecks());
  report.morphInputSettlement = await runStage('morphInputSettlement', () => morphInputSettlementChecks());
  report.hashParentMembership = await runStage('hashParentMembership', () => hashParentMembershipChecks());
  report.cornerScreenshotContractCPU = await runStage('cornerScreenshotContractCPU', () => cornerScreenshotContractChecks());
  report.diagnosticPixelsContractCPU = await runStage('diagnosticPixelsContractCPU', () => diagnosticPixelsContractChecks());
  report.animationTransactionCPU = await runStage('animationTransactionCPU', () => animationTransactionChecks());
  report.booleanKernelCPU = await runStage('booleanKernelCPU', booleanKernelChecks);
  report.motionPathPerspectiveCPU = await runStage('motionPathPerspectiveCPU', () => motionPathPerspectiveChecks());
  report.cameraAnimationNavigation = await runStage('cameraAnimationNavigation', () => cameraAnimationNavigationChecks());
  report.cameraViewState = await runStage('cameraViewState', () => cameraViewStateChecks());
  const indexHtmlSource = await readFile(join(root, 'index.html'), 'utf8');
  report.pointerReturn = pointerReturnChecks(indexHtmlSource);
  report.pointerReturn.negativeControls = pointerReturnNegatives(indexHtmlSource);
  report.authoringStampCPU = await runStage('authoringStampCPU', () => authoringStampCPUChecks());
  report.syntax = await runStage('syntax', () => syntax());
  report.simd = await runStage('simd', () => simdChecks());
  report.splinePlanarContracts = await runStage('splinePlanarContracts', splinePlanarContractChecks);
  report.splineTopologyEdits = await runStage('splineTopologyEdits', splineTopologyEditChecks);
  report.creationSanityCPU = await runStage('creationSanityCPU', creationSanityCPUChecks);
  report.textPresets = await runStage('textPresets', textPresetChecks);

  // Single shared Playwright session for browser stages
  session = await launch({headless: args.includes('--headless')});
  for (const context of session.browser.contexts()) await observePluginRoutes(context, report);
  const newContext = session.browser.newContext.bind(session.browser);
  session.browser.newContext = async (options = {}) => {
    const context = await newContext({...(options?.viewport === null ? {} : {deviceScaleFactor: report.dpr}), ...options});
    await observePluginRoutes(context, report);
    return context;
  };
  const {page} = session;
  page.setMaxListeners(50);
  page.on('pageerror', e => report.errors.push(e.stack || e.message));
  page.on('console', m => {
    if (m.type() === 'error') report.consoleErrors.push(m.text());
    else if (verbose && m.text().startsWith('[tests]')) console.log(m.text());
  });
  await ready(page);
  report.browserDpr = await page.evaluate(() => devicePixelRatio);
  if (report.browserDpr !== report.dpr) throw Error('Browser DPR differs from the requested test density');
  await page.evaluate(() => {
    window.__frameGPU = [];
    window.__frameGPUDevice = frameEngine.renderer.device;
    window.__suiteGPUDevice = window.__frameGPUDevice;
    window.__suiteGPU = window.__frameGPU;
    window.__frameGPULost = null;
    window.__gpuScopeDepth = 0;
    const origPush = GPUDevice.prototype.pushErrorScope;
    const origPop = GPUDevice.prototype.popErrorScope;
    GPUDevice.prototype.pushErrorScope = function(...a) { if (this === window.__frameGPUDevice) window.__gpuScopeDepth++; return origPush.apply(this, a); };
    GPUDevice.prototype.popErrorScope = function(...a) { if (this === window.__frameGPUDevice && window.__gpuScopeDepth > 0) window.__gpuScopeDepth--; return origPop.apply(this, a); };
    __frameGPUDevice.lost.then(info => { window.__frameGPULost = {reason: info.reason, message: info.message}; });
    __frameGPUDevice.addEventListener('uncapturederror', e => __frameGPU.push(e.error.message));
    __frameGPUDevice.pushErrorScope('validation');
  });

  const timeout = new Promise((_, reject) => { timer = setTimeout(() => reject(Error('Suite exceeded 10 minutes')), 600000); });
  report.suite = await runStage('suite', () => Promise.race([
    page.evaluate(async stress => {
      const {runSuite} = await import('./tests/suite.js');
      return runSuite(frameAI, {stress, progress: name => console.log('[tests] ' + name)});
    }, args.includes('--stress')),
    timeout,
  ]));
  clearTimeout(timer);

  const trackedEvents = ['pageerror', 'console', 'request', 'response', 'dialog', 'download', 'filechooser', 'popup'];
  const shared = (name, fn) => runStage(name, async () => {
    await resetBrowserPage(page);
    const snap = new Map(trackedEvents.map(ev => [ev, new Set(page.listeners(ev))]));
    const beforeConsole = report.consoleErrors.length;
    try {
      const result = (await fn(page)) ?? {pass: true};
      if (result.expectedConsoleErrors?.length && report.consoleErrors.length > beforeConsole) {
        const added = report.consoleErrors.splice(beforeConsole);
        const filtered = consumeExpectedConsoleErrors(added, result.expectedConsoleErrors);
        report.consoleErrors.push(...filtered.unexpected.map(t => `${name}: ${t}`));
      }
      if (result.checks?.some(c => c.pass === false)) result.pass = false;
      return result;
    } finally {
      for (const [ev, set] of snap) {
        for (const l of page.listeners(ev)) if (!set.has(l)) page.off(ev, l);
      }
    }
  });

  const isolated = (name, fn, nativeLock = false, delegateReload = false) => runStage(name, async () => {
    const lockSession = nativeLock ? await launch({headless: true}) : null, browserSession = lockSession || session;
    await page.evaluate(() => frameAI.call('render.stop')).catch(() => {});
    const context = await browserSession.browser.newContext({viewport: {width: 1280, height: 900}, deviceScaleFactor: Number(process.env.FRAME_DPR || 1)});
    let fixture, originalReload, armed = false, reloads = 0;
    const documents = [];
    try {
      fixture = await context.newPage();
      const fixtureConsole = [];
      fixture.on('pageerror', e => report.errors.push(name + ': ' + e.message));
      fixture.on('console', m => { if (m.type() === 'error') fixtureConsole.push({text: m.text(), url: m.location().url}); });
      const arm = async () => {
        await fixture.evaluate(() => {
          const device = frameEngine.renderer.device;
          window.__fixtureGPUDevice = device;
          window.__fixtureGPU = [];
          window.__fixtureGPULost = null;
          device.addEventListener('uncapturederror', e => __fixtureGPU.push(e.error.message));
          device.lost.then(info => { window.__fixtureGPULost = {reason: info.reason, message: info.message}; });
          device.pushErrorScope('validation');
        });
        armed = true;
      };
      const collect = async () => {
        if (!armed) return;
        armed = false;
        documents.push(await fixture.evaluate(async () => {
          const device = window.__fixtureGPUDevice;
          let queueError = null, scopeError = null, validation = null;
          try { await device.queue.onSubmittedWorkDone(); } catch (error) { queueError = error.message; }
          try { validation = (await device.popErrorScope())?.message || null; } catch (error) { scopeError = error.message; }
          return {validation, queueError, scopeError, uncaptured: window.__fixtureGPU, lost: window.__fixtureGPULost, changed: device !== frameEngine.renderer?.device};
        }));
      };
      const failed = d => d.validation || d.queueError || d.scopeError || d.uncaptured.length || d.lost || d.changed;
      originalReload = fixture.reload;
      fixture.reload = async (...options) => {
        await collect();
        if (failed(documents.at(-1))) throw Error('GPU validation before document reload: ' + JSON.stringify(documents.at(-1)));
        const response = await originalReload.apply(fixture, options);
        reloads++;
        await ready(fixture);
        await arm();
        return response;
      };
      await fixture.goto(browserSession.url + '/index.html');
      await ready(fixture);
      await arm();
      const result = await (delegateReload ? fn(fixture, {reloadPage: async () => { await fixture.reload(); return documents.at(-1); }}) : fn(fixture));
      await collect();
      const consoleResult = consumeExpectedHostConsoleErrors(fixtureConsole, result.expectedConsoleErrors);
      result.expectedNetworkConsole = consoleResult.matched;
      report.consoleErrors.push(...consoleResult.unexpected.map(m => name + ': ' + m.text));
      result.gpu = {validation: documents.map(d => d.validation).filter(Boolean).join('\n') || null, uncaptured: documents.flatMap(d => d.uncaptured), documents, documentCount: documents.length};
      if (reloads) (result.checks ??= []).push({name: 'GPU validation covers every reloaded document', pass: documents.length === reloads + 1});
      if (documents.some(failed) || result.checks?.some(c => c.pass === false)) {
        result.pass = false;
        result.error ||= JSON.stringify(result.gpu);
      }
      return result;
    } finally {
      if (fixture && originalReload) fixture.reload = originalReload;
      await context.close();
      await lockSession?.close();
    }
  });

  // Shared-page browser stages (reset cleanly via scene.new + view.set between checks)
  report.perspectiveClippingBrowser = await shared('perspectiveClippingBrowser', perspectiveClippingBrowserChecks);
  report.viewportConnectedBrowser = await shared('viewportConnectedBrowser', viewportConnectedBrowserChecks);
  report.selectionBoundsFlashBrowser = await shared('selectionBoundsFlashBrowser', selectionBoundsFlashBrowserChecks);
  report.objectMarqueeBrowser = await shared('objectMarqueeBrowser', objectMarqueeBrowserChecks);
  report.splinePaletteBrowser = await shared('splinePaletteBrowser', splinePaletteBrowserChecks);
  report.plainPolygonLinesBrowser = await shared('plainPolygonLinesBrowser', plainPolygonLinesBrowserChecks);
  report.creationSanityBrowser = await shared('creationSanityBrowser', creationSanityBrowserChecks);
  report.numericDisplayBrowser = await shared('numericDisplayBrowser', numericDisplayBrowserChecks);
  report.sceneCreateNameBrowser = await shared('sceneCreateNameBrowser', sceneCreateNameBrowserChecks);
  report.animationTransactionBrowser = await shared('animationTransactionBrowser', animationTransactionBrowserChecks);
  report.objectEnable = await shared('objectEnable', objectEnableChecks);
  report.splineDisplaySamples = await shared('splineDisplaySamples', p => splineDisplaySampleChecks(p, {expectReuse: true}));
  report.removedVolume = await shared('removedVolume', removedVolumeChecks);
  report.uniteQualityGpu = await shared('uniteQualityGpu', uniteQualityGpuChecks);
  report.handWorkflow = await shared('handWorkflow', handWorkflowChecks);
  report.november3 = await isolated('november3', november3Checks);
  report.instanceExtrude = await shared('instanceExtrude', instanceExtrudeChecks);
  report.extrudeMixedChildren = await shared('extrudeMixedChildren', extrudeMixedChildrenChecks);
  report.extrudePivot = await shared('extrudePivot', extrudePivotBrowserChecks);
  report.extrudeCaps = await shared('extrudeCaps', extrudeCapsBrowserChecks);
  report.instanceGeneratorChildren = await shared('instanceGeneratorChildren', instanceGeneratorChildrenChecks);
  report.booleanPatchFeedback = await shared('booleanPatchFeedback', booleanPatchFeedbackChecks);
  report.booleanIsoparms = await shared('booleanIsoparms', booleanIsoparmsChecks);
  report.booleanGpuGrid = await shared('booleanGpuGrid', booleanGpuGridChecks);
  report.symmetrySelection = await shared('symmetrySelection', symmetrySelectionChecks);
  report.instanceSymmetryCopy = await shared('instanceSymmetryCopy', instanceSymmetryCopyChecks);
  report.generatorConstruction = await shared('generatorConstruction', generatorConstructionChecks);
  report.generatorRevision = await shared('generatorRevision', generatorRevisionChecks);
  report.cameraHashBrowser = await shared('cameraHashBrowser', cameraHashBrowserChecks);
  report.objectBrowserMarquee = await shared('objectBrowserMarquee', objectBrowserMarqueeChecks);
  report.axisConsistency = await shared('axisConsistency', axisConsistencyChecks);
  report.workflowDetails = await shared('workflowDetails', workflowDetailChecks);
  report.polygonFeedback = await shared('polygonFeedback', polygonFeedbackChecks);
  report.october25 = await shared('october25', october25Checks);
  report.mapsTools = await shared('mapsTools', mapsToolsChecks);
  report.viewportPrinterRevision = await isolated('viewportPrinterRevision', viewportPrinterRevisionChecks);
  report.october26Editor = await shared('october26Editor', october26EditorChecks);
  report.componentFeedback = await shared('componentFeedback', componentFeedbackChecks);
  report.october24Precision = await shared('october24Precision', october24PrecisionChecks);
  report.october24Interaction = await shared('october24Interaction', october24InteractionChecks);
  report.october24Geometry = await shared('october24Geometry', october24GeometryChecks);
  report.october24Editor = await shared('october24Editor', october24EditorChecks);
  report.october24Library = await shared('october24Library', october24LibraryChecks);
  report.hardwareCatalogue = await shared('hardwareCatalogue', hardwareCatalogueChecks);
  report.october24Curves = await shared('october24Curves', october24CurvesChecks);
  report.october24Latency = await shared('october24Latency', october24LatencyChecks);
  report.cameraView = await shared('cameraView', cameraViewChecks);
  report.cameraAntialias = await shared('cameraAntialias', cameraAntialiasChecks);
  report.cameraPathTracer = await shared('cameraPathTracer', cameraPathTracerChecks);
  report.modelingViewport = await shared('modelingViewport', modelingViewportChecks);
  report.editorFinal = await shared('editorFinal', editorFinalChecks);
  report.animationFeedback = await shared('animationFeedback', animationFeedbackChecks);
  report.objImport = await isolated('objImport', objImportChecks);
  report.svgImport = await shared('svgImport', svgImportChecks);
  report.surfaceRecognition = await shared('surfaceRecognition', surfaceRecognitionChecks);
  report.surfaceCorrectness = await shared('surfaceCorrectness', surfaceCorrectnessChecks);
  report.largeDelete = await shared('largeDelete', largeDeleteChecks);
  report.deleteContext = await shared('deleteContext', deleteContextChecks);
  report.splineTopologyBrowser = await shared('splineTopologyBrowser', splineTopologyBrowserChecks);
  report.octoberFeedback = await shared('octoberFeedback', octoberChecks);
  report.userFeedback = await shared('userFeedback', userFeedbackChecks);
  report.gestureFeedback = await shared('gestureFeedback', gestureFeedbackChecks);
  report.morphGesture = await shared('morphGesture', morphGestureChecks);
  report.importPerformance = await shared('importPerformance', importPerformanceChecks);
  report.materialEditor = await shared('materialEditor', materialEditorChecks);
  report.automaticNormal = await shared('automaticNormal', automaticNormalBrowserChecks);
  report.materialsSelection = await shared('materialsSelection', materialsSelectionChecks);
  report.editorRevision = await shared('editorRevision', editorRevisionChecks);
  report.interaction = await shared('interaction', interactionFeedbackChecks);
  report.pivotFeedback = await shared('pivotFeedback', pivotFeedbackChecks);
  report.replicaFeedback = await shared('replicaFeedback', replicaFeedbackChecks);
  report.modeling = await shared('modeling', modelingFeedbackChecks);
  report.lightingFeedback = await shared('lightingFeedback', lightingFeedbackChecks);
  report.ui = await shared('ui', uiChecks);
  report.feedback = await shared('feedback', feedbackChecks);
  report.engineering = await shared('engineering', engineeringChecks);
  report.next = await shared('next', nextInteractionChecks);
  report.revisions = await shared('revisions', revisionChecks);
  report.release = await shared('release', releaseChecks);
  report.followup = await shared('followup', followupChecks);

  // Isolated-context stages (reloads, route interception, cold startup shelf/asset counts, mocked pickers/workers, pointer lock)
  report.splineDepthBrowser = await isolated('splineDepthBrowser', splineDepthBrowserChecks);
  report.panelLayoutBrowser = await isolated('panelLayoutBrowser', panelLayoutBrowserChecks);
  report.authoringStampBrowser = await isolated('authoringStampBrowser', authoringStampBrowserChecks);
  report.uniteGenerator = await isolated('uniteGenerator', uniteGeneratorChecks);
  report.splinePatchNormals = await isolated('splinePatchNormals', splinePatchNormalChecks);
  report.booleanThreading = await isolated('booleanThreading', booleanThreadingChecks);
  report.instanceFiles = await isolated('instanceFiles', instanceFileChecks);
  report.planarExtrude = await isolated('planarExtrude', planarExtrudeChecks);
  report.surfaceEfficiency = await isolated('surfaceEfficiency', surfaceEfficiencyChecks);
  report.filePlayback = await isolated('filePlayback', filePlaybackChecks);
  report.october28 = await isolated('october28', october28Checks);
  report.fileBridgeBrowser = await isolated('fileBridgeBrowser', fileBridgeBrowserChecks);
  report.fileHostBrowser = await isolated('fileHostBrowser', fileHostBrowserChecks);
  report.fileHostLargeBrowser = await isolated('fileHostLargeBrowser', p => fileHostLargeBrowserChecks(p));
  report.filePermissionBrowser = await isolated('filePermissionBrowser', filePermissionBrowserChecks);
  report.fileControls = await isolated('fileControls', fileControlsChecks, false, true);
  report.splineModeling = await isolated('splineModeling', splineModelingChecks);
  report.pluginWarningModes = await isolated('pluginWarningModes', pluginWarningModeChecks);
  report.pluginInfrastructure = await isolated('pluginInfrastructure', pluginInfrastructureChecks);
  report.materialInteraction = await isolated('materialInteraction', materialInteractionChecks);
  report.materialSharing = await isolated('materialSharing', materialSharingChecks);
  report.october24Stock = await isolated('october24Stock', october24StockChecks);
  report.shaderCompileStatus = await isolated('shaderCompileStatus', shaderCompileStatusChecks);
  report.viewportFeedback = await isolated('viewportFeedback', viewportFeedbackChecks);
  report.october23 = await isolated('october23', october23Checks);
  report.mobileRelease = await isolated('mobileRelease', mobileReleaseChecks);
  report.pluginLoading = await runStage('pluginLoading', () => pluginLoadingChecks(session.browser));
  report.pwa = await runStage('pwa', () => pwaChecks(session.browser));
  report.geometryFormats = await isolated('geometryFormats', geometryFormatChecks);
  report.printFormats = await isolated('printFormats', printFormatChecks);
  report.dxfImport = await isolated('dxfImport', dxfImportChecks);
  report.stepImport = await isolated('stepImport', stepImportChecks);
  report.modelingPlugins = await isolated('modelingPlugins', modelingPluginChecks);
  report.textureSlotDrag = await isolated('textureSlotDrag', textureSlotDragBrowserChecks);
  report.materialStartup = await isolated('materialStartup', materialStartupChecks);
  report.sceneInsertion = await isolated('sceneInsertion', sceneInsertionChecks);
  report.pointerLock = await isolated('pointerLock', pointerLockChecks, true);

  report.gpu = await page.evaluate(async () => {
    await frameAI.call('scene.inspect');
    while (window.__gpuScopeDepth > 1) {
      const inner = await __frameGPUDevice.popErrorScope();
      if (inner?.message) window.__frameGPU.push(inner.message);
    }
    await __frameGPUDevice.queue.onSubmittedWorkDone();
    return {
      validation: (await __frameGPUDevice.popErrorScope())?.message || null,
      uncaptured: window.__frameGPU,
      lost: window.__frameGPULost,
      changed: __frameGPUDevice !== frameEngine.renderer.device,
    };
  });
  report.viewLive = await runStage('viewLive', () => viewLiveChecks(page));

  if (args.includes('--fixtures')) {
    report.heavyFixture = await runStage('heavyFixture', ensureHeavyScene);
    report.fixtures = [];
    for (const name of ['frame-spline-regular.hash', 'test.stl', 'stress-mesh-100m.hash']) {
      const fixtureURL = name === 'stress-mesh-100m.hash' ? report.heavyFixture.url : 'tests/scenes/' + name;
      if (!fixtureURL) continue; // The failed generator is already reported by heavyFixture.
      try { await stat(join(root, fixtureURL)); }
      catch { report.fixtures.push({name, skipped: 'Not present at ' + fixtureURL}); if (verbose) console.log('[tests] SKIP fixture ' + name); continue; }
      const result = await runStage('fixture:' + name, async () => {
        const context = await session.browser.newContext({viewport: {width: 1280, height: 900}, deviceScaleFactor: report.dpr});
        try {
          const fixture = await context.newPage();
          fixture.on('pageerror', e => report.errors.push(name + ': ' + e.message));
          await fixture.goto(session.url + '/index.html');
          await ready(fixture);
          await fixture.evaluate(() => {
            window.__fixtureGPU = [];
            frameEngine.renderer.device.addEventListener('uncapturederror', e => __fixtureGPU.push(e.error.message));
            frameEngine.renderer.device.pushErrorScope('validation');
          });
          const started = performance.now();
          await fixture.evaluate(url => frameAI.call('scene.open', {url}), fixtureURL);
          const state = await fixture.evaluate(() => frameAI.call('scene.inspect'));
          if (!state.objects.length || !state.stats.triangles) throw Error('Fixture is empty: ' + name);
          // Authoring imports exact STL vertices. The saved benchmark uses an additional GPU weld.
          if (name === 'test.stl' && (state.stats.triangles !== 1571149 || state.objects.find(o => o.mesh)?.mesh.vertices !== 785534)) {
            throw Error('Unexpected exact STL topology');
          }
          if (name === 'stress-mesh-100m.hash' && state.stats.triangles !== 100548288) throw Error('Unexpected stress mesh topology');
          const heavyPerformance = name === 'stress-mesh-100m.hash' ? await heavyPerformanceChecks(fixture, state) : null;
          if (heavyPerformance && !heavyPerformance.pass) throw Error(heavyPerformance.error);
          const loadMs = performance.now() - started, focus = state.objects.find(n => !n.parent)?.hash || state.objects.find(n => n.mesh)?.hash;
          const view = await fixture.evaluate(f => frameAI.call('view.set', {single: true, index: 0, mode: 'object', shading: 'solid', focus: f}), focus);
          const frames = await fixture.evaluate(() => frameAI.call('diagnostics.frame', {frames: 4}));
          const transforms = name === 'stress-mesh-100m.hash' ? await fixtureTransformChecks(fixture, state) : undefined;
          const gpu = await fixture.evaluate(async () => ({validation: (await frameEngine.renderer.device.popErrorScope())?.message || null, uncaptured: window.__fixtureGPU}));
          return {name, pass: !gpu.validation && !gpu.uncaptured.length, loadMs, state, view, heavyPerformance, frames, transforms, gpu};
        } finally { await context.close(); }
      });
      report.fixtures.push({name, ...result});
    }
  }
  await page.goto(session.url + '/index.html');
  await ready(page);
  report.startup = await runStage('startup', () => page.evaluate(() => frameAI.call('scene.inspect')));
  report.pass = Object.values(report).every(value => value?.pass !== false) &&
    !report.gpu.validation && !report.gpu.uncaptured.length && !report.gpu.lost && !report.gpu.changed &&
    !report.errors.length && !report.consoleErrors.length && report.startup.objects.length === 0;
} catch (e) {
  report.pass = false;
  report.errors.push(e.stack || e.message);
  if (session) await session.page.screenshot({path: join(output, 'failure.png')}).catch(() => {});
} finally {
  clearTimeout(timer);
  await session?.close();
  report.finished = new Date().toISOString();
  report.sourcesAfter = await sourceHashes();
  if (JSON.stringify(report.sources) !== JSON.stringify(report.sourcesAfter)) {
    report.pass = false;
    report.errors.push('Runtime or installed plugin assets changed while tests were running');
  }
  report.indexSHA256After = createHash('sha256').update(await readFile(join(root, 'index.html'))).digest('hex');
  if (report.indexSHA256After !== report.indexSHA256) {
    report.pass = false;
    report.errors.push('index.html changed while tests were running');
  }
  await writeFile(join(output, 'partial.json'), JSON.stringify(report, null, 2));
  await rename(join(output, 'partial.json'), join(output, 'latest.json'));
}

const totalAssertions = Object.values(report).reduce((sum, r) => sum + (Array.isArray(r?.checks) ? r.checks.length : Number.isInteger(r?.checks) ? r.checks : 0), report.suite?.assertions || 0);
const failedStages = Object.entries(report).filter(([, r]) => r?.pass === false).map(([stage, r]) => ({stage, error: r.error}));
if (report.pass && !verbose) {
  printSuiteResult('frame-tests', {pass: true, assertions: totalAssertions}, performance.now() - runStarted);
} else {
  console.log(JSON.stringify({
    pass: report.pass, profile: report.profile, assertions: totalAssertions,
    failed: failedStages, errors: report.errors, consoleErrors: report.consoleErrors,
    report: join(output, 'latest.json'),
  }, null, 2));
}
process.exitCode = report.pass ? 0 : 1;
