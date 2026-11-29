import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {
  activate, validateRelations, helperGeometry, ROLES, MASK_RECORD_KEY,
  resolveMaterialSpec, refractiveIndexAt, evalDielectricInterface, spectrumBins,
  encodeMaskRecord, decodeMaskRecord, generatePresetMask, buildGoalDensity,
  summarizePowerLedger, evalTricubicSDF, applyMoldableProjection,
  matchOptimalTransport2D, sampleDensityPoints2D, extractSmoothSDFMesh,
  computeSignedDistanceFromOccupancy, buildOpticalBVH
} from '../plugin.js';

const manifest = JSON.parse(await readFile(new URL('../plugin.json', import.meta.url), 'utf8'));
const defaults = type => Object.fromEntries(
  Object.entries(manifest.objects.find(o => o.type === type).fields).map(([k, v]) => [k, Array.isArray(v) ? v[0] : v])
);
const makeNode = (type, hash, patch = {}) => ({nativeHash: hash, type, params: {...defaults(type), ...patch}, enabled: true, tags: [], pluginRecords: {}});

function mockHost() {
  const nodes = [makeNode('optics', 'a'), makeNode('optics', 'b')];
  const records = new Map();
  const h = {
    version: 1, mutations: 0,
    math: {I: () => { const m = new Float64Array(16); m[0] = m[5] = m[10] = m[15] = 1; return m; }, pack: m => Array.from(m)},
    document: {
      nodes,
      transaction(fn) { h.mutations++; fn(); },
      create(type, parent, name) { const n = makeNode(type, 'n' + nodes.length); n.parent = parent; n.name = name; nodes.push(n); return n; },
      select(hash) { h.selected = hash; },
      world() { const m = new Float64Array(16); m[0] = m[5] = m[10] = m[15] = 1; return m; },
      records(hash) { return records.get(hash) || {}; },
      setRecord(hash, key, type, value) {
        let r = records.get(hash); if (!r) records.set(hash, r = {});
        r[key] = {type, value: Array.from(value)};
      }
    },
    operations: {register(ops) { h.ops = new Map(ops.map(o => [o.id, o])); }},
    editor: {register(hooks) { h.hooks = hooks; }, async selectOwner(hash) { h.selected = hash; }},
    attributes: {register(fn) { h.attributesFor = fn; }},
    viewport: {async register(v) { h.viewportDescriptor = v; }},
    animation: {timeline: () => ({frame: 0, endFrame: 10}), async seek() {}},
    requestDraw() {}, requestAttributes() {}
  };
  return h;
}

test('manifest declares streamlined Optics roles, tags, binary mask record and intact 32px icon', async () => {
  assert.equal(manifest.name, 'Optics');
  assert.deepEqual(manifest.objects.map(o => o.type), ['optics', 'optics_source', 'optics_target', 'optics_screen']);
  assert.deepEqual(manifest.tags.map(t => t.kind), ['optics_material', 'optics_optimize_space', 'optics_avoid']);
  assert.equal(manifest.recordTypes[MASK_RECORD_KEY], 0);
  for (const tag of manifest.tags) assert.equal(tag.inherit, 'nearest');
  const svg = await readFile(new URL('../icon.svg', import.meta.url), 'utf8');
  assert.match(svg, /width="32" height="32" viewBox="0 0 32 32"/);
});

test('helper creation uses single native transaction and validates typed same-task links', async () => {
  const h = mockHost();
  await activate(h);
  const src = await h.ops.get('add-source').run('a', {});
  const tgt = await h.ops.get('add-target').run('a', {});
  const scr = await h.ops.get('add-screen').run('a', {});
  assert.equal(h.mutations, 3);
  assert.equal(src.parameters.Optics, 'a');
  assert.equal(tgt.parameters.Optics, 'a');
  assert.equal(scr.parameters.Optics, 'a');
  // Cross-task source link rejects
  const foreignSrc = await h.ops.get('add-source').run('b', {});
  const tgtNode = h.document.nodes.find(q => q.nativeHash === tgt.hash);
  assert.throws(() => validateRelations(h.document.nodes, tgtNode, {...tgtNode.params, Source: foreignSrc.hash}), {code: 'INVALID_ARGUMENT'});
  assert.deepEqual(validateRelations(h.document.nodes, tgtNode, {...tgtNode.params, Source: src.hash}), {});
  // Moving linked source across tasks rejects
  tgtNode.params.Source = src.hash;
  const srcNode = h.document.nodes.find(q => q.nativeHash === src.hash);
  assert.throws(() => validateRelations(h.document.nodes, srcNode, {...srcNode.params, Optics: 'b'}), {code: 'OPTICS_LINKED_PLANE'});
  for (const op of h.ops.values()) assert.equal(op.inputSchema.additionalProperties, false);
});

