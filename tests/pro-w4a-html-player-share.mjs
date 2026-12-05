#!/usr/bin/env node
/**
 * Product HTML Player / Share interoperability gate. Node >= 22, no npm packages.
 *
 * Run: node tests/pro-w4a-html-player-share.mjs
 *      node tests/pro-w4a-html-player-share.mjs --section=matrix --case=unicode
 *      node tests/pro-w4a-html-player-share.mjs --report=/tmp/w4a.json
 * Bridge: --bridge=<path>, FRAME_NATIVE_CORE_BRIDGE, native/build/**, then PATH.
 * Build: cmake -S native -B native/build/cpu -DFRAME_CPU_TESTS_ONLY=ON
 *        cmake --build native/build/cpu --target frame_core_bridge -j 3
 *
 * Exit 0 = all requested checks passed, 1 = product contract failures,
 * 2 = unavailable prerequisite / harness failure. Known defects are NOT xfails.
 * Only the optional --report path is written. Temporary files are cleaned up.
 * The default run includes REAL 16 MiB packed and 512 MiB decoded boundaries.
 * Each 512 MiB probe runs in its own timed child process to release its memory.
 * CPU evidence covers shipped exporters, parsers, HASH metadata and bootstrap;
 * it does not certify browser CSP enforcement, WebGPU pixels or Windows EXE UI.
 */
import assert from 'node:assert/strict';
import {access, readFile, readdir, stat, writeFile, mkdtemp, rm} from 'node:fs/promises';
import {constants} from 'node:fs';
import {createHash, webcrypto} from 'node:crypto';
import {spawn, spawnSync} from 'node:child_process';
import {Readable} from 'node:stream';
import {createGzip, gzipSync, gunzipSync} from 'node:zlib';
import {tmpdir} from 'node:os';
import {dirname, join, resolve, delimiter} from 'node:path';
import {fileURLToPath} from 'node:url';
import vm from 'node:vm';
import {H} from './hash-codec-fixture.mjs';
import {connectNativeBridge} from './native-bridge.mjs';
import {authorRuntime} from './scene-data-runtime.mjs';

const SELF = fileURLToPath(import.meta.url), ROOT = resolve(dirname(SELF), '..');
const MiB = 1024 * 1024, BLOCK = 192 * 1024;
const option = (name, fallback = '') => process.argv.find(a => a.startsWith(`--${name}=`))?.slice(name.length + 3) ?? fallback;
const sha = value => createHash('sha256').update(value).digest('hex');
const stableId = name => sha('frame-pro-w4a-v1:' + name).slice(0, 32);
const I = () => [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0];
const errorInfo = e => ({name: e?.name || 'Error', code: e?.code, message: String(e?.message || e).slice(0, 1800)});
const html = await readFile(join(ROOT, 'index.html'), 'utf8');
function section(start, end = '\n') {
  const a = html.indexOf(start), b = html.indexOf(end, a + start.length);
  assert.ok(a >= 0 && b > a, 'Shipped source boundary: ' + start);
  return html.slice(a, b);
}
const shareSource = section('async function frameShareURL(){', "$('btnShare').onclick");
function shareRuntime(blob) {
  const context = vm.createContext({Blob, Response, CompressionStream, DecompressionStream,
    Uint8Array, atob, btoa, window: {frameEngine: {saveHash: async () => blob}}});
  return vm.runInContext(shareSource + '\n({encode:frameShareURL,decode:frameDecodeShare})', context);
}
const shareValue = url => new URL(url).hash.slice('#scene='.length);
const shareURL = packed => 'https://mozg4d.github.io/frame/#scene=v1.' + Buffer.from(packed).toString('base64url');

async function findBridge() {
  const explicit = option('bridge', process.env.FRAME_NATIVE_CORE_BRIDGE || '');
  const executable = async path => {
    try {return (await stat(path)).isFile() && (await access(path, process.platform === 'win32' ? constants.F_OK : constants.X_OK), true);}
    catch {return false;}
  };
  if (explicit) {
    const path = resolve(explicit);
    assert.ok(await executable(path), 'Configured bridge is missing or not executable: ' + path);
    return path;
  }
  const names = process.platform === 'win32' ? ['frame_core_bridge.exe', 'frame_core_bridge'] : ['frame_core_bridge', 'frame_core_bridge.exe'];
  for (const dir of ['native/build/cpu', 'native/build/RelWithDebInfo', 'native/build/Release', 'native/build/Debug', 'native/build']) {
    for (const name of names) {const path = join(ROOT, dir, name); if (await executable(path)) return path;}
  }
  const search = async (dir, depth) => {
    const rows = await readdir(dir, {withFileTypes: true}).catch(() => []);
    rows.sort((a, b) => a.name.localeCompare(b.name));
    for (const row of rows) if (row.isFile() && names.includes(row.name) && await executable(join(dir, row.name))) return join(dir, row.name);
    if (depth) for (const row of rows) if (row.isDirectory() && row.name !== 'CMakeFiles') {
      const found = await search(join(dir, row.name), depth - 1); if (found) return found;
    }
  };
  const built = await search(join(ROOT, 'native/build'), 4); if (built) return built;
  for (const dir of (process.env.PATH || '').split(delimiter).filter(Boolean)) for (const name of names) {
    const path = join(dir, name); if (await executable(path)) return path;
  }
  throw Error('frame_core_bridge not found. Build the CPU target or set FRAME_NATIVE_CORE_BRIDGE.');
}

// Small HTML host adapter, based on the existing html-player-package-cpu test.
// Raw script/style contents are never interpreted as markup. This avoids false
// CDN findings in embedded popup shells, shader text, URLs and documentation.
function entities(text) {
  return text.replace(/&(#x[\da-f]+|#\d+|amp|lt|gt|quot|apos);/gi, (_, entity) => {
    const e = entity.toLowerCase(), named = {amp: '&', lt: '<', gt: '>', quot: '"', apos: "'"};
    return named[e] ?? String.fromCodePoint(e.startsWith('#x') ? parseInt(e.slice(2), 16) : parseInt(e.slice(1), 10));
  });
}
function parseHTML(source) {
  const rows = []; let cursor = 0, inHead = false;
  while (cursor < source.length) {
    const at = source.indexOf('<', cursor); if (at < 0) break;
    if (source.startsWith('<!--', at)) {const end = source.indexOf('-->', at + 4); cursor = end < 0 ? source.length : end + 3; continue;}
    if (/^[!?]/.test(source[at + 1])) {const end = source.indexOf('>', at + 2); cursor = end < 0 ? source.length : end + 1; continue;}
    if (source[at + 1] === '/') {
      const end = source.indexOf('>', at + 2); if (end < 0) break;
      if (source.slice(at + 2, end).trim().toLowerCase() === 'head') inHead = false;
      cursor = end + 1; continue;
    }
    let p = at + 1; while (p < source.length && /[\w-]/.test(source[p])) p++;
    const tag = source.slice(at + 1, p).toLowerCase(); if (!tag) {cursor = p + 1; continue;}
    if (tag === 'head') inHead = true;
    const attrs = {};
    while (p < source.length) {
      while (/\s/.test(source[p] || 'x')) p++;
      if (source[p] === '>' || source[p] === '/' && source[p + 1] === '>') {p += source[p] === '/' ? 2 : 1; break;}
      const keyStart = p; while (p < source.length && !/[\s=/>]/.test(source[p])) p++;
      const key = source.slice(keyStart, p).toLowerCase();
      if (!key) {p++; continue;}
      while (/\s/.test(source[p] || 'x')) p++;
      let value = '';
      if (source[p] === '=') {
        p++; while (/\s/.test(source[p] || 'x')) p++;
        const quote = source[p];
        if (quote === '"' || quote === "'") {
          const end = source.indexOf(quote, ++p); value = source.slice(p, end < 0 ? source.length : end); p = end < 0 ? source.length : end + 1;
        } else {const begin = p; while (p < source.length && !/[\s>]/.test(source[p])) p++; value = source.slice(begin, p);}
      }
      attrs[key] = entities(value);
    }
    let text = '';
    if (tag === 'script' || tag === 'style') {
      const close = new RegExp('</' + tag + '\\s*>', 'ig'); close.lastIndex = p; const match = close.exec(source);
      text = source.slice(p, match ? match.index : source.length); p = match ? close.lastIndex : source.length;
    }
    rows.push({tag, attrs, text, head: inHead, offset: at}); cursor = p;
  }
  return rows;
}
class Element {
  constructor(row) {
    this.row = row; this.tagName = row.tag.toUpperCase(); this.textContent = row.text; this.removed = false;
    this.dataset = Object.fromEntries(Object.entries(row.attrs).filter(([k]) => k.startsWith('data-')).map(([k, v]) => [k.slice(5).replace(/-([a-z])/g, (_, c) => c.toUpperCase()), v]));
  }
  getAttribute(name) {return this.row.attrs[name] ?? null;}
  setAttribute(name, value) {this.row.attrs[name] = String(value);}
  get id() {return this.getAttribute('id') || '';}
  get rel() {return this.getAttribute('rel') || '';}
  get content() {return this.getAttribute('content') || '';}
  remove() {this.removed = true;}
}
class Document {
  constructor(source) {
    this.rows = parseHTML(source).map(row => new Element(row));
    this.documentElement = this.rows.find(e => e.tagName === 'HTML');
    this.head = {querySelectorAll: selector => this.querySelectorAll(selector).filter(e => e.row.head)};
  }
  querySelectorAll(selector) {
    const choices = selector.split(',').map(s => s.trim());
    return this.rows.filter(e => !e.removed && choices.some(choice => {
      const m = /^([\w-]+)(?:\[([\w-]+)(?:=["']?([^\]"']*)["']?)?\])?$/.exec(choice);
      assert.ok(m, 'Unsupported fixture selector: ' + choice);
      return e.row.tag === m[1] && (!m[2] || Object.hasOwn(e.row.attrs, m[2]) && (m[3] === undefined || e.getAttribute(m[2]) === m[3]));
    }));
  }
  querySelector(selector) {return this.querySelectorAll(selector)[0] || null;}
  getElementById(id) {return this.rows.find(e => !e.removed && e.id === id) || null;}
}
class DOMParser {parseFromString(source) {return new Document(source);}}
const packageGlobals = {Blob, URL, TextEncoder, Uint8Array, Map, Set, atob, btoa, crypto: webcrypto, DOMParser};
function createPackager() {
  return vm.runInNewContext(section('function createFrameHTMLPackage(', '// End self-contained HTML package.') + '\ncreateFrameHTMLPackage()', packageGlobals);
}

