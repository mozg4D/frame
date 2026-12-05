#!/usr/bin/env node
/**
 * Web / native material and lighting contract audit. Node >= 22, no npm install.
 *
 *   node tests/pro-w4d-materials-lighting-parity.mjs
 *   FRAME_NATIVE_CORE_BRIDGE=/absolute/frame_core_bridge node tests/pro-w4d-materials-lighting-parity.mjs
 *   node tests/pro-w4d-materials-lighting-parity.mjs --bridge=C:/Frame/native/build/cpu/Release/frame_core_bridge.exe
 *   node tests/pro-w4d-materials-lighting-parity.mjs --json=/tmp/frame-w4d.json
 *
 * Exit 0: every requested contract passed. Exit 1: a real failure or runner error.
 * Exit 2: incomplete qualification with no failures (e.g. unavailable bridge).
 * Existing discrepancies are assertions, never expected failures or a baseline
 * exemption. Source/numerical checks are NOT GPU or rendered-pixel validation.
 * This suite creates its own in-memory scenes in an isolated CPU bridge process.
 * It writes no files unless --json is supplied; it does not modify production.
 */
import assert from 'node:assert/strict';
import * as fs from 'node:fs/promises';
import * as path from 'node:path';
import * as vm from 'node:vm';
import * as crypto from 'node:crypto';
import {execFileSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {connectNativeBridge} from './native-bridge.mjs';
import {H} from './hash-codec-fixture.mjs';

const root = fileURLToPath(new URL('../', import.meta.url));
const suitePath = 'tests/pro-w4d-materials-lighting-parity.mjs';
class CoverageGap extends Error {
  constructor(message) { super(message); this.name = 'CoverageGap'; }
}

function parseOptions(argv) {
  const options = {section: 'all', verbose: false, staticOnly: false};
  for (const arg of argv) {
    if (arg === '--help' || arg === '-h') options.help = true;
    else if (arg === '--verbose') options.verbose = true;
    else if (arg === '--static-only') options.staticOnly = true;
    else if (arg.startsWith('--bridge=') || arg.startsWith('--binary=')) options.bridge = arg.slice(arg.indexOf('=') + 1);
    else if (arg.startsWith('--json=')) options.json = arg.slice(7);
    else if (arg.startsWith('--section=')) options.section = arg.slice(10);
    else throw new Error('Unknown argument: ' + arg);
  }
  assert(['all', 'presets', 'shaders', 'bridge'].includes(options.section), 'Invalid --section; use all|presets|shaders|bridge');
  if ('bridge' in options) assert(options.bridge, '--bridge needs a path');
  if ('json' in options) assert(options.json, '--json needs a path');
  return options;
}

async function walkFiles(directory, depth = Infinity) {
  const output = [];
  for (const entry of (await fs.readdir(directory, {withFileTypes: true})).sort((a, b) => a.name.localeCompare(b.name, 'en'))) {
    const full = path.join(directory, entry.name);
    if (entry.isFile()) output.push(full);
    else if (entry.isDirectory() && depth > 0) output.push(...await walkFiles(full, depth - 1));
  }
  return output;
}

const sha256 = bytes => crypto.createHash('sha256').update(bytes).digest('hex');
const relativePath = full => path.relative(root, full).split(path.sep).join('/');

async function discoverBridge(options) {
  // An explicit choice must either run or fail. Never silently replace it with a
  // different binary, since doing so would invalidate the caller's provenance.
  const explicit = options.bridge || process.env.FRAME_NATIVE_CORE_BRIDGE;
  if (explicit) {
    const full = path.resolve(explicit);
    assert((await fs.stat(full)).isFile(), 'Explicit bridge is not a file: ' + full);
    await fs.access(full, process.platform === 'win32' ? fs.constants.R_OK : fs.constants.X_OK);
    return full;
  }
  const names = process.platform === 'win32' ? ['frame_core_bridge.exe', 'frame_core_bridge'] : ['frame_core_bridge', 'frame_core_bridge.exe'];
  const directories = [
    'native/build/cpu', 'native/build/cpu/Release', 'native/build/cpu/RelWithDebInfo',
    'native/build/RelWithDebInfo', 'native/build/Release', 'native/build',
    'native/build/cpu/Debug', 'native/build/Debug', 'build/cpu', 'build'
  ];
  const candidates = directories.flatMap(dir => names.map(name => path.join(root, dir, name)));
  // Custom CMake configurations under native/build also work, with a bounded
  // directory walk instead of searching arbitrary disks or using shell lookup.
  try { candidates.push(...(await walkFiles(path.join(root, 'native/build'), 3)).filter(file => names.includes(path.basename(file)))); }
  catch (error) { if (error.code !== 'ENOENT') throw error; }
  for (const dir of (process.env.PATH || '').split(path.delimiter).filter(Boolean)) {
    for (const name of names) candidates.push(path.resolve(dir, name));
  }
  for (const full of new Set(candidates)) {
    // A PE executable cannot run in an ordinary Linux CPU audit.
    if (process.platform !== 'win32' && full.endsWith('.exe')) continue;
    try {
      if (!(await fs.stat(full)).isFile()) continue;
      await fs.access(full, process.platform === 'win32' ? fs.constants.R_OK : fs.constants.X_OK);
      return full;
    } catch (error) { if (!['ENOENT', 'EACCES', 'ENOTDIR'].includes(error.code)) throw error; }
  }
  throw new CoverageGap('frame_core_bridge not found. Build native CPU core, or set FRAME_NATIVE_CORE_BRIDGE / --bridge. No mock is substituted.');
}

async function readSources() {
  const required = [
    'AGENTS.md', 'native/AGENTS.md', 'index.html',
    'native/src/scene/material.hpp', 'native/src/scene/scene_store.cpp', 'native/src/scene/scene_store.hpp',
    'native/src/render/material_system.cpp', 'native/src/render/material_system.hpp',
    'native/src/render/visbuf_renderer.cpp', 'native/src/render/visbuf_renderer.hpp', 'native/src/render/dxr_pathtracer.cpp',
    'native/src/ui/editor_ui.cpp', 'native/src/ui/svg_icons.hpp',
    'native/src/editor/command_bus.cpp', 'native/src/editor/frame_ai_tools.cpp',
    'native/src/editor/frame_ai_bridge.cpp', 'native/src/io/hash_codec.cpp',
    'native/CMakeLists.txt', 'native/tests/CMakeLists.txt', 'native/tests/frame_core_bridge.cpp',
    'tests/native-bridge.mjs', 'tests/hash-codec-fixture.mjs', suitePath
  ];
  const shaders = (await walkFiles(path.join(root, 'native/shaders'))).filter(file => file.endsWith('.slang')).map(relativePath);
  const files = [...new Set([...required, ...shaders])].sort();
  const sources = {}, identities = {};
  for (const file of files) {
    const bytes = await fs.readFile(path.join(root, file));
    sources[file] = bytes.toString('utf8');
    identities[file] = {sha256: sha256(bytes), bytes: bytes.length};
  }
  for (const file of await walkFiles(path.join(root, 'textures'))) {
    const bytes = await fs.readFile(file);
    identities[relativePath(file)] = {sha256: sha256(bytes), bytes: bytes.length};
  }
  return {sources, identities};
}

function errorDetails(error) {
  const detail = {name: error?.name || 'Error', message: String(error?.message ?? error)};
  for (const field of ['code', 'actual', 'expected', 'operator', 'envelope']) {
    if (error?.[field] !== undefined) detail[field] = error[field];
  }
  if (error?.stack) detail.location = error.stack.split('\n').slice(1, 5).map(line => line.trim());
  return detail;
}

async function main() {
  const options = parseOptions(process.argv.slice(2));
  if (options.help) {
    console.log('Frame Web/native materials-lighting audit\n' +
      '  --bridge=<path>      explicit CPU bridge (or FRAME_NATIVE_CORE_BRIDGE)\n' +
      '  --json=<path>        optional machine-readable report; default writes no files\n' +
      '  --section=all|presets|shaders|bridge  focused diagnostic run (default all)\n' +
      '  --static-only        do not start bridge; runtime coverage is BLOCKED\n' +
      '  --verbose            print every passing check as well as failures\n' +
      'Exit codes: 0 pass, 1 failures, 2 blocked without failures. No GPU qualification.');
    return;
  }
  const report = {
    schemaVersion: 1, suite: 'pro-w4d-materials-lighting-parity', started: new Date().toISOString(),
    runtime: {node: process.version, platform: process.platform, arch: process.arch},
    scope: options.section, staticOnly: options.staticOnly, status: 'BLOCKED',
    qualification: {
      sources: 'Actual Web and native source contracts, extracted tables and numerical counterexamples.',
      bridge: 'Real portable C++ CommandBus/SceneStore; native HASH decoded by the actual Web FrameHash codec.',
      gpu: 'NOT RUN: Windows WIC/DX12/DXR, WebGPU execution, rendered pixels and hardware performance require a separate hardware run.'
    },
    inventory: {}, checks: []
  };
  let section = 'setup', api = null, identities = null;
  const seen = new Set();
  const check = async (id, severity, label, fn, evidence = []) => {
    assert(!seen.has(id), 'Duplicate check id: ' + id); seen.add(id);
    assert(['P0', 'P1', 'P2'].includes(severity), 'Invalid severity: ' + severity);
    const start = performance.now();
    const result = {id, section, severity, label, status: 'PASS', evidence};
    try {
      if (section === 'bridge' && id !== 'bridge/availability' && api && !api.healthy()) {
        throw new CoverageGap('An earlier failure terminated the real bridge; this scenario was not executed.');
      }
      const observed = await fn();
      if (observed !== undefined) {
        result.observed = observed;
        if (Array.isArray(observed?.evidence)) result.evidence = [...new Set([...evidence, ...observed.evidence])];
      }
    } catch (error) {
      result.status = error instanceof CoverageGap ? 'BLOCKED' : 'FAIL';
      result.error = errorDetails(error);
    }
    result.ms = Math.round((performance.now() - start) * 1000) / 1000;
    report.checks.push(result);
    if (options.verbose || result.status !== 'PASS') {
      console.log(`[${result.status}] ${id} (${severity}) ${label}`);
      if (result.error) console.log('  ' + result.error.message.split('\n').slice(0, 7).join('\n  '));
    }
    return result.status === 'PASS';
  };
  try {
    const read = await readSources(); identities = read.identities;
    report.sources = identities;
    try { report.commit = execFileSync('git', ['rev-parse', 'HEAD'], {cwd: root, encoding: 'utf8'}).trim(); }
    catch { report.commit = null; }
    const ctx = {sources: read.sources, check, assert, root, inventory: report.inventory, CoverageGap};
    const runSection = async (name, action) => {
      section = name;
      const before = report.checks.length;
      console.log(`[section] ${name}`);
      try { await action(); }
      catch (error) { await check(`runner/${name}`, 'P1', 'Section must complete without a parser or infrastructure error', () => { throw error; }); }
      const counts = {PASS: 0, FAIL: 0, BLOCKED: 0};
      for (const result of report.checks.slice(before)) counts[result.status]++;
      console.log(`[section] ${name}: ${counts.PASS} pass, ${counts.FAIL} fail, ${counts.BLOCKED} blocked`);
    };
    if (['all', 'presets'].includes(options.section)) await runSection('presets', () => auditPresetsAndTextures(ctx));
    if (['all', 'shaders'].includes(options.section)) await runSection('shaders', () => auditShaders(ctx));
    if (['all', 'bridge'].includes(options.section)) await runSection('bridge', async () => {
      if (options.staticOnly) throw new CoverageGap('--static-only requested: bridge scenarios were not executed.');
      let executable;
      const ready = await check('bridge/availability', 'P1', 'A real frame_core_bridge is available and responds to listTools', async () => {
        executable = await discoverBridge(options);
        report.bridge = {executable, sha256: sha256(await fs.readFile(executable))};
        api = await connectNativeBridge({executable, repoRoot: root, timeoutMs: 30000,
          onStderr: text => process.stderr.write(text)});
        assert(api.healthy(), 'CPU bridge failed during startup');
        const tools = await api.listTools();
        assert(Array.isArray(tools) && tools.length > 0, 'Bridge must expose its real tool registry');
        report.bridge.tools = tools.length;
      });
      if (ready) await auditBridgeMaterials({...ctx, api, H});
    });
  } catch (error) {
    await check('runner/setup', 'P1', 'Required sources and test infrastructure are readable', () => { throw error; });
  } finally {
    section = 'verification';
    if (api) await check('bridge/clean-shutdown', 'P1', 'Bridge exits cleanly after all scenarios', async () => {
      report.bridge.cleanup = await api.close();
      assert.equal(report.bridge.cleanup.code, 0);
      assert(!report.bridge.cleanup.protocolError, report.bridge.cleanup.protocolError);
      assert.equal(sha256(await fs.readFile(report.bridge.executable)), report.bridge.sha256, 'Bridge binary changed during audit');
    });
    if (identities) await check('sources/stable', 'P1', 'Audited source bytes are unchanged during the run', async () => {
      const after = await readSources();
      assert.deepEqual(after.identities, identities, 'Source drift invalidates this run');
    });
    report.finished = new Date().toISOString();
    report.summary = {total: report.checks.length, PASS: 0, FAIL: 0, BLOCKED: 0, failuresByPriority: {P0: 0, P1: 0, P2: 0}};
    for (const result of report.checks) {
      report.summary[result.status]++;
      if (result.status === 'FAIL') report.summary.failuresByPriority[result.severity]++;
    }
    report.status = report.summary.FAIL ? 'FAIL' : report.summary.BLOCKED ? 'BLOCKED' : 'PASS';
    console.log(JSON.stringify({status: report.status, summary: report.summary, commit: report.commit, scope: report.scope}, null, 2));
    if (options.json) {
      const output = path.resolve(options.json);
      // Protect audited production and test inputs from an accidental output path.
      assert(!identities?.[relativePath(output)], '--json must not overwrite an audited source');
      await fs.mkdir(path.dirname(output), {recursive: true});
      await fs.writeFile(output, JSON.stringify(report, null, 2) + '\n');
      console.log('JSON report: ' + output);
    }
    process.exitCode = report.status === 'PASS' ? 0 : report.status === 'FAIL' ? 1 : 2;
  }
}

// Source-shape changes fail closed instead of silently reducing coverage.

function ptBlock(s, anchor, open = '{', close = '}') {
  const at = typeof anchor === 'number' ? anchor : s.indexOf(anchor);
  if (at < 0) throw Error(`Missing source anchor: ${anchor}`);
  const begin = s.indexOf(open, at); let depth = 0, quote = '', escaped = false, line = false, comment = false;
  if (begin < 0) throw Error(`Missing ${open} after ${anchor}`);
  for (let i = begin; i < s.length; i++) {
    const c = s[i], next = s[i + 1];
    if (line) { if (c === '\n') line = false; continue; }
    if (comment) { if (c === '*' && next === '/') { comment = false; i++; } continue; }
    if (quote) { if (escaped) escaped = false; else if (c === '\\') escaped = true; else if (c === quote) quote = ''; continue; }
    if (c === '"' || c === "'" || c === '`') { quote = c; continue; }
    if (c === '/' && next === '/') { line = true; i++; continue; }
    if (c === '/' && next === '*') { comment = true; i++; continue; }
    if (c === open) depth++;
    if (c === close && --depth === 0) return s.slice(begin, i + 1);
  }
  throw Error(`Unterminated ${open} after ${anchor}`);
}
function ptNumber(s) {
  const t = s.trim().replace(/[fu]$/i, '');
  if (!/^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?$/i.test(t)) throw Error(`Unsupported number: ${s}`);
  const n = Number(t); if (!Number.isFinite(n)) throw Error(`Nonfinite number: ${s}`); return n;
}
function ptNoComments(s) { return s.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, ''); }
function ptParseNormalSources(html, cpp, header) {
  const webBlock = ptBlock(html, 'const FrameNormalMaps='), webTable = JSON.parse(ptBlock(webBlock, 'const presets='));
  const settings = ptBlock(webBlock, 'function settings('), literal = ptBlock(settings, 'p={').replace(/,\s*\.\.\.presets\[key\]\s*\}$/, '}');
  if (!/^[\s\w.,:+\-{}\[\]]+$/.test(literal)) throw Error('Unsupported settings literal');
  const webDefaults = JSON.parse(JSON.stringify(vm.runInNewContext(`(${literal})`, Object.create(null), {timeout: 1000})));
  if (Object.keys(webDefaults).sort().join() !== 'bands,denoise,feature,gamma,mode,strength') throw Error('Web defaults schema changed');
  const nativeDefaults = {}, declarations = ptNoComments(ptBlock(header, 'struct NormalMapPreset')).slice(1, -1);
  const rest = declarations.replace(/\b(f32|u32|bool)\s+(\w+)\s*(?:\[(\d+)\])?\s*=\s*([^;]+);/g, (all, type, key, size, value) => {
    if (key in nativeDefaults) throw Error(`Duplicate default: ${key}`);
    if (size) { if (!/^\{[\s\S]*\}$/.test(value.trim())) throw Error(`Missing array initializer: ${key}`); nativeDefaults[key] = value.trim().slice(1, -1).split(',').map(ptNumber); if (nativeDefaults[key].length !== +size) throw Error(`Array size: ${key}`); }
    else if (type === 'bool') { if (!/^(true|false)$/.test(value.trim())) throw Error(`Invalid bool: ${key}`); nativeDefaults[key] = value.trim() === 'true'; }
    else nativeDefaults[key] = ptNumber(value);
    return '';
  });
  if (rest.trim() || Object.keys(nativeDefaults).sort().join() !== 'bands,feature,gamma,hasRange,mode,rangeMax,rangeMin,strength') throw Error('Unparsed native defaults/schema');
  const nativeLookup = ptBlock(cpp, 'MaterialSystem::NormalMapPreset MaterialSystem::lookupNormalMapPreset('), nativeTable = {};
  const body = ptNoComments(ptBlock(nativeLookup, 'switch (idx)')).slice(1, -1);
  const remainder = body.replace(/case\s+(\d+)\s*:([\s\S]*?)\bbreak\s*;/g, (all, index, assignments) => {
    const key = `tex-${index.padStart(2, '0')}`, p = structuredClone(nativeDefaults), seen = new Set();
    if (key in nativeTable) throw Error(`Duplicate case: ${index}`);
    const unused = assignments.replace(/p\.(\w+)(?:\[(\d+)\])?\s*=\s*(true|false|[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?[fu]?)\s*;/g, (statement, name, slot, value) => {
      const address = `${name}:${slot ?? ''}`;
      if (!(name in p) || seen.has(address)) throw Error(`Unknown/duplicate assignment: ${key}.${address}`); seen.add(address);
      const v = value === 'true' ? true : value === 'false' ? false : ptNumber(value);
      if (slot !== undefined) { if (!Array.isArray(p[name]) || +slot >= p[name].length) throw Error(`Invalid array slot: ${key}.${address}`); p[name][+slot] = v; }
      else p[name] = v; return '';
    });
    if (unused.trim()) throw Error(`Unparsed case ${index}: ${unused.trim()}`);
    nativeTable[key] = {...p, range: p.hasRange ? [p.rangeMin, p.rangeMax] : null}; return '';
  }).replace(/default\s*:\s*break\s*;/g, '');
  if (remainder.trim()) throw Error(`Unparsed native switch: ${remainder.trim()}`);
  return {webBlock, webTable, webDefaults, nativeDefaults, nativeTable, nativeLookup, settings};
}
function ptCrc32(bytes) {
  let crc = 0xffffffff;
  for (const byte of bytes) { crc ^= byte; for (let i = 0; i < 8; i++) crc = (crc >>> 1) ^ ((crc & 1) ? 0xedb88320 : 0); }
  return (crc ^ 0xffffffff) >>> 0;
}
function ptImageHeader(b, extension, assert) {
  assert.ok(b.length > 0, 'Empty image'); const ext = extension.toLowerCase();
  if (ext === '.webp') {
    assert.ok(b.length >= 20, 'Truncated WebP header'); assert.equal(b.toString('ascii', 0, 4), 'RIFF'); assert.equal(b.toString('ascii', 8, 12), 'WEBP');
    assert.equal(b.readUInt32LE(4) + 8, b.length, 'RIFF size mismatch');
    let offset = 12, width = 0, height = 0, images = 0; const chunks = [];
    while (offset < b.length) {
      assert.ok(offset + 8 <= b.length, 'Truncated WebP chunk');
      const kind = b.toString('ascii', offset, offset + 4), size = b.readUInt32LE(offset + 4), data = offset + 8;
      assert.ok(data + size + (size & 1) <= b.length, `Truncated WebP ${kind}`); chunks.push(kind);
      if (kind === 'VP8X') { assert.equal(size, 10); width = 1 + b.readUIntLE(data + 4, 3); height = 1 + b.readUIntLE(data + 7, 3); }
      else if (kind === 'VP8 ') {
        assert.ok(size >= 10); assert.equal(b[data] & 1, 0); assert.equal(b.subarray(data + 3, data + 6).toString('hex'), '9d012a');
        const w = b.readUInt16LE(data + 6) & 0x3fff, h = b.readUInt16LE(data + 8) & 0x3fff; assert.ok(w > 0 && h > 0);
        if (!width) { width = w; height = h; } images++;
      } else if (kind === 'VP8L') {
        assert.ok(size >= 5); assert.equal(b[data], 0x2f); const bits = b.readUInt32LE(data + 1); assert.equal(bits >>> 29, 0);
        if (!width) { width = (bits & 0x3fff) + 1; height = ((bits >>> 14) & 0x3fff) + 1; } images++;
      } else if (kind === 'ANMF') { assert.ok(size >= 16); images++; }
      offset = data + size + (size & 1);
    }
    assert.equal(offset, b.length); assert.ok(images > 0 && width > 0 && height > 0, 'Missing WebP image/dimensions'); return {format: 'WebP', width, height, chunks};
  }
  if (ext === '.png') {
    assert.ok(b.length >= 33); assert.equal(b.subarray(0, 8).toString('hex'), '89504e470d0a1a0a');
    let offset = 8, width = 0, height = 0, imageBytes = 0, ended = false; const chunks = [];
    while (offset < b.length) {
      assert.ok(offset + 12 <= b.length); const size = b.readUInt32BE(offset), kind = b.toString('ascii', offset + 4, offset + 8), data = offset + 8;
      assert.ok(data + size + 4 <= b.length); assert.equal(ptCrc32(b.subarray(offset + 4, data + size)), b.readUInt32BE(data + size), `Bad ${kind} CRC`);
      if (!chunks.length) { assert.equal(kind, 'IHDR'); assert.equal(size, 13); }
      if (kind === 'IHDR') {
        assert.equal(chunks.length, 0); width = b.readUInt32BE(data); height = b.readUInt32BE(data + 4);
        assert.ok(width > 0 && height > 0 && width <= 0x7fffffff && height <= 0x7fffffff);
        const legalDepths = {0:[1,2,4,8,16], 2:[8,16], 3:[1,2,4,8], 4:[8,16], 6:[8,16]};
        assert.ok(legalDepths[b[data + 9]]?.includes(b[data + 8]), 'Illegal PNG color type / bit depth');
        assert.equal(b[data + 10], 0); assert.equal(b[data + 11], 0); assert.ok(b[data + 12] <= 1);
      }
      if (kind === 'IDAT') imageBytes += size; chunks.push(kind); offset = data + size + 4;
      if (kind === 'IEND') { assert.equal(size, 0); ended = true; break; }
    }
    assert.ok(ended && imageBytes > 0); assert.equal(offset, b.length); return {format: 'PNG', width, height, chunks};
  }
  if (ext === '.jpg' || ext === '.jpeg') {
    assert.ok(b.length >= 4); assert.equal(b.readUInt16BE(0), 0xffd8); assert.equal(b.readUInt16BE(b.length - 2), 0xffd9);
    let offset = 2, width = 0, height = 0; const frames = new Set([0xc0, 0xc1, 0xc2, 0xc3, 0xc5, 0xc6, 0xc7, 0xc9, 0xca, 0xcb, 0xcd, 0xce, 0xcf]);
    while (offset < b.length - 2) {
      assert.equal(b[offset++], 0xff); while (offset < b.length && b[offset] === 0xff) offset++;
      assert.ok(offset < b.length); const marker = b[offset++]; if (marker === 0xd9) break;
      if (marker === 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
      assert.ok(offset + 2 <= b.length); const size = b.readUInt16BE(offset); assert.ok(size >= 2 && offset + size <= b.length);
      if (frames.has(marker)) { assert.ok(size >= 8); height = b.readUInt16BE(offset + 3); width = b.readUInt16BE(offset + 5); }
      offset += size; if (marker === 0xda) break;
    }
    assert.ok(width > 0 && height > 0, 'Missing JPEG SOF dimensions'); return {format: 'JPEG', width, height};
  }
  throw Error(`Unsupported image extension: ${extension}`);
}
async function ptWalkFiles(folder, rootDir, seen = new Set()) {
  const real = await fs.realpath(folder), relative = path.relative(rootDir, real);
  if (relative.startsWith('..') || path.isAbsolute(relative) || seen.has(real)) throw Error(`Unsafe/cyclic texture folder: ${folder}`); seen.add(real);
  const result = [];
  for (const entry of (await fs.readdir(folder, {withFileTypes: true})).sort((a, b) => a.name.localeCompare(b.name))) {
    const file = path.join(folder, entry.name), stat = entry.isSymbolicLink() ? await fs.stat(file) : entry;
    if (stat.isDirectory()) result.push(...await ptWalkFiles(file, rootDir, seen));
    else if (stat.isFile()) result.push(file); else throw Error(`Unsupported texture entry: ${file}`);
  }
  return result;
}
async function auditPresetsAndTextures(ctx) {
  const {sources, check, assert, root, inventory} = ctx;
  const html = sources['index.html'], cpp = sources['native/src/render/material_system.cpp'], header = sources['native/src/render/material_system.hpp'];
  const icons = sources['native/src/ui/svg_icons.hpp'], editor = sources['native/src/ui/editor_ui.cpp'];
  const presetEvidence = ['index.html:FrameNormalMaps', 'native/src/render/material_system.hpp:NormalMapPreset', 'native/src/render/material_system.cpp:lookupNormalMapPreset'];
  let parsed;
  await check('normal.presets.parse', 'P1', 'Parse all Web/native preset definitions and source defaults without ignored syntax', () => { parsed = ptParseNormalSources(html, cpp, header); }, presetEvidence);
  if (parsed) {
    const {webTable, webDefaults, nativeTable, webBlock} = parsed, names = Object.keys(webTable), nativeNames = Object.keys(nativeTable);
    inventory.normalPresets = {webCount: names.length, nativeCount: nativeNames.length, modes: ['Luma', 'ChromaSat', 'MorphBevel', 'FeatureRelief'], rows: []};
    await check('normal.presets.names', 'P1', 'Exactly the same complete tex-01..tex-32 preset name set', () => {
      const expected = Array.from({length: 32}, (_, i) => `tex-${String(i + 1).padStart(2, '0')}`); assert.deepEqual(names.sort(), expected); assert.deepEqual(nativeNames.sort(), expected);
    }, presetEvidence);
    await check('normal.presets.mode-enum', 'P1', 'Native mode meanings match Web kernel branch definitions', () => {
      assert.match(header, /0\s*=\s*Luma\s*,\s*1\s*=\s*ChromaSat\s*,\s*2\s*=\s*MorphBevel\s*,\s*3\s*=\s*FeatureRelief/);
      assert.match(html, /if\s*\(s\.mode\s*==\s*1u\)\s*\{\s*h\s*=\s*max/);
      assert.match(webBlock, /if\s*\(p\.mode\s*===\s*2\)\s*for\s*\(const\s+m\s+of\s+\[1,-1\]\)/);
      assert.match(html, /if\s*\(s\.mode\s*==\s*3u\)\s*\{\s*h\s*=\s*smoothstep/);
    }, presetEvidence);
    for (const name of [...new Set([...names, ...nativeNames])].sort()) {
      const w = webTable[name] && {...webDefaults, ...webTable[name], range: webTable[name].range ?? null}, n = nativeTable[name];
      inventory.normalPresets.rows.push({name, web: w, native: n});
      await check(`normal.preset.${name}.schema`, 'P1', `${name}: schema and finite parameter domains`, () => {
        assert.ok(w && n, `Missing ${name}`); assert.ok(Object.keys(webTable[name]).every(k => ['strength', 'mode', 'gamma', 'range', 'bands', 'feature'].includes(k)), 'Uncompared Web preset field');
        for (const p of [w, n]) {
          assert.ok(Number.isInteger(p.mode) && p.mode >= 0 && p.mode <= 3); assert.ok(Number.isFinite(p.gamma) && p.gamma > 0);
          assert.ok(Number.isFinite(p.strength) && p.strength >= 0); assert.equal(p.bands.length, 3); assert.equal(p.feature.length, 4); assert.ok([...p.bands, ...p.feature].every(Number.isFinite));
          if (p.range !== null) { assert.equal(p.range.length, 2); assert.ok(p.range.every(Number.isFinite) && p.range[1] > p.range[0]); }
        }
      }, presetEvidence);
      const fields = [['strength', null], ['mode', null], ['gamma', null], ['range', null], ...[0, 1, 2].map(i => ['bands', i]), ...[0, 1, 2, 3].map(i => ['feature', i])];
      for (const [field, index] of fields) await check(`normal.preset.${name}.${field}${index === null ? '' : `.${index}`}`, 'P1', `${name}: ${field}${index === null ? '' : `[${index}]`} parity`, () => {
        assert.ok(w && n, `Missing ${name}`); assert.deepEqual(index === null ? n[field] : n[field][index], index === null ? w[field] : w[field][index]);
      }, presetEvidence);
    }
  }
  let webCatalog, nativeCatalog, files;
  const catalogEvidence = ['index.html:textureFiles', 'native/src/ui/svg_icons.hpp:kBuiltinTextureFiles', 'native/src/ui/editor_ui.cpp:Textures Library'];
  await check('textures.catalog.parse', 'P1', 'Read Web/native catalogs and verify both UI consumers', () => {
    webCatalog = JSON.parse(ptBlock(html, 'const textureFiles', '[', ']')); const literal = ptBlock(icons, 'kBuiltinTextureFiles');
    nativeCatalog = [...literal.matchAll(/"(?:\\.|[^"\\])*"/g)].map(m => JSON.parse(m[0]));
    assert.equal(literal.replace(/"(?:\\.|[^"\\])*"/g, '').replace(/[{},\s]/g, ''), '', 'Unparsed native catalog'); assert.ok(webCatalog.every(s => typeof s === 'string'));
    assert.match(editor, /for\s*\(\s*const\s+char\s*\*\s*fname\s*:\s*kBuiltinTextureFiles\s*\)/); assert.match(editor, /state\.texturesRootDir\s*\/\s*fname/); assert.match(html, /textureCard\('textures\/'\s*\+\s*name\s*,/);
  }, catalogEvidence);
  await check('textures.inventory.walk', 'P1', 'Recursively enumerate the complete textures directory', async () => {
    const dir = await fs.realpath(path.join(root, 'textures')); files = await ptWalkFiles(dir, dir); assert.ok(files.length > 0, 'Empty texture library');
  }, ['textures/']);
  if (files) {
    inventory.textures = {fileCount: files.length, totalBytes: 0, formats: {}, entries: [], headerValidationOnly: true};
    for (const file of files) {
      const name = path.relative(root, file).split(path.sep).join('/');
      await check(`textures.file.${name}`, 'P1', `${name}: readable, nonempty image with a complete container header`, async () => {
        const real = await fs.realpath(file), rootDir = await fs.realpath(path.join(root, 'textures')), relative = path.relative(rootDir, real); assert.ok(!relative.startsWith('..') && !path.isAbsolute(relative), 'Texture symlink escapes library');
        const bytes = await fs.readFile(file), info = ptImageHeader(bytes, path.extname(file), assert);
        inventory.textures.totalBytes += bytes.length; inventory.textures.formats[info.format] = (inventory.textures.formats[info.format] || 0) + 1; inventory.textures.entries.push({path: name, bytes: bytes.length, ...info});
      }, [name]);
    }
  }
  if (webCatalog && nativeCatalog) {
    await check('textures.catalog.parity', 'P1', 'Identical ordered 32-filename catalogs without duplicate names', () => {
      assert.equal(webCatalog.length, 32); assert.equal(nativeCatalog.length, 32); assert.equal(new Set(webCatalog).size, webCatalog.length); assert.equal(new Set(nativeCatalog).size, nativeCatalog.length); assert.deepEqual(nativeCatalog, webCatalog);
    }, catalogEvidence);
    if (parsed) await check('textures.catalog.presets', 'P1', 'Each texture has one preset and every preset has an asset', () => {
      const keys = webCatalog.map(f => { const m = /^(tex-\d{2})\.[A-Za-z0-9]+\.(?:webp|png|jpe?g)$/i.exec(f); assert.ok(m, `Unexpected filename: ${f}`); return m[1]; }); assert.deepEqual(keys.sort(), Object.keys(parsed.webTable).sort());
    }, catalogEvidence);
    for (const [engine, catalog] of [['web', webCatalog], ['native', nativeCatalog]]) for (const filename of catalog) await check(`textures.reference.${engine}.${filename}`, 'P1', `${engine}: catalog link resolves to ${filename}`, async () => {
      assert.ok(!/[/\\]/.test(filename), 'Filename contains separators'); const stat = await fs.stat(path.join(root, 'textures', filename)); assert.ok(stat.isFile() && stat.size > 0);
    }, catalogEvidence);
    if (files) await check('textures.inventory.catalog-closure', 'P2', 'Every texture is cataloged; no stale/orphaned/case-colliding names', () => {
      const disk = files.map(f => path.relative(path.join(root, 'textures'), f).split(path.sep).join('/')).sort(); assert.deepEqual(disk, [...webCatalog].sort()); assert.equal(new Set(disk.map(s => s.toLowerCase())).size, disk.length, 'Windows filename collision');
    }, ['textures/', ...catalogEvidence]);
  }
  for (const [source, text] of [['index.html', html], ['native/src/ui/editor_ui.cpp', editor]]) {
    const refs = [...new Set([...text.matchAll(/(["'`])(?:\.\/)?(textures\/[A-Za-z0-9_./-]+\.(?:webp|png|jpe?g))(?:[?#][^"'`]*)?\1/gi)].map(m => m[2]))];
    for (const ref of refs) await check(`textures.literal.${source}.${ref}`, 'P1', `${source}: literal image link ${ref} is valid`, async () => { const stat = await fs.stat(path.join(root, ref)); assert.ok(stat.isFile() && stat.size > 0); }, [source, ref]);
  }
  // Source-level algorithm checks: these do not execute WIC/DX12 or certify pixel parity.
  const evidence = ['index.html:frame-normal-map-kernel', 'index.html:FrameNormalMaps', 'native/src/render/material_system.cpp:generateDerivedNormalMapRgba8'];
  let kernel, generator;
  await check('normal.generator.extract', 'P1', 'Locate both derived-normal implementations', () => {
    const m = html.match(/<script\s+id="frame-normal-map-kernel"\s+type="text\/plain">([\s\S]*?)<\/script>/); assert.ok(m);
    kernel = ptNoComments(m[1]); generator = ptNoComments(ptBlock(cpp, 'bool MaterialSystem::generateDerivedNormalMapRgba8('));
  }, evidence);
  if (kernel && generator && parsed) {
    await check('normal.generator.range-floor', 'P1', 'Same minimum range-normalization span', () => {
      const w = kernel.match(/max\(s\.range\.y\s*-\s*s\.range\.x\s*,\s*([\d.eE+-]+)\)/), n = generator.match(/std::max\(rMax\s*-\s*rMin\s*,\s*([\d.eE+-]+)f\)/); assert.ok(w && n, 'Unsupported normalization formula'); assert.equal(ptNumber(n[1]), ptNumber(w[1]));
    }, evidence);
    await check('normal.generator.normal-y', 'P1', 'Same OpenGL +Y convention for derived normal maps', () => {
      const w = kernel.match(/normalize\(vec3f\(-g\.x\s*\*\s*s\.strength\s*,\s*([+-]?)g\.y\s*\*\s*s\.strength\s*\*\s*s\.ySign\s*,\s*1\.0\)\)/);
      const n = generator.match(/const\s+f64\s+nx\s*=\s*-static_cast<f64>\(g\.x\)\s*\*\s*scale\s*,\s*ny\s*=\s*([+-]?)static_cast<f64>\(g\.y\)\s*\*\s*scale\s*;/);
      assert.ok(w && n, 'Unsupported normal formula'); assert.match(parsed.webBlock, /f\[16\]\s*=\s*1\s*;/); assert.equal(n[1] === '-' ? -1 : 1, w[1] === '-' ? -1 : 1);
      assert.match(generator, /std::hypot\(nx,\s*ny,\s*1\.0\)/);
    }, evidence);
    await check('normal.generator.alpha-analysis', 'P1', 'Range analysis excludes zero-alpha pixels consistently', () => {
      assert.match(ptBlock(parsed.webBlock, 'function analyze('), /if\s*\(bytes\[i\s*\+\s*3\]\)/);
      assert.match(generator, /colorImg\.pixels\[at\s*\*\s*4u?\s*\+\s*3u?\]/, 'Native range analysis missing alpha channel read');
      assert.match(generator, /if\s*\(\s*std::lround\(alpha\s*\*\s*255\.0f\)\s*==\s*0\s*\)\s*continue\s*;/, 'Native quantiles must exclude fully transparent pixels');
    }, evidence);
    await check('normal.generator.denoise', 'P1', 'Native implements the bilateral denoise parameter/stage', () => {
      assert.equal(parsed.webDefaults.denoise, 0.85); assert.match(kernel, /h\s*=\s*mix\(center,\s*h\s*\/\s*total,\s*s\.denoise\)/); assert.match(generator, /\bdenoise\b/, 'Native omits bilateral denoise');
    }, evidence);
    await check('normal.generator.band-model', 'P1', 'Same three-band frequency response', () => {
      assert.match(kernel, /s\.bands\.x\s*\*\s*\(g0-g1\)\s*\+\s*s\.bands\.y\s*\*\s*\(g1-g3\)\s*\+\s*s\.bands\.z\s*\*\s*\(g3-g5\)/);
      const absolute = /scharrGrad\(h0,\s*ix,\s*iy,\s*1,\s*gx,\s*gy\);\s*dx\s*\+=\s*gx\s*\*\s*b0/.test(generator) && /const\s+f32\s+scale\s*=\s*effStrength\s*\/\s*bandSum/.test(generator);
      assert.equal(absolute, false, 'Native sums normalized absolute Scharr gradients; Web subtracts mip-gradient bands');
      assert.match(generator, /(?:g0\s*-\s*g1|gradient0\s*-\s*gradient1)/, 'Unrecognized replacement band model; audit source adapter');
    }, evidence);
    for (const [index, label, swizzle] of [[2, 'bevel-radius', 'z'], [3, 'microdetail', 'w']]) await check(`normal.generator.feature.${label}`, 'P1', `Feature ${label} participates in both generators`, () => {
      assert.ok(kernel.includes(`s.feature.${swizzle}`)); assert.match(generator, new RegExp(`preset\\.feature\\[${index}\\]`), `Native ignores feature[${index}]`);
    }, evidence);
    await check('normal.generator.morphology', 'P1', 'MorphBevel includes morphology and distance-based bevel in both engines', () => {
      assert.match(parsed.webBlock, /dispatch\('morphology'/); assert.match(parsed.webBlock, /dispatch\('distance'/); assert.match(parsed.webBlock, /dispatch\('bevel'/);
      assert.match(generator, /\bmorpholog(?:y|ical)\b/i, 'Native mode >= 2 applies only smooth threshold without morphology/distance bevel');
    }, evidence);
    await check('normal.generator.small-image-wrap', 'P0', 'Source-derived blur coordinates remain within 1..8 pixel dimensions', () => {
      const wrapBody = ptBlock(generator, 'const auto wrap =');
      const m = wrapBody.match(/return\s+static_cast<u32>\(([^;]+)\);/); assert.ok(m, 'Unsupported wrap expression');
      const expression = m[1].replace(/\bperiod\b/g, 'size').replace(/\bcoordinate\b/g, 'c');
      assert.ok(/^[\s()+%*/a-zA-Z0-9-]+$/.test(expression));
      assert.ok([...expression.matchAll(/[A-Za-z]\w*/g)].every(t => ['c', 'size'].includes(t[0])));
      const fn = vm.runInNewContext(`((c,size) => (${expression}) >>> 0)`, Object.create(null), {timeout: 1000});
      const failures = [];
      for (let d = 1; d <= 8; d++) for (let c = -16; c <= 16; c++) {
        const actual = fn(c, d);
        if (actual >= d) failures.push({dimension: d, coordinate: c, actual});
      }
      inventory.normalWrapFailures = failures; assert.equal(failures.length, 0, `Out-of-bounds samples from extracted arithmetic: ${JSON.stringify(failures.slice(0, 8))}`);
    }, evidence);
    await check('normal.preset.path-lookup', 'P2', 'Same preset path boundaries, digit count and occurrence', () => {
      assert.ok(parsed.settings.includes('String(path).match(/(?:^|\\/)tex-\\d+/)'));
      const helper = ptNoComments(ptBlock(cpp, 'u32 normalMapPresetIndex('));
      assert.match(helper, /pathHint\.find\("tex-",\s*pos\)/);
      assert.match(helper, /\(pos\s*==\s*0\s*\|\|\s*pathHint\[pos\s*-\s*1\]\s*==\s*'\/'\)/);
      assert.match(helper, /if\s*\(end\s*-\s*first\s*!=\s*2\)\s*return\s+0\s*;/);
      const nativeIndex = value => {
        let pos = 0;
        while ((pos = value.indexOf('tex-', pos)) !== -1) {
          const first = pos + 4;
          if ((pos === 0 || value[pos - 1] === '/') && first < value.length && value[first] >= '0' && value[first] <= '9') {
            let end = first + 1;
            while (end < value.length && value[end] >= '0' && value[end] <= '9') end++;
            if (end - first !== 2) return null;
            const n = Number(value.slice(first, end));
            return n >= 1 && n <= 32 ? `tex-${value.slice(first, end)}` : null;
          }
          pos = first;
        }
        return null;
      };
      const differences = [];
      for (const value of ['textures/tex-01.webp', 'textures/custom-tex-01.webp', 'textures/tex-010.webp', 'tex-01/tex-02.webp', 'textures/tex-99.webp']) {
        const wk = String(value).match(/(?:^|\/)tex-\d+/)?.[0].replace(/^\//, ''), nk = nativeIndex(value);
        const wa = wk in parsed.webTable ? wk : null, na = nk && nk in parsed.nativeTable ? nk : null;
        if (wa !== na) differences.push({path: value, web: wa, native: na});
      }
      inventory.normalLookupDifferences = differences; assert.deepEqual(differences, []);
    }, presetEvidence);
  }
}

// Source/numeric contracts only: this does not execute WGSL/DXIL or certify pixels.
async function auditShaders({ sources, check, assert }) {
  const W = 'index.html';
  const P = 'native/shaders/shared/frame_pbr.slang';
  const C = 'native/shaders/shared/frame_curvature.slang';
  const V = 'native/shaders/visbuf_lighting.slang';
  const S = 'native/shaders/visbuf_shade.slang';
  const D = 'native/shaders/dxr_pathtrace.slang';
  const M = 'native/src/scene/material.hpp';
  const MS = 'native/src/render/material_system.cpp';
  const R = 'native/src/render/visbuf_renderer.hpp';
  const numPattern = /[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?[fu]?/g;
  const src = file => { assert.equal(typeof sources[file], 'string', `Missing source: ${file}`); return sources[file]; };
  const strip = text => text.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
  const number = value => Number(value.replace(/[fu]$/, ''));
  const numbers = value => (value.match(numPattern) || []).map(number);
  const near = (a, b, label, eps = 1e-10) => assert.ok(Number.isFinite(a) && Number.isFinite(b) && Math.abs(a-b) <= eps * Math.max(1, Math.abs(a), Math.abs(b)), `${label}: Web=${a}, Native=${b}`);
  const arrNear = (a,b,label) => { assert.equal(a.length,b.length,`${label} length`); a.forEach((v,i)=>near(v,b[i],`${label}[${i}]`)); };
  function body(file, name) {
    const text = strip(src(file));
    const re = new RegExp('(?:^|\\n)[ \\t]*(?:(?:inline\\s+\\w+|std::array<[^>]+>|void|fn|(?:async\\s+)?function)\\s+)?' + name + '\\s*\\(', 'm');
    const m = re.exec(text); assert.ok(m, `Cannot locate ${file} ${name}`);
    const start = text.indexOf('{', m.index); assert.ok(start >= 0, `Missing body ${name}`);
    let depth = 1, quote = '', escaped = false;
    for(let i = start+1; i < text.length; i++) {
      const ch=text[i];
      if(quote) { if(escaped) escaped=false; else if(ch==='\\') escaped=true; else if(ch===quote) quote=''; continue; }
      if(ch==='"'||ch==="'"||ch==='`') {quote=ch;continue;}
      if(ch==='{') depth++; else if(ch==='}' && --depth===0) return text.slice(start,i+1);
    }
    assert.fail(`Unbalanced ${file} ${name}`);
  }
  const match = (text,re,label) => {const m=re.exec(text);assert.ok(m,`Unrecognized ${label}`);return m;};
  const scalar = (file,name,args,deps={}) => {
    let code = body(file,name).replace(/\b(?:float|f32|let|var)\s+(\w+)\s*=/g,'let $1 =').replace(/(\d(?:\.\d*)?(?:[eE][-+]?\d+)?)f\b/g,'$1');
    const helpers={max:Math.max,min:Math.min,sqrt:Math.sqrt,exp:Math.exp,log:Math.log,pow:Math.pow,abs:Math.abs,clamp:(v,a,b)=>Math.max(a,Math.min(b,v)),saturate:v=>Math.max(0,Math.min(1,v)),PI:Math.PI,FRAME_PI:Math.PI,...deps};
    return new Function(...Object.keys(helpers), `return function(${args.join(',')}) ${code}`)(...Object.values(helpers));
  };
  const evidence = (...items) => items.map(([file,anchor]) => {
      const text=src(file),at=text.indexOf(anchor);assert.ok(at>=0,`Missing evidence anchor ${file}: ${anchor}`);
    return `${file}:${text.slice(0,at).split('\n').length}`;
  });
  // Evidence anchors are stable symbols, not stale line numbers. They are resolved
  // within the check so missing symbols fail closed as test failures.
  async function run(id,severity,label,fn,anchors) {
    await check(id,severity,label,async()=>{const refs=evidence(...anchors);await fn();return {evidence:refs};},anchors.map(([f])=>f));
  }

  await run('shader.material-schema','P1','Canonical 20 material keys, 8 map slots, and optical defaults match',()=>{
    const keys=JSON.parse(match(src(W),/const frameMaterialKeys=(\[[^\n;]+\]);/,'Web material keys')[1].replace(/'/g,'"'));
    const fields=JSON.parse(match(src(W),/const frameMapFields=(\[[^\n;]+\]);/,'Web map fields')[1].replace(/'/g,'"'));
    const expected=['h','s','l','emm','rough','metal','opac','bump','opacityChannel','roughChannel','metalChannel','aoChannel','alphaMode','alphaCutoff','aoStrength','heightBump','normalY','ior','sss','sssRadius'];
    const nativeOrder=body(M,'toParamsArray').match(/return\s*\{([\s\S]*?)\}/)[1].replace(/static_cast<f64>\((\w+)\)/g,'$1').split(',').map(x=>x.trim()).filter(Boolean);
    assert.deepEqual(keys,expected); assert.deepEqual(nativeOrder,keys);
    assert.equal(fields.length,8);
    const slotBlock=match(src(M),/enum MaterialMapSlot\s*:\s*u32\s*\{([\s\S]*?)\};/,'native map enum')[1];
    const nativeSlots=[...slotBlock.matchAll(/kMap(\w+)\s*=\s*(\d+)/g)].map(x=>[x[1],+x[2]]);
    assert.deepEqual(nativeSlots,[['Color',0],['Opacity',1],['Emission',2],['MetalRough',3],['Rough',4],['Metal',5],['Normal',6],['Ao',7],['SlotCount',8]]);
    assert.deepEqual(fields,['colorAsset','opacityAsset','emissionAsset','metalRoughAsset','roughAsset','metalAsset','normalAsset','aoAsset']);
    const defaults=new Function(`return (${match(src(W),/const frameMaterialDefaults=(\{[^\n;]+\});/,'Web defaults')[1]});`)();
    for(const [key,val] of Object.entries(defaults)) {
      const native=+match(strip(src(M)),new RegExp('\\b(?:f64|u32)\\s+'+key+'\\s*=\\s*([-+\\d.]+)'),'native default '+key)[1];near(val,native,key);
    }
  },[[W,'const frameMaterialKeys='],[M,'struct MaterialRecord']]);

  await run('shader.fresnel-ggx','P1','Fresnel, total internal reflection, and GGX scalar kernels agree numerically',()=>{
    for(const file of [W,P]) {
      const dielectric=scalar(file,'fresnelDielectric',['cosI_in','etaI','etaT']);
      near(dielectric(1,1,1.5),0.04,`${file} normal-incidence IOR=1.5`);
      near(dielectric(.5,1.5,1),1,`${file} TIR`);
    }
    const fns=[['fresnelDielectric',['cosI_in','etaI','etaT']],['ggxD',['nh','a2']],['ggxLambda',['cosT','a2']]];
    for(const [name,args] of fns) {
      const wf=scalar(W,name,args),nf=scalar(P,name,args);
      for(const cos of [0,1e-5,.02,.1,.4,.7,.999,1]) for(const q of [1,1.01,1.33,1.5,2.4,4]) {
        const values=name==='fresnelDielectric'?[cos,1,q]:[cos,Math.max(.0004,(q-1)/3)**2];
        near(wf(...values),nf(...values),`${name} ${values}`);
        if(name==='fresnelDielectric') near(wf(cos,q,1),nf(cos,q,1),`${name} exiting ${cos},${q}`);
      }
    }
    for(const name of ['ggxG1','ggxG2']) {
      const args=name==='ggxG1'?['cosT','a2']:['nv','nl','a2'];
      const wf=scalar(W,name,args,{ggxLambda:scalar(W,'ggxLambda',['cosT','a2'])});
      const nf=scalar(P,name,args,{ggxLambda:scalar(P,'ggxLambda',['cosT','a2'])});
      for(const c of [.001,.03,.5,1])for(const rough of [.02,.1,.5,1])near(wf(...(args.length===2?[c,rough**4]:[c,.8,rough**4])),nf(...(args.length===2?[c,rough**4]:[c,.8,rough**4])),name);
    }
  },[[W,'fn fresnelDielectric('],[P,'inline float fresnelDielectric(']]);

  await run('shader.schlick','P1','Schlick fifth-power falloff executes identically from both shader bodies',()=>{
    function compile(file) {
      let code=body(file,'fresnelSchlick').replace(/\b(?:vec3f|float3)\(([^()]*)\)/g,(_,args)=>{
        const values=numbers(args);assert.ok(values.length===1||values.length===3,'uniform Schlick vector');
        values.forEach(v=>near(v,values[0],'Schlick uniform component'));return String(values[0]);
      }).replace(/\b(?:float3|float|let|var)\s+(\w+)\s*=/g,'let $1 =').replace(/(\d(?:\.\d*)?)f\b/g,'$1');
      return new Function('clamp','saturate',`return function(cosT,f0) ${code}`)((x,a,b)=>Math.max(a,Math.min(b,x)),x=>Math.max(0,Math.min(1,x)));
    }
    const w=compile(W),n=compile(P);
    for(const f0 of [0,.02,.04,.5,1])for(const cos of [-.1,0,.01,.25,.5,.75,.99,1,1.1]) {
      near(w(cos,f0),n(cos,f0),`Schlick ${cos}/${f0}`);
      near(w(cos,f0),f0+(1-f0)*Math.max(0,Math.min(1,1-cos))**5,`Schlick fifth-power identity ${cos}/${f0}`);
    }
  },[[W,'fn fresnelSchlick('],[P,'inline float3 fresnelSchlick(']]);

  await run('shader.agx','P1','AgX matrices, polynomial, exposure range, punchy look, and sRGB constants match',()=>{
    const parse=file=>{
      const b=body(file,file===W?'agxTonemap':'agxToneMap');
      const matrix=name=>{
        const nums=numbers(match(b,new RegExp(name+'\\s*=\\s*(?:mat3x3f|float3x3)\\(([\\s\\S]*?)\\)'),'AgX '+name)[1]);assert.equal(nums.length,9);
        return file===W?Array.from({length:9},(_,i)=>nums[(i%3)*3+Math.floor(i/3)]):nums;
      };
      const minEv=number(match(b,/minEv\s*=\s*([-\d.]+f?)/,'AgX minEV')[1]),maxEv=number(match(b,/maxEv\s*=\s*([-\d.]+f?)/,'AgX maxEV')[1]);
      const gamma=number(match(b,/pow\(v,\s*(?:vec3f|float3)\(([-\d.]+f?)/,'AgX look power')[1]);
      const saturation=number(match(b,/(?:mix|lerp)\((?:vec3f\(luma\)|float3\(luma,\s*luma,\s*luma\)),\s*v,\s*([-\d.]+f?)/,'AgX look saturation')[1]);
      assert.match(b,/v\s*=\s*log2\(v\)/);assert.match(b,/v\s*=\s*agxDefaultContrast\(v\)/);
      const expr=match(body(file,'agxDefaultContrast'),/return\s+([\s\S]*?);/,'AgX polynomial')[1].replace(/(\d(?:\.\d*)?)f\b/g,'$1');
      const polynomial=new Function('x',`const x2=x*x,x4=x2*x2;return ${expr};`);
      return {inset:matrix('inset'),outset:matrix('outset'),minEv,maxEv,gamma,saturation,polynomial};
    };
    const w=parse(W),n=parse(P);for(const field of ['inset','outset'])arrNear(w[field],n[field],field);
    const wl=numbers(match(body(W,'luminance'),/dot\(c,\s*vec3f\(([^)]+)\)/,'Web luminance')[1]);
    const nl=numbers(match(body(P,'frameLuminance'),/dot\(c,\s*float3\(([^)]+)\)/,'native luminance')[1]);arrNear(wl,nl,'luminance');
    for(const field of ['minEv','maxEv','gamma','saturation'])near(w[field],n[field],field);
    for(let i=0;i<=100;i++)near(w.polynomial(i/100),n.polynomial(i/100),'AgX contrast');
    const matrixMul=(m,v)=>[0,1,2].map(r=>m[r*3]*v[0]+m[r*3+1]*v[1]+m[r*3+2]*v[2]);
    const clamp=v=>Math.max(0,Math.min(1,v));
    const tone=(p,c)=>{
      let v=matrixMul(p.inset,c.map(x=>Math.max(0,x))).map(x=>p.polynomial(clamp((Math.log2(Math.max(1e-10,x))-p.minEv)/(p.maxEv-p.minEv))));
      v=matrixMul(p.outset,v).map(clamp);const lum=v[0]*wl[0]+v[1]*wl[1]+v[2]*wl[2];
      return v.map(x=>clamp(lum+(x**p.gamma-lum)*p.saturation));
    };
    for(const c of [[0,0,0],[-1,.1,2],[.18,.18,.18],[1,.1,.001],[10,100,1000],[1e-9,.5,4]])arrNear(tone(w,c),tone(n,c),'AgX RGB '+c);
    const oetfW=body(W,'linearToSRGB'),oetfN=body(P,'frameLinearToSRGB');
    for(const marker of ['12.92','1.055','0.0031308','2.4','0.055']){assert.ok(oetfW.includes(marker));assert.ok(oetfN.includes(marker));}
  },[[W,'fn agxTonemap('],[P,'inline float3 agxToneMap(']]);

  await run('shader.agx-operation-order','P1','AgX executes equal normalization, matrix orientation, and ordered transforms',()=>{
    const canonical=expr=>{
      let value=expr.replace(/\b(?:float3|vec3f)\(([^()]*)\)/g,(_,args)=>{
        const items=args.split(',').map(s=>s.trim().replace(/f$/,''));
        assert.ok(items.length===1||items.length===3,'uniform AgX vector');assert.ok(items.every(v=>v===items[0]),'uniform AgX vector components');return `vec(${items[0]})`;
      }).replace(/\bframeLuminance\b/g,'luminance').replace(/\blerp\b/g,'mix').replace(/\s+/g,'');
      if(value.startsWith('saturate(')&&value.endsWith(')'))value=`clamp(${value.slice(9,-1)},vec(0),vec(1))`;
      value=value.replace(/mul\((inset|outset),(c|v)\)/g,'$1*$2');
      return value.replace(/(?<![A-Za-z0-9_])(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?f?/g,x=>String(Number(x.replace(/f$/,''))));
    };
    const assignments=(file,name)=>[...body(file,name).matchAll(/\b(c|v|luma)\s*=\s*([^;]+);/g)].map(m=>[m[1],canonical(m[2])]);
    const w=assignments(W,'agxTonemap'),n=assignments(P,'agxToneMap');
    assert.equal(w.length,11,'complete AgX transform sequence');assert.deepEqual(n,w,'AgX changed operation, normalization denominator, or row/column multiplication');
    assert.deepEqual(w.slice(1,5),[['v','inset*c'],['v','max(v,vec(1e-10))'],['v','log2(v)'],['v','clamp((v-minEv)/(maxEv-minEv),vec(0),vec(1))']]);
    for(const [f,name]of [[W,'agxTonemap'],[P,'agxToneMap']])assert.match(body(f,name),/return\s+v\s*;/);
  },[[W,'fn agxTonemap('],[P,'inline float3 agxToneMap(']]);

  await run('shader.roughness-direct','P1','Direct BRDF roughness and multi-scatter mapping agree',()=>{
    const w=body(W,'evalBSDF'),n=body(P,'evalBrdfDirect');
    const floor=t=>number(match(t,/alpha\s*=\s*max\(([-\d.]+f?),\s*(?:m\.)?rough\s*\*\s*(?:m\.)?rough\)/,'direct alpha floor')[1]);near(floor(w),floor(n),'direct alpha floor');
    for(const [label,re] of [['energy slope',/ess\s*=\s*1\.0f?\s*-\s*([\d.]+f?)/],['view slope',/rough\s*\*\s*\(1\.0f?\s*-\s*([\d.]+f?)\s*\*\s*nv/],['energy minimum',/max\(([\d.]+f?),\s*ess\)/]])near(number(match(w,re,label)[1]),number(match(body(P,'ggxMultiScatterScale'),re,label)[1]),label);
  },[[W,'fn evalBSDF('],[P,'inline float3 evalBrdfDirect(']]);

  await run('shader.roughness-sampling','P1','Indirect opaque and glass sampling use the Web roughness floor',()=>{
    const web=src(W).slice(src(W).indexOf('// Unified Fresnel-first BSDF sampling'));
    const wf=number(match(web,/alpha\s*=\s*max\(([\d.]+),\s*m\.rough\s*\*\s*m\.rough\)/,'Web sampling alpha')[1]);
    const native=body(D,'csDxrPathTrace');
    const floors=[...native.matchAll(/alpha\s*=\s*max\(([\d.]+f?),\s*surf\.mat\.rough\s*\*\s*surf\.mat\.rough\)/g)].map(m=>number(m[1]));assert.equal(floors.length,2,'glass and opaque alpha floors');
    assert.deepEqual(floors,[wf,wf],`Native glass/opaque floors ${floors}, Web ${wf}; rough=.02 => alpha differs`);
  },[[W,'// Unified Fresnel-first BSDF sampling'],[D,'// 1. Smart Glass Branch']]);

  await run('shader.ibl-ior','P1','Viewport indirect dielectric F0 follows material IOR',()=>{
    const w=body(W,'opticalEnvironmentShade'),n=body(V,'evalStudioLighting');
    assert.match(w,/r0\s*=\s*\(ior-1\.\)\/\(ior\+1\.\)/);
    assert.match(n,/r0\s*=\s*\(mat\.ior\s*-\s*1\.0f\)\s*\/\s*max\(1e-4f,\s*mat\.ior\s*\+\s*1\.0f\)/);
    assert.match(n,/F0\s*=\s*lerp\(float3\(r0\s*\*\s*r0,\s*r0\s*\*\s*r0,\s*r0\s*\*\s*r0\),\s*mat\.base,\s*mat\.metal\)/);
    for(const ior of [1,1.33,1.5,2.4,4]){
      const r0W=(ior-1)/(ior+1), r0N=(ior-1)/Math.max(1e-4,ior+1);
      near(r0W*r0W,r0N*r0N,`dielectric IBL F0 IOR=${ior}`);
    }
  },[[W,'fn opticalEnvironmentShade('],[V,'inline float3 evalStudioLighting(']]);

  await run('shader.glass-interface','P1','Closed/thin glass use exact dielectric and double-interface Fresnel',()=>{
    const w=body(W,'bsdfSpecProb'),n=body(P,'evalSmartGlassFresnel');
    const factor=t=>number(match(t,/\((\d+\.\d+f?)\s*\*\s*fDiel\)\s*\/\s*max\(/,'thin interface multiplier')[1]);near(factor(w),factor(n),'thin interface factor');
    const min=t=>number(match(t,/max\((1e-\d+f?),\s*1\.0f?\s*\+\s*fDiel/,'thin interface denominator')[1]);near(min(w),min(n),'thin interface epsilon');
    assert.match(w,/frontFace\s*\|\|\s*isThinGlass/);assert.match(n,/frontFace\s*\|\|\s*isThinGlass/);
    for(const ior of [1,1.33,1.5,2.4,4])for(const c of [.01,.1,.5,1]){
      const wf=scalar(W,'fresnelDielectric',['cosI_in','etaI','etaT'])(c,1,ior),nf=scalar(P,'fresnelDielectric',['cosI_in','etaI','etaT'])(c,1,ior);near(factor(w)*wf/Math.max(min(w),1+wf),factor(n)*nf/Math.max(min(n),1+nf),'thin Fresnel');
    }
  },[[W,'fn bsdfSpecProb('],[P,'inline float evalSmartGlassFresnel(']]);

  await run('shader.glass-absorption','P1','Closed-glass Beer-Lambert tint and distance law match',()=>{
    const wb=src(W).slice(src(W).indexOf('// Beer-Lambert absorption when exiting'));
    const scaleW=number(match(wb,/hit\.t\s*\*\s*([\d.]+)/,'Web absorption distance coefficient')[1]);
    assert.match(wb,/-log\(max\(m\.base,\s*vec3f\(0\.02\)\)\)/);
    const nb=body(P,'evalSmartGlassAbsorption');assert.match(nb,/-log\(max\(baseColor,\s*float3\(0\.02f,\s*0\.02f,\s*0\.02f\)\)\)\s*\*\s*absorptionScale/);
    const nscale=number(match(src(D),/evalSmartGlassAbsorption\(glassTint,\s*hitT\s*\*\s*1000\.0f,\s*([\d.]+f?)\)/,'native glass absorption call')[1]);
    near(scaleW,nscale,'Beer-Lambert distance scale per mm');
    for(const base of [.02,.1,.5,.9])for(const distMm of [1,10,100]){
      const web=Math.exp(-(-Math.log(Math.max(base,0.02))*scaleW*distMm));
      const native=Math.exp(-(-Math.log(Math.max(base,0.02))*nscale*distMm));
      near(web,native,`Beer-Lambert attenuation base=${base} dist=${distMm}mm`);
    }
  },[[W,'// Beer-Lambert absorption when exiting'],[P,'inline float3 evalSmartGlassAbsorption('],[D,'throughput *= evalSmartGlassAbsorption(']]);

  await run('shader.glass-thin-tint','P1','Thin-sheet glass tint strength matches',()=>{
    const w=src(W).slice(src(W).indexOf('// Thin / single-sided glass pane'));
    const n=src(D).slice(src(D).indexOf('// Thin open sheet'));
    const wt=number(match(w,/mix\(vec3f\(1\.0\),\s*m\.base,\s*([\d.]+)\)/,'Web thin tint')[1]);
    const nt=number(match(n,/lerp\(float3\(1\.0f,\s*1\.0f,\s*1\.0f\),\s*surf\.mat\.base,\s*([\d.]+f?)\)/,'native thin tint')[1]);near(wt,nt,'thin tint');
  },[[W,'// Thin / single-sided glass pane'],[D,'// Thin open sheet']]);

  await run('shader.sss-slab','P1','Thin-SSS weight and closed-slab attenuation constants agree',()=>{
    const w=body(W,'resolveSmartSSS'),n=body(P,'evalSmartSssSlab');
    const patterns=[['thinWeight',/(?:sssThin|thinWeight)\s*=\s*([\d.]+f?)\s*\*\s*(?:sss|effSss)/],['radiusFloor',/mfp\s*=\s*max\(([\d.]+f?)/],['slab',/slabPass\s*=\s*exp\(-tau\s*\*\s*([\d.]+f?)\)/],['absorbColor',/base(?:Color)?\s*\*\s*([\d.]+f?)/],['absorbDistance',/tau\s*\*\s*([\d.]+f?)\)/]];
    for(const [label,re]of patterns)near(number(match(w,re,label)[1]),number(match(n,re,label)[1]),label);
  },[[W,'fn resolveSmartSSS('],[P,'inline SmartSssResult evalSmartSssSlab(']]);

  await run('shader.sss-probe-scope','P1','Closed-solid SSS thickness probes stay within the hit instance',()=>{
    const w=body(W,'resolveSmartSSS'),n=body(D,'csDxrPathTrace');assert.match(w,/traceInstance\(instIdx,/);
    const probe=match(n,/RayDesc sssRay;([\s\S]*?)SmartSssResult sssRes/,'native SSS probe')[1];
    assert.ok(!/TraceRayInline\(tlas,/.test(probe)||/CommittedInstanceID\(\)[\s\S]*?(?:surf|instance)/.test(probe),'Native thickness ray traverses scene TLAS and accepts unrelated-instance hits; Web traceInstance is local');
  },[[W,'fn resolveSmartSSS('],[D,'RayDesc sssRay;']]);

  await run('shader.sss-thick-regions','P1','Closed thick regions retain the bounded volumetric SSS path',()=>{
    const w=src(W);assert.match(w,/Local-BLAS Volumetric SSS/);
    const wb=w.slice(w.indexOf('// 3. Non-transmitted dielectric body'),w.indexOf('// 3. Non-transmitted dielectric body')+15000);
    assert.match(wb,/traceInstance\(/);
    const n=body(D,'csDxrPathTrace');
    assert.ok(/(?:randomWalk|random.walk|volumeWalk|volumetric)/i.test(n),'Native DXR only evaluates slab backscatter and then an ordinary surface BSDF; no bounded local volume walk');
  },[[W,'// 3. Non-transmitted dielectric body'],[D,'SmartSssResult sssRes']]);

  await run('shader.curvature-affine','P1','Analytic affine principal-curvature transform and heatmap anchors match',()=>{
    const norm=t=>strip(t).replace(/\b(?:float2|vec2f)\b/g,'V2').replace(/\b(?:float3|vec3f)\b/g,'V3').replace(/\b(?:float|let|var|V2|V3)\s+(\w+)\s*=/g,'$1=').replace(/(\d(?:\.\d*)?(?:[eE][-+]?\d+)?)f\b/g,'$1').replace(/\b(\d+)\.(?!\d)/g,'$1.0').replace(/\s+/g,'').replace(/\{(returnV2\([^;]+;?)\}/g,'$1');
    assert.equal(norm(body(W,'curvTransformMetrics')),norm(body(C,'curvTransformMetrics')),'affine curvature body changed');
    for(const name of ['cold','mid','hot']) {
      const get=f=>numbers(match(body(f,'curvHeatmap'),new RegExp(name+'\\s*=\\s*(?:vec3f|float3)\\(([^)]+)\\)'),'curvature '+name)[1]);arrNear(get(W),get(C),name);
    }
  },[[W,'fn curvTransformMetrics('],[C,'inline float2 curvTransformMetrics(']]);

  await run('shader.curvature-triangle-kernel','P1','Triangle curvature thresholds, conditioning, and second-form solve agree',()=>{
    const canonical=t=>t.replace(/\blerp\b/g,'mix').replace(/\s+/g,'').replace(/(?<![A-Za-z0-9_])(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?f?/g,x=>String(Number(x.replace(/f$/,''))));
    const w=body(W,'curvTriII'),n=body(C,'curvTriII');
    const rhs=(text,name)=>match(text,new RegExp('(?<![\\w.])'+name+'\\s*=\\s*([^;]+);'),'curvTriII '+name)[1];
    const names=['e0','e1','e2','nRaw','a2','l0','l1','l2','maxL2','minL2','nT','ratio','qShape','dn0','dn1','dn2','longLen','uT','vT','dnMax','invL','a','b','c','d','D','m11','qCond','x1','x0','x2'];
    for(const name of names)assert.equal(canonical(rhs(w,name)),canonical(rhs(n,name)),`curvTriII ${name} expression`);
    function conditions(text) {
      const out=[];for(const m of text.matchAll(/\bif\s*\(/g)) {
        let depth=1,i=m.index+m[0].length,start=i;
        for(;i<text.length&&depth;i++){if(text[i]==='(')depth++;else if(text[i]===')')depth--;}
        assert.equal(depth,0,'curvature guard balance');out.push(canonical(text.slice(start,i-1)));
      }return out;
    }
    assert.deepEqual(conditions(n),conditions(w),'triangle degeneracy, normal-flatness, and matrix-condition guards');
    for(const name of ['m00','m01','m22','r0','r1','r2']) {
      const re=new RegExp('\\b'+name+'\\s*\\+=\\s*([^;]+);');
      assert.equal(canonical(match(w,re,'Web curvature accumulation '+name)[1]),canonical(match(n,re,'native curvature accumulation '+name)[1]),name+' accumulation');
    }
    for(const name of ['cLo','cHi']) {
      const wp=match(rhs(w,name),/select\(mix\(([^,]+),([^,]+),qShape\),mix\(([^,]+),([^,]+),qShape\),smoothFlag>0\.\)/,'Web normal smoothing '+name).slice(1).map(v=>number(v.trim()));
      const np=match(rhs(n,name),/smoothFlag\s*>\s*0\.0f\s*\?\s*lerp\(([^,]+),([^,]+),\s*qShape\)\s*:\s*lerp\(([^,]+),([^,]+),\s*qShape\)/,'native normal smoothing '+name).slice(1).map(v=>number(v.trim()));
      arrNear(wp,[np[2],np[3],np[0],np[1]],name+' smooth/ordinary thresholds');
    }
    const compile=text=>new Function('m00','m01','m22','r0','r1','r2',['D','m11','x1','x0','x2'].map(k=>`const ${k}=${rhs(text,k).replace(/(\d(?:\.\d*)?)f\b/g,'$1')};`).join('')+'return [x0,x1,x2];');
    const wf=compile(w),nf=compile(n);
    for(const [a,b,c]of [[2,.2,3],[1,0,1],[4,-.3,1]])for(const [e,f,g]of [[0,0,0],[.4,-.2,1.3],[-.1,.3,.2]]){
      const args=[a,b,c,a*e+b*f,b*e+(a+c)*f+b*g,b*f+c*g];
      arrNear(wf(...args),nf(...args),'conditioned curvature solve');arrNear(wf(...args),[e,f,g],'known second fundamental form');
    }
  },[[W,'fn curvTriII('],[C,'inline CurvTriII curvTriII(']]);

  await run('shader.curvature-display','P1','Bend/Gaussian display normalization and color semantics match',()=>{
    const w=body(W,'curvFragEval'),n=body(S,'evalCurvatureColor');
    assert.match(w,/curvHeatmap\(v\*invMax\)/);assert.match(src(W),/Math\.ceil\(nonZero\*0\.95\)/);
    assert.ok(/invMax/.test(n)&&!/1\.0f\s*-\s*exp\(-(?:bendWorld|gaussWorld)/.test(n),'Native uses fixed exponential scale .45 and signed Gaussian colors; Web uses per-tag 95%-histogram ceiling and unsigned common heatmap');
  },[[W,'fn curvFragEval('],[S,'inline float3 evalCurvatureColor(']]);

  function lightPack(count,mode) {
    const fn=new Function('FM',`return function(matArray, lights, envMode, bumpPoseRev=true) ${body(W,'updateMaterialsAndLights')}`)({unit:v=>{const l=Math.hypot(...v);return v.map(x=>x/l);}});
    const state={emissiveCount:0,envCdfFloats:null,scenePoseRev:0,replaceBuf(name,label,data){this.packed=data;}};
    const material={rgb:[.5,.5,.5],emission:0,rough:.5,metal:0,opac:0,bump:0,layers:Array(8).fill(0),channels:[4,0,0,0],alphaMode:0,alphaCutoff:.5,aoStrength:1,heightBump:0,normalY:1,ior:1.5,sss:0,sssRadius:1,flags:0};
    fn.call(state,[material],Array.from({length:count},()=>({energy:1,halfAngle:.1,color:[1,1,1],dir:[0,1,0]})),mode);
    assert.ok(state.packed instanceof Float32Array);return state;
  }
  await run('shader.light-limits','P1','Native accepts every light packed by Web (dynamic unbounded buffer)',()=>{
    const initialCap=number(match(src(R),/kInitialSceneLights\s*=\s*(\d+)u/,'native initial light buffer capacity')[1]);
    assert.ok(initialCap>=17,`initial dynamic lights capacity ${initialCap} should exceed legacy 16-light limit`);
    assert.ok(!/\bkMaxSceneLights\b/.test(src(R)),'visbuf_renderer.hpp must not impose a fixed kMaxSceneLights cap');
    assert.match(src('native/src/render/visbuf_renderer.cpp'),/ensureLightsBuffer\(count\)/,'syncLights must grow lightsBuf_ dynamically');
    assert.ok(!/if\s*\(\s*out\.size\(\)\s*>=\s*16u?\s*\)/.test(body('native/src/scene/scene_store.cpp','SceneStore::collectGpuLights')),'collectGpuLights must not cap lights at 16');
    for(const f of [V,D])assert.match(src(f),/uint\s+lightCount\s*=\s*gFrame\.bindless4\.y\s*;/,`${f}: shader must not clamp lightCount to a fixed cap`);
    for(const n of [17,65,100])assert.equal(lightPack(n,'default').lightCount,n,`Web packs all ${n} lights`);
  },[[W,'updateMaterialsAndLights(matArray'],[R,'kInitialSceneLights'],[V,'uint lightCount'],[D,'uint lightCount']]);

  await run('shader.environment-modes','P1','Default/off/image modes are represented in both engines',()=>{
    assert.match(src(W),/environment:\['off','default','image'\]/);
    const d=body(D,'evalStudioEnv');assert.match(d,/envWord\s*==\s*0xFFFFFFFEu/);assert.match(d,/envWord\s*<\s*0xFFFFFFFEu/);
    assert.match(body(V,'evalStudioLighting'),/envWord\s*==\s*0xFFFFFFFEu/);
    assert.deepEqual(['default','off','image'].map(m=>lightPack(0,m).lightCount),[3,0,0]);
  },[[W,"environment:['off','default','image']"],[D,'inline float3 evalStudioEnv(']]);

  await run('shader.environment-off-lighting','P1','Off/image environments do not gain default analytic studio lights',()=>{
    const n=body(D,'evalStudioNEE');
    const fallback=match(n,/const float3 L0([\s\S]*)/,'native studio fallback')[1];
    const nativeFallbackCount=1+[...fallback.matchAll(/const float3 L[1-9]\s*=/g)].length;
    const nativeHasGate=/bindless4\.w|envWord|environmentMode/.test(n);
    assert.ok(nativeHasGate,`Native fallback has ${nativeFallbackCount} lights without environment-mode gate; Web off/image pack ${lightPack(0,'off').lightCount}/${lightPack(0,'image').lightCount}`);
  },[[W,'updateMaterialsAndLights(matArray'],[D,'inline float3 evalStudioNEE(']]);

  await run('shader.studio-lights','P1','Default studio light directions agree between Web and Native',()=>{
    const wb=body(W,'updateMaterialsAndLights');
    const studio=match(wb,/const studio\s*=\s*\[([\s\S]*?)\];/,'Web studio table')[1];
    const webDirs=[...studio.matchAll(/dir:\s*FM\.unit\(\[([^\]]+)\]\)/g)].map(m=>numbers(m[1]));assert.equal(webDirs.length,3);
    const nativeDirs=[...body(D,'evalStudioNEE').matchAll(/const float3 L\d\s*=\s*normalize\(float3\(([^)]+)\)\)/g)].map(m=>numbers(m[1]));assert.equal(nativeDirs.length,3);
    const unit=v=>v.map(x=>x/Math.hypot(...v));webDirs.forEach((v,i)=>arrNear(unit(v),unit(nativeDirs[i]),`studio direction ${i}`));
  },[[W,'const studio = ['],[D,'inline float3 evalStudioNEE(']]);

  await run('shader.normal-hemisphere','P2','Explicit normal-map Z safety matches Web path tracing',()=>{
    const w=body(W,'perturbHitNormal'),n=body(V,'perturbWorldNormal');
    const wf=number(match(w,/n\s*\*\s*max\(([\d.]+),\s*q\.z\)/,'Web normal Z floor')[1]);
    const nativeFloor=/N\s*\*\s*q\.z/.test(n)?-Infinity:number(match(n,/N\s*\*\s*max\(([\d.]+f?),\s*q\.z\)/,'native normal Z floor')[1]);
    assert.equal(nativeFloor,wf,`Web clamps decoded normal Z to ${wf}; Native accepts zero/negative Z`);
  },[[W,'fn perturbHitNormal('],[V,'inline float3 perturbWorldNormal(']]);

  await run('shader.derived-normal-convention','P1','Auto-derived normals force OpenGL Y regardless of retained explicit normalY',()=>{
    assert.match(body(W,'buildPathTracerSnapshot'),/normalY:has\(maps\[6\]\)\?\(v\?\.\[16\]\?\?1\):1/);
    const n=src(MS),start=n.indexOf('const u32 dSrv = ensureDerivedNormalUploaded(');assert.ok(start>=0);
    const derived=n.slice(start,n.indexOf('// Auto alphaMode',start));
    assert.match(n,/gm\.alphaNormalParams\s*=\s*\{[^}]*static_cast<f32>\(m\.normalY\)/);
    assert.match(derived,/gm\.alphaNormalParams\.w\s*=\s*1(?:\.0)?f?\s*;/,'Native derived branch retains m.normalY instead of forcing OpenGL +1');
  },[[W,'normalY:has(maps[6])'],[MS,'const u32 dSrv = ensureDerivedNormalUploaded(']]);

  await run('shader.material-linear-color','P2','HSL material colors share the same 2.2 transfer exponent',()=>{
    const w=body(W,'buildPathTracerSnapshot');
    const we=number(match(w,/Math\.pow\(n,([\d.]+)\)/,'Web HSL exponent')[1]);
    const ne=number(match(src(M),/std::pow\(std::max\(srgb\.x,\s*0\.0f\),\s*([\d.]+f?)\)/,'native HSL exponent')[1]);near(we,ne,'material HSL exponent');
    for(const x of [0,.001,.02,.1,.5,1])near(x**we,x**ne,'material HSL color '+x);
  },[[W,'function buildPathTracerSnapshot('],[M,'static Vec3f hslToLinear(']]);

  await run('shader.texture-color-transfer','P2','Color textures use the same sRGB decode transfer',()=>{
    assert.match(body(W,'samplePTAtlasColor'),/textureSampleLevel\(matColorAtlas/);
    assert.match(src(W),/srgb=t=>t\.createView\(\{dimension:'2d-array',format:'rgba8unorm-srgb'\}\)/);
    const n=body(V,'srgbToLinear');
    const nToe=number(match(n,/lo\s*=\s*c\s*\/\s*([\d.]+f?)/,'native sRGB toe')[1]);
    const nBias=number(match(n,/c\s*\+\s*([\d.]+f?)/,'native sRGB bias')[1]);
    const nScale=number(match(n,/\)\s*\/\s*([\d.]+f?)/,'native sRGB scale')[1]);
    const nGamma=number(match(n,/pow\([^;]+,\s*float3\(([\d.]+f?)/,'native sRGB gamma')[1]);
    const nBreak=number(match(n,/c\.x\s*<=\s*([\d.]+f?)/,'native sRGB breakpoint')[1]);
    const oetf=body(W,'linearToSRGB');
    const toe=number(match(oetf,/lo\s*=\s*c\s*\*\s*([\d.]+)/,'sRGB toe')[1]);
    const scale=number(match(oetf,/hi\s*=\s*([\d.]+)\s*\*/,'sRGB scale')[1]);
    const gamma=number(match(oetf,/vec3f\(1\.0\s*\/\s*([\d.]+)\)/,'sRGB gamma')[1]);
    const bias=number(match(oetf,/\)\s*-\s*([\d.]+);/,'sRGB bias')[1]);
    const linearThreshold=number(match(oetf,/c\s*<=\s*vec3f\(([\d.]+)\)/,'sRGB breakpoint')[1]);
    for(const x of [0,.01,.03,.04045,.1,.5,1]){
      const webLin=x<=linearThreshold*toe?x/toe:((x+bias)/scale)**gamma;
      const natLin=x<=nBreak?x/nToe:((x+nBias)/nScale)**nGamma;
      near(webLin,natLin,`sRGB texture sample ${x}`,1e-6);
    }
  },[[W,'fn samplePTAtlasColor('],[V,'inline float3 srgbToLinear(']]);
}

// Production CommandBus/SceneStore scenarios. These assertions observe the real
// CPU bridge and decode its actual HASH with the Web FrameHash implementation.
async function auditBridgeMaterials(ctx) {
  const {api, H, check, assert, CoverageGap} = ctx;
  const call = (tool, args = {}) => api.call(tool, args);
  const fresh = () => call('scene.new');
  const history = action => call('edit.history', {action});
  const state = () => call('scene.inspect');
  const zeros = () => Array(8).fill(H.K.zero);
  const keys = ['h','s','l','emm','rough','metal','opac','bump','opacityChannel','roughChannel','metalChannel','aoChannel','alphaMode','alphaCutoff','aoStrength','heightBump','normalY','ior','sss','sssRadius'];
  const values = [233.25,44.5,65.75,7.25,31.5,83.5,12.5,67.5,3,1,2,0,2,42.5,69.5,8.5,-1,1.33,55.25,0.75];
  const params = Object.fromEntries(keys.map((key, i) => [key, values[i]]));
  // A real, encoded one-pixel PNG. The CPU bridge stores encoded data; image
  // decoding, GPU uploads, and visual appearance are outside this fixture.
  const pngs = [
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNQuOPwHwAEmAI8stHydQAAAABJRU5ErkJggg==',
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGOwOBb0HwAE2gJQl7i1qwAAAABJRU5ErkJggg==',
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGMI2JDyHwAFHAJkygE/yAAAAABJRU5ErkJggg==',
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGPImFX2HwAFXgJ4zTpazwAAAABJRU5ErkJggg==',
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNoaOn4DwAFoAKMJa5BdQAAAABJRU5ErkJggg==',
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGOYkTfrPwAF4gKgD6posAAAAABJRU5ErkJggg==',
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGPYELHmPwAGJAK0ifAH4AAAAABJRU5ErkJggg==',
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGM44bTvPwAGZgLIyEryRgAAAABJRU5ErkJggg=='
  ].map(encoded=>Buffer.from(encoded,'base64'));
  const png = pngs[0];
  const meshData = {vertices:[0,0,0,100,0,0,100,100,0,0,100,0], indices:[0,1,2,0,2,3]};
  const mesh = async () => (await call('mesh.create', {name:'Material polygon', ...meshData})).hash;
  const material = (name = 'Material Русский </script> "\' &', extra = {}) => call('material.create', {name, params:{...params,...extra}});
  const geometry = async id => {
    const m = await call('mesh.inspect', {id, topology:true});
    assert.ok(Array.isArray(m.vertices)&&m.vertices.length>0,'mesh.inspect must return actual nonempty vertex observations');
    assert.ok(Array.isArray(m.faces)&&m.faces.length>0,'mesh.inspect must return actual nonempty face observations');
    assert.ok(Number.isInteger(m.triangleCount)&&m.triangleCount>0&&Number.isInteger(m.vertexCount)&&m.vertexCount>0,'mesh.inspect counts must be present');
    return {vertices:m.vertices,faces:m.faces,triangleCount:m.triangleCount,vertexCount:m.vertexCount,creaseAngleDeg:m.creaseAngleDeg,hasAuthoredUv:m.hasAuthoredUv};
  };
  async function decodeHash(bytes) {
    const reader = H.reader(new Blob([bytes]));
    const index = await reader.index(), records = new Map();
    for (const [id, row] of index) records.set(id, {id,type:row.type,value:await reader.read(row)});
    const get = id => records.get(id)?.value;
    const prop = (owner, key) => get(H.address(owner,key));
    return {bytes,records,get,prop};
  }
  async function exported() {
    const result = await call('scene.export', {format:'hash',includeData:true});
    assert.ok(result.bytes > 0 && typeof result.base64 === 'string', 'real HASH payload must exist');
    try { return await decodeHash(Buffer.from(result.base64,'base64')); }
    finally { await call('scene.export.release', {id:result.id}); }
  }
  async function reopen(doc) {
    await fresh();
    await call('scene.open', {name:'materials-w4d.hash',base64:doc.bytes.toString('base64')});
    return exported();
  }
  const maps = (doc, uid) => doc.prop(uid,'maps') || zeros();
  const materialView = (doc, uid) => ({uid,name:doc.prop(uid,'name'),params:Array.from(doc.prop(uid,'parameters') || []),maps:maps(doc,uid)});
  function appearance(doc) {
    return {
      materials:(doc.get(H.K.materials)||[]).map(uid => materialView(doc,uid)),
      assets:(doc.get(H.K.assets)||[]).map(uid => ({uid,path:doc.prop(uid,'path')||'',bytes:Array.from(doc.prop(uid,'image')||[])}))
    };
  }
  function tags(doc, owner) {
    return (doc.prop(owner,'tags')||[]).flatMap(uid => {
      const refs = doc.prop(uid,'material');
      return refs?.length === 1 ? [{uid,material:refs[0],faces:doc.prop(uid,'faces') ? Array.from(doc.prop(uid,'faces')) : null}] : [];
    });
  }
  const bit = (bytes, i) => !!((bytes?.[i >> 3] || 0) & (1 << (i & 7)));
  const tagSemantics = (doc, owner) => tags(doc,owner).map(({material,faces})=>({material,faces}));
  function requireImage(doc, uid, slot, expectedPath, expectedBytes=png) {
    const links = maps(doc,uid);
    assert.equal(links.length,8,'HASH maps must retain all eight ordered fields');
    assert.notEqual(links[slot],H.K.zero,`canonical slot ${slot} is assigned`);
    assert.ok((doc.get(H.K.assets)||[]).includes(links[slot]),'map references a declared texture asset');
    // HASH embeds image bytes OR a path; an embedded asset need not retain its
    // source filename. Do not mistake this intentional representation for loss.
    if(doc.prop(links[slot],'path')!==undefined)assert.equal(doc.prop(links[slot],'path'),expectedPath);
    assert.deepEqual(Buffer.from(doc.prop(links[slot],'image')||[]),expectedBytes,'encoded texture bytes are exact');
    return links[slot];
  }
  const nativeEvidence = ['native/src/editor/command_bus.cpp','native/src/editor/frame_ai_tools.cpp','native/src/scene/material.hpp','native/src/io/hash_codec.cpp','index.html:22024-22035','index.html:48708-48711'];
  const scenario = (id, label, fn, severity='P1') => check('bridge/'+id,severity,label,async()=>{await fresh();return fn();},nativeEvidence);
  const attempts = async actions => {
    const failures = [];
    for (const [label, action] of actions) try { await action(); } catch (error) { failures.push({label,message:error.message}); }
    return failures;
  };

  await scenario('create-20-parameters','Create all 20 material parameters; native HASH is readable by Web FrameHash',async()=>{
    for (const image of pngs) assert.deepEqual(ptImageHeader(image, '.png', assert).format, 'PNG');
    assert.equal(new Set(pngs.map(image => image.toString('base64'))).size, 8, 'Eight slot fixtures have distinct image contents');
    const m = await material();
    const doc = await exported();
    assert.deepEqual(Array.from(doc.prop(m.uid,'parameters')),values);
    assert.equal(doc.prop(m.uid,'name'),'Material Русский </script> "\' &');
    assert.deepEqual(appearance(await reopen(doc)),appearance(doc),'HASH round-trip must preserve the complete 20-field material');
    return {parameters:20,name:doc.prop(m.uid,'name'),materials:doc.get(H.K.materials).length};
  });

  await scenario('first-imported-material-editable','Index zero without Default identity remains editable',async()=>{
    const m = await material('Imported material zero');
    assert.equal(m.id,0,'fresh CPU core has no UI-created default material');
    await reopen(await exported());
    assert.equal((await state()).materials[0].uid, m.uid, 'The same non-Default material is index zero after import');
    await call('material.rename',{material:m.uid,name:'Editable zero'});
    assert.equal((await exported()).prop(m.uid,'name'),'Editable zero');
    await history('undo');
    assert.equal((await exported()).prop(m.uid,'name'),'Imported material zero');
    await history('redo');
    assert.equal((await exported()).prop(m.uid,'name'),'Editable zero');
    return {index:0,undoRedo:true};
  });

  await scenario('default-immutability','Explicit Default fixture rejects rename, texture writes, and delete without history mutation',async()=>{
    const d = await call('material.create',{name:'Default'});
    await material('Second material'); // Distinguish Default protection from last-material protection.
    const before = materialView(await exported(),d.uid), depth = await history('status');
    for (const [tool,args] of [
      ['material.rename',{material:d.uid,name:'Mutated'}],
      ['material.texture',{material:d.uid,slot:'0',name:'default.png',base64:png.toString('base64')}],
      ['material.delete',{materialId:d.id}]
    ]) await assert.rejects(call(tool,args), /Default|immutable|rejected/i, tool+' must reject protected Default');
    assert.deepEqual(materialView(await exported(),d.uid),before);
    assert.deepEqual(await history('status'),depth);
    return {fixture:'Default explicitly created via production material.create; CPU host does not bootstrap UI defaults',rejectedOperations:3};
  });

  await scenario('material-duplicate','Material duplicate has a fresh UID, exact parameters/maps, and one reversible history entry',async()=>{
    const m = await material('Original');
    await call('material.texture',{material:m.uid,slot:'6',name:'normal.png',base64:png.toString('base64')});
    const before = await exported(), old = new Set((await state()).materials.map(x=>x.uid)), depth = await history('status');
    await call('material.duplicate',{materialId:m.id});
    const added = (await state()).materials.filter(x=>!old.has(x.uid));
    assert.equal(added.length,1);
    const copy = added[0], doc = await exported();
    assert.notEqual(copy.uid,m.uid);
    assert.deepEqual(materialView(doc,copy.uid).params,materialView(before,m.uid).params);
    assert.deepEqual(maps(doc,copy.uid),maps(before,m.uid),'duplicate shares existing texture asset identities');
    assert.equal((await history('status')).undoDepth,depth.undoDepth+1);
    await history('undo');assert.deepEqual(appearance(await exported()),appearance(before));
    await history('redo');assert.deepEqual(appearance(await exported()),appearance(doc));
    assert.deepEqual(appearance(await reopen(doc)),appearance(doc));
    return {createdMaterials:1,newUid:true,sharedTextureUid:true,undoRedo:true,hashRoundTrip:true};
  });

  await scenario('owner-duplicate-shares-material','Object duplicate shares material assets and retains geometry through Undo/Redo',async()=>{
    const owner = await mesh(), m = await material();
    await call('material.assign',{id:owner,material:m.uid});
    await call('material.texture',{material:m.uid,slot:'0',name:'shared.png',base64:png.toString('base64')});
    const originalGeometry = await geometry(owner), before = await exported(), initial = await state();
    const old = new Set(initial.objects.map(x=>x.hash));
    await call('scene.duplicate',{ids:[owner]});
    const after = await state(), copies = after.objects.filter(x=>!old.has(x.hash));
    assert.equal(copies.length,1);const copied = copies[0].hash;
    assert.equal(after.materialCount,initial.materialCount,'object duplicate must not duplicate shared material library entries');
    assert.deepEqual(await geometry(copied),originalGeometry);
    const doc = await exported();
    assert.deepEqual(tagSemantics(doc,copied),tagSemantics(doc,owner));
    assert.deepEqual(appearance(doc),appearance(before));
    await history('undo');assert.equal((await state()).objects.length,initial.objects.length);
    await history('redo');assert.ok((await state()).objects.some(x=>x.hash===copied),'Redo restores the copied object GUID');
    assert.deepEqual(await geometry(copied),originalGeometry);
    assert.deepEqual(tagSemantics(await reopen(doc),copied),tagSemantics(doc,copied));
    return {newObjectGuid:true,unchangedMaterialCount:true,sharedAppearance:true,undoRedo:true};
  });

  // Numeric slots are a native extension. Their storage/serialization checks do
  // not grant conformance to the independently tested Web semantic slot names.
  for (let slot = 0; slot < 8; ++slot) await scenario('numeric-slot-'+slot,`Canonical numeric texture slot ${slot}: bytes, map order, Undo/Redo, removal, and HASH`,async()=>{
    const owner = await mesh(), m = await material(), beforeGeometry = await geometry(owner);
    await call('material.assign',{id:owner,material:m.uid});
    const baseline = await exported();
    const name = `slot-${slot}.png`;
    await call('material.texture',{material:m.uid,slot:String(slot),name,base64:png.toString('base64')});
    const assigned = await exported(), uid = requireImage(assigned,m.uid,slot,name);
    for(let i=0;i<8;i++)if(i!==slot)assert.equal(maps(assigned,m.uid)[i],H.K.zero,'unrelated slot must remain empty');
    await history('undo');assert.deepEqual(materialView(await exported(),m.uid),materialView(baseline,m.uid));
    await history('redo');requireImage(await exported(),m.uid,slot,name);
    await call('material.texture',{material:m.uid,slot:String(slot),remove:true});
    assert.equal(maps(await exported(),m.uid)[slot],H.K.zero);
    await history('undo');assert.equal(requireImage(await exported(),m.uid,slot,name),uid);
    assert.deepEqual(await geometry(owner),beforeGeometry,'material edits must preserve canonical geometry values');
    const roundtrip = await reopen(assigned);requireImage(roundtrip,m.uid,slot,name);
    assert.deepEqual(materialView(roundtrip,m.uid),materialView(assigned,m.uid));
    assert.deepEqual(await geometry(owner),beforeGeometry);
    return {slot,bytes:png.length,undoRedo:true,hashRoundTrip:true,geometryUnchanged:true};
  });

  await scenario('all-eight-distinct-maps','All eight distinct texture slots coexist and preserve the encoded images in HASH',async()=>{
    const m = await material();
    for(let i=0;i<8;i++)await call('material.texture',{material:m.uid,slot:String(i),name:`all-${i}.png`,base64:pngs[i].toString('base64')});
    const doc = await exported();
    const refs = Array.from({length:8},(_,slot)=>requireImage(doc,m.uid,slot,`all-${slot}.png`,pngs[slot]));
    assert.equal(new Set(refs).size,8,'eight differently colored images must retain their distinct bindings');
    assert.deepEqual(appearance(await reopen(doc)),appearance(doc));
    return {slots:8,distinctAssetUids:8,hashRoundTrip:true};
  });

  await scenario('eight-slot-asset-aliases','Instancing a texture across eight slots preserves one asset UID and no-op history semantics',async()=>{
    const m = await material();
    await call('material.texture',{material:m.uid,slot:'0',name:'aliased.png',base64:png.toString('base64')});
    const doc0 = await exported(), asset = maps(doc0,m.uid)[0];
    for(let i=1;i<8;i++)await call('material.texture',{material:m.uid,slot:String(i),asset});
    const doc = await exported();
    assert.deepEqual(maps(doc,m.uid),Array(8).fill(asset));
    assert.equal((doc.get(H.K.assets)||[]).length,1);
    const depth = await history('status');
    await call('material.texture',{material:m.uid,slot:'6',asset});
    assert.deepEqual(await history('status'),depth,'reassigning the identical asset is a no-op');
    assert.deepEqual(appearance(await reopen(doc)),appearance(doc));
    return {references:8,storedAssets:1,noOpHistory:true,hashRoundTrip:true};
  });

  const namedSlots = [['baseColor',0],['opacity',1],['emissive',2],['roughness',4],['metalness',5],['normal',6],['ao',7]];
  for (const [name,slot] of namedSlots) await scenario('named-slot-'+name,`Web material.texture ${name} maps to canonical index ${slot}`,async()=>{
    const m = await material();
    await call('material.texture',{material:m.uid,slot:name,name:'named.png',base64:png.toString('base64')});
    const doc = await exported(), links = maps(doc,m.uid), actual = links.flatMap((id,i)=>id===H.K.zero?[]:[i]);
    assert.deepEqual(actual,[slot],`Web ${name} must address canonical slot ${slot}; native bound ${actual.join(',')}`);
    requireImage(doc,m.uid,slot,'named.png');
    return {name,expectedSlot:slot,actualSlots:actual};
  });

  await scenario('texture-channel','The named roughness map channel g persists as roughChannel=1',async()=>{
    const m = await material('Channels',{roughChannel:0});
    await call('material.texture',{material:m.uid,slot:'roughness',channel:'g',name:'roughness.png',base64:png.toString('base64')});
    const doc = await exported(), p = Array.from(doc.prop(m.uid,'parameters'));
    assert.equal(p[9],1,'material.texture channel must change roughChannel from 0 to G=1');
    assert.equal(Array.from((await reopen(doc)).prop(m.uid,'parameters'))[9],1);
    return {roughChannel:p[9]};
  });

  await scenario('packed-orm','Packed ORM links Rough/Metal/AO, clears legacy MR, and persists G/B/R channels',async()=>{
    const owner = await mesh(), m = await material('Packed ORM',{roughChannel:0,metalChannel:0,aoChannel:4});
    await call('material.assign',{id:owner,material:m.uid});
    // UVs exist in the fixture, matching the Web API requirement for AO.
    await call('mesh.replace',{id:owner,...meshData,uv:[0,0,1,0,1,1,0,1]});
    await call('material.texture',{material:m.uid,slot:'roughness',packed:true,name:'orm.png',base64:png.toString('base64')});
    const doc = await exported(), links = maps(doc,m.uid), p = Array.from(doc.prop(m.uid,'parameters'));
    assert.notEqual(links[4],H.K.zero,'packed import must assign the roughness field at index 4');
    assert.deepEqual([links[5],links[7]],[links[4],links[4]],'Rough/Metal/AO share the packed asset');
    assert.equal(links[3],H.K.zero,'Web loadMaterialTexture expands packed ORM and clears legacy metalRoughAsset');
    assert.deepEqual([p[9],p[10],p[11]],[1,2,0],'ORM uses G roughness, B metalness and R AO');
    assert.deepEqual(appearance(await reopen(doc)),appearance(doc));
    return {linkedSlots:[4,5,7],clearedSlot:3,channels:[1,2,0]};
  });

  await scenario('normal-strength-default','Connecting the Web named Normal slot initializes zero strength to 100%',async()=>{
    const m = await material('Normal initialization',{bump:0});
    await call('material.texture',{material:m.uid,slot:'normal',name:'normal.png',base64:png.toString('base64')});
    const doc = await exported();assert.equal(Array.from(doc.prop(m.uid,'parameters'))[7],100);
    await history('undo');assert.equal(Array.from((await exported()).prop(m.uid,'parameters'))[7],0);
    await history('redo');assert.equal(Array.from((await exported()).prop(m.uid,'parameters'))[7],100);
    return {strength:100,undoRedo:true};
  });

  for (const mode of ['explicit','selection']) await scenario('polygon-mask-'+mode,`Polygon ${mode} face assignment remains masked across history and HASH`,async()=>{
    const owner = await mesh(), a = await material('Base',{h:20}), b = await material('Face',{h:210});
    await call('material.assign',{id:owner,material:a.uid});
    const originalGeometry = await geometry(owner), baseline = await exported();
    if(mode==='selection')await call('scene.select',{ids:[owner],mode:'polygon',components:[0]});
    await call('material.assign',{id:owner,material:b.uid,...(mode==='explicit'?{faces:[0]}:{selection:true})});
    const assigned = await exported();
    const verify = doc => {
      const list = tags(doc,owner);
      assert.ok(list.some(t=>t.material===a.uid&&!t.faces),'base material must remain unmasked on the unpainted triangle');
      const painted = list.filter(t=>t.material===b.uid&&t.faces);
      assert.equal(painted.length,1,'assignment must create a binary K.faces tag');
      assert.ok(bit(painted[0].faces,0)&&!bit(painted[0].faces,1),'only requested source triangle 0 is painted');
    };
    const errors = await attempts([
      ['assigned mask',()=>verify(assigned)],
      ['geometry stable',async()=>assert.deepEqual(await geometry(owner),originalGeometry)],
      ['Undo',async()=>{await history('undo');assert.deepEqual(tagSemantics(await exported(),owner),tagSemantics(baseline,owner));}],
      ['Redo',async()=>{await history('redo');verify(await exported());}],
      ['HASH round-trip',async()=>verify(await reopen(assigned))]
    ]);
    assert.deepEqual(errors,[],'face assignment must satisfy masks/history/HASH, not merely return ok');
    return {mode,selectedFaces:[0],unselectedFaces:[1],undoRedo:true,hashRoundTrip:true};
  });

  for (const faces of [[-1],[2],[0.5]]) await scenario('invalid-face-'+faces[0],`Out-of-range or fractional face IDs ${JSON.stringify(faces)} reject without mutation`,async()=>{
    const owner = await mesh(), a = await material('Base',{h:20}), b = await material('Other',{h:210});
    await call('material.assign',{id:owner,material:a.uid});
    const before = tagSemantics(await exported(),owner), depth = await history('status');
    let error = null;try{await call('material.assign',{id:owner,material:b.uid,faces});}catch(e){error=e;}
    const after = tagSemantics(await exported(),owner), afterDepth = await history('status');
    assert.ok(error,`invalid faces ${JSON.stringify(faces)} were accepted; before=${JSON.stringify(before)}, after=${JSON.stringify(after)}`);
    assert.deepEqual(after,before);assert.deepEqual(afterDepth,depth);
    return {faces,rejected:true,stateUnchanged:true};
  });

  await scenario('spline-cell-mask','SplinePatch cell:0 selection paints one cell and survives Undo/Redo and HASH',async()=>{
    const patch = await call('scene.create',{type:'spline_patch',name:'Painted patch'}), owner = patch.hash;
    const cage = await call('spline.inspect',{id:owner,cells:true});
    assert.equal(cage.cells,6,'fixture must contain six actual authored source cells');
    const a = await material('Patch base',{h:20}), b = await material('Patch cell',{h:210});
    await call('material.assign',{id:owner,material:a.uid});
    const baseline = await exported();
    await call('scene.select',{ids:[owner],mode:'polygon',components:['cell:0']});
    const selected = (await state()).selection.components;assert.deepEqual(selected,['cell:0']);
    await call('material.assign',{id:owner,material:b.uid,selection:true});
    const assigned = await exported();
    const verify = doc => {
      const list = tags(doc,owner), cellEntries = doc.prop(owner,'parameters')?.cellMasks||[];
      assert.deepEqual(list.filter(t=>!t.faces).map(t=>t.material),[a.uid],'only the original base material remains unmasked');
      // MaterialFaceTag.cellIndices is the authored, subdivision-stable cell
      // contract. The bridge does not expose triCellIds; do not infer ranges
      // from tessellation order or accept an arbitrary nonempty triangle mask.
      assert.deepEqual(cellEntries.map(entry=>({material:entry.material,cells:entry.cells})),[{material:b.uid,cells:[0]}],'exactly source cell 0 is painted with the selected material');
    };
    const errors = await attempts([
      ['assigned cell mask',()=>verify(assigned)],
      ['cage stable',async()=>assert.deepEqual((await call('spline.inspect',{id:owner,cells:true})).data,cage.data)],
      ['Undo',async()=>{
        await history('undo');const restored = await exported();
        assert.deepEqual(tagSemantics(restored,owner),tagSemantics(baseline,owner));
        assert.deepEqual(restored.prop(owner,'parameters')?.cellMasks||[],baseline.prop(owner,'parameters')?.cellMasks||[],'Undo removes the source cell assignment');
      }],
      ['Redo',async()=>{await history('redo');verify(await exported());}],
      ['HASH round-trip',async()=>verify(await reopen(assigned))]
    ]);
    assert.deepEqual(errors,[],'cell selection must create actual authored paint masks');
    return {sourceCells:6,selected:['cell:0'],undoRedo:true,hashRoundTrip:true};
  });

  // A correctly authored Web HASH mask isolates persistence from the broken
  // material.assign command. The fixture uses the real codec, not a second core.
  for (const kind of ['polygon','spline_patch']) await scenario('imported-mask-'+kind,`Canonical Web-authored ${kind} K.faces data survives native import/export`,async()=>{
    const owner = kind==='polygon' ? await mesh() : (await call('scene.create',{type:'spline_patch',name:'Imported painted patch'})).hash;
    const triangleCount=(await geometry(owner)).triangleCount;
    // Explicit triangle assignment is a valid Web material.assign operation on
    // a SplinePatch too. No source-cell range is exposed by mesh.inspect, so do
    // not infer a cell range from tessellation order. Use exactly triangle 0.
    const maskBytes=new Uint8Array(Math.ceil(triangleCount/8));maskBytes[0]=1;
    const a = await material('Base',{h:20}), b = await material('Masked',{h:210});
    await call('material.assign',{id:owner,material:a.uid});
    const seed = await exported(), tag = 'd40d0000000000000000000000000001';
    const replacements = new Map([
      [H.address(owner,'tags'),{id:H.address(owner,'tags'),type:H.T.ids,value:[...(seed.prop(owner,'tags')||[]),tag]}],
      [H.address(tag,'material'),{id:H.address(tag,'material'),type:H.T.ids,value:[b.uid]}],
      [H.address(tag,'faces'),{id:H.address(tag,'faces'),type:H.T.bytes,value:maskBytes}]
    ]);
    const records = new Map(seed.records);for(const [id,row] of replacements)records.set(id,row);
    const chunks = [];for(const row of records.values())chunks.push((await H.pack(row)).blob);
    const input = await decodeHash(Buffer.from(await new Blob(chunks).arrayBuffer()));
    const inputMasked = tags(input,owner).filter(t=>t.material===b.uid&&t.faces);
    assert.equal(inputMasked.length,1,'Web fixture contains exactly one masked assignment');
    assert.deepEqual(inputMasked[0].faces,Array.from(maskBytes),'Web fixture contains the exact full-length binary mask');
    const out = await reopen(input), list = tags(out,owner);
    assert.ok(list.some(t=>t.material===a.uid&&!t.faces),'base material retained');
    const outputMasked = list.filter(t=>t.material===b.uid&&t.faces);
    assert.equal(outputMasked.length,1,`native lost imported ${kind} binary face mask; exported tags=${JSON.stringify(list)}`);
    assert.deepEqual(outputMasked[0].faces,Array.from(maskBytes),'native must preserve all mask bytes, including every unpainted triangle');
    const twice = await reopen(out);
    assert.deepEqual(tagSemantics(twice,owner),tagSemantics(out,owner),'second round-trip remains stable');
    return {kind,webCodecFixture:true,triangleCount,maskBytes:maskBytes.length,maskedFaces:[0],twoNativeRoundTrips:true};
  });

  await scenario('material-update-json','Registered material.update accepts its advertised material object over the JSON bridge',async()=>{
    const m = await material('Editable'), changed = {...params,rough:12.25};
    await call('material.update',{materialId:m.id,material:changed,recordUndo:true});
    assert.equal(Array.from((await exported()).prop(m.uid,'parameters'))[4],12.25);
    await history('undo');assert.equal(Array.from((await exported()).prop(m.uid,'parameters'))[4],params.rough);
    return {jsonMaterialAccepted:true,undo:true};
  });

  await scenario('auto-split','Shared material auto-splits on target-local edit with 1 Undo/Redo and HASH persistence',async()=>{
    const a = await mesh(), b = await mesh();
    const shared = await material('Shared Finish');
    await call('material.assign',{id:a,material:shared.uid});
    await call('material.assign',{id:b,material:shared.uid});
    const beforeCount = (await state()).materials.length;
    const beforeDepth = (await call('edit.history',{action:'status'})).undoDepth;
    const splitRes = await call('material.autoSplitEdit',{materialId:shared.id,targets:[a],material:{...params,rough:88.5}});
    assert.equal(splitRes.split,true,'editing one owner of a shared material must split');
    assert.equal(splitRes.rejoined,false);
    assert.equal((await state()).materials.length,beforeCount+1,'auto-split creates exactly one new material');
    assert.equal((await call('edit.history',{action:'status'})).undoDepth,beforeDepth+1,'auto-split edit is one Undo entry');
    const doc = await exported();
    assert.equal(tags(doc,a)[0].material,splitRes.uid,'target owner binds split material');
    assert.equal(tags(doc,b)[0].material,shared.uid,'unselected owner retains original shared material');
    assert.equal(Array.from(doc.prop(splitRes.uid,'parameters'))[4],88.5);
    assert.equal(Array.from(doc.prop(shared.uid,'parameters'))[4],params.rough);
    await history('undo');
    const undone = await exported();
    assert.equal((await state()).materials.length,beforeCount,'Undo removes split material');
    assert.equal(tags(undone,a)[0].material,shared.uid,'Undo restores original sharing on target');
    await history('redo');
    const redone = await exported();
    assert.equal((await state()).materials.length,beforeCount+1,'Redo restores split material');
    assert.equal(tags(redone,a)[0].material,splitRes.uid,'Redo restores split binding');
    return {splitMaterialId:splitRes.materialId,beforeCount,afterCount:(await state()).materials.length};
  },'P2');

  await scenario('auto-rejoin','Editing a split/unique material back to match an existing material auto-rejoins cleanly',async()=>{
    const a = await mesh(), b = await mesh();
    const mA = await material('Mat A',{rough:15});
    const mB = await material('Mat B',{rough:75});
    await call('material.assign',{id:a,material:mA.uid});
    await call('material.assign',{id:b,material:mA.uid});
    // 1. commitAutoSplitMaterialEdit rejoin: split target 'a' from shared mA directly to mB's parameters -> rejoins mB in 1 Undo!
    const depthBefore = (await call('edit.history',{action:'status'})).undoDepth;
    const rejoinSplit = await call('material.autoSplitEdit',{materialId:mA.id,targets:[a],material:{...params,rough:75}});
    assert.equal(rejoinSplit.rejoined,true,'matching existing mB during auto-split must rejoin');
    assert.equal(rejoinSplit.uid,mB.uid,'rejoined material must be mB');
    assert.equal((await state()).materials.length,2,'rejoin must not leave a duplicate material behind');
    assert.equal((await call('edit.history',{action:'status'})).undoDepth,depthBefore+1,'split-rejoin is 1 Undo');
    assert.equal(tags(await exported(),a)[0].material,mB.uid);
    await history('undo');
    assert.equal(tags(await exported(),a)[0].material,mA.uid,'Undo restores original mA binding');
    await history('redo');
    assert.equal(tags(await exported(),a)[0].material,mB.uid,'Redo restores rejoined mB binding');
    // 2. deduplicateMaterialIfIdenticalWithUndo: edit unique mB (only used by a) back to match mA -> rejoins mA and removes duplicate!
    const rejoinUnique = await call('material.autoSplitEdit',{materialId:mB.id,targets:[a],material:{...params,rough:15}});
    assert.equal(rejoinUnique.rejoined,true,'editing unique material to match mA must deduplicate');
    assert.equal(rejoinUnique.uid,mA.uid);
    assert.equal((await state()).materials.length,1,'deduplicated material removed cleanly');
    assert.equal(tags(await exported(),a)[0].material,mA.uid);
    return {rejoinSplitUid:rejoinSplit.uid,rejoinUniqueUid:rejoinUnique.uid,finalMaterials:(await state()).materials.length};
  },'P2');

  await scenario('cleanup-deduplicate','material.cleanup removes unused and duplicate materials while preserving face masks with 1 Undo/Redo',async()=>{
    const owner = await mesh();
    const base = await material('Base',{rough:20});
    const dup = await material('Base Duplicate',{rough:20});
    const unused = await material('Unused',{rough:90});
    const masked = await material('Face Masked',{rough:55});
    await call('material.assign',{id:owner,material:dup.uid});
    await call('material.assign',{id:owner,material:masked.uid,faces:[0]});
    assert.equal((await state()).materials.length,4);
    const depthBefore = (await call('edit.history',{action:'status'})).undoDepth;
    const res = await call('material.cleanup',{});
    assert.equal(res.removed,2,'cleanup removes unused + duplicate material');
    assert.equal(res.remaining,2,'base + face-masked material remain');
    assert.equal((await call('edit.history',{action:'status'})).undoDepth,depthBefore+1,'cleanup is 1 Undo');
    const afterDoc = await exported();
    const afterTags = tags(afterDoc,owner);
    assert.ok(afterTags.some(t=>t.material===base.uid&&!t.faces),'duplicate base remapped onto canonical base');
    assert.ok(afterTags.some(t=>t.material===masked.uid&&t.faces&&bit(t.faces,0)),'face-masked material preserved');
    assert.ok(!(afterDoc.get(H.K.materials)||[]).includes(unused.uid),'unused material removed');
    await history('undo');
    assert.equal((await state()).materials.length,4,'Undo restores all 4 materials');
    await history('redo');
    assert.equal((await state()).materials.length,2,'Redo re-applies cleanup');
    return {removed:res.removed,remaining:res.remaining};
  },'P2');

  return {scope:'Production CPU bridge only; source/encoded-byte/authoring/history/HASH checks do not qualify WIC, GPU shading, material previews, or DX12 UI'};
}

main().catch(error => { console.error(error); process.exitCode = 1; });