test('optical material dispersion, Snell refraction, Fresnel, AR coating and TIR laws are exact', () => {
  const bk7 = resolveMaterialSpec({Material: 'Glass N-BK7'});
  const sf11 = resolveMaterialSpec({Material: 'Glass N-SF11'});
  const nD_bk7 = refractiveIndexAt(bk7, 587.56);
  const nF_bk7 = refractiveIndexAt(bk7, 486.13);
  const nC_bk7 = refractiveIndexAt(bk7, 656.27);
  assert.ok(Math.abs(nD_bk7 - 1.5168) < 1e-3, `N-BK7 nd=${nD_bk7}`);
  assert.ok(nF_bk7 > nD_bk7 && nD_bk7 > nC_bk7, 'normal dispersion nF > nd > nC');
  assert.ok(refractiveIndexAt(sf11, 587.56) > 1.78, 'N-SF11 high index');

  // Normal incidence Fresnel R = ((n1-n2)/(n1+n2))^2
  const normalHit = evalDielectricInterface([0, 0, 1], [0, 0, -1], 1.0, 1.5, 0, 550);
  assert.equal(normalHit.tir, false);
  assert.ok(Math.abs(normalHit.reflectance - 0.04) < 1e-12);
  assert.ok(Math.abs(normalHit.reflectance + normalHit.transmittance - 1) < 1e-12);

  // AR MgF2 lowers normal-incidence reflectance below uncoated Fresnel
  const arHit = evalDielectricInterface([0, 0, 1], [0, 0, -1], 1.0, 1.5168, 1, 550);
  assert.ok(arHit.reflectance < 0.018 && arHit.reflectance < normalHit.reflectance);

  // Snell law at 45 deg air -> glass (n=1.5)
  const s45 = Math.SQRT1_2;
  const snell = evalDielectricInterface([s45, 0, s45], [0, 0, -1], 1.0, 1.5);
  assert.ok(Math.abs(1.0 * s45 - 1.5 * snell.transmitted[0]) < 1e-12, 'Snell invariant');

  // Total Internal Reflection at 45 deg glass (1.5) -> air (1.0) since sin(45)=0.707 > 1/1.5=0.667
  const tir = evalDielectricInterface([s45, 0, s45], [0, 0, -1], 1.5, 1.0);
  assert.equal(tir.tir, true);
  assert.equal(tir.reflectance, 1);
  assert.equal(tir.transmittance, 0);
  assert.equal(tir.transmitted, null);
  assert.ok(Math.abs(tir.reflected[0] - s45) < 1e-12 && Math.abs(tir.reflected[2] + s45) < 1e-12);

  // Spectral bins sum to 1
  for (const mode of ['Monochromatic', 'RGB', 'White LED']) {
    const bins = spectrumBins({Spectrum: mode, Wavelength: 532});
    const sum = bins.reduce((a, b) => a + b.weight, 0);
    assert.ok(Math.abs(sum - 1) < 1e-12);
  }
});

test('custom Target mask binary record roundtrips and all Goal densities are valid', async () => {
  const preset = generatePresetMask('ece-lowbeam', 32);
  const enc = encodeMaskRecord(preset.width, preset.height, preset.pixels);
  const dec = decodeMaskRecord({type: 0, value: enc});
  assert.equal(dec.width, 32);
  assert.equal(dec.height, 32);
  assert.ok(dec.sum > 10);
  for (const goal of ['Uniform', 'Spot', 'Cutoff', 'Ring', 'Point-to-Point', 'Mask']) {
    const d = buildGoalDensity({Goal: goal, 'Cutoff level': 50, 'Spot radius': 25}, dec, 32);
    assert.equal(d.size, 32);
    assert.ok(d.data.some(v => v > 0.5));
  }
  // Verify cutoff leaves top strictly dark
  const cut = buildGoalDensity({Goal: 'Cutoff', 'Cutoff level': 50}, null, 32);
  let topSum = 0, botSum = 0;
  for (let y = 0; y < 32; y++) for (let x = 0; x < 32; x++) {
    if (y >= 16) topSum += cut.data[y * 32 + x]; else botSum += cut.data[y * 32 + x];
  }
  assert.equal(topSum, 0, 'Cutoff above horizon is strictly zero');
  assert.ok(botSum > 50, 'Cutoff below horizon is illuminated');

  // API set-mask & clear-mask roundtrip
  const h = mockHost(); await activate(h);
  const tgt = await h.ops.get('add-target').run('a', {});
  const res = await h.ops.get('set-mask').run(tgt.hash, {preset: 'cross', size: 24});
  assert.equal(res.width, 24);
  assert.equal(h.ops.get('inspect').run(tgt.hash).hasCustomMask, true);
  await h.ops.get('clear-mask').run(tgt.hash, {});
  assert.equal(h.ops.get('inspect').run(tgt.hash).hasCustomMask, false);
});

