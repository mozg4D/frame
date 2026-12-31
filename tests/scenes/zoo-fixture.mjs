// The 1k and 10k reference scenes share an identical run of packed image records.
// Offsets refer to the frozen files, independent of the current editor's codecs.
import {createHash} from 'node:crypto';
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {crc32, deflateSync, gunzipSync} from 'node:zlib';
import {H} from '../hash-codec-fixture.mjs';
import {extractBetween, extractScript, extractStatement} from '../source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from '../wasm-browser-core.mjs';

const sharedImages = {
  engineering: {source: 806541, length: 13376125, target: 7681497},
  stress: {source: 435144, length: 3418623, target: 4221013},
};
const sha = bytes => createHash('sha256').update(bytes).digest('hex');
const pathOf = file => file instanceof URL ? fileURLToPath(file) : resolve(file);

export async function zooFixture(kind, count = 10000) {
  if (!Object.hasOwn(sharedImages, kind) || ![1000, 10000].includes(count)) throw Error('Unknown zoo fixture');
  const name = kind + '-zoo-' + (count === 1000 ? '1000' : '10k');
  const metadataPath = fileURLToPath(new URL(name + '.json', import.meta.url));
  const metadata = JSON.parse(await readFile(metadataPath, 'utf8'));
  const sourcePath = fileURLToPath(new URL(kind + '-zoo-1000.hash', import.meta.url));
  const path = count === 1000 ? sourcePath : fileURLToPath(new URL('../results/' + name + '.hash', import.meta.url));
  const valid = bytes => metadata.count === count && bytes.length === metadata.bytes && sha(bytes) === metadata.sha256;
  let existing = false;
  try {
    existing = valid(await readFile(path));
  } catch (error) {
    if (error.code !== 'ENOENT') throw error;
  }
  if (!existing) {
    if (count === 1000) throw Error('Missing or changed reference ' + sourcePath);
    const {source, length, target} = sharedImages[kind];
    const images = (await readFile(sourcePath)).subarray(source, source + length);
    const records = gunzipSync(await readFile(new URL(name + '.records.gz', import.meta.url)));
    const bytes = Buffer.concat([records.subarray(0, target), images, records.subarray(target)]);
    if (!valid(bytes)) throw Error('Reference digest mismatch for ' + name);
    await mkdir(dirname(path), {recursive: true});
    await writeFile(path, bytes);
  }
  return {existing, output: path, path, metadataPath, metadata};
}

// Both generators write the same HASH layout. Fresh runs use the current kernels,
// which can change compression, spline masks or defaults relative to a reference.
export function rgbaPNG(size, paint) {
  const header = Buffer.alloc(13);
  header.writeUInt32BE(size);
  header.writeUInt32BE(size, 4);
  header[8] = 8;
  header[9] = 6;
  const stride = size * 4 + 1;
  const raw = Buffer.alloc(stride * size);
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) paint(raw, y * stride + 1 + 4 * x, x, y);
  }
  function chunk(type, data) {
    const bytes = Buffer.alloc(12 + data.length);
    bytes.writeUInt32BE(data.length);
    bytes.write(type, 4);
    data.copy(bytes, 8);
    bytes.writeUInt32BE(crc32(bytes.subarray(4, -4)), bytes.length - 4);
    return bytes;
  }
  return new Uint8Array(Buffer.concat([Buffer.from([137,80,78,71,13,10,26,10]),
    chunk('IHDR', header), chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]));
}

const surfaces = new Set(['cube','cylinder','tube','sphere','capsule','nut','washer','bolt',
  'spline_patch','extrude','sweep','lathe','boolean']);
const types = ['spline','square','circle','polyhedron','text','helix','gear','pulley','spline_patch',
  'extrude','sweep','lathe','boolean','cube','cylinder','tube','sphere','capsule','nut','washer',
  'bolt','render','instance','cloner','symmetry','target'];

