import {spawn} from 'node:child_process';
import {createWriteStream} from 'node:fs';
import {mkdir} from 'node:fs/promises';
import {dirname} from 'node:path';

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
      if (quoted) {if (escaped) escaped = false; else if (ch === '\\') escaped = true; else if (ch === '"') quoted = false; continue;}
      if (ch === '"') quoted = true;
      else if (ch === '{') depth++;
      else if (ch === '}' && --depth === 0) {end = i + 1; break;}
    }
    let parsed = false;
    if (end >= 0) {
      try {const value = JSON.parse(output.slice(start, end)); if (typeof value.pass === 'boolean' || value.status || value.skipped) reports.push(value); parsed = true;} catch {}
    }
    // A diagnostic line beginning with an unmatched '{' must not hide a later
    // real JSON report. Valid root objects still consume their nested controls.
    if (parsed) at = end;
    else {const next = output.indexOf('\n', start); if (next < 0) break; at = next + 1;}
  }
  return reports;
}

export function classifyProcess({code, signal, error, stdout = '', stderr = ''}) {
  const reports = rootReports(stdout);
  const rows = reports.flatMap(report => [report, ...['checks','stages','results'].flatMap(key => Array.isArray(report[key]) ? report[key] : [])]).filter(row => row && typeof row === 'object');
  const unavailable = row => row.status === 'blocked' || row.status === 'BLOCKED' || row.skipped || row.blocked;
  const blocked = code === 77 || rows.some(unavailable);
  const failed = rows.some(row => (row.pass === false || ['FAIL','failed'].includes(row.status)) && !unavailable(row));
  // A later PASS cannot hide a prior failed report. Crashes/timeouts override all reports.
  const unexpectedExit = code !== 0 && code !== 77 && !(code === 2 && blocked);
  const status = error || signal || failed || unexpectedExit ? 'failed' : blocked ? 'blocked' : 'passed';
  const messages = reports.filter(r => r.pass === false || unavailable(r) || ['FAIL','failed'].includes(r.status)).flatMap(r => [typeof r.error === 'string' ? r.error : r.error?.message,
    typeof r.blocked === 'string' ? r.blocked : null,
    Number.isInteger(r.failed) && r.failed > 0 ? `${r.failed} failed cases${r.report ? '; report: ' + r.report : ''}` : null,
    r.legacy === 'FAIL' ? `Original API suite failed${r.report ? '; report: ' + r.report : ''}` : null,
    ...(Array.isArray(r.checks) ? r.checks : []).filter(c => c.pass === false).map(c => c.name),
    ...(Array.isArray(r.failures) ? r.failures : []).map(c => c.name || c.error || String(c))]).filter(Boolean);
  const nativeSummary = reports.findLast(r => Number.isInteger(r.suites) && Number.isInteger(r.assertions) && r.scope);
  return {status, pass: status === 'passed', exitCode: code, signal, reports: reports.length,
    ...(nativeSummary ? {nativeScope: nativeSummary} : {}),
    reportedChecks: nativeSummary ? nativeSummary.assertions : reports.reduce((sum, r) => sum + (Array.isArray(r.checks) ? r.checks.length : Number.isInteger(r.checks) ? r.checks : Number.isInteger(r.assertions) ? r.assertions : 0), 0),
    ...(status !== 'passed' ? {error: error || messages.join('; ') || stderr.trim().slice(-4000) || `Process exited with ${code}${signal ? '/' + signal : ''}`} : {})};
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
  await new Promise(resolve => {
    const child = spawn(command, args, {cwd, env, windowsHide: true, detached: process.platform !== 'win32', stdio: ['ignore', 'pipe', 'pipe']});
    let completed = false;
    const terminateTree = kind => {
      if (!child.pid) return;
      if (process.platform === 'win32') {
        const killer = spawn('taskkill', ['/PID', String(child.pid), '/T', '/F'], {windowsHide: true, stdio: 'ignore'});
        killer.on('error', () => child.kill(kind));
      } else {
        try {process.kill(-child.pid, kind);} catch {child.kill(kind);}
      }
    };
    const finish = () => {
      if (completed) return;
      // The direct child may exit on SIGTERM while a detached-stdio grandchild
      // ignores it. Finish the owned group before cancelling the escalation.
      if (error) terminateTree('SIGKILL');
      completed = true; clearTimeout(timer); clearTimeout(forceTimer); clearTimeout(closeTimer); clearInterval(pulse); resolve();
    };
    const stop = message => {
      if (error) return;
      error = message; terminateTree('SIGTERM');
      forceTimer = setTimeout(() => terminateTree('SIGKILL'), killGraceMs);
      // Even a broken grandchild holding inherited pipes cannot hang the runner.
      closeTimer = setTimeout(() => {child.stdout.destroy(); child.stderr.destroy(); finish();}, killGraceMs + 1000);
    };
    const timer = setTimeout(() => stop('Process watchdog exceeded ' + timeoutMs + ' ms'), timeoutMs);
    const pulse = setInterval(() => heartbeat?.(performance.now() - started), 15000);
    const append = (kind, data) => {
      sink.write(data);
      if (stdout.length + stderr.length + data.length > 32 * 1024 * 1024) {stop('Process output exceeded the 32 MiB diagnostic limit'); return;}
      if (kind === 'stdout') stdout += data.toString(); else stderr += data.toString();
    };
    child.stdout.on('data', data => append('stdout', data));
    child.stderr.on('data', data => append('stderr', data));
    child.on('error', failure => {error = failure.message;});
    child.on('close', (status, reason) => {code = status; signal = reason; finish();});
  });
  await new Promise(resolve => sink.end(resolve));
  return {...classifyProcess({code, signal, error, stdout, stderr}), elapsedMs: performance.now() - started, log};
}
