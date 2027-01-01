import assert from 'node:assert/strict';
import {spawn, spawnSync} from 'node:child_process';
import {createWriteStream} from 'node:fs';
import {readFile, readdir, mkdir, writeFile, mkdtemp, rm} from 'node:fs/promises';
import {createInterface} from 'node:readline';
import {createHash} from 'node:crypto';
import {tmpdir} from 'node:os';
import {resolve, relative, join, dirname, sep} from 'node:path';
import {fileURLToPath} from 'node:url';
import {setTimeout as delay} from 'node:timers/promises';
import {isMainModule, printSuiteResult} from './test-policy.mjs';

const digest = bytes => createHash('sha256').update(bytes).digest('hex');

export const repoRoot = resolve(fileURLToPath(new URL('../', import.meta.url)));
export const option = (name, fallback) => process.argv.find(a => a.startsWith('--' + name + '='))?.slice(name.length + 3) ?? fallback;
export const errorInfo = error => ({message: error?.message || String(error), code: error?.code, stack: error?.stack});

export function webFailureStatus(error, {suiteStarted = false} = {}) {
  if (suiteStarted) return 'FAIL';
  const missingBrowser = /^(?:browserType\.launch: )?Executable doesn't exist at [^\r\n]+/.test(error?.message || '');
  return error?.code === 'HARDWARE_UNAVAILABLE' || missingBrowser ? 'BLOCKED' : 'FAIL';
}

export function nativeFailureStatus(error, {phase} = {}) {
  return phase === 'binary-check' && error?.code === 'ENOENT' || phase === 'environment-check' && error?.code === 'HARDWARE_UNAVAILABLE' ? 'BLOCKED' : 'FAIL';
}

async function sourceFiles(directory) {
  const entries = await readdir(directory, {withFileTypes: true}), out = [];
  for (const entry of entries) {
    const path = resolve(directory, entry.name);
    if (entry.isDirectory()) out.push(...await sourceFiles(path));
    else if (/\.(cpp|hpp|h)$/.test(entry.name)) out.push(path);
  }
  return out.sort();
}

export async function sourceIdentity({native = false, executable} = {}) {
  const files = ['index.html', 'tests/shared-contract-suite.mjs', 'tests/native-test-harness.mjs', 'tests/native-shared.mjs', 'tests/web-shared.mjs', 'tests/suite.js', 'tests/features-suite.js', 'tests/view-suite.js'];
  if (native) files.push('native/tests/frame_core_bridge.cpp',
    ...(await sourceFiles(resolve(repoRoot, 'native/src'))).map(p => relative(repoRoot, p)),
    ...(await sourceFiles(resolve(repoRoot, 'native/shaders/shared'))).map(p => relative(repoRoot, p)));
  else files.push('tools/browser.mjs');
  if (executable) files.push(resolve(executable));
  const result = {};
  for (const path of files) result[path] = digest(await readFile(resolve(repoRoot, path)));
  return result;
}

export async function saveReport(report, defaultName) {
  const destination = resolve(repoRoot, option('report', 'tests/results/' + defaultName));
  await mkdir(resolve(destination, '..'), {recursive: true});
  await writeFile(destination, JSON.stringify(report, null, 2) + '\n');
  if (process.argv.includes('--json') || process.argv.includes('--verbose') || report.status !== 'PASS') {
    console.log(JSON.stringify({report: relative(repoRoot, destination), status: report.status, passed: report.shared?.passed, failed: report.shared?.failed, assertions: report.shared?.assertions, legacy: report.legacy?.status, blocked: report.error?.message}, null, 2));
  } else {
    const n = (report.shared?.assertions || 0) + (report.legacy?.assertions || 0) || 1;
    const ms = report.started && report.finished ? Date.parse(report.finished) - Date.parse(report.started) : 0;
    console.log(`PASS ${defaultName.replace(/\.json$/, '')} (${n} checks, ${Math.max(0, ms)} ms)`);
  }
}