test('tricubic B-spline SDF analytical gradient matches central finite differences', () => {
  const n = 12;
  const grid = new Float32Array(n * n * n);
  for (let z = 0; z < n; z++) for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) {
    // Smooth asymmetric ellipsoid SDF
    grid[x + n * (y + n * z)] = Math.hypot((x - 5.5) * 0.9, (y - 5.8) * 1.15, (z - 5.2) * 1.05) - 3.1;
  }
  const eps = 1e-4;
  for (const [ux, uy, uz] of [[3.37, 6.14, 5.82], [7.41, 4.23, 6.67], [5.12, 7.89, 3.74]]) {
    const s = evalTricubicSDF(grid, n, n, n, ux, uy, uz);
    const fdX = (evalTricubicSDF(grid, n, n, n, ux + eps, uy, uz).val - evalTricubicSDF(grid, n, n, n, ux - eps, uy, uz).val) / (2 * eps);
    const fdY = (evalTricubicSDF(grid, n, n, n, ux, uy + eps, uz).val - evalTricubicSDF(grid, n, n, n, ux, uy - eps, uz).val) / (2 * eps);
    const fdZ = (evalTricubicSDF(grid, n, n, n, ux, uy, uz + eps).val - evalTricubicSDF(grid, n, n, n, ux, uy, uz - eps).val) / (2 * eps);
    assert.ok(Math.abs(s.gx - fdX) < 1e-4, `gx=${s.gx} fd=${fdX}`);
    assert.ok(Math.abs(s.gy - fdY) < 1e-4, `gy=${s.gy} fd=${fdY}`);
    assert.ok(Math.abs(s.gz - fdZ) < 1e-4, `gz=${s.gz} fd=${fdZ}`);
  }
});

test('Moldable projection eliminates internal cavities and undercuts along pull axis', () => {
  const nx = 10, ny = 10, nz = 16;
  const grid = new Float32Array(nx * ny * nz).fill(2);
  // Create two disconnected solid slabs separated by an internal air void along Z (non-moldable!)
  for (let z = 2; z <= 13; z++) for (let y = 2; y <= 7; y++) for (let x = 2; x <= 7; x++) {
    const id = x + nx * (y + ny * z);
    grid[id] = (z >= 6 && z <= 9) ? 1.5 : -2.0;
  }
  applyMoldableProjection(grid, nx, ny, nz, 'Moldable +Z');
  // Every (x, y) column must have at most ONE sign transition from positive -> negative -> positive (zero undercuts!)
  for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
    let intervals = 0, inside = false;
    for (let z = 0; z < nz; z++) {
      const s = grid[x + nx * (y + ny * z)] <= 0;
      if (s && !inside) intervals++;
      inside = s;
    }
    assert.ok(intervals <= 1, `Column (${x},${y}) has ${intervals} solid intervals after Moldable +Z`);
  }
});