async function packRecords(records) {
  const parts = [];
  for (const row of records.values()) parts.push((await H.pack(row)).blob);
  return new Blob(parts, {type: 'application/x-frame-hash'});
}
async function readRecords(blob) {
  const reader = H.reader(blob), index = await reader.index(), records = new Map();
  for (const [id, row] of index) records.set(id, {id, type: row.type, value: await reader.read(row)});
  assert.equal(records.get(H.K.version)?.value[0], 1, 'HASH v1');
  assert.ok(Array.isArray(records.get(H.K.all)?.value), 'HASH owner list');
  return records;
}
function normalized(value) {
  if (ArrayBuffer.isView(value)) return Array.from(value, normalized);
  if (Array.isArray(value)) return value.map(normalized);
  if (value && typeof value === 'object') return Object.fromEntries(Object.keys(value).sort().map(k => [k, normalized(value[k])]));
  return Object.is(value, -0) ? 0 : value;
}
const fingerprint = records => sha(JSON.stringify([...records].sort(([a], [b]) => a.localeCompare(b)).map(([id, r]) => [id, r.type, normalized(r.value)])));
const recordValue = (records, owner, field) => records.get(field ? H.address(owner, field) : owner)?.value;
function near(actual, expected, label, tolerance = 2e-10) {
  if (typeof expected === 'number') {
    assert.ok(Number.isFinite(actual) && Math.abs(actual - expected) <= tolerance * Math.max(1, Math.abs(expected)), `${label}: expected ${expected}, got ${actual}`);
  } else if (Array.isArray(expected) || ArrayBuffer.isView(expected)) {
    assert.ok(actual && actual.length === expected.length, `${label}: length ${actual?.length}, expected ${expected.length}`);
    for (let i = 0; i < expected.length; i++) near(actual[i], expected[i], `${label}[${i}]`, tolerance);
  } else if (expected && typeof expected === 'object') {
    assert.ok(actual && typeof actual === 'object', label + ': missing object');
    for (const key of Object.keys(expected)) near(actual[key], expected[key], label + '.' + key, tolerance);
  } else assert.equal(actual, expected, label);
}

// The generator uses the shipped SPL1 codec and defaults, with deterministic IDs.
// The full Web metadata preflight is installed below before any fixture is used.
let model, preflight;
function createModelCodecs() {
  const deps = {FramePlugins: {owner: () => null}, FrameAuthorData: {error: message => {throw Error(message);}}};
  const source = [
    section('const boltLabels = '), section('const approximation = ', '\nconst generatorTypes ='),
    section('const defaults = fields => {', '// Immutable native record leases.'),
    section('const FrameParameters=(()=>{', 'const FrameFields='),
    section('function frameCellLoops('), section('function createFrameSplineCodec(types){', '// The cubic kernel, workers and GPU pipelines are lazy'),
    section('  const liveChanges=new WeakMap()', '\n  const special='), section('  const special=new Set('),
    section('  function restore(n,s){if(!s)return;n.type=s.type;', '  const isEditing='),
    section('    const FM=(()=>{', '    const CAMERA_RELATIVE_WGSL='),
    'return {S:shapeCodec,restore,definitions,defaults,FM,FrameParameters,stockCarAsset,frameCreaseAngleKey,validFrameCreaseAngle};',
  ].join('\n');
  return Function('FramePlugins', 'FrameAuthorData', source)(deps.FramePlugins, deps.FrameAuthorData);
}

