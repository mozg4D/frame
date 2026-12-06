// Explicit, fail-closed orchestration. Existing web suites remain authoritative;
// CPU checks never stand in for the Windows/DX12 or real WebGPU lanes.
import {readFile, writeFile, mkdir, readdir} from 'node:fs/promises';
import {existsSync} from 'node:fs';
import {resolve, join, dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
import {execFileSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {webCPUStages} from './cpu-catalog.mjs';
import {performanceCPUStages} from './performance-regressions.mjs';
import {runProcess, qualifyStages} from './test-process.mjs';
import {parseNativeSuiteCatalog, verifyNativeBuildReceipt} from './native-test-environment.mjs';

const root = fileURLToPath(new URL('../', import.meta.url));
const args = process.argv.slice(2), scope = args.find(arg => arg.startsWith('--scope='))?.slice(8) || 'all';
if (!['all', 'cpu', 'js-cpu', 'native', 'hardware'].includes(scope)) throw Error('Use --scope=all|cpu|js-cpu|native|hardware');
const only = args.find(arg => arg.startsWith('--only='))?.slice(7)?.split(',');
const nativeTests = process.env.FRAME_NATIVE_TESTS || join(root, 'native/build/cpu/frame_core_tests' + (process.platform === 'win32' ? '.exe' : ''));
const nativeBridge = process.env.FRAME_NATIVE_CORE_BRIDGE || join(dirname(nativeTests), 'frame_core_bridge' + (process.platform === 'win32' ? '.exe' : ''));
const nativeBuildSpec = {root, receiptPath: process.env.FRAME_NATIVE_BUILD_RECEIPT || join(dirname(nativeTests), 'build-receipt.json'),
  binaries: {frame_core_tests: nativeTests, frame_core_bridge: nativeBridge}};
const hardwareTests = process.env.FRAME_NATIVE_HARDWARE_TESTS || join(root, 'native/build/RelWithDebInfo/frame_tests.exe');
const nativeDesktop = process.env.FRAME_NATIVE_DESKTOP || join(root, 'native/build/RelWithDebInfo/frame_native.exe');
const start = new Date(), runId = start.toISOString().replaceAll(/[:.]/g, '-');
const output = join(root, 'tests/results/comprehensive', runId);
await mkdir(output, {recursive: true});

async function sourceIdentity() {
  const paths = execFileSync('git', ['ls-files', '-co', '--exclude-standard', '-z'], {cwd: root, encoding: 'utf8'})
    .split('\0').filter(path => existsSync(join(root, path)) && (/\.(?:html|mjs|js|cpp|hpp|h|slang|cmake|wasm|json|py|yml|yaml|cmd|ps1)$/.test(path) || path.endsWith('CMakeLists.txt')));
  const hashes = {};
  for (const path of [...new Set(paths)].sort()) hashes[path] = createHash('sha256').update(await readFile(join(root, path))).digest('hex');
  return {commit: execFileSync('git', ['rev-parse', 'HEAD'], {cwd: root, encoding: 'utf8'}).trim(),
    treeSHA256: createHash('sha256').update(JSON.stringify(hashes)).digest('hex'), files: hashes};
}
const report = {pass: false, status: 'running', scope, startedAt: start.toISOString(), sources: await sourceIdentity(), stages: [],
  qualification: {jsCPU: 'not-run', nativeCPU: 'not-run', nativeAPI: 'not-run', nativeDesktopAPI: 'not-run', wasm: 'not-run', webgpu: 'not-run', windowsDx12: 'not-run', exhaustiveAllInputs: false}};
const stages = [], seen = new Set();
const node = (id, file, extra = [], fields = {}) => {if (seen.has(file)) return; seen.add(file); stages.push({id, command: process.execPath, args: [file, ...extra], ...fields});};

if (['all','cpu','js-cpu'].includes(scope)) {
  for (const stage of webCPUStages) {
    seen.add(resolve(root, 'tests', stage.module));
    stages.push({id: 'web-cpu.' + stage.id, command: process.execPath, args: ['tests/cpu-stage.mjs', stage.id]});
  }
  for (const name of performanceCPUStages) {
    const file = 'tests/' + name + '.mjs';
    if (!seen.has(resolve(root, file))) node('web-cpu.' + name, file);
  }
  const additional = [
    'hash-native-state','hash-bulk-reader','hash-binary-contract','hash-best-effort','hash-docs-lifecycle',
    'html-player-package-cpu','html-player-runtime-cpu','html-player-environment-cpu',
    'scene-control-data','scene-control-data-review','scene-data-docs-barrier','scene-parameters','scene-reservations',
    'scene-authoring-startup','scene-startup-diagnostics','scene-documentation','plugin-references',
    'documentation-sync','documentation-button-state','documentation-empty-editor','help-f1-state',
    'documentation-geometry','documentation-close','documentation-history','documentation-history-editor',
    'documentation-history-ime','documentation-history-memory','scene-field-writes','scene-program-runtime',
    'scene-program-plans','selection-gizmo-state','polygon-cut-topology','spline-line-cut',
    'viewport-pointer-priority','plugin-overlay-refresh','october23-picker-fixture','spline-planar-contracts',
    'viewport-prompt','viewport-placement','spline-display-samples','spline-open-cell-detection','scene-refresh-work',
  ];
  for (const name of additional) {
    const file = 'tests/' + name + '.mjs';
    if (!seen.has(resolve(root, file))) node('web-cpu.' + name, file);
  }
  node('wasm.existing', 'tests/wasm-core-phase1.mjs');
  node('wasm.combinations', 'tests/wasm-contract-matrix.mjs');
  node('web-cpu.current-source-baseline', 'tests/current-source-baseline.mjs', ['--plugins=all']);
  node('web-cpu.source-baseline-regressions', 'tests/current-source-baseline-test.mjs');
  const testFiles = (await readdir(join(root, 'tests'))).filter(name => /^(?:quad-patch-admission|test-process|native-test-environment|shared-contract-runner)\.test\.mjs$/.test(name)).map(name => 'tests/' + name);
  stages.push({id: 'test-infrastructure', command: process.execPath, args: ['--test', ...testFiles]});
}
if (['all','cpu','native'].includes(scope)) {
  if (existsSync(nativeTests)) {
    try {
      const source = await readFile(join(root, 'native/tests/CMakeLists.txt'), 'utf8');
      const expected = source.match(/set\(FRAME_CPU_SUITES\s+([^)]*)\)/)?.[1].trim().split(/\s+/) || [];
      const catalog = parseNativeSuiteCatalog(execFileSync(nativeTests, ['--list'], {cwd: root, encoding: 'utf8', timeout: 10000, maxBuffer: 1024 * 1024}), expected);
      report.nativeCatalog = catalog;
      report.nativeHardwareExclusions = catalog.filter(row => row.availability === 'unavailable');
      stages.push({id: 'native-build-provenance', run: () => verifyNativeBuildReceipt(nativeBuildSpec)});
      for (const {name, kind, availability} of catalog) {
        if (kind === 'hardware' || availability !== 'available') continue;
        stages.push({id: 'native-cpu.' + name, command: nativeTests, args: ['--suite=' + name, '--repo-root=' + root], requires: 'native-build-provenance'});
      }
      stages.push({id: 'native-cpu.RunnerScopeContracts', command: process.env.FRAME_PYTHON || (process.platform === 'win32' ? 'python' : 'python3'),
        args: ['native/tests/check_runner.py', '--binary', nativeTests], requires: 'native-build-provenance'});
    } catch (error) {stages.push({id: 'native-cpu.catalog', observation: {pass: false, status: 'failed', error: error.message}});}
  } else stages.push({id: 'native-cpu.build', blocked: 'Native CPU tests are not built; run python3 native/tests/build_cpu.py or set FRAME_NATIVE_TESTS'});
  const env = {...process.env, FRAME_NATIVE_TESTS: nativeTests, FRAME_NATIVE_CORE_BRIDGE: nativeBridge};
  node('interop.hash', 'tests/web-sync-contract.mjs', [], {env, requires: 'native-build-provenance'});
  node('shared.native', 'tests/native-shared.mjs', [], {env, requires: 'native-build-provenance'});
  stages.push({id: 'shared.native-legacy', command: process.execPath,
    args: ['tests/native-shared.mjs', '--legacy-only', '--report=tests/results/native-legacy.json'], env, requires: 'native-build-provenance'});
}
if (['all','hardware'].includes(scope)) {
  stages.push(process.platform === 'win32' && existsSync(hardwareTests)
    ? {id: 'hardware.dx12', command: hardwareTests, args: ['--repo-root=' + root], timeoutMs: 1800000}
    : {id: 'hardware.dx12', blocked: 'Windows/DX12 test executable and GPU are required; set FRAME_NATIVE_HARDWARE_TESTS'});
  for (const legacy of [false, true]) stages.push({id: 'hardware.native-api' + (legacy ? '-legacy' : ''),
    ...(process.platform === 'win32' && existsSync(nativeDesktop)
      ? {command: process.execPath, args: ['tests/native-shared.mjs', '--desktop', '--binary=' + nativeDesktop,
          ...(legacy ? ['--legacy-only'] : []), '--report=tests/results/native-desktop-' + (legacy ? 'legacy' : 'shared') + '.json'], timeoutMs: 1800000}
      : {blocked: 'A current Windows Frame desktop executable and DX12 GPU are required; set FRAME_NATIVE_DESKTOP'})});
  let browserMissing;
  try {
    const {chromium} = await import('playwright');
    const executable = process.env.FRAME_BROWSER || chromium.executablePath();
    report.browserExecutable = executable;
    if (!existsSync(executable)) browserMissing = 'Chromium is absent: ' + executable + '; install Playwright Chromium or set FRAME_BROWSER to a hardware-WebGPU-capable browser';
  } catch (error) {browserMissing = 'Playwright browser dependency is unavailable: ' + error.message;}
  stages.push({id: 'hardware.webgpu-adapter', ...(browserMissing ? {blocked: browserMissing} :
    {command: process.execPath, args: ['tests/webgpu-test-environment.mjs'], timeoutMs: 120000})});
  const browserGate = {requires: 'hardware.webgpu-adapter', ...(browserMissing ? {blocked: browserMissing} : {})};
  node('hardware.webgpu-standard', 'tests/run.mjs', ['--headless', '--plugins=all'], {timeoutMs: 3600000, ...browserGate});
  // Stress keeps every existing assertion and lengthens the hardware samples.
  stages.push({id: 'hardware.webgpu-stress', command: process.execPath,
    args: ['tests/run.mjs', '--headless', '--plugins=all', '--stress', ...(args.includes('--fixtures') ? ['--fixtures'] : [])], timeoutMs: 3600000, ...browserGate});
  node('shared.webgpu', 'tests/web-shared.mjs', ['--headless'], {timeoutMs: 600000, ...browserGate});
  node('hardware.polygon-gestures', 'tests/polygon-tool-gestures.mjs', [], {timeoutMs: 600000, ...browserGate});
}
const matches = stage => !only || only.some(id => stage.id === id || stage.id.startsWith(id + '.'));
const requirements = new Set(stages.filter(matches).map(stage => stage.requires).filter(Boolean));
const selected = stages.filter(stage => matches(stage) || requirements.has(stage.id));
if (!selected.length) throw Error('No matching stages; check --scope and --only');
report.selection = {requestedScope: scope, only: only || null, fullProfile: selected.length === stages.length,
  expectedStages: stages.length, selectedStages: selected.length,
  omittedStageIds: stages.filter(stage => !selected.includes(stage)).map(stage => stage.id)};
console.log(`[complete] scope=${scope} stages=${selected.length}; hardware absence never counts as PASS`);
const save = async () => {
  await writeFile(join(output, 'report.json'), JSON.stringify(report, null, 2));
  await writeFile(join(root, `tests/results/comprehensive-${scope}.json`), JSON.stringify(report, null, 2));
};
for (const [index, stage] of selected.entries()) {
  console.log(`[complete] START ${index + 1}/${selected.length} ${stage.id}`);
  let observed;
  const required = stage.requires && report.stages.find(row => row.id === stage.requires);
  const blocked = stage.blocked || (stage.requires && !required?.pass ? 'Required environment gate did not pass: ' + stage.requires : null);
  try { observed = stage.observation || (blocked ? {status: 'blocked', pass: false, error: blocked} : stage.run ? await stage.run() : await runProcess({...stage,
    cwd: root, log: join(output, stage.id + '.log'), heartbeat: ms => console.log(`[complete] RUNNING ${stage.id} ${(ms / 1000).toFixed(1)}s`)})); }
  catch (error) { observed = {status: 'failed', pass: false, error: error.stack || error.message}; }
  report.stages.push({id: stage.id, ...observed});
  console.log(`[complete] ${observed.status.toUpperCase()} ${stage.id}${observed.elapsedMs ? ' ' + observed.elapsedMs.toFixed(1) + ' ms' : ''}`);
  if (!observed.pass) console.log('[complete] ' + (observed.error || '').slice(0, 1000));
  await save();
}
const initialBuild = report.stages.find(stage => stage.id === 'native-build-provenance');
if (initialBuild?.pass) {
  try {
    report.finalNativeBuild = await verifyNativeBuildReceipt(nativeBuildSpec);
    report.nativeBuildStable = report.finalNativeBuild.pass && report.finalNativeBuild.receiptSHA256 === initialBuild.receiptSHA256 &&
      JSON.stringify(report.finalNativeBuild.binaries) === JSON.stringify(initialBuild.binaries);
    if (!report.nativeBuildStable) report.nativeBuildError = report.finalNativeBuild.error || 'Native build receipt or executable bytes changed during the run';
  } catch (error) {report.nativeBuildStable = false; report.nativeBuildError = error.message;}
}
report.finalSources = await sourceIdentity();
report.sourceStable = report.sources.treeSHA256 === report.finalSources.treeSHA256;
report.status = !report.sourceStable || report.nativeBuildStable === false || report.stages.some(stage => stage.status === 'failed') ? 'failed' : report.stages.some(stage => stage.status === 'blocked') ? 'blocked' : 'passed';
report.pass = report.status === 'passed';
report.elapsedMs = Date.now() - start.getTime();
report.qualificationDetails = {};
for (const [key, prefixes] of [['jsCPU',['web-cpu.']],['nativeCPU',['native-cpu.','native-build-provenance']],['nativeAPI',['shared.native']],['nativeDesktopAPI',['hardware.native-api']],['wasm',['wasm.']],['webgpu',['hardware.webgpu','shared.webgpu','hardware.polygon-gestures']],['windowsDx12',['hardware.dx12']]]) {
  const detail = qualifyStages(stages, selected, report.stages, prefixes);
  if (report.nativeBuildStable === false && ['nativeCPU','nativeAPI'].includes(key) && detail.executedStages) {
    detail.status = 'failed'; detail.invalidatedByBuildDrift = true;
  }
  report.qualificationDetails[key] = detail;
  report.qualification[key] = detail.status;
}
await save();
console.log(JSON.stringify({pass: report.pass, status: report.status, scope, sourceStable: report.sourceStable, nativeBuildStable: report.nativeBuildStable, selection: report.selection, stages: report.stages.length,
  passed: report.stages.filter(s => s.pass).length, failed: report.stages.filter(s => s.status === 'failed').map(s => s.id),
  blocked: report.stages.filter(s => s.status === 'blocked').map(s => s.id), report: `tests/results/comprehensive-${scope}.json`}, null, 2));
process.exitCode = report.pass ? 0 : report.status === 'blocked' ? 2 : 1;