test('2D Optimal Transport matcher creates exact bijection reducing transport cost', () => {
  const cut = buildGoalDensity({Goal: 'Cutoff', 'Cutoff level': 50}, null, 32);
  const N = 512;
  const targetPts = sampleDensityPoints2D(cut, N);
  const rayPts = new Float32Array(N * 2);
  for (let i = 0; i < N; i++) {
    rayPts[2 * i] = Math.sin(i * 12.9898) * 0.9;
    rayPts[2 * i + 1] = Math.cos(i * 78.233) * 0.9;
  }
  let naiveCost = 0;
  for (let i = 0; i < N; i++) naiveCost += (rayPts[2 * i] - targetPts[2 * i]) ** 2 + (rayPts[2 * i + 1] - targetPts[2 * i + 1]) ** 2;
  const perm = matchOptimalTransport2D(rayPts, targetPts, 0);
  const seen = new Set();
  let otCost = 0;
  for (let i = 0; i < N; i++) {
    seen.add(perm[i]);
    const ti = perm[i];
    otCost += (rayPts[2 * i] - targetPts[2 * ti]) ** 2 + (rayPts[2 * i + 1] - targetPts[2 * ti + 1]) ** 2;
  }
  assert.equal(seen.size, N, 'OT assignment is a strict bijection');
  assert.ok(otCost < naiveCost * 0.5, `OT cost ${otCost} << naive ${naiveCost}`);
});

test('smooth SDF mesh extraction produces watertight closed positive-volume manifold and valid BVH', () => {
  const n = 18;
  const occ = new Uint8Array(n * n * n);
  for (let z = 0; z < n; z++) for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) {
    if (Math.hypot(x - 8.5, y - 8.5, z - 8.5) <= 4.5) occ[x + n * (y + n * z)] = 1;
  }
  const sdf = computeSignedDistanceFromOccupancy(occ, n, n, n);
  const mesh = extractSmoothSDFMesh(sdf, n, n, n, [-18, -18, -18], 2.0, 1);
  assert.ok(mesh && mesh.triangleCount > 100 && mesh.volumeMm3 > 1000);
  // Check watertightness: every directed edge (a->b) has an exact opposite edge (b->a)
  const edges = new Map();
  for (let t = 0; t < mesh.triangleCount; t++) {
    const tri = [mesh.indices[3 * t], mesh.indices[3 * t + 1], mesh.indices[3 * t + 2]];
    for (let k = 0; k < 3; k++) {
      const a = tri[k], b = tri[(k + 1) % 3];
      const key = a < b ? `${a}:${b}` : `${b}:${a}`;
      edges.set(key, (edges.get(key) || 0) + (a < b ? 1 : -1));
    }
  }
  for (const [k, v] of edges) assert.equal(v, 0, `Non-manifold/open edge ${k}`);

  // Build BVH over extracted triangles
  const triData = new Float32Array(mesh.triangleCount * 24);
  for (let t = 0; t < mesh.triangleCount; t++) {
    const i0 = mesh.indices[3 * t], i1 = mesh.indices[3 * t + 1], i2 = mesh.indices[3 * t + 2];
    const x0 = mesh.vertices[3 * i0], y0 = mesh.vertices[3 * i0 + 1], z0 = mesh.vertices[3 * i0 + 2];
    const o = t * 24;
    triData[o] = x0; triData[o + 1] = y0; triData[o + 2] = z0;
    triData[o + 4] = mesh.vertices[3 * i1] - x0; triData[o + 5] = mesh.vertices[3 * i1 + 1] - y0; triData[o + 6] = mesh.vertices[3 * i1 + 2] - z0;
    triData[o + 8] = mesh.vertices[3 * i2] - x0; triData[o + 9] = mesh.vertices[3 * i2 + 1] - y0; triData[o + 10] = mesh.vertices[3 * i2 + 2] - z0;
  }
  const bvh = buildOpticalBVH(triData, mesh.triangleCount);
  assert.ok(bvh.nodeCount >= 1 && bvh.triCount === mesh.triangleCount);
});

test('power ledger balances exact conservation and exposes residuals', () => {
  const ok = summarizePowerLedger(
    [{hash: 'a'.repeat(32), emittedWatts: 2.0}],
    [{sourceHash: 'a'.repeat(32), usefulWatts: 1.4, unwantedWatts: 0.1, absorbedWatts: 0.2, escapedWatts: 0.25, unresolvedWatts: 0.05}]
  );
  assert.equal(ok.balanced, true);
  assert.ok(Math.abs(ok.totals.efficiency - 0.7) < 1e-12);
  const bad = summarizePowerLedger(
    [{hash: 'a'.repeat(32), emittedWatts: 2.0}],
    [{sourceHash: 'a'.repeat(32), usefulWatts: 1.0, unwantedWatts: 0, absorbedWatts: 0, escapedWatts: 0, unresolvedWatts: 0}]
  );
  assert.equal(bad.balanced, false);
  assert.ok(Math.abs(bad.totals.residualWatts - 1.0) < 1e-12);
});
