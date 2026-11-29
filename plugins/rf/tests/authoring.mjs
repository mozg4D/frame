import {test} from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {
  C0, MU0, EPS0, ETA0, MATERIALS, CELL_KIND,
  activate, parseBands, buildFrequencyPlan,
  validateRFParameters, validateTerminal, validateSection,
  rfDefaults, terminalDefaults, sectionDefaults,
  resolveMaterialProps, computeETDCoeffs, conductorSheetSigma, dielectricEffectiveSigma,
  computeManualDomain, computeAutoDomain, gridPointToWorldMm, worldMmToGrid,
  computeCPMLProfile, dftPortTimeSeries, extractPortSParams, evaluateLoadedRxPower,
  computeHuygensRadiatedPower, polarizationPower, extractOptimizedMesh, helperGeometry
} from '../plugin.js';

const manifest = JSON.parse(await readFile(new URL('../plugin.json', import.meta.url), 'utf8'));

function fixture() {
  let hooks, attributes, viewport, serial = 0, transactions = 0, selections = 0;
  const nodes = [], ops = new Map();
  const idMat = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
  const D = {
    nodes, frame: 0, pause: () => {},
    world: () => idMat,
    transaction: fn => { transactions++; fn(); },
    create: (type, parent, name) => {
      const p = nodes.find(n => n.nativeHash === parent);
      const defs = type === 'rf' ? rfDefaults : type === 'rf_terminal' ? terminalDefaults : type === 'rf_section' ? sectionDefaults : {};
      const n = {id: 'n' + (++serial), nativeHash: serial.toString(16).padStart(32, '0'), type, name: name || type, parent: p?.id || null, enabled: true, visible: true, params: {...defs}, tags: []};
      nodes.push(n); hooks?.created?.(n); return n;
    },
    select: () => { selections++; }
  };
  const context = {
    version: 1, document: D,
    hash: {values: {key: v => JSON.stringify(v)}},
    requestAttributes: () => {}, requestDraw: () => {},
    editor: {register: h => { hooks = h; }, selectOwner: async () => {}},
    attributes: {register: h => { attributes = h; }},
    operations: {register: items => items.forEach(o => ops.set(o.id, o))},
    viewport: {register: async v => { viewport = v; }, isVisible: () => true, cameraWGSL: ''},
    animation: {timeline: () => ({frame: 0, total: 60})},
    update: (hash, patch) => {
      const n = nodes.find(q => q.nativeHash === hash);
      hooks.parameters(n, patch);
      transactions++;
      Object.assign(n.params, patch);
      hooks.documentChanged();
    },
    scene: {capture: () => ({occurrences: []}), signature: () => 'sig'}
  };
  return {context, D, nodes, ops, get hooks() { return hooks; }, get attributes() { return attributes; }, get viewport() { return viewport; }, get transactions() { return transactions; }, get selections() { return selections; }};
}

test('manifest declares Thermal/Magneto 3D RF domain, explicit links, consolidated Material tag and native 32px icon', async () => {
  assert.equal(manifest.objects.length, 3);
  const rfObj = manifest.objects.find(o => o.type === 'rf');
  assert.equal(rfObj.fields['Auto size'], false);
  assert.equal(rfObj.fields['Voxel size'], 2);
  const termObj = manifest.objects.find(o => o.type === 'rf_terminal');
  assert.equal(termObj.fields.RF, '');
  const secObj = manifest.objects.find(o => o.type === 'rf_section');
  assert.equal(secObj.fields.RF, '');
  assert.equal(secObj.disable, false);
  assert.deepEqual(manifest.tags.map(t => t.kind), ['rf_material', 'rf_target', 'rf_avoid', 'rf_optimize_space']);
  const matTag = manifest.tags[0];
  assert.equal(matTag.inherit, 'nearest');
  assert.ok(matTag.fields.Material.includes('Copper') && matTag.fields.Material.includes('FR-4') && matTag.fields.Material.includes('Custom'));
  assert.deepEqual(matTag.fieldOptions.Permittivity.visibleWhen, {field: 'Material', equals: 'Custom'});
  assert.deepEqual(manifest.tags[1].fieldOptions['Linear angle'].visibleWhen, {field: 'Polarization', equals: 'Linear'});
  const icon = await readFile(new URL('../icon.svg', import.meta.url), 'utf8');
  assert.match(icon, /width="32" height="32" viewBox="0 0 32 32"/);
  assert.doesNotMatch(icon, /transform=/);
});

