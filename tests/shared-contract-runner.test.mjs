// Protocol/reporting controls only. The literal envelopes below are unit-test
// inputs, never native application observations or behavioral coverage evidence.
import test from 'node:test';
import assert from 'node:assert/strict';
import {mkdtemp, readFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {spawnSync} from 'node:child_process';
import {decodeNativeEnvelope, parseNativeProtocolLine, connectNativeBridge} from './native-bridge.mjs';
import {webFailureStatus, nativeFailureStatus, repoRoot} from './shared-contract-report.mjs';
import {classifyCommandEvidence, scanModuleLinks} from './coverage-inventory.mjs';

test('Only identified missing browser or hardware environments become BLOCKED', () => {
  assert.equal(webFailureStatus(Error("browserType.launch: Executable doesn't exist at /absent/chromium")), 'BLOCKED');
  assert.equal(webFailureStatus(Object.assign(Error('Hardware adapter unavailable'), {code: 'HARDWARE_UNAVAILABLE'})), 'BLOCKED');
  for (const error of [Error('The active renderer does not expose its adapter identity'), Error('frameAI is not defined'),
    Object.assign(Error('Missing application source'), {code: 'ENOENT'}), Error('Cannot find module'), Error('WebGPU initialization timed out')]) {
    assert.equal(webFailureStatus(error), 'FAIL');
  }
  assert.equal(webFailureStatus(Object.assign(Error('Hardware disappeared'), {code: 'HARDWARE_UNAVAILABLE'}), {suiteStarted: true}), 'FAIL');
});

test('Native missing binary is distinct from broken source reads or handshake', () => {
  const missing = Object.assign(Error('ENOENT'), {code: 'ENOENT'});
  assert.equal(nativeFailureStatus(missing, {phase: 'binary-check'}), 'BLOCKED');
  for (const phase of ['source-identity', 'bridge-startup', 'suite']) assert.equal(nativeFailureStatus(missing, {phase}), 'FAIL');
  assert.equal(nativeFailureStatus(Error('Malformed listTools'), {phase: 'bridge-startup'}), 'FAIL');
  assert.equal(nativeFailureStatus(Object.assign(Error('Permission denied'), {code: 'EACCES'}), {phase: 'binary-check'}), 'FAIL');
});

test('Wire decoding preserves actual response shape without fabricated web fields', () => {
  const value = {ok: true, message: '{"vertices":4,"triangles":4,"material":"native-uid"}'};
  const decoded = decodeNativeEnvelope('protocol.control', value);
  assert.deepEqual(decoded, {vertices: 4, triangles: 4, material: 'native-uid'});
  assert.equal(Object.hasOwn(decoded, 'hash'), false);
  assert.equal(Object.hasOwn(decoded, 'uid'), false);
  assert.equal(Object.hasOwn(decoded, 'positionsSHA256'), false);
  assert.deepEqual(decodeNativeEnvelope('protocol.control', {ok: true, message: 'Created', entity: 7, guid: 'raw-guid'}),
    {message: 'Created', entity: 7, guid: 'raw-guid'});
});

test('Rejected commands and malformed JSON payloads cannot decode as success', () => {
  const rejected = {ok: false, message: 'Actual native rejection', error: 'specific-code'};
  assert.throws(() => decodeNativeEnvelope('protocol.control', rejected), error => error.code === 'NATIVE_COMMAND_ERROR' && error.envelope === rejected);
  assert.throws(() => decodeNativeEnvelope('protocol.control', {ok: true, message: '{"broken":'}), /malformed JSON data/);
  assert.throws(() => decodeNativeEnvelope('protocol.control', {ok: true, message: '[1,'}), /malformed JSON data/);
});

test('Desktop diagnostics do not consume protocol responses or hide malformed JSON', () => {
  const diagnostic = '[DX12] Adapter: Actual logger control (8.0 GB VRAM)';
  assert.deepEqual(parseNativeProtocolLine(diagnostic, {mode: 'desktop'}), {kind: 'diagnostic', line: diagnostic});
  assert.throws(() => parseNativeProtocolLine(diagnostic), /invalid JSON/);
  assert.deepEqual(parseNativeProtocolLine('{"ok":true,"message":"bye"}', {mode: 'desktop'}),
    {kind: 'response', envelope: {ok: true, message: 'bye'}});
  for (const line of ['{"ok":', '[not-json]', '[UnknownLogger] text', 'random text', '{}', 'null', '[]', '{"ok":"true"}']) {
    assert.throws(() => parseNativeProtocolLine(line, {mode: 'desktop'}), /invalid JSON|Invalid native protocol envelope/);
  }
});

test('A nonexistent transport executable rejects instead of leaving a live ready promise', async () => {
  const directory = await mkdtemp(join(tmpdir(), 'frame-transport-control-'));
  try {
    await assert.rejects(connectNativeBridge({executable: join(directory, 'missing-executable'), repoRoot, timeoutMs: 200}),
      error => error.code === 'ENOENT');
  } finally {await rm(directory, {recursive: true, force: true});}
});

test('Standalone native runner writes an honest BLOCKED receipt for missing binary', async () => {
  const directory = await mkdtemp(join(tmpdir(), 'frame-report-control-'));
  try {
    const reportPath = join(directory, 'missing-native.json');
    const child = spawnSync(process.execPath, ['tests/native-shared.mjs', '--binary=' + join(directory, 'absent'), '--report=' + reportPath],
      {cwd: repoRoot, encoding: 'utf8', timeout: 5000});
    assert.equal(child.error, undefined); assert.equal(child.signal, null); assert.equal(child.status, 2);
    const report = JSON.parse(await readFile(reportPath, 'utf8'));
    assert.equal(report.status, 'BLOCKED'); assert.equal(report.failurePhase, 'binary-check');
    assert.equal(report.shared, undefined); assert.equal(report.error.code, 'ENOENT');
  } finally {await rm(directory, {recursive: true, force: true});}
});

test('Inventory never turns registration, setup, rejection or failed cases into positive behavior', () => {
  const registry = ['positive', 'rejectOnly', 'failed', 'setupOnly', 'unseen'].map(name => ({name}));
  const result = (id, name, intent, status = 'PASS', caseIntent = 'behavior') => ({id, status, intent: caseIntent,
    checks: [{pass: status === 'PASS'}], tools: [name], timings: [{name, intent}]});
  const shared = {commandEvidence: {setupOnly: {successCalls: 200, rejectedCalls: 0}, rejectOnly: {successCalls: 0, rejectedCalls: 1}},
    results: [result('positive-case', 'positive', 'behavior'), result('schema-case', 'rejectOnly', 'rejection', 'PASS', 'rejection'),
      result('failed-case', 'failed', 'behavior', 'FAIL'), result('setup-case', 'setupOnly', 'setup'),
      result('missing-case', 'missing-api', 'behavior', 'FAIL')]};
  const inventory = classifyCommandEvidence(registry, shared);
  assert.deepEqual(inventory.passingBehavior, ['positive']);
  assert.deepEqual(inventory.rejectionOnly, ['rejectOnly']);
  assert.deepEqual(inventory.notObserved, ['unseen']);
  assert.deepEqual(inventory.missingInvokedAPIs, ['missing-api']);
  assert(inventory.commands.find(row => row.name === 'positive').missingPerCallOutcome);
  assert.equal(classifyCommandEvidence(registry).commands.every(row => row.classification === 'unknown'), true);
});

test('Inventory names computed imports rather than claiming to resolve them', () => {
  const source = "import {x} from './actual.mjs';\nawait import('/tests/browser.mjs');\nawait import(stage.module);\nawait import(`./${name}.mjs`);";
  const parsed = scanModuleLinks(source);
  assert.deepEqual(parsed.links.map(link => link.specifier), ['./actual.mjs', '/tests/browser.mjs']);
  assert.equal(parsed.unresolvedDynamicImports.length, 2);
  const examples = scanModuleLinks("const example = \"import('./not-a-dependency.mjs')\"; // import('./comment.mjs')\nimport './real.mjs';");
  assert.deepEqual(examples.links.map(link => link.specifier), ['./real.mjs']);
  assert.equal(examples.unresolvedDynamicImports.length, 0);
});
