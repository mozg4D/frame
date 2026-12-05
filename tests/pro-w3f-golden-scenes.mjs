#!/usr/bin/env node
/**
 * Product HASH fixtures: shipped Web codecs and the real native CPU bridge.
 *
 * This is a CPU authoring/I/O/geometry regression, not browser or DX12 image
 * acceptance. HASH deliberately stores neither generated meshes nor normals;
 * generated vertex/bounds/normal validation below executes the production C++
 * generators. Web validation executes FrameHash and the shipped SPL1 decoder.
 *
 * node tests/pro-w3f-golden-scenes.mjs [--binary=/path/frame_core_bridge]
 *   [--scenes-dir=/path/to/fixtures] [--report=/tmp/pro-w3f-result.json]
 * Exit codes: 0 PASS, 1 regression, 2 BLOCKED (missing native bridge).
 * The validator never rewrites fixtures or downloads/builds a substitute core.
 */
import assert from 'node:assert/strict';
import {constants} from 'node:fs';
import {access, readFile, readdir, mkdir, writeFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {delimiter, dirname, isAbsolute, join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {performance} from 'node:perf_hooks';
import {inflateSync} from 'node:zlib';
import {connectNativeBridge} from './native-bridge.mjs';
import {
  SCENE_FILES, MAX_TOTAL_BYTES, PLANT_PRESETS, loadProductionCodecs, generateProductScenes,
} from './scenes/generate-pro-product-scenes.mjs';

const REPO_ROOT = fileURLToPath(new URL('../', import.meta.url));
const DEFAULT_SCENES = join(REPO_ROOT, 'tests', 'scenes');
const IDENTITY = [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0];
const ID_RE = /^[0-9a-f]{32}$/;
const sha256 = value => createHash('sha256').update(value).digest('hex');
const list = value => value == null ? [] : Array.from(value);
const brief = value => {
  if (value === undefined) return 'undefined';
  const text = JSON.stringify(ArrayBuffer.isView(value) ? Array.from(value) : value);
  return text?.length > 180 ? text.slice(0, 177) + '...' : text;
};

function option(name, fallback) {
  const inline = process.argv.find(arg => arg.startsWith('--' + name + '='));
  if (inline) return inline.slice(name.length + 3);
  const index = process.argv.indexOf('--' + name);
  if (index >= 0) {
    const value = process.argv[index + 1];
    if (!value || value.startsWith('--')) throw Error('--' + name + ' needs a value');
    return value;
  }
  return fallback;
}

/** An explicit executable/env override is authoritative, even when invalid. */
export async function locateNativeBridge(explicit = option('binary', process.env.FRAME_NATIVE_CORE_BRIDGE)) {
  const suffixes = process.platform === 'win32' ? ['.exe', ''] : ['', '.exe'];
  const paths = (process.env.PATH || '').split(delimiter).filter(Boolean);
  let candidates = [];
  if (explicit) {
    candidates.push(resolve(explicit));
    if (!isAbsolute(explicit) && !/[\\/]/.test(explicit)) {
      candidates.push(...paths.map(folder => join(folder, explicit)));
      if (process.platform === 'win32' && !explicit.toLowerCase().endsWith('.exe')) {
        candidates.push(...paths.map(folder => join(folder, explicit + '.exe')));
      }
    }
  } else {
    const builds = ['native/build', ...['cpu', 'asan', 'Release', 'Debug', 'RelWithDebInfo'].map(config => 'native/build/' + config)];
    for (const folder of builds) {
      for (const subdir of ['', 'tests', 'Release', 'Debug', 'RelWithDebInfo', 'tests/Release', 'tests/Debug', 'tests/RelWithDebInfo']) {
        for (const suffix of suffixes) candidates.push(join(REPO_ROOT, folder, subdir, 'frame_core_bridge' + suffix));
      }
    }
    for (const folder of paths) for (const suffix of suffixes) candidates.push(join(folder, 'frame_core_bridge' + suffix));
  }
  for (const candidate of new Set(candidates)) {
    try {
      await access(candidate, process.platform === 'win32' ? constants.F_OK : constants.X_OK);
      return resolve(candidate);
    } catch (error) {
      if (!['ENOENT', 'EACCES', 'ENOTDIR'].includes(error.code)) throw error;
    }
  }
  throw Object.assign(Error(explicit
    ? 'Native bridge override is unavailable: ' + explicit
    : 'frame_core_bridge is unavailable; build native/tests and set FRAME_NATIVE_CORE_BRIDGE or --binary. No native checks were passed.'), {code: 'NATIVE_BRIDGE_UNAVAILABLE'});
}

function finiteTree(value, path = 'value') {
  if (typeof value === 'number') assert(Number.isFinite(value), path + ' is non-finite');
  else if (value && typeof value === 'object') {
    for (const [key, child] of Object.entries(value)) finiteTree(child, path + '.' + key);
  }
}

function determinant(m) {
  return m[0] * (m[4] * m[8] - m[5] * m[7])
    - m[3] * (m[1] * m[8] - m[2] * m[7])
    + m[6] * (m[1] * m[5] - m[2] * m[4]);
}

function affine(value, path) {
  assert.equal(value.length, 12, path + ' must contain 12 Float64 values');
  finiteTree(value, path);
  const det = determinant(value);
  assert(Number.isFinite(det) && det !== 0, path + ' must have a finite nonzero determinant');
}

function multiplyAffine(a, b) {
  const out = Array(12);
  for (let column = 0; column < 4; column++) for (let row = 0; row < 3; row++) {
    out[column * 3 + row] = a[row] * b[column * 3] + a[3 + row] * b[column * 3 + 1]
      + a[6 + row] * b[column * 3 + 2] + (column === 3 ? a[9 + row] : 0);
  }
  return out;
}

function transformBounds(bounds, matrix) {
  const corners = [];
  for (let mask = 0; mask < 8; mask++) {
    const p = [0, 1, 2].map(axis => (mask & 1 << axis ? bounds.max : bounds.min)[axis]);
    for (let row = 0; row < 3; row++) corners.push(matrix[row] * p[0] + matrix[3 + row] * p[1]
      + matrix[6 + row] * p[2] + matrix[9 + row]);
  }
  return boundsOf(corners);
}

function finiteBounds(bounds, path) {
  assert(bounds && bounds.min?.length === 3 && bounds.max?.length === 3, path + ' requires min/max vectors');
  finiteTree(bounds, path);
  for (let k = 0; k < 3; k++) assert(bounds.min[k] <= bounds.max[k], path + ' is inverted');
}

function boundsOf(flat) {
  const bounds = {min: [Infinity, Infinity, Infinity], max: [-Infinity, -Infinity, -Infinity]};
  for (let i = 0; i < flat.length; i++) {
    const axis = i % 3;
    bounds.min[axis] = Math.min(bounds.min[axis], flat[i]);
    bounds.max[axis] = Math.max(bounds.max[axis], flat[i]);
  }
  return bounds;
}

/** Decode every physical record with the exact codec extracted from index.html. */
export async function readHashDocument(bytes, {H, S}) {
  const file = new Blob([bytes]);
  const index = await H.index(file);
  const records = new Map();
  for (const [id, row] of index) {
    assert(ID_RE.test(id), 'Invalid HASH record identity: ' + id);
    assert(!row.unsupported, 'Unsupported HASH record: ' + id);
    const value = await H.read(file, row);
    finiteTree(value, 'record ' + id);
    records.set(id, {type: row.type, value});
  }
  const global = key => records.get(H.K[key])?.value;
  const get = (owner, key) => records.get(H.address(owner, key))?.value;
  const ids = list(global('all'));
  assert.deepEqual(list(global('version')), [1], 'HASH v1 required');
  assert(ids.length > 0 && ids.length <= 512, 'Product fixture must have 1..512 authored entities for full native inspection');
  assert.equal(new Set(ids).size, ids.length, 'Duplicate object IDs');
  const owners = new Set(ids);
  const materials = list(global('materials'));
  const assets = list(global('assets'));
  assert.equal(new Set(materials).size, materials.length, 'Duplicate material IDs');
  assert.equal(new Set(assets).size, assets.length, 'Duplicate asset IDs');
  const objects = ids.map(hash => {
    const kind = get(hash, 'type')?.[0] ?? 1;
    assert([0, 1, 2].includes(kind), 'Unrecognized object type ' + hash);
    const parentRefs = get(hash, 'parent');
    if (parentRefs) assert(parentRefs.length === 1 && owners.has(parentRefs[0]), 'Dangling parent ' + hash);
    const matrix = list(get(hash, 'matrix') ?? IDENTITY);
    const pivot = get(hash, 'pivot');
    affine(matrix, hash + '.matrix');
    if (pivot) affine(pivot, hash + '.pivot');
    const shapeBytes = get(hash, 'spline');
    const shape = shapeBytes ? S.decode(shapeBytes) : null;
    if (shape) finiteTree(shape, hash + '.spline');
    if (shape?.data) {
      const points = Object.values(shape.data.vertices);
      assert(points.length > 0, 'Empty authored cage ' + hash);
      const controlBounds = boundsOf(points.flat());
      finiteBounds(controlBounds, hash + '.controlBounds');
      assert(Object.keys(shape.data.segments).length > 0, 'Cage has no spans ' + hash);
    }
    const source = shape?.params?.object;
    if (typeof source === 'string' && ID_RE.test(source)) assert(owners.has(source), 'Dangling object reference ' + hash);
    const positions = get(hash, 'positions'), indices = get(hash, 'indices');
    assert.equal(!!positions, !!indices, 'Incomplete geometry ' + hash);
    if (positions) {
      assert(positions instanceof Float32Array && positions.length > 0 && positions.length % 3 === 0, 'Invalid positions ' + hash);
      assert(indices instanceof Uint32Array && indices.length > 0 && indices.length % 3 === 0, 'Invalid triangles ' + hash);
      assert(indices.every(i => i < positions.length / 3), 'Out-of-range index ' + hash);
      finiteBounds(boundsOf(positions), hash + '.geometryBounds');
    }
    const tags = list(get(hash, 'tags'));
    assert.equal(new Set(tags).size, tags.length, 'Duplicate tag IDs on ' + hash);
    for (const tag of tags) {
      const reference = get(tag, 'material');
      if (reference) assert(reference.length === 1 && materials.includes(reference[0]), 'Dangling material tag ' + tag);
    }
    return {
      hash, kind, name: get(hash, 'name') ?? (kind === 0 ? 'Scene' : 'Mesh'),
      parent: parentRefs?.[0] ?? null, matrix, pivot: pivot && list(pivot),
      flags: (get(hash, 'flags')?.[0] ?? 3) & 3,
      shape, authoring: get(hash, 'parameters'), positions, indices, tags,
    };
  });
  const byId = new Map(objects.map(o => [o.hash, o]));
  for (const object of objects) {
    const seen = new Set();
    for (let node = object; node; node = node.parent ? byId.get(node.parent) : null) {
      assert(!seen.has(node.hash), 'Cyclic hierarchy at ' + object.hash);
      seen.add(node.hash);
    }
  }
  const worldFrame = object => object.worldMatrix ??= object.parent
    ? multiplyAffine(worldFrame(byId.get(object.parent)), object.matrix) : object.matrix;
  for (const object of objects) {
    const world = worldFrame(object);
    affine(world, object.hash + '.worldMatrix');
    const localPoints = object.positions ?? (object.shape?.data && Object.values(object.shape.data.vertices).flat());
    if (localPoints?.length) finiteBounds(transformBounds(boundsOf(localPoints), world), object.hash + '.worldBounds');
  }
  for (const material of materials) {
    const values = get(material, 'parameters');
    assert(values instanceof Float64Array && values.length >= 8, 'Missing PBR material values ' + material);
    for (const asset of get(material, 'maps') ?? []) assert(asset === H.K.zero || assets.includes(asset), 'Dangling map ' + asset);
  }
  for (const asset of assets) assert(get(asset, 'image')?.length > 0, 'Golden scene requires an embedded image ' + asset);
  const camera = global('camera');
  if (camera) assert.equal(camera.length, 27, 'Global camera must use the canonical 27-Float64 layout');
  assert(global('parameters')?.version === 1, 'Missing structured scene authoring');
  return {records, ids, objects, byId, materials, assets, global, get};
}

function makeLedger(record) {
  let stage = 'setup';
  function check(name, condition, detail) {
    const entry = record.stages[stage] ??= {status: 'PASS', checks: 0, failures: 0};
    entry.checks++;
    record.checks++;
    if (!condition) {
      entry.status = 'FAIL'; entry.failures++;
      record.failures.push({stage, check: name, ...(detail === undefined ? {} : {detail})});
    }
    return !!condition;
  }
  function attempt(name, fn) {
    try { fn(); return check(name, true); }
    catch (error) { return check(name, false, error.message); }
  }
  async function run(name, fn) {
    stage = name;
    record.stages[stage] ??= {status: 'PASS', checks: 0, failures: 0};
    try { return await fn(); }
    catch (error) { check(name + ' completed', false, error.message); return undefined; }
  }
  return {check, attempt, run};
}

function named(document, name) {
  const found = document.objects.filter(object => object.name === name);
  assert.equal(found.length, 1, 'Expected one object: ' + name);
  return found[0];
}

function finiteGeometry(vertices, indices) {
  assert(vertices.length > 0 && vertices.length % 3 === 0);
  assert(indices.length > 0 && indices.length % 3 === 0);
  assert(vertices.every(Number.isFinite));
  assert(indices.every(i => Number.isInteger(i) && i >= 0 && i < vertices.length / 3));
  finiteBounds(boundsOf(vertices), 'CPU geometry');
}

const cross3 = (a, b) => [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]];
const minus3 = (a, b) => a.map((v, i) => v - b[i]);

/** Independent feature oracles: a valid but feature-empty file must fail too. */
function validateFeatureCoverage(file, document, {K, plants, definitions, validateAuthoring, validateAuthorData}, ledger) {
  const features = {cameras: document.objects.filter(o => o.shape?.type === 'render').length, requiredMeshes: []};
  const object = name => named(document, name);
  const parameters = owner => {
    const type = owner.shape.type;
    // SPL1 omits defaults. Its three historical defaults intentionally differ
    // from the creation palette; use the same defaults as the shipped importer.
    const defaults = Object.fromEntries(Object.entries(definitions[type][2]).map(([key,value])=>[key,Array.isArray(value)?value[0]:value]));
    if(type==='bolt')defaults.type='DIN 912';
    if(type==='cloner')defaults.type='matrix';
    if(type==='sweep')defaults.movement='tangent';
    return {...defaults,...owner.shape.params};
  };
  const material = name => {
    const uid = document.materials.find(id => document.get(id, 'name') === name);
    assert(uid, 'Missing material: ' + name);
    return {uid, values: document.get(uid, 'parameters'), maps: document.get(uid, 'maps')};
  };
  ledger.attempt('Original object authoring passes the shipped HTML schema', () => {
    for (const owner of document.objects) if (owner.authoring) validateAuthoring(owner.authoring);
    if (document.global('parameters').authorData) validateAuthorData(document.global('parameters').authorData);
  });
  ledger.attempt('Documentation and saved overview exist', () => {
    assert(document.global('parameters').documentation.length > 80);
    assert.equal(document.global('camera').length, 27);
    assert(features.cameras >= 1);
  });
  ledger.attempt('Every authored spline cage is accepted by the production kernel', () => {
    for (const owner of document.objects) if (owner.shape?.data) {
      const checked = K.validateSpline(owner.shape.data);
      assert(checked.ok, owner.name + ': ' + JSON.stringify(checked));
    }
  });
  if (file === 'pro-cad-assembly.hash') {
    ledger.attempt('Hardware and every required CAD operator exist', () => {
      const types = new Set(document.objects.map(o => o.shape?.type));
      for (const type of ['bolt','nut','washer','gear','pulley','extrude','lathe','sweep','boolean','unite','instance','symmetry']) assert(types.has(type), type);
      for (const name of ['DIN 912 M6 x 20','M6 regular nut','DIN 125 M6 washer']) assert.equal(parameters(object(name)).size, 'M6');
      assert.equal(parameters(object('DIN 912 M6 x 20')).type,'DIN 912');
      assert.equal(parameters(object('20 tooth module 2 profile')).teeth, 20);
      assert.equal(parameters(object('20 tooth module 2 profile')).module, 2);
      assert.equal(parameters(object('GT2 24 tooth profile')).teeth, 24);
    });
    ledger.attempt('Nested pivots and nonorthogonal shear survive decoding', () => {
      let depth = 0;
      for (let node = object('DIN 912 M6 x 20'); node; node = document.byId.get(node.parent)) depth++;
      assert(depth >= 5); features.hierarchyDepth = depth;
      assert(document.objects.filter(o => o.pivot?.some((v, i) => v !== IDENTITY[i])).length >= 3);
      const m = object('Sheared bracket frame').matrix;
      assert(Math.abs(m[0]*m[3]+m[1]*m[4]+m[2]*m[5]) > 0.1);
    });
    ledger.attempt('Crease coupons have 20/60 degree folds and 15/44/80 degree thresholds', () => {
      for (const angle of [15,44,80]) {
        const coupon = object('Crease coupon ' + angle);
        assert.equal(coupon.authoring.creaseAngle, angle);
        const normals = [0,6,12].map(offset => {
          const tri = list(coupon.indices.slice(offset, offset+3)).map(i => list(coupon.positions.slice(i*3,i*3+3)));
          const n = cross3(minus3(tri[1],tri[0]),minus3(tri[2],tri[0]));
          return n.map(v => v/Math.hypot(...n));
        });
        for (const [i, expected] of [20,60].entries()) {
          const degrees = Math.acos(Math.max(-1,Math.min(1,normals[i].reduce((sum,v,k)=>sum+v*normals[i+1][k],0))))*180/Math.PI;
          assert(Math.abs(degrees-expected) < 0.0001);
        }
      }
      features.creaseAngles = [15,44,80]; features.foldAngles = [20,60];
    });
    features.requiredMeshes = ['DIN 912 M6 x 20','M6 regular nut','DIN 125 M6 washer','Extruded involute gear','GT2 pulley',
      'Lathed toroidal seal','Routed sweep tube','Boolean pierced bracket','Unite overlapping blocks',... [15,44,80].map(a=>'Crease coupon '+a)];
  } else if (file === 'pro-spline-industrial.hash') {
    const patch = object('G1 enclosure with dangling service span'), data = patch.shape.data;
    const resolved = K.buildSplineSurface.resolve(data), built = K.buildSplineSurface(data);
    ledger.attempt('Industrial cage resolves 12 valid cells and one dangling span', () => {
      assert.equal(Object.keys(data.vertices).length,21); assert.equal(Object.keys(data.segments).length,32);
      assert.equal(resolved.fills.length,12); assert.deepEqual(resolved.unusedEdges,['e31']);
      assert.equal(resolved.fills.filter(f=>f.planar).length,3);
      finiteGeometry(built.positions,built.indices);
      const v = built.report.meshValidation;
      assert.equal(v.boundaryEdges,14); assert.equal(v.nonManifoldEdges,0); assert.equal(v.windingErrors,0); assert.equal(v.degenerate,0);
      features.cells=12; features.dangling=['e31']; features.webSurfaceTriangles=built.indices.length/3;
    });
    ledger.attempt('Production cross-tangents prove G1 and exactly three hard seams', () => {
      const owners=new Map();
      resolved.fills.forEach((fill,i)=>{for(const ref of fill.loops.flat())owners.set(ref.edge,[...(owners.get(ref.edge)||[]),i]);});
      const shared=new Map([...owners].filter(([,ids])=>ids.length===2)), wanted=new Set(shared.keys());
      const cells=resolved.fills.map(fill=>K.buildSplineSurface.cell(data,fill,data.approximation.angle,null,false,wanted));
      const hard=[]; let smoothMax=0, hardMin=1;
      for(const [edge,[i,j]] of shared){
        const a=cells[i].crossTangents[edge],b=cells[j].crossTangents[edge];
        assert.equal(a.length,b.length); assert(a.length>=27);
        let maximum=0;
        for(let k=0;k<a.length;k+=3){
          const A=list(a.slice(k,k+3)),B=list(b.slice(k,k+3)); finiteTree([A,B]);
          assert(Math.abs(Math.hypot(...A)-1)<1e-8 && Math.abs(Math.hypot(...B)-1)<1e-8);
          maximum=Math.max(maximum,Math.hypot(...cross3(A,B)));
        }
        if(maximum>1e-5){hard.push(edge);hardMin=Math.min(hardMin,maximum);}else smoothMax=Math.max(smoothMax,maximum);
      }
      assert.equal(shared.size,17); assert.deepEqual(hard.sort(),['e0','e1','e2']); assert(hardMin>0.9);
      Object.assign(features,{sharedSeams:17,g1Seams:14,hardSeams:hard,g1CrossError:smoothMax,hardCrossMinimum:hardMin});
    });
    ledger.attempt('Web face masks match the native cell selections', () => {
      assert.deepEqual(patch.authoring.cellMasks.map(row=>row.cells),[[0,1],[6,7]]);
      for(const selection of patch.authoring.cellMasks){
        const expected=new Uint8Array(Math.ceil(built.indices.length/24)); let face=0;
        built.report.fillReports.forEach((cell,i)=>{for(let k=0;k<cell.triangles;k++,face++)if(selection.cells.includes(i))expected[face>>3]|=1<<(face&7);});
        const tag=patch.tags.find(id=>document.get(id,'material')?.[0]===selection.material && document.get(id,'faces'));
        assert(tag); assert.deepEqual(document.get(tag,'faces'),expected);
      }
    });
    ledger.attempt('Morph rest cage, two nonempty poses and QuadPatch source are authored', () => {
      const morph=patch.authoring.tags.find(t=>t.kind==='morph'); assert(morph); assert.equal(morph.poses.length,2);
      assert.deepEqual({...morph.reference.vertices},{...data.vertices}); assert.deepEqual({...morph.reference.segments},{...data.segments});
      for(const pose of morph.poses){assert.equal(pose.weight,0);assert(pose.deltas.length>0);for(const [id,delta] of pose.deltas){assert(id.startsWith('v:') && data.vertices[id.slice(2)]);assert(Math.hypot(...delta)>0);}}
      const quad=object('QuadPatch calibration block'); assert.equal(quad.indices.length/3,12);
      assert.equal(quad.authoring.tags.find(t=>t.kind==='quad_patch').params.cells,24);
    });
    features.requiredMeshes=[patch.name,'QuadPatch calibration block','Enclosure display base'];
  } else if (file === 'pro-materials-lighting.hash') {
    ledger.attempt('Nine PBR samples span the intended roughness/metallic lattice', () => {
      for(const metal of [0,50,100])for(const rough of [5,45,90]){
        const {values}=material('PBR rough '+rough+' metallic '+metal);
        assert.equal(values[4],rough);assert.equal(values[5],metal);
        const n=object('PBR R'+rough+' M'+metal);assert.equal(n.shape.params.diameter,48);assert.equal(n.matrix[10],24);
        features.requiredMeshes.push(n.name);
      }
      features.pbrSamples=9;
    });
    ledger.attempt('SmartGlass, SmartSSS, binary cutout and soft alpha use real parameters', () => {
      const glass=material('SmartGlass IOR 1.5').values,wax=material('SmartSSS wax 4.5 mm').values;
      assert.equal(glass[6],100);assert.equal(glass[17],1.5);assert.equal(wax[18],85);assert.equal(wax[19],4.5);
      const cut=material('Binary cutout 50 percent'),blend=material('Soft alpha blend');
      assert.equal(cut.values[12],2);assert.equal(blend.values[12],3);assert.equal(cut.values[13],50);
      assert.equal(cut.maps[0],blend.maps[0]);assert.notEqual(cut.maps[0],'0'.repeat(32));
      assert.equal(cut.maps[1],'0'.repeat(32));assert.equal(blend.maps[1],'0'.repeat(32));
      const png=Buffer.from(document.get(cut.maps[0],'image')),idat=[];
      assert.equal(png.readUInt32BE(16),4);assert.equal(png.readUInt32BE(20),4);
      for(let at=8;at<png.length;){const length=png.readUInt32BE(at);if(png.toString('ascii',at+4,at+8)==='IDAT')idat.push(png.subarray(at+8,at+8+length));at+=length+12;}
      const rgba=inflateSync(Buffer.concat(idat));assert.equal(rgba.length,68);
      for(let y=0;y<4;y++){assert.equal(rgba[y*17],0);assert.deepEqual([0,1,2,3].map(x=>rgba[y*17+4+x*4]),[0,85,170,255]);}
      features.alphaLevels=[0,85,170,255];
    });
    ledger.attempt('Directional, point-like, baffled spot and area emitters plus two environments exist', () => {
      assert.equal(document.get(object('Directional key light').hash,'light').length,3);
      const emitter=material('Neutral emissive source');assert(emitter.values[3]>0);
      for(const name of ['Point-like emissive sphere','Geometric spot emissive disk','Rectangular area emitter']){
        assert(object(name).tags.some(tag=>document.get(tag,'material')?.[0]===emitter.uid));
      }
      object('Geometric spot open baffle');object('Geometric spot opaque back cap');
      assert.equal(features.cameras,2);
      assert.equal(parameters(object('Gallery default environment')).environment,'default');
      assert.equal(parameters(object('Gallery environment off')).environment,'off');
      features.lights=['analytic directional','emissive sphere','baffled emissive disk','emissive rectangle'];
    });
    features.requiredMeshes.push('Closed SmartGlass','Closed SmartSSS','Thin SmartGlass sheet','Cutout alpha card','Soft alpha card',
      'Point-like emissive sphere','Rectangular area emitter','Geometric spot open baffle','Geometric spot emissive disk','Geometric spot opaque back cap');
  } else if (file === 'pro-animation-physics.hash') {
    ledger.attempt('Hierarchy and camera retain three-key Bezier tracks with manual tangents', () => {
      for(const [name,path] of [['Bezier carrier','position'],['Animated child vane','rotation'],['Animated laboratory camera','position']]){
        const track=object(name).authoring.animation.find(row=>row[0]===path)?.[1];assert(track);
        assert.equal(track.dimensions,3);assert.deepEqual(track.keys.map(row=>row[0]),[0,60,120]);
        for(const [,key] of track.keys){assert.equal(key.interp,'soft');assert.deepEqual(key.auto,[false,false,false]);assert(key.hin.some(v=>v!==0));assert(key.hout.some(v=>v!==0));assert(key.tin.every(v=>v>0));assert(key.tout.every(v=>v>0));}
      }
      assert.equal(object('Animated child vane').parent,object('Bezier carrier').hash);
      assert.equal(object('Arm aim Target').shape.params.object,object('Target constrained arm').hash);
      assert.equal(object('Animated camera Target').shape.params.object,object('Animated laboratory camera').hash);
    });
    ledger.attempt('Web and native PointDeform author the same linear vertex motion', () => {
      const owner=object('PointDeform diaphragm'),web=owner.authoring.animation.find(row=>row[0]==='pla:v4')[1];
      const native=document.global('parameters').pointTracks.find(t=>t.target===owner.hash);assert(native.isSpline);
      assert.deepEqual(web.keys.map(([frame,key])=>[frame,key.v]),[[0,[30,30,30]],[60,[30,55,30]],[120,[30,30,30]]]);
      for(let i=0;i<3;i++){assert.equal(web.keys[i][1].interp,'hard');assert.equal(native.keys[i].interp,1);assert.equal(native.keys[i].positions.length,27);assert.deepEqual(native.keys[i].positions.slice(12,15),web.keys[i][1].v);}
    });
    ledger.attempt('XPBD strip has four pins, eight dynamic masses and a ground collider', () => {
      const owner=object('XPBD suspended strip'),physics=owner.authoring.physics;
      assert(physics.enabled);assert.equal(Object.keys(owner.shape.data.vertices).length,12);
      assert.equal(Object.values(physics.masses).filter(v=>v===0).length,4);
      assert.equal(Object.values(physics.masses).filter(v=>v===1).length,8);
      assert.equal(physics.groundY,0);assert.equal(physics.substeps,6);
      const floor=object('XPBD ground plane visual');assert.equal(floor.matrix[10]+floor.shape.params['size y'],0);
      features.physics={vertices:12,pinned:4,dynamic:8,collider:'groundY plane'};
    });
    ledger.attempt('Both runtime SceneControl programs contain usable widgets', () => {
      const global=document.global('parameters'),source=global.authorData.records.find(r=>r.kind==='source');
      assert(source.payload.text.includes('ctx.control.register'));assert(source.payload.text.includes('animation.seek'));
      const program=global.programs[0];assert(program.enabled);assert.equal(program.widgets.filter(w=>w.kind==='slider').length,1);
      assert.deepEqual(program.widgets.filter(w=>w.kind==='button').map(w=>w.command),['animation.play','animation.pause']);
      const descriptor=object('Animation laboratory').authoring.authorData.records.find(r=>r.id===source.id);
      assert.equal(descriptor.payload.format,'frame.scene-control');assert.equal(descriptor.refs[0].owner,'scene');
    });
    features.requiredMeshes=['Target constrained arm','Animated child vane','PointDeform diaphragm','XPBD suspended strip','XPBD ground plane visual'];
  } else if (file === 'pro-large-scale-10km.hash') {
    ledger.attempt('Float64 10 km datum retains millimetre geometry and 25 micron witness', () => {
      const datum=object('Survey datum +12500m +350m -9800m').matrix.slice(9);
      assert.deepEqual(datum,[12500000,350000,-9800000]);
      const p=object('1 mm CAD detail').shape.params;assert.deepEqual([p['size x'],p['size y'],p['size z']],[1,.6,.4]);
      const bounds=boundsOf(object('0.025 mm witness strip').positions),width=bounds.max[0]-bounds.min[0];
      assert(Math.abs(width-.025)<1e-8);assert(Math.abs(((datum[0]+width)-datum[0])-width)<1e-8);
      const view=document.global('camera'),distance=Math.hypot(...list(view.slice(8,11)).map((v,i)=>v-view[5+i]));
      assert(distance>0 && distance<10);assert.equal(features.cameras,2);
      Object.assign(features,{datumMm:datum,partSizeMm:[1,.6,.4],witnessWidthMm:width,nearEyeDistanceMm:distance});
    });
    ledger.attempt('Nested 2 by 3 Cloner instantiates the micro CAD source', () => {
      const outer=object('Outer two-row cloner'),inner=object('Inner three-column cloner'),instance=object('Micro part instance');
      assert.equal(inner.parent,outer.hash);assert.equal(instance.parent,inner.hash);assert.equal(instance.shape.params.object,object('1 mm CAD detail').hash);
      const count=[outer,inner].reduce((n,o)=>{const p=parameters(o);assert.equal(p.type,'matrix');return n*p['count x']*p['count y']*p['count z'];},1);
      assert.equal(count,6);features.occurrences=6;
    });
    features.requiredMeshes=['1 mm CAD detail','0.025 mm witness strip','Distant survey reference'];
  } else if (file === 'pro-organic-landscape.hash') {
    ledger.attempt('Sixteen canonical presets retain production parameters and finite Web geometry', () => {
      const owners=document.objects.filter(o=>o.authoring?.library?.type==='tree');
      assert.deepEqual(plants.fields.type,PLANT_PRESETS);assert.deepEqual(owners.map(o=>o.authoring.library.params.type),PLANT_PRESETS);
      features.plants=[];
      for(const [i,owner] of owners.entries()){
        const params=owner.authoring.library.params;assert.equal(params.seed,6139+i);assert.equal(params.growth,100);
        const mesh=plants.makePlant(plants.settings(params));finiteGeometry(mesh.vertices,mesh.indices);
        features.plants.push({preset:params.type,vertices:mesh.vertices.length/3,triangles:mesh.indices.length/3});
        features.requiredMeshes.push(owner.name);
      }
    });
    ledger.attempt('Every plant is grounded on an exact control point of the 64-cell terrain', () => {
      const terrain=object('Organic survey terrain'),data=terrain.shape.data;
      assert.equal(terrain.shape.params.mode,'organic');assert.equal(Object.keys(data.vertices).length,81);
      assert.equal(K.buildSplineSurface.resolve(data).fills.length,64);
      for(const owner of document.objects.filter(o=>o.authoring?.library?.type==='tree'))assert(Object.values(data.vertices).some(p=>p.every((v,i)=>v===owner.matrix[9+i])));
      features.terrainCells=64;
    });
    ledger.attempt('Doc, AuthorData references and FrameFields metadata cover all plants', () => {
      const global=document.global('parameters'),survey=global.authorData.records.find(r=>r.name==='Canonical botanical survey');
      assert.equal(survey.refs.length,32);assert.deepEqual(survey.payload.data.presets,PLANT_PRESETS);
      assert.equal(global.fields.length,16);
      for(const [i,field] of global.fields.entries()){assert(document.byId.has(field.owner));assert.equal(field.name,'plot');assert.equal(field.strVal,'P'+String(i+1).padStart(2,'0'));}
    });
    features.requiredMeshes.push('Organic survey terrain');
  } else assert.fail('Unknown product fixture: '+file);
  return features;
}

/** Compare authored fields while allowing extra native defaults/derived data. */
function compareValue(expected, actual, label, ledger, {absolute = 1e-8, relativeTolerance = 2e-10} = {}) {
  if (typeof expected === 'number') {
    // These production native channels use Vec3f metres internally; ordinary
    // spline cages and affine frames retain the stricter Float64 comparison.
    if (/\.poses\[[^\]]+\]\.deltas\[|\.pointTracks\[[^\]]+\]\.keys\[\d+\]\.positions\[/.test(label)) {
      absolute = Math.max(absolute, 1e-5); relativeTolerance = Math.max(relativeTolerance, 3e-7);
    }
    ledger.check(label, typeof actual === 'number' && Number.isFinite(actual)
      && Math.abs(actual - expected) <= absolute + relativeTolerance * Math.max(Math.abs(expected), Math.abs(actual)),
    {expected, actual});
  } else if (Array.isArray(expected) || ArrayBuffer.isView(expected)) {
    if (!ledger.check(label + ' exists', Array.isArray(actual) || ArrayBuffer.isView(actual), {expected: brief(expected), actual: brief(actual)})) return;
    ledger.check(label + ' length', expected.length === actual.length, {expected: expected.length, actual: actual.length});
    // Morph delta lists and animation channels are maps keyed by component/channel.
    // Ordinary arrays, including pose order, keyframe order and program data, are ordered.
    const keyed = /(?:\.deltas|\.animation)$/.test(label) && expected.every(row => Array.isArray(row) && typeof row[0] === 'string');
    const recordKey = /\.authorData\.records$|\.programs$/.test(label) ? row => row.id
      : /\.fields$/.test(label) ? row => row.owner + ':' + row.name
      : /\.pointTracks$/.test(label) ? row => row.target : null;
    if (recordKey) {
      const rows = new Map(list(actual).map(row => [recordKey(row), row]));
      for (const row of expected) compareValue(row, rows.get(recordKey(row)), label + '[' + recordKey(row) + ']', ledger, {absolute, relativeTolerance});
    } else if (keyed) {
      const rows = new Map(list(actual).map(row => [row?.[0], row]));
      for (const row of expected) compareValue(row, rows.get(row[0]), label + '[' + row[0] + ']', ledger, {absolute, relativeTolerance});
    } else for (let i = 0; i < expected.length; i++) compareValue(expected[i], actual[i], label + '[' + i + ']', ledger, {absolute, relativeTolerance});
  } else if (expected && typeof expected === 'object') {
    if (!ledger.check(label + ' exists', actual !== null && typeof actual === 'object', {expected: brief(expected), actual: brief(actual)})) return;
    for (const [key, value] of Object.entries(expected)) compareValue(value, actual[key], label + '.' + key, ledger, {absolute, relativeTolerance});
  } else ledger.check(label, expected === actual, {expected, actual});
}

function compareCage(expected, actual, label, ledger, {pointTrackFloat32 = false} = {}) {
  if (!ledger.check(label + ' exists', !!actual)) return;
  compareValue(expected.approximation, actual.approximation, label + '.approximation', ledger);
  compareValue(expected.vertices, actual.vertices, label + '.vertices', ledger,
    pointTrackFloat32 ? {absolute: 1e-5, relativeTolerance: 3e-7} : {});
  ledger.check(label + ' vertex identity set', Object.keys(expected.vertices).sort().join() === Object.keys(actual.vertices).sort().join());
  // The spline sampler treats omitted soft exactly as false. True must never
  // disappear; do not confuse losing it with merely omitting a false default.
  const segments = Object.fromEntries(Object.entries(actual.segments).map(([id, segment]) => [id, {
    ...segment, ...(expected.segments[id]?.soft === false && segment.soft === undefined ? {soft: false} : {}),
  }]));
  compareValue(expected.segments, segments, label + '.segments', ledger);
  ledger.check(label + ' span identity set', Object.keys(expected.segments).sort().join() === Object.keys(actual.segments).sort().join());
  compareValue(expected.sequences, actual.sequences, label + '.sequences', ledger);
  compareValue(expected.freeHandles ?? {}, actual.freeHandles ?? {}, label + '.freeHandles', ledger);
  // Cage version/next allocation counters and sourceCells are codec bookkeeping
  // and resolver hints; AGENTS.md requires rebuilding cells from the controls.
}

function compareAuthoring(expected, actual, label, ledger) {
  if (!expected) return;
  // Empty authoring and explicit default polygon crease records are optional
  // in HASH. No nondefault feature is manufactured by these defaults.
  actual ??= {};
  for (const [key, value] of Object.entries(expected)) {
    if (key === 'library' && value.type === 'tree') {
      if (!ledger.check(label + '.library retained', !!actual.library)) continue;
      for (const [field, data] of Object.entries(value)) {
        if (field !== 'slots') compareValue(data, actual.library[field], label + '.library.' + field, ledger);
        else {
          // Plants populate bark/foliage slots while rebuilding. New derived
          // slots are allowed; every authored slot still has to retain its UID.
          const slots = actual.library.slots ?? [];
          for (const slot of data) compareValue(slot, slots.find(item => item.uid === slot.uid), label + '.library.slot ' + slot.uid, ledger);
          ledger.check(label + '.library slots decoded', Array.isArray(slots));
        }
      }
      continue;
    }
    if (key !== 'tags') {
      const defaults = {version: 1, animation: [], creaseAngle: 44};
      compareValue(value, actual[key] ?? defaults[key], label + '.' + key, ledger);
      continue;
    }
    const incoming = new Map((actual.tags ?? []).map(tag => [tag.uid, tag]));
    for (const tag of value) {
      const preserved = incoming.get(tag.uid);
      if (!ledger.check(label + '.tag ' + tag.uid + ' identity', !!preserved, {kind: tag.kind})) continue;
      for (const [field, data] of Object.entries(tag)) {
        if (field === 'reference' && data?.vertices && data?.segments) compareCage(data, preserved.reference, label + '.tag ' + tag.uid + '.reference', ledger);
        else compareValue(data, preserved[field], label + '.tag ' + tag.uid + '.' + field, ledger);
      }
    }
  }
}

function compareMeshCorners(before, after, label, ledger) {
  if (!before.positions) return;
  if (!ledger.check(label + ' polygon geometry retained', !!after.positions && !!after.indices)) return;
  if (!ledger.check(label + ' triangle count', before.indices.length === after.indices.length)) return;
  // Native crease aliases may add vertices. Preserve every oriented triangle
  // corner, with the Float32 mm->m->mm conversion error explicitly bounded.
  let worst = 0, failed = 0;
  for (let i = 0; i < before.indices.length; i++) for (let k = 0; k < 3; k++) {
    const a = before.positions[before.indices[i] * 3 + k];
    const b = after.positions[after.indices[i] * 3 + k];
    const delta = Math.abs(a - b);
    worst = Math.max(worst, delta);
    if (!Number.isFinite(b) || delta > 1e-5 + 3e-7 * Math.max(Math.abs(a), Math.abs(b))) failed++;
  }
  ledger.check(label + ' oriented corner positions', failed === 0, {failedComponents: failed, maxDifferenceMm: worst});
}

export function compareHashDocuments(before, after, ledger) {
  ledger.check('All authored entity identities retained', before.ids.length === after.ids.length
    && before.ids.every(id => after.byId.has(id)), {before: before.ids.length, after: after.ids.length});
  for (const source of before.objects) {
    const target = after.byId.get(source.hash);
    if (!ledger.check('Entity retained: ' + source.name, !!target, source.hash)) continue;
    const label = source.name + ' (' + source.hash + ')';
    compareValue(source.name, target.name, label + '.name', ledger);
    compareValue(source.parent, target.parent, label + '.parent', ledger);
    compareValue(source.flags, target.flags, label + '.visibility/enabled', ledger);
    compareValue(source.matrix, target.matrix, label + '.matrix', ledger);
    if (source.pivot) compareValue(source.pivot, target.pivot ?? IDENTITY, label + '.pivot', ledger);
    if (source.shape) {
      if (ledger.check(label + '.shape retained', !!target.shape)) {
        compareValue(source.shape.type, target.shape.type, label + '.shape.type', ledger);
        compareValue(source.shape.params, target.shape.params, label + '.shape.params', ledger);
        if (source.shape.data) compareCage(source.shape.data, target.shape.data, label + '.shape.data', ledger,
          {pointTrackFloat32: (before.global('parameters')?.pointTracks ?? []).some(track => track.target === source.hash && track.isSpline)});
      }
    } else compareValue(source.kind, target.kind, label + '.kind', ledger);
    compareAuthoring(source.authoring, target.authoring, label + '.authoring', ledger);
    compareMeshCorners(source, target, label, ledger);
    for (const tag of source.tags) {
      if (!ledger.check(label + ' material/UV tag retained: ' + tag, target.tags.includes(tag))) continue;
      for (const key of ['material', 'faces', 'uv']) {
        const expected = before.get(tag, key);
        if (expected === undefined) continue;
        const actual = after.get(tag, key);
        if (key === 'faces') {
          // Both runtimes may omit the zero tail of a binary face mask. Every
          // authored selected bit must survive; a missing mask is never equal.
          let same = actual instanceof Uint8Array;
          if (same) for (let i = 0; i < Math.max(expected.length, actual.length); i++) {
            if ((expected[i] ?? 0) !== (actual[i] ?? 0)) { same = false; break; }
          }
          ledger.check(label + '.tag ' + tag + '.faces', same, {beforeBytes: expected.length, afterBytes: actual?.length});
        } else compareValue(expected, actual, label + '.tag ' + tag + '.' + key, ledger,
          key === 'uv' ? {absolute: 1e-7, relativeTolerance: 3e-7} : {absolute: 0, relativeTolerance: 0});
      }
    }
    const sourceMaterials = source.tags.filter(tag => before.get(tag, 'material'));
    const surviving = target.tags.filter(tag => sourceMaterials.includes(tag));
    ledger.check(label + ' material tag precedence retained', sourceMaterials.join() === surviving.join());
    const light = before.get(source.hash, 'light');
    if (light) {
      const nativeLight = after.get(source.hash, 'light');
      if (ledger.check(label + '.light retained', nativeLight?.length === 3)) {
        compareValue(light[0], nativeLight[0], label + '.light.intensity', ledger, {absolute: 1e-5, relativeTolerance: 2e-7});
        // Native stores RGB; its inverse Kelvin fit is approximate, not a byte codec.
        ledger.check(label + '.light.temperature', nativeLight[1] >= 1000 && nativeLight[1] <= 40000
          && Math.abs(light[1] - nativeLight[1]) <= 10, {expectedKelvin: light[1], actualKelvin: nativeLight[1], toleranceKelvin: 10});
        compareValue(light[2], nativeLight[2], label + '.light.angularSize', ledger, {absolute: 1e-5, relativeTolerance: 2e-7});
      }
    }
  }
  for (const uid of before.materials) {
    if (!ledger.check('Authored material retained: ' + uid, after.materials.includes(uid))) continue;
    for (const key of ['name', 'parameters', 'maps']) {
      const expected = before.get(uid, key);
      if (expected === undefined) continue;
      let actual = after.get(uid, key);
      if (key === 'maps' && !actual && expected.every(id => id === '00000000000000000000000000000000')) {
        actual = expected.map(() => '00000000000000000000000000000000');
      }
      compareValue(expected, actual, 'material ' + uid + '.' + key, ledger,
        key === 'parameters' ? {absolute: 1e-5, relativeTolerance: 2e-7} : {absolute: 0, relativeTolerance: 0});
    }
  }
  for (const uid of before.assets) {
    if (!ledger.check('Authored image retained: ' + uid, after.assets.includes(uid))) continue;
    const expected = before.get(uid, 'image'), actual = after.get(uid, 'image');
    ledger.check('Embedded image bytes retained: ' + uid, !!actual && Buffer.from(expected).equals(Buffer.from(actual)),
      {beforeBytes: expected?.length, afterBytes: actual?.length});
  }
  compareAuthoring(before.global('parameters'), after.global('parameters'), 'scene.authoring', ledger);
  for (const field of ['camera', 'units']) {
    const expected = before.global(field);
    if (expected !== undefined) compareValue(expected, after.global(field), 'scene.' + field, ledger);
  }
}

async function validateNative(file, input, codecs, executable, record, ledger) {
  let api, exported;
  const warnings = [];
  try {
    api = await connectNativeBridge({executable, repoRoot: REPO_ROOT, onStderr: text => warnings.push(text), timeoutMs: 120000});
    const summary = await ledger.run('nativeLoad', async () => {
      const start = performance.now();
      await api.call('scene.open', {path: resolve(file)});
      record.timings.nativeOpenMs = performance.now() - start;
      const inspected = await api.call('scene.inspect');
      const imported = await api.call('diagnostics.import');
      ledger.check('Native import has no entity errors', imported.entityErrors === 0, imported);
      ledger.check('Native inspect covers every entity', inspected.count === inspected.objects.length && inspected.count <= 512);
      ledger.check('Native entity count', inspected.count === input.ids.length, {expected: input.ids.length, actual: inspected.count});
      for (const owner of input.objects) ledger.check('Native entity present: ' + owner.name,
        inspected.objects.some(item => item.hash === owner.hash && item.name === owner.name && item.parent === owner.parent));
      ledger.attempt('All native entity positions finite', () => finiteTree(inspected.objects.map(o => o.pos)));
      record.native = {entities: inspected.count, materials: inspected.materialCount, ...inspected.stats, import: imported};
      return inspected;
    });
    if (!summary) return;
    await ledger.run('nativeGeometry', async () => {
      const meshes = summary.objects.filter(owner => owner.mesh && owner.mesh.triangles > 0);
      ledger.check('Scene contains evaluated nonempty geometry', meshes.length > 0);
      for (const name of record.features?.requiredMeshes ?? []) ledger.check('Required evaluated mesh: ' + name,
        meshes.some(owner => owner.name === name));
      record.native.meshesChecked = meshes.length;
      const start = performance.now();
      for (const owner of meshes) {
        try {
          const mesh = await api.call('diagnostics.mesh', {id: owner.hash, geometry: true});
          ledger.check(owner.name + ' all vertices finite', mesh.finite === true);
          ledger.check(owner.name + ' all indices valid', mesh.indicesValid === true);
          ledger.check(owner.name + ' nonempty expected mesh', mesh.vertexCount > 0 && mesh.triangleCount === owner.mesh.triangles);
          ledger.attempt(owner.name + ' finite ordered bbox', () => finiteBounds(mesh.bounds, owner.name));
          const normals = await api.call('diagnostics.normals', {id: owner.hash});
          ledger.check(owner.name + ' all stored normals finite and unit length', normals.ok === true && normals.invalidNormals === 0, {invalidNormals: normals.invalidNormals});
          ledger.check(owner.name + ' normals exist', normals.cornerSamples?.length > 0);
          ledger.attempt(owner.name + ' sampled normals finite and unit length', () => {
            for (const normal of normals.cornerSamples ?? []) {
              assert.equal(normal.length, 3); finiteTree(normal);
              assert(Math.abs(Math.hypot(...normal) - 1) <= 0.1);
            }
          });
        } catch (error) { ledger.check(owner.name + ' geometry diagnostics completed', false, error.message); }
      }
      record.timings.nativeGeometryMs = performance.now() - start;
    });
    await ledger.run('nativeFeatures', async () => {
      const docs = await api.call('docs.get', {});
      ledger.check('Native Doc text is exact', docs.text === input.global('parameters').documentation);
      if (record.file === 'pro-animation-physics.hash') {
        const trajectory = await api.call('animation.trajectory', {id: named(input, 'Bezier carrier').hash, frame: 30});
        ledger.attempt('Native Bezier evaluates the independent cubic oracle at frame 30', () => {
          assert.equal(trajectory.sample.frame, 30);
          const expected = [55,22,-4.5]; // [P0 + 3*P1 + 3*P2 + P3]/8, symmetric time handles.
          assert.equal(trajectory.sample.world.length, 3);
          assert(trajectory.sample.world.every((v,i)=>Number.isFinite(v) && Math.abs(v-expected[i])<1e-8));
        });
        record.native.bezierFrame30Mm = trajectory.sample?.world;
        const physics = await api.call('physics.inspect', {id: named(input, 'XPBD suspended strip').hash});
        ledger.check('Native XPBD tag and six solver substeps loaded', physics.enabled === true && physics.substeps === 6);
        ledger.attempt('Native physics coefficients are finite', () => finiteTree(physics));
        record.native.physics = physics; // Uninitialized at rest is not a simulation pass.
        const programs = await api.call('programs.list', {}), expected = input.global('parameters').programs[0];
        ledger.check('Native declarative program and three widgets loaded', programs.some(p=>p.id===expected.id && p.enabled && p.widgets===3));
        const source = await api.call('programs.get', {id: expected.id});
        ledger.check('Native program source preserved', source.message === expected.source);
      }
      if (record.file === 'pro-large-scale-10km.hash') {
        const replicas = await api.call('diagnostics.replicas', {id: named(input, 'Outer two-row cloner').hash});
        ledger.check('Native nested Cloner creates six final occurrences', replicas.occurrences === 6 && replicas.hasActiveGenerators);
        ledger.check('Micro assembly occurrences are not accidentally mirrored', replicas.mirrored === 0);
        record.native.occurrences = replicas.occurrences;
      }
      if (record.file === 'pro-organic-landscape.hash') {
        const plants = input.objects.filter(owner=>owner.authoring?.library?.type==='tree');
        for (const [i, owner] of plants.entries()) {
          const name = await api.call('fields.read', {owner: owner.hash, field: 'name'});
          const visible = await api.call('fields.read', {owner: owner.hash, field: 'visible'});
          const plot = await api.call('fields.read', {entity: owner.hash, name: 'plot'});
          ledger.check(owner.name + ' shared name/visible fields readable', name.value === owner.name && visible.value === true);
          ledger.check(owner.name + ' native plot metadata readable', plot.kind === 'string' && plot.value === 'P'+String(i+1).padStart(2,'0'));
        }
      }
    });
    await ledger.run('preservation', async () => {
      const start = performance.now();
      exported = await api.call('scene.export', {format: 'hash', includeData: true});
      record.timings.nativeExportMs = performance.now() - start;
      const bytes = Buffer.from(exported.base64, 'base64url');
      ledger.check('Native exported byte count', bytes.length === exported.bytes);
      ledger.check('Native exported digest', sha256(bytes) === exported.sha256);
      record.native.exportBytes = bytes.length;
      record.native.exportSHA256 = sha256(bytes);
      const decodeStart = performance.now();
      const decoded = await readHashDocument(bytes, codecs);
      record.timings.exportWebDecodeMs = performance.now() - decodeStart;
      ledger.attempt('Native export object authoring passes the shipped HTML schema', () => {
        for (const owner of decoded.objects) codecs.validateAuthoring(owner.authoring);
      });
      compareHashDocuments(input, decoded, ledger);
    });
    if (exported?.base64) await ledger.run('nativeReopen', async () => {
      const start = performance.now();
      await api.call('scene.open', {name: record.file, base64: exported.base64});
      record.timings.nativeReopenMs = performance.now() - start;
      const imported = await api.call('diagnostics.import');
      const inspected = await api.call('scene.inspect');
      ledger.check('Native export reopens without entity errors', imported.entityErrors === 0, imported);
      ledger.check('Native export reopens with all entity IDs', inspected.count === input.ids.length
        && input.ids.every(id => inspected.objects.some(owner => owner.hash === id)));
    });
  } catch (error) { await ledger.run('nativeTransport', async () => { throw error; }); }
  finally {
    await ledger.run('nativeCleanup', async () => {
      if (api && exported?.id && api.healthy()) await api.call('scene.export.release', {id: exported.id});
      if (api) {
        const closed = await api.close();
        ledger.check('Native bridge closed cleanly', closed.code === 0 && !closed.protocolError, closed);
      }
    });
    const text = warnings.join('').trim();
    if (text) record.nativeStderr = text;
  }
}

export async function runGoldenScenes({executable, scenesDirectory = DEFAULT_SCENES} = {}) {
  const report = {
    schemaVersion: 1, suite: 'pro-w3f-golden-scenes', status: 'FAIL',
    scope: 'Production Web FrameHash/SPL1 decode, authoring schema, spline boundary differential and plant CPU geometry; native C++ CPU open/generation/inspection/export, Bezier sampling and Cloner expansion. No browser GPU, DX12 pixels, floating-origin GPU precision, physics playback or hardware performance qualification.',
    runtime: {node: process.version, platform: process.platform, arch: process.arch},
    maxTotalBytes: MAX_TOTAL_BYTES, failures: [], scenes: [],
  };
  try { executable ??= await locateNativeBridge(); }
  catch (error) {
    report.status = error.code === 'NATIVE_BRIDGE_UNAVAILABLE' ? 'BLOCKED' : 'FAIL';
    report.failures.push({check: 'Native bridge availability', error: error.message});
    return report;
  }
  report.executable = executable;
  report.executableSHA256 = sha256(await readFile(executable));
  report.indexSHA256 = sha256(await readFile(join(REPO_ROOT, 'index.html')));
  const codecs = await loadProductionCodecs();
  const generated = await generateProductScenes({write: false});
  const generatedAgain = await generateProductScenes({write: false});
  const expected = new Map(generated.scenes.map(scene => [scene.file, scene]));
  const repeated = new Map(generatedAgain.scenes.map(scene => [scene.file, scene]));
  const listed = (await readdir(scenesDirectory)).filter(file => /^pro-.*\.hash$/.test(file)).sort();
  if (JSON.stringify(listed) !== JSON.stringify([...SCENE_FILES].sort())) report.failures.push({check: 'Exactly six expected product HASH files', expected: SCENE_FILES, actual: listed});
  if (SCENE_FILES.length !== 6 || new Set(SCENE_FILES).size !== 6) report.failures.push({check: 'Six distinct fixture names required'});
  let totalBytes = 0;
  for (const file of SCENE_FILES) {
    const record = {file, status: 'FAIL', checks: 0, failures: [], stages: {}, timings: {}};
    report.scenes.push(record);
    const ledger = makeLedger(record);
    let bytes, decoded;
    await ledger.run('determinism', async () => {
      bytes = await readFile(join(scenesDirectory, file));
      record.bytes = bytes.length; totalBytes += bytes.length;
      record.sha256 = sha256(bytes);
      ledger.check('Fixture is nonempty', bytes.length > 0);
      ledger.check('Recipe includes the scene', !!expected.get(file));
      ledger.check('Repeated recipe includes the scene', !!repeated.get(file));
      if (expected.has(file) && repeated.has(file)) {
        ledger.check('Two independent generations are byte identical', Buffer.from(expected.get(file).bytes).equals(Buffer.from(repeated.get(file).bytes)));
        ledger.check('Committed fixture matches deterministic recipe', bytes.equals(Buffer.from(expected.get(file).bytes)));
      }
    });
    if (bytes) decoded = await ledger.run('webDecode', async () => {
      const start = performance.now();
      const document = await readHashDocument(bytes, codecs);
      record.timings.webDecodeMs = performance.now() - start;
      record.web = {records: document.records.size, entities: document.ids.length, materials: document.materials.length, assets: document.assets.length,
        splineShapes: document.objects.filter(o => o.shape).length, authoredMeshes: document.objects.filter(o => o.positions).length};
      ledger.check('All physical records decoded with production FrameHash', document.records.size > 0);
      ledger.check('Every generated entity persisted', expected.get(file)?.scene.objects.length === document.ids.length);
      return document;
    });
    if (decoded) {
      const start = performance.now();
      record.features = await ledger.run('featureCoverage', () => validateFeatureCoverage(file, decoded, codecs, ledger));
      record.timings.featureCoverageMs = performance.now() - start;
      await validateNative(join(scenesDirectory, file), decoded, codecs, executable, record, ledger);
    }
    record.status = record.failures.length ? 'FAIL' : 'PASS';
    console.log(`[${record.status}] ${file} ${record.bytes ?? '?'} bytes; Web decode ${(record.timings.webDecodeMs ?? 0).toFixed(2)} ms; native CPU open ${(record.timings.nativeOpenMs ?? 0).toFixed(2)} ms; ${record.failures.length} failures`);
    for (const failure of record.failures) console.log(`  FAIL ${failure.stage}: ${failure.check}${failure.detail === undefined ? '' : ' — ' + brief(failure.detail)}`);
  }
  report.totalBytes = totalBytes;
  if (totalBytes > MAX_TOTAL_BYTES) report.failures.push({check: 'Aggregate committed fixture budget', totalBytes, maxTotalBytes: MAX_TOTAL_BYTES});
  if (generated.totalBytes !== totalBytes || generatedAgain.totalBytes !== totalBytes) report.failures.push({check: 'Generation totals match committed bytes', totalBytes, generated: generated.totalBytes, repeated: generatedAgain.totalBytes});
  report.checks = report.scenes.reduce((sum, scene) => sum + scene.checks, 0);
  report.failedChecks = report.failures.length + report.scenes.reduce((sum, scene) => sum + scene.failures.length, 0);
  report.status = report.failedChecks === 0 && report.scenes.length === 6 ? 'PASS' : 'FAIL';
  return report;
}

async function main() {
  if (process.argv.includes('--help')) {
    console.log('node tests/pro-w3f-golden-scenes.mjs [--binary=<frame_core_bridge(.exe)>] [--scenes-dir=<directory>] [--report=<output.json>]\nExit: 0 PASS, 1 regression, 2 missing bridge. Fixtures are never rewritten. GPU/image acceptance is separate.');
    return;
  }
  let report;
  try { report = await runGoldenScenes({scenesDirectory: resolve(option('scenes-dir', DEFAULT_SCENES))}); }
  catch (error) { report = {suite: 'pro-w3f-golden-scenes', status: 'FAIL', failures: [{check: 'Suite setup', error: error.stack || error.message}]}; }
  const output = option('report');
  if (output) {
    const path = resolve(output);
    const protectedPaths = [fileURLToPath(import.meta.url), ...SCENE_FILES.map(file => join(DEFAULT_SCENES, file)), join(DEFAULT_SCENES, 'generate-pro-product-scenes.mjs')];
    assert(!protectedPaths.includes(path), 'Report must not overwrite code or fixture inputs');
    await mkdir(dirname(path), {recursive: true});
    await writeFile(path, JSON.stringify(report, null, 2) + '\n');
  }
  console.log(JSON.stringify({status: report.status, scenes: report.scenes?.length ?? 0, totalBytes: report.totalBytes,
    maxTotalBytes: report.maxTotalBytes, checks: report.checks, failedChecks: report.failedChecks, failures: report.failures,
    scope: report.scope, ...(output ? {report: resolve(output)} : {})}, null, 2));
  process.exitCode = report.status === 'PASS' ? 0 : report.status === 'BLOCKED' ? 2 : 1;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) await main();