export async function ensureZoo(kind, build, describe, {count = 10000, output, metadataOutput, force = false} = {}) {
  if (!force && !output && !metadataOutput && [1000, 10000].includes(count)) return zooFixture(kind, count);
  const path = pathOf(output ?? new URL('../results/' + kind + '-zoo-' + count + '-generated.hash', import.meta.url));
  const metadataPath = metadataOutput ? pathOf(metadataOutput) : path.replace(/\.hash$/i, '.json');
  if (metadataPath === path) throw Error('Expected a .hash output or a separate metadata path');
  if (!force) {
    try {
      const metadata = JSON.parse(await readFile(metadataPath, 'utf8'));
      const match = kind === 'engineering' ? metadata.version === 3 && metadata.generatorRevision === 4 : metadata.version === 2;
      if (match && metadata.count === count && sha(await readFile(path)) === metadata.sha256) {
        return {existing: true, output: path, path, metadataPath, metadata};
      }
    } catch (error) {
      if (error.code !== 'ENOENT') throw error;
    }
  }

  const html = await readFile(new URL('../../index.html', import.meta.url), 'utf8');
  const defs = extractBetween(html, 'const approximation = ', 'const generatorTypes =');
  const codec = extractBetween(html, 'function createFrameSplineCodec(types){', '// The cubic kernel, workers and GPU pipelines are lazy');
  const frameWasm = await loadActualBrowserFrameWasmCore();
  const spline = Function('types', 'globalThis', 'const boltLabels={DIN912:"DIN 912"};' + defs +
    ';' + extractStatement(html, 'const defaults = (type,') + codec + ';return createFrameSplineCodec(types)')(types, {frameWasm});
  let kernel;
  if (kind === 'engineering') {
    kernel = Function('return (' + extractScript(html, 'frame-spline-kernel') + ')')()();
    kernel.attachWasm(frameWasm);
  }
  const {objects, materials, textures, tags, metadata} = build({count, K: kernel});
  const {K, T} = H, records = [];
  const put = (id, type, value) => records.push({id, type, value});
  const field = (id, key, type, value) => put(H.address(id, key), type, value);
  put(K.version, T.uint32, new Uint32Array([1]));
  put(K.all, T.ids, objects.map(n => n.hash));
  put(K.parameters, T.value, {version: 1, frame: 0, total: 120, materials: [], documentation: describe(metadata)});
  for (const n of objects) {
    const type = n.type === 'infinite' ? 2 : surfaces.has(n.type) ? 1 : 0;
    field(n.hash, 'type', T.bytes, new Uint8Array([type]));
    field(n.hash, 'name', T.text, n.name);
    if (n.parent) field(n.hash, 'parent', T.ids, [n.parent]);
    field(n.hash, 'matrix', T.float64, n.matrix instanceof Float64Array ? n.matrix : Float64Array.from(n.matrix));
    if (n.pivot) field(n.hash, 'pivot', T.float64, Float64Array.from(n.pivot));
    const flags = (n.visible === false ? 0 : 1) | (n.enabled === false ? 0 : 2) | 4;
    field(n.hash, 'flags', T.bytes, new Uint8Array([flags]));
    if (types.includes(n.type)) field(n.hash, 'spline', T.bytes, spline.encode({type: n.type, params: n.params, ...n.data && {data: n.data}}));
    if (n.type === 'infinite') field(n.hash, 'light', T.float64, Float64Array.from([100,6500,30]));
    if (['car','tree','human'].includes(n.type)) {
      const library = {type: n.type, ...n.type === 'car' && {asset: 'car-hatchback-2'}, params: n.params, slots: []};
      field(n.hash, 'parameters', T.value, {version: 1, tags: [], animation: [], library});
    }
    if (n.tags.length) field(n.hash, 'tags', T.ids, n.tags.map(t => t.uid));
  }
  put(K.materials, T.ids, materials.map(m => m.uid));
  put(K.assets, T.ids, textures.map(t => t.uid));
  for (const m of materials) {
    field(m.uid, 'name', T.text, m.name);
    field(m.uid, 'parameters', T.float64, m.values);
    field(m.uid, 'maps', T.ids, m.maps.map(uid => uid || K.zero));
  }
  for (const t of textures) field(t.uid, 'image', T.bytes, t.bytes);
  for (const t of tags) {
    field(t.uid, 'material', T.ids, [t.material]);
    if (t.mask) field(t.uid, 'faces', T.bytes, t.mask);
  }
  const parts = [];
  for (let i = 0; i < records.length; i += 128) {
    parts.push(...await Promise.all(records.slice(i, i + 128).map(async r => (await H.pack(r)).blob)));
  }
  const bytes = new Uint8Array(await new Blob(parts).arrayBuffer());
  metadata.bytes = bytes.length;
  metadata.sha256 = sha(bytes);
  await mkdir(dirname(path), {recursive: true});
  await writeFile(path, bytes);
  await mkdir(dirname(metadataPath), {recursive: true});
  await writeFile(metadataPath, JSON.stringify(metadata, null, 2) + '\n');
  return {existing: false, output: path, path, metadataPath, metadata};
}

export async function zooCLI(ensure) {
  const arg = name => process.argv.find(a => a.startsWith('--' + name + '='))?.split('=').slice(1).join('=');
  const {path, metadataPath, metadata} = await ensure({
    count: Number(arg('count') || 10000), output: arg('output'), force: process.argv.includes('--force'),
  });
  const {count, counts, complexity, bytes, sha256} = metadata;
  console.log(JSON.stringify({path, metadataPath, count, counts, complexity, bytes, sha256}));
}
