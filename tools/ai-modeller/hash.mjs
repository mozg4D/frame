import assert from 'node:assert/strict';
import {createHash, webcrypto} from 'node:crypto';
import {mkdir, readFile, rename, rm, writeFile} from 'node:fs/promises';
import {basename, dirname, resolve} from 'node:path';
import {loadKernel} from './kernel.mjs';

const SCHEMA = 'frame-ai-cage/1';
const ID = /^[0-9a-f]{32}$/;
const sha256 = value => createHash('sha256').update(value).digest('hex');
const stableId = value => sha256(SCHEMA + '\0' + value).slice(0, 32);
const unsupported = feature => { throw Error('Unsupported HASH for AI modeller: ' + feature); };

function section(source, start, end) {
  const a = source.indexOf(start), b = source.indexOf(end, a + start.length);
  if (a < 0 || b <= a) throw Error('Frame source boundary changed: ' + start);
  return source.slice(a, b);
}

function sourceLine(source, predicate, label) {
  const lines = source.split('\n').filter(predicate);
  if (lines.length !== 1) throw Error('Frame source declaration changed: ' + label);
  return lines[0];
}

/** Use the current application's codecs and metadata preflight, not a copied format. */
export async function loadHashRuntime(frameSource) {
  const {K, html, sourceSHA256} = await loadKernel(frameSource);
  const H = new Function('crypto', section(html, 'function createFrameHashCodec(){',
    'const FrameHash=createFrameHashCodec();') + ';return createFrameHashCodec();')(webcrypto);
  const sourceTypes = sourceLine(html, line => line.includes('solids=new Set(') && line.includes('supported=new Set('), 'spline types');
  const sourceSpecial = sourceLine(html, line => line.includes('const special=new Set(') && line.includes('createFrameSplineCodec('), 'special spline types');
  const types = new Function('createFrameSplineCodec', sourceTypes + '\n' + sourceSpecial + '\nreturn shapeCodec;')(value => value);
  const definitions = section(html, 'const definitions = {', '\n};');
  const splineDefinition = sourceLine(definitions, line => /^\s+spline:\[/.test(line), 'spline defaults');
  const patchDefinition = sourceLine(definitions, line => /^\s+spline_patch:\[/.test(line), 'patch defaults');
  const approximation = sourceLine(html, line => line.startsWith('const approximation = '), 'spline approximation');
  const defaultFactory = section(html, 'const defaults = fields => {', '\n// Immutable native record leases.');
  const shapeSource = section(html, 'function frameCellLoops(', '// The cubic kernel');
  // The supported shapes use their exact native defaults. The two unused entries
  // satisfy identity checks in the native defaults() helper without loading UI.
  const shape = new Function('types', approximation + '\nconst definitions={\n' +
    splineDefinition + '\n' + patchDefinition + '\ntree:[null,null,{}],car:[null,null,{}]};\n' +
    defaultFactory + '\n' + shapeSource + '\nreturn createFrameSplineCodec(types);')(types);
  const FrameSpline = {
    encodeShape: value => {
      if (!['spline', 'spline_patch'].includes(value?.type)) unsupported('only editable spline and spline_patch shapes are supported');
      return shape.encode(value);
    },
    decodeShape: bytes => {
      if (bytes instanceof Uint8Array && bytes.length >= 5 && !['spline', 'spline_patch'].includes(types[bytes[4]])) {
        unsupported('shape ' + (types[bytes[4]] ?? bytes[4]));
      }
      return shape.decode(bytes);
    },
    K: () => K,
  };
  const materialKeysSource = sourceLine(html, line => line.startsWith('const frameMaterialKeys='), 'material keys');
  const materialDefaultsSource = sourceLine(html, line => line.startsWith('const frameMaterialDefaults='), 'material defaults');
  const materialSource = materialKeysSource + '\n' + materialDefaultsSource + '\n' +
    section(html, 'function materialNumericOptions(key){', "$('tabAddMaterial').onclick=") + '\n' +
    section(html, 'function hsl2rgb(h, s, l) {', 'var envImg =');
  const nativeSource = materialSource + '\n' +
    section(html, '    const FM=(()=>{', '    const CAMERA_RELATIVE_WGSL=') + '\n' +
    sourceLine(html, line => line.trimStart().startsWith('const viewShadingNames='), 'view modes') + '\n' +
    sourceLine(html, line => line.trimStart().startsWith('function validNativeCamera('), 'camera validation') + '\n' +
    'const materialKeys=frameMaterialKeys,appearanceId=FrameHash.address;\n' +
    section(html, '    async function decodeAppearancePlan(', '    function validateOwnerPolygonMasks(') + '\n' +
    section(html, '    function nativePlanningYield(){', '    async function nativeDecodeMesh(file,o){');
  // Scene features outside this tool's editable-cage subset are rejected, never
  // silently evaluated through stand-in plugin, animation or author-data code.
  const noAuthoring = value => { if (value !== undefined) unsupported('owner animation, tags, plugins or author data'); return null; };
  const plugins = {prepareAuthoring: async objects => {
    if (objects.some(o => o.authoring !== null)) unsupported('plugin authoring');
  }, owner: () => null};
  const authorData = {envelope: () => unsupported('author data'), preflightDocument: (_objects, root) => {
    if (root !== undefined) unsupported('root author data');
  }};
  const documentation = {limit: Infinity, normalize: () => unsupported('scene documentation')};
  const native = new Function('FrameHash', 'FrameSpline', 'nativeRecord', 'frameValidateAuthoring',
    'FramePlugins', 'FrameAuthorData', 'FrameDocumentation', 'tagDefinitions', nativeSource +
    '\nreturn {nativeDecodePlan,validNativeCamera,FM,materialKeys,materialDefaults:frameMaterialDefaults,hsl2rgb};')(
      H, FrameSpline, (id, type, value) => ({id, type, value}), noAuthoring, plugins, authorData, documentation, {});
  return {K, H, shape: FrameSpline, ...native, sourceSHA256};
}

function checkName(value, label) {
  if (typeof value !== 'string' || !value.trim() || value.includes('\0') || value.length > 16384) throw Error('Invalid ' + label);
  return value;
}

function checkId(value, label) {
  if (!ID.test(value)) throw Error('Invalid native ' + label + ' identifier');
  return value;
}

function rgbToHsl([r, g, b]) {
  const high = Math.max(r, g, b), low = Math.min(r, g, b), delta = high - low, l = (high + low) / 2;
  const h = delta ? 60 * (high === r ? (g - b) / delta + (g < b ? 6 : 0) : high === g ? (b - r) / delta + 2 : (r - g) / delta + 4) : 0;
  return [h, delta ? delta / (1 - Math.abs(2 * l - 1)) * 100 : 0, l * 100];
}

function materialValues(component, runtime) {
  const {materialKeys, materialDefaults} = runtime, m = component.material;
  if (!m || !Array.isArray(m.color) || m.color.length !== 3 || m.color.some(v => !Number.isFinite(v) || v < 0 || v > 1)) throw Error('Material color must be three sRGB values in [0,1]');
  const roughness = m.roughness ?? .6, metallic = m.metallic ?? 0;
  for (const [key, value] of Object.entries({roughness, metallic})) if (!Number.isFinite(value) || value < 0 || value > 1) throw Error('Invalid material ' + key);
  const values = {...materialDefaults, h: 0, s: 0, l: 50, emm: 0, rough: 60, metal: 0, opac: 0, bump: 0};
  const prior = component.native?.materialParameters, snapshot = component.native?.materialSnapshot;
  if (prior) {
    if (!Array.isArray(prior) || prior.length !== materialKeys.length || prior.some(v => !Number.isFinite(v))) throw Error('Native material schema differs from the current Frame source');
    materialKeys.forEach((key, i) => { values[key] = prior[i]; });
  }
  if (!snapshot || !m.color.every((v, i) => Object.is(v, snapshot.color?.[i]))) [values.h, values.s, values.l] = rgbToHsl(m.color);
  if (!snapshot || roughness !== snapshot.roughness) values.rough = roughness * 100;
  if (!snapshot || metallic !== snapshot.metallic) values.metal = metallic * 100;
  return Float64Array.from(materialKeys, key => values[key] ?? 0);
}

function validCage(cage, runtime, name, surface = true) {
  if (!cage || cage.version !== 2 || Object.hasOwn(cage, 'sourceCells')) throw Error(name + ': use a version 2 cage without saved surface-cell hints');
  const vector = value => Array.isArray(value) && value.length === 3 && value.every(Number.isFinite);
  if (!cage.vertices || !cage.segments || !Array.isArray(cage.sequences) ||
      !Object.values(cage.vertices).every(vector) ||
      !Object.values(cage.segments).every(segment => segment && vector(segment.ha) && vector(segment.hb)) ||
      !Object.values(cage.freeHandles || {}).every(handle => handle && vector(handle.in) && vector(handle.out))) {
    throw Error(name + ': invalid spline cage; controls and handles must be finite xyz vectors');
  }
  if (!Number.isFinite(cage.approximation?.angle) || cage.approximation.angle < 1 || cage.approximation.angle > 180) throw Error(name + ': invalid spline approximation angle');
  const validation = runtime.K.validateSpline(cage);
  // A native wire spline may be a draft containing unattached control points.
  // Suppress only the kernel's exact orphan diagnostics for real isolated IDs;
  // every other structural error and all surface-cage errors remain fatal.
  const incident = new Set(Object.values(cage.segments).flatMap(segment => [segment.a, segment.b]));
  const allowed = new Set(surface ? [] : Object.keys(cage.vertices).filter(id => !incident.has(id)).map(id => 'vertex ' + id + ' is orphaned'));
  const errors = validation.errors.filter(error => !allowed.has(error));
  if (errors.length || !validation.ok && !validation.errors.length) throw Error(name + ': invalid spline cage: ' + errors.join('; '));
  if (!Object.keys(cage.vertices).length) throw Error(name + ': the cage has no control points');
  if (surface && !Object.keys(cage.segments).length) throw Error(name + ': the cage has no segments');
}

function surfaceFingerprint(cage, runtime, name) {
  const mesh = runtime.K.buildSplineSurface(structuredClone(cage));
  const positions = mesh.positions ?? mesh.vertices, indices = mesh.indices;
  if (!positions?.length || positions.length % 3 || !indices?.length || indices.length % 3 ||
      !positions.every(Number.isFinite) || !indices.every(i => Number.isInteger(i) && i >= 0 && i < positions.length / 3)) {
    throw Error(name + ': native CPU surface build did not produce valid indexed geometry');
  }
  const bytes = a => new Uint8Array(a.buffer, a.byteOffset, a.byteLength);
  return {vertices: positions.length / 3, triangles: indices.length / 3,
    positionsSHA256: sha256(bytes(positions)), indicesSHA256: sha256(bytes(indices))};
}

function materialFromValues(values, runtime) {
  const get = key => values[runtime.materialKeys.indexOf(key)];
  return {color: runtime.hsl2rgb(get('h'), get('s') / 100, get('l') / 100), roughness: get('rough') / 100, metallic: get('metal') / 100};
}

function assertSupportedPlan(plan, runtime) {
  const {H, FM} = runtime;
  if (plan.meshes || plan.objects.some(o => o.p || o.ix)) unsupported('baked polygon meshes');
  const sceneSettings = plan.records.get(H.K.parameters)?.value;
  if (sceneSettings && (Object.keys(sceneSettings).some(key => !['version', 'frame', 'total', 'materials'].includes(key)) || sceneSettings.materials.length)) unsupported('scene animation tracks or author metadata');
  if (plan.importReport.ignoredExtensionRecords.length) unsupported('unknown extension records');
  if ((plan.records.get(H.K.assets)?.value || []).length || plan.appearance.faces.length || plan.appearance.uvs.length) unsupported('textures, polygon material masks or UVs');
  for (const o of plan.objects) {
    if (o.projection || o.light) unsupported('light or projection records');
    if (o.matrix && !FM.equal(FM.unpack(o.matrix), FM.I(), 0)) unsupported('nonidentity matrix on ' + o.name);
  }
}

function projectFromPlan(plan, runtime, filename) {
  assertSupportedPlan(plan, runtime);
  const {H, materialKeys} = runtime, records = plan.records;
  const get = (owner, field) => records.get(H.address(owner, field))?.value;
  const children = new Map();
  for (const object of plan.objects) {
    if (!children.has(object.parent)) children.set(object.parent, []);
    children.get(object.parent).push(object);
  }
  const roots = children.get(null) || [];
  if (roots.length !== 1 || roots[0].spline || roots[0].type !== 0) unsupported('expected one root Group');
  const root = roots[0], owners = children.get(root.hash) || [];
  if (!owners.length) unsupported('the root Group has no spline components');
  const used = new Set([root.hash]), materials = new Set(), components = [];
  if (get(root.hash, 'tags')?.length) unsupported('material tags on the root Group');
  for (const owner of owners) {
    const surface = owner.spline?.type === 'spline_patch';
    const sources = children.get(owner.hash) || [];
    let source;
    if (surface) {
      if (owner.type !== 1 || owner.spline.data || Object.keys(owner.spline.params).length) unsupported('expected an empty SplinePatch owner with default parameters');
      if (sources.length !== 1 || sources[0].type !== 0 || sources[0].spline?.type !== 'spline') unsupported('each Patch must have exactly one editable Spline child');
      source = sources[0];
      if (get(source.hash, 'tags')?.length) unsupported('material tags on a source cage');
    } else {
      if (owner.type !== 0 || owner.spline?.type !== 'spline' || sources.length) unsupported('wire components must be childless editable Splines');
      source = owner;
    }
    const cage = source.spline.data;
    if (Object.keys(source.spline.params).some(k => k !== 'angle approximation')) unsupported('nonstandard spline parameters');
    const angle = source.spline.params['angle approximation'] ?? 10;
    if (angle !== cage?.approximation?.angle) unsupported('cage and source approximation angles differ');
    validCage(cage, runtime, owner.name, surface);
    const tags = get(owner.hash, 'tags') || [];
    if (tags.length !== 1) unsupported('each component needs one whole-object material tag');
    const materialId = get(tags[0], 'material')?.[0], values = get(materialId, 'parameters');
    if (!values || values.length !== materialKeys.length || get(materialId, 'maps')) unsupported('material maps or older material schema');
    materials.add(materialId);
    const material = {name: get(materialId, 'name') || 'Material', ...materialFromValues(values, runtime)};
    // Opaque flat-color materials are the preview contract. Reject effects that
    // the CPU modeller cannot display instead of quietly dropping them.
    for (const key of ['emm', 'opac', 'bump', 'heightBump', 'translucency', 'sss']) if (values[materialKeys.indexOf(key)] !== 0) unsupported('material effect ' + key);
    components.push({id: owner.hash, name: owner.name, ...surface ? {} : {surface: false}, material, cage: structuredClone(cage), native: {
      ownerId: owner.hash, cageId: source.hash, cageName: source.name, tagId: tags[0], materialId,
      ownerFlags: owner.flags, cageFlags: source.flags,
      ownerPivot: Array.from(owner.pivot ?? runtime.FM.pack(runtime.FM.I())),
      cagePivot: Array.from(source.pivot ?? runtime.FM.pack(runtime.FM.I())),
      materialName: material.name, materialParameters: Array.from(values), materialSnapshot: structuredClone(materialFromValues(values, runtime)),
    }});
    used.add(owner.hash); used.add(source.hash);
  }
  if (used.size !== plan.objects.length) unsupported('extra owners outside the Group / Patch / Cage hierarchy');
  if (materials.size !== (records.get(H.K.materials)?.value || []).length) unsupported('unused materials');
  return {schema: SCHEMA, name: root.name || basename(filename, '.hash'), units: 'mm', components, references: [], native: {
    rootId: root.hash, rootFlags: root.flags, rootPivot: Array.from(root.pivot ?? runtime.FM.pack(runtime.FM.I())),
    units: plan.savedUnits ? Array.from(plan.savedUnits) : null,
    ...(plan.camera ? {camera: Array.from(plan.camera)} : {}),
    ...(records.has(H.K.parameters) ? {sceneSettings: structuredClone(records.get(H.K.parameters).value)} : {}),
  }};
}

/** Read the intentionally narrow, lossless Group -> Patch -> Cage interchange. */
export async function importProjectHash(path, {frameSource} = {}) {
  const runtime = await loadHashRuntime(frameSource), bytes = await readFile(path);
  const plan = await runtime.nativeDecodePlan(new Blob([bytes]));
  const project = projectFromPlan(plan, runtime, path);
  for (const component of project.components) if (component.surface !== false) surfaceFingerprint(component.cage, runtime, component.name);
  return project;
}

/** Write native authoring records, then decode and rebuild before publication. */
export async function exportProjectHash(project, outputPath, {frameSource} = {}) {
  if (project?.schema !== SCHEMA || project.units !== 'mm') throw Error('Expected a ' + SCHEMA + ' project in millimetres');
  checkName(project.name, 'project name');
  if (!Array.isArray(project.components) || !project.components.length) throw Error('The project has no components');
  const runtime = await loadHashRuntime(frameSource), {H, FM, shape} = runtime, {K, T} = H;
  const rootId = checkId(project.native?.rootId ?? stableId(project.name + '/root'), 'root');
  const rows = [], allIds = [rootId], materialIds = [], sourceRows = [], names = new Set(), identities = new Set([rootId]);
  const writtenMaterials = new Map(), materialUses = new Map();
  for (const component of project.components) {
    const id = component.native?.materialId;
    if (id) materialUses.set(id, (materialUses.get(id) || 0) + 1);
  }
  const put = (id, type, value) => rows.push({id, type, value});
  const field = (owner, key, type, value) => put(H.address(owner, key), type, value);
  const object = (id, name, type, parent, {flags = 3, pivot} = {}) => {
    if (!Number.isInteger(flags) || flags < 0 || flags > 7) throw Error('Invalid native owner flags');
    if (pivot !== undefined && (!Array.isArray(pivot) || pivot.length !== 12 || !pivot.every(Number.isFinite))) throw Error('Invalid native pivot');
    field(id, 'type', T.bytes, new Uint8Array([type]));
    field(id, 'name', T.text, name);
    field(id, 'flags', T.bytes, new Uint8Array([flags]));
    field(id, 'matrix', T.float64, FM.pack(FM.I()));
    field(id, 'pivot', T.float64, pivot ? Float64Array.from(pivot) : FM.pack(FM.I()));
    if (parent) field(id, 'parent', T.ids, [parent]);
  };
  put(K.version, T.uint32, new Uint32Array([1]));
  put(K.all, T.ids, allIds);
  const nativeUnits = project.native?.units;
  if (nativeUnits !== null) {
    if (nativeUnits !== undefined && (!Array.isArray(nativeUnits) || nativeUnits.length !== 2 || !nativeUnits.every(v => Number.isInteger(v) && v >= 0 && v <= 6))) throw Error('Invalid native display units');
    put(K.units, T.bytes, new Uint8Array(nativeUnits ?? [2, 2]));
  }
  if (project.native?.camera !== undefined) {
    const camera = project.native.camera;
    if (!Array.isArray(camera) || !runtime.validNativeCamera(camera)) throw Error('Invalid native saved camera');
    put(K.camera, T.float64, Float64Array.from(camera));
  }
  if (project.native?.sceneSettings !== undefined) put(K.parameters, T.value, structuredClone(project.native.sceneSettings));
  object(rootId, project.name, 0, null, {flags: project.native?.rootFlags, pivot: project.native?.rootPivot});
  for (const component of project.components) {
    const id = checkName(component.id, 'component id'), name = checkName(component.name, 'component name');
    if (names.has(id)) throw Error('Duplicate component id: ' + id); names.add(id);
    const surface = component.surface !== false;
    const ownerId = checkId(component.native?.ownerId ?? stableId(rootId + '/' + id + (surface ? '/patch' : '/wire')), 'owner');
    const cageId = surface ? checkId(component.native?.cageId && component.native.cageId !== ownerId ? component.native.cageId : stableId(rootId + '/' + id + '/cage'), 'Cage') : ownerId;
    const values = materialValues(component, runtime), materialName = checkName(component.material?.name ?? name, 'material name');
    let materialId = checkId(component.native?.materialId ?? stableId(rootId + '/' + id + '/material'), 'material');
    const prior = component.native?.materialParameters;
    const changedMaterial = prior && (values.some((value, i) => !Object.is(value, prior[i])) ||
      component.native.materialName !== undefined && materialName !== component.native.materialName);
    // Frame interns equal appearances on Open. Preserve that sharing until one
    // component is edited, then detach only its native material identity.
    if ((materialUses.get(materialId) || 0) > 1 && changedMaterial) {
      materialId = stableId(rootId + '/' + id + '/material-edit/' + materialName + '/' + sha256(new Uint8Array(values.buffer)));
    }
    const tagId = checkId(component.native?.tagId ?? stableId(rootId + '/' + id + '/tag'), 'tag');
    for (const value of [...surface ? [ownerId, cageId] : [ownerId], tagId]) {
      if (identities.has(value) || value === K.zero) throw Error('Conflicting native identity: ' + value); identities.add(value);
    }
    const priorMaterial = writtenMaterials.get(materialId);
    if (priorMaterial) {
      if (priorMaterial.name !== materialName || !values.every((value, i) => Object.is(value, priorMaterial.values[i]))) throw Error('Conflicting values for shared native material: ' + materialId);
    } else {
      if (identities.has(materialId) || materialId === K.zero) throw Error('Conflicting native material identity: ' + materialId);
      identities.add(materialId); writtenMaterials.set(materialId, {name: materialName, values}); materialIds.push(materialId);
      field(materialId, 'name', T.text, materialName);
      field(materialId, 'parameters', T.float64, values);
    }
    const cage = structuredClone(component.cage); validCage(cage, runtime, name, surface);
    const originalSurface = surface ? surfaceFingerprint(cage, runtime, name) : {vertices: 0, triangles: 0, positionsSHA256: null, indicesSHA256: null};
    const sourceShape = {type: 'spline', params: {'angle approximation': cage.approximation.angle}, data: cage};
    const encoded = shape.encodeShape(sourceShape), decoded = shape.decodeShape(encoded.slice());
    assert.deepEqual(shape.encodeShape(decoded), encoded, name + ': native spline byte roundtrip');
    if (surface) assert.deepEqual(surfaceFingerprint(decoded.data, runtime, name), originalSurface, name + ': native spline surface roundtrip');
    allIds.push(ownerId, ...surface ? [cageId] : []);
    object(ownerId, name, surface ? 1 : 0, rootId, {flags: component.native?.ownerFlags, pivot: component.native?.ownerPivot});
    field(ownerId, 'spline', T.bytes, surface ? shape.encodeShape({type: 'spline_patch', params: {}}) : encoded);
    field(ownerId, 'tags', T.ids, [tagId]);
    if (surface) {
      object(cageId, checkName(component.native?.cageName ?? name + ' Cage', 'cage name'), 0, ownerId, {flags: component.native?.cageFlags, pivot: component.native?.cagePivot});
      field(cageId, 'spline', T.bytes, encoded);
    }
    field(tagId, 'material', T.ids, [materialId]);
    sourceRows.push({id, name, surface, ownerId, cageId, materialId, tagId, cageBytesSHA256: sha256(encoded), ...originalSurface});
  }
  put(K.materials, T.ids, materialIds);
  if (new Set(rows.map(r => r.id)).size !== rows.length) throw Error('HASH record address collision');
  // Native compression is run sequentially to bound transient compressed data.
  const blobs = []; for (const row of rows) blobs.push((await H.pack(row)).blob);
  const file = new Blob(blobs), bytes = Buffer.from(await file.arrayBuffer());
  const plan = await runtime.nativeDecodePlan(file), reopened = projectFromPlan(plan, runtime, outputPath);
  assert.equal(reopened.components.length, sourceRows.length);
  for (let i = 0; i < sourceRows.length; i++) {
    const after = reopened.components[i], before = sourceRows[i];
    assert.equal(after.native.ownerId, before.ownerId); assert.equal(after.native.cageId, before.cageId);
    assert.equal(after.native.materialId, before.materialId); assert.equal(after.native.tagId, before.tagId);
    assert.equal(after.surface !== false, before.surface);
    const cageBytes = shape.encodeShape({type: 'spline', params: {'angle approximation': after.cage.approximation.angle}, data: after.cage});
    assert.equal(sha256(cageBytes), before.cageBytesSHA256, before.name + ': decoded cage bytes');
    if (before.surface) {
      const surface = surfaceFingerprint(after.cage, runtime, before.name);
      for (const key of ['vertices', 'triangles', 'positionsSHA256', 'indicesSHA256']) assert.equal(surface[key], before[key], before.name + ': decoded surface ' + key);
    }
  }
  const destination = resolve(outputPath), temporary = destination + '.partial-' + process.pid + '-' + webcrypto.randomUUID();
  await mkdir(dirname(destination), {recursive: true});
  try { await writeFile(temporary, bytes); await rename(temporary, destination); }
  finally { await rm(temporary, {force: true}); }
  return {path: destination, bytes: bytes.length, sha256: sha256(bytes), frameSourceSHA256: runtime.sourceSHA256,
    owners: allIds.length, components: sourceRows, materials: materialIds.length, recordCount: rows.length,
    validation: {nativeMetadata: true, nativeAppearance: true, nativeSplineBytes: true, cpuSurfaceRoundtrip: true,
      bakedGeometry: false, browserGPU: false}};
}
