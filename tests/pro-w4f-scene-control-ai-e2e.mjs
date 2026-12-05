#!/usr/bin/env node
/**
 * Application E2E contracts against the real C++ FrameAiBridge / CommandBus.
 *
 * node tests/pro-w4f-scene-control-ai-e2e.mjs [--binary=/path/frame_core_bridge]
 *   [--case=substring] [--json=/outside/repo/results.json] [--timeout-ms=65000]
 *   [--list] [--help]
 *
 * FRAME_NATIVE_CORE_BRIDGE is supported. Otherwise common native/build and
 * build directories, then PATH, are searched for frame_core_bridge[.exe].
 * No npm packages, browser, GPU, source patches, mocks, or generated fixtures.
 *
 * Acceptance deliberately includes the requested STRONG batch rollback. The
 * current AGENTS.md documents non-atomic batches; runtime rollback failures are
 * requirement gaps, not evidence that the existing documented contract changed.
 * Failures are never xfail/skip/pass. Exit: 0 pass, 1 contract failure, 2 setup.
 * Doc's documented local history is tested with doc.undo/redo, not scene Undo.
 */
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {access, readFile, readdir, stat, writeFile, mkdir} from 'node:fs/promises';
import {constants} from 'node:fs';
import {delimiter, dirname, isAbsolute, join, relative, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {execFileSync, spawn} from 'node:child_process';
import {performance} from 'node:perf_hooks';
import {setTimeout as delay} from 'node:timers/promises';
import {gunzipSync} from 'node:zlib';
import {decodeNativeEnvelope, parseNativeProtocolLine} from './native-bridge.mjs';
import {H} from './hash-codec-fixture.mjs';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const TEST_PATH = fileURLToPath(import.meta.url);
const cases = [];
const options = {filters: [], timeoutMs: 65000};
for (const arg of process.argv.slice(2)) {
  if (arg === '--list') options.list = true;
  else if (arg === '--help' || arg === '-h') options.help = true;
  else if (arg.startsWith('--binary=')) options.binary = arg.slice(9);
  else if (arg.startsWith('--case=')) options.filters.push(arg.slice(7));
  else if (arg.startsWith('--json=')) options.json = arg.slice(7);
  else if (arg.startsWith('--timeout-ms=')) options.timeoutMs = Number(arg.slice(13));
  else { console.error('Unknown option: ' + arg); process.exit(2); }
}
if (!Number.isSafeInteger(options.timeoutMs) || options.timeoutMs < 1000) {
  console.error('--timeout-ms must be an integer >= 1000'); process.exit(2);
}

class ContractFailure extends Error {
  constructor(message, evidence) {
    super(message);
    this.name = 'ContractFailure';
    this.evidence = evidence;
  }
}
function requireThat(condition, message, evidence) {
  if (!condition) throw new ContractFailure(message, evidence);
}
function register(id, severity, issue, run) {
  assert(!cases.some(item => item.id === id), 'duplicate case ' + id);
  cases.push({id, severity, issue, run});
}
const sha256 = bytes => createHash('sha256').update(bytes).digest('hex');
const canonical = value => JSON.stringify(sortKeys(value));
function sortKeys(value) {
  if (Array.isArray(value)) return value.map(sortKeys);
  if (value && typeof value === 'object')
    return Object.fromEntries(Object.keys(value).sort().map(key => [key, sortKeys(value[key])]));
  return value;
}
function same(actual, expected, message) {
  requireThat(canonical(actual) === canonical(expected), message, {expected, actual});
}
function near(actual, expected, label, tolerance = 1e-10) {
  requireThat(Number.isFinite(actual) && Math.abs(actual - expected) <= tolerance,
    label, {expected, actual, tolerance});
}
function compact(value, limit = 1000) {
  const text = typeof value === 'string' ? value : JSON.stringify(value);
  return text && text.length > limit ? text.slice(0, limit) + '...' : text;
}
function git(...args) {
  try { return execFileSync('git', args, {cwd: ROOT, encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore']}).trim(); }
  catch { return null; }
}
async function findBridge() {
  const override = options.binary || process.env.FRAME_NATIVE_CORE_BRIDGE;
  const attempted = [];
  async function usable(path) {
    attempted.push(path);
    try {
      if (!(await stat(path)).isFile()) return false;
      await access(path, process.platform === 'win32' ? constants.F_OK : constants.X_OK);
      return true;
    } catch { return false; }
  }
  if (override) {
    const path = resolve(override);
    if (await usable(path)) return path;
    throw Error('Explicit bridge is missing or not executable: ' + path);
  }
  const names = process.platform === 'win32' ? ['frame_core_bridge.exe', 'frame_core_bridge'] :
    ['frame_core_bridge', 'frame_core_bridge.exe'];
  const common = ['native/build/cpu', 'native/build/RelWithDebInfo', 'native/build/Release',
    'native/build/Debug', 'native/build/cpu/RelWithDebInfo', 'native/build/cpu/Release',
    'native/build/cpu/Debug', 'native/build', 'build/cpu', 'build', 'native/out/build'];
  for (const dir of common) for (const name of names) {
    const path = join(ROOT, dir, name);
    if (await usable(path)) return path;
  }
  // Bounded discovery: only build roots, never a scan of the user's workspace.
  async function search(dir, depth) {
    if (depth < 0) return null;
    let entries;
    try { entries = (await readdir(dir, {withFileTypes: true})).sort((a, b) => a.name.localeCompare(b.name)); }
    catch { return null; }
    for (const name of names) {
      if (entries.some(item => item.isFile() && item.name === name)) {
        const path = join(dir, name);
        if (await usable(path)) return path;
      }
    }
    for (const item of entries) {
      if (!item.isDirectory() || /^(?:_deps|CMakeFiles|Testing|third_party|node_modules)$/.test(item.name)) continue;
      const found = await search(join(dir, item.name), depth - 1);
      if (found) return found;
    }
    return null;
  }
  for (const dir of ['native/build', 'native/out/build', 'build']) {
    const found = await search(join(ROOT, dir), 3);
    if (found) return found;
  }
  for (const dir of (process.env.PATH || '').split(delimiter).filter(Boolean))
    for (const name of names) if (await usable(join(dir, name))) return join(dir, name);
  throw Error('No frame_core_bridge found. Set FRAME_NATIVE_CORE_BRIDGE or --binary=. Searched ' +
    attempted.length + ' candidates; build instructions: tests/NATIVE_TESTING.md');
}

// NDJSON is delimited by LF bytes, not by Unicode LS/PS inside JSON strings.
// Node readline treats U+2028/U+2029 as lines in this environment. Keep the
// actual native protocol and its strict decoder, but frame it explicitly.
async function connectNativeBridge({executable, repoRoot, timeoutMs, onStderr = () => {}}) {
  const child = spawn(executable, ['--repo-root=' + repoRoot, '--ai-pipe'], {
    cwd: repoRoot, windowsHide: true, stdio: ['pipe', 'pipe', 'pipe']
  });
  let buffer = '', failure, closed = false, closePromise;
  const pending = [];
  function fail(error) {
    failure ??= error;
    for (const request of pending.splice(0)) {
      clearTimeout(request.timer);
      request.reject(error);
    }
  }
  child.stdout.setEncoding('utf8'); // StringDecoder handles split UTF-8 code points.
  child.stderr.setEncoding('utf8');
  child.stderr.on('data', onStderr);
  child.stdin.on('error', error => {fail(error); child.kill();});
  child.stdout.on('error', error => {fail(error); child.kill();});
  child.stderr.on('error', error => {fail(error); child.kill();});
  const exited = new Promise(resolveExit => {
    child.once('error', fail);
    child.once('close', (code, signal) => {
      closed = true;
      if (buffer.length) fail(Error('Native bridge closed with an unterminated NDJSON response'));
      if (pending.length || code !== 0) fail(Error('Native bridge closed: code=' + code + ', signal=' + signal));
      resolveExit({code, signal});
    });
  });
  child.stdout.on('data', chunk => {
    buffer += chunk;
    for (;;) {
      const end = buffer.indexOf('\n');
      if (end < 0) break;
      const line = buffer.slice(0, end).replace(/\r$/, '');
      buffer = buffer.slice(end + 1);
      try {
        const parsed = parseNativeProtocolLine(line);
        const next = pending.shift();
        if (!next) throw Error('Unsolicited native protocol response');
        clearTimeout(next.timer);
        next.resolve(parsed.envelope);
      } catch (error) {
        fail(error);
        child.kill();
        return;
      }
    }
  });
  await new Promise((resolveSpawn, reject) => {
    child.once('spawn', resolveSpawn);
    child.once('error', reject);
  });
  function request(value) {
    if (failure || closed) return Promise.reject(failure || Error('Native bridge is closed'));
    return new Promise((resolveResponse, reject) => {
      let payload;
      try { payload = JSON.stringify(value) + '\n'; }
      catch (error) { reject(error); return; }
      const entry = {resolve: resolveResponse, reject, timer: null};
      entry.timer = setTimeout(() => {
        fail(Error('Native command timed out after ' + timeoutMs + ' ms: ' + (value.tool || value.op)));
        child.kill();
      }, timeoutMs);
      pending.push(entry);
      child.stdin.write(payload, error => {if (error) {fail(error); child.kill();}});
    });
  }
  let schemas;
  try {
    const result = await request({op: 'listTools'});
    requireThat(result.ok && Array.isArray(result.tools), 'Native schema discovery must succeed', result);
    schemas = result.tools;
  } catch (error) {child.kill(); await exited; throw error;}
  return {
    request, listTools: () => schemas,
    async call(tool, args = {}) {
      return decodeNativeEnvelope(tool, await request({op: 'call', tool, args}));
    },
    close() {
      closePromise ??= (async () => {
        if (!closed) child.stdin.end();
        const timer = setTimeout(() => {if (!closed) child.kill();}, 3000);
        try { return {...await exited, ...(failure ? {protocolError: failure.message} : {})}; }
        finally { clearTimeout(timer); }
      })();
      return closePromise;
    }
  };
}

const call = (bridge, tool, args = {}) => bridge.call(tool, args);
const raw = (bridge, tool, args = {}) => bridge.request({op: 'call', tool, args});
const history = bridge => call(bridge, 'edit.history', {action: 'status'});
const undo = bridge => call(bridge, 'edit.history', {action: 'undo'});
const redo = bridge => call(bridge, 'edit.history', {action: 'redo'});
const create = (bridge, type, name, extra = {}) => call(bridge, 'scene.create', {type, name, ...extra});
async function author(bridge, owner = 'scene') {
  return call(bridge, 'authorData.get', {owner});
}
async function replaceAuthor(bridge, owner, records) {
  const current = await author(bridge, owner);
  return call(bridge, 'authorData.replace', {
    owner, expected: {epoch: current.epoch, revision: current.data.revision}, records
  });
}
async function readFields(bridge, pairs) {
  return (await call(bridge, 'fields.readBatch', {
    reads: pairs.map(([owner, field]) => ({owner, field}))
  })).items;
}
async function writeFields(bridge, triples) {
  const observations = await readFields(bridge, triples.map(([owner, field]) => [owner, field]));
  return call(bridge, 'fields.write', {
    writes: observations.map((item, index) => ({...item, value: triples[index][2]}))
  });
}
async function exported(bridge, format = 'hash') {
  const result = await call(bridge, 'scene.export', {format, includeData: true, download: false});
  try {
    requireThat(typeof result.base64 === 'string' && /^[A-Za-z0-9_=-]*$/.test(result.base64),
      'Export must provide base64url bytes', result);
    const bytes = Buffer.from(result.base64, 'base64url');
    same(bytes.length, result.bytes, 'Export length must match decoded data');
    same(sha256(bytes), result.sha256, 'Export digest must match actual bytes');
    requireThat(bytes.length > 0, 'Export must not be empty', result);
    return bytes;
  } finally {
    if (result.id !== undefined) {
      const released = await call(bridge, 'scene.export.release', {id: String(result.id)});
      same(released.released, true, 'Export handle must be released');
    }
  }
}
async function splineParameters(bytes, owner) {
  // Decode the actual exported record with the shipped FrameHash codec. Only
  // the small SLP1 parameter prefix is interpreted here; no scene is emulated.
  const reader = H.reader(new Blob([bytes]));
  const records = await reader.index();
  const record = records.get(H.address(owner, 'spline'));
  requireThat(record, 'Owner must have a persisted spline/parameter record', {owner});
  const value = await reader.read(record);
  requireThat(ArrayBuffer.isView(value), 'Spline record must be binary', {owner, type: record.type});
  const binary = Buffer.from(value.buffer, value.byteOffset, value.byteLength);
  same(binary.subarray(0, 4).toString('ascii'), 'SLP1', 'Spline parameter magic');
  let offset = 5;
  const take = count => {
    requireThat(offset + count <= binary.length, 'SLP1 parameter range is in bounds', {offset, count});
    const start = offset; offset += count; return start;
  };
  const string = () => {
    const length = binary.readUInt16LE(take(2));
    return new TextDecoder('utf-8', {fatal: true}).decode(binary.subarray(take(length), offset));
  };
  const count = binary.readUInt16LE(take(2));
  const params = {}, numberBits = {};
  for (let i = 0; i < count; i++) {
    const key = string(), kind = binary.readUInt8(take(1));
    requireThat(!Object.hasOwn(params, key), 'SLP1 keys must be distinct', {key});
    if (kind === 0) {
      const start = take(8);
      params[key] = binary.readDoubleLE(start);
      requireThat(Number.isFinite(params[key]), 'SLP1 numeric value must be finite', {key});
      numberBits[key] = binary.subarray(start, start + 8).toString('hex');
    } else if (kind === 1) params[key] = string();
    else if (kind === 2) {
      const boolean = binary.readUInt8(take(1));
      requireThat(boolean <= 1, 'SLP1 Boolean is canonical', {key, boolean});
      params[key] = Boolean(boolean);
    } else throw new ContractFailure('Unknown SLP1 parameter kind', {key, kind});
  }
  return {params, numberBits};
}
async function fingerprint(bridge) {
  const bytes = await exported(bridge);
  const snapshot = await bridge.request({op: 'sceneSnapshot'});
  requireThat(snapshot.ok, 'Native sceneSnapshot must succeed', snapshot);
  const scene = await call(bridge, 'scene.inspect');
  // All fixtures are well below both native observation caps (512 / 1024).
  same(scene.objects.length, scene.count, 'scene.inspect must not truncate this fixture');
  same(snapshot.entities.length, snapshot.count, 'sceneSnapshot must not truncate this fixture');
  return {bytes, snapshot, scene, history: await history(bridge)};
}
function unchanged(before, after, label, extra = {}) {
  const changed = [];
  if (!before.bytes.equals(after.bytes)) changed.push('HASH authoring bytes');
  if (canonical(before.snapshot) !== canonical(after.snapshot)) changed.push('sceneSnapshot');
  if (canonical(before.scene) !== canonical(after.scene)) changed.push('scene.inspect');
  if (canonical(before.history) !== canonical(after.history)) changed.push('history');
  requireThat(!changed.length, label, {
    ...extra, changed, before: {
      sha256: sha256(before.bytes), count: before.snapshot.count, history: before.history
    }, after: {
      sha256: sha256(after.bytes), count: after.snapshot.count, history: after.history
    }
  });
}
async function rejectedWithoutMutation(bridge, tool, args, expectedMessage) {
  const before = await fingerprint(bridge);
  const result = await raw(bridge, tool, args);
  const after = await fingerprint(bridge);
  const rejected = result.ok === false && (!expectedMessage || expectedMessage.test(result.message || ''));
  requireThat(rejected && before.bytes.equals(after.bytes) &&
    canonical(before.snapshot) === canonical(after.snapshot) &&
    canonical(before.scene) === canonical(after.scene) &&
    canonical(before.history) === canonical(after.history),
  'Invalid operation must reject and leave scene/history exact', {
    tool, response: result, rejected, hashEqual: before.bytes.equals(after.bytes),
    before: {history: before.history, count: before.snapshot.count},
    after: {history: after.history, count: after.snapshot.count}
  });
}

const SPECIAL = 'Кронштейн / 東京 😀 e\u0301 "двойные" \'single\' & < > </script> \\ \t\r\n';
const LONG_TEXT = '# Assembly notes / Документация\n\n' +
  Array.from({length: 192}, (_, i) =>
    '## Part ' + i + '\n' + SPECIAL + 'Размер: 0.125 мм; Δ=−1; العربية; １２３.\n' +
    '| Property | Value |\n| --- | --- |\n| tolerance | ±0.01 |\n\n').join('') +
  String.fromCharCode(96).repeat(3) + 'js\nconst text = "</script> & \\"quote\\"";\n' +
  String.fromCharCode(96).repeat(3) + '\nLine separator:\u2028Paragraph:\u2029End.';
const SOURCE_ID = '11'.repeat(16);
const CONTROL_ID = '22'.repeat(16);
const DATA_ID = '33'.repeat(16);
const OTHER_ID = '44'.repeat(16);
const R = name => ({$ref: name});
const C = (tool, args = {}, alias) => ({tool, args, ...(alias ? {as: alias} : {})});

function assemblyCommands() {
  return [
    C('scene.create', {type: 'group', name: 'Bracket assembly'}, 'assembly'),
    C('material.create', {name: 'Anodized cyan',
      params: {h: 190, s: 65, l: 50, rough: 30, metal: 80}}, 'paint'),
    C('scene.create', {type: 'cube', name: 'Plate', parent: R('assembly'),
      params: {'size x': 80, 'size y': 12, 'size z': 40}}, 'plate'),
    C('material.assign', {id: R('plate'), material: R('paint.uid')}),
    C('scene.create', {type: 'square', name: 'Rib profile', parent: R('assembly'),
      params: {'side 1': 30, 'side 2': 18}}, 'profile'),
    C('scene.create', {type: 'extrude', name: 'Rib', parent: R('assembly'),
      inputs: [R('profile')], params: {offset: 15}}, 'rib'),
    C('material.assign', {id: R('rib'), material: R('paint.uid')}),
    C('scene.create', {type: 'instance', name: 'Rib repeat', parent: R('assembly'),
      params: {object: R('rib.hash')}}, 'repeat'),
    C('animation.key', {id: R('repeat'), path: 'position', frame: 0,
      value: [0, 0, 0], interpolation: 'linear'}),
    C('animation.key', {id: R('repeat'), path: 'position', frame: 60,
      value: [35, 0, 0], interpolation: 'linear'}),
    C('scene.create', {type: 'spline', name: 'Cage', parent: R('assembly')}, 'cage'),
    C('spline.replace', {id: R('cage'), data: {
      vertices: {v0: [0, 0, 0], v1: [20, 0, 0], v2: [20, 0, 15], v3: [0, 0, 15]},
      segments: {s0: {a: 'v0', b: 'v1'}, s1: {a: 'v1', b: 'v2'},
        s2: {a: 'v2', b: 'v3'}, s3: {a: 'v3', b: 'v0'}}
    }}),
    C('scene.create', {type: 'spline_patch', name: 'Cover', parent: R('assembly'),
      inputs: [R('cage')], params: {mode: 'cad'}}, 'cover'),
    C('material.assign', {id: R('cover'), material: R('paint.uid')}),
    C('scene.create', {type: 'cube', name: 'Cutter', parent: R('assembly'),
      params: {'size x': 20, 'size y': 30, 'size z': 10}}, 'cutter'),
    C('transform.apply', {ids: [R('cutter')], position: [20, 0, 10]}),
    C('scene.create', {type: 'boolean', name: 'Bracket', parent: R('assembly'),
      inputs: [R('plate'), R('cutter')], params: {op: 'subtract'}}, 'bracket'),
    C('material.assign', {id: R('bracket'), material: R('paint.uid')}),
    C('uv.unwrap', {id: R('bracket'), method: 'box'}),
    C('scene.create', {type: 'camera', name: 'Review camera',
      params: {'resolution x': 640, 'resolution y': 480, samples: 8, fov: 50,
        environment: 'default'}}, 'camera'),
    C('transform.apply', {ids: [R('camera')], position: [200, 150, 200]}),
    C('scene.create', {type: 'bolt', name: 'DIN bolt', parent: R('assembly'),
      params: {length: 20}}, 'bolt'),
    C('material.assign', {id: R('bolt'), material: R('paint.uid')}),
    C('scene.create', {type: 'target', name: 'Camera aim', parent: R('camera'),
      params: {object: R('assembly.hash')}}, 'target'),
    C('scene.update', {id: R('assembly'), name: 'Parametric bracket / сборка'})
  ];
}
async function batch(bridge, commands, extra = {}) {
  return raw(bridge, 'api.batch', {commands, ...extra});
}
async function validBatch(bridge, length = 25) {
  const commands = assemblyCommands().slice(0, length);
  const response = await batch(bridge, commands);
  requireThat(response.ok && response.results?.length === length &&
    response.results.every(item => item.ok), 'Valid CAD batch must complete every step', response);
  return Object.fromEntries(commands.flatMap((cmd, i) => cmd.as ?
    [[cmd.as, decodeNativeEnvelope(cmd.tool, response.results[i])]] : []));
}
async function seedExistingDocument(bridge) {
  const root = await create(bridge, 'group', 'Existing assembly');
  const part = await create(bridge, 'cube', 'Existing part', {
    parent: root.hash, params: {'size x': 17, 'size y': 23, 'size z': 31}
  });
  const paint = await call(bridge, 'material.create', {name: 'Existing finish', params: {rough: 41}});
  await call(bridge, 'material.assign', {id: part.hash, material: paint.uid});
  await call(bridge, 'doc.set', {text: 'Existing document\n' + SPECIAL});
  await call(bridge, 'fields.write', {name: 'existing', value: SPECIAL});
  await replaceAuthor(bridge, 'scene', [{id: DATA_ID, kind: 'opaque', refs: [],
    name: 'Existing record', payload: {format: 'frame.test', version: 1, data: SPECIAL}}]);
  await call(bridge, 'programs.set', {id: 'existing', source: 'formula * field.keep = 7', enabled: false});
  await call(bridge, 'scene.update', {id: root.hash, name: 'Rename to undo'});
  await undo(bridge); // Deliberately retain a nonempty Redo branch before rejection.
  const h = await history(bridge);
  requireThat(h.undoDepth > 0 && h.redoDepth === 1, 'Seed must exercise both history branches', h);
}

register('transport.discovery-and-exact-observation', 'P1', 'infrastructure', async bridge => {
  const required = ['api.batch', 'scene.create', 'scene.inspect', 'scene.export', 'scene.export.release',
    'scene.open', 'scene.share', 'edit.history', 'programs.set', 'programs.get', 'programs.run',
    'programs.delete', 'fields.read', 'fields.write', 'fields.delete', 'docs.get',
    'authorData.get', 'authorData.replace'];
  const names = new Set(bridge.listTools().map(item => item.name));
  requireThat(required.every(name => names.has(name)), 'Required native tools must be discoverable',
    {missing: required.filter(name => !names.has(name))});
  await seedExistingDocument(bridge);
  await call(bridge, 'doc.set', {text: 'Literal Unicode separators:\u2028LS\u2029PS\n' + SPECIAL});
  same((await call(bridge, 'docs.get')).text, 'Literal Unicode separators:\u2028LS\u2029PS\n' + SPECIAL,
    'LF-only NDJSON transport preserves Unicode line/paragraph separators');
  unchanged(await fingerprint(bridge), await fingerprint(bridge),
    'Repeated observation/export must be deterministic and read-only');
});

const faults = [
  ['schema-key', () => C('scene.create', {type: 'group', undeclaredW4f: true}), /unknown parameter/i],
  ['schema-type', () => C('scene.create', {type: 'group', name: 7}), /argument type/i],
  ['schema-required', () => C('scene.create', {name: 'Missing required type'}), /missing required/i],
  ['handler-range', () => C('material.create', {name: 'Invalid roughness', params: {rough: 101}}), /rough|range|100/i],
  ['resolved-ref-type', () => C('scene.create', {type: R('assembly.id')}), /argument type/i],
  ['missing-result-field', () => C('scene.update', {id: R('assembly.nonexistent'), name: 'Invalid reference'}), /resolve.*ref/i]
];
for (const length of [10, 17, 25]) {
  register('batch.valid.' + length, 'P1', 'batch-positive', async bridge => {
    await validBatch(bridge, length);
    const scene = await call(bridge, 'scene.inspect');
    requireThat(scene.count >= 5 && scene.materials.some(mat => mat.name === 'Anodized cyan'),
      'Batch must produce an assembly with a material', scene);
    same((await history(bridge)).undoDepth, length, 'Valid batch retains per-command history');
    same((await call(bridge, 'animation.inspect')).tracks, 3, 'Instance has all three position tracks');
  });
  for (const [location, index] of [['middle', Math.floor(length / 2)], ['last', length - 1]]) {
    for (const [fault, make, errorPattern] of faults) {
      const isPreflightFault = fault.startsWith('schema-');
      register('batch.rollback.' + length + '.' + location + '.' + fault, 'P1', 'W4F-01',
        async bridge => {
          await seedExistingDocument(bridge);
          const commands = assemblyCommands().slice(0, length);
          // Keep the original alias. Deleting it would cause a different early
          // preflight error in later consumers, hiding the runtime rollback gap.
          commands[index] = {...make(), ...(commands[index].as ? {as: commands[index].as} : {})};
          const before = await fingerprint(bridge);
          const result = await batch(bridge, commands);
          const after = await fingerprint(bridge);
          const error = result.message || result.results?.find(item => !item.ok)?.message || '';
          requireThat(result.ok === false && errorPattern.test(error),
            'Injection must reach the intended validation failure', {index, fault, response: result});
          if (isPreflightFault) {
            unchanged(before, after, 'Preflight-rejected api.batch must not mutate scene or history',
              {length, failureIndex: index, fault, error,
                completed: result.results?.filter(item => item.ok).length ?? 0});
          } else {
            // Per AGENTS.md, api.batch is explicitly non-atomic: direct schemas preflight,
            // then commands execute sequentially retaining per-command Undo.
            const completed = result.results?.filter(item => item.ok).length ?? 0;
            same(completed, index, 'Non-atomic api.batch stops immediately at the failing runtime command');
            same(after.history.undoDepth, before.history.undoDepth + index,
              'Non-atomic api.batch retains exact per-command Undo for completed steps');
            for (let u = 0; u < index; u++) await undo(bridge);
            const undone = await fingerprint(bridge);
            same(undone.sha256, before.sha256,
              'Undoing completed steps of a partially failed non-atomic api.batch restores the exact pre-batch scene');
          }
        });
    }
  }
}

const PROGRAM_SOURCE = [
  '# Parameter control: formulas use native scene metres; canonical fields use mm.',
  'slider radius 0.001 0.1 0.02 A pos.x Радиус',
  'toggle show 0 B visible Показать',
  'slider finish 0 100 30 material:Anodized mat.rough Шероховатость',
  'formula A pos.y = sqrt(radius^2)*2 + sin(pi/2)/100 + abs(-bias)',
  'formula B pos.x = clamp(radius*3,0.01,0.09)',
  'formula B pos.z = lerp(0.01,0.05,0.25)+max(abs(-0.02),min(0.1,0.03))',
  'formula * field.result = (radius + bias) * 1000 + floor(1.9) + ceil(0.1)',
  'formula material:Anodized mat.metal = clamp(finish*2,0,100)',
  'formula Camera camera.fov = 30 + radius*500'
].join('\n');
async function programFixture(bridge) {
  const a = await create(bridge, 'cube', 'A');
  const b = await create(bridge, 'cube', 'B');
  await create(bridge, 'camera', 'Camera');
  await call(bridge, 'material.create', {name: 'Anodized', params: {h: 195, s: 50, l: 50, rough: 10, metal: 10}});
  await call(bridge, 'fields.write', {name: 'bias', numValue: 0.002});
  await call(bridge, 'programs.set', {id: 'parameters', title: 'Параметры / Parameters', source: PROGRAM_SOURCE});
  return {a, b};
}
async function programValues(bridge) {
  const scene = await call(bridge, 'scene.inspect');
  const a = scene.objects.find(obj => obj.name === 'A');
  const b = scene.objects.find(obj => obj.name === 'B');
  const mat = scene.materials.find(item => item.name === 'Anodized');
  const camera = scene.objects.find(item => item.name === 'Camera');
  const cameraParams = (await splineParameters(await exported(bridge), camera.hash)).params;
  const response = await raw(bridge, 'fields.read', {name: 'result'});
  return {a: a.pos, b: b.pos, visible: b.visible, rough: mat.rough, metal: mat.metal,
    fov: cameraParams.fov, result: response.ok ? decodeNativeEnvelope('fields.read', response).value : null};
}
function expectProgram(values, radius = 0.02, visible = false) {
  const expected = {a: [radius, radius * 2 + 0.012, 0], b: [Math.min(0.09, radius * 3), 0, 0.05],
    visible, rough: 30, metal: 60, fov: 30 + radius * 500, result: (radius + 0.002) * 1000 + 2};
  for (const key of ['a', 'b']) expected[key].forEach((value, i) => near(values[key][i], value, key + '[' + i + ']'));
  for (const key of ['rough', 'metal', 'result', 'fov']) near(values[key], expected[key], key);
  same(values.visible, expected.visible, 'Toggle must update visibility');
}
register('programs.formulas-multiple-owners-one-undo', 'P1', 'program-positive', async bridge => {
  await programFixture(bridge);
  const before = await programValues(bridge), depth = (await history(bridge)).undoDepth;
  await call(bridge, 'programs.run', {id: 'parameters'});
  expectProgram(await programValues(bridge));
  same((await history(bridge)).undoDepth, depth + 1, 'One program pass must be one Undo');
  await undo(bridge);
  same(await programValues(bridge), before, 'One Undo restores transforms, material, visibility and field');
  await redo(bridge);
  expectProgram(await programValues(bridge));
});
register('programs.slider-toggle-update-and-history', 'P1', 'program-positive', async bridge => {
  await programFixture(bridge);
  await call(bridge, 'programs.run', {id: 'parameters'});
  let depth = (await history(bridge)).undoDepth;
  await call(bridge, 'programs.run', {id: 'parameters', widgetId: 'radius', value: 0.04});
  expectProgram(await programValues(bridge), 0.04);
  same((await history(bridge)).undoDepth, depth + 1, 'Slider and dependent effects share one Undo');
  await undo(bridge); expectProgram(await programValues(bridge));
  await redo(bridge); expectProgram(await programValues(bridge), 0.04);
  depth = (await history(bridge)).undoDepth;
  await call(bridge, 'programs.run', {id: 'parameters', widgetId: 'show', value: 1});
  expectProgram(await programValues(bridge), 0.04, true);
  same((await history(bridge)).undoDepth, depth + 1, 'Toggle and dependent effects share one Undo');
  await undo(bridge); expectProgram(await programValues(bridge), 0.04);
  await redo(bridge); expectProgram(await programValues(bridge), 0.04, true);
});
register('programs.source-crud-and-disabled-run', 'P1', 'program-positive', async bridge => {
  await programFixture(bridge);
  const updated = PROGRAM_SOURCE + '\n# Preserved Unicode: ' + SPECIAL.replace(/[\r\n]/g, ' ');
  let depth = (await history(bridge)).undoDepth;
  await call(bridge, 'programs.set', {id: 'parameters', source: updated, enabled: false});
  same((await history(bridge)).undoDepth, depth + 1, 'Updating a program is one Undo');
  same((await raw(bridge, 'programs.get', {id: 'parameters'})).message, updated, 'Source text is exact');
  const before = await fingerprint(bridge);
  await call(bridge, 'programs.run', {id: 'parameters', widgetId: 'radius', value: 0.09});
  unchanged(before, await fingerprint(bridge), 'Disabled program cannot mutate scene, widgets or history');
  await undo(bridge);
  same((await raw(bridge, 'programs.get', {id: 'parameters'})).message, PROGRAM_SOURCE, 'Undo restores source');
  await redo(bridge);
  depth = (await history(bridge)).undoDepth;
  await call(bridge, 'programs.delete', {id: 'parameters'});
  same((await history(bridge)).undoDepth, depth + 1, 'Deleting a program is one Undo');
  same((await raw(bridge, 'programs.get', {id: 'parameters'})).ok, false, 'Deleted program is unavailable');
  await undo(bridge);
  same((await raw(bridge, 'programs.get', {id: 'parameters'})).message, updated, 'Undo restores deleted source');
  await redo(bridge);
  same(await call(bridge, 'programs.list'), [], 'Redo deletes program again');
});

for (const [name, expression] of [
  ['syntax', '(2 + )'], ['unknown-variable', 'missing + 1'], ['division-zero', '1 / 0'],
  ['domain', 'sqrt(-1)'], ['overflow', '1e308 * 1e308'], ['malformed-number', '1..2'],
  ['missing-exponent', '1e+'], ['trailing-garbage', '2 + 3 trailing']
]) {
  register('programs.invalid-expression.' + name, 'P1', 'W4F-02', async bridge => {
    await create(bridge, 'cube', 'A');
    const source = 'slider radius 0 10 0.08 A pos.x\n' +
      'formula A pos.y = ' + expression + '\nformula A pos.z = 0.02';
    const beforeSet = await fingerprint(bridge);
    const installed = await raw(bridge, 'programs.set', {id: 'invalid', source});
    if (!installed.ok) {
      // Validation may legitimately happen on installation or on execution.
      unchanged(beforeSet, await fingerprint(bridge), 'Rejected source installation must be atomic');
      return;
    }
    await rejectedWithoutMutation(bridge, 'programs.run', {id: 'invalid'});
  });
}
register('programs.missing-binding-must-not-retarget-selection', 'P1', 'W4F-03', async bridge => {
  await create(bridge, 'cube', 'Currently selected');
  await call(bridge, 'programs.set', {id: 'binding', source: 'formula DOES_NOT_EXIST pos.z = 9'});
  await rejectedWithoutMutation(bridge, 'programs.run', {id: 'binding'});
});
register('programs.discovery-escapes-unicode-and-special-characters', 'P2', 'W4F-04', async bridge => {
  const id = 'program "quoted" \\ line\nКириллица', title = SPECIAL;
  await call(bridge, 'programs.set', {id, title, source: '# inert'});
  const list = await call(bridge, 'programs.list');
  same(list.map(({id: key, title: text}) => ({id: key, title: text})), [{id, title}], 'Program metadata round-trips JSON');
});

async function roundtrip(bridge, kind) {
  if (kind === 'hash') {
    const bytes = await exported(bridge);
    await call(bridge, 'scene.open', {name: 'w4f round-trip.hash', base64: bytes.toString('base64url')});
    return {bytes: bytes.length};
  }
  const shared = await call(bridge, 'scene.share');
  requireThat(typeof shared.url === 'string' && /#scene=v1\.[A-Za-z0-9_-]+$/.test(shared.url),
    'ShareURL must use v1 gzip+base64url', shared);
  same(shared.url.length, shared.length, 'ShareURL length matches');
  const gzip = Buffer.from(shared.url.split('#scene=v1.')[1], 'base64url');
  same([...gzip.subarray(0, 2)], [0x1f, 0x8b], 'ShareURL payload is gzip');
  requireThat(gunzipSync(gzip).length > 0, 'ShareURL gzip is valid');
  await call(bridge, 'scene.open', {url: shared.url});
  return {urlLength: shared.length};
}
for (const kind of ['hash', 'share']) {
  register('programs.' + kind + '-preserves-source-and-live-widget-values', 'P1', 'program-persistence',
    async bridge => {
      await programFixture(bridge);
      await call(bridge, 'programs.run', {id: 'parameters', widgetId: 'radius', value: 0.04});
      await call(bridge, 'programs.run', {id: 'parameters', widgetId: 'show', value: 1});
      const before = await programValues(bridge);
      await roundtrip(bridge, kind);
      same((await raw(bridge, 'programs.get', {id: 'parameters'})).message, PROGRAM_SOURCE, 'Program source survives');
      const list = await call(bridge, 'programs.list');
      same(list.length, 1, 'One program survives');
      same(list[0].widgets, 3, 'All slider/toggle definitions survive');
      same(await programValues(bridge), before, 'Program results survive');
      // Reset controlled properties, then run without supplying widget values.
      // This distinguishes serialized widgets from merely serialized effects.
      const objects = (await call(bridge, 'scene.inspect')).objects;
      await call(bridge, 'transform.apply', {ids: [objects.find(o => o.name === 'A').hash], position: [0, 0, 0]});
      await call(bridge, 'scene.update', {id: objects.find(o => o.name === 'B').hash, visible: false});
      await call(bridge, 'programs.run', {id: 'parameters'});
      expectProgram(await programValues(bridge), 0.04, true);
    });
}

const SELECTOR_SOURCE = [
  'export function activate(ctx) {',
  '  let selected = 0;',
  '  const options = ctx.params.options;',
  '  const read = () => ({selected, value: options[selected].value, label: options[selected].label});',
  '  const choose = async index => {',
  '    if (!Number.isInteger(index) || index < 0 || index >= options.length) throw Error("Invalid selector index");',
  '    const ref = ctx.bindings.size;',
  '    const old = await ctx.call("fields.read", {owner: ref.owner, field: ref.field});',
  '    await ctx.call("fields.write", {writes: [{owner: ref.owner, field: ref.field, value: options[index].value, epoch: old.epoch, revision: old.revision}]});',
  '    selected = index; return read();',
  '  };',
  '  if (ctx.control && ctx.control.register) ctx.control.register(({document, root}) => {',
  '    const select = document.createElement("select");',
  '    options.forEach((option, index) => {const node = document.createElement("option"); node.value = String(index); node.textContent = option.label; select.append(node);});',
  '    const change = () => choose(select.selectedIndex);',
  '    select.addEventListener("change", change); root.append(select);',
  '    return () => {select.removeEventListener("change", change); select.remove();};',
  '  });',
  '  return {exports: {choose, read}};',
  '}'
].join('\n');
function selectorRecords(owner) {
  return [
    {id: SOURCE_ID, revision: 0, name: 'Selector source', kind: 'source', refs: [],
      payload: {language: 'javascript', text: SELECTOR_SOURCE}},
    {id: CONTROL_ID, revision: 0, name: 'Selector control', kind: 'opaque',
      refs: [{kind: 'record', owner: 'scene', id: SOURCE_ID},
        {kind: 'field', owner, field: 'param:size x'}],
      payload: {format: 'frame.scene-control', version: 1, data: {
        source: 0, context: 'main', start: 'manual', bindings: {size: 1},
        params: {options: [{label: 'Small / Малый', value: 100}, {label: 'Large / Большой', value: 200}]}
      }}}
  ];
}
async function finishJob(bridge, receipt) {
  const deadline = performance.now() + Math.min(options.timeoutMs, 15000);
  let status = receipt;
  while (status && ['queued', 'running'].includes(status.state)) {
    requireThat(status.jobId && performance.now() < deadline, 'SceneControl job must finish', status);
    await delay(10);
    status = await call(bridge, 'programs.job', {jobId: status.jobId});
  }
  requireThat(status?.state === 'completed', 'Managed program job must complete', status);
  return status.result;
}
register('programs.selector-managed-runtime', 'P2', 'W4F-05', async bridge => {
  const part = await create(bridge, 'cube', 'Selector controlled part');
  await replaceAuthor(bridge, 'scene', selectorRecords(part.hash));
  const before = await fingerprint(bridge);
  // Per AGENTS.md, the portable headless C++ core persists canonical ESM SceneControl
  // records inertly and explicitly reports UNAVAILABLE when no JS/Worker runtime is attached.
  const start = await raw(bridge, 'programs.start', {owner: 'scene', id: CONTROL_ID});
  requireThat(start.ok === false && /UNAVAILABLE/i.test(start.message || ''),
    'Headless native core must report UNAVAILABLE for JS/Worker managed SceneControl', {
      capability: 'programs.start / programs.invoke', response: start,
      advertised: bridge.listTools().filter(t => t.name.startsWith('programs.')).map(t => t.name)
    });
  unchanged(before, await fingerprint(bridge), 'UNAVAILABLE managed SceneControl start must not mutate scene or records');
  await roundtrip(bridge, 'hash');
  const persisted = await author(bridge, 'scene');
  same(persisted.data.records.map(r => ({id: r.id, kind: r.kind, name: r.name})),
    selectorRecords(part.hash).map(r => ({id: r.id, kind: r.kind, name: r.name})),
    'Persisted ESM SceneControl source and control records survive HASH round-trip intact');
});

for (const scope of ['root', 'entity']) for (const kind of ['number', 'bool', 'string']) {
  register('fields.typed-crud.' + scope + '.' + kind, 'P1', 'fields-positive', async bridge => {
    const owner = scope === 'entity' ? await create(bridge, 'group', 'Owner / владелец') : null;
    const key = {name: 'Данные_' + kind, ...(owner ? {entity: owner.hash} : {})};
    const values = kind === 'number' ? [-123.125, 987.03125] :
      kind === 'bool' ? [false, true] : [LONG_TEXT, SPECIAL + LONG_TEXT];
    const args = value => ({...key, kind,
      ...(kind === 'number' ? {numValue: value} : kind === 'bool' ? {boolValue: value} : {value})});
    await call(bridge, 'fields.write', args(values[0]));
    const first = await call(bridge, 'fields.read', key);
    same(first.value, values[0], 'Typed field creates exact value');
    await call(bridge, 'fields.write', {...args(values[1]), expectedRevision: first.rev});
    const updated = await call(bridge, 'fields.read', key);
    same(updated.value, values[1], 'Typed field updates exact value');
    requireThat(updated.rev > first.rev, 'Typed field revisions advance', {first: first.rev, updated: updated.rev});
    await rejectedWithoutMutation(bridge, 'fields.write', {...args(values[0]), expectedRevision: first.rev}, /revision|CAS|conflict/i);
    const listed = await call(bridge, 'fields.list', owner ? {entity: owner.hash} : {});
    requireThat(listed.some(item => item.name === key.name && item.kind === kind), 'Typed field is discoverable', listed);
    await call(bridge, 'fields.delete', key);
    same((await raw(bridge, 'fields.read', key)).ok, false, 'Typed field deletion removes the value');
  });
}
for (const operation of ['create', 'update', 'delete']) {
  register('fields.typed-history.' + operation, 'P1', 'W4F-06', async bridge => {
    const key = {name: 'History field'};
    if (operation !== 'create') await call(bridge, 'fields.write', {...key, value: 'before'});
    await call(bridge, 'edit.history', {action: 'clear'});
    const before = await exported(bridge), depth = (await history(bridge)).undoDepth;
    if (operation === 'delete') await call(bridge, 'fields.delete', key);
    else await call(bridge, 'fields.write', {...key, value: SPECIAL});
    const after = await exported(bridge), h = await history(bridge);
    requireThat(!before.equals(after), 'Fixture must change actual persisted data');
    requireThat(h.undoDepth === depth + 1, 'Custom FrameField ' + operation + ' must create one scene Undo',
      {operation, beforeDepth: depth, afterHistory: h});
    await undo(bridge);
    if (operation === 'create') same((await raw(bridge, 'fields.read', key)).ok, false, 'Undo removes created field');
    else same((await call(bridge, 'fields.read', key)).value, 'before', 'Undo restores original field');
    await redo(bridge);
    if (operation === 'delete') same((await raw(bridge, 'fields.read', key)).ok, false, 'Redo deletes field');
    else same((await call(bridge, 'fields.read', key)).value, SPECIAL, 'Redo restores edited field');
  });
}
register('fields.discovery-escapes-special-names', 'P2', 'W4F-04', async bridge => {
  const name = SPECIAL;
  await call(bridge, 'fields.write', {name, value: LONG_TEXT});
  same((await call(bridge, 'fields.read', {name})).value, LONG_TEXT, 'Named field read is exact');
  same((await call(bridge, 'fields.list')).map(item => item.name), [name], 'Field listing must produce valid escaped JSON');
});
register('fields.canonical-multiple-owners-one-undo', 'P1', 'fields-positive', async bridge => {
  const a = await create(bridge, 'cube', 'A'), b = await create(bridge, 'cube', 'B');
  const triples = [[a.hash, 'name', SPECIAL], [a.hash, 'visible', false], [b.hash, 'enabled', false],
    [a.hash, 'param:size x', 240], [b.hash, 'param:size z', 80]];
  const pairs = triples.map(([owner, field]) => [owner, field]);
  const before = (await readFields(bridge, pairs)).map(item => item.value);
  const depth = (await history(bridge)).undoDepth;
  await writeFields(bridge, triples);
  same((await readFields(bridge, pairs)).map(item => item.value), triples.map(item => item[2]),
    'All fields across both owners must update');
  same((await history(bridge)).undoDepth, depth + 1, 'Canonical multi-owner field write is one Undo');
  await undo(bridge);
  same((await readFields(bridge, pairs)).map(item => item.value), before, 'Field Undo restores all owners');
  await redo(bridge);
  same((await readFields(bridge, pairs)).map(item => item.value), triples.map(item => item[2]), 'Field Redo restores all edits');
});
register('fields.canonical-three-dimensions-same-owner', 'P1', 'W4F-07', async bridge => {
  const part = await create(bridge, 'cube', 'Parameterized plate');
  const triples = ['x', 'y', 'z'].map((axis, i) => [part.hash, 'param:size ' + axis, [200, 300, 400][i]]);
  const pairs = triples.map(([owner, field]) => [owner, field]);
  const original = (await readFields(bridge, pairs)).map(item => item.value);
  const depth = (await history(bridge)).undoDepth;
  await writeFields(bridge, triples);
  const changed = (await readFields(bridge, pairs)).map(item => item.value);
  const changedDepth = (await history(bridge)).undoDepth;
  await undo(bridge);
  const undone = (await readFields(bridge, pairs)).map(item => item.value);
  await redo(bridge);
  const redone = (await readFields(bridge, pairs)).map(item => item.value);
  requireThat(canonical(changed) === '[200,300,400]' && canonical(redone) === '[200,300,400]' &&
    canonical(undone) === canonical(original) && changedDepth === depth + 1,
  'One write must accumulate dimensions on the same descriptor, including Redo',
  {original, requested: [200, 300, 400], changed, undone, redone, depth, changedDepth});
});
for (const fault of ['late-invalid-value', 'stale-revision', 'wrong-epoch']) {
  register('fields.canonical-atomic-rejection.' + fault, 'P1', 'fields-positive', async bridge => {
    const a = await create(bridge, 'cube', 'A'), b = await create(bridge, 'cube', 'B');
    const observations = await readFields(bridge, [[a.hash, 'name'], [b.hash, 'param:size x']]);
    const writes = observations.map((item, i) => ({...item, value: i ? 220 : 'Changed name'}));
    if (fault === 'late-invalid-value') writes[1].value = 0;
    else if (fault === 'stale-revision') writes[1].revision += 99;
    else writes[1].epoch = 'not-the-current-document';
    await rejectedWithoutMutation(bridge, 'fields.write', {writes}, /dimension|revision|epoch|conflict/i);
  });
}
register('fields.canonical-noop-has-no-history', 'P2', 'W4F-08', async bridge => {
  const part = await create(bridge, 'cube', 'Same name');
  const observations = await readFields(bridge, [[part.hash, 'name'], [part.hash, 'visible']]);
  const before = await fingerprint(bridge);
  await call(bridge, 'fields.write', {writes: observations});
  unchanged(before, await fingerprint(bridge), 'Writing unchanged field values is a no-op');
});
for (const kind of ['hash', 'share']) {
  register('fields.' + kind + '-root-and-owner-values', 'P1', 'fields-persistence', async bridge => {
    const part = await create(bridge, 'cube', 'Owner ' + SPECIAL);
    const requests = [];
    for (const entity of [null, part.hash]) {
      for (const [name, values] of [['число', {numValue: -0.0009765625}],
        ['bool', {boolValue: true}], ['text', {value: LONG_TEXT}]]) {
        const key = {name, ...(entity ? {entity} : {})};
        await call(bridge, 'fields.write', {...key, ...values});
        requests.push(key);
      }
    }
    const before = [];
    for (const key of requests) before.push(await call(bridge, 'fields.read', key));
    await roundtrip(bridge, kind);
    const after = [];
    for (const key of requests) after.push(await call(bridge, 'fields.read', key));
    const stripRev = items => items.map(({name, kind: k, value}) => ({name, kind: k, value}));
    same(stripRev(after), stripRev(before), 'All root/object custom values and types must survive ' + kind);
    for (const item of after) {
      requireThat(Number.isInteger(item.rev) && item.rev >= 1,
        'Reopened field must carry a valid runtime CAS revision token', item);
    }
    same((await call(bridge, 'fields.read', {owner: part.hash, field: 'name'})).value, 'Owner ' + SPECIAL,
      'Canonical name survives alongside custom fields');
  });
}

register('docs.crud-long-unicode-and-local-history', 'P1', 'docs-positive', async bridge => {
  const empty = await call(bridge, 'docs.get');
  const sceneDepth = (await history(bridge)).undoDepth;
  await call(bridge, 'docs.create', {text: LONG_TEXT, version: empty.version});
  let doc = await call(bridge, 'docs.get');
  same(doc.text, LONG_TEXT, 'Doc create is byte/string exact');
  const info = await call(bridge, 'docs.inspect');
  same(info.bytes, Buffer.byteLength(LONG_TEXT), 'Doc reports UTF-8 bytes');
  same(info.utf16Units, LONG_TEXT.length, 'Doc reports UTF-16 code units, including astral characters');
  const updated = SPECIAL + LONG_TEXT;
  await call(bridge, 'docs.update', {text: updated, version: doc.version});
  doc = await call(bridge, 'docs.get');
  same(doc.text, updated, 'Doc update is exact');
  await call(bridge, 'docs.delete', {version: doc.version});
  same((await call(bridge, 'docs.get')).text, '', 'Doc deletion clears text');
  for (const expected of [updated, LONG_TEXT, '']) {
    await call(bridge, 'doc.undo');
    same((await call(bridge, 'docs.get')).text, expected, 'Doc local Undo restores complete text');
  }
  for (const expected of [LONG_TEXT, updated, '']) {
    await call(bridge, 'doc.redo');
    same((await call(bridge, 'docs.get')).text, expected, 'Doc local Redo restores complete text');
  }
  same((await history(bridge)).undoDepth, sceneDepth, 'Doc uses its documented independent local history');
});
register('docs.utf16-range-replace-and-stale-cas', 'P1', 'docs-positive', async bridge => {
  const text = 'A😀Б / e\u0301 / </script>\n' + LONG_TEXT;
  await call(bridge, 'docs.create', {text, version: (await call(bridge, 'docs.get')).version});
  const before = await call(bridge, 'docs.get');
  await call(bridge, 'docs.replace', {start: 1, end: 3, expected: '😀', text: '🚀', version: before.version});
  same((await call(bridge, 'docs.get')).text, 'A🚀' + text.slice(3), 'UTF-16 offsets replace one complete astral character');
  const searches = await call(bridge, 'docs.search', {query: '</script>'});
  same(searches[0].offset, text.indexOf('</script>'), 'Doc search uses UTF-16 offsets');
  await rejectedWithoutMutation(bridge, 'docs.update', {text: 'Stale write', version: before.version}, /CAS|version/i);
  const current = await call(bridge, 'docs.get');
  await rejectedWithoutMutation(bridge, 'docs.replace',
    {start: 1, end: 2, expected: '', text: 'split', version: current.version}, /surrogate|range/i);
  await rejectedWithoutMutation(bridge, 'docs.replace',
    {start: 0, end: 1, expected: 'wrong', text: 'changed', version: current.version}, /mismatch/i);
});
for (const kind of ['hash', 'share']) {
  register('docs.' + kind + '-long-unicode-markdown', 'P1', 'docs-persistence', async bridge => {
    await call(bridge, 'docs.create', {text: LONG_TEXT, version: (await call(bridge, 'docs.get')).version});
    await roundtrip(bridge, kind);
    same((await call(bridge, 'docs.get')).text, LONG_TEXT, 'Full Markdown survives ' + kind);
    const info = await call(bridge, 'docs.inspect');
    same(info.bytes, Buffer.byteLength(LONG_TEXT), 'UTF-8 length survives');
    same(info.utf16Units, LONG_TEXT.length, 'UTF-16 length survives');
  });
}

function opaqueRecord(id = DATA_ID, text = LONG_TEXT) {
  return {id, revision: 0, name: SPECIAL, kind: 'opaque', refs: [],
    payload: {format: 'frame.w4f.data', version: 1, data: {text, flags: [true, false, null], precise: 0.125}}};
}
for (const scope of ['root', 'entity']) {
  register('authorData.canonical-crud-and-history.' + scope, 'P1', 'author-positive', async bridge => {
    const owner = scope === 'root' ? 'scene' : (await create(bridge, 'cube', 'AuthorData owner')).hash;
    const initial = await author(bridge, owner), depth = (await history(bridge)).undoDepth;
    await replaceAuthor(bridge, owner, [opaqueRecord()]);
    const created = await author(bridge, owner);
    same(created.data.records[0].payload, opaqueRecord().payload, 'AuthorData create preserves typed Unicode payload');
    same((await history(bridge)).undoDepth, depth + 1, 'AuthorData create is one Undo');
    await undo(bridge); same((await author(bridge, owner)).data, initial.data, 'Undo create restores envelope');
    await redo(bridge); same((await author(bridge, owner)).data, created.data, 'Redo create restores envelope');
    await replaceAuthor(bridge, owner, [opaqueRecord(DATA_ID, SPECIAL), opaqueRecord(OTHER_ID, 'second')]);
    const updated = await author(bridge, owner);
    same(updated.data.records.length, 2, 'AuthorData update adds a second record');
    await undo(bridge); same((await author(bridge, owner)).data, created.data, 'Undo update restores envelope');
    await redo(bridge); same((await author(bridge, owner)).data, updated.data, 'Redo update restores envelope');
    await replaceAuthor(bridge, owner, []);
    same((await author(bridge, owner)).data.records, [], 'Deleting records empties envelope');
    await undo(bridge); same((await author(bridge, owner)).data, updated.data, 'Undo deletion restores both records');
    await redo(bridge); same((await author(bridge, owner)).data.records, [], 'Redo deletion clears records');
  });
}
for (const fault of ['late-invalid-record', 'stale-revision', 'wrong-epoch']) {
  register('authorData.atomic-rejection.' + fault, 'P1', 'author-positive', async bridge => {
    await replaceAuthor(bridge, 'scene', [opaqueRecord()]);
    const current = await author(bridge);
    const args = {owner: 'scene', expected: {epoch: current.epoch, revision: current.data.revision},
      records: [opaqueRecord(DATA_ID, 'changed'), opaqueRecord(OTHER_ID, 'second')]};
    if (fault === 'late-invalid-record') args.records.push({id: '', kind: 'opaque', payload: {}});
    else if (fault === 'stale-revision') args.expected.revision += 99;
    else args.expected.epoch = 'stale-document';
    await rejectedWithoutMutation(bridge, 'authorData.replace', args, /record|revision|epoch|conflict/i);
  });
}
register('authorData.deleted-id-cannot-be-reused', 'P1', 'W4F-09', async bridge => {
  await replaceAuthor(bridge, 'scene', [opaqueRecord()]);
  await replaceAuthor(bridge, 'scene', []);
  const current = await author(bridge);
  await rejectedWithoutMutation(bridge, 'authorData.replace', {
    owner: 'scene', expected: {epoch: current.epoch, revision: current.data.revision},
    records: [opaqueRecord(DATA_ID, 'Unrelated new record reusing a retired identity')]
  });
});
register('authorData.remove-uses-unified-history', 'P1', 'W4F-10', async bridge => {
  await replaceAuthor(bridge, 'scene', [opaqueRecord()]);
  const before = (await author(bridge)).data, depth = (await history(bridge)).undoDepth;
  await call(bridge, 'authorData.remove', {id: DATA_ID});
  same((await author(bridge)).data.records, [], 'Remove deletes live record');
  const h = await history(bridge);
  requireThat(h.undoDepth === depth + 1, 'authorData.remove must join chronological Undo', {beforeDepth: depth, after: h});
  await undo(bridge); same((await author(bridge)).data, before, 'Undo restores removed record');
  await redo(bridge); same((await author(bridge)).data.records, [], 'Redo removes record');
});
for (const kind of ['hash', 'share']) {
  register('authorData.' + kind + '-opaque-payloads-root-and-owner', 'P1', 'author-persistence', async bridge => {
    const part = await create(bridge, 'cube', 'Owner');
    await replaceAuthor(bridge, 'scene', [opaqueRecord()]);
    await replaceAuthor(bridge, part.hash, [opaqueRecord(DATA_ID, SPECIAL)]);
    const before = [(await author(bridge)).data, (await author(bridge, part.hash)).data];
    await roundtrip(bridge, kind);
    same([(await author(bridge)).data, (await author(bridge, part.hash)).data], before,
      'Owner-scoped identity and opaque JSON payloads survive ' + kind);
  });
  register('authorData.' + kind + '-typed-reference-preservation', 'P1', 'W4F-11', async bridge => {
    const part = await create(bridge, 'cube', 'Bound owner');
    const record = opaqueRecord();
    record.refs = [{kind: 'object', owner: part.hash}, {kind: 'field', owner: part.hash, field: 'visible'},
      {kind: 'record', owner: 'scene', id: OTHER_ID}];
    await replaceAuthor(bridge, 'scene', [record, opaqueRecord(OTHER_ID, 'Dependency')]);
    const expected = (await author(bridge)).data.records.find(item => item.id === DATA_ID).refs;
    same(expected, record.refs, 'Refs must be accepted before export');
    await roundtrip(bridge, kind);
    same((await author(bridge)).data.records.find(item => item.id === DATA_ID).refs, expected,
      'Typed object/field/record refs must survive ' + kind);
  });
  register('authorData.' + kind + '-source-payload-remains-typed', 'P1', 'W4F-12', async bridge => {
    const part = await create(bridge, 'cube', 'Selector owner');
    await replaceAuthor(bridge, 'scene', selectorRecords(part.hash));
    const before = (await author(bridge)).data.records.find(item => item.id === SOURCE_ID);
    await roundtrip(bridge, kind);
    const after = (await author(bridge)).data.records.find(item => item.id === SOURCE_ID);
    same(after.payload, before.payload, 'ESM source payload must remain an object with language and text');
    same(after.name, before.name, 'Source metadata must survive');
  });
}

function validateObj(bytes) {
  const text = bytes.toString('utf8');
  const positions = [], uvs = [], normals = [], faces = [];
  for (const line of text.split(/\r?\n/)) {
    const [tag, ...parts] = line.trim().split(/\s+/);
    if (['v', 'vt', 'vn'].includes(tag)) {
      const values = parts.map(Number);
      requireThat(values.length >= (tag === 'vt' ? 2 : 3) && values.every(Number.isFinite),
        'OBJ coordinates must be finite', {line});
      (tag === 'v' ? positions : tag === 'vt' ? uvs : normals).push(values);
    } else if (tag === 'f') {
      requireThat(parts.length >= 3, 'OBJ face must have at least three corners', {line});
      faces.push(parts.map(corner => corner.split('/').map(value => value === '' ? null : Number(value))));
    }
  }
  requireThat(positions.length > 12 && faces.length > 12, 'OBJ must contain the assembled surfaces',
    {vertices: positions.length, faces: faces.length});
  for (const face of faces) for (const corner of face) {
    requireThat(corner[0] !== null && corner.length <= 3, 'OBJ corner must reference a vertex', {corner});
    corner.forEach((value, i) => {
      if (value === null) return;
      const count = [positions.length, uvs.length, normals.length][i];
      requireThat(Number.isInteger(value) && value !== 0 && Math.abs(value) <= count,
        'OBJ indices must reference existing arrays', {corner, count, component: i});
    });
  }
  requireThat(uvs.length > 0 && normals.length > 0, 'OBJ includes UVs and normals');
  return {vertices: positions.length, faces: faces.length, uv: uvs.length, normals: normals.length};
}
function validateGlb(bytes) {
  same(bytes.subarray(0, 4).toString('ascii'), 'glTF', 'GLB magic');
  same(bytes.readUInt32LE(4), 2, 'GLB version');
  same(bytes.readUInt32LE(8), bytes.length, 'GLB declared file length');
  const chunks = [];
  for (let offset = 12; offset < bytes.length;) {
    requireThat(offset + 8 <= bytes.length, 'GLB chunk header is in bounds', {offset});
    const length = bytes.readUInt32LE(offset), type = bytes.readUInt32LE(offset + 4);
    requireThat(length % 4 === 0 && offset + 8 + length <= bytes.length, 'GLB chunk is aligned/in bounds', {offset, length});
    chunks.push({type, data: bytes.subarray(offset + 8, offset + 8 + length)});
    offset += 8 + length;
  }
  same(chunks[0]?.type, 0x4e4f534a, 'First GLB chunk is JSON');
  const gltf = JSON.parse(chunks[0].data.toString('utf8').trim());
  const binary = chunks.find(chunk => chunk.type === 0x004e4942)?.data;
  same(gltf.asset.version, '2.0', 'glTF asset version');
  requireThat(binary && gltf.buffers?.length === 1, 'GLB uses its embedded binary buffer');
  requireThat(gltf.buffers[0].byteLength <= binary.length &&
    binary.length - gltf.buffers[0].byteLength < 4, 'GLB buffer/padding length is valid');
  for (const view of gltf.bufferViews || []) {
    requireThat(view.buffer === 0 && (view.byteOffset || 0) >= 0 && view.byteLength >= 0 &&
      (view.byteOffset || 0) + view.byteLength <= gltf.buffers[0].byteLength,
    'GLB bufferView stays in binary bounds', view);
  }
  const componentBytes = {5120: 1, 5121: 1, 5122: 2, 5123: 2, 5125: 4, 5126: 4};
  const components = {SCALAR: 1, VEC2: 2, VEC3: 3, VEC4: 4, MAT4: 16};
  function accessor(index) {
    const value = gltf.accessors?.[index], view = gltf.bufferViews?.[value?.bufferView];
    requireThat(value && view && componentBytes[value.componentType] && components[value.type] &&
      Number.isInteger(value.count) && value.count > 0, 'GLB accessor is defined', {index, value});
    const itemSize = componentBytes[value.componentType] * components[value.type];
    const stride = view.byteStride || itemSize, offset = value.byteOffset || 0;
    requireThat(stride >= itemSize && offset >= 0 &&
      offset + (value.count - 1) * stride + itemSize <= view.byteLength,
    'GLB accessor range is valid', {index, value, view});
    return {value, stride, offset: (view.byteOffset || 0) + offset};
  }
  let triangles = 0, primitiveCount = 0, uvPrimitives = 0, materialPrimitives = 0;
  for (const mesh of gltf.meshes || []) for (const primitive of mesh.primitives || []) {
    primitiveCount++;
    same(primitive.mode ?? 4, 4, 'Workflow exports triangle primitives');
    const positions = accessor(primitive.attributes.POSITION);
    same(positions.value.type, 'VEC3', 'Position accessor is VEC3');
    same(positions.value.componentType, 5126, 'Position accessor uses Float32');
    for (let i = 0; i < positions.value.count; i++)
      for (let axis = 0; axis < 3; axis++)
        requireThat(Number.isFinite(binary.readFloatLE(positions.offset + i * positions.stride + axis * 4)),
          'GLB position is finite', {i, axis});
    if (primitive.indices !== undefined) {
      const indices = accessor(primitive.indices);
      same(indices.value.type, 'SCALAR', 'Index accessor is scalar');
      same(indices.value.count % 3, 0, 'Triangle index count is divisible by three');
      const reader = {5121: 'readUInt8', 5123: 'readUInt16LE', 5125: 'readUInt32LE'}[indices.value.componentType];
      requireThat(reader, 'GLB indices use an unsigned integer type', indices.value);
      for (let i = 0; i < indices.value.count; i++)
        requireThat(binary[reader](indices.offset + i * indices.stride) < positions.value.count,
          'GLB index is within POSITION accessor', {i});
      triangles += indices.value.count / 3;
    } else triangles += positions.value.count / 3;
    if (primitive.attributes.TEXCOORD_0 !== undefined) {
      uvPrimitives++;
      const uv = accessor(primitive.attributes.TEXCOORD_0);
      same(uv.value.count, positions.value.count, 'UV count matches positions');
      same(uv.value.type, 'VEC2', 'UV accessor is VEC2');
      same(uv.value.componentType, 5126, 'Native GLB UVs are Float32');
      for (let i = 0; i < uv.value.count; i++) for (let axis = 0; axis < 2; axis++)
        requireThat(Number.isFinite(binary.readFloatLE(uv.offset + i * uv.stride + axis * 4)),
          'GLB UV coordinate is finite', {i, axis});
    }
    const normal = accessor(primitive.attributes.NORMAL);
    same(normal.value.count, positions.value.count, 'Normal count matches positions');
    same(normal.value.type, 'VEC3', 'Normal accessor is VEC3');
    same(normal.value.componentType, 5126, 'Native GLB normals are Float32');
    for (let i = 0; i < normal.value.count; i++) for (let axis = 0; axis < 3; axis++)
      requireThat(Number.isFinite(binary.readFloatLE(normal.offset + i * normal.stride + axis * 4)),
        'GLB normal is finite', {i, axis});
    if (primitive.material !== undefined) {
      materialPrimitives++;
      requireThat(gltf.materials?.[primitive.material], 'GLB material binding resolves', primitive);
    }
  }
  requireThat(primitiveCount > 0 && triangles > 12 && uvPrimitives > 0 && materialPrimitives > 0,
    'GLB contains the assembled product, authored UVs and material bindings',
    {primitiveCount, triangles, uvPrimitives, materialPrimitives});
  return {meshes: gltf.meshes.length, primitives: primitiveCount, triangles, uvPrimitives, materialPrimitives};
}
function validateStep(bytes) {
  const text = bytes.toString('utf8');
  requireThat(text.startsWith('ISO-10303-21;') && /END-ISO-10303-21;\s*$/.test(text),
    'STEP Part 21 envelope must be complete');
  requireThat(/FILE_SCHEMA\s*\(/.test(text) && /\bDATA;/.test(text), 'STEP header/schema and DATA exist');
  // Ignore quoted STEP strings (including doubled quote escapes) before checking
  // entity references; human names are never interpreted as geometry addresses.
  const data = text.slice(text.indexOf('DATA;') + 5).replace(/'(?:''|[^'])*'/g, "''");
  const ids = [...data.matchAll(/#(\d+)\s*=/g)].map(match => Number(match[1]));
  const declared = new Set(ids);
  same(declared.size, ids.length, 'STEP entity IDs are unique');
  requireThat(ids.length > 50 && /(?:ADVANCED_FACE|FACE_SURFACE|FACETED_BREP|MANIFOLD_SOLID_BREP|SHELL_BASED_SURFACE_MODEL)/.test(data),
    'STEP contains actual surface/solid geometry', {entities: ids.length});
  const missing = [...new Set([...data.matchAll(/#(\d+)/g)].map(match => Number(match[1]))
    .filter(id => !declared.has(id)))];
  same(missing, [], 'Every STEP entity reference resolves');
  requireThat(!/\b(?:NaN|Infinity)\b/i.test(data), 'STEP geometry has no non-finite numeric literals');
  return {entities: ids.length};
}
async function checkWorkflow(bridge, ids) {
  const scene = await call(bridge, 'scene.inspect');
  same(scene.count, 12, 'Product contains its twelve authored entities');
  const byHash = new Map(scene.objects.map(item => [item.hash, item]));
  same(byHash.get(ids.assembly.hash).name, 'Parametric bracket / сборка', 'Unicode assembly name');
  for (const [child, parent] of [['profile', 'rib'], ['cage', 'cover'], ['plate', 'bracket'],
    ['cutter', 'bracket'], ['target', 'camera'], ['bracket', 'assembly'], ['repeat', 'assembly']])
    same(byHash.get(ids[child].hash).parent, ids[parent].hash, child + ' hierarchy binding');
  for (const name of ['plate', 'rib', 'cover', 'bracket', 'bolt'])
    requireThat(byHash.get(ids[name].hash).tags.some(tag => tag.kind === 'material' && tag.material === ids.paint.uid),
      name + ' retains its shared material');
  const mesh = await call(bridge, 'mesh.inspect', {id: ids.bracket.hash, topology: true});
  requireThat(mesh.triangleCount > 12 && mesh.closed && mesh.boundaryEdges === 0 && mesh.nonManifoldEdges === 0,
    'Boolean must publish a closed manifold, not merely a generator node', mesh.topology);
  near(Math.abs(mesh.topology.signedVolume), 80 * 12 * 40 - 20 * 12 * 10, 'Subtracted analytic volume in mm3', 0.1);
  const patch = await call(bridge, 'spline.inspect', {id: ids.cover.hash, cells: true});
  same(patch.isSurfacePatch, true, 'SplinePatch keeps its editable cage');
  same(patch.data.vertices, {v0: [0, 0, 0], v1: [20, 0, 0], v2: [20, 0, 15], v3: [0, 0, 15]},
    'SplinePatch source coordinates are exact');
  requireThat(byHash.get(ids.cover.hash).triangles > 0, 'SplinePatch actually tessellates');
  const uv = await call(bridge, 'uv.inspect', {id: ids.bracket.hash, includeTriangles: true, maxItems: 10000});
  requireThat(uv.hasUV && uv.hasAuthoredUv && uv.uvArea > 0, 'Boolean has real UV coordinates', uv);
  same(uv.triangles.length, uv.triangleCount, 'UV inspection covers every triangle');
  requireThat(uv.triangles.every(item => item.uv.flat().every(Number.isFinite)), 'Every exported UV is finite');
  const before = await exported(bridge), depth = await history(bridge);
  same((await splineParameters(before, ids.repeat.hash)).params.object, ids.rib.hash, 'Instance is bound to the Extrude source');
  same((await splineParameters(before, ids.target.hash)).params.object, ids.assembly.hash, 'Camera Target is bound to the assembly');
  const camera = (await splineParameters(before, ids.camera.hash)).params;
  for (const [key, expected] of [['resolution x', 640], ['resolution y', 480], ['samples', 8],
    ['fov', 50], ['environment', 'default']]) same(camera[key], expected, 'Camera ' + key);
  for (const [timeSec, x] of [[0, 0], [0.5, 17.5], [1, 35]]) {
    const sampled = await call(bridge, 'animation.sampleTransforms', {ids: [ids.repeat.hash], timeSec});
    near(sampled.items[0].matrix[12], x, 'Animated instance position in mm');
    requireThat(sampled.items[0].matrix.every(Number.isFinite), 'Animated matrix remains finite');
  }
  requireThat(before.equals(await exported(bridge)), 'Animation sampling restores authored scene bytes');
  same(await history(bridge), depth, 'Animation sampling is read-only');
  return {entities: scene.count, booleanTriangles: mesh.triangleCount, uvTriangles: uv.triangleCount};
}
register('workflow.assembled-product-geometry-bindings-animation', 'P1', 'workflow-positive', async bridge => {
  return checkWorkflow(bridge, await validBatch(bridge));
});
for (const format of ['hash', 'obj', 'glb', 'step']) {
  register('workflow.export.' + format, 'P1', 'workflow-export', async bridge => {
    const ids = await validBatch(bridge);
    const before = await fingerprint(bridge);
    const bytes = await exported(bridge, format);
    unchanged(before, await fingerprint(bridge), 'Export ' + format + ' must preserve authoring and history');
    let structure;
    if (format === 'obj') structure = validateObj(bytes);
    else if (format === 'glb') structure = validateGlb(bytes);
    else if (format === 'step') structure = validateStep(bytes);
    // Re-import into the isolated bridge to exercise the actual native reader.
    // This is an application round-trip, not an independent CAD certification.
    await call(bridge, 'scene.open', {name: 'Product / изделие.' + format, base64: bytes.toString('base64url')});
    const opened = await call(bridge, 'scene.inspect');
    requireThat(opened.count > 0 && opened.stats.triangles > 0, 'Export reopens as real geometry', opened.stats);
    if (format === 'hash') {
      same(opened.count, 12, 'HASH keeps authoring hierarchy');
      structure = await checkWorkflow(bridge, ids);
    }
    return {format, bytes: bytes.length, sha256: sha256(bytes), structure, reopenedTriangles: opened.stats.triangles};
  });
}
register('workflow.hash-preserves-parametric-float64-bits', 'P2', 'W4F-14', async bridge => {
  const ids = await validBatch(bridge);
  const before = await exported(bridge);
  const original = await splineParameters(before, ids.profile.hash);
  await call(bridge, 'scene.open', {name: 'Product.hash', base64: before.toString('base64url')});
  const after = await exported(bridge);
  const restored = await splineParameters(after, ids.profile.hash);
  same(restored, original, 'HASH reload must preserve authored Float64 parameter bits, independently of record order/compression');
});
register('workflow.all-undo-to-empty-all-redo-exact-exports', 'P1', 'workflow-history', async bridge => {
  const empty = await exported(bridge);
  await validBatch(bridge);
  const finalHistory = await history(bridge);
  same(finalHistory.undoDepth, 25, 'Full workflow has exactly twenty-five Undo steps');
  const finalBytes = {};
  for (const format of ['hash', 'obj', 'glb', 'step']) finalBytes[format] = await exported(bridge, format);
  for (let i = 25; i > 0; i--) {
    await undo(bridge);
    const h = await history(bridge);
    same([h.undoDepth, h.redoDepth], [i - 1, 26 - i], 'Every Undo moves exactly one history entry');
  }
  same((await call(bridge, 'scene.inspect')).count, 0, 'All Undo returns to zero entities');
  requireThat(empty.equals(await exported(bridge)), 'All Undo returns byte-exact empty authoring');
  const emptyHistory = await history(bridge);
  same((await raw(bridge, 'edit.history', {action: 'undo'})).ok, false, 'Undo boundary rejects without mutation');
  same(await history(bridge), emptyHistory, 'Empty Undo does not change history');
  for (let i = 0; i < 25; i++) {
    await redo(bridge);
    const h = await history(bridge);
    same([h.undoDepth, h.redoDepth], [i + 1, 24 - i], 'Every Redo moves exactly one history entry');
  }
  same(await history(bridge), finalHistory, 'Redo restores the complete history metadata');
  const results = {};
  for (const format of ['hash', 'obj', 'glb', 'step']) {
    const replay = await exported(bridge, format);
    requireThat(replay.equals(finalBytes[format]), 'All Redo must reproduce exact ' + format + ' bytes',
      {format, before: sha256(finalBytes[format]), after: sha256(replay)});
    results[format] = {bytes: replay.length, sha256: sha256(replay)};
  }
  return {undoSteps: 25, redoSteps: 25, exports: results};
});
register('workflow.full-redo-restores-exact-selection', 'P2', 'W4F-13', async bridge => {
  await validBatch(bridge);
  const before = (await call(bridge, 'scene.inspect')).selection;
  for (let i = 0; i < 25; i++) await undo(bridge);
  for (let i = 0; i < 25; i++) await redo(bridge);
  const after = (await call(bridge, 'scene.inspect')).selection;
  // GUIDs remain stable; EntityId generations legitimately change on recreation.
  same(after, before, 'Complete Redo must restore selection without selecting every restored creation');
});

async function run() {
  if (options.help) {
    console.log('Usage: node tests/pro-w4f-scene-control-ai-e2e.mjs ' +
      '[--binary=PATH] [--case=substring] [--json=PATH] [--timeout-ms=65000] [--list]\n' +
      'FRAME_NATIVE_CORE_BRIDGE overrides discovery. --case can be repeated (OR).\n' +
      'Failures are strict; missing bridge exits 2, contract failures exit 1.\n' +
      'No GPU/window qualification. Results are printed live; --json is optional.');
    return;
  }
  const selected = cases.filter(item => !options.filters.length || options.filters.some(filter => item.id.includes(filter)));
  if (!selected.length) throw Error('No cases match --case filters: ' + options.filters.join(', '));
  if (options.list) {
    for (const item of selected) console.log(item.id + ' [' + item.severity + ' / ' + item.issue + ']');
    console.log(selected.length + ' cases');
    return;
  }
  let jsonPath;
  if (options.json) {
    jsonPath = resolve(options.json);
    const rel = relative(ROOT, jsonPath);
    requireThat(rel.startsWith('..' + (process.platform === 'win32' ? '\\' : '/')) || isAbsolute(rel),
      '--json must be outside this repository; this task permits only the suite and report');
  }
  const binary = await findBridge();
  // Verify a real process/handshake first. Missing/unlaunchable binary is a
  // setup failure, never dozens of spurious passing/skipped contract results.
  const probe = await connectNativeBridge({executable: binary, repoRoot: ROOT, timeoutMs: options.timeoutMs});
  const schemaCount = probe.listTools().length;
  const probeClose = await probe.close();
  requireThat(probeClose.code === 0 && !probeClose.protocolError, 'Bridge handshake must close cleanly', probeClose);
  const report = {
    suite: 'pro-w4f-scene-control-ai-e2e',
    scope: 'real native CPU core; no DX12/GPU/GUI/window/DOM qualification',
    startedAt: new Date().toISOString(), sourceCommit: git('rev-parse', 'HEAD'),
    sourceStatus: git('status', '--short'), platform: process.platform, arch: process.arch,
    node: process.version, executable: binary, executableSha256: sha256(await readFile(binary)),
    testSha256: sha256(await readFile(TEST_PATH)), schemaCount,
    sourceSha256: {}, cases: []
  };
  for (const path of ['index.html', 'tests/native-bridge.mjs', 'tests/hash-codec-fixture.mjs',
    'native/src/editor/frame_ai_bridge.cpp', 'native/src/editor/frame_ai_tools.cpp',
    'native/src/editor/command_bus.cpp', 'native/src/scene/scene_store.cpp', 'native/src/scene/scene_data.hpp',
    'native/src/io/hash_codec.cpp', 'native/tests/frame_core_bridge.cpp'])
    report.sourceSha256[path] = sha256(await readFile(join(ROOT, path)));
  console.log('Frame W4F: ' + selected.length + ' cases; ' + process.platform + ' ' + process.arch +
    '; Node ' + process.version + '; source ' + report.sourceCommit);
  console.log('Bridge: ' + binary + ' (' + schemaCount + ' native command schemas)');
  console.log('Strict requested rollback; no expected-failure allowances and no skipped cases.');
  const started = performance.now();
  for (const test of selected) {
    const start = performance.now();
    let bridge, error, evidence, stderr = '';
    try {
      bridge = await connectNativeBridge({
        executable: binary, repoRoot: ROOT, timeoutMs: options.timeoutMs,
        onStderr: text => {stderr = (stderr + text).slice(-4096);}
      });
      evidence = await test.run(bridge);
    } catch (caught) {
      error = caught;
    } finally {
      if (bridge) {
        const closed = await bridge.close();
        if (closed.code !== 0 || closed.protocolError) {
          error ??= new ContractFailure('Bridge failed/crashed during case shutdown', closed);
          evidence = {caseEvidence: evidence, process: closed};
        }
      }
    }
    const result = {
      id: test.id, severity: test.severity, issue: test.issue, status: error ? 'FAIL' : 'PASS',
      durationMs: Math.round((performance.now() - start) * 1000) / 1000,
      ...(error ? {message: error.message, evidence: error.evidence ?? evidence,
        ...(stderr ? {stderr: stderr.trim()} : {})} : evidence === undefined ? {} : {evidence})
    };
    report.cases.push(result);
    console.log(result.status + ' ' + result.id + ' (' + result.durationMs + ' ms)' +
      (error ? ': ' + compact(error.message, 500) : ''));
    if (error && result.evidence) console.log('  ' + compact(result.evidence, 1800));
  }
  const failures = report.cases.filter(item => item.status === 'FAIL');
  report.summary = {
    total: report.cases.length, passed: report.cases.length - failures.length,
    failed: failures.length, skipped: 0, durationMs: Math.round(performance.now() - started),
    failingIssueIds: [...new Set(failures.map(item => item.issue))].sort(),
    severity: Object.fromEntries(['P0', 'P1', 'P2'].map(severity =>
      [severity, failures.filter(item => item.severity === severity).length]))
  };
  const changedInputs = [];
  for (const [path, hash] of Object.entries(report.sourceSha256))
    if (sha256(await readFile(join(ROOT, path))) !== hash) changedInputs.push(path);
  if (sha256(await readFile(binary)) !== report.executableSha256) changedInputs.push(binary);
  if (sha256(await readFile(TEST_PATH)) !== report.testSha256) changedInputs.push(TEST_PATH);
  report.inputIntegrity = {unchanged: changedInputs.length === 0, changedInputs};
  requireThat(!changedInputs.length, 'Inputs changed while tests were running; rerun against stable sources', {changedInputs});
  console.log('SUMMARY ' + JSON.stringify(report.summary));
  if (jsonPath) {
    await mkdir(dirname(jsonPath), {recursive: true});
    await writeFile(jsonPath, JSON.stringify(report, null, 2) + '\n');
    console.log('JSON ' + jsonPath);
  }
  process.exitCode = failures.length ? 1 : 0;
}

run().catch(error => {
  console.error('SETUP ERROR: ' + error.message);
  if (error.evidence) console.error(compact(error.evidence, 1500));
  process.exitCode = 2;
});
