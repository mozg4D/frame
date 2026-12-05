// Read-only inventory, not a coverage certification. It executes only native
// discovery (--list/listTools); it never runs application test scenarios.
import {readFile, mkdir, writeFile} from 'node:fs/promises';
import {execFile} from 'node:child_process';
import {promisify} from 'node:util';
import {createHash} from 'node:crypto';
import {resolve, relative, dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
import {connectNativeBridge} from './native-bridge.mjs';

const root = fileURLToPath(new URL('../', import.meta.url));
const execute = promisify(execFile);
const digest = value => createHash('sha256').update(value).digest('hex');
const normalized = path => path.replaceAll('\\', '/');
const repoPath = path => normalized(relative(root, resolve(root, path)));
const unique = values => [...new Set(values)].sort();
const message = error => ({message: error.message || String(error), code: error.code});

/** An actual asserted scenario is stronger evidence than registration or a
 * successful call counter. Setup and expected-rejection calls stay separate.
 * Historical receipts lack per-call outcomes, which is recorded explicitly. */
export function classifyCommandEvidence(registry, shared) {
  const registered = new Map(registry.map(tool => [tool.name, tool]));
  const aggregates = shared?.commandEvidence || {};
  const cases = shared?.results || [];
  const passed = row => row.status === 'PASS' && Array.isArray(row.checks) && row.checks.length > 0 && row.checks.every(check => check.pass === true);
  const invoked = (row, name) => row.tools?.includes(name) || row.timings?.some(call => call.name === name);
  const names = unique([...registered.keys(), ...Object.keys(aggregates), ...cases.flatMap(row => row.tools || [])]);
  const commands = names.map(name => {
    const calls = aggregates[name];
    const behavior = cases.filter(row => passed(row) && row.intent !== 'rejection' && row.timings?.some(call => call.name === name && call.intent === 'behavior'));
    const rejections = cases.filter(row => passed(row) && row.timings?.some(call => call.name === name && call.intent === 'rejection'));
    const attempted = cases.filter(row => invoked(row, name));
    const classification = !shared ? 'unknown' : behavior.length ? 'passing-behavior-scenario' : rejections.length ? 'rejection-only' : attempted.length || calls ? 'attempted-without-passing-case' : 'not-observed';
    return {name, registered: registered.has(name), schema: registered.get(name) || null, classification,
      successCalls: calls?.successCalls ?? null, rejectedCalls: calls?.rejectedCalls ?? null,
      passingBehaviorCases: behavior.map(row => row.id),
      canonicalBehaviorCases: behavior.filter(row => row.family !== 'native-specific').map(row => row.id),
      nativeSpecificBehaviorCases: behavior.filter(row => row.family === 'native-specific').map(row => row.id),
      passingRejectionCases: rejections.map(row => row.id),
      failedCases: attempted.filter(row => row.status === 'FAIL').map(row => ({id: row.id, error: row.error?.message || null})),
      missingPerCallOutcome: attempted.some(row => row.timings?.some(call => call.name === name && !('outcome' in call)))};
  });
  const selected = classification => commands.filter(row => row.registered && row.classification === classification).map(row => row.name);
  return {evidenceAvailable: !!shared, registeredCount: registry.length, commands,
    passingBehavior: selected('passing-behavior-scenario'), rejectionOnly: selected('rejection-only'),
    attemptedWithoutPassingCase: selected('attempted-without-passing-case'), notObserved: selected('not-observed'),
    missingInvokedAPIs: commands.filter(row => !row.registered).map(row => row.name),
    qualification: 'A passing behavior scenario must contain assertions and a behavior-intent invocation. This does not prove every effect of that command. Expected rejections and setup calls do not establish positive behavior. Per-call success is unknown where an older receipt contains only aggregate outcomes.'};
}

// This is deliberately a conservative lexical inventory, not a JS evaluator.
// Conditional imports and unresolved dynamic expressions are named in output.
export function scanModuleLinks(source) {
  const links = [];
  const keywords = new Set();
  // Ignore examples embedded in ordinary strings/comments. Template contents
  // are not evaluated; computed/module-generation paths stay explicitly unknown.
  for (let i = 0; i < source.length;) {
    const c = source[i];
    if (source.startsWith('//', i)) {const end = source.indexOf('\n', i + 2); i = end < 0 ? source.length : end; continue;}
    if (source.startsWith('/*', i)) {const end = source.indexOf('*/', i + 2); i = end < 0 ? source.length : end + 2; continue;}
    if (c === '"' || c === "'" || c === '`') {
      i++; while (i < source.length) {if (source[i] === '\\') i += 2; else if (source[i++] === c) break;} continue;
    }
    if (/[A-Za-z_$]/.test(c)) {
      const start = i++; while (i < source.length && /[A-Za-z0-9_$]/.test(source[i])) i++;
      if (['import', 'export'].includes(source.slice(start, i)) && source[start - 1] !== '.') keywords.add(start);
      continue;
    }
    i++;
  }
  const add = (specifier, kind, offset) => links.push({specifier, kind, line: source.slice(0, offset).split('\n').length});
  const staticImport = /\b(?:import|export)\s+(?:(?:\{[^}]*\}|\*\s+(?:as\s+\w+)?|[\w$,\s]+)\s+from\s*)?(['"])([^'"\r\n]+)\1/g;
  for (const match of source.matchAll(staticImport)) if (keywords.has(match.index)) add(match[2], 'static-import', match.index);
  const dynamicImport = /\bimport\s*\(\s*(['"`])([^'"`\r\n]+)\1\s*\)/g;
  const literalStarts = new Set();
  for (const match of source.matchAll(dynamicImport)) {
    if (!keywords.has(match.index) || match[2].includes('${')) continue;
    literalStarts.add(match.index); add(match[2], 'literal-dynamic-import', match.index);
  }
  const unresolvedDynamicImports = [...source.matchAll(/\bimport\s*\(/g)].filter(match => keywords.has(match.index) && !literalStarts.has(match.index))
    .map(match => ({line: source.slice(0, match.index).split('\n').length, expression: source.slice(match.index, match.index + 160).split('\n')[0]}));
  return {links, unresolvedDynamicImports};
}

function literalStringArray(source, name) {
  const expression = new RegExp('(?:const|export\\s+const)\\s+' + name + '\\s*=\\s*\\[([\\s\\S]*?)\\]\\s*;');
  const match = expression.exec(source);
  if (!match) throw Error(`Unable to inventory literal ${name} array`);
  const values = [...match[1].matchAll(/(['"])([^'"\\]*)\1/g)].map(item => item[2]);
  const remaining = match[1].replace(/(['"])([^'"\\]*)\1/g, '').replace(/[\s,]/g, '');
  if (remaining) throw Error(`Nonliteral ${name} array needs an explicit inventory adapter`);
  return values;
}

async function collectModuleGraph(files, read, unknowns) {
  const modules = files.filter(path => /\.(?:mjs|js)$/.test(path) && /^(?:tests\/|plugins\/[^/]+\/tests\/)/.test(path));
  const known = new Set(files), graph = new Map(), unresolved = [], scanned = new Set();
  const resolveLink = (owner, link) => {
    const spec = link.specifier;
    if (!spec.startsWith('.') && !spec.startsWith('/')) return null;
    let path = spec.startsWith('/') ? spec.slice(1) : repoPath(resolve(root, dirname(owner), spec));
    let resolution = 'module-relative';
    // import('./tests/suite.js') inside page.evaluate resolves at /index.html.
    if (!known.has(path) && /^\.\/(?:tests|plugins)\//.test(spec) && known.has(spec.slice(2))) {
      path = spec.slice(2); resolution = 'browser-origin-relative';
    }
    if (!known.has(path)) {unresolved.push({owner, ...link, candidate: path, reason: 'literal target not present'}); return null;}
    return {target: path, ...link, resolution};
  };
  const queue = [...modules, 'tools/browser.mjs'];
  for (let offset = 0; offset < queue.length; offset++) {
    const owner = queue[offset];
    if (scanned.has(owner) || !/\.(?:mjs|js)$/.test(owner)) continue;
    scanned.add(owner);
    const source = await read(owner, 'utf8');
    const parsed = scanModuleLinks(source);
    const links = parsed.links.map(link => resolveLink(owner, link)).filter(Boolean);
    graph.set(owner, links);
    for (const link of links) if (/\.(?:mjs|js)$/.test(link.target)) queue.push(link.target);
    for (const expression of parsed.unresolvedDynamicImports) unresolved.push({owner, ...expression, reason: 'computed import; not statically resolved'});
  }
  const add = (owner, target, kind, detail) => {
    target = repoPath(target);
    if (!known.has(target)) {unknowns.push({area: 'module-graph', owner, target, reason: 'declared runner target missing'}); return;}
    const edges = graph.get(owner) || []; edges.push({target, kind, detail}); graph.set(owner, edges);
  };
  // Read the owning manifests; do not import or execute arbitrary test modules.
  const cpuSource = await read('tests/cpu-catalog.mjs', 'utf8');
  const cpuJSON = /export const webCPUStages\s*=\s*(\[[\s\S]*?\]);/.exec(cpuSource);
  if (!cpuJSON) throw Error('CPU catalog no longer exposes its literal manifest');
  const cpuStages = JSON.parse(cpuJSON[1]);
  for (const stage of cpuStages) add('tests/cpu-stage.mjs', resolve(root, 'tests', stage.module), 'declared-cpu-stage', stage.id);
  const performanceNames = literalStringArray(await read('tests/performance-regressions.mjs', 'utf8'), 'performanceCPUStages');
  for (const name of performanceNames) add('tests/performance-regressions.mjs', 'tests/' + name + '.mjs', 'declared-performance-stage', name);
  const comprehensive = await read('tests/comprehensive.mjs', 'utf8');
  for (const name of literalStringArray(comprehensive, 'additional')) add('tests/comprehensive.mjs', 'tests/' + name + '.mjs', 'declared-additional-stage', 'scope all/cpu/js-cpu');
  for (const stage of cpuStages) add('tests/comprehensive.mjs', resolve(root, 'tests', stage.module), 'declared-cpu-stage', stage.id);
  for (const match of comprehensive.matchAll(/\bnode\(\s*['"]([^'"]+)['"]\s*,\s*['"]([^'"]+\.(?:mjs|js))['"]/g)) add('tests/comprehensive.mjs', match[2], 'declared-process-stage', match[1]);
  for (const match of comprehensive.matchAll(/args:\s*\[\s*['"](tests\/[^'"]+\.(?:mjs|js))['"]/g)) add('tests/comprehensive.mjs', match[1], 'declared-process-arguments', 'conditional scope/flags');
  const infrastructurePattern = /filter\(name\s*=>\s*\/((?:\\.|[^/])+)\/([gimsuy]*)\.test\(name\)\)/.exec(comprehensive);
  if (infrastructurePattern) {
    const pattern = new RegExp(infrastructurePattern[1], infrastructurePattern[2]);
    for (const module of modules.filter(path => /^tests\/[^/]+$/.test(path))) if (pattern.test(module.slice(6))) add('tests/comprehensive.mjs', module, 'declared-infrastructure-test', 'node --test');
  } else unknowns.push({area: 'module-graph', reason: 'Infrastructure test selector could not be statically expanded'});
  const entrypoints = ['tests/run.mjs', 'tests/native-shared.mjs', 'tests/web-shared.mjs', 'tests/comprehensive.mjs'];
  const reachability = Object.fromEntries(entrypoints.map(entry => {
    const pending = [entry], reached = new Set();
    for (let i = 0; i < pending.length; i++) {
      if (reached.has(pending[i])) continue;
      reached.add(pending[i]); pending.push(...(graph.get(pending[i]) || []).map(link => link.target));
    }
    return [entry, {reachableTestModules: modules.filter(path => reached.has(path)), totalReachableSources: reached.size,
      unknownDynamicImports: unresolved.filter(item => reached.has(item.owner))}];
  }));
  const allReached = new Set(Object.values(reachability).flatMap(value => value.reachableTestModules));
  return {method: 'Lexical local imports plus current explicit CPU/performance/comprehensive catalogs. Potential reachability includes optional branches and imported helpers; it is not evidence that a module or assertion executed.',
    scope: 'Repository tests/**/*.mjs|js and plugins/*/tests/**/*.mjs|js; ignored results/build/dependencies excluded by git inventory',
    modules: modules.map(path => ({path, role: /\/(?:scenes|fixtures)\//.test(path) ? 'fixture-module-or-generator' : /\.test\.mjs$/.test(path) ? 'node-test-module' : 'test-module-or-helper',
      reachableFrom: entrypoints.filter(entry => reachability[entry].reachableTestModules.includes(path))})),
    entrypoints: reachability, notReachableFromTheseEntrypoints: modules.filter(path => !allReached.has(path)),
    unresolvedImports: unresolved, edges: Object.fromEntries([...graph].map(([owner, links]) => [owner, links])),
    executionUnknowns: ['Imported helpers may contain no assertions. Import reachability is not execution coverage.',
      'Plugins, workers, generated code, computed imports and CLI conditions require runtime receipts.',
      'The inventory does not execute fixture generators, downloads, browser suites or mutation controls.']};
}

async function chooseEvidence(explicit, candidates, read, unknowns, engine) {
  const available = [];
  for (const path of explicit ? [explicit] : candidates) {
    try {
      const report = JSON.parse(await read(path, 'utf8'));
      if (report.engine !== engine) throw Error(`Expected ${engine}, got ${report.engine}`);
      available.push({path: repoPath(path), report});
    } catch (error) {
      if (explicit) throw Error(`Cannot read requested evidence ${path}: ${error.message}`);
      if (error.code !== 'ENOENT') unknowns.push({area: 'evidence', path, ...message(error)});
    }
  }
  available.sort((a, b) => Number(!!b.report.shared && !b.report.shared.filter) - Number(!!a.report.shared && !a.report.shared.filter)
    || String(b.report.finished || b.report.started).localeCompare(String(a.report.finished || a.report.started)));
  return available[0] || null;
}

async function evidenceIdentity(evidence, read) {
  if (!evidence) return {available: false, reason: 'No matching execution receipt exists; absence is not a pass'};
  const report = evidence.report, before = report.sourcesBefore || {}, changed = [], missing = [];
  for (const [path, expected] of Object.entries(before)) {
    try {const actual = digest(await read(path)); if (actual !== expected) changed.push({path, expected, actual});}
    catch (error) {missing.push({path, ...message(error)});}
  }
  const sourceDriftDuringRun = report.sourceDrift === true || !!report.sourcesAfter && JSON.stringify(before) !== JSON.stringify(report.sourcesAfter);
  return {available: true, path: evidence.path, sha256: digest(await read(evidence.path)), engine: report.engine,
    status: report.status, started: report.started, finished: report.finished, sourceDriftDuringRun,
    sourcesMatchCurrent: Object.keys(before).length ? !sourceDriftDuringRun && !changed.length && !missing.length : null,
    changedSources: changed, unavailableSources: missing, shared: report.shared ? {status: report.shared.status,
      passed: report.shared.passed, failed: report.shared.failed, assertions: report.shared.assertions,
      selectedCases: report.shared.selectedCases, availableCases: report.shared.availableCases, filter: report.shared.filter} : null,
    error: report.error || null,
    qualification: 'These are historical execution observations. A changed or unavailable source identity prevents treating them as qualification of the current tree.'};
}

async function nativeCatalog(executable, read, unknowns) {
  const source = await read('native/src/tests/main_tests.cpp', 'utf8');
  const section = /const std::vector<Suite> suites = \{([\s\S]*?)\n    bool matched/.exec(source);
  const registeredInSource = unique([...(section?.[1] || '').matchAll(/\{"([^"]+)",\s*"(cpu|mixed|hardware)"/g)].map(match => match[1]))
    .map(name => ({name, scope: new RegExp('\\{"' + name + '",\\s*"(cpu|mixed|hardware)"').exec(section[1])[1]}));
  const cmake = await read('native/tests/CMakeLists.txt', 'utf8');
  const cmakeList = /set\(FRAME_CPU_SUITES([\s\S]*?)\)/.exec(cmake);
  const ctestCpuSuites = (cmakeList?.[1] || '').trim().split(/\s+/).filter(Boolean);
  try {
    const result = await execute(executable, ['--list', '--repo-root=' + root], {cwd: root, timeout: 10000, maxBuffer: 4 * 1024 * 1024});
    const suites = result.stdout.trim().split(/\r?\n/).map(line => /^([^\t]+)\t(cpu|mixed|hardware)\t(available|unavailable)$/.exec(line))
      .filter(Boolean).map(match => ({name: match[1], scope: match[2], availability: match[3], execution: 'not-run-by-inventory'}));
    if (!suites.length) throw Error('Native --list returned no recognized suites');
    const sourceOnlySuites = registeredInSource.filter(row => !suites.some(suite => suite.name === row.name));
    if (sourceOnlySuites.length) unknowns.push({area: 'native-suite-catalog', reason: 'Source registrations are absent from this executable', suites: sourceOnlySuites.map(suite => suite.name)});
    return {source: 'live-executable', executable: repoPath(executable), binarySHA256: digest(await read(executable)),
      suites, registeredInSource, ctestCpuSuites, sourceOnlySuites,
      qualification: 'Available means compiled into this binary. Listed suites are not passing suites. Mixed suites retain unavailable Windows checks.'};
  } catch (error) {
    unknowns.push({area: 'native-suite-catalog', ...message(error)});
    if (!registeredInSource.length) throw Error('Native suite catalog unavailable from executable and source');
    return {source: 'source-registration-only', executable: repoPath(executable), availabilityUnknown: true,
      suites: registeredInSource.map(suite => ({...suite, availability: 'unknown', execution: 'not-run-by-inventory'})), registeredInSource, ctestCpuSuites};
  }
}

async function buildIdentity(executable, read) {
  for (const directory of [dirname(executable), dirname(dirname(executable))]) {
    const path = resolve(directory, 'build-receipt.json');
    let receipt;
    try {receipt = JSON.parse(await read(path, 'utf8'));} catch (error) {if (error.code === 'ENOENT') continue; return {available: false, path: repoPath(path), ...message(error)};}
    const entry = Object.values(receipt.binaries || {}).find(binary => binary.path && resolve(binary.path) === resolve(executable));
    if (!entry) continue;
    const changedSources = [], unavailableSources = [];
    for (const [source, expected] of Object.entries(receipt.sources || {})) {
      try {if (digest(await read(source)) !== expected) changedSources.push(source);}
      catch {unavailableSources.push(source);}
    }
    const binaryMatches = digest(await read(executable)) === entry.sha256;
    const sourcesMatchCurrent = Object.keys(receipt.sources || {}).length > 0 && !changedSources.length && !unavailableSources.length;
    return {available: true, path: repoPath(path), status: receipt.status, binaryMatches, sourcesMatchCurrent,
      changedSources, unavailableSources, matchesCurrentBuild: receipt.status === 'PASS' && binaryMatches && sourcesMatchCurrent,
      qualification: 'Verified build input/binary identity only; it is not test acceptance'};
  }
  return {available: false, reason: 'No matching build receipt; binary-to-source relationship is unknown'};
}

export async function buildCoverageInventory({binary, nativeTests, nativeReport, webReport, desktopReport} = {}) {
  binary = resolve(root, binary || process.env.FRAME_NATIVE_CORE_BRIDGE || 'native/build/cpu/frame_core_bridge' + (process.platform === 'win32' ? '.exe' : ''));
  nativeTests = resolve(root, nativeTests || process.env.FRAME_NATIVE_TESTS || 'native/build/cpu/frame_core_tests' + (process.platform === 'win32' ? '.exe' : ''));
  const inputHashes = {}, cache = new Map(), unknowns = [];
  const read = async (path, encoding) => {
    const absolute = resolve(root, path);
    if (!cache.has(absolute)) cache.set(absolute, await readFile(absolute));
    const value = cache.get(absolute); inputHashes[repoPath(absolute)] = digest(value);
    return encoding ? value.toString(encoding) : value;
  };
  const report = {schemaVersion: 1, auditStatus: 'UNAVAILABLE', started: new Date().toISOString(), unknowns,
    applicationCoverageComplete: null, qualification: 'Discovery and evidence inventory only; no claim of exhaustive behavior, branch, GPU, UI or input-combination coverage.'};
  try {
    const git = await execute('git', ['ls-files', '-co', '--exclude-standard', '-z'], {cwd: root, maxBuffer: 8 * 1024 * 1024});
    const files = unique(git.stdout.split('\0').filter(Boolean));
    const nativeEvidence = await chooseEvidence(nativeReport, ['tests/results/native-shared.json', 'tests/results/native-shared-coverage.json', 'tests/results/native-shared-final.json'], read, unknowns, 'native-cpp-commandbus');
    const webEvidence = await chooseEvidence(webReport, ['tests/results/web-shared.json', 'tests/results/web-shared-environment.json'], read, unknowns, 'web-js-frameAI');
    const desktopEvidence = await chooseEvidence(desktopReport, ['tests/results/native-desktop-shared.json', 'tests/results/native-desktop-environment.json'], read, unknowns, 'native-windows-desktop');
    report.executionEvidence = {selection: 'Newest unfiltered matching receipt among named candidates; use --native-report / --web-report / --desktop-report to select explicitly. Receipts are not unioned across source versions.',
      native: await evidenceIdentity(nativeEvidence, read), web: await evidenceIdentity(webEvidence, read), desktop: await evidenceIdentity(desktopEvidence, read)};
    let api, registry;
    try {
      const before = digest(await read(binary));
      api = await connectNativeBridge({executable: binary, repoRoot: root, timeoutMs: 10000});
      registry = api.listTools();
      if (!registry.length || registry.some(tool => typeof tool.name !== 'string')) throw Error('Malformed native tool discovery');
      report.nativeRegistry = {source: 'live-listTools', binary: repoPath(binary), binarySHA256: before,
        schemasAvailable: true, toolCount: registry.length};
    } catch (error) {
      unknowns.push({area: 'native-command-registry', ...message(error)});
      if (!nativeEvidence?.report.shared?.discoveredCommands?.length) throw Error('Native command discovery and saved registry are unavailable');
      registry = nativeEvidence.report.shared.discoveredCommands.map(name => ({name}));
      report.nativeRegistry = {source: 'saved-execution-receipt', path: nativeEvidence.path, schemasAvailable: false,
        toolCount: registry.length, qualification: 'Names only; current binary registration and parameter schemas are unknown'};
    } finally {if (api) report.nativeDiscoveryCleanup = await api.close();}
    if (report.nativeDiscoveryCleanup && (report.nativeDiscoveryCleanup.code !== 0 || report.nativeDiscoveryCleanup.protocolError)) throw Error('Native discovery process did not close successfully');
    report.nativeCommands = classifyCommandEvidence(registry, nativeEvidence?.report.shared);
    if (desktopEvidence?.report.shared) report.desktopCommands = classifyCommandEvidence(desktopEvidence.report.shared.discoveredCommands.map(name => ({name})), desktopEvidence.report.shared);
    const recorded = new Set(nativeEvidence?.report.shared?.discoveredCommands || []), current = new Set(registry.map(tool => tool.name));
    report.nativeRegistry.recordedOnlyNames = [...recorded].filter(name => !current.has(name)).sort();
    report.nativeRegistry.currentOnlyNames = [...current].filter(name => !recorded.has(name)).sort();
    report.javascript = await collectModuleGraph(files, read, unknowns);
    report.nativeSuites = await nativeCatalog(nativeTests, read, unknowns);
    report.nativeBuilds = {bridge: await buildIdentity(binary, read), suites: await buildIdentity(nativeTests, read)};
    report.auditStatus = 'COMPLETE';
  } catch (error) {report.error = message(error);}
  for (const path of ['tests/coverage-inventory.mjs', 'tests/native-bridge.mjs', 'tests/shared-contract-report.mjs', 'native/src/editor/frame_ai_bridge.cpp', 'native/src/editor/frame_ai_tools.cpp']) {
    try {await read(path);} catch (error) {unknowns.push({area: 'audit-source-identity', path, ...message(error)});}
  }
  const changedDuringAudit = [];
  for (const [path, expected] of Object.entries(inputHashes)) {
    try {const actual = digest(await readFile(resolve(root, path))); if (actual !== expected) changedDuringAudit.push(path);}
    catch {changedDuringAudit.push(path);}
  }
  if (changedDuringAudit.length) {report.auditStatus = 'UNAVAILABLE'; report.error = {message: 'Inventory input changed during audit', paths: changedDuringAudit};}
  const commit = await execute('git', ['rev-parse', 'HEAD'], {cwd: root}).then(result => result.stdout.trim()).catch(() => null);
  report.sources = {commit, files: inputHashes, treeSHA256: digest(JSON.stringify(Object.fromEntries(Object.entries(inputHashes).sort()))), changedDuringAudit};
  report.finished = new Date().toISOString();
  return report;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const option = name => process.argv.find(arg => arg.startsWith('--' + name + '='))?.slice(name.length + 3);
  const report = await buildCoverageInventory({binary: option('binary'), nativeTests: option('native-tests'), nativeReport: option('native-report'), webReport: option('web-report'), desktopReport: option('desktop-report')});
  const destination = resolve(root, option('report') || 'tests/results/coverage-inventory.json');
  await mkdir(dirname(destination), {recursive: true}); await writeFile(destination, JSON.stringify(report, null, 2) + '\n');
  console.log(JSON.stringify({auditStatus: report.auditStatus, report: repoPath(destination),
    nativeCommands: report.nativeCommands && {registered: report.nativeCommands.registeredCount,
      withPassingBehavior: report.nativeCommands.passingBehavior.length, rejectionOnly: report.nativeCommands.rejectionOnly.length,
      withoutPassingCase: report.nativeCommands.attemptedWithoutPassingCase.length, notObserved: report.nativeCommands.notObserved.length,
      missingInvokedAPIs: report.nativeCommands.missingInvokedAPIs},
    javascriptModules: report.javascript?.modules.length,
    reachableModules: report.javascript && Object.fromEntries(Object.entries(report.javascript.entrypoints).map(([name, value]) => [name, value.reachableTestModules.length])),
    nativeSuites: report.nativeSuites?.suites.length, evidenceCurrent: report.executionEvidence?.native.sourcesMatchCurrent,
    unresolvedImportExpressionsOrTargets: report.javascript?.unresolvedImports.length,
    nativeBuildSourceIdentity: report.nativeBuilds && Object.fromEntries(Object.entries(report.nativeBuilds).map(([name, value]) => [name, value.available ? value.matchesCurrentBuild : 'unknown'])),
    unknowns: report.unknowns.length, error: report.error, qualification: report.qualification}, null, 2));
  process.exitCode = report.auditStatus === 'COMPLETE' ? 0 : 2;
}