function fixture(name, number) {
  const records = new Map(), owners = [], nodes = [], assets = [], expectations = [];
  const put = (id, type, value) => records.set(id, {id, type, value});
  const field = (owner, key, type, value) => put(H.address(owner, key), type, value);
  const camera = new Float64Array([.4 + number / 100, .3, 1.7, 12, -9, 100, 200, 300, 800, 550, -900, 1400,
    10, 20, 600, 30, 40, 700, 50, 60, 800, 2, 0, number % 9, (number + 2) % 9, (number + 4) % 9, (number + 6) % 9]);
  const units = new Uint8Array([number % 7, (number + 2) % 7]);
  const global = {version: 1, frame: 0, total: 240, materials: [], documentation: `# ${name}\n\nDeterministic product scene ${number}.`};
  put(H.K.version, H.T.uint32, new Uint32Array([1])); put(H.K.all, H.T.ids, owners);
  put(H.K.camera, H.T.float64, camera); put(H.K.units, H.T.bytes, units); put(H.K.parameters, H.T.value, global);
  function add(type, label, params = {}, parent = null, matrix = I(), data) {
    const id = stableId(name + ':object:' + owners.length); owners.push(id);
    const node = {id, nativeHash: id, type, name: label, params, tags: []}; nodes.push(node);
    field(id, 'type', H.T.bytes, Uint8Array.of(['group', 'spline', 'render', 'instance'].includes(type) ? 0 : 1));
    field(id, 'name', H.T.text, label); field(id, 'matrix', H.T.float64, Float64Array.from(matrix));
    field(id, 'flags', H.T.bytes, Uint8Array.of(3)); if (parent) field(id, 'parent', H.T.ids, [parent]);
    if (!['group', 'mesh'].includes(type)) field(id, 'spline', H.T.bytes, model.S.encode({type, params, ...(data ? {data} : {})}));
    expectations.push({id, name: label, type, parent, matrix, params, data});
    return id;
  }
  return {name, records, owners, nodes, assets, expectations, global, camera, units, put, field, add,
    resources: new Map(), filename: name + '.hash'};
}
function cage() {
  const data = {version: 2, next: 10, approximation: {angle: 14}, vertices: {
    v0: [0, 0, 0], v1: [120, 0, 10], v2: [120, 80, 35], v3: [0, 80, -5]}, segments: {},
    sequences: [{id: 'q0', closed: true, first: 'v0', segments: ['e0', 'e1', 'e2', 'e3']}], freeHandles: {}};
  for (let i = 0; i < 4; i++) {
    const a = 'v' + i, b = 'v' + ((i + 1) % 4), delta = data.vertices[b].map((v, k) => (v - data.vertices[a][k]) / 3);
    data.segments['e' + i] = {id: 'e' + i, a, b, ha: delta.map((v, k) => v + (k === 2 ? 8 : 0)),
      hb: delta.map((v, k) => -v + (k === 2 ? 8 : 0)), soft: true, sequence: 'q0'};
  }
  return data;
}
function mesh(f, label, parent = null) {
  const id = f.add('mesh', label, {}, parent);
  const positions = new Float32Array([0, 0, 0, 100, 0, 0, 100, 80, 0, 0, 80, 0]);
  const indices = new Uint32Array([0, 1, 2, 0, 2, 3]);
  f.field(id, 'positions', H.T.float32, positions); f.field(id, 'indices', H.T.uint32, indices);
  f.expectations.find(e => e.id === id).geometry = {positions, indices};
  return id;
}
function addMaterial(f, object, {bytes, path, opacity = 0, label = 'Material'} = {}) {
  const n = (f.materials ??= []).length, uid = stableId(f.name + ':material:' + n), asset = stableId(f.name + ':asset:' + n), tag = stableId(f.name + ':tag:' + n);
  const params = new Float64Array([213, 63, 47, 0, 31, 12, opacity, 0, 4, 0, 0, 0, 2, 50, 100, 0, 1, 1.52, 4, 1.4]);
  const maps = [asset, asset, H.K.zero, H.K.zero, H.K.zero, H.K.zero, H.K.zero, H.K.zero];
  f.materials.push({uid, params, maps, name: label, object, tag, asset, bytes, path});
  f.put(H.K.materials, H.T.ids, f.materials.map(m => m.uid)); f.put(H.K.assets, H.T.ids, f.materials.map(m => m.asset));
  f.field(uid, 'name', H.T.text, label); f.field(uid, 'parameters', H.T.float64, params); f.field(uid, 'maps', H.T.ids, maps);
  f.field(object, 'tags', H.T.ids, [tag]); f.field(tag, 'material', H.T.ids, [uid]);
  if (bytes) f.field(asset, 'image', H.T.bytes, new Uint8Array(bytes)); else f.field(asset, 'path', H.T.text, path);
  f.assets.push({uid: asset, ...(bytes ? {bytes} : {path})});
}
async function makeFixtures() {
  const imagePath = 'frame-icon-192.png', png = await readFile(join(ROOT, imagePath));
  const out = [];
  let f = fixture('primitives', 0);
  for (const [i, type] of ['cube', 'sphere', 'cylinder', 'tube', 'bolt', 'nut', 'washer'].entries()) {
    const m = I(); m[9] = i * 160;
    f.add(type, 'Part ' + type, type === 'cube' ? {'size x': 83, 'size y': 91, 'size z': 47} : {}, null, m);
  }
  out.push(f);
  f = fixture('spline-patch', 1);
  for (const mode of ['cad', 'organic']) {const patch = f.add('spline_patch', mode + ' patch', {mode, subdivision: 6, 'auto lod': false}); f.add('spline', mode + ' cage', {'angle approximation': 14}, patch, I(), cage());}
  out.push(f);
  f = fixture('materials-embedded', 2);
  addMaterial(f, mesh(f, 'Transparent textured sheet'), {bytes: png, opacity: 63, label: 'Glass "alpha" & blue'});
  addMaterial(f, f.add('cube', 'Opaque textured cube'), {bytes: png, opacity: 0, label: 'Opaque paint'});
  out.push(f);
  f = fixture('cameras-environment', 3); f.add('sphere', 'Lighting subject');
  for (const environment of ['off', 'default', 'image']) {
    const params = {'resolution x': 960, 'resolution y': 540, samples: 17, renderer: 'Viewport', realtime: 'off',
      'realtime during navigation': false, environment, ...(environment === 'image' ? {'environment image': imagePath} : {})};
    f.add('render', 'Camera ' + environment, params);
  }
  f.resources.set(imagePath, new Blob([png], {type: 'image/png'})); out.push(f);
  f = fixture('animation', 4);
  const animated = f.add('cube', 'Animated part');
  f.global.frame = 17;
  const pose = I(); pose.splice(9, 3, 25 * 17 / 30, 50 * 17 / 30, -10 * 17 / 30);
  f.field(animated, 'matrix', H.T.float64, Float64Array.from(pose)); f.expectations.at(-1).matrix = pose;
  f.animation = {id: animated, path: 'position', keys: [[0, [0, 0, 0]], [30, [25, 50, -10]], [60, [100, 20, -40]]]};
  f.field(animated, 'parameters', H.T.value, {version: 1, tags: [], animation: [['position', {kind: 'number', dimensions: 3, base: [0, 0, 0],
    keys: f.animation.keys.map(([frame, v]) => [frame, {v, axes: [0, 1, 2], interp: 'hard', modes: ['hard', 'hard', 'hard'], auto: [false, false, false]}])}]]});
  out.push(f);
  f = fixture('hierarchy', 5); let parent = null;
  for (let i = 0; i < 4; i++) {const m = I(); m[3] = .13 + i * .03; m[6] = -.17; m[9] = 100 + i * 20; m[10] = -12;
    parent = f.add('group', 'Assembly level ' + i, {}, parent, m); const pivot = I(); pivot[9] = 7; pivot[10] = 11; f.field(parent, 'pivot', H.T.float64, Float64Array.from(pivot));
    f.expectations.at(-1).pivot = pivot;}
  const source = f.add('cube', 'Shared source', {'size x': 40}, parent), placement = I(); placement[11] = 150;
  f.add('instance', 'Placed copy', {object: source}, parent, placement); out.push(f);
  f = fixture('unicode-doc', 6);
  const hostile = 'Кириллица 日本語 🧩 </script><script>globalThis.__w4aInjected=true</script> " \' & < >\u2028\u2029';
  f.add('cube', hostile); f.add('group', 'е\u0308 / ё / 😀');
  f.global.documentation = '# Документ\n' + hostile + '\n\tЛиния с "кавычками" и & амперсандом.\r\n';
  f.filename = hostile + '.hash'; out.push(f);
  f = fixture('mixed-resources', 7); const root = f.add('group', 'Product presentation');
  addMaterial(f, mesh(f, 'Path texture', root), {path: imagePath, opacity: 17, label: 'Path material'});
  f.add('text', 'Outlined text', {text: 'Frame / Тест & "CAD"'}, root);
  const patch = f.add('spline_patch', 'Product shell', {mode: 'organic', subdivision: 6}, root);
  f.add('spline', 'Shell cage', {}, patch, I(), cage());
  f.add('render', 'Product camera', {environment: 'default', renderer: 'Viewport', samples: 23}, root);
  f.global.authorData = {version: 1, revision: 1, records: [{id: stableId('player-assets'), revision: 1, refs: [], kind: 'opaque', name: 'Presentation assets',
    payload: {format: 'frame.player-assets', version: 1, data: {resources: ['frame-icon.svg']}}}]};
  f.resources.set(imagePath, new Blob([png], {type: 'image/png'})); f.resources.set('frame-icon.svg', new Blob([await readFile(join(ROOT, 'frame-icon.svg'))], {type: 'image/svg+xml'}));
  out.push(f);
  for (const f of out) {f.blob = await packRecords(f.records); f.hashSHA256 = sha(Buffer.from(await f.blob.arrayBuffer()));}
  return out;
}

// Real frameSaveHTML orchestration and real packager; host seams supply a ready
// authoring snapshot and local resource bytes instead of a renderer/network.
async function webExport(f, packager, sourceIdentity) {
  const requests = [], calls = [], base = 'https://mozg4d.github.io/frame/';
  // Execute the real empty-catalogue path as well: even a core-only Player
  // packages plugins/index.json and plugins/icons.json. No plugin is activated.
  const pluginExport = Function('nodes', 'owner', 'tagOwners', 'entries', 'tagDefinitions', 'discover',
    section('  async function exportResources(add,extra=[]){', '  function list(){') + ';return exportResources;')(
    f.nodes, () => null, new Map(), new Map(), {}, async id => {throw Error('Unexpected plugin fixture: ' + id);});
  const host = {Blob, URL, sceneFileName: f.filename, document: {baseURI: base + 'index.html'},
    frameHTMLSourceIdentity: Promise.resolve(sourceIdentity), FrameHTMLPackage: packager,
    nodes: f.nodes, FrameAuthorData: {documentToken: 'fixed-document', root: () => f.global.authorData || {records: []}},
    FrameScenePrograms: {exportPlans: () => []},
    FrameFileSources: {flush: async () => {calls.push('files');}, exportResources: async () => null},
    FramePlugins: {flush: async () => {calls.push('plugins');}, exportResources: pluginExport},
    frameMaterialState: () => ({assets: f.assets}), frameMaterialAssets: new Map(f.assets.map(a => [a.uid, a])),
    window: {frameEngine: {fileEditStamp: 19, animationFlush: async () => {calls.push('animation');}, saveHash: async () => {calls.push('hash'); return f.blob;}}},
    fetch: async value => {
      const url = new URL(String(value)); requests.push(url.href);
      assert.equal(url.origin + '/frame/', base, 'Export resource origin');
      const path = decodeURIComponent(url.pathname.slice('/frame/'.length));
      if (path === 'index.html') return {ok: true, url: url.href, text: async () => html};
      const blob = f.resources.get(path); if (!blob) return {ok: false, status: 404, url: url.href};
      return {ok: true, url: url.href, type: 'basic', blob: async () => blob};
    },
  };
  const code = section('function framePlayerAssets(root,owners){', 'async function saveSceneFile(');
  const save = vm.runInNewContext(code + '\nframeSaveHTML', host);
  const result = await save(f.filename.replace(/\.hash$/, '.html'));
  assert.deepEqual(calls, ['files', 'animation', 'plugins', 'hash']);
  return {blob: result, requests};
}

