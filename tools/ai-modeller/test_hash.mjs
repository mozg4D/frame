import assert from 'node:assert/strict';
import {mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {after, test} from 'node:test';
import {exportProjectHash, importProjectHash, loadHashRuntime} from './hash.mjs';

const directory = await mkdtemp(join(tmpdir(), 'frame-ai-hash-'));
after(() => rm(directory, {recursive: true, force: true}));
const runtime = await loadHashRuntime(), {K, H, FM} = runtime;

function fixture() {
  const sole = K.primitive('cube', {'size x': 83, 'size y': 8, 'size z': 241});
  const upper = K.createSplineData({angle: 12});
  const points = [[-40, 8, 0], [40, 8, 0], [35, 54, 91], [-35, 54, 91]].map(p => K.addSplineVertex(upper, p));
  const q = K.addSplineSequence(upper, true);
  for (let i = 0; i < 4; i++) {
    const edge = K.addSplineSegment(upper, q, points[i], points[(i + 1) % 4]);
    upper.segments[edge].soft = true;
  }
  const edge = upper.segments[upper.sequences[0].segments[0]];
  edge.ha = [18, 19, -0]; edge.hb = [-18, 19, 1e-14];
  const heel = K.primitive('cylinder', {diameter: 29, height: 73, 'angle approximation': 18});
  return {schema: 'frame-ai-cage/1', name: 'Shoe native HASH test', units: 'mm', references: [], components: [
    {id: 'sole', name: 'Sole', material: {name: 'Sole mauve', color: [.31, .19, .26], roughness: .48, metallic: 0}, cage: sole},
    {id: 'upper', name: 'Upper', material: {name: 'Upper satin', color: [.46, .285, .385], roughness: .34, metallic: .07}, cage: upper},
    {id: 'heel', name: 'Heel', material: {name: 'Heel rubber', color: [.105, .078, .074], roughness: .76, metallic: 0}, cage: heel},
  ]};
}

async function decode(path) {
  const file = new Blob([await readFile(path)]);
  return runtime.nativeDecodePlan(file);
}

async function variant(source, name, mutate) {
  const file = new Blob([await readFile(source)]), reader = H.reader(file), index = await reader.index();
  const records = new Map();
  for (const [id, record] of index) records.set(id, {id, type: record.type, value: await reader.read(record)});
  mutate(records);
  const blobs = []; for (const record of records.values()) blobs.push((await H.pack(record)).blob);
  const path = join(directory, name + '.hash'); await writeFile(path, new Uint8Array(await new Blob(blobs).arrayBuffer()));
  return path;
}

test('native Group / Patch / Cage hierarchy, materials and authoring bytes roundtrip', async () => {
  const project = fixture(), before = structuredClone(project), path = join(directory, 'three-components.hash');
  const report = await exportProjectHash(project, path), plan = await decode(path);
  assert.deepEqual(project, before, 'Export must not mutate source controls or metadata');
  assert.equal(report.owners, 7); assert.equal(report.materials, 3);
  assert.equal(plan.meshes, 0); assert.equal(plan.objects.length, 7);
  assert.equal(plan.objects.filter(o => o.spline?.type === 'spline_patch').length, 3);
  assert.equal(plan.objects.filter(o => o.spline?.type === 'spline').length, 3);
  assert.equal(plan.appearance.faces.length, 0); assert.equal(plan.appearance.uvs.length, 0);
  assert.equal(plan.importReport.ignoredExtensionRecords.length, 0);
  assert.deepEqual(Array.from(plan.savedUnits), [2, 2]);
  for (const object of plan.objects) {
    assert(!object.p && !object.ix, 'No baked mesh records');
    assert.deepEqual(Array.from(object.matrix), Array.from(FM.pack(FM.I())));
    assert.deepEqual(Array.from(object.pivot), Array.from(FM.pack(FM.I())));
  }
  const reopened = await importProjectHash(path);
  assert.equal(reopened.name, project.name); assert.equal(reopened.components.length, 3);
  for (let i = 0; i < project.components.length; i++) {
    const old = project.components[i], fresh = reopened.components[i];
    assert.equal(fresh.name, old.name); assert.equal(fresh.material.name, old.material.name);
    for (let c = 0; c < 3; c++) assert(Math.abs(fresh.material.color[c] - old.material.color[c]) < 1e-14);
    assert(Math.abs(fresh.material.roughness - old.material.roughness) < 1e-14);
    assert(Math.abs(fresh.material.metallic - old.material.metallic) < 1e-14);
    const shape = data => ({type: 'spline', params: {'angle approximation': data.approximation.angle}, data});
    assert.deepEqual(runtime.shape.encodeShape(shape(old.cage)), runtime.shape.encodeShape(shape(fresh.cage)), 'Every control, handle, flag and approximation byte survives');
  }
  const copy = join(directory, 'roundtrip.hash'); await exportProjectHash(reopened, copy);
  assert.deepEqual(await readFile(copy), await readFile(path), 'Own import/export is byte-exact, including identity and material parameters');
});

test('editing one component color preserves other native materials and all source cages', async () => {
  const original = join(directory, 'material-before.hash'); await exportProjectHash(fixture(), original);
  const project = await importProjectHash(original), before = await decode(original), upper = project.components[1];
  upper.material.color = [.13, .52, .66]; upper.material.roughness = .27;
  const edited = join(directory, 'material-after.hash'); await exportProjectHash(project, edited);
  const after = await decode(edited), changed = H.address(upper.native.materialId, 'parameters');
  for (const [id, record] of before.records) {
    if (id === changed) continue;
    assert.deepEqual(after.records.get(id), record, 'Recolor must not alter unrelated records');
  }
  assert.notDeepEqual(after.records.get(changed).value, before.records.get(changed).value);
  const imported = await importProjectHash(edited);
  imported.components[1].material.color.forEach((v, i) => assert(Math.abs(v - upper.material.color[i]) < 1e-14));
  assert.equal(imported.components[1].material.roughness, .27);
});

test('native metadata rejects malformed hierarchy and truncation', async () => {
  const path = join(directory, 'valid-for-malformed.hash'), report = await exportProjectHash(fixture(), path);
  const parentId = H.address(report.components[0].cageId, 'parent');
  const missing = await variant(path, 'missing-parent', records => {
    records.get(parentId).value = ['f'.repeat(32)];
  });
  await assert.rejects(importProjectHash(missing), /Invalid HASH object metadata/);
  const cycle = await variant(path, 'cycle', records => {
    records.get(parentId).value = [report.components[0].cageId];
  });
  await assert.rejects(importProjectHash(cycle), /Invalid HASH hierarchy/);
  const truncated = join(directory, 'truncated.hash'); await writeFile(truncated, (await readFile(path)).subarray(0, -7));
  await assert.rejects(importProjectHash(truncated), /HASH/);
});

test('unsupported transforms and material effects reject without silent loss', async () => {
  const path = join(directory, 'valid-for-scope.hash'), report = await exportProjectHash(fixture(), path);
  const transformed = await variant(path, 'transformed', records => {
    records.get(H.address(report.components[0].ownerId, 'matrix')).value[9] = 12;
  });
  await assert.rejects(importProjectHash(transformed), /Unsupported HASH.*nonidentity matrix/);
  const transparent = await variant(path, 'transparent', records => {
    records.get(H.address(report.components[0].materialId, 'parameters')).value[runtime.materialKeys.indexOf('opac')] = 40;
  });
  await assert.rejects(importProjectHash(transparent), /Unsupported HASH.*material effect opac/);
});

test('invalid authoring is rejected before replacing the output file', async () => {
  const path = join(directory, 'preserved-output.hash'), marker = Buffer.from('keep prior output');
  await writeFile(path, marker);
  const duplicate = fixture(); duplicate.components[1].id = duplicate.components[0].id;
  await assert.rejects(exportProjectHash(duplicate, path), /Duplicate component id/);
  const hints = fixture(); hints.components[0].cage.sourceCells = [];
  await assert.rejects(exportProjectHash(hints, path), /without saved surface-cell hints/);
  const nonfinite = fixture(); Object.values(nonfinite.components[0].cage.vertices)[0][0] = NaN;
  await assert.rejects(exportProjectHash(nonfinite, path), /invalid spline cage|non-finite/i);
  assert.deepEqual(await readFile(path), marker);
});

async function nativeSavedCamera() {
  const html = await readFile(new URL('../../index.html', import.meta.url), 'utf8');
  const take = (a, b) => {
    const first = html.indexOf(a), last = html.indexOf(b, first + a.length);
    assert(first >= 0 && last > first); return html.slice(first, last);
  };
  const line = name => html.split('\n').find(row => row.includes('function ' + name + '('));
  const source = [take('    function rotatePoint(', '    function projectOrbitPoint('),
    line('inverseView'), line('defaultCamera'), take('    function nativeCamera(){', '    function validNativeCamera(')].join('\n');
  // Run the real save helper with inert view state, exactly as the native CPU
  // camera regression does. No browser, camera object or WebGPU substitute.
  return new Function(`
    let scene={center:[120,20,-90],scale:.01},viewIndex=2,mainActiveView=2,single=false,cameraRoll=0;
    const frameViewKind=i=>i;
    const defaultViewShadings=['solid-isoparms','isoparms','isoparms','isoparms'];
    const viewShadings=['solid-wire','isoparms','solid','isoparms'];
    const viewShadingNames=['solid','wireframe','solid-wire','isoparms','solid-isoparms','off','render','render-wire','render-isoparms'];
    ${source}
    const viewStates=[defaultCamera(0),defaultCamera(1),defaultCamera(2),defaultCamera(3)];
    viewStates[0][0]=-.9;viewStates[0][1]=.4;viewStates[0][3]=.17;viewStates[0][11]=2.8;
    viewStates[2][3]=.3;viewStates[2][4]=-.2;
    const captureCamera=()=>viewStates[viewIndex].slice();
    return nativeCamera();
  `)();
}

test('ordinary Frame Save camera, view state, pivots and timeline settings survive interchange', async () => {
  const path = join(directory, 'before-native-save.hash'), report = await exportProjectHash(fixture(), path);
  const camera = await nativeSavedCamera(); assert.equal(camera.length, 27); assert(runtime.validNativeCamera(camera));
  const original = await decode(path), rootId = original.objects.find(o => !o.parent).hash;
  const ownerId = report.components[0].ownerId, pivot = FM.pack(FM.translation([14, 8, 92]));
  const settings = {version: 1, frame: 17, total: 240, materials: []};
  const saved = await variant(path, 'native-save', records => {
    records.set(H.K.camera, {id: H.K.camera, type: H.T.float64, value: camera});
    records.set(H.K.parameters, {id: H.K.parameters, type: H.T.value, value: settings});
    records.delete(H.K.units); // saveHash omits ordinary millimetre display units.
    records.get(H.address(rootId, 'flags')).value[0] = 7; // Collapsed Objects Browser row.
    records.get(H.address(ownerId, 'flags')).value[0] = 7;
    records.get(H.address(ownerId, 'pivot')).value = pivot;
    for (const object of original.objects) records.delete(H.address(object.hash, 'matrix')); // Native identity elision.
  });
  const project = await importProjectHash(saved);
  assert.deepEqual(project.native.camera, Array.from(camera));
  assert.deepEqual(project.native.sceneSettings, settings); assert.equal(project.native.units, null);
  assert.deepEqual(project.components[0].native.ownerPivot, Array.from(pivot));
  const output = join(directory, 'after-native-save.hash'); await exportProjectHash(project, output);
  const after = await decode(output);
  assert.deepEqual(after.camera, camera); assert.deepEqual(after.records.get(H.K.parameters).value, settings);
  assert.equal(after.records.has(H.K.units), false);
  assert.equal(after.objects.find(o => o.hash === rootId).flags, 7);
  assert.equal(after.objects.find(o => o.hash === ownerId).flags, 7);
  assert.deepEqual(after.objects.find(o => o.hash === ownerId).pivot, pivot);
  for (const component of report.components) {
    assert.deepEqual(after.records.get(H.address(component.cageId, 'spline')).value,
      original.records.get(H.address(component.cageId, 'spline')).value, 'Editor view state cannot alter source cage bytes');
  }
  const invalid = await variant(saved, 'invalid-camera', records => {records.get(H.K.camera).value[11] = 0;});
  await assert.rejects(importProjectHash(invalid), /Invalid HASH camera/);
});

test('display units are preserved without rescaling authored millimetre coordinates', async () => {
  const project = fixture(); project.native = {units: [5, 3]};
  const path = join(directory, 'display-units.hash'); await exportProjectHash(project, path);
  const reopened = await importProjectHash(path);
  assert.equal(reopened.units, 'mm'); assert.deepEqual(reopened.native.units, [5, 3]);
  for (let i = 0; i < project.components.length; i++) assert.deepEqual(
    Object.values(reopened.components[i].cage.vertices), Object.values(project.components[i].cage.vertices));
});

test('explicit wire-only components preserve incomplete native cages alongside surfaces', async () => {
  const project = fixture(), cage = K.createSplineData({angle: 9});
  const a = K.addSplineVertex(cage, [0, 0, 0]), b = K.addSplineVertex(cage, [45, 37, 19]);
  K.addSplineSegment(cage, K.addSplineSequence(cage), a, b, [11, 17, 0], [-9, 0, -6]);
  project.components.push({id: 'construction', name: 'Construction curve', surface: false,
    material: {name: 'Construction blue', color: [.2, .5, .8], roughness: .6, metallic: 0}, cage});
  const path = join(directory, 'mixed-wire.hash'), report = await exportProjectHash(project, path), plan = await decode(path);
  assert.equal(report.owners, 8); assert.equal(report.materials, 4);
  const wireReport = report.components.at(-1), wire = plan.objects.find(o => o.hash === wireReport.ownerId);
  assert.equal(wire.type, 0); assert.equal(wire.spline.type, 'spline');
  assert.equal(wireReport.ownerId, wireReport.cageId); assert.equal(wireReport.surface, false);
  assert.equal(wireReport.triangles, 0); assert(!plan.objects.some(o => o.parent === wire.hash));
  const reopened = await importProjectHash(path); assert.equal(reopened.components.at(-1).surface, false);
  const output = join(directory, 'mixed-wire-roundtrip.hash'); await exportProjectHash(reopened, output);
  assert.deepEqual(await readFile(path), await readFile(output));
  const incompleteSurface = structuredClone(project); delete incompleteSurface.components.at(-1).surface;
  await assert.rejects(exportProjectHash(incompleteSurface, join(directory, 'accidental-open-surface.hash')));
  const finished = structuredClone(reopened); finished.components.at(-1).surface = true;
  finished.components.at(-1).cage = K.primitive('cube', {'size x': 20, 'size y': 20, 'size z': 20});
  const finishedPath = join(directory, 'finished-surface.hash'), finishedReport = await exportProjectHash(finished, finishedPath);
  assert.notEqual(finishedReport.components.at(-1).ownerId, finishedReport.components.at(-1).cageId);
  assert.equal((await importProjectHash(finishedPath)).components.at(-1).surface, undefined);
});

test('materials shared by native Frame remain shared until an individual component is recolored', async () => {
  const project = fixture(); project.components[2].material = structuredClone(project.components[1].material);
  project.components[2].material.name = 'Same appearance, another label';
  const path = join(directory, 'before-native-material-intern.hash'), report = await exportProjectHash(project, path);
  const retained = report.components[1], merged = report.components[2], before = await decode(path);
  const get = (id, field) => before.records.get(H.address(id, field))?.value;
  // Verify that the actual Frame equality rule interns this fixture, including
  // differently named materials. The scene Open handler applies this pool.
  const html = await readFile(new URL('../../index.html', import.meta.url), 'utf8');
  const start = html.indexOf('function frameMaterialPool(){'), end = html.indexOf('function frameMaterialUses(){', start);
  assert(start >= 0 && end > start);
  const maps = html.split('\n').find(line => line.startsWith('const frameMapFields=')); assert(maps);
  const pool = new Function('frameValueKey', 'frameMaterialKeys', 'frameMaterialDefaults',
    'const frameAssetURLs=new Map(),frameMaterialAssets=new Map(),frameTextureSources=new Map();\n' + maps + '\n' +
    html.slice(start, end) + ';return frameMaterialPool();')(H.values.key, runtime.materialKeys, runtime.materialDefaults);
  const material = component => ({uid: component.materialId, name: get(component.materialId, 'name'),
    ...Object.fromEntries(runtime.materialKeys.map((key, i) => [key, get(component.materialId, 'parameters')[i]]))});
  const a = material(retained), b = material(merged); assert.equal(pool.intern(a, []), pool.intern(b, []));
  const saved = await variant(path, 'native-shared-materials', records => {
    records.get(H.address(merged.tagId, 'material')).value = [retained.materialId];
    records.get(H.K.materials).value = records.get(H.K.materials).value.filter(id => id !== merged.materialId);
    records.delete(H.address(merged.materialId, 'name')); records.delete(H.address(merged.materialId, 'parameters'));
  });
  const imported = await importProjectHash(saved);
  assert.equal(imported.components[1].native.materialId, imported.components[2].native.materialId);
  const unedited = join(directory, 'shared-unedited.hash'), uneditedReport = await exportProjectHash(imported, unedited);
  assert.equal(uneditedReport.materials, 2);
  assert.equal(uneditedReport.components[1].materialId, uneditedReport.components[2].materialId);
  // Change the first user of the shared UID, exercising order-independent detach.
  imported.components[1].material.color = [.12, .57, .81];
  const edited = join(directory, 'shared-recolored.hash'), editedReport = await exportProjectHash(imported, edited);
  assert.equal(editedReport.materials, 3);
  assert.equal(editedReport.components[2].materialId, retained.materialId);
  assert.notEqual(editedReport.components[1].materialId, retained.materialId);
  const reopened = await importProjectHash(edited);
  reopened.components[1].material.color.forEach((value, i) => assert(Math.abs(value - imported.components[1].material.color[i]) < 1e-14));
  assert.deepEqual(reopened.components[2].material, (await importProjectHash(saved)).components[2].material);
});

test('explicit wire-only draft retains isolated native control points', async () => {
  const project = fixture(), cage = K.createSplineData({angle: 10});
  K.addSplineVertex(cage, [12.5, -0, 48]);
  K.addSplineVertex(cage, [-5, 23, 91]);
  project.components = [{...project.components[0], surface: false, cage}];
  const path = join(directory, 'draft-points.hash'), report = await exportProjectHash(project, path);
  assert.equal(report.owners, 2); assert.equal(report.components[0].triangles, 0);
  const reopened = await importProjectHash(path);
  assert.equal(reopened.components[0].surface, false);
  assert.deepEqual(reopened.components[0].cage, cage);
  const copy = join(directory, 'draft-points-copy.hash');
  await exportProjectHash(reopened, copy);
  assert.deepEqual(await readFile(copy), await readFile(path));
  delete project.components[0].surface;
  await assert.rejects(exportProjectHash(project, path), /vertex v1 is orphaned/);
});
