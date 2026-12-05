import test from 'node:test';
import assert from 'node:assert/strict';
import {classifyProcess, rootReports, runProcess, qualifyStages} from './test-process.mjs';
import {mkdtemp, rm, readFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';

test('Missing hardware and skipped tests cannot become a green process result', () => {
  for (const result of [{status: 'blocked', pass: false}, {pass: true, skipped: 'GPU missing'}, {blocked: 'binary absent', status: 'blocked'}]) {
    const observed = classifyProcess({code: 0, stdout: JSON.stringify(result)});
    assert.equal(observed.status, 'blocked'); assert.equal(observed.pass, false);
  }
});
test('Failure, crashes, timeouts and earlier failing reports remain failures', () => {
  for (const input of [{code: 1}, {code: 0, signal: 'SIGSEGV'}, {code: 0, error: 'timed out'},
    {code: 0, stdout: '{"pass":false}\n{"pass":true}'}, {code: 1, stdout: '{"pass":true}'}]) {
    assert.equal(classifyProcess(input).status, 'failed');
  }
});
test('Nested negative controls and quoted braces are not root failures', () => {
  const stdout = 'diagnostic\n' + JSON.stringify({pass: true, checks: [{pass: true}], control: {pass: false, text: '{"x"}'}});
  assert.equal(rootReports(stdout).length, 1);
  assert.equal(classifyProcess({code: 0, stdout}).status, 'passed');
  assert.equal(classifyProcess({code: 0, stdout}).reportedChecks, 1);
});
test('Numeric check totals and failure summaries cannot crash the outer runner', () => {
  const result = classifyProcess({code: 1, stdout: JSON.stringify({pass: false, checks: 230, failures: [{name: 'empty CSG result'}]})});
  assert.equal(result.status, 'failed'); assert.equal(result.reportedChecks, 230);
  assert.match(result.error, /empty CSG result/);
  assert.equal(classifyProcess({code: 0, stdout: '{"pass":true,"checks":[{"pass":false}]}'}).status, 'failed');
  assert.match(classifyProcess({code: 1, stdout: '{"status":"FAIL","failed":104,"report":"native-shared.json"}', stderr: 'CPU scope diagnostic'}).error, /104 failed cases.*native-shared.json/);
});
test('A selected passing subset cannot qualify an entire category', () => {
  const planned = ['web-cpu.one','web-cpu.two','native-cpu.one'].map(id => ({id}));
  const selected = [planned[0]], passed = [{id: planned[0].id, pass: true, status: 'passed'}];
  const partial = qualifyStages(planned, selected, passed, ['web-cpu.']);
  assert.equal(partial.status, 'partial'); assert.equal(partial.complete, false);
  assert.deepEqual(partial.omittedStageIds, ['web-cpu.two']);
  assert.equal(qualifyStages(planned, planned, [...passed, {id: 'web-cpu.two', pass: true, status: 'passed'}], ['web-cpu.']).status, 'passed');
  assert.equal(qualifyStages(planned, selected, [{...passed[0], pass: false, status: 'failed'}], ['web-cpu.']).status, 'failed');
  const blocked = qualifyStages(planned, planned, [{id: 'native-cpu.one', pass: false, status: 'blocked'}], ['native-cpu.']);
  assert.equal(blocked.complete, false); assert.equal(blocked.executedStages, 0); assert.equal(blocked.recordedStages, 1);
});
test('Unmatched diagnostic braces and incomplete reports do not hide later failures', () => {
  for (const prefix of ['{diagnostic begins\n', '{not json}\n', '{\n  incomplete\n']) {
    assert.equal(classifyProcess({code: 0, stdout: prefix + '{"pass":false}\n'}).status, 'failed');
  }
});
test('Unexpected exit beats a prior blocked report; nested omissions remain blocked', () => {
  assert.equal(classifyProcess({code: 1, stdout: '{"status":"blocked","pass":false}'}).status, 'failed');
  assert.equal(classifyProcess({code: 77, stdout: '[UNAVAILABLE] GPU'}).status, 'blocked');
  for (const row of [{pass: false, status: 'blocked'}, {skipped: true}]) {
    assert.equal(classifyProcess({code: 0, stdout: JSON.stringify({pass: true, checks: [row]})}).status, 'blocked');
  }
});
test('Native scope receipts retain Windows exclusions without double-counting assertions', () => {
  const summary = {status: 'PASS', scope: 'cpu', suites: 1, assertions: 32, failures: 0, skippedHardware: ['WIC block']};
  const result = classifyProcess({code: 0, stdout: '[SUITE_JSON] {"status":"PASS","assertions":32}\n[SUMMARY_JSON] ' + JSON.stringify(summary)});
  assert.equal(result.status, 'passed'); assert.equal(result.reportedChecks, 32);
  assert.deepEqual(result.nativeScope.skippedHardware, ['WIC block']);
  assert.equal(classifyProcess({code: 0, stdout: '[SUMMARY_JSON] {"status":"FAIL","scope":"cpu","suites":1,"assertions":32}'}).status, 'failed');
  assert.equal(classifyProcess({code: 77, stdout: '[SUMMARY_JSON] {"status":"BLOCKED","blockedFixtures":["missing.hash"]}'}).status, 'blocked');
});
test('Watchdog terminates the owned process tree and resolves with inherited pipes', async () => {
  const directory = await mkdtemp(join(tmpdir(), 'frame-test-watchdog-'));
  try {
    const program = `require('node:child_process').spawn(process.execPath,['-e','setInterval(()=>{},1000)'],{stdio:['ignore',1,2]});setInterval(()=>{},1000);`;
    const started = performance.now();
    const result = await runProcess({command: process.execPath, args: ['-e', program], cwd: directory,
      log: join(directory, 'owned.log'), timeoutMs: 200, killGraceMs: 100});
    assert.equal(result.status, 'failed'); assert.match(result.error, /watchdog/);
    assert(performance.now() - started < 5000, 'Orphaned child output cannot hold the runner open');
  } finally {await rm(directory, {recursive: true, force: true});}
});
test('Watchdog kills a SIGTERM-resistant grandchild after its parent closes', async () => {
  const directory = await mkdtemp(join(tmpdir(), 'frame-test-watchdog-orphan-'));
  const marker = join(directory, 'grandchild.pid');
  let pid;
  try {
    const grandchild = `process.on('SIGTERM',()=>{});require('node:fs').writeFileSync(${JSON.stringify(marker)},String(process.pid));setInterval(()=>{},1000);`;
    const program = `require('node:child_process').spawn(process.execPath,['-e',${JSON.stringify(grandchild)}],{stdio:'ignore'});setInterval(()=>{},1000);`;
    const result = await runProcess({command: process.execPath, args: ['-e', program], cwd: directory,
      log: join(directory, 'owned.log'), timeoutMs: 900, killGraceMs: 100});
    assert.equal(result.status, 'failed'); assert.match(result.error, /watchdog/);
    pid = Number(await readFile(marker, 'utf8'));
    assert(Number.isInteger(pid) && pid > 0, 'The regression must actually start the resistant grandchild');
    const alive = async () => {
      try {
        process.kill(pid, 0);
        // A killed Linux process awaiting init reaping cannot execute or leak work.
        if (process.platform === 'linux' && /\) Z /.test(await readFile(`/proc/${pid}/stat`, 'utf8'))) return false;
        return true;
      } catch (error) {if (['ESRCH', 'ENOENT'].includes(error.code)) return false; throw error;}
    };
    for (let attempt = 0; attempt < 20 && await alive(); attempt++) await delay(50);
    assert.equal(await alive(), false, 'Early parent close must not cancel process-group escalation');
  } finally {
    if (pid) {try {process.kill(pid, 'SIGKILL');} catch {}}
    await rm(directory, {recursive: true, force: true});
  }
});