const classic = row => row.tag === 'script' && !row.attrs.src && (!row.attrs.type || /^(?:text|application)\/(?:java|ecma)script$/i.test(row.attrs.type));
const executableScript = row => classic(row) || row.tag === 'script' && row.attrs.type === 'module';
const syntaxCache = new Set();
function checkScriptSyntax(rows) {
  let count = 0;
  for (const row of rows.filter(executableScript)) {
    count++; const key = (row.attrs.type || 'classic') + sha(row.text);
    if (syntaxCache.has(key)) continue;
    if (row.attrs.type === 'module') {
      const result = spawnSync(process.execPath, ['--input-type=module', '--check'], {input: row.text, encoding: 'utf8', timeout: 30000});
      assert.equal(result.status, 0, result.stderr || result.error?.message);
    } else new vm.Script(row.text, {filename: row.attrs.id || 'player-inline.js'});
    syntaxCache.add(key);
  }
  assert.ok(count > 0, 'At least one executable script'); return count;
}
function outsideResources(rows) {
  const refs = [], allowed = value => /^(?:data:|blob:|#)/i.test(value);
  const attributes = {script: ['src'], link: ['href'], img: ['src', 'srcset'], source: ['src', 'srcset'], video: ['src', 'poster'],
    audio: ['src'], iframe: ['src'], object: ['data'], embed: ['src'], input: ['src'], track: ['src']};
  for (const row of rows) {
    for (const attr of attributes[row.tag] || []) if (row.attrs[attr] && !allowed(row.attrs[attr])) refs.push(`${row.tag}[${attr}]=${row.attrs[attr]}`);
    for (const css of [row.attrs.style || '', row.tag === 'style' ? row.text : '']) {
      for (const m of css.matchAll(/url\(\s*['"]?([^'"\s)]+)|@import\s+['"]([^'"]+)/gi)) if (!allowed(m[1] || m[2])) refs.push('CSS=' + (m[1] || m[2]));
    }
  }
  return refs;
}
function bootPlayer(text) {
  const document = new Document(text), manifest = document.getElementById('frame-player-manifest');
  assert.ok(manifest, 'Authentic Player manifest is missing');
  const metadata = JSON.parse(manifest.textContent), urls = [];
  class LocalURL extends URL {static createObjectURL(blob) {const url = URL.createObjectURL(blob); urls.push(url); return url;}}
  let requests = 0;
  const context = vm.createContext({...packageGlobals, URL: LocalURL, document, location: new URL('file:///offline/review/player.html'),
    fetch: () => {requests++; throw Error('Player bootstrap attempted network access');}});
  context.window = context;
  const scripts = document.querySelectorAll('script').filter(e => classic(e.row));
  const boot = scripts.find(e => e.textContent.includes("getElementById('frame-player-manifest')"));
  assert.ok(boot, 'Player bootstrap is missing');
  assert.ok(boot.row.offset < document.rows.find(e => e.row.tag === 'script' && sha(e.textContent) === originalScripts[0]?.hash)?.row.offset, 'Player bootstrap precedes application startup');
  vm.runInContext(boot.textContent, context, {timeout: 10000});
  assert.ok(context.frameHTMLPlayer?.scene instanceof Blob, 'Bootstrap must restore a Blob');
  return {player: context.frameHTMLPlayer, metadata, document, context, requests: () => requests, close: () => urls.forEach(url => URL.revokeObjectURL(url))};
}
const originalRows = parseHTML(html);
const originalScripts = originalRows.filter(executableScript).map(row => ({type: row.attrs.type || '', id: row.attrs.id || '', hash: sha(row.text)}));

const report = {schemaVersion: 1, suite: 'pro-w4a-html-player-share', status: 'BLOCKED',
  scope: 'CPU execution of shipped Web exporters, HASH preflight, URL routing and HTML bootstrap; real C++ core exports/imports. No browser/GPU/Windows UI qualification.',
  runtime: {node: process.version, platform: process.platform, arch: process.arch}, started: new Date().toISOString(), checks: [], scenes: []};
let api, bridgePath;
async function check(id, priority, fn) {
  const start = performance.now();
  try {const detail = await fn(); report.checks.push({id, priority, status: 'PASS', ms: performance.now() - start, ...(detail === undefined ? {} : {detail})}); return true;}
  catch (error) {report.checks.push({id, priority, status: 'FAIL', ms: performance.now() - start, error: errorInfo(error)}); process.stdout.write(`[FAIL ${priority}] ${id}: ${error.message.split('\n')[0]}\n`); return false;}
}
async function nativeExport(format, name) {
  const result = await api.call('scene.export', {format, name, includeData: true});
  try {
    assert.ok(result.id && typeof result.base64 === 'string', 'Native export transfer');
    const bytes = Buffer.from(result.base64, 'base64url');
    assert.equal(bytes.length, result.bytes, 'Native export byte count'); assert.equal(sha(bytes), result.sha256, 'Native export SHA-256');
    return new Blob([bytes], {type: format === 'html' ? 'text/html' : 'application/x-frame-hash'});
  } finally {if (result.id) await api.call('scene.export.release', {id: result.id});}
}
async function nativeOpen(blob) {
  await api.call('scene.open', {name: 'pro-w4a.hash', base64: Buffer.from(await blob.arrayBuffer()).toString('base64')});
}

async function fidelity(prefix, f, records) {
  const value = (owner, field) => recordValue(records, owner, field);
  await check(prefix + '/objects-transforms-hierarchy', 'P1', () => {
    assert.deepEqual(value(H.K.all), f.owners, 'Exact ordered owner identities');
    for (const e of f.expectations) {
      assert.equal(value(e.id, 'name'), e.name, 'Object name ' + e.id);
      assert.equal(value(e.id, 'parent')?.[0] || null, e.parent, e.name + ' parent');
      near(value(e.id, 'matrix') || I(), e.matrix, e.name + ' matrix');
      if (e.pivot) near(value(e.id, 'pivot'), e.pivot, e.name + ' pivot');
      if (e.geometry) {near(value(e.id, 'positions'), e.geometry.positions, e.name + ' positions', 2e-6); near(value(e.id, 'indices'), e.geometry.indices, e.name + ' indices', 0);}
    }
  });
  await check(prefix + '/doc-escaping', 'P1', () => assert.equal(value(H.K.parameters)?.documentation, f.global.documentation));
  if (f.global.authorData) await check(prefix + '/declared-player-assets', 'P1', () => {
    const records = value(H.K.parameters)?.authorData?.records || [];
    for (const expected of f.global.authorData.records) {
      const actual = records.find(r => r.id === expected.id); assert.ok(actual, 'Player asset declaration identity');
      near(actual.payload, expected.payload, 'Player asset declaration');
    }
  });
  await check(prefix + '/viewport-camera', 'P1', () => near(value(H.K.camera)?.slice(0, 23), f.camera.slice(0, 23), 'Saved 23-value camera'));
  await check(prefix + '/four-view-shading', 'P1', () => near(value(H.K.camera)?.slice(23), f.camera.slice(23), 'Saved four shading modes', 0));
  await check(prefix + '/display-and-rescale-units', 'P2', () => near(value(H.K.units), f.units, 'Independent display/rescale units', 0));
  await check(prefix + '/shapes-cages-and-camera-environment', 'P1', () => {
    const differences = [];
    const verify = fn => {try {fn();} catch (error) {differences.push(error.message);}};
    for (const e of f.expectations.filter(e => !['group', 'mesh'].includes(e.type))) {
      let shape, restored;
      verify(() => {const bytes = value(e.id, 'spline'); assert.ok(bytes?.length, e.name + ': missing authoring');
        shape = model.S.decode(bytes); restored = {nativeHash: e.id}; model.restore(restored, shape);});
      if (!shape || !restored?.params) continue;
      verify(() => assert.equal(shape.type, e.type, e.name + ' shape type'));
      // Shipped restore reads spline accuracy from the authored cage; Native
      // need not redundantly emit the same value in the shape parameter table.
      for (const [key, expected] of Object.entries(e.params)) verify(() => near(restored.params[key], expected, e.name + ' parameter ' + key));
      if (e.data) {
        verify(() => near(shape.data?.vertices, e.data.vertices, e.name + ' control points'));
        verify(() => near(shape.data?.approximation, e.data.approximation, e.name + ' accuracy'));
        verify(() => near(shape.data?.sequences, e.data.sequences, e.name + ' sequences'));
        for (const [id, edge] of Object.entries(e.data.segments)) verify(() => near(shape.data?.segments[id], edge, e.name + ' edge ' + id));
      }
    }
    assert.deepEqual(differences, [], 'Shape/camera/cage differences');
  });
  if (f.materials) await check(prefix + '/materials-textures-transparency', 'P1', () => {
    for (const m of f.materials) {
      assert.ok(value(H.K.materials)?.includes(m.uid), 'Material identity'); assert.ok(value(H.K.assets)?.includes(m.asset), 'Texture identity');
      assert.equal(value(m.uid, 'name'), m.name); near(value(m.uid, 'parameters'), m.params, '20 PBR channels');
      assert.deepEqual(value(m.uid, 'maps'), m.maps, 'Eight texture slots');
      const assigned = (value(m.object, 'tags') || []).some(tag => value(tag, 'material')?.[0] === m.uid); assert.ok(assigned, 'Material binding');
      if (m.bytes) assert.equal(sha(value(m.asset, 'image')), sha(m.bytes), 'Embedded PNG bytes'); else assert.equal(value(m.asset, 'path'), m.path, 'Texture path');
    }
  });
  if (f.animation) await check(prefix + '/animation', 'P1', () => {
    const global = value(H.K.parameters); assert.equal(global.frame, f.global.frame); assert.equal(global.total, f.global.total);
    const track = new Map(value(f.animation.id, 'parameters')?.animation || []).get(f.animation.path); assert.ok(track, 'Animation track');
    assert.equal(track.dimensions, 3); assert.equal(track.keys.length, f.animation.keys.length);
    for (let i = 0; i < track.keys.length; i++) {const [time, key] = track.keys[i]; assert.equal(time, f.animation.keys[i][0]);
      near(key.v, f.animation.keys[i][1], 'Animation value'); assert.equal(key.interp, 'hard');}
  });
}

async function inspectPlayer(prefix, f, blob) {
  const text = await blob.text(), rows = parseHTML(text); let boot, records;
  await check(prefix + '/document-and-js-syntax', 'P1', () => {
    assert.match(text, /^\s*<!doctype\s+html>/i); assert.match(text, /<\/html>\s*$/i);
    const scripts = checkScriptSyntax(rows); assert.equal(scripts, originalScripts.length + 1, 'Original scripts plus one bootstrap');
    return {scripts, bytes: blob.size};
  });
  await check(prefix + '/pristine-runtime', 'P1', () => {
    const hashes = rows.filter(executableScript).map(row => sha(row.text));
    for (const script of originalScripts) assert.equal(hashes.filter(h => h === script.hash).length, 1, 'Original runtime script unchanged');
    assert.deepEqual(rows.filter(r => r.tag === 'style').map(r => sha(r.text)), originalRows.filter(r => r.tag === 'style').map(r => sha(r.text)), 'Styles unchanged');
  });
  await check(prefix + '/zero-external-resources', 'P2', () => assert.deepEqual(outsideResources(rows), [], 'Unembedded resource references'));
  await check(prefix + '/network-policy', 'P1', () => {
    const policies = rows.filter(r => r.tag === 'meta' && r.attrs['http-equiv']?.toLowerCase() === 'content-security-policy');
    assert.equal(policies.length, 1); const policy = policies[0].attrs.content;
    for (const directive of ["default-src 'none'", 'connect-src blob: data:', 'worker-src blob: data:', "base-uri 'none'", "object-src 'none'"]) assert.ok(policy.includes(directive), directive);
    assert.ok(!/https?:|\*|\bself\b/.test(policy), 'No network origin admitted by the policy');
  });
  const booted = await check(prefix + '/bootstrap-and-HASH', 'P1', async () => {
    boot = bootPlayer(text); records = await readRecords(boot.player.scene);
    assert.equal(boot.requests(), 0, 'Offline bootstrap'); assert.equal(boot.context.__w4aInjected, undefined, 'Hostile text stays inert');
    assert.equal(boot.document.querySelectorAll('script[data-frame-player-bytes]').length, 0, 'Encoded chunks released');
    assert.equal(boot.document.getElementById('frame-player-manifest'), null, 'Manifest released');
    assert.equal(boot.metadata.files[0].size, boot.player.scene.size);
    return {hashBytes: boot.player.scene.size, records: records.size, resources: boot.metadata.files.length - 1};
  });
  if (!booted) {boot?.close(); return null;}
  try {
    await check(prefix + '/export-name', 'P2', () => assert.equal(boot.player.name, f.filename, 'Requested scene filename'));
    await check(prefix + '/plugin-catalogues', 'P1', async () => {
      for (const path of ['plugins/index.json', 'plugins/icons.json']) assert.deepEqual(JSON.parse(await boot.player.blob(path).text()), [], 'No-plugin catalogue ' + path);
    });
    await check(prefix + '/all-resource-bytes', 'P1', async () => {
      for (const [path, expected] of f.resources) {
        const restored = boot.player.blob(path); assert.equal(sha(Buffer.from(await restored.arrayBuffer())), sha(Buffer.from(await expected.arrayBuffer())), path);
        const url = boot.player.resource(path); assert.match(url, /^blob:/); assert.equal(url, boot.player.resource('./' + path));
        assert.equal(sha(Buffer.from(await (await fetch(url)).arrayBuffer())), sha(Buffer.from(await expected.arrayBuffer())), 'Blob URL bytes ' + path);
      }
      for (const path of ['missing.bin', 'https://outside.invalid/a.png', '../outside.bin']) assert.throws(() => boot.player.blob(path), /not embedded/i);
    });
    await check(prefix + '/bounded-output-size', 'P2', () => {
      const encoded = boot.metadata.files.reduce((n, file) => n + 4 * Math.ceil(file.size / 3), 0);
      const chunks = boot.metadata.files.reduce((n, file) => n + Math.ceil(file.size / BLOCK), 0);
      const base = Buffer.byteLength(html), ceiling = base + encoded + chunks * 180 + Buffer.byteLength(JSON.stringify(boot.metadata)) + 16384;
      assert.ok(blob.size >= base - 4096 + encoded && blob.size <= ceiling, `HTML ${blob.size} bytes outside expected base64 envelope; maximum ${ceiling}`);
      return {bytes: blob.size, sourceBytes: base, encodedBytes: encoded, ceiling};
    });
    await check(prefix + '/web-HASH-preflight', 'P1', async () => {
      const plan = await preflight(boot.player.scene); assert.equal(plan.objects.length, f.owners.length);
      assert.deepEqual(plan.importReport.ignoredFeatures, [], 'No authored features silently ignored by Web');
    });
    await fidelity(prefix, f, records);
    return {records, blob: boot.player.scene, bytes: blob.size};
  } finally {boot.close();}
}

function webOpenRouter() {
  const state = {loads: [], network: 0, empty: 0}; let handler;
  const host = {Blob, URL, URLSearchParams, location: new URL('https://mozg4d.github.io/frame/'),
    frameDecodeShare: shareRuntime().decode, register: (...args) => {handler = args.at(-1);}, obj: x => x, str: {},
    fail: (code, message) => {throw Object.assign(Error(message), {code});}, nodes: [], describeMany: x => x,
    sceneFileHandle: {name: 'sentinel.hash'}, settle: async () => {},
    frameIsModelFile: name => /\.(hash|obj|stl|gltf|glb|ply|vtk|3mf|svg|step|dxf)$/i.test(name),
    fetch: () => {state.network++; throw Error('Unexpected network request');},
    loadHash: async (blob, name) => {await preflight(blob); state.loads.push({blob, name});},
    canvas: {dataset: {}}, status: {}, button: {}, scene: null, document: {},
    getRenderer: async () => ({}), FrameWasmCore: {ready: Promise.resolve()}, FrameAuthorData: {invalidateDocument() {}},
    sceneFromMeshes: (_gpu, meshes) => {state.empty++; assert.equal(meshes.length, 0); return {};},
    installNativeRecords() {}, resetView() {}, nativeSceneEvent() {}, draw: async () => {},
  };
  const context = vm.createContext(host);
  vm.runInContext(section("      register('scene.open',"), context);
  const startup = vm.runInContext(section('    async function start(){\n      if(globalThis.frameHTMLPlayer)', '    const zipCRC32=') + '\nstart', context);
  return {state, context, open: url => handler({url}), start: url => {context.location = new URL(url); return startup();}};
}

async function matrix(fixtures, packager) {
  const identity = await packager.sourceIdentity(html);
  for (const f of fixtures.filter(f => !option('case') || f.name.includes(option('case')))) {
    process.stdout.write(`[scene] ${f.name}\n`);
    const row = {name: f.name, owners: f.owners.length, hashBytes: f.blob.size, hashSHA256: f.hashSHA256}; report.scenes.push(row);
    const valid = await check(`fixture/${f.name}/web-preflight`, 'P1', async () => {
      const plan = await preflight(f.blob); assert.equal(plan.objects.length, f.owners.length); assert.deepEqual(plan.importReport.ignoredFeatures, []);
    });
    if (!valid) {report.harnessFailure = 'Invalid generated fixture: ' + f.name; continue;}
    let web, native;
    await check(`html/${f.name}/web-export`, 'P1', async () => {const result = await webExport(f, packager, identity); web = result.blob; row.webRequests = result.requests;});
    const opened = await check(`html/${f.name}/native-import`, 'P1', () => nativeOpen(f.blob));
    if (opened) await check(`html/${f.name}/native-export`, 'P1', async () => {native = await nativeExport('html', f.filename.replace(/\.hash$/, '.html'));});
    let webPlayer, nativePlayer;
    if (web) {row.webHTMLBytes = web.size; webPlayer = await inspectPlayer(`html/${f.name}/web`, f, web);}
    if (native) {row.nativeHTMLBytes = native.size; nativePlayer = await inspectPlayer(`html/${f.name}/native`, f, native);}
    if (webPlayer) await check(`html/${f.name}/web-embedded-bytes-exact`, 'P1', async () => assert.equal(sha(Buffer.from(await webPlayer.blob.arrayBuffer())), f.hashSHA256));
    if (webPlayer && nativePlayer) await check(`html/${f.name}/web-native-core-parity`, 'P1', () => {
      for (const id of f.owners) for (const field of ['name', 'parent']) assert.deepEqual(recordValue(nativePlayer.records, id, field), recordValue(webPlayer.records, id, field), field);
      assert.equal(recordValue(nativePlayer.records, H.K.parameters)?.documentation, recordValue(webPlayer.records, H.K.parameters)?.documentation);
    });
    const share = shareRuntime(f.blob); let webURL, nativeURL;
    await check(`share/${f.name}/web-encode`, 'P1', async () => {webURL = await share.encode(); canonicalURL(webURL);});
    if (webURL) {
      await check(`share/${f.name}/web-self-roundtrip`, 'P1', async () => {
        const restored = await share.decode(shareValue(webURL)); assert.equal(sha(Buffer.from(await restored.arrayBuffer())), f.hashSHA256);
        await preflight(restored);
      });
      await api.call('scene.new');
      await api.call('scene.create', {type: 'group', name: 'URL import sentinel'});
      const imported = await check(`share/${f.name}/web-to-native`, 'P1', async () => {await api.call('scene.open', {url: webURL});});
      if (imported) {
        const round = await readRecords(await nativeExport('hash')); await fidelity(`share/${f.name}/web-to-native`, f, round);
        await check(`share/${f.name}/native-encode`, 'P1', async () => {nativeURL = (await api.call('scene.share')).url; canonicalURL(nativeURL);});
      }
    }
    if (nativeURL) {
      row.shareBases = {web: webURL.split('#')[0], native: nativeURL.split('#')[0]};
      let restored;
      await check(`share/${f.name}/native-to-web`, 'P1', async () => {
        const router = webOpenRouter(); await router.open(nativeURL); assert.equal(router.state.loads.length, 1); assert.equal(router.state.network, 0);
        restored = router.state.loads[0].blob;
      });
      if (restored) {
        await fidelity(`share/${f.name}/native-to-web`, f, await readRecords(restored));
        await check(`share/${f.name}/native-web-native-stability`, 'P1', async () => {
          const before = fingerprint(await readRecords(restored)), second = await shareRuntime(restored).encode();
          await api.call('scene.open', {url: second}); assert.equal(fingerprint(await readRecords(await nativeExport('hash'))), before);
        });
      }
    }
  }
}
function canonicalURL(url) {
  assert.match(url, /^https:\/\/[^#]+#scene=v1\.[A-Za-z0-9_-]+$/);
  const value = shareValue(url).slice(3); assert.ok(!/[+/=]/.test(value), 'Unpadded base64url alphabet');
  const bytes = Buffer.from(value, 'base64url'); assert.equal(bytes.toString('base64url'), value, 'Canonical pad bits');
  assert.ok(bytes.length <= 16 * MiB, 'Packed Share limit'); assert.equal(bytes[0], 31); assert.equal(bytes[1], 139);
}

async function routingAndNegatives(f, sentinel) {
  const raw = Buffer.from(await f.blob.arrayBuffer()), packed = gzipSync(raw), token = packed.toString('base64url');
  for (const [name, payload] of [['raw', raw.toString('base64url')], ['gzip', token]]) {
    const url = 'https://mozg4d.github.io/frame/#hash=' + payload;
    await check(`legacy/${name}/native-load`, 'P1', async () => {await api.call('scene.open', {url}); assert.deepEqual(recordValue(await readRecords(await nativeExport('hash')), H.K.all), f.owners);});
    for (const method of ['open', 'start']) await check(`legacy/${name}/web-${method}`, 'P1', async () => {
      const router = webOpenRouter(); await router[method](url); assert.equal(router.state.loads.length, 1, `Legacy link loaded (${router.state.empty} empty scene replacements)`);
      assert.equal(router.state.network, 0); assert.equal(sha(Buffer.from(await router.state.loads[0].blob.arrayBuffer())), sha(raw));
    });
  }
  await check('legacy/native-version-is-fragment-local', 'P2', () => api.call('scene.open', {url: 'https://v1.example/#hash=' + raw.toString('base64url')}));
  const badCRC = Buffer.from(packed); badCRC[badCRC.length - 8] ^= 0x80;
  const badSize = Buffer.from(packed); badSize[badSize.length - 4] ^= 1;
  const reserved = Buffer.from(packed); reserved[3] |= 0x80;
  const cases = [
    ['empty', 'v1.'], ['unsupported-version', 'v2.' + token], ['illegal-character', 'v1.' + token + '!'],
    ['one-base64-digit', 'v1.A'], ['truncated-gzip', 'v1.' + packed.subarray(0, -3).toString('base64url')],
    ['bad-gzip-crc', 'v1.' + badCRC.toString('base64url')], ['bad-gzip-isize', 'v1.' + badSize.toString('base64url')],
    ['reserved-gzip-flags', 'v1.' + reserved.toString('base64url')],
    ['raw-hash-as-v1', 'v1.' + raw.toString('base64url')],
    ['gzip-non-hash', 'v1.' + gzipSync(Buffer.from('not a HASH')).toString('base64url')],
    ['gzip-truncated-hash', 'v1.' + gzipSync(raw.subarray(0, -5)).toString('base64url')],
    ['internal-padding', 'v1.' + token.slice(0, 16) + '=' + token.slice(16)],
    ['internal-space', 'v1.' + token.slice(0, 16) + ' ' + token.slice(16)],
    ['trailing-padding', 'v1.' + token + '='],
    ['standard-base64-alphabet', 'v1.' + packed.toString('base64')],
    ['missing-version', raw.toString('base64url')],
  ];
  for (const [name, value] of cases) {
    const url = 'https://mozg4d.github.io/frame/#scene=' + value;
    await check(`invalid/${name}/web-rejects-before-install`, 'P1', async () => {
      const router = webOpenRouter(); let error; try {await router.open(url);} catch (e) {error = e;}
      assert.ok(error, 'Malformed link was accepted'); assert.equal(router.state.loads.length, 0); assert.equal(router.state.network, 0);
      return {rejection: errorInfo(error)};
    });
    // The destination differs from the scene encoded in every negative URL.
    // An incorrectly accepted link must not look like preservation of state.
    await nativeOpen(sentinel.blob); const before = fingerprint(await readRecords(await nativeExport('hash')));
    let error; try {await api.call('scene.open', {url});} catch (e) {error = e;}
    await check(`invalid/${name}/native-rejects`, 'P2', () => assert.ok(error?.message, 'Malformed link was accepted'));
    await check(`invalid/${name}/native-preserves-current-scene`, 'P1', async () => assert.equal(fingerprint(await readRecords(await nativeExport('hash'))), before));
    await check(`invalid/${name}/native-recovers`, 'P1', async () => {await nativeOpen(sentinel.blob); assert.equal(fingerprint(await readRecords(await nativeExport('hash'))), before);});
  }
}

function gzipWithPackedSize(raw, total) {
  const packed = gzipSync(raw), added = total - packed.length;
  assert.ok(added >= 1); const header = Buffer.from(packed.subarray(0, 10)); header[3] |= 0x10;
  return Buffer.concat([header, Buffer.alloc(added - 1, 65), Buffer.from([0]), packed.subarray(10)], total);
}
function rawBinaryRecord(id, bytes) {
  const header = Buffer.alloc(26); header.writeUInt16LE(H.T.bytes, 0);
  Buffer.from(id, 'hex').copy(header, 2); header.writeBigUInt64LE(BigInt(bytes.length), 18);
  return new Blob([header, bytes]);
}
function deterministicBytes(size) {
  const bytes = Buffer.allocUnsafe(size); let state = 0x4a1f932d;
  for (let i = 0; i < size; i++) {state ^= state << 13; state ^= state >>> 17; state ^= state << 5; bytes[i] = state & 255;}
  return bytes;
}
async function encoderLimits(f) {
  for (const [label, size, allowed] of [['below', 16 * MiB - 64 * 1024, true], ['above', 16 * MiB + 1, false]]) {
    const bytes = deterministicBytes(size), id = stableId('encoder-boundary-payload');
    const blob = new Blob([f.blob, rawBinaryRecord(id, bytes)]);
    const independentlyPacked = gzipSync(Buffer.from(await blob.arrayBuffer()));
    assert.equal(independentlyPacked.length <= 16 * MiB, allowed, 'Measured incompressible encoder boundary');
    for (const engine of ['web', 'native']) await check(`limits/encoder-${label}/${engine}`, 'P2', async () => {
      let url, error;
      // Import is outside the expected-rejection try: a failed setup is not an
      // encoder enforcing its payload limit.
      if (engine === 'native') await nativeOpen(blob);
      try {url = engine === 'web' ? await shareRuntime(blob).encode() : (await api.call('scene.share')).url;}
      catch (e) {error = e;}
      if (allowed) {
        if (error) throw error; canonicalURL(url);
        const restored = await shareRuntime().decode(shareValue(url)), reader = H.reader(restored), index = await reader.index();
        assert.ok(index.has(id), 'Boundary extension record survived');
        assert.equal(sha(await reader.read(index.get(id))), sha(bytes), 'Incompressible bytes survive the URL');
      } else {
        assert.ok(error, 'Encoder accepted a payload larger than its packed limit');
        if (engine === 'web') assert.match(error.message, /16 MiB/); else assert.equal(error.code, 'NATIVE_COMMAND_ERROR');
      }
      return {rawBytes: blob.size, zlibPackedBytes: independentlyPacked.length, generatedPackedBytes: url ? Buffer.from(shareValue(url).slice(3), 'base64url').length : null, rejected: !!error};
    });
  }
  await api.call('scene.new');
}
async function boundaries(f, packager) {
  const raw = Buffer.from(await f.blob.arrayBuffer());
  for (const size of [16 * MiB - 1, 16 * MiB, 16 * MiB + 1]) {
    const packed = gzipWithPackedSize(raw, size), url = shareURL(packed);
    // Independent zlib verification proves a size failure is not corrupt gzip.
    assert.equal(sha(gunzipSync(packed)), sha(raw));
    for (const engine of ['web', 'native']) await check(`limits/packed-${size}/${engine}`, 'P2', async () => {
      let error, restored;
      try {if (engine === 'web') restored = await shareRuntime().decode(shareValue(url)); else await api.call('scene.open', {url});} catch (e) {error = e;}
      if (size > 16 * MiB) assert.ok(error, 'Accepted packed payload above documented 16 MiB limit');
      else {if (error) throw error; if (restored) assert.equal(restored.size, raw.length);}
      return {packedBytes: packed.length, fragmentChars: shareValue(url).length, rejected: !!error};
    });
  }
  await check('limits/web-encoded-24MiB-overflow', 'P2', () => assert.rejects(() => shareRuntime().decode('v1.' + 'A'.repeat(24 * MiB - 2)), /Invalid|unsupported/));
  await encoderLimits(f);
  const mini = '<!doctype html><html><head><meta charset="utf-8"></head><body></body></html>';
  for (const size of [0, 1, 2, 3, 16383, 16384, 16385, BLOCK - 1, BLOCK, BLOCK + 1, H.CHUNK_BYTES - 1, H.CHUNK_BYTES, H.CHUNK_BYTES + 1]) {
    await check(`limits/html-resource-${size}`, 'P1', async () => {
      const bytes = Buffer.alloc(size); for (let i = 0; i < size; i++) bytes[i] = (i * 37 + (i >>> 8) * 13) & 255;
      const blob = await packager.build({source: mini, sourceURL: 'https://fixture.invalid/index.html', scene: f.blob, resources: [{path: 'data.bin', blob: new Blob([bytes])}]});
      const document = new Document(await blob.text()), context = vm.createContext({...packageGlobals, document, location: new URL('file:///offline/player.html')}); context.window = context;
      for (const script of document.querySelectorAll('script').filter(e => classic(e.row))) vm.runInContext(script.textContent, context, {timeout: 10000});
      assert.equal(sha(Buffer.from(await context.frameHTMLPlayer.blob('data.bin').arrayBuffer())), sha(bytes));
      assert.equal(sha(Buffer.from(await context.frameHTMLPlayer.scene.arrayBuffer())), sha(raw));
    });
  }
  // Real decoded-size limits, not edited constants or simulated stream lengths.
  for (const size of [512 * MiB - 1, 512 * MiB, 512 * MiB + 1]) for (const engine of ['web', 'native']) {
    process.stdout.write(`[limit] ${engine} ${size} decoded bytes\n`);
    await check(`limits/decoded-${size}/${engine}`, 'P1', async () => {
      const result = await runChild(['--limit-worker=' + engine, '--decoded-size=' + size, '--bridge=' + bridgePath], 150000);
      assert.equal(result.size, size); assert.equal(result.accepted, size <= 512 * MiB, JSON.stringify(result));
      if (result.accepted) assert.equal(result.error, undefined, 'Successful boundary probe has no hidden assertion error');
      else if (engine === 'web') assert.match(result.error?.message || '', /exceeds 512 MiB/);
      else assert.equal(result.error?.code, 'NATIVE_COMMAND_ERROR', 'A product rejection, not a missing tool, crash or timeout');
      return result;
    });
  }
}
async function runChild(args, timeout) {
  return new Promise((ok, no) => {
    const child = spawn(process.execPath, [SELF, ...args], {cwd: ROOT, stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true});
    let stdout = '', stderr = '', settled = false;
    const timer = setTimeout(() => {child.kill();}, timeout);
    child.stdout.setEncoding('utf8'); child.stderr.setEncoding('utf8');
    child.stdout.on('data', x => {stdout += x; if (stdout.length > MiB) child.kill();});
    child.stderr.on('data', x => {stderr = (stderr + x).slice(-6000);});
    child.on('error', e => {settled = true; clearTimeout(timer); no(e);});
    child.on('close', (code, signal) => {
      clearTimeout(timer); if (settled) return;
      if (code !== 0) return no(Error(`Boundary child failed (${code}/${signal}): ${stderr || stdout.slice(-2000)}`));
      try {ok(JSON.parse(stdout));} catch (e) {no(Error('Boundary child returned invalid JSON: ' + e.message));}
    });
  });
}
async function decodedLimitWorker(engine, size) {
  // A valid small scene plus one uncompressed unknown binary record. The gzip
  // input is streamed in 1 MiB chunks; decoded HASH length is exactly `size`.
  const id = stableId('boundary-owner'), records = new Map();
  for (const row of [{id: H.K.version, type: H.T.uint32, value: new Uint32Array([1])}, {id: H.K.all, type: H.T.ids, value: [id]},
    {id: H.address(id, 'type'), type: H.T.bytes, value: Uint8Array.of(0)}, {id: H.address(id, 'name'), type: H.T.text, value: 'Boundary sentinel'}]) records.set(row.id, row);
  const prefix = Buffer.from(await (await packRecords(records)).arrayBuffer()), header = Buffer.alloc(26);
  header.writeUInt16LE(H.T.bytes, 0); Buffer.from(stableId('boundary-payload'), 'hex').copy(header, 2);
  const payload = size - prefix.length - header.length; header.writeBigUInt64LE(BigInt(payload), 18);
  async function* chunks() {yield prefix; yield header; const zero = Buffer.alloc(MiB); for (let left = payload; left > 0; left -= Math.min(left, zero.length)) yield zero.subarray(0, Math.min(left, zero.length));}
  const compressed = []; for await (const chunk of Readable.from(chunks()).pipe(createGzip())) compressed.push(chunk);
  const packed = Buffer.concat(compressed), url = shareURL(packed); let accepted = false, error, bridge;
  try {
    if (engine === 'web') {const blob = await shareRuntime().decode(shareValue(url)); assert.equal(blob.size, size); accepted = true;}
    else {
      bridge = await connectNativeBridge({executable: await findBridge(), repoRoot: ROOT, timeoutMs: 120000});
      await bridge.call('scene.open', {url});
      // Do not re-export a 512 MiB unknown record merely to inspect the sentinel.
      const inspect = await bridge.call('scene.inspect'); assert.ok(JSON.stringify(inspect).includes('Boundary sentinel'));
      accepted = true;
    }
  } catch (e) {error = errorInfo(e);}
  finally {if (bridge) {const exit = await bridge.close(); assert.equal(exit.code, 0); assert.ok(!exit.protocolError, exit.protocolError);}}
  return {engine, size, packedBytes: packed.length, accepted, error, rssBytes: process.memoryUsage().rss};
}

async function missingTemplate(f) {
  const empty = await mkdtemp(join(tmpdir(), 'frame-pro-w4a-no-template-')); let other;
  try {
    other = await connectNativeBridge({executable: bridgePath, repoRoot: empty});
    await other.call('scene.open', {name: 'fixture.hash', base64: Buffer.from(await f.blob.arrayBuffer()).toString('base64')});
    let result, error;
    try {result = await other.call('scene.export', {format: 'html', includeData: true});} catch (e) {error = e;}
    await check('html/missing-template/authentic-player-or-explicit-error', 'P1', () => {
      if (error) {assert.ok(error.message); return {rejected: true};}
      const bytes = Buffer.from(result.base64, 'base64url'), rows = parseHTML(bytes.toString('utf8'));
      assert.ok(rows.some(r => r.attrs.id === 'frame-player-manifest'), 'Success returned a geometry-only fallback without HASH instead of an authentic Player');
    });
    if (result?.id) await other.call('scene.export.release', {id: result.id});
  } finally {
    try {if (other) {const exit = await other.close(); assert.equal(exit.code, 0); assert.ok(!exit.protocolError, exit.protocolError);}}
    finally {await rm(empty, {recursive: true, force: true});}
  }
}

// Execute the complete shipped metadata/appearance preflight. Only unused plugin
// discovery is inert. Geometry upload and GPU evaluation are outside this gate.
async function installPreflight() {
  const FramePlugins = {owner: () => null, referenceField: () => false, prepareAuthoring: async () => {}};
  const {FrameAuthorData, FrameParameters} = authorRuntime({definitions: model.definitions, FramePlugins});
  const source = [
    section('const curvatureModes='),
    section('function frameNormalizeCurvatureParams(', 'const materials ='),
    section('const FrameDocumentation=', 'const FrameUVWindow='),
    section('function frameValidatePatchUV(', 'function frameAuthoring('),
    section('function frameValidateMorphKeys(', 'function frameUIMaterialSlots('),
    section('const frameMaterialKeys='), 'const materialKeys=frameMaterialKeys;',
    section('function materialNumericOptions(', "$('tabAddMaterial').onclick="),
    section('    function nativeRecord('), section('    function appearanceId('),
    section('    const viewShadingNames='), section('    function validNativeCamera('),
    section('    async function decodeAppearancePlan(', '    function validateOwnerPolygonMasks('),
    section('    function nativePlanningYield(){', '    async function nativeDecodeMesh(file,o){'),
  ].join('\n');
  const host = {...model, FrameHash: H, FrameAuthorData, FrameParameters, FramePlugins,
    FrameSpline: {decodeShape: model.S.decode, encodeShape: model.S.encode}};
  return Function('host', 'with(host){' + source + ';return nativeDecodePlan;}')(host);
}

async function main() {
  const selected = option('section', 'all');
  assert.ok(['all', 'matrix', 'invalid', 'limits', 'fallback'].includes(selected), 'Unknown --section');
  const wanted = name => selected === 'all' || selected === name;
  report.selection = {section: selected, case: option('case') || null, complete: selected === 'all' && !option('case')};
  const sourcePaths = ['index.html', 'native/src/io/extra_io.cpp', 'native/src/io/hash_codec.cpp', 'native/src/io/gzip_codec.cpp', 'native/src/editor/frame_ai_tools.cpp', 'native/tests/frame_core_bridge.cpp'];
  report.sources = Object.fromEntries(await Promise.all(sourcePaths.map(async path => [path, sha(await readFile(join(ROOT, path)))])));
  report.commit = spawnSync('git', ['rev-parse', 'HEAD'], {cwd: ROOT, encoding: 'utf8'}).stdout.trim();
  bridgePath = await findBridge(); report.bridge = {path: bridgePath, sha256: sha(await readFile(bridgePath))};
  api = await connectNativeBridge({executable: bridgePath, repoRoot: ROOT, timeoutMs: 90000, onStderr: chunk => process.stderr.write(chunk)});
  model = createModelCodecs(); preflight = await installPreflight();
  const fixtures = await makeFixtures(), packager = createPackager();
  assert.equal(fixtures.length, 8);
  if (option('case')) assert.ok(fixtures.some(f => f.name.includes(option('case'))), 'No matching scene');
  await check('infrastructure/html-scanner', 'P1', () => {
    const rows = parseHTML('<html><head><!-- <script src="bad"> --><script>const s="<img src=bad>";</script><link href="x&gt;y" rel="icon"></head></html>');
    assert.equal(rows.filter(r => r.tag === 'script').length, 1); assert.deepEqual(outsideResources(rows), ['link[href]=x>y']);
    assert.throws(() => checkScriptSyntax(parseHTML('<script>const = ;</script>')));
  });
  if (wanted('matrix')) await matrix(fixtures, packager);
  if (wanted('invalid')) await routingAndNegatives(fixtures[6], fixtures[0]);
  if (wanted('limits')) await boundaries(fixtures[0], packager);
  if (wanted('fallback')) await missingTemplate(fixtures[0]);
  for (const path of sourcePaths) assert.equal(sha(await readFile(join(ROOT, path))), report.sources[path], 'Source changed during run: ' + path);
}

if (option('limit-worker')) {
  try {console.log(JSON.stringify(await decodedLimitWorker(option('limit-worker'), Number(option('decoded-size')))));}
  catch (error) {console.error(error.stack); process.exitCode = 2;}
} else {
  try {await main();}
  catch (error) {report.harnessFailure = errorInfo(error); console.error(error.stack);}
  finally {
    if (api) {try {report.cleanup = await api.close(); if (report.cleanup.code !== 0 || report.cleanup.protocolError) report.harnessFailure = report.cleanup;} catch (e) {report.harnessFailure = errorInfo(e);}}
    report.finished = new Date().toISOString();
    report.summary = {passed: report.checks.filter(r => r.status === 'PASS').length, failed: report.checks.filter(r => r.status === 'FAIL').length};
    report.status = report.harnessFailure ? 'BLOCKED' : report.summary.failed ? 'FAIL' : 'PASS';
    if (option('report')) await writeFile(resolve(option('report')), JSON.stringify(report, null, 2) + '\n');
    console.log(JSON.stringify({suite: report.suite, status: report.status, summary: report.summary, commit: report.commit,
      scenes: report.scenes, failures: report.checks.filter(r => r.status === 'FAIL').map(({id, priority, error}) => ({id, priority, error})),
      ...(report.harnessFailure ? {harnessFailure: report.harnessFailure} : {})}, null, 2));
    process.exitCode = report.status === 'PASS' ? 0 : report.status === 'FAIL' ? 1 : 2;
  }
}