export function decodeNativeEnvelope(tool, envelope) {
  // Dispatch reports completed even when an item fails. Rejection before
  // dispatch carries an empty results array without a command receipt.
  if (tool === 'api.batch' && Array.isArray(envelope.results) && Number.isInteger(envelope.completed)) return envelope;
  if (!envelope.ok) {
    const error = Error(envelope.message || `Native command failed: ${tool}`);
    error.code = envelope.code || 'NATIVE_COMMAND_ERROR'; error.envelope = envelope; throw error;
  }
  if (Object.hasOwn(envelope, 'result')) return envelope.result;
  if (typeof envelope.message === 'string' && /^[\[{]/.test(envelope.message.trim())) {
    try { return JSON.parse(envelope.message); }
    catch (error) { throw Error(`Native ${tool} returned malformed JSON data: ${envelope.message.slice(0, 400)}`, {cause: error}); }
  }
  return {message: envelope.message, ...(envelope.entity === undefined ? {} : {entity: envelope.entity}), ...(envelope.guid === undefined ? {} : {guid: envelope.guid})};
}

export function parseNativeProtocolLine(line, {mode = 'cpu-core'} = {}) {
  if (mode === 'desktop' && /^\[(?:FrameNative|DX12|Streamline|DXR|VisBuf|HASH|IO|Scene)\](?:\s|$)/.test(line)) return {kind: 'diagnostic', line};
  let envelope;
  try { envelope = JSON.parse(line); }
  catch (error) { throw Error('Native bridge emitted invalid JSON: ' + line.slice(0, 400), {cause: error}); }
  if (!envelope || Array.isArray(envelope) || typeof envelope !== 'object' || typeof envelope.ok !== 'boolean') throw Error('Invalid native protocol envelope: ' + line.slice(0, 400));
  return {kind: 'response', envelope};
}

export async function connectNativeBridge({executable, repoRoot: cwd = repoRoot, mode = 'cpu-core', timeoutMs = 65000, onStderr = () => {}, onDiagnostic = () => {}}) {
  if (!executable) throw Error('Provide --binary=<frame_core_bridge> or FRAME_NATIVE_CORE_BRIDGE');
  if (!['cpu-core', 'desktop'].includes(mode)) throw Error('Native bridge mode must be cpu-core or desktop');
  const child = spawn(resolve(executable), mode === 'desktop' ? ['--ai-pipe'] : ['--repo-root=' + resolve(cwd)], {
    cwd, stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true,
  });
  const waiting = [];
  let failure = null, closed = false, closePromise;
  const fail = error => {
    failure ??= error;
    for (const entry of waiting.splice(0)) { clearTimeout(entry.timer); entry.reject(error); }
  };
  const exited = new Promise(resolveExit => {
    child.once('error', error => { fail(error); resolveExit({error: error.message}); });
    child.once('exit', (code, signal) => {
      closed = true;
      if (waiting.length || code !== 0) fail(Error(`Native bridge exited: code=${code}, signal=${signal}`));
      resolveExit({code, signal});
    });
  });
  child.stderr.setEncoding('utf8'); child.stderr.on('data', onStderr);
  const lines = createInterface({input: child.stdout, crlfDelay: Infinity});
  lines.on('line', line => {
    let parsed;
    try { parsed = parseNativeProtocolLine(line, {mode}); }
    catch (error) { fail(error); child.kill(); return; }
    if (parsed.kind === 'diagnostic') { onDiagnostic(parsed.line); return; }
    const entry = waiting.shift();
    if (!entry) { fail(Error('Unsolicited output on native JSON protocol')); child.kill(); return; }
    clearTimeout(entry.timer);
    entry.resolve(parsed.envelope);
  });
  await new Promise((ok, no) => { child.once('spawn', ok); child.once('error', no); });
  const request = (requestObject, requestTimeoutMs = timeoutMs) => new Promise((resolveResponse, reject) => {
    if (failure || closed) { reject(failure || Error('Native bridge is closed')); return; }
    let payload;
    try { payload = JSON.stringify(requestObject) + '\n'; } catch (error) { reject(error); return; }
    const entry = {resolve: resolveResponse, reject, timer: null};
    entry.timer = setTimeout(() => {
      fail(Error(`Native command timed out after ${requestTimeoutMs} ms: ${requestObject.tool || requestObject.op}`));
      child.kill();
    }, requestTimeoutMs);
    waiting.push(entry);
    child.stdin.write(payload, error => { if (error) { fail(error); child.kill(); } });
  });
  let wireTools;
  try {
    wireTools = await request({op: 'listTools'});
    if (!wireTools.ok || !Array.isArray(wireTools.tools)) throw Error('Native listTools failed: ' + JSON.stringify(wireTools));
  } catch (error) { child.kill(); await exited; lines.close(); throw error; }
  return {
    version: wireTools.version || '1.3.0', pid: child.pid,
    ready: Promise.resolve(),
    listTools: () => wireTools.tools,
    healthy: () => !failure && !closed,
    request,
    async call(tool, args = {}) {
      const envelope = await request({op: 'call', tool, args});
      return decodeNativeEnvelope(tool, envelope);
    },
    close() {
      closePromise ??= (async () => {
        let quitAcknowledged = false;
        if (!closed && mode === 'desktop' && !failure) {
          try { const response = await request({op: 'quit'}, 10000); if (!response.ok || response.message !== 'bye') throw Error('Desktop quit was not acknowledged'); quitAcknowledged = true; }
          catch (error) { fail(error); child.kill(); }
        }
        if (!closed) child.stdin.end();
        const timer = setTimeout(() => { if (!closed) child.kill(); }, mode === 'desktop' ? 10000 : 3000);
        try { return {...await exited, ...(failure ? {protocolError: failure.message} : {}), ...(mode === 'desktop' ? {quitAcknowledged} : {})}; }
        finally { clearTimeout(timer); lines.close(); }
      })();
      return closePromise;
    },
  };
}

export function parseNativeSuiteCatalog(listing, expectedCPU) {
  if (!expectedCPU.length || !listing.trim()) throw Error('The native suite catalog must not be empty');
  const rows = listing.trim().split(/\r?\n/).map(line => {
    const [name, kind, availability, extra] = line.split('\t');
    if (!/^[A-Za-z][A-Za-z0-9]+$/.test(name) || !['cpu', 'mixed', 'hardware'].includes(kind)
      || !['available', 'unavailable'].includes(availability) || extra !== undefined) throw Error('Malformed native suite entry: ' + line);
    return {name, kind, availability};
  });
  if (new Set(rows.map(row => row.name)).size !== rows.length) throw Error('Duplicate native suite catalog entry');
  for (const name of expectedCPU) {
    const row = rows.find(row => row.name === name);
    if (!row || row.kind === 'hardware' || row.availability !== 'available') throw Error('Expected CPU suite is unavailable: ' + name);
  }
  return rows;
}

export async function nativeBuildSources(root) {
  const paths = new Set(['native/CMakeLists.txt', 'native/tests/CMakeLists.txt', 'native/tests/build_cpu.py', 'index.html']);
  async function walk(directory) {
    for (const entry of await readdir(directory, {withFileTypes: true})) {
      if (entry.name === '.git') continue;
      const path = join(directory, entry.name);
      if (entry.isDirectory()) await walk(path);
      else if (entry.isFile() && (/\.(?:cpp|hpp|h|c|cmake|py)$/.test(entry.name) || entry.name === 'CMakeLists.txt')) paths.add(relative(root, path).split(sep).join('/'));
    }
  }
  for (const directory of ['native/src', 'native/tests', 'native/shaders/shared']) await walk(join(root, directory));
  return [...paths].sort();
}

export async function verifyNativeBuildReceipt({root, receiptPath, binaries}) {
  let bytes;
  try { bytes = await readFile(receiptPath); } catch (error) {
    if (error.code !== 'ENOENT') throw error;
    return {pass: false, status: 'blocked', error: 'A source-bound native build receipt is required; run python3 native/tests/build_cpu.py', receipt: receiptPath};
  }
  const receipt = JSON.parse(bytes);
  const problems = [];
  if (receipt.status !== 'PASS' || receipt.kind !== 'native-cpu-build' || !receipt.configuration?.cleanBuild) problems.push('Receipt does not describe a completed clean CPU build');
  const expectedSources = await nativeBuildSources(root);
  for (const path of expectedSources) {
    if (receipt.sources?.[path] !== digest(await readFile(join(root, path)))) problems.push('Changed or unbound source: ' + path);
  }
  for (const path of Object.keys(receipt.sources || {})) if (!expectedSources.includes(path)) problems.push('Removed or unexpected build input: ' + path);
  const verifiedBinaries = {};
  for (const [name, path] of Object.entries(binaries)) {
    const sha256 = digest(await readFile(path));
    verifiedBinaries[name] = {path, sha256};
    if (receipt.binaries?.[name]?.sha256 !== sha256 || resolve(receipt.binaries?.[name]?.path || '') !== resolve(path)) problems.push('Executable does not match the clean build receipt: ' + name);
  }
  return {
    pass: !problems.length, status: problems.length ? 'failed' : 'passed',
    ...(problems.length ? {error: problems.join('; ')} : {}), receipt: receiptPath, receiptSHA256: digest(bytes),
    sourceFiles: expectedSources.length, binaries: verifiedBinaries, configuration: receipt.configuration,
    qualification: 'Current sources and executable bytes match a completed clean build; test results are separate',
  };
}

export function rootReports(output) {
  output = output.replace(/^\[(?:SUITE_JSON|SUMMARY_JSON)\][ \t]+/gm, '');
  const reports = [];
  let at = 0;
  while (at < output.length) {
    const match = /^[ \t]*\{/m.exec(output.slice(at));
    if (!match) break;
    const start = at + match.index + match[0].lastIndexOf('{');
    let depth = 0, quoted = false, escaped = false, end = -1;
    for (let i = start; i < output.length; i++) {
      const ch = output[i];
      if (quoted) { if (escaped) escaped = false; else if (ch === '\\') escaped = true; else if (ch === '"') quoted = false; continue; }
      if (ch === '"') quoted = true;
      else if (ch === '{') depth++;
      else if (ch === '}' && --depth === 0) { end = i + 1; break; }
    }
    let parsed = false;
    if (end >= 0) {
      try { const value = JSON.parse(output.slice(start, end)); if (typeof value.pass === 'boolean' || value.status || value.skipped) reports.push(value); parsed = true; } catch {}
    }
    if (parsed) at = end;
    else { const next = output.indexOf('\n', start); if (next < 0) break; at = next + 1; }
  }
  return reports;
}

export function classifyProcess({code, signal, error, stdout = '', stderr = ''}) {
  const reports = rootReports(stdout);
  const rows = reports.flatMap(report => [report, ...['checks', 'stages', 'results'].flatMap(key => Array.isArray(report[key]) ? report[key] : [])]).filter(row => row && typeof row === 'object');
  const unavailable = row => row.status === 'blocked' || row.status === 'BLOCKED' || row.skipped || row.blocked;
  const blocked = code === 77 || rows.some(unavailable);
  const failed = rows.some(row => (row.pass === false || ['FAIL', 'failed'].includes(row.status)) && !unavailable(row));
  const unexpectedExit = code !== 0 && code !== 77 && !(code === 2 && blocked);
  const status = error || signal || failed || unexpectedExit ? 'failed' : blocked ? 'blocked' : 'passed';
  const messages = reports.filter(r => r.pass === false || unavailable(r) || ['FAIL', 'failed'].includes(r.status)).flatMap(r => [
    typeof r.error === 'string' ? r.error : r.error?.message,
    typeof r.blocked === 'string' ? r.blocked : null,
    Number.isInteger(r.failed) && r.failed > 0 ? `${r.failed} failed cases${r.report ? '; report: ' + r.report : ''}` : null,
    r.legacy === 'FAIL' ? `Original API suite failed${r.report ? '; report: ' + r.report : ''}` : null,
    ...(Array.isArray(r.checks) ? r.checks : []).filter(c => c.pass === false).map(c => c.name),
    ...(Array.isArray(r.failures) ? r.failures : []).map(c => c.name || c.error || String(c)),
  ]).filter(Boolean);
  const nativeSummary = reports.findLast(r => Number.isInteger(r.suites) && Number.isInteger(r.assertions) && r.scope);
  const quietChecks = [...stdout.matchAll(/^PASS\s+\S+\s+\((\d+)\s+checks?,/gm)].reduce((s, m) => s + Number(m[1]), 0);
  return {
    status, pass: status === 'passed', exitCode: code, signal, reports: reports.length,
    ...(nativeSummary ? {nativeScope: nativeSummary} : {}),
    reportedChecks: nativeSummary ? nativeSummary.assertions : reports.length
      ? reports.reduce((sum, r) => sum + (Array.isArray(r.checks) ? r.checks.length : Number.isInteger(r.checks) ? r.checks : Number.isInteger(r.assertions) ? r.assertions : 0), 0)
      : quietChecks,
    ...(status !== 'passed' ? {error: error || messages.join('; ') || stderr.trim().slice(-4000) || `Process exited with ${code}${signal ? '/' + signal : ''}`} : {}),
  };
}

export function qualifyStages(planned, selected, observed, prefixes) {
  const matches = row => prefixes.some(prefix => row.id.startsWith(prefix));
  const expected = planned.filter(matches), requested = selected.filter(matches), rows = observed.filter(matches);
  const omittedStageIds = expected.filter(row => !requested.some(selectedRow => selectedRow.id === row.id)).map(row => row.id);
  const executed = rows.filter(row => row.status !== 'blocked');
  const complete = expected.length > 0 && !omittedStageIds.length && executed.length === expected.length;
  const status = !rows.length ? 'not-run' : rows.some(row => row.status === 'failed') ? 'failed' : rows.some(row => row.status === 'blocked') ? 'blocked' : complete ? 'passed' : 'partial';
  return {status, expectedStages: expected.length, selectedStages: requested.length, recordedStages: rows.length, executedStages: executed.length, complete, omittedStageIds};
}

export async function runProcess({command, args = [], cwd, env = process.env, log, timeoutMs = 300000, heartbeat, killGraceMs = 2000}) {
  await mkdir(dirname(log), {recursive: true});
  const sink = createWriteStream(log), started = performance.now();
  let stdout = '', stderr = '', error, signal = null, code = null, forceTimer, closeTimer;
  await new Promise(resolveDone => {
    const child = spawn(command, args, {cwd, env, windowsHide: true, detached: process.platform !== 'win32', stdio: ['ignore', 'pipe', 'pipe']});
    let completed = false;
    const terminateTree = kind => {
      if (!child.pid) return;
      if (process.platform === 'win32') {
        const killer = spawn('taskkill', ['/PID', String(child.pid), '/T', '/F'], {windowsHide: true, stdio: 'ignore'});
        killer.on('error', () => child.kill(kind));
      } else {
        try { process.kill(-child.pid, kind); } catch { child.kill(kind); }
      }
    };
    const finish = () => {
      if (completed) return;
      if (error) terminateTree('SIGKILL');
      completed = true; clearTimeout(timer); clearTimeout(forceTimer); clearTimeout(closeTimer); clearInterval(pulse); resolveDone();
    };
    const stop = message => {
      if (error) return;
      error = message; terminateTree('SIGTERM');
      forceTimer = setTimeout(() => terminateTree('SIGKILL'), killGraceMs);
      closeTimer = setTimeout(() => { child.stdout.destroy(); child.stderr.destroy(); finish(); }, killGraceMs + 1000);
    };
    const timer = setTimeout(() => stop('Process watchdog exceeded ' + timeoutMs + ' ms'), timeoutMs);
    const pulse = setInterval(() => heartbeat?.(performance.now() - started), 15000);
    const append = (kind, data) => {
      sink.write(data);
      if (stdout.length + stderr.length + data.length > 32 * 1024 * 1024) { stop('Process output exceeded the 32 MiB diagnostic limit'); return; }
      if (kind === 'stdout') stdout += data.toString(); else stderr += data.toString();
    };
    child.stdout.on('data', data => append('stdout', data));
    child.stderr.on('data', data => append('stderr', data));
    child.on('error', failure => { error = failure.message; });
    child.on('close', (status, reason) => { code = status; signal = reason; finish(); });
  });
  await new Promise(r => sink.end(r));
  return {...classifyProcess({code, signal, error, stdout, stderr}), elapsedMs: performance.now() - started, log};
}

export async function nativeHarnessSelfChecks() {
  const {classifyCommandEvidence, scanModuleLinks} = await import('./coverage-inventory.mjs');
  const checks = [];
  const check = async (name, fn) => { await fn(); checks.push({name, pass: true}); };

  await check('Empty, truncated and duplicate suite catalogs cannot silently omit native tests', () => {
    for (const listing of ['', 'CoreMath\tcpu\tavailable', 'CoreMath\tcpu\tavailable\nCoreMath\tcpu\tavailable', 'CoreMath\tunknown\tavailable']) {
      assert.throws(() => parseNativeSuiteCatalog(listing, ['CoreMath', 'SurfaceCoverage']));
    }
    const rows = parseNativeSuiteCatalog('CoreMath\tcpu\tavailable\nSurfaceCoverage\tmixed\tavailable\nDx12Hardware500k\thardware\tunavailable', ['CoreMath', 'SurfaceCoverage']);
    assert.equal(rows.length, 3); assert.equal(rows[2].availability, 'unavailable');
  });

  await check('Build provenance rejects changed sources and swapped executables', async () => {
    const root = await mkdtemp(join(tmpdir(), 'frame-build-receipt-test-'));
    try {
      const sources = ['native/CMakeLists.txt', 'native/tests/CMakeLists.txt', 'native/tests/build_cpu.py', 'index.html', 'native/src/core/test.cpp', 'native/shaders/shared/frame_color.h', 'native/tests/check_runner.py', 'native/src/geometry/mesh.hpp'];
      const hashes = {};
      for (const path of sources) { await mkdir(join(root, path, '..'), {recursive: true}); await writeFile(join(root, path), path); hashes[path] = digest(path); }
      const executable = join(root, 'test-executable'), receiptPath = join(root, 'receipt.json');
      await writeFile(executable, 'receipt-only fixture; never executed');
      const receipt = {status: 'PASS', kind: 'native-cpu-build', configuration: {cleanBuild: true}, sources: hashes,
        binaries: {frame_core_tests: {path: executable, sha256: digest('receipt-only fixture; never executed')}}};
      await writeFile(receiptPath, JSON.stringify(receipt));
      const inspect = () => verifyNativeBuildReceipt({root, receiptPath, binaries: {frame_core_tests: executable}});
      assert.equal((await inspect()).pass, true);
      for (const file of ['index.html', 'native/shaders/shared/frame_color.h']) {
        await writeFile(join(root, file), 'changed source');
        assert.match((await inspect()).error, /Changed or unbound source/);
        await writeFile(join(root, file), file);
      }
      await writeFile(executable, 'different executable');
      assert.match((await inspect()).error, /Executable does not match/);
      await rm(receiptPath);
      assert.equal((await inspect()).status, 'blocked');
    } finally { await rm(root, {recursive: true, force: true}); }
  });

  await check('Missing hardware and skipped tests cannot become a green process result', () => {
    for (const result of [{status: 'blocked', pass: false}, {pass: true, skipped: 'GPU missing'}, {blocked: 'binary absent', status: 'blocked'}]) {
      const observed = classifyProcess({code: 0, stdout: JSON.stringify(result)});
      assert.equal(observed.status, 'blocked'); assert.equal(observed.pass, false);
    }
  });

  await check('Failure, crashes, timeouts and earlier failing reports remain failures', () => {
    for (const input of [{code: 1}, {code: 0, signal: 'SIGSEGV'}, {code: 0, error: 'timed out'},
      {code: 0, stdout: '{"pass":false}\n{"pass":true}'}, {code: 1, stdout: '{"pass":true}'}]) {
      assert.equal(classifyProcess(input).status, 'failed');
    }
  });

  await check('Nested negative controls, quoted braces and quiet PASS lines classify cleanly', () => {
    const stdout = 'diagnostic\n' + JSON.stringify({pass: true, checks: [{pass: true}], control: {pass: false, text: '{"x"}'}});
    assert.equal(rootReports(stdout).length, 1);
    assert.equal(classifyProcess({code: 0, stdout}).status, 'passed');
    assert.equal(classifyProcess({code: 0, stdout}).reportedChecks, 1);
    assert.equal(classifyProcess({code: 0, stdout: 'PASS sample-suite (42 checks, 12 ms)\n'}).reportedChecks, 42);
  });

  await check('Numeric check totals and failure summaries cannot crash the outer runner', () => {
    const result = classifyProcess({code: 1, stdout: JSON.stringify({pass: false, checks: 230, failures: [{name: 'empty CSG result'}]})});
    assert.equal(result.status, 'failed'); assert.equal(result.reportedChecks, 230);
    assert.match(result.error, /empty CSG result/);
    assert.equal(classifyProcess({code: 0, stdout: '{"pass":true,"checks":[{"pass":false}]}'}).status, 'failed');
    assert.match(classifyProcess({code: 1, stdout: '{"status":"FAIL","failed":104,"report":"native-shared.json"}', stderr: 'CPU scope diagnostic'}).error, /104 failed cases.*native-shared.json/);
  });

  await check('A selected passing subset cannot qualify an entire category', () => {
    const planned = ['web-cpu.one', 'web-cpu.two', 'native-cpu.one'].map(id => ({id}));
    const selected = [planned[0]], passed = [{id: planned[0].id, pass: true, status: 'passed'}];
    const partial = qualifyStages(planned, selected, passed, ['web-cpu.']);
    assert.equal(partial.status, 'partial'); assert.equal(partial.complete, false);
    assert.deepEqual(partial.omittedStageIds, ['web-cpu.two']);
    assert.equal(qualifyStages(planned, planned, [...passed, {id: 'web-cpu.two', pass: true, status: 'passed'}], ['web-cpu.']).status, 'passed');
    assert.equal(qualifyStages(planned, selected, [{...passed[0], pass: false, status: 'failed'}], ['web-cpu.']).status, 'failed');
    const blocked = qualifyStages(planned, planned, [{id: 'native-cpu.one', pass: false, status: 'blocked'}], ['native-cpu.']);
    assert.equal(blocked.complete, false); assert.equal(blocked.executedStages, 0); assert.equal(blocked.recordedStages, 1);
  });

  await check('Unmatched diagnostic braces and incomplete reports do not hide later failures', () => {
    for (const prefix of ['{diagnostic begins\n', '{not json}\n', '{\n  incomplete\n']) {
      assert.equal(classifyProcess({code: 0, stdout: prefix + '{"pass":false}\n'}).status, 'failed');
    }
  });

  await check('Unexpected exit beats a prior blocked report; nested omissions remain blocked', () => {
    assert.equal(classifyProcess({code: 1, stdout: '{"status":"blocked","pass":false}'}).status, 'failed');
    assert.equal(classifyProcess({code: 77, stdout: '[UNAVAILABLE] GPU'}).status, 'blocked');
    for (const row of [{pass: false, status: 'blocked'}, {skipped: true}]) {
      assert.equal(classifyProcess({code: 0, stdout: JSON.stringify({pass: true, checks: [row]})}).status, 'blocked');
    }
  });

  await check('Native scope receipts retain Windows exclusions without double-counting assertions', () => {
    const summary = {status: 'PASS', scope: 'cpu', suites: 1, assertions: 32, failures: 0, skippedHardware: ['WIC block']};
    const result = classifyProcess({code: 0, stdout: '[SUITE_JSON] {"status":"PASS","assertions":32}\n[SUMMARY_JSON] ' + JSON.stringify(summary)});
    assert.equal(result.status, 'passed'); assert.equal(result.reportedChecks, 32);
    assert.deepEqual(result.nativeScope.skippedHardware, ['WIC block']);
    assert.equal(classifyProcess({code: 0, stdout: '[SUMMARY_JSON] {"status":"FAIL","scope":"cpu","suites":1,"assertions":32}'}).status, 'failed');
    assert.equal(classifyProcess({code: 77, stdout: '[SUMMARY_JSON] {"status":"BLOCKED","blockedFixtures":["missing.hash"]}'}).status, 'blocked');
  });

  await check('Watchdog terminates the owned process tree and SIGTERM-resistant grandchild', async () => {
    const directory = await mkdtemp(join(tmpdir(), 'frame-test-watchdog-'));
    let pid;
    try {
      const program = `require('node:child_process').spawn(process.execPath,['-e','setInterval(()=>{},1000)'],{stdio:['ignore',1,2]});setInterval(()=>{},1000);`;
      const started = performance.now();
      const result = await runProcess({command: process.execPath, args: ['-e', program], cwd: directory, log: join(directory, 'owned.log'), timeoutMs: 200, killGraceMs: 100});
      assert.equal(result.status, 'failed'); assert.match(result.error, /watchdog/);
      assert(performance.now() - started < 5000);

      const marker = join(directory, 'grandchild.pid');
      const grandchild = `process.on('SIGTERM',()=>{});require('node:fs').writeFileSync(${JSON.stringify(marker)},String(process.pid));setInterval(()=>{},1000);`;
      const program2 = `require('node:child_process').spawn(process.execPath,['-e',${JSON.stringify(grandchild)}],{stdio:'ignore'});setInterval(()=>{},1000);`;
      const result2 = await runProcess({command: process.execPath, args: ['-e', program2], cwd: directory, log: join(directory, 'owned2.log'), timeoutMs: 900, killGraceMs: 100});
      assert.equal(result2.status, 'failed'); assert.match(result2.error, /watchdog/);
      pid = Number(await readFile(marker, 'utf8'));
      assert(Number.isInteger(pid) && pid > 0);
      const alive = async () => {
        try {
          process.kill(pid, 0);
          if (process.platform === 'linux' && /\) Z /.test(await readFile(`/proc/${pid}/stat`, 'utf8'))) return false;
          return true;
        } catch (e) { if (['ESRCH', 'ENOENT'].includes(e.code)) return false; throw e; }
      };
      for (let attempt = 0; attempt < 20 && await alive(); attempt++) await delay(50);
      assert.equal(await alive(), false);
    } finally {
      if (pid) { try { process.kill(pid, 'SIGKILL'); } catch {} }
      await rm(directory, {recursive: true, force: true});
    }
  });

  await check('Only identified missing browser or hardware environments become BLOCKED', () => {
    assert.equal(webFailureStatus(Error("browserType.launch: Executable doesn't exist at /absent/chromium")), 'BLOCKED');
    assert.equal(webFailureStatus(Object.assign(Error('Hardware adapter unavailable'), {code: 'HARDWARE_UNAVAILABLE'})), 'BLOCKED');
    for (const error of [Error('The active renderer does not expose its adapter identity'), Error('frameAI is not defined'),
      Object.assign(Error('Missing application source'), {code: 'ENOENT'}), Error('Cannot find module'), Error('WebGPU initialization timed out')]) {
      assert.equal(webFailureStatus(error), 'FAIL');
    }
    assert.equal(webFailureStatus(Object.assign(Error('Hardware disappeared'), {code: 'HARDWARE_UNAVAILABLE'}), {suiteStarted: true}), 'FAIL');
  });

  await check('Native missing binary is distinct from broken source reads or handshake', () => {
    const missing = Object.assign(Error('ENOENT'), {code: 'ENOENT'});
    assert.equal(nativeFailureStatus(missing, {phase: 'binary-check'}), 'BLOCKED');
    for (const phase of ['source-identity', 'bridge-startup', 'suite']) assert.equal(nativeFailureStatus(missing, {phase}), 'FAIL');
    assert.equal(nativeFailureStatus(Error('Malformed listTools'), {phase: 'bridge-startup'}), 'FAIL');
    assert.equal(nativeFailureStatus(Object.assign(Error('Permission denied'), {code: 'EACCES'}), {phase: 'binary-check'}), 'FAIL');
  });

  await check('Wire decoding preserves actual response shape and rejects malformed envelopes', () => {
    const value = {ok: true, message: '{"vertices":4,"triangles":4,"material":"native-uid"}'};
    const decoded = decodeNativeEnvelope('protocol.control', value);
    assert.deepEqual(decoded, {vertices: 4, triangles: 4, material: 'native-uid'});
    assert.equal(Object.hasOwn(decoded, 'hash'), false);
    assert.deepEqual(decodeNativeEnvelope('protocol.control', {ok: true, message: 'Created', entity: 7, guid: 'raw-guid'}),
      {message: 'Created', entity: 7, guid: 'raw-guid'});
    const invalid = {ok:false,code:'INVALID_ARGUMENT',message:'Missing commands',results:[]};
    assert.throws(()=>decodeNativeEnvelope('api.batch',invalid),e=>e.code===invalid.code&&e.envelope===invalid);
    const receipt = {ok:false,completed:0,results:[{index:0,ok:false}]};
    assert.equal(decodeNativeEnvelope('api.batch',receipt),receipt);
    const rejected = {ok: false, message: 'Actual native rejection', error: 'specific-code'};
    assert.throws(() => decodeNativeEnvelope('protocol.control', rejected), error => error.code === 'NATIVE_COMMAND_ERROR' && error.envelope === rejected);
    assert.throws(() => decodeNativeEnvelope('protocol.control', {ok: true, message: '{"broken":'}), /malformed JSON data/);
  });

  await check('Desktop diagnostics do not consume protocol responses or hide malformed JSON', () => {
    const diagnostic = '[DX12] Adapter: Actual logger control (8.0 GB VRAM)';
    assert.deepEqual(parseNativeProtocolLine(diagnostic, {mode: 'desktop'}), {kind: 'diagnostic', line: diagnostic});
    assert.throws(() => parseNativeProtocolLine(diagnostic), /invalid JSON/);
    assert.deepEqual(parseNativeProtocolLine('{"ok":true,"message":"bye"}', {mode: 'desktop'}), {kind: 'response', envelope: {ok: true, message: 'bye'}});
    for (const line of ['{"ok":', '[not-json]', '[UnknownLogger] text', 'random text', '{}', 'null', '[]', '{"ok":"true"}']) {
      assert.throws(() => parseNativeProtocolLine(line, {mode: 'desktop'}), /invalid JSON|Invalid native protocol envelope/);
    }
  });

  await check('Nonexistent transport executable rejects and standalone native runner writes BLOCKED receipt', async () => {
    const directory = await mkdtemp(join(tmpdir(), 'frame-report-control-'));
    try {
      await assert.rejects(connectNativeBridge({executable: join(directory, 'missing-executable'), repoRoot, timeoutMs: 200}), e => e.code === 'ENOENT');
      const reportPath = join(directory, 'missing-native.json');
      const child = spawnSync(process.execPath, ['tests/native-shared.mjs', '--binary=' + join(directory, 'absent'), '--report=' + reportPath],
        {cwd: repoRoot, encoding: 'utf8', timeout: 5000});
      assert.equal(child.error, undefined); assert.equal(child.signal, null); assert.equal(child.status, 2);
      const report = JSON.parse(await readFile(reportPath, 'utf8'));
      assert.equal(report.status, 'BLOCKED'); assert.equal(report.failurePhase, 'binary-check');
      assert.equal(report.shared, undefined); assert.equal(report.error.code, 'ENOENT');
    } finally { await rm(directory, {recursive: true, force: true}); }
  });

  await check('Inventory classifies command evidence and computed imports accurately', () => {
    const registry = ['positive', 'rejectOnly', 'failed', 'setupOnly', 'unseen'].map(name => ({name}));
    const result = (id, name, intent, status = 'PASS', caseIntent = 'behavior') => ({id, status, intent: caseIntent, checks: [{pass: status === 'PASS'}], tools: [name], timings: [{name, intent}]});
    const shared = {commandEvidence: {setupOnly: {successCalls: 200, rejectedCalls: 0}, rejectOnly: {successCalls: 0, rejectedCalls: 1}},
      results: [result('positive-case', 'positive', 'behavior'), result('schema-case', 'rejectOnly', 'rejection', 'PASS', 'rejection'),
        result('failed-case', 'failed', 'behavior', 'FAIL'), result('setup-case', 'setupOnly', 'setup'),
        result('missing-case', 'missing-api', 'behavior', 'FAIL')]};
    const inventory = classifyCommandEvidence(registry, shared);
    assert.deepEqual(inventory.passingBehavior, ['positive']);
    assert.deepEqual(inventory.rejectionOnly, ['rejectOnly']);
    assert.deepEqual(inventory.notObserved, ['unseen']);
    assert.deepEqual(inventory.missingInvokedAPIs, ['missing-api']);
    const source = ['import {x}' + " from './actual.mjs';", 'await im' + "port('/tests/browser.mjs');", 'await im' + 'port(stage.module);', 'await im' + 'port(`./${name}.mjs`);'].join('\n');
    const parsed = scanModuleLinks(source);
    assert.deepEqual(parsed.links.map(link => link.specifier), ['./actual.mjs', '/tests/browser.mjs']);
    assert.equal(parsed.unresolvedDynamicImports.length, 2);
  });

  return {pass: true, checks};
}

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(async () => {
    const started = performance.now();
    try {
      const report = await nativeHarnessSelfChecks();
      printSuiteResult('native-test-harness', report, performance.now() - started);
    } catch (error) {
      printSuiteResult('native-test-harness', {pass: false, error: error.stack || error.message}, performance.now() - started);
    }
  });
}