test('GHz bands parsing and multi-band frequency plan generation', () => {
  assert.deepEqual(parseBands('2.4–2.5, 5.15-5.85, .9'), [{lowGHz: 2.4, highGHz: 2.5}, {lowGHz: 5.15, highGHz: 5.85}, {lowGHz: 0.9, highGHz: 0.9}]);
  for (const text of ['', '0', '-1', '3–2', 'NaN', 'Infinity', '2e9', '2,,3', '2 GHz', '1-2-3', Array(33).fill('1').join(',')]) {
    assert.throws(() => parseBands(text), {code: 'INVALID_BANDS'});
  }
  const plan = buildFrequencyPlan([{params: {...terminalDefaults, Bands: '2.4–2.5, 5.15–5.85'}}]);
  assert.equal(plan.bands.length, 2);
  assert.ok(plan.sweepGHz.length >= 20);
  assert.ok(plan.sweepGap.some(Boolean), 'multi-band sweep marks inter-band gap');
  assert.ok(plan.ffGHz.length >= 4 && plan.volGHz.length >= 2);
});

test('material resolution and unconditionally stable ETD coefficients', () => {
  const cu = resolveMaterialProps({Material: 'Copper'});
  assert.equal(cu.kind, 'metal');
  const fr4 = resolveMaterialProps({Material: 'FR-4'});
  assert.equal(fr4.kind, 'dielectric');
  assert.equal(fr4.epsR, 4.4);
  const customD = resolveMaterialProps({Material: 'Custom', Permittivity: 6.2, 'Loss tangent': 0.01, Conductivity: 0.05});
  assert.equal(customD.kind, 'dielectric');
  const customM = resolveMaterialProps({Material: 'Custom', Permittivity: 1, 'Loss tangent': 0, Conductivity: 1e7});
  assert.equal(customM.kind, 'metal');
  assert.throws(() => resolveMaterialProps({Material: 'Custom', Permittivity: 0.5, 'Loss tangent': 0, Conductivity: 0}), {code: 'INVALID_MATERIAL'});

  const dt = 3.5e-12;
  const air = computeETDCoeffs(1.0, 0, dt, false);
  assert.equal(air.ca, 1);
  assert.ok(Math.abs(air.cb - dt / EPS0) < 1e-6 * (dt / EPS0));
  const pec = computeETDCoeffs(1.0, Infinity, dt, true);
  assert.deepEqual(pec, {ca: 0, cb: 0});
  const sigCu = conductorSheetSigma(cu, 2.45e9, 0.002);
  const cuC = computeETDCoeffs(1.0, sigCu, dt, false);
  assert.ok(cuC.ca >= 0 && cuC.ca < 1 && cuC.cb > 0 && Number.isFinite(cuC.cb));
  const sigFr4 = dielectricEffectiveSigma(fr4, 2.45e9);
  const fr4C = computeETDCoeffs(fr4.epsR, sigFr4, dt, false);
  assert.ok(fr4C.ca > 0.9 && fr4C.ca < 1.0 && fr4C.cb > 0);
});

test('CPML grading, 3D domain transforms and sheared-domain rejection', () => {
  const dt = 3.8e-12;
  const prof = computeCPMLProfile(8, 0.002, dt, 2.45e9);
  assert.equal(prof.len, 16);
  for (let i = 0; i < 16; i++) {
    assert.ok(prof.eB[i] > 0 && prof.eB[i] < 1 && prof.eC[i] <= 0 && prof.eInvK[i] > 0 && prof.eInvK[i] <= 1);
    assert.ok(prof.hB[i] > 0 && prof.hB[i] < 1 && prof.hC[i] <= 0 && prof.hInvK[i] > 0 && prof.hInvK[i] <= 1);
  }
  const id = [1,0,0,0, 0,1,0,0, 0,0,1,0, 10,-20,30,1];
  const dom = computeManualDomain(id, 4);
  assert.deepEqual(dom.cells, [25, 25, 25]);
  const pt = gridPointToWorldMm(dom, 12.5, 12.5, 12.5);
  assert.ok(Math.hypot(pt[0] - 10, pt[1] + 20, pt[2] - 30) < 1e-6);
  const back = worldMmToGrid(dom, pt);
  assert.ok(Math.hypot(back[0] - 12.5, back[1] - 12.5, back[2] - 12.5) < 1e-6);
  // Sheared frame must reject SHEARED_DOMAIN
  const sheared = [1,0.3,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
  assert.throws(() => computeManualDomain(sheared, 4), {code: 'SHEARED_DOMAIN'});
  const autoDom = computeAutoDomain({min: [-30, -5, -5], max: [30, 5, 5]}, 4, 122);
  assert.equal(autoDom.autoSize, true);
  assert.ok(autoDom.cells[0] > 15 && autoDom.count <= 262144);
});

test('exact half-step time-aligned port DFT, S-parameters, loaded RX power and polarization', () => {
  const f0 = 2.45e9, om = 2 * Math.PI * f0, dt = 3.5e-12, steps = 400;
  // Synthesize exact sinusoidal matched load V(t) = cos(om*t), I(t) = cos(om*t)/50 (V at n+1, I at n+0.5)
  const viMatched = new Float32Array(steps * 2);
  const viOpen = new Float32Array(steps * 2);
  const viShort = new Float32Array(steps * 2);
  for (let n = 0; n < steps; n++) {
    const v = Math.cos(om * (n + 1) * dt);
    const i = Math.cos(om * (n + 0.5) * dt) / 50;
    viMatched[2*n] = v; viMatched[2*n + 1] = i;
    viOpen[2*n] = v;    viOpen[2*n + 1] = 0;
    viShort[2*n] = 0;   viShort[2*n + 1] = i;
  }
  const ports = [{Z0: 50}];
  const dM = dftPortTimeSeries(viMatched, steps, 1, dt, [2.45]);
  const spM = extractPortSParams(ports, [{portIndex: 0, dft: dM}], [2.45]);
  assert.ok(Math.abs(spM.Z[0][0][0] - 50) < 0.05 && Math.abs(spM.Z[0][0][1]) < 0.05, `Z matched=${spM.Z[0][0]}`);
  assert.ok(spM.s11Db[0][0] < -50, `matched S11=${spM.s11Db[0][0]} dB`);

  const dO = dftPortTimeSeries(viOpen, steps, 1, dt, [2.45]);
  const spO = extractPortSParams(ports, [{portIndex: 0, dft: dO}], [2.45]);
  assert.ok(Math.abs(spO.S[0][0][0][0] - 1) < 1e-4, 'open circuit S11 = +1');

  const dS = dftPortTimeSeries(viShort, steps, 1, dt, [2.45]);
  const spS = extractPortSParams(ports, [{portIndex: 0, dft: dS}], [2.45]);
  assert.ok(Math.abs(spS.S[0][0][0][0] + 1) < 1e-4, 'short circuit S11 = -1');

  // Loaded RX power: matched 50 ohm vs mismatched 200 ohm (Gamma_L = 0.6 -> 1 - |G|^2 = 0.64)
  const pMatch = evaluateLoadedRxPower([2, 0], 50, true, 50, 0);
  const pMis = evaluateLoadedRxPower([2, 0], 50, false, 200, 0);
  assert.ok(Math.abs(pMatch - 2.0) < 1e-12);
  assert.ok(Math.abs(pMis / pMatch - 0.64) < 1e-12);

  // Polarization decomposition: pure RHCP -> RHCP=100%, LHCP=0%
  const rh = polarizationPower([1, 0], [0, -1], 'RHCP'); // E_rhcp = (1 + j*(-j))/sqrt2 = sqrt2
  const lh = polarizationPower([1, 0], [0, -1], 'LHCP'); // E_lhcp = (1 - j*(-j))/sqrt2 = 0
  assert.ok(Math.abs(rh.ratio - 1) < 1e-9 && Math.abs(lh.ratio) < 1e-9);

  // Huygens Poynting outward flux sign on +X face: Et1=Ey=1, Ht2=Hz=1/ETA0 -> S = 0.5 / ETA0 * area
  const pRad = computeHuygensRadiatedPower([{faceCode: 1, area: 0.01}], new Float32Array([1, 0, 0, 0, 0, 0, 1 / ETA0, 0]), 1);
  assert.ok(Math.abs(pRad[0] - 0.5 * 0.01 / ETA0) < 1e-12);
});

test('watertight Surface Nets mesh extraction produces closed positive-volume solid', () => {
  const dom = computeManualDomain([1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1], 10);
  const mask = new Uint8Array(dom.count);
  const [nx, ny] = dom.cells;
  for (let z = 3; z <= 6; z++) for (let y = 3; y <= 6; y++) for (let x = 3; x <= 6; x++) mask[x + nx * (y + ny * z)] = 1;
  const mesh = extractOptimizedMesh(dom, mask);
  assert.ok(mesh.vertexCount >= 50 && mesh.triangleCount >= 90);
  // Every undirected edge in a closed manifold mesh has exact incidence 2
  const edges = new Map();
  for (let i = 0; i < mesh.indices.length; i += 3) {
    const t = [mesh.indices[i], mesh.indices[i+1], mesh.indices[i+2]];
    for (let k = 0; k < 3; k++) {
      const a = t[k], b = t[(k+1)%3], key = a < b ? `${a}:${b}` : `${b}:${a}`;
      edges.set(key, (edges.get(key) || 0) + 1);
    }
  }
  assert.ok([...edges.values()].every(c => c === 2), 'Surface Nets mesh is strictly closed watertight');
});

test('helper geometry, explicit RF hash ownership and dynamic Attributes UX', async () => {
  const {box, section, terminal} = helperGeometry();
  assert.equal(box.lines.length, 72);
  assert.ok(terminal.lines.length > 72, 'Terminal includes +X polarity arrow');
  assert.ok(section.lines.length > 24, 'Section includes crosshair and +Z normal tick');

  const f = fixture();
  await activate(f.context);
  const call = (id, hash, args = {}) => f.ops.get(id).run(hash, args);
  const a = f.D.create('rf'), b = f.D.create('rf');
  const t = await call('add-terminal', a.nativeHash);
  const s = await call('add-section', a.nativeHash);
  const tNode = f.nodes.find(n => n.nativeHash === t.hash);
  assert.equal(tNode.params.RF, a.nativeHash);
  assert.equal(call('status', a.nativeHash).terminals[0], t.hash);
  assert.equal(call('status', a.nativeHash).sections[0], s.hash);

  // Moving Terminal into an unrelated Group preserves explicit RF ownership!
  const grp = f.D.create('group');
  tNode.parent = grp.id;
  f.hooks.documentChanged();
  assert.equal(call('status', t.hash).owner, a.nativeHash);
  assert.equal(call('status', t.hash).diagnostic, null);
  assert.equal(f.hooks.rowColor(tNode), '#7ab7cf');

  // Clearing explicit RF reference diagnoses UNASSIGNED_TERMINAL in red
  tNode.params.RF = '';
  f.hooks.documentChanged();
  assert.equal(call('status', t.hash).diagnostic, 'UNASSIGNED_TERMINAL');
  assert.equal(f.hooks.rowColor(tNode), '#ee554b');
  tNode.params.RF = a.nativeHash;
  f.hooks.documentChanged();

  // Dynamic Terminal Attributes hide RF link and conditionally show Power/Load fields
  let attrs = f.attributes(t.hash);
  assert.ok(attrs.hiddenFields.includes('RF') && attrs.hiddenFields.includes('Load resistance'));
  call('toggle-tx', t.hash);
  call('toggle-rx', t.hash);
  call('toggle-matching', t.hash);
  attrs = f.attributes(t.hash);
  assert.ok(attrs.hiddenFields.includes('Power') && !attrs.hiddenFields.includes('Load resistance'));
  assert.ok(f.attributes(a.nativeHash).actions.some(x => x.id === 'solve-frame'));
  assert.ok(f.attributes(a.nativeHash).actions.some(x => x.id === 'optimize'));
  assert.ok(f.attributes(a.nativeHash).actions.find(x => x.id === 'result-to-object').hidden === true);
  assert.equal(f.viewport.showHelper(a.nativeHash, {'Auto size': false}), true);
  assert.equal(f.viewport.showHelper(a.nativeHash, {'Auto size': true}), false);
  assert.ok([...f.ops.values()].every(op => op.inputSchema.additionalProperties === false));
});
