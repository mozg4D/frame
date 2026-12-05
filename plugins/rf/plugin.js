// RF: GPU 3D Yee FDTD electromagnetics with 8-cell CPML open boundaries,
// thin-sheet & SIBC lossy conductors, multi-port S-parameters, NTFF 3D far-field
// radiation patterns, live rotatable Section planes, frequency Curves and
// adjoint/reciprocity RF topology optimization with watertight mesh export.

export const C0 = 299792458.0;                  // m/s
export const MU0 = 4 * Math.PI * 1e-7;          // H/m
export const EPS0 = 1 / (MU0 * C0 * C0);        // F/m
export const ETA0 = MU0 * C0;                   // ohm
const MM_TO_M = 0.001, M_TO_MM = 1000;
const PML = 8;                                  // 8-cell CPML on all 6 faces
const MAX_INTERIOR_CELLS = 262144;              // 64^3 interior (80^3 total w/ PML)
const MAX_TOTAL_CELLS = 524288;
const MAX_VOL_DFT_BYTES = 32 * 1024 * 1024;
const MAX_ARCHIVE_BYTES = 64 * 1024 * 1024;
const BATCH_STEPS = 48;

const fail = (code, message) => Object.assign(new Error(message), {code});
const emptySchema = {type: 'object', properties: {}, additionalProperties: false};
const dot3 = (a, b) => a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
const cross3 = (a, b) => [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]];
const sub3 = (a, b) => [a[0]-b[0], a[1]-b[1], a[2]-b[2]];
const add3 = (a, b) => [a[0]+b[0], a[1]+b[1], a[2]+b[2]];
const scale3 = (a, s) => [a[0]*s, a[1]*s, a[2]*s];
const len3 = a => Math.hypot(a[0], a[1], a[2]);
const clamp = (x, lo, hi) => x < lo ? lo : x > hi ? hi : x;
const fmtNum = v => !Number.isFinite(v) ? '—' : (v !== 0 && (Math.abs(v) < 0.01 || Math.abs(v) >= 1e5)) ? v.toExponential(2) : String(Number(v.toPrecision(4)));

// Exact IEEE-754 float32 -> binary16 (uint16) encoder for RGBA16Float 3D textures.
const _f32 = new Float32Array(1), _u32 = new Uint32Array(_f32.buffer);
function f32ToF16(val) {
  _f32[0] = val;
  const x = _u32[0];
  const sign = (x >>> 16) & 0x8000;
  let exp = ((x >>> 23) & 0xff) - 112;
  let mant = x & 0x7fffff;
  if (exp <= 0) {
    if (exp < -10) return sign;
    mant = (mant | 0x800000) >>> (1 - exp);
    return sign | ((mant + 0x1000) >>> 13);
  }
  if (exp >= 31) return sign | 0x7bff;
  return sign | (exp << 10) | ((mant + 0x1000) >>> 13);
}

// ---------- Material Catalogue & Electromagnetic Constitutive Laws ----------

export const MATERIALS = Object.freeze({
  'Copper':         Object.freeze({kind: 'metal',      epsR: 1.0,  tanD: 0,      sigma: 5.8e7,  pec: false, color: [0.86, 0.50, 0.34]}),
  'PEC':            Object.freeze({kind: 'metal',      epsR: 1.0,  tanD: 0,      sigma: 1e30,   pec: true,  color: [0.78, 0.82, 0.88]}),
  'Aluminium':      Object.freeze({kind: 'metal',      epsR: 1.0,  tanD: 0,      sigma: 3.5e7,  pec: false, color: [0.74, 0.78, 0.84]}),
  'Silver':         Object.freeze({kind: 'metal',      epsR: 1.0,  tanD: 0,      sigma: 6.3e7,  pec: false, color: [0.85, 0.87, 0.90]}),
  'Gold':           Object.freeze({kind: 'metal',      epsR: 1.0,  tanD: 0,      sigma: 4.1e7,  pec: false, color: [0.88, 0.74, 0.34]}),
  'Steel':          Object.freeze({kind: 'metal',      epsR: 1.0,  tanD: 0,      sigma: 7.0e6,  pec: false, color: [0.54, 0.57, 0.62]}),
  'Lossy Carbon':   Object.freeze({kind: 'dielectric', epsR: 1.5,  tanD: 0,      sigma: 50.0,   pec: false, color: [0.22, 0.23, 0.25]}),
  'FR-4':           Object.freeze({kind: 'dielectric', epsR: 4.4,  tanD: 0.020,  sigma: 0,      pec: false, color: [0.24, 0.50, 0.32]}),
  'Rogers RO4350B': Object.freeze({kind: 'dielectric', epsR: 3.48, tanD: 0.0037, sigma: 0,      pec: false, color: [0.76, 0.72, 0.58]}),
  'PTFE':           Object.freeze({kind: 'dielectric', epsR: 2.1,  tanD: 0.0002, sigma: 0,      pec: false, color: [0.88, 0.90, 0.92]}),
  'Glass':          Object.freeze({kind: 'dielectric', epsR: 4.8,  tanD: 0.005,  sigma: 0,      pec: false, color: [0.58, 0.76, 0.84]}),
  'ABS':            Object.freeze({kind: 'dielectric', epsR: 2.7,  tanD: 0.008,  sigma: 0,      pec: false, color: [0.68, 0.66, 0.62]}),
  'PLA':            Object.freeze({kind: 'dielectric', epsR: 2.6,  tanD: 0.012,  sigma: 0,      pec: false, color: [0.70, 0.72, 0.64]}),
  'Alumina':        Object.freeze({kind: 'dielectric', epsR: 9.8,  tanD: 0.0003, sigma: 0,      pec: false, color: [0.86, 0.83, 0.78]}),
  'Silicon':        Object.freeze({kind: 'dielectric', epsR: 11.7, tanD: 0.005,  sigma: 0.01,   pec: false, color: [0.36, 0.40, 0.48]}),
  'Tissue (Human)': Object.freeze({kind: 'dielectric', epsR: 38.0, tanD: 0,      sigma: 1.4,    pec: false, color: [0.82, 0.58, 0.52]})
});

export const CELL_KIND = Object.freeze({
  AIR: 0,
  METAL: 1,
  DIELECTRIC: 2,
  OPT_SPACE: 3,
  TARGET: 4,
  AVOID: 5
});

const ROLE_LABELS = Object.freeze([
  'Air',
  'Conductor',
  'Dielectric',
  'Optimize Space',
  'Target',
  'Avoid'
]);

export const terminalDefaults = Object.freeze({
  RF: '',
  TX: true,
  RX: false,
  Bands: '2.400–2.500',
  Power: 1,
  Phase: 0,
  Matching: true,
  'Load resistance': 50,
  'Load reactance': 0,
  'Reference impedance': 50
});

export const sectionDefaults = Object.freeze({
  RF: '',
  Field: 'Auto'
});

export const rfDefaults = Object.freeze({
  'Auto size': false,
  'Voxel size': 2
});

export function resolveMaterialProps(tagParams) {
  if (!tagParams) return null;
  const name = tagParams.Material;
  if (name === 'Custom') {
    const epsR = Number(tagParams.Permittivity);
    const tanD = Number(tagParams['Loss tangent']);
    const sigma = Number(tagParams.Conductivity);
    if (!Number.isFinite(epsR) || epsR < 1) throw fail('INVALID_MATERIAL', 'Custom Permittivity must be >= 1.');
    if (!Number.isFinite(tanD) || tanD < 0) throw fail('INVALID_MATERIAL', 'Custom Loss tangent must be >= 0.');
    if (!Number.isFinite(sigma) || sigma < 0) throw fail('INVALID_MATERIAL', 'Custom Conductivity must be >= 0 S/m.');
    if ([epsR, tanD].some(v => !Number.isFinite(Math.fround(v))))
      throw fail('INVALID_MATERIAL', 'Custom dielectric material exceeds the Float32 solver range.');
    const isMetal = sigma >= 1e5;
    return {
      name: 'Custom', custom: true,
      kind: isMetal ? 'metal' : 'dielectric',
      epsR: isMetal ? 1.0 : epsR,
      tanD: isMetal ? 0 : tanD,
      sigma, pec: false,
      color: isMetal ? [0.76, 0.72, 0.62] : [0.46, 0.66, 0.74]
    };
  }
  const base = MATERIALS[name];
  if (!base) throw fail('INVALID_MATERIAL', `Unknown RF material: ${name}`);
  return {name, custom: false, ...base};
}

// Exact Exponential Time Differencing (ETD) Yee E-field update coefficients.
// Unconditionally stable for ALL conductivities 0 <= sigma <= Infinity:
//   E^{n+1} = Ca * E^n + Cb * (curlH - J_imp)
// For sigma -> 0:   Ca = 1, Cb = dt / eps
// For sigma -> Inf: Ca = 0, Cb = 0 (exact PEC)
// For finite SIBC conductor (Rs = sqrt(pi*f*mu0/sigma_metal), sigma_eq = 1/(Rs*cellPitch)):
//   steady-state E_tan = (curlH / sigma_eq) = Rs * J_s!
export function computeETDCoeffs(epsR, sigmaEff, dt, pec = false) {
  if (pec || !Number.isFinite(sigmaEff) || sigmaEff >= 1e20) return {ca: 0, cb: 0};
  const eps = Math.max(1.0, epsR) * EPS0;
  const sig = Math.max(0, sigmaEff);
  const x = (sig * dt) / eps;
  if (x < 1e-6) {
    // Second-order Taylor expansion avoids 0/0 cancellation
    const ca = 1 - x + 0.5 * x * x;
    const cb = (dt / eps) * (1 - 0.5 * x + (x * x) / 6);
    return {ca, cb};
  }
  if (x > 60) return {ca: 0, cb: 1 / sig};
  const ca = Math.exp(-x);
  const cb = (1 - ca) / sig;
  return {ca, cb};
}

// Equivalent surface impedance sheet conductivity sigma_eq = 1 / (Rs * pitch) for lossy conductors.
export function conductorSheetSigma(mat, fCenterHz, pitchM) {
  if (mat.pec || mat.sigma >= 1e20) return Infinity;
  const Rs = Math.sqrt((Math.PI * Math.max(1e6, fCenterHz) * MU0) / Math.max(1, mat.sigma));
  return 1 / Math.max(1e-12, Rs * Math.max(1e-6, pitchM));
}

// Effective dielectric bulk conductivity at center frequency: sigma_dc + 2*pi*f*eps0*epsR*tanD
export function dielectricEffectiveSigma(mat, fCenterHz) {
  return Math.max(0, mat.sigma) + 2 * Math.PI * Math.max(1e6, fCenterHz) * EPS0 * Math.max(1, mat.epsR) * Math.max(0, mat.tanD);
}

// ---------- Authoring Parsing & Validation ----------

export function parseBands(text) {
  if (typeof text !== 'string' || !text.trim() || text.length > 2048)
    throw fail('INVALID_BANDS', 'Enter one to 32 positive GHz bands.');
  const parts = text.split(',');
  if (parts.length > 32) throw fail('INVALID_BANDS', 'At most 32 bands are supported.');
  const number = '(?:\\d+(?:\\.\\d*)?|\\.\\d+)';
  const pattern = new RegExp('^\\s*(' + number + ')(?:\\s*[-–—]\\s*(' + number + '))?\\s*$');
  return parts.map(part => {
    const match = pattern.exec(part);
    if (!match) throw fail('INVALID_BANDS', 'Use GHz frequencies or ascending ranges separated by commas.');
    const low = Number(match[1]), high = Number(match[2] ?? match[1]);
    if (!(low > 0 && high >= low && Number.isFinite(high * 1e9)))
      throw fail('INVALID_BANDS', 'Bands must be positive, finite and ascending.');
    return {lowGHz: low, highGHz: high};
  });
}

export function validateRFParameters(params) {
  if (typeof params['Auto size'] !== 'boolean') throw fail('INVALID_ARGUMENT', 'Auto size must be boolean.');
  const vs = params['Voxel size'];
  if (!Number.isFinite(vs) || vs <= 0) throw fail('INVALID_ARGUMENT', 'Voxel size must be positive.');
  return params;
}

export function validateTerminal(params, nodes = null) {
  for (const key of Object.keys(params)) {
    if (!Object.hasOwn(terminalDefaults, key)) throw fail('INVALID_ARGUMENT', 'Unknown Terminal parameter.');
  }
  if (typeof params.RF !== 'string') throw fail('INVALID_ARGUMENT', 'RF reference must be a string.');
  if (nodes && params.RF && !nodes.some(q => q.nativeHash === params.RF && q.type === 'rf'))
    throw fail('INVALID_ARGUMENT', 'RF must reference an existing RF object.');
  for (const key of ['TX', 'RX', 'Matching']) {
    if (typeof params[key] !== 'boolean') throw fail('INVALID_ARGUMENT', 'Expected a boolean ' + key + '.');
  }
  for (const key of ['Power', 'Phase', 'Load resistance', 'Load reactance', 'Reference impedance']) {
    if (!Number.isFinite(params[key])) throw fail('INVALID_ARGUMENT', 'Expected a finite ' + key + '.');
  }
  if (params.Power < 0 || params['Load resistance'] <= 0 || params['Reference impedance'] <= 0)
    throw fail('INVALID_ARGUMENT', 'Power must be nonnegative and reference/load resistance positive.');
  parseBands(params.Bands);
  return params;
}

export function validateSection(params, nodes = null) {
  for (const key of Object.keys(params)) {
    if (!Object.hasOwn(sectionDefaults, key)) throw fail('INVALID_ARGUMENT', 'Unknown Section parameter.');
  }
  if (typeof params.RF !== 'string') throw fail('INVALID_ARGUMENT', 'RF reference must be a string.');
  if (nodes && params.RF && !nodes.some(q => q.nativeHash === params.RF && q.type === 'rf'))
    throw fail('INVALID_ARGUMENT', 'RF must reference an existing RF object.');
  if (!['Auto', '|E|', '|H|', '|S|', 'Re(E)'].includes(params.Field))
    throw fail('INVALID_ARGUMENT', 'Invalid Section Field choice.');
  return params;
}

// Build a unified sorted frequency plan across all participating terminals' bands.
// Returns { bands, fMinHz, fMaxHz, fCenterHz, sweepGHz, sweepBandIdx, ffGHz, volGHz, optGHz }.
export function buildFrequencyPlan(terminals, maxVolFreqs = 5) {
  const rawBands = [];
  for (const t of terminals) {
    if (!t.params.TX && !t.params.RX) continue;
    for (const b of parseBands(t.params.Bands)) rawBands.push({...b});
  }
  if (!rawBands.length) throw fail('NO_ACTIVE_TERMINALS', 'Enable TX or RX on at least one Terminal.');
  rawBands.sort((a, b) => a.lowGHz - b.lowGHz || a.highGHz - b.highGHz);
  // Merge overlapping/adjacent bands
  const bands = [];
  for (const b of rawBands) {
    const prev = bands.at(-1);
    if (prev && b.lowGHz <= prev.highGHz + 1e-6) prev.highGHz = Math.max(prev.highGHz, b.highGHz);
    else bands.push({...b});
  }
  const fMinGHz = bands[0].lowGHz;
  const fMaxGHz = bands.at(-1).highGHz;
  const fMinHz = fMinGHz * 1e9;
  const fMaxHz = fMaxGHz * 1e9;
  const fCenterHz = 0.5 * (fMinHz + fMaxHz);

  // High-resolution port S-parameter sweep (up to 65 points distributed across bands)
  const sweepGHz = [];
  const sweepGap = [];
  const ptsPerBand = Math.max(9, Math.min(41, Math.floor(65 / bands.length)));
  for (let bi = 0; bi < bands.length; bi++) {
    const b = bands[bi];
    const span = b.highGHz - b.lowGHz;
    if (span < 1e-9) {
      // Singleton frequency: add +/- 10% context around it so S11 resonance curve is visible in Curves!
      const lo = b.lowGHz * 0.9, hi = b.lowGHz * 1.1;
      for (let i = 0; i < 21; i++) {
        sweepGHz.push(lo + (hi - lo) * (i / 20));
        sweepGap.push(bi > 0 && i === 0);
      }
    } else {
      for (let i = 0; i < ptsPerBand; i++) {
        sweepGHz.push(b.lowGHz + span * (i / (ptsPerBand - 1)));
        sweepGap.push(bi > 0 && i === 0);
      }
    }
  }

  // Far-field (Huygens NTFF) frequencies: up to 11 points spanning bands (always includes each band center & edges)
  const ffSet = [];
  const pushUnique = (arr, g) => {
    if (!arr.some(v => Math.abs(v - g) < 1e-6)) arr.push(g);
  };
  const ffPerBand = Math.max(3, Math.min(9, Math.floor(11 / bands.length)));
  for (const b of bands) {
    const span = b.highGHz - b.lowGHz;
    if (span < 1e-9) {
      pushUnique(ffSet, b.lowGHz);
    } else {
      for (let i = 0; i < ffPerBand; i++) pushUnique(ffSet, b.lowGHz + span * (i / (ffPerBand - 1)));
    }
  }
  ffSet.sort((a, b) => a - b);

  // Volume 3D DFT frequencies: subset of ffSet bounded by maxVolFreqs (always includes band centers)
  const volSet = [];
  for (const b of bands) pushUnique(volSet, 0.5 * (b.lowGHz + b.highGHz));
  if (volSet.length < maxVolFreqs) {
    for (const f of ffSet) {
      if (volSet.length >= maxVolFreqs) break;
      pushUnique(volSet, f);
    }
  }
  volSet.sort((a, b) => a - b);

  // Optimization target frequencies (up to 3 key points: band centers or center+edges)
  const optSet = [];
  for (const b of bands) {
    if (optSet.length < 3) pushUnique(optSet, 0.5 * (b.lowGHz + b.highGHz));
  }
  if (bands.length === 1 && bands[0].highGHz > bands[0].lowGHz + 1e-6) {
    pushUnique(optSet, bands[0].lowGHz + 0.15 * (bands[0].highGHz - bands[0].lowGHz));
    pushUnique(optSet, bands[0].highGHz - 0.15 * (bands[0].highGHz - bands[0].lowGHz));
  }
  optSet.sort((a, b) => a - b);

  return {
    bands, fMinHz, fMaxHz, fCenterHz,
    sweepGHz, sweepGap,
    ffGHz: ffSet,
    volGHz: volSet,
    optGHz: optSet,
    defaultFreqGHz: 0.5 * (bands[0].lowGHz + bands[0].highGHz)
  };
}

// ---------- Domain & Coordinate Transforms ----------

function isAffine(m) {
  return m && m.length === 16 && m.every(Number.isFinite) &&
    Math.abs(m[3]) < 1e-6 && Math.abs(m[7]) < 1e-6 && Math.abs(m[11]) < 1e-6 && Math.abs(m[15] - 1) < 1e-6;
}

export function computeManualDomain(worldMatrix, voxelSizeMm, maxCells = MAX_INTERIOR_CELLS) {
  const pitchM = voxelSizeMm * MM_TO_M;
  if (!(pitchM > 0) || !Number.isFinite(pitchM)) throw fail('INVALID_ARGUMENT', 'Voxel size must be positive.');
  if (!isAffine(worldMatrix)) throw fail('INVALID_ARGUMENT', 'RF frame must be affine.');
  const cols = [0, 4, 8].map(i => [worldMatrix[i], worldMatrix[i+1], worldMatrix[i+2]]);
  const scales = cols.map(len3);
  if (scales.some(s => !(s > 0) || !Number.isFinite(s))) throw fail('DEGENERATE_DOMAIN', 'RF box has zero or non-finite extent.');
  const basis = cols.map((c, i) => scale3(c, 1 / scales[i]));
  for (let a = 0; a < 3; a++) for (let b = a + 1; b < 3; b++)
    if (Math.abs(dot3(basis[a], basis[b])) > 1e-6) throw fail('SHEARED_DOMAIN', 'Sheared RF frames are unsupported.');
  let reflected = false;
  if (dot3(basis[0], cross3(basis[1], basis[2])) < 0) {
    basis[2] = scale3(basis[2], -1);
    reflected = true;
  }
  const lengthsM = scales.map(s => 100 * s * MM_TO_M);
  const cells = lengthsM.map(L => Math.max(4, Math.ceil(L / pitchM - 1e-9)));
  const count = cells[0] * cells[1] * cells[2];
  const totalCells = (cells[0] + 2 * PML) * (cells[1] + 2 * PML) * (cells[2] + 2 * PML);
  if (!Number.isSafeInteger(count) || count > maxCells || totalCells > MAX_TOTAL_CELLS)
    throw fail('GRID_CAPACITY', `Grid ${cells.join('×')} (${count.toLocaleString()} cells) exceeds ${maxCells.toLocaleString()} cell budget. Increase Voxel size.`);
  const spacingM = lengthsM.map((L, k) => L / cells[k]);
  const centerWorldM = [worldMatrix[12]*MM_TO_M, worldMatrix[13]*MM_TO_M, worldMatrix[14]*MM_TO_M];
  const originWorldM = [0, 1, 2].map(k => centerWorldM[k] - 0.5*(lengthsM[0]*basis[0][k] + lengthsM[1]*basis[1][k] + lengthsM[2]*basis[2][k]));
  return {
    autoSize: false, reflected, cells, count,
    paddedCells: [cells[0] + 2*PML, cells[1] + 2*PML, cells[2] + 2*PML],
    totalCells, pml: PML,
    spacingM, lengthsM, originWorldM, basis, voxelSizeMm, pitchM
  };
}

export function computeAutoDomain(worldBoundsMm, voxelSizeMm, lambdaCenterMm = 125, maxCells = MAX_INTERIOR_CELLS) {
  const pitchM = voxelSizeMm * MM_TO_M;
  if (!(pitchM > 0) || !Number.isFinite(pitchM)) throw fail('INVALID_ARGUMENT', 'Voxel size must be positive.');
  if (!worldBoundsMm) throw fail('NO_RF_GEOMETRY', 'Add RF geometry or Terminals inside the scene for Auto size.');
  const spanMm = [0, 1, 2].map(k => Math.max(voxelSizeMm, worldBoundsMm.max[k] - worldBoundsMm.min[k]));
  // Quarter-wavelength air buffer before CPML so reactive near-fields decay cleanly before Huygens/PML
  const idealPad = clamp(0.25 * lambdaCenterMm, 5 * voxelSizeMm, 20 * voxelSizeMm);
  const padScales = [1.0, 0.72, 0.50, 0.35, 0.22, 0.12];
  let chosen = null;
  for (const ps of padScales) {
    const pad = Math.max(3 * voxelSizeMm, ps * idealPad);
    const minMm = [worldBoundsMm.min[0] - pad, worldBoundsMm.min[1] - pad, worldBoundsMm.min[2] - pad];
    const maxMm = [worldBoundsMm.max[0] + pad, worldBoundsMm.max[1] + pad, worldBoundsMm.max[2] + pad];
    const extMm = [0, 1, 2].map(k => Math.max(4 * voxelSizeMm, maxMm[k] - minMm[k]));
    const cells = extMm.map(L => Math.max(6, Math.ceil(L / voxelSizeMm - 1e-9)));
    const count = cells[0] * cells[1] * cells[2];
    const totalCells = (cells[0] + 2 * PML) * (cells[1] + 2 * PML) * (cells[2] + 2 * PML);
    if (Number.isSafeInteger(count) && count <= maxCells && totalCells <= MAX_TOTAL_CELLS) {
      const spacingM = [pitchM, pitchM, pitchM];
      const lengthsM = cells.map(n => n * pitchM);
      const centerM = [0, 1, 2].map(k => 0.5 * (minMm[k] + maxMm[k]) * MM_TO_M);
      const originWorldM = [0, 1, 2].map(k => centerM[k] - 0.5 * lengthsM[k]);
      chosen = {
        autoSize: true, reflected: false, cells, count,
        paddedCells: [cells[0] + 2*PML, cells[1] + 2*PML, cells[2] + 2*PML],
        totalCells, pml: PML,
        spacingM, lengthsM, originWorldM,
        basis: [[1,0,0],[0,1,0],[0,0,1]], voxelSizeMm, pitchM
      };
      break;
    }
  }
  if (!chosen) {
    const cells = spanMm.map(L => Math.max(4, Math.ceil(L / voxelSizeMm - 1e-9)));
    throw fail('GRID_CAPACITY', `Auto-size grid ${cells.join('×')} exceeds ${maxCells.toLocaleString()} cell budget. Increase Voxel size.`);
  }
  return chosen;
}

function meshToGridMatrix(meshWorldMm, domain) {
  const [bx, by, bz] = domain.basis, [dx, dy, dz] = domain.spacingM, o = domain.originWorldM;
  const inv = [1 / dx, 1 / dy, 1 / dz], out = new Float32Array(16);
  for (let col = 0; col < 3; col++) {
    const v = [meshWorldMm[col*4]*MM_TO_M, meshWorldMm[col*4+1]*MM_TO_M, meshWorldMm[col*4+2]*MM_TO_M];
    out[col*4]   = dot3(v, bx) * inv[0];
    out[col*4+1] = dot3(v, by) * inv[1];
    out[col*4+2] = dot3(v, bz) * inv[2];
    out[col*4+3] = 0;
  }
  const t = [meshWorldMm[12]*MM_TO_M - o[0], meshWorldMm[13]*MM_TO_M - o[1], meshWorldMm[14]*MM_TO_M - o[2]];
  out[12] = dot3(t, bx) * inv[0];
  out[13] = dot3(t, by) * inv[1];
  out[14] = dot3(t, bz) * inv[2];
  out[15] = 1;
  return out;
}

export function gridPointToWorldMm(domain, gx, gy, gz) {
  const [bx, by, bz] = domain.basis, [dx, dy, dz] = domain.spacingM, o = domain.originWorldM;
  const px = gx * dx, py = gy * dy, pz = gz * dz;
  return [
    (o[0] + bx[0]*px + by[0]*py + bz[0]*pz) * M_TO_MM,
    (o[1] + bx[1]*px + by[1]*py + bz[1]*pz) * M_TO_MM,
    (o[2] + bx[2]*px + by[2]*py + bz[2]*pz) * M_TO_MM
  ];
}

export function worldMmToGrid(domain, worldMm) {
  const [bx, by, bz] = domain.basis, [dx, dy, dz] = domain.spacingM, o = domain.originWorldM;
  const d = [worldMm[0]*MM_TO_M - o[0], worldMm[1]*MM_TO_M - o[1], worldMm[2]*MM_TO_M - o[2]];
  return [dot3(d, bx) / dx, dot3(d, by) / dy, dot3(d, bz) / dz];
}

function worldVecToGrid(domain, v) {
  const [bx, by, bz] = domain.basis;
  return [dot3(v, bx), dot3(v, by), dot3(v, bz)];
}

function gridVecToWorld(domain, v) {
  const [bx, by, bz] = domain.basis;
  return [
    bx[0]*v[0] + by[0]*v[1] + bz[0]*v[2],
    bx[1]*v[0] + by[1]*v[1] + bz[1]*v[2],
    bx[2]*v[0] + by[2]*v[1] + bz[2]*v[2]
  ];
}

// ---------- GPU Triangle-Centric Voxelizer (Buffer + Paged Texture, Zero CPU Mirror) ----------

function voxelizerWGSL(storage) {
  const tex = storage === 'texture';
  const readHelpers = tex
    ? `fn scalar(t:texture_2d_array<u32>,i:u32)->u32{let d=textureDimensions(t);return textureLoad(t,vec2i(vec2u(i%d.x,(i/d.x)%d.y)),i32(i/(d.x*d.y)),0).x;}
       fn idx(i:u32)->u32{return scalar(indices,i);}
       fn val(i:u32)->f32{return bitcast<f32>(scalar(positions,i));}`
    : `fn idx(i:u32)->u32{return indices[i];}
       fn val(i:u32)->f32{return positions[i];}`;
  return `
struct VoxCfg { matrix: mat4x4f, dims: vec4u, range: vec4u, scale: vec4f };
@group(0) @binding(0) var<uniform> cfg: VoxCfg;
@group(0) @binding(1) var ${tex ? 'positions: texture_2d_array<u32>' : '<storage,read> positions: array<f32>'};
@group(0) @binding(2) var ${tex ? 'indices: texture_2d_array<u32>' : '<storage,read> indices: array<u32>'};
@group(0) @binding(3) var<storage,read_write> parity: array<atomic<u32>>;
@group(0) @binding(4) var<storage,read_write> volOut: array<f32>;
${readHelpers}
fn pt(i:u32)->vec3f { return (cfg.matrix * vec4f(val(3u*i), val(3u*i+1u), val(3u*i+2u), 1.0)).xyz; }
fn topLeft(a:vec2f, b:vec2f)->bool { return (b.y > a.y) || (b.y == a.y && b.x < a.x); }
fn edgeCross(a:vec2f, b:vec2f, p:vec2f)->f32 { return (b.x - a.x)*(p.y - a.y) - (b.y - a.y)*(p.x - a.x); }
fn hit2D(p0:vec2f, p1:vec2f, p2:vec2f, q:vec2f)->vec3f {
  var a = p0; var b = p1; var c = p2;
  var area = edgeCross(a, b, c);
  if (abs(area) < 1e-12) { return vec3f(-1.0); }
  var flipped = false;
  if (area < 0.0) { let tmp = b; b = c; c = tmp; area = -area; flipped = true; }
  let e0 = edgeCross(a, b, q); let e1 = edgeCross(b, c, q); let e2 = edgeCross(c, a, q);
  if (!(select(e0 > 0.0, e0 >= 0.0, topLeft(a, b)) && select(e1 > 0.0, e1 >= 0.0, topLeft(b, c)) && select(e2 > 0.0, e2 >= 0.0, topLeft(c, a)))) { return vec3f(-1.0); }
  let invA = 1.0 / area;
  return select(vec3f(e1*invA, e2*invA, e0*invA), vec3f(e1*invA, e0*invA, e2*invA), flipped);
}
fn satSep(axis:vec3f, a:vec3f, b:vec3f, c:vec3f, h:vec3f)->bool {
  let m = max(abs(axis.x), max(abs(axis.y), abs(axis.z)));
  if (m < 1e-12) { return false; }
  let n = axis / m; let p = vec3f(dot(a,n), dot(b,n), dot(c,n)); let r = dot(h, abs(n));
  return min(p.x, min(p.y, p.z)) > r || max(p.x, max(p.y, p.z)) < -r;
}
fn satTouches(a:vec3f, b:vec3f, c:vec3f, h:vec3f)->bool {
  let u = array<vec3f,3>(vec3f(1,0,0), vec3f(0,1,0), vec3f(0,0,1));
  let e = array<vec3f,3>(b-a, c-b, a-c);
  for (var k = 0u; k < 3u; k++) { if (satSep(u[k], a, b, c, h)) { return false; } }
  if (satSep(cross(e[0], e[1]), a, b, c, h)) { return false; }
  for (var i = 0u; i < 3u; i++) { for (var k = 0u; k < 3u; k++) { if (satSep(cross(e[i], u[k]), a, b, c, h)) { return false; } } }
  return true;
}
@compute @workgroup_size(64)
fn voxelize(@builtin(global_invocation_id) tid: vec3u) {
  let t = cfg.range.x + tid.x;
  if (t >= cfg.range.y) { return; }
  let ia = idx(3u*t); let ib = idx(3u*t+1u); let ic = idx(3u*t+2u);
  if (max(ia, max(ib, ic)) >= cfg.range.z) { return; }
  let a = pt(ia); let b = pt(ib); let c = pt(ic);
  let px = i32(cfg.dims.x); let py = i32(cfg.dims.y); let pz = i32(cfg.dims.z);
  let lo = min(a, min(b, c)); let hi = max(a, max(b, c));
  let x0 = max(0, i32(floor(lo.x - 0.5))); let x1 = min(px - 1, i32(ceil(hi.x - 0.5)));
  let y0 = max(0, i32(floor(lo.y - 0.5))); let y1 = min(py - 1, i32(ceil(hi.y - 0.5)));
  let z0 = max(0, i32(floor(lo.z - 0.5))); let z1 = min(pz - 1, i32(ceil(hi.z - 0.5)));
  if (x0 <= x1 && y0 <= y1) {
    for (var iy = y0; iy <= y1; iy++) {
      for (var ix = x0; ix <= x1; ix++) {
        let w = hit2D(a.xy, b.xy, c.xy, vec2f(f32(ix)+0.5, f32(iy)+0.5));
        if (w.x >= 0.0) {
          let iz = max(0, i32(ceil(w.x*a.z + w.y*b.z + w.z*c.z - 0.5)));
          if (iz < pz) { atomicXor(&parity[u32(ix) + cfg.dims.x*(u32(iy) + cfg.dims.y*u32(iz))], 1u); }
        }
      }
    }
  }
  if (y0 <= y1 && z0 <= z1) {
    for (var iz = z0; iz <= z1; iz++) {
      for (var iy = y0; iy <= y1; iy++) {
        let w = hit2D(a.yz, b.yz, c.yz, vec2f(f32(iy)+0.5, f32(iz)+0.5));
        if (w.x >= 0.0) {
          let ix = max(0, i32(ceil(w.x*a.x + w.y*b.x + w.z*c.x - 0.5)));
          if (ix < px) { atomicXor(&parity[u32(ix) + cfg.dims.x*(u32(iy) + cfg.dims.y*u32(iz))], 2u); }
        }
      }
    }
  }
  if (z0 <= z1 && x0 <= x1) {
    for (var ix = x0; ix <= x1; ix++) {
      for (var iz = z0; iz <= z1; iz++) {
        let w = hit2D(vec2f(a.z,a.x), vec2f(b.z,b.x), vec2f(c.z,c.x), vec2f(f32(iz)+0.5, f32(ix)+0.5));
        if (w.x >= 0.0) {
          let iy = max(0, i32(ceil(w.x*a.y + w.y*b.y + w.z*c.y - 0.5)));
          if (iy < py) { atomicXor(&parity[u32(ix) + cfg.dims.x*(u32(iy) + cfg.dims.y*u32(iz))], 4u); }
        }
      }
    }
  }
  if ((cfg.range.w & 1u) != 0u) {
    let sx0 = max(0, i32(floor(lo.x))); let sx1 = min(px - 1, i32(floor(hi.x)));
    let sy0 = max(0, i32(floor(lo.y))); let sy1 = min(py - 1, i32(floor(hi.y)));
    let sz0 = max(0, i32(floor(lo.z))); let sz1 = min(pz - 1, i32(floor(hi.z)));
    let span = (sx1 - sx0 + 1) * (sy1 - sy0 + 1) * (sz1 - sz0 + 1);
    if (sx0 <= sx1 && sy0 <= sy1 && sz0 <= sz1 && span <= 4096) {
      let h = vec3f(0.495);
      for (var iz = sz0; iz <= sz1; iz++) {
        for (var iy = sy0; iy <= sy1; iy++) {
          for (var ix = sx0; ix <= sx1; ix++) {
            let ctr = vec3f(f32(ix)+0.5, f32(iy)+0.5, f32(iz)+0.5);
            if (satTouches(a - ctr, b - ctr, c - ctr, h)) {
              atomicOr(&parity[u32(ix) + cfg.dims.x*(u32(iy) + cfg.dims.y*u32(iz))], 8u);
            }
          }
        }
      }
    }
  }
}
var<workgroup> vSum: array<f32, 64>;
@compute @workgroup_size(64)
fn signedVolume(@builtin(global_invocation_id) gid: vec3u, @builtin(local_invocation_index) lane: u32, @builtin(workgroup_id) wid: vec3u) {
  let t = cfg.range.x + gid.x;
  var vol = 0.0;
  if (t < cfg.range.y) {
    let ia = idx(3u*t); let ib = idx(3u*t+1u); let ic = idx(3u*t+2u);
    if (max(ia, max(ib, ic)) < cfg.range.z) {
      let a = pt(ia) * cfg.scale.xyz; let b = pt(ib) * cfg.scale.xyz; let c = pt(ic) * cfg.scale.xyz;
      vol = dot(a, cross(b, c)) / 6.0;
    }
  }
  vSum[lane] = vol; workgroupBarrier();
  for (var s = 32u; s > 0u; s /= 2u) { if (lane < s) { vSum[lane] += vSum[lane + s]; } workgroupBarrier(); }
  if (lane == 0u) { volOut[wid.x] = vSum[0]; }
}
`;
}

const SCAN_WGSL = `
struct ScanCfg { dims: vec4u };
@group(0) @binding(0) var<uniform> cfg: ScanCfg;
@group(0) @binding(1) var<storage,read_write> parity: array<u32>;
@group(0) @binding(2) var<storage,read_write> packed: array<atomic<u32>>;
@compute @workgroup_size(64)
fn scanZ(@builtin(global_invocation_id) tid: vec3u) {
  let col = tid.x; if (col >= cfg.dims.x * cfg.dims.y) { return; }
  let ix = col % cfg.dims.x; let iy = col / cfg.dims.x; var p = 0u;
  for (var iz = 0u; iz < cfg.dims.z; iz++) {
    let cell = ix + cfg.dims.x * (iy + cfg.dims.y * iz); let v = parity[cell]; p ^= (v & 1u); parity[cell] = (v & ~1u) | p;
  }
}
@compute @workgroup_size(64)
fn scanX(@builtin(global_invocation_id) tid: vec3u) {
  let col = tid.x; if (col >= cfg.dims.y * cfg.dims.z) { return; }
  let iy = col % cfg.dims.y; let iz = col / cfg.dims.y; var p = 0u;
  for (var ix = 0u; ix < cfg.dims.x; ix++) {
    let cell = ix + cfg.dims.x * (iy + cfg.dims.y * iz); let v = parity[cell]; p ^= ((v >> 1u) & 1u); parity[cell] = (v & ~2u) | (p << 1u);
  }
}
@compute @workgroup_size(64)
fn scanY(@builtin(global_invocation_id) tid: vec3u) {
  let col = tid.x; if (col >= cfg.dims.x * cfg.dims.z) { return; }
  let ix = col % cfg.dims.x; let iz = col / cfg.dims.x; var p = 0u;
  for (var iy = 0u; iy < cfg.dims.y; iy++) {
    let cell = ix + cfg.dims.x * (iy + cfg.dims.y * iz); let v = parity[cell]; p ^= ((v >> 2u) & 1u); parity[cell] = (v & ~4u) | (p << 2u);
  }
}
@compute @workgroup_size(64)
fn packBits(@builtin(global_invocation_id) tid: vec3u) {
  let cell = tid.x; if (cell >= cfg.dims.w) { return; }
  let v = parity[cell];
  let votes = (v & 1u) + ((v >> 1u) & 1u) + ((v >> 2u) & 1u);
  if (votes >= 2u || (v & 8u) != 0u) { atomicOr(&packed[cell >> 5u], 1u << (cell & 31u)); }
}
`;

async function getVoxelizerPipelines(device, cache) {
  if (cache.has(device)) return cache.get(device);
  const scanMod = device.createShaderModule({label: 'RF scan', code: SCAN_WGSL});
  const scanLayout = device.createBindGroupLayout({
    entries: [
      {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
      {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
      {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
    ]
  });
  const scanPL = device.createPipelineLayout({bindGroupLayouts: [scanLayout]});
  const mk = async storage => {
    const tex = storage === 'texture';
    const mod = device.createShaderModule({label: 'RF vox ' + storage, code: voxelizerWGSL(storage)});
    const layout = device.createBindGroupLayout({
      entries: [
        {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
        tex ? {binding: 1, visibility: GPUShaderStage.COMPUTE, texture: {sampleType: 'uint', viewDimension: '2d-array'}}
            : {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        tex ? {binding: 2, visibility: GPUShaderStage.COMPUTE, texture: {sampleType: 'uint', viewDimension: '2d-array'}}
            : {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
        {binding: 4, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
      ]
    });
    const pl = device.createPipelineLayout({bindGroupLayouts: [layout]});
    const [vox, vol] = await Promise.all([
      device.createComputePipelineAsync({layout: pl, compute: {module: mod, entryPoint: 'voxelize'}}),
      device.createComputePipelineAsync({layout: pl, compute: {module: mod, entryPoint: 'signedVolume'}})
    ]);
    return {layout, vox, vol};
  };
  const [buf, tex, scanZ, scanX, scanY, packBits] = await Promise.all([
    mk('buffer'), mk('texture'),
    device.createComputePipelineAsync({layout: scanPL, compute: {module: scanMod, entryPoint: 'scanZ'}}),
    device.createComputePipelineAsync({layout: scanPL, compute: {module: scanMod, entryPoint: 'scanX'}}),
    device.createComputePipelineAsync({layout: scanPL, compute: {module: scanMod, entryPoint: 'scanY'}}),
    device.createComputePipelineAsync({layout: scanPL, compute: {module: scanMod, entryPoint: 'packBits'}})
  ]);
  const entry = {buffer: buf, texture: tex, scanLayout, scanZ, scanX, scanY, packBits};
  cache.set(device, entry);
  return entry;
}

async function voxelizeOccurrenceGPU(device, mesh, domain, pipes, checkCurrent) {
  const [nx, ny, nz] = domain.cells, count = domain.count;
  const wordCount = Math.ceil(count / 32);
  const triCount = mesh.triangleCount | 0;
  const occ = new Uint32Array(wordCount);
  if (triCount <= 0) return {occupancy: occ, activeCount: 0, volumeM3: 0};

  const pSet = pipes[mesh.storage === 'texture' ? 'texture' : 'buffer'];
  const parityBuf = device.createBuffer({label: 'RF parity', size: count * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
  const packedBuf = device.createBuffer({label: 'RF packed', size: wordCount * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST});
  const readPacked = device.createBuffer({label: 'RF packed read', size: wordCount * 4, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
  const maxWG = Math.min(65535, Math.max(1, Math.ceil(triCount / 64)));
  const volBuf = device.createBuffer({label: 'RF vol', size: maxWG * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC});
  const readVol = device.createBuffer({label: 'RF vol read', size: maxWG * 4, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
  const cfgBuf = device.createBuffer({label: 'RF vox cfg', size: 112, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
  const scanCfgBuf = device.createBuffer({label: 'RF scan cfg', size: 16, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});

  try {
    const mat = meshToGridMatrix(mesh.worldMatrix, domain);
    const cfgData = new ArrayBuffer(112);
    new Float32Array(cfgData, 0, 16).set(mat);
    new Uint32Array(cfgData, 64, 4).set([nx, ny, nz, count]);
    new Float32Array(cfgData, 96, 4).set([domain.spacingM[0], domain.spacingM[1], domain.spacingM[2], 0]);
    device.queue.writeBuffer(scanCfgBuf, 0, new Uint32Array([nx, ny, nz, count]));

    const posRes = mesh.storage === 'texture' ? mesh.positions.createView({dimension: '2d-array'}) : {buffer: mesh.positions};
    const idxRes = mesh.storage === 'texture' ? mesh.indices.createView({dimension: '2d-array'}) : {buffer: mesh.indices};
    const voxBG = device.createBindGroup({
      layout: pSet.layout,
      entries: [
        {binding: 0, resource: {buffer: cfgBuf}},
        {binding: 1, resource: posRes},
        {binding: 2, resource: idxRes},
        {binding: 3, resource: {buffer: parityBuf}},
        {binding: 4, resource: {buffer: volBuf}}
      ]
    });
    const scanBG = device.createBindGroup({
      layout: pipes.scanLayout,
      entries: [
        {binding: 0, resource: {buffer: scanCfgBuf}},
        {binding: 1, resource: {buffer: parityBuf}},
        {binding: 2, resource: {buffer: packedBuf}}
      ]
    });

    const chunkTris = 65535 * 64;
    let totalVol = 0;
    for (let start = 0; start < triCount; start += chunkTris) {
      checkCurrent?.();
      const end = Math.min(triCount, start + chunkTris);
      const wg = Math.ceil((end - start) / 64);
      new Uint32Array(cfgData, 80, 4).set([start, end, mesh.vertexCount | 0, 1]);
      device.queue.writeBuffer(cfgBuf, 0, cfgData);
      const enc = device.createCommandEncoder();
      const pass = enc.beginComputePass();
      pass.setPipeline(pSet.vox); pass.setBindGroup(0, voxBG); pass.dispatchWorkgroups(wg);
      pass.setPipeline(pSet.vol); pass.setBindGroup(0, voxBG); pass.dispatchWorkgroups(wg);
      pass.end();
      enc.copyBufferToBuffer(volBuf, 0, readVol, 0, wg * 4);
      device.queue.submit([enc.finish()]);
      await readVol.mapAsync(GPUMapMode.READ, 0, wg * 4);
      const vv = new Float32Array(readVol.getMappedRange(0, wg * 4));
      for (let i = 0; i < wg; i++) totalVol += vv[i];
      readVol.unmap();
    }

    checkCurrent?.();
    const enc = device.createCommandEncoder();
    const pass = enc.beginComputePass();
    pass.setBindGroup(0, scanBG);
    pass.setPipeline(pipes.scanZ); pass.dispatchWorkgroups(Math.ceil((nx * ny) / 64));
    pass.setPipeline(pipes.scanX); pass.dispatchWorkgroups(Math.ceil((ny * nz) / 64));
    pass.setPipeline(pipes.scanY); pass.dispatchWorkgroups(Math.ceil((nx * nz) / 64));
    pass.setPipeline(pipes.packBits); pass.dispatchWorkgroups(Math.ceil(count / 64));
    pass.end();
    enc.copyBufferToBuffer(packedBuf, 0, readPacked, 0, wordCount * 4);
    device.queue.submit([enc.finish()]);
    await readPacked.mapAsync(GPUMapMode.READ, 0, wordCount * 4);
    occ.set(new Uint32Array(readPacked.getMappedRange(0, wordCount * 4)));
    readPacked.unmap();

    let activeCount = 0;
    for (let w = 0; w < wordCount; w++) {
      let x = occ[w];
      while (x) { x &= x - 1; activeCount++; }
    }
    return {occupancy: occ, activeCount, volumeM3: Math.abs(totalVol)};
  } finally {
    parityBuf.destroy(); packedBuf.destroy(); readPacked.destroy();
    volBuf.destroy(); readVol.destroy(); cfgBuf.destroy(); scanCfgBuf.destroy();
  }
}

// ---------- Exact CPML Profile (Roden & Gedney 2000) ----------

export function computeCPMLProfile(pmlCells, spacingM, dt, fCenterHz) {
  const m = 3.0, mAlpha = 1.0;
  const sigmaMax = (0.8 * (m + 1)) / (ETA0 * spacingM);
  const kappaMax = 7.0;
  const alphaMax = clamp(2 * Math.PI * Math.max(1e7, fCenterHz) * EPS0 * 0.25, 0.005, 0.25);
  // Table layout: 2 * pmlCells entries: [0..pml-1] low side, [pml..2*pml-1] high side
  const len = 2 * pmlCells;
  const eB = new Float32Array(len), eC = new Float32Array(len), eInvK = new Float32Array(len);
  const hB = new Float32Array(len), hC = new Float32Array(len), hInvK = new Float32Array(len);
  const fill = (outB, outC, outInvK, s, d) => {
    const u = clamp(d, 0, 1);
    const sig = sigmaMax * Math.pow(u, m);
    const kap = 1.0 + (kappaMax - 1.0) * Math.pow(u, m);
    const alp = alphaMax * Math.pow(1.0 - u, mAlpha);
    const b = Math.exp(-(sig / kap + alp) * (dt / EPS0));
    const denom = sig * kap + kap * kap * alp;
    const c = sig > 1e-12 && denom > 1e-30 ? (sig / denom) * (b - 1.0) : 0.0;
    outB[s] = b; outC[s] = c; outInvK[s] = 1.0 / kap;
  };
  for (let s = 0; s < pmlCells; s++) {
    // Low side E: i = 1..pmlCells -> slot s = i - 1; depth from interface i = pmlCells+1 is (pmlCells - s) / pmlCells
    const dE = (pmlCells - s) / pmlCells;
    fill(eB, eC, eInvK, s, dE);
    // High side E: i = N - 1 - pmlCells .. N - 2 -> slot pmlCells + s; depth is (s + 1) / pmlCells
    fill(eB, eC, eInvK, pmlCells + s, (s + 1) / pmlCells);
    // Low side H: i = 0..pmlCells-1 at i + 0.5; interface at pmlCells -> depth (pmlCells - 0.5 - s) / pmlCells
    fill(hB, hC, hInvK, s, (pmlCells - 0.5 - s) / pmlCells);
    // High side H: i = N - 1 - pmlCells .. N - 2 at i + 0.5 -> depth (s + 0.5) / pmlCells
    fill(hB, hC, hInvK, pmlCells + s, (s + 0.5) / pmlCells);
  }
  return {eB, eC, eInvK, hB, hC, hInvK, len};
}

// ---------- Yee Grid Assembly, Port Rasterization & Huygens Box ----------

export function buildYeeModel(domain, bodies, terminals, targets, avoids, optSpaces, freqPlan) {
  const [nx, ny, nz] = domain.cells, count = domain.count;
  const [Nx, Ny, Nz] = domain.paddedCells, Ntot = domain.totalCells;
  const [dx, dy, dz] = domain.spacingM;
  const pitchMin = Math.min(dx, dy, dz);
  const dt = 0.98 / (C0 * Math.sqrt(1/(dx*dx) + 1/(dy*dy) + 1/(dz*dz)));

  const cellKind = new Uint8Array(count);      // interior CELL_KIND
  const cellBodyIdx = new Int32Array(count).fill(-1);
  const cellOptIdx = new Int32Array(count).fill(-1);
  const cellTargetIdx = new Int32Array(count).fill(-1);
  const cellAvoidMask = new Uint8Array(count);

  const cellEpsR = new Float32Array(count).fill(1.0);
  const cellSigma = new Float32Array(count);
  const cellIsMetal = new Uint8Array(count);
  const cellIsPec = new Uint8Array(count);

  // Order: dielectrics first, metals overwrite dielectrics (so PCB copper traces win over FR-4 substrate!)
  const dielectrics = bodies.filter(b => b.material.kind === 'dielectric');
  const metals = bodies.filter(b => b.material.kind === 'metal');
  const ordered = [...dielectrics, ...metals];

  let metalCount = 0, dielectricCount = 0, optCount = 0, targetCount = 0, avoidCount = 0;
  let maxEpsR = 1.0;

  for (let oi = 0; oi < ordered.length; oi++) {
    const b = ordered[oi];
    const bodyIndex = bodies.indexOf(b);
    const occ = b.occupancy;
    const isMetal = b.material.kind === 'metal';
    const isPec = !!b.material.pec;
    const sig = isMetal
      ? conductorSheetSigma(b.material, freqPlan.fCenterHz, pitchMin)
      : dielectricEffectiveSigma(b.material, freqPlan.fCenterHz);
    // Infinity is an intentional PEC/conductor limit; dielectric overflow is not.
    if (!isMetal && (!Number.isFinite(Math.fround(b.material.epsR)) || !Number.isFinite(Math.fround(sig))))
      throw fail('INVALID_MATERIAL', 'Dielectric material coefficients exceed the Float32 solver range.');
    if (!isMetal && b.material.epsR > maxEpsR) maxEpsR = b.material.epsR;
    for (let c = 0; c < count; c++) {
      if (!((occ[c >>> 5] >>> (c & 31)) & 1)) continue;
      cellBodyIdx[c] = bodyIndex;
      if (isMetal) {
        cellKind[c] = CELL_KIND.METAL;
        cellIsMetal[c] = 1;
        cellIsPec[c] = isPec ? 1 : 0;
        cellEpsR[c] = 1.0;
        cellSigma[c] = sig;
      } else {
        cellKind[c] = CELL_KIND.DIELECTRIC;
        cellIsMetal[c] = 0;
        cellIsPec[c] = 0;
        cellEpsR[c] = b.material.epsR;
        cellSigma[c] = sig;
      }
    }
  }

  for (let i = 0; i < optSpaces.length; i++) {
    const occ = optSpaces[i].occupancy;
    for (let c = 0; c < count; c++) {
      if ((occ[c >>> 5] >>> (c & 31)) & 1) {
        cellOptIdx[c] = i;
        if (cellKind[c] === CELL_KIND.AIR) cellKind[c] = CELL_KIND.OPT_SPACE;
      }
    }
  }
  for (let i = 0; i < targets.length; i++) {
    const occ = targets[i].occupancy;
    if (!occ) continue;
    for (let c = 0; c < count; c++) {
      if ((occ[c >>> 5] >>> (c & 31)) & 1) {
        cellTargetIdx[c] = i;
        if (cellKind[c] === CELL_KIND.AIR) cellKind[c] = CELL_KIND.TARGET;
      }
    }
  }
  for (let i = 0; i < avoids.length; i++) {
    const occ = avoids[i].occupancy;
    for (let c = 0; c < count; c++) {
      if ((occ[c >>> 5] >>> (c & 31)) & 1) {
        cellAvoidMask[c] = 1;
        cellOptIdx[c] = -1; // Never place optimized material inside Avoid!
        if (cellKind[c] === CELL_KIND.AIR) cellKind[c] = CELL_KIND.AVOID;
      }
    }
  }

  for (let c = 0; c < count; c++) {
    if (cellIsMetal[c]) metalCount++;
    else if (cellKind[c] === CELL_KIND.DIELECTRIC) dielectricCount++;
    if (cellOptIdx[c] >= 0 && !cellIsMetal[c]) optCount++;
    if (cellTargetIdx[c] >= 0) targetCount++;
    if (cellAvoidMask[c]) avoidCount++;
  }

  // Rasterize Terminals onto Yee lumped port edges (local box [-1..1]^3 scaled by Terminal transform, +X polarity)
  const cellIdx = (x, y, z) => x + nx * (y + ny * z);
  const padIdx = (i, j, k) => i + Nx * (j + Ny * k);
  const portSpecs = [];
  const portForbiddenOpt = new Uint8Array(count);

  for (let ti = 0; ti < terminals.length; ti++) {
    const t = terminals[ti];
    if (!t.params.TX && !t.params.RX) continue;
    const wm = t.worldMatrix;
    const colX = [wm[0], wm[1], wm[2]];
    const colY = [wm[4], wm[5], wm[6]];
    const colZ = [wm[8], wm[9], wm[10]];
    const dirGrid = worldVecToGrid(domain, colX);
    const absD = dirGrid.map(Math.abs);
    let pAxis = 0;
    if (absD[1] > absD[pAxis]) pAxis = 1;
    if (absD[2] > absD[pAxis]) pAxis = 2;
    const pSign = dirGrid[pAxis] >= 0 ? 1 : -1;

    // Transform the 8 corners of [-1, 1]^3 mm into interior grid coordinates
    let lo = [Infinity, Infinity, Infinity], hi = [-Infinity, -Infinity, -Infinity];
    for (const sx of [-1, 1]) for (const sy of [-1, 1]) for (const sz of [-1, 1]) {
      const wp = [
        wm[12] + sx*colX[0] + sy*colY[0] + sz*colZ[0],
        wm[13] + sx*colX[1] + sy*colY[1] + sz*colZ[1],
        wm[14] + sx*colX[2] + sy*colY[2] + sz*colZ[2]
      ];
      const g = worldMmToGrid(domain, wp);
      for (let a = 0; a < 3; a++) { lo[a] = Math.min(lo[a], g[a]); hi[a] = Math.max(hi[a], g[a]); }
    }
    const centerG = worldMmToGrid(domain, [wm[12], wm[13], wm[14]]);
    // Verify terminal lies inside the interior domain
    if (centerG[0] < -0.5 || centerG[0] > nx + 0.5 || centerG[1] < -0.5 || centerG[1] > ny + 0.5 || centerG[2] < -0.5 || centerG[2] > nz + 0.5) {
      throw fail('TERMINAL_OUTSIDE_DOMAIN', `Terminal "${t.name}" lies outside the RF domain box.`);
    }

    // Determine interior cell span along pAxis (series Nl) and cross-section (Nw)
    const iMin = [0, 1, 2].map(a => clamp(Math.floor(lo[a] + 0.15), 1, domain.cells[a] - 2));
    const iMax = [0, 1, 2].map(a => clamp(Math.floor(hi[a] - 0.15), 1, domain.cells[a] - 2));
    for (let a = 0; a < 3; a++) {
      if (iMax[a] < iMin[a]) {
        const c = clamp(Math.floor(centerG[a]), 1, domain.cells[a] - 2);
        iMin[a] = iMax[a] = c;
      }
    }
    // Along transverse axes, Yee E-edges sit at cell corners; pick edges centered in the cross-section
    const Nl = iMax[pAxis] - iMin[pAxis] + 1;
    const uAxis = (pAxis + 1) % 3, vAxis = (pAxis + 2) % 3;
    const u0 = clamp(Math.round(lo[uAxis] + 0.35), 1, domain.cells[uAxis] - 2);
    const u1 = clamp(Math.round(hi[uAxis] - 0.35), u0, domain.cells[uAxis] - 2);
    const v0 = clamp(Math.round(lo[vAxis] + 0.35), 1, domain.cells[vAxis] - 2);
    const v1 = clamp(Math.round(hi[vAxis] - 0.35), v0, domain.cells[vAxis] - 2);

    const edges = [];
    let minusMetal = false, plusMetal = false;
    const dp = domain.spacingM[pAxis], du = domain.spacingM[uAxis], dv = domain.spacingM[vAxis];
    const Nw = (u1 - u0 + 1) * (v1 - v0 + 1);

    for (let ip = iMin[pAxis]; ip <= iMax[pAxis]; ip++) {
      for (let iu = u0; iu <= u1; iu++) {
        for (let iv = v0; iv <= v1; iv++) {
          const coord = [0, 0, 0];
          coord[pAxis] = ip; coord[uAxis] = iu; coord[vAxis] = iv;
          edges.push({
            ix: coord[0], iy: coord[1], iz: coord[2],
            pi: coord[0] + PML, pj: coord[1] + PML, pk: coord[2] + PML,
            axis: pAxis, sign: pSign
          });
          // Mark port gap cells & immediate cross-section cells as forbidden for optimization metal
          for (const duOff of [0, -1]) for (const dvOff of [0, -1]) {
            const cx = coord[0] + (uAxis === 0 ? duOff : vAxis === 0 ? dvOff : 0);
            const cy = coord[1] + (uAxis === 1 ? duOff : vAxis === 1 ? dvOff : 0);
            const cz = coord[2] + (uAxis === 2 ? duOff : vAxis === 2 ? dvOff : 0);
            if (cx >= 0 && cx < nx && cy >= 0 && cy < ny && cz >= 0 && cz < nz) {
              portForbiddenOpt[cellIdx(cx, cy, cz)] = 1;
            }
          }
        }
      }
    }

    // Check metal contact on both sides of the port along pAxis (for user diagnostics)
    const checkSide = pIdx => {
      if (pIdx < 0 || pIdx >= domain.cells[pAxis]) return false;
      for (let iu = Math.max(0, u0 - 1); iu <= Math.min(domain.cells[uAxis] - 1, u1); iu++) {
        for (let iv = Math.max(0, v0 - 1); iv <= Math.min(domain.cells[vAxis] - 1, v1); iv++) {
          const coord = [0, 0, 0];
          coord[pAxis] = pIdx; coord[uAxis] = iu; coord[vAxis] = iv;
          if (cellIsMetal[cellIdx(coord[0], coord[1], coord[2])]) return true;
        }
      }
      return false;
    };
    minusMetal = checkSide(iMin[pAxis] - 1);
    plusMetal = checkSide(iMax[pAxis] + 1);

    const Lgap = Nl * dp;
    const Across = Nw * du * dv;
    const Z0 = t.params['Reference impedance'];
    const sigmaPort = Lgap / (Z0 * Across);

    portSpecs.push({
      index: portSpecs.length,
      hash: t.hash, name: t.name, params: {...t.params},
      worldCenterMm: [wm[12], wm[13], wm[14]],
      pAxis, pSign, uAxis, vAxis,
      iMin, iMax, u0, u1, v0, v1,
      Nl, Nw, dp, du, dv, Lgap, Across, Z0, sigmaPort,
      edges,
      connected: minusMetal && plusMetal ? 'Connected' : (minusMetal || plusMetal) ? 'One side' : 'Open (air)',
      minusMetal, plusMetal
    });
  }

  for (let c = 0; c < count; c++) {
    if (portForbiddenOpt[c]) cellOptIdx[c] = -1;
  }

  // Build Huygens closed box (1 cell inside interior domain, enclosing all geometry & ports)
  const hx0 = PML + 1, hx1 = PML + Math.max(2, nx - 2);
  const hy0 = PML + 1, hy1 = PML + Math.max(2, ny - 2);
  const hz0 = PML + 1, hz1 = PML + Math.max(2, nz - 2);
  const huyFaces = []; // {i, j, k, faceCode (0:-X,1:+X,2:-Y,3:+Y,4:-Z,5:+Z), area, rx, ry, rz}
  // Center of radiation coordinates (middle of domain)
  const cGrid = [0.5 * nx, 0.5 * ny, 0.5 * nz];
  const pushFace = (i, j, k, faceCode, area, gx, gy, gz) => {
    huyFaces.push({
      i, j, k, faceCode, area,
      rx: (gx - cGrid[0]) * dx,
      ry: (gy - cGrid[1]) * dy,
      rz: (gz - cGrid[2]) * dz
    });
  };
  for (let k = hz0; k < hz1; k++) for (let j = hy0; j < hy1; j++) {
    pushFace(hx0, j, k, 0, dy * dz, hx0 - PML, j - PML + 0.5, k - PML + 0.5);
    pushFace(hx1, j, k, 1, dy * dz, hx1 - PML, j - PML + 0.5, k - PML + 0.5);
  }
  for (let k = hz0; k < hz1; k++) for (let i = hx0; i < hx1; i++) {
    pushFace(i, hy0, k, 2, dx * dz, i - PML + 0.5, hy0 - PML, k - PML + 0.5);
    pushFace(i, hy1, k, 3, dx * dz, i - PML + 0.5, hy1 - PML, k - PML + 0.5);
  }
  for (let j = hy0; j < hy1; j++) for (let i = hx0; i < hx1; i++) {
    pushFace(i, j, hz0, 4, dx * dy, i - PML + 0.5, j - PML + 0.5, hz0 - PML);
    pushFace(i, j, hz1, 5, dx * dy, i - PML + 0.5, j - PML + 0.5, hz1 - PML);
  }

  // Compute cells per guided wavelength diagnostic
  const lambdaMinM = C0 / (freqPlan.fMaxHz * Math.sqrt(maxEpsR));
  const cellsPerLambda = lambdaMinM / Math.max(dx, dy, dz);

  // Build Yee Ca/Cb edge coefficient arrays (vec4f per padded cell)
  const {Ca, Cb} = assembleYeeCoefficients(domain, dt, cellEpsR, cellSigma, cellIsMetal, cellIsPec, portSpecs, null, null, freqPlan.fCenterHz);

  // Build interior design cell index list for topology optimization
  const designCells = [];
  for (let c = 0; c < count; c++) {
    if (cellOptIdx[c] >= 0 && !cellIsMetal[c]) designCells.push(c);
  }

  return {
    domain, dt, freqPlan,
    bodies, terminals, targets, avoids, optSpaces, portSpecs,
    cellKind, cellBodyIdx, cellOptIdx, cellTargetIdx, cellAvoidMask, portForbiddenOpt,
    cellEpsR, cellSigma, cellIsMetal, cellIsPec,
    designCells,
    huyFaces, huyCenterGrid: cGrid,
    Ca, Cb,
    stats: {
      metalCount, dielectricCount, optCount: designCells.length, targetCount, avoidCount,
      solidCount: metalCount + dielectricCount,
      maxEpsR, cellsPerLambda,
      huyFaceCount: huyFaces.length
    }
  };
}

// Assemble Yee Ca and Cb vec4f arrays on the padded grid [Nx, Ny, Nz].
// Optional optRho / optMat overrides design cells during topology optimization!
export function assembleYeeCoefficients(domain, dt, cellEpsR, cellSigma, cellIsMetal, cellIsPec, portSpecs, optCells = null, optRho = null, fCenterHz = 2.45e9, optMat = null) {
  const [nx, ny, nz] = domain.cells;
  const [Nx, Ny, Nz] = domain.paddedCells, Ntot = domain.totalCells;
  const [dx, dy, dz] = domain.spacingM;
  const pitchMin = Math.min(dx, dy, dz);
  const Ca = new Float32Array(Ntot * 4);
  const Cb = new Float32Array(Ntot * 4);

  // Default free-space everywhere (including PML)
  const air = computeETDCoeffs(1.0, 0.0, dt, false);
  for (let id = 0; id < Ntot; id++) {
    Ca[4*id] = air.ca; Ca[4*id+1] = air.ca; Ca[4*id+2] = air.ca; Ca[4*id+3] = 0;
    Cb[4*id] = air.cb; Cb[4*id+1] = air.cb; Cb[4*id+2] = air.cb; Cb[4*id+3] = 0;
  }

  // Optional overlay of continuous or binary optimization densities onto temporary epsR/sigma arrays
  let epsArr = cellEpsR, sigArr = cellSigma, metArr = cellIsMetal, pecArr = cellIsPec;
  const needClone = (optCells && optRho && optMat) || (portSpecs && portSpecs.length > 0);
  if (needClone) {
    epsArr = cellEpsR.slice();
    sigArr = cellSigma.slice();
    metArr = cellIsMetal.slice();
    pecArr = cellIsPec.slice();
  }
  if (optCells && optRho && optMat) {
    const isMetal = optMat.kind === 'metal';
    const sigHi = isMetal ? (optMat.pec ? 2e5 : Math.min(2e5, conductorSheetSigma(optMat, fCenterHz, pitchMin))) : dielectricEffectiveSigma(optMat, fCenterHz);
    const sigLo = 0.05;
    for (let m = 0; m < optCells.length; m++) {
      const c = optCells[m], r = clamp(optRho[m], 0, 1);
      if (isMetal) {
        if (r >= 0.999 && optMat.pec) {
          metArr[c] = 1; pecArr[c] = 1; epsArr[c] = 1.0; sigArr[c] = Infinity;
        } else if (r >= 0.999) {
          metArr[c] = 1; pecArr[c] = 0; epsArr[c] = 1.0; sigArr[c] = conductorSheetSigma(optMat, fCenterHz, pitchMin);
        } else if (r <= 1e-4) {
          metArr[c] = 0; pecArr[c] = 0; epsArr[c] = 1.0; sigArr[c] = 0.0;
        } else {
          // Smooth log-conductivity continuation for gradient optimization
          metArr[c] = 0; pecArr[c] = 0; epsArr[c] = 1.0;
          sigArr[c] = sigLo * Math.pow(sigHi / sigLo, r) - sigLo;
        }
      } else {
        metArr[c] = 0; pecArr[c] = 0;
        epsArr[c] = 1.0 + (optMat.epsR - 1.0) * r;
        sigArr[c] = sigHi * r;
      }
    }
  }
  // Carve any overlapping metal cells strictly inside each Terminal's gap volume so voxel quantization
  // of closely spaced feed arms cannot leave parallel metal edges shorting the lumped port.
  if (portSpecs && portSpecs.length > 0) {
    for (const ps of portSpecs) {
      const uLo = Math.max(0, Math.min(ps.iMin[ps.uAxis], ps.u0 - 1));
      const uHi = Math.min(domain.cells[ps.uAxis] - 1, Math.max(ps.iMax[ps.uAxis], ps.u1));
      const vLo = Math.max(0, Math.min(ps.iMin[ps.vAxis], ps.v0 - 1));
      const vHi = Math.min(domain.cells[ps.vAxis] - 1, Math.max(ps.iMax[ps.vAxis], ps.v1));
      for (let ip = ps.iMin[ps.pAxis]; ip <= ps.iMax[ps.pAxis]; ip++) {
        for (let iu = uLo; iu <= uHi; iu++) {
          for (let iv = vLo; iv <= vHi; iv++) {
            const coord = [0, 0, 0];
            coord[ps.pAxis] = ip; coord[ps.uAxis] = iu; coord[ps.vAxis] = iv;
            const c = coord[0] + nx * (coord[1] + ny * coord[2]);
            if (metArr[c] || pecArr[c]) {
              metArr[c] = 0;
              pecArr[c] = 0;
              sigArr[c] = 0.0;
              epsArr[c] = 1.0;
            }
          }
        }
      }
    }
  }

  const cIdx = (x, y, z) => x + nx * (y + ny * z);
  const pIdx = (i, j, k) => i + Nx * (j + Ny * k);
  const sampleCell = (x, y, z) => {
    if (x < 0 || x >= nx || y < 0 || y >= ny || z < 0 || z >= nz) return null;
    const c = cIdx(x, y, z);
    return {epsR: epsArr[c], sigma: sigArr[c], metal: metArr[c] !== 0, pec: pecArr[c] !== 0};
  };

  // Edge-centered Yee material averaging:
  // Ex(ix, iy, iz) borders 4 cells: (ix, iy, iz), (ix, iy-1, iz), (ix, iy, iz-1), (ix, iy-1, iz-1)
  // Ey(ix, iy, iz) borders 4 cells: (ix, iy, iz), (ix-1, iy, iz), (ix, iy, iz-1), (ix-1, iy, iz-1)
  // Ez(ix, iy, iz) borders 4 cells: (ix, iy, iz), (ix-1, iy, iz), (ix, iy-1, iz), (ix-1, iy-1, iz)
  const setEdge = (pid, comp, cells4) => {
    let anyMetal = false, anyPec = false, maxMetalSig = 0;
    let sumEps = 0, sumSig = 0;
    for (let q = 0; q < 4; q++) {
      const s = cells4[q];
      if (!s) { sumEps += 1.0; continue; }
      if (s.metal) {
        anyMetal = true;
        if (s.pec) anyPec = true;
        else if (s.sigma > maxMetalSig) maxMetalSig = s.sigma;
      } else {
        sumEps += s.epsR;
        sumSig += s.sigma;
      }
    }
    let coeff;
    if (anyMetal) {
      coeff = computeETDCoeffs(1.0, anyPec ? Infinity : maxMetalSig, dt, anyPec);
    } else {
      coeff = computeETDCoeffs(sumEps * 0.25, sumSig * 0.25, dt, false);
    }
    Ca[4*pid + comp] = coeff.ca;
    Cb[4*pid + comp] = coeff.cb;
  };

  for (let iz = 0; iz <= nz; iz++) {
    for (let iy = 0; iy <= ny; iy++) {
      for (let ix = 0; ix <= nx; ix++) {
        const pid = pIdx(ix + PML, iy + PML, iz + PML);
        if (ix < nx) setEdge(pid, 0, [sampleCell(ix, iy, iz), sampleCell(ix, iy-1, iz), sampleCell(ix, iy, iz-1), sampleCell(ix, iy-1, iz-1)]);
        if (iy < ny) setEdge(pid, 1, [sampleCell(ix, iy, iz), sampleCell(ix-1, iy, iz), sampleCell(ix, iy, iz-1), sampleCell(ix-1, iy, iz-1)]);
        if (iz < nz) setEdge(pid, 2, [sampleCell(ix, iy, iz), sampleCell(ix-1, iy, iz), sampleCell(ix, iy-1, iz), sampleCell(ix-1, iy-1, iz)]);
      }
    }
  }

  // Override Terminal lumped port edges with exact passive port conductivity sigmaPort (and carve interior metal if Terminal spans inside a rod!)
  for (const ps of portSpecs) {
    for (const e of ps.edges) {
      const pid = pIdx(e.pi, e.pj, e.pk);
      // Preserve substrate permittivity if port bridges across a dielectric (e.g. microstrip!), otherwise air
      let epsAvg = 0;
      const uA = ps.uAxis, vA = ps.vAxis;
      for (const du of [0, -1]) for (const dv of [0, -1]) {
        const cx = e.ix + (uA === 0 ? du : vA === 0 ? dv : 0);
        const cy = e.iy + (uA === 1 ? du : vA === 1 ? dv : 0);
        const cz = e.iz + (uA === 2 ? du : vA === 2 ? dv : 0);
        const sc = sampleCell(cx, cy, cz);
        epsAvg += (sc && !sc.metal) ? sc.epsR : 1.0;
      }
      const coeff = computeETDCoeffs(epsAvg * 0.25, ps.sigmaPort, dt, false);
      Ca[4*pid + e.axis] = coeff.ca;
      Cb[4*pid + e.axis] = coeff.cb;
    }
    // If port spans >= 2 cells along pAxis, clear interior transverse metal edges strictly between end-caps so feed isn't shorted
    if (ps.Nl >= 2) {
      for (let ip = ps.iMin[ps.pAxis] + 1; ip <= ps.iMax[ps.pAxis]; ip++) {
        for (let iu = ps.u0; iu <= ps.u1; iu++) {
          for (let iv = ps.v0; iv <= ps.v1; iv++) {
            const coord = [0, 0, 0];
            coord[ps.pAxis] = ip; coord[ps.uAxis] = iu; coord[ps.vAxis] = iv;
            const pid = pIdx(coord[0] + PML, coord[1] + PML, coord[2] + PML);
            Ca[4*pid + ps.uAxis] = air.ca; Cb[4*pid + ps.uAxis] = air.cb;
            Ca[4*pid + ps.vAxis] = air.ca; Cb[4*pid + ps.vAxis] = air.cb;
          }
        }
      }
    }
  }

  return {Ca, Cb};
}

// ---------- GPU 3D Yee FDTD + CPML + Port + Huygens/Volume DFT + NTFF Shaders ----------

const FDTD_STEP_WGSL = `
struct GridCfg {
  dims: vec4u,       // (Nx, Ny, Nz, PML)
  invD: vec4f,       // (1/dx, 1/dy, 1/dz, dt/MU0)
  pmlOff: vec4u,     // (xSlabStride, ySlabStride, zSlabStride, totalCells)
  interior: vec4u    // (nx, ny, nz, numHuyFaces)
};

// Packed 1D CPML tables: each axis has 2*PML entries -> 6*PML entries total per (b, c, invK)
struct PmlTables {
  eB: array<vec4f, 16>,    // up to 2*PML=16 entries: .x=X, .y=Y, .z=Z
  eC: array<vec4f, 16>,
  eInvK: array<vec4f, 16>,
  hB: array<vec4f, 16>,
  hC: array<vec4f, 16>,
  hInvK: array<vec4f, 16>
};

@group(0) @binding(0) var<uniform> g: GridCfg;
@group(0) @binding(1) var<uniform> pml: PmlTables;
@group(0) @binding(2) var<storage, read_write> E: array<vec4f>;
@group(0) @binding(3) var<storage, read_write> H: array<vec4f>;
@group(0) @binding(4) var<storage, read> Ca: array<vec4f>;
@group(0) @binding(5) var<storage, read> Cb: array<vec4f>;
@group(0) @binding(6) var<storage, read_write> psiH: array<vec2f>;
@group(0) @binding(7) var<storage, read_write> psiE: array<vec2f>;

fn gid(i: u32, j: u32, k: u32) -> u32 { return i + g.dims.x * (j + g.dims.y * k); }

// Compact CPML slab indices:
// X slab: 2*PML * Ny * Nz entries starting at 0
// Y slab: 2*PML * Nx * Nz entries starting at g.pmlOff.x
// Z slab: 2*PML * Nx * Ny entries starting at g.pmlOff.y
fn pmlSlotH(idx: u32, N: u32, P: u32) -> i32 {
  if (idx < P) { return i32(idx); }
  if (idx >= N - 1u - P && idx < N - 1u) { return i32(P + (idx - (N - 1u - P))); }
  return -1;
}
fn pmlSlotE(idx: u32, N: u32, P: u32) -> i32 {
  if (idx >= 1u && idx <= P) { return i32(idx - 1u); }
  if (idx >= N - 1u - P && idx <= N - 2u) { return i32(P + (idx - (N - 1u - P))); }
  return -1;
}

@compute @workgroup_size(64)
fn stepH(@builtin(global_invocation_id) tid: vec3u) {
  let id = tid.x;
  if (id >= g.pmlOff.w) { return; }
  let Nx = g.dims.x; let Ny = g.dims.y; let Nz = g.dims.z; let P = g.dims.w;
  let i = id % Nx; let j = (id / Nx) % Ny; let k = id / (Nx * Ny);
  let e0 = E[id];
  var h = H[id];
  let dtMu = g.invD.w;

  let sx = pmlSlotH(i, Nx, P);
  let sy = pmlSlotH(j, Ny, P);
  let sz = pmlSlotH(k, Nz, P);

  // Hx at (i, j+0.5, k+0.5): needs j < Ny-1, k < Nz-1
  if (j < Ny - 1u && k < Nz - 1u) {
    var dEzDy = (E[gid(i, j + 1u, k)].z - e0.z) * g.invD.y;
    var dEyDz = (E[gid(i, j, k + 1u)].y - e0.y) * g.invD.z;
    if (sy >= 0) {
      let idxY = g.pmlOff.x + (u32(sy) * Nx * Nz + i + Nx * k);
      var ps = psiH[idxY];
      ps.x = pml.hB[sy].y * ps.x + pml.hC[sy].y * dEzDy;
      psiH[idxY] = ps;
      dEzDy = dEzDy * pml.hInvK[sy].y + ps.x;
    }
    if (sz >= 0) {
      let idxZ = g.pmlOff.y + (u32(sz) * Nx * Ny + i + Nx * j);
      var ps = psiH[idxZ];
      ps.x = pml.hB[sz].z * ps.x + pml.hC[sz].z * dEyDz;
      psiH[idxZ] = ps;
      dEyDz = dEyDz * pml.hInvK[sz].z + ps.x;
    }
    h.x -= dtMu * (dEzDy - dEyDz);
  }

  // Hy at (i+0.5, j, k+0.5): needs i < Nx-1, k < Nz-1
  if (i < Nx - 1u && k < Nz - 1u) {
    var dExDz = (E[gid(i, j, k + 1u)].x - e0.x) * g.invD.z;
    var dEzDx = (E[gid(i + 1u, j, k)].z - e0.z) * g.invD.x;
    if (sz >= 0) {
      let idxZ = g.pmlOff.y + (u32(sz) * Nx * Ny + i + Nx * j);
      var ps = psiH[idxZ];
      ps.y = pml.hB[sz].z * ps.y + pml.hC[sz].z * dExDz;
      psiH[idxZ] = ps;
      dExDz = dExDz * pml.hInvK[sz].z + ps.y;
    }
    if (sx >= 0) {
      let idxX = u32(sx) * Ny * Nz + j + Ny * k;
      var ps = psiH[idxX];
      ps.x = pml.hB[sx].x * ps.x + pml.hC[sx].x * dEzDx;
      psiH[idxX] = ps;
      dEzDx = dEzDx * pml.hInvK[sx].x + ps.x;
    }
    h.y -= dtMu * (dExDz - dEzDx);
  }

  // Hz at (i+0.5, j+0.5, k): needs i < Nx-1, j < Ny-1
  if (i < Nx - 1u && j < Ny - 1u) {
    var dEyDx = (E[gid(i + 1u, j, k)].y - e0.y) * g.invD.x;
    var dExDy = (E[gid(i, j + 1u, k)].x - e0.x) * g.invD.y;
    if (sx >= 0) {
      let idxX = u32(sx) * Ny * Nz + j + Ny * k;
      var ps = psiH[idxX];
      ps.y = pml.hB[sx].x * ps.y + pml.hC[sx].x * dEyDx;
      psiH[idxX] = ps;
      dEyDx = dEyDx * pml.hInvK[sx].x + ps.y;
    }
    if (sy >= 0) {
      let idxY = g.pmlOff.x + (u32(sy) * Nx * Nz + i + Nx * k);
      var ps = psiH[idxY];
      ps.y = pml.hB[sy].y * ps.y + pml.hC[sy].y * dExDy;
      psiH[idxY] = ps;
      dExDy = dExDy * pml.hInvK[sy].y + ps.y;
    }
    h.z -= dtMu * (dEyDx - dExDy);
  }

  H[id] = h;
}

@compute @workgroup_size(64)
fn stepE(@builtin(global_invocation_id) tid: vec3u) {
  let id = tid.x;
  if (id >= g.pmlOff.w) { return; }
  let Nx = g.dims.x; let Ny = g.dims.y; let Nz = g.dims.z; let P = g.dims.w;
  let i = id % Nx; let j = (id / Nx) % Ny; let k = id / (Nx * Ny);
  let h0 = H[id];
  let ca = Ca[id];
  let cb = Cb[id];
  var e = E[id];

  let sx = pmlSlotE(i, Nx, P);
  let sy = pmlSlotE(j, Ny, P);
  let sz = pmlSlotE(k, Nz, P);

  // Ex: i in [0..Nx-2], j in [1..Ny-2], k in [1..Nz-2]
  if (i < Nx - 1u && j >= 1u && j < Ny - 1u && k >= 1u && k < Nz - 1u) {
    var dHzDy = (h0.z - H[gid(i, j - 1u, k)].z) * g.invD.y;
    var dHyDz = (h0.y - H[gid(i, j, k - 1u)].y) * g.invD.z;
    if (sy >= 0) {
      let idxY = g.pmlOff.x + (u32(sy) * Nx * Nz + i + Nx * k);
      var ps = psiE[idxY];
      ps.x = pml.eB[sy].y * ps.x + pml.eC[sy].y * dHzDy;
      psiE[idxY] = ps;
      dHzDy = dHzDy * pml.eInvK[sy].y + ps.x;
    }
    if (sz >= 0) {
      let idxZ = g.pmlOff.y + (u32(sz) * Nx * Ny + i + Nx * j);
      var ps = psiE[idxZ];
      ps.x = pml.eB[sz].z * ps.x + pml.eC[sz].z * dHyDz;
      psiE[idxZ] = ps;
      dHyDz = dHyDz * pml.eInvK[sz].z + ps.x;
    }
    e.x = ca.x * e.x + cb.x * (dHzDy - dHyDz);
  }

  // Ey: i in [1..Nx-2], j in [0..Ny-2], k in [1..Nz-2]
  if (i >= 1u && i < Nx - 1u && j < Ny - 1u && k >= 1u && k < Nz - 1u) {
    var dHxDz = (h0.x - H[gid(i, j, k - 1u)].x) * g.invD.z;
    var dHzDx = (h0.z - H[gid(i - 1u, j, k)].z) * g.invD.x;
    if (sz >= 0) {
      let idxZ = g.pmlOff.y + (u32(sz) * Nx * Ny + i + Nx * j);
      var ps = psiE[idxZ];
      ps.y = pml.eB[sz].z * ps.y + pml.eC[sz].z * dHxDz;
      psiE[idxZ] = ps;
      dHxDz = dHxDz * pml.eInvK[sz].z + ps.y;
    }
    if (sx >= 0) {
      let idxX = u32(sx) * Ny * Nz + j + Ny * k;
      var ps = psiE[idxX];
      ps.x = pml.eB[sx].x * ps.x + pml.eC[sx].x * dHzDx;
      psiE[idxX] = ps;
      dHzDx = dHzDx * pml.eInvK[sx].x + ps.x;
    }
    e.y = ca.y * e.y + cb.y * (dHxDz - dHzDx);
  }

  // Ez: i in [1..Nx-2], j in [1..Ny-2], k in [0..Nz-2]
  if (i >= 1u && i < Nx - 1u && j >= 1u && j < Ny - 1u && k < Nz - 1u) {
    var dHyDx = (h0.y - H[gid(i - 1u, j, k)].y) * g.invD.x;
    var dHxDy = (h0.x - H[gid(i, j - 1u, k)].x) * g.invD.y;
    if (sx >= 0) {
      let idxX = u32(sx) * Ny * Nz + j + Ny * k;
      var ps = psiE[idxX];
      ps.y = pml.eB[sx].x * ps.y + pml.eC[sx].x * dHyDx;
      psiE[idxX] = ps;
      dHyDx = dHyDx * pml.eInvK[sx].x + ps.y;
    }
    if (sy >= 0) {
      let idxY = g.pmlOff.x + (u32(sy) * Nx * Nz + i + Nx * k);
      var ps = psiE[idxY];
      ps.y = pml.eB[sy].y * ps.y + pml.eC[sy].y * dHxDy;
      psiE[idxY] = ps;
      dHxDy = dHxDy * pml.eInvK[sy].y + ps.y;
    }
    e.z = ca.z * e.z + cb.z * (dHyDx - dHxDy);
  }

  E[id] = e;
}
`;

// Ports (I/V recording & lumped source injection) + optional adjoint source injection
const FDTD_PORT_WGSL = `
struct GridCfg {
  dims: vec4u,       // (Nx, Ny, Nz, PML)
  invD: vec4f,       // (1/dx, 1/dy, 1/dz, dt/MU0)
  pmlOff: vec4u,
  interior: vec4u
};
struct StepDyn {
  info: vec4u,       // (stepIdx, numPorts, excitedPort+1 (0=none), numAdjSrc)
  wave: vec4f        // (vsVal, tE, tH, adjAmp)
};
struct PortDesc {
  info: vec4u,       // (edgeStart, edgeCount, pAxis, 0)
  scale: vec4f       // (pSign, vScale = dp/Nw, iScale = du*dv/Nl, jScale = 1/(Rp*Across))
};
struct PortEdge {
  ijk: vec4u         // (pi, pj, pk, axis)
};
struct AdjSrc {
  ijk: vec4u,        // (pi, pj, pk, 0)
  jRe: vec4f,        // (Jx_re, Jy_re, Jz_re, omega)
  jIm: vec4f         // (Jx_im, Jy_im, Jz_im, t0)
};

@group(0) @binding(0) var<uniform> g: GridCfg;
@group(0) @binding(1) var<storage, read_write> E: array<vec4f>;
@group(0) @binding(2) var<storage, read> H: array<vec4f>;
@group(0) @binding(3) var<storage, read> Cb: array<vec4f>;
@group(0) @binding(4) var<storage, read> ports: array<PortDesc>;
@group(0) @binding(5) var<storage, read> edges: array<PortEdge>;
@group(0) @binding(6) var<storage, read_write> portVI: array<f32>;
@group(0) @binding(7) var<storage, read> adjSrc: array<AdjSrc>;

@group(1) @binding(0) var<uniform> st: StepDyn;

fn gid(i: u32, j: u32, k: u32) -> u32 { return i + g.dims.x * (j + g.dims.y * k); }

@compute @workgroup_size(64)
fn recordPortI(@builtin(global_invocation_id) tid: vec3u) {
  let p = tid.x;
  let numPorts = st.info.y;
  if (p >= numPorts) { return; }
  let pd = ports[p];
  let start = pd.info.x; let cnt = pd.info.y; let axis = pd.info.z;
  let sign = pd.scale.x; let iScale = pd.scale.z;
  var sumI = 0.0;
  for (var m = 0u; m < cnt; m++) {
    let e = edges[start + m].ijk;
    let i = e.x; let j = e.y; let k = e.z;
    let h0 = H[gid(i, j, k)];
    var curl = 0.0;
    if (axis == 0u) {
      curl = (h0.z - H[gid(i, j - 1u, k)].z) * g.invD.y - (h0.y - H[gid(i, j, k - 1u)].y) * g.invD.z;
    } else if (axis == 1u) {
      curl = (h0.x - H[gid(i, j, k - 1u)].x) * g.invD.z - (h0.z - H[gid(i - 1u, j, k)].z) * g.invD.x;
    } else {
      curl = (h0.y - H[gid(i - 1u, j, k)].y) * g.invD.x - (h0.x - H[gid(i, j - 1u, k)].x) * g.invD.y;
    }
    sumI += sign * iScale * curl;
  }
  portVI[st.info.x * (2u * numPorts) + 2u * p + 1u] = sumI;
}

@compute @workgroup_size(64)
fn injectAndRecordPortV(@builtin(global_invocation_id) tid: vec3u) {
  let p = tid.x;
  let numPorts = st.info.y;
  if (p >= numPorts) { return; }
  let pd = ports[p];
  let start = pd.info.x; let cnt = pd.info.y; let axis = pd.info.z;
  let sign = pd.scale.x; let vScale = pd.scale.y; let jScale = pd.scale.w;
  let isExcited = (st.info.z == p + 1u);
  let jImp = select(0.0, sign * st.wave.x * jScale, isExcited);
  var sumV = 0.0;
  for (var m = 0u; m < cnt; m++) {
    let ed = edges[start + m].ijk;
    let id = gid(ed.x, ed.y, ed.z);
    var ev = E[id];
    let cb = Cb[id];
    if (axis == 0u) {
      if (isExcited) { ev.x -= cb.x * jImp; E[id] = ev; }
      sumV += -sign * vScale * ev.x;
    } else if (axis == 1u) {
      if (isExcited) { ev.y -= cb.y * jImp; E[id] = ev; }
      sumV += -sign * vScale * ev.y;
    } else {
      if (isExcited) { ev.z -= cb.z * jImp; E[id] = ev; }
      sumV += -sign * vScale * ev.z;
    }
  }
  portVI[st.info.x * (2u * numPorts) + 2u * p] = sumV;
}

@compute @workgroup_size(64)
fn injectAdjoint(@builtin(global_invocation_id) tid: vec3u) {
  let idx = tid.x;
  if (idx >= st.info.w) { return; }
  let s = adjSrc[idx];
  let id = gid(s.ijk.x, s.ijk.y, s.ijk.z);
  let env = st.wave.w;
  if (abs(env) < 1e-12) { return; }
  let ang = s.jRe.w * (st.wave.z - s.jIm.w);
  let ca = cos(ang); let sa = sin(ang);
  let jx = env * (s.jRe.x * ca - s.jIm.x * sa);
  let jy = env * (s.jRe.y * ca - s.jIm.y * sa);
  let jz = env * (s.jRe.z * ca - s.jIm.z * sa);
  let cb = Cb[id];
  var ev = E[id];
  ev.x -= cb.x * jx;
  ev.y -= cb.y * jy;
  ev.z -= cb.z * jz;
  E[id] = ev;
}
`;

// On-the-fly Huygens Surface DFT + Interior Volume DFT compute shaders
const FDTD_DFT_WGSL = `
struct GridCfg {
  dims: vec4u,       // (Nx, Ny, Nz, PML)
  invD: vec4f,
  pmlOff: vec4u,
  interior: vec4u    // (nx, ny, nz, numHuyFaces)
};
struct DftCfg {
  counts: vec4u,     // (nFfFreq, nVolFreq, dftStride, 0)
  ffOmegas: array<vec4f, 4>,   // up to 16 angular freqs (rad/s)
  volOmegas: array<vec4f, 4>   // up to 16 angular freqs (rad/s)
};
struct StepDyn {
  info: vec4u,
  wave: vec4f        // (vsVal, tE, tH, dtScale)
};
struct HuyFace {
  ijkFace: vec4u     // (i, j, k, faceCode 0..5)
};

@group(0) @binding(0) var<uniform> g: GridCfg;
@group(0) @binding(1) var<uniform> dft: DftCfg;
@group(0) @binding(2) var<storage, read> E: array<vec4f>;
@group(0) @binding(3) var<storage, read> H: array<vec4f>;
@group(0) @binding(4) var<storage, read> huyFaces: array<HuyFace>;
@group(0) @binding(5) var<storage, read_write> huyDFT: array<vec4f>; // 2 vec4f per (face, freq): [Et1_re,Et1_im,Et2_re,Et2_im], [Ht1_re,Ht1_im,Ht2_re,Ht2_im]
@group(0) @binding(6) var<storage, read_write> volDFT: array<vec4f>; // 4 vec4f per (cell, freq): [E_re, 0], [E_im, 0], [H_re, 0], [H_im, 0]

@group(1) @binding(0) var<uniform> st: StepDyn;

fn gid(i: u32, j: u32, k: u32) -> u32 { return i + g.dims.x * (j + g.dims.y * k); }
fn ffOmega(k: u32) -> f32 { return dft.ffOmegas[k >> 2u][k & 3u]; }
fn volOmega(k: u32) -> f32 { return dft.volOmegas[k >> 2u][k & 3u]; }

@compute @workgroup_size(64)
fn accumHuygens(@builtin(global_invocation_id) tid: vec3u) {
  let fi = tid.x;
  let nFaces = g.interior.w;
  if (fi >= nFaces) { return; }
  let f = huyFaces[fi].ijkFace;
  let i = f.x; let j = f.y; let k = f.z; let fc = f.w;
  // Co-located tangential (Et1, Et2, Ht1, Ht2) on the face center using 2nd-order Yee averaging:
  // Face 0 (-X) / 1 (+X): t1 = +Y, t2 = +Z (so t1 x t2 = +X)
  // Face 2 (-Y) / 3 (+Y): t1 = +Z, t2 = +X (so t1 x t2 = +Y)
  // Face 4 (-Z) / 5 (+Z): t1 = +X, t2 = +Y (so t1 x t2 = +Z)
  var Et1 = 0.0; var Et2 = 0.0; var Ht1 = 0.0; var Ht2 = 0.0;
  if (fc <= 1u) {
    Et1 = 0.5 * (E[gid(i, j, k)].y + E[gid(i, j, k + 1u)].y);
    Et2 = 0.5 * (E[gid(i, j, k)].z + E[gid(i, j + 1u, k)].z);
    Ht1 = 0.25 * (H[gid(i, j, k)].y + H[gid(i - 1u, j, k)].y + H[gid(i, j + 1u, k)].y + H[gid(i - 1u, j + 1u, k)].y);
    Ht2 = 0.25 * (H[gid(i, j, k)].z + H[gid(i - 1u, j, k)].z + H[gid(i, j, k + 1u)].z + H[gid(i - 1u, j, k + 1u)].z);
  } else if (fc <= 3u) {
    Et1 = 0.5 * (E[gid(i, j, k)].z + E[gid(i + 1u, j, k)].z);
    Et2 = 0.5 * (E[gid(i, j, k)].x + E[gid(i, j, k + 1u)].x);
    Ht1 = 0.25 * (H[gid(i, j, k)].z + H[gid(i, j - 1u, k)].z + H[gid(i, j, k + 1u)].z + H[gid(i, j - 1u, k + 1u)].z);
    Ht2 = 0.25 * (H[gid(i, j, k)].x + H[gid(i, j - 1u, k)].x + H[gid(i + 1u, j, k)].x + H[gid(i + 1u, j - 1u, k)].x);
  } else {
    Et1 = 0.5 * (E[gid(i, j, k)].x + E[gid(i, j + 1u, k)].x);
    Et2 = 0.5 * (E[gid(i, j, k)].y + E[gid(i + 1u, j, k)].y);
    Ht1 = 0.25 * (H[gid(i, j, k)].x + H[gid(i, j, k - 1u)].x + H[gid(i + 1u, j, k)].x + H[gid(i + 1u, j, k - 1u)].x);
    Ht2 = 0.25 * (H[gid(i, j, k)].y + H[gid(i, j, k - 1u)].y + H[gid(i, j + 1u, k)].y + H[gid(i, j + 1u, k - 1u)].y);
  }
  let nF = dft.counts.x;
  let wdt = f32(dft.counts.z);
  for (var fk = 0u; fk < nF; fk++) {
    let om = ffOmega(fk);
    let ae = om * st.wave.y; let ah = om * st.wave.z;
    let ce = cos(ae) * wdt; let se = -sin(ae) * wdt;
    let ch = cos(ah) * wdt; let sh = -sin(ah) * wdt;
    let base = (fk * nFaces + fi) * 2u;
    huyDFT[base]      += vec4f(Et1 * ce, Et1 * se, Et2 * ce, Et2 * se);
    huyDFT[base + 1u] += vec4f(Ht1 * ch, Ht1 * sh, Ht2 * ch, Ht2 * sh);
  }
}

@compute @workgroup_size(64)
fn accumVolume(@builtin(global_invocation_id) tid: vec3u) {
  let c = tid.x;
  let nx = g.interior.x; let ny = g.interior.y; let nz = g.interior.z;
  let count = nx * ny * nz;
  if (c >= count) { return; }
  let P = g.dims.w;
  let ix = c % nx; let iy = (c / nx) % ny; let iz = c / (nx * ny);
  let i = ix + P; let j = iy + P; let k = iz + P;
  // Cell-centered E and H via 2nd-order Yee interpolation
  let ex = 0.25 * (E[gid(i,j,k)].x + E[gid(i,j+1u,k)].x + E[gid(i,j,k+1u)].x + E[gid(i,j+1u,k+1u)].x);
  let ey = 0.25 * (E[gid(i,j,k)].y + E[gid(i+1u,j,k)].y + E[gid(i,j,k+1u)].y + E[gid(i+1u,j,k+1u)].y);
  let ez = 0.25 * (E[gid(i,j,k)].z + E[gid(i+1u,j,k)].z + E[gid(i,j+1u,k)].z + E[gid(i+1u,j+1u,k)].z);
  let hx = 0.5 * (H[gid(i,j,k)].x + H[gid(i+1u,j,k)].x);
  let hy = 0.5 * (H[gid(i,j,k)].y + H[gid(i,j+1u,k)].y);
  let hz = 0.5 * (H[gid(i,j,k)].z + H[gid(i,j,k+1u)].z);
  let ev = vec3f(ex, ey, ez);
  let hv = vec3f(hx, hy, hz);
  let nV = dft.counts.y;
  let wdt = f32(dft.counts.z);
  for (var fk = 0u; fk < nV; fk++) {
    let om = volOmega(fk);
    let ae = om * st.wave.y; let ah = om * st.wave.z;
    let ce = cos(ae) * wdt; let se = -sin(ae) * wdt;
    let ch = cos(ah) * wdt; let sh = -sin(ah) * wdt;
    let base = (fk * count + c) * 4u;
    volDFT[base]      += vec4f(ev * ce, 0.0);
    volDFT[base + 1u] += vec4f(ev * se, 0.0);
    volDFT[base + 2u] += vec4f(hv * ch, 0.0);
    volDFT[base + 3u] += vec4f(hv * sh, 0.0);
  }
}
`;

// GPU Near-to-Far-Field Transformation (NTFF) over full 3D sphere + optional custom Target directions
const NTFF_WGSL = `
struct NtffCfg {
  counts: vec4u,     // (nFaces, nDirs, nFreqs, 0)
  kVals: array<vec4f, 4>  // wavenumber k = 2*pi*f / C0
};
struct HuyGeom {
  posArea: vec4f,    // (rx, ry, rz, area)
  info: vec4u        // (faceCode 0..5, 0, 0, 0)
};
struct DirVec {
  rHat: vec4f,       // (rx, ry, rz, 0)
  thHat: vec4f,      // (thx, thy, thz, 0)
  phHat: vec4f       // (phx, phy, phz, 0)
};

@group(0) @binding(0) var<uniform> cfg: NtffCfg;
@group(0) @binding(1) var<storage, read> geom: array<HuyGeom>;
@group(0) @binding(2) var<storage, read> huyDFT: array<vec4f>; // superposed complex [Et1_re,Et1_im,Et2_re,Et2_im], [Ht1_re,Ht1_im,Ht2_re,Ht2_im]
@group(0) @binding(3) var<storage, read> dirs: array<DirVec>;
@group(0) @binding(4) var<storage, read_write> farOut: array<vec4f>; // per (freq, dir): (Eth_re, Eth_im, Eph_re, Eph_im)

fn kVal(fk: u32) -> f32 { return cfg.kVals[fk >> 2u][fk & 3u]; }

@compute @workgroup_size(64)
fn evalNTFF(@builtin(global_invocation_id) tid: vec3u) {
  let nDirs = cfg.counts.y; let nFreqs = cfg.counts.z;
  let total = nDirs * nFreqs;
  let idx = tid.x;
  if (idx >= total) { return; }
  let fk = idx / nDirs;
  let di = idx % nDirs;
  let nFaces = cfg.counts.x;
  let k = kVal(fk);
  let d = dirs[di];
  let rHat = d.rHat.xyz;

  var Nre = vec3f(0.0); var Nim = vec3f(0.0);
  var Lre = vec3f(0.0); var Lim = vec3f(0.0);

  for (var fi = 0u; fi < nFaces; fi++) {
    let g = geom[fi];
    let fc = g.info.x;
    let dS = g.posArea.w;
    let base = (fk * nFaces + fi) * 2u;
    let eT = huyDFT[base];      // (Et1_re, Et1_im, Et2_re, Et2_im)
    let hT = huyDFT[base + 1u]; // (Ht1_re, Ht1_im, Ht2_re, Ht2_im)

    // Outward normal nHat = s * (t1 x t2), where s = -1 for even fc (-X,-Y,-Z), +1 for odd fc (+X,+Y,+Z)
    // Js = nHat x H = s * (-Ht2 * t1 + Ht1 * t2)
    // Ms = -nHat x E = s * (Et2 * t1 - Et1 * t2)
    let s = select(-1.0, 1.0, (fc & 1u) == 1u) * dS;
    var jRe = vec3f(0.0); var jIm = vec3f(0.0);
    var mRe = vec3f(0.0); var mIm = vec3f(0.0);
    if (fc <= 1u) {
      // t1 = Y, t2 = Z
      jRe = vec3f(0.0, -s * hT.z, s * hT.x); jIm = vec3f(0.0, -s * hT.w, s * hT.y);
      mRe = vec3f(0.0,  s * eT.z, -s * eT.x); mIm = vec3f(0.0,  s * eT.w, -s * eT.y);
    } else if (fc <= 3u) {
      // t1 = Z, t2 = X
      jRe = vec3f(s * hT.x, 0.0, -s * hT.z); jIm = vec3f(s * hT.y, 0.0, -s * hT.w);
      mRe = vec3f(-s * eT.x, 0.0, s * eT.z); mIm = vec3f(-s * eT.y, 0.0, s * eT.w);
    } else {
      // t1 = X, t2 = Y
      jRe = vec3f(-s * hT.z, s * hT.x, 0.0); jIm = vec3f(-s * hT.w, s * hT.y, 0.0);
      mRe = vec3f(s * eT.z, -s * eT.x, 0.0); mIm = vec3f(s * eT.w, -s * eT.y, 0.0);
    }

    let ph = k * dot(rHat, g.posArea.xyz);
    let cp = cos(ph); let sp = sin(ph);
    Nre += jRe * cp - jIm * sp;
    Nim += jRe * sp + jIm * cp;
    Lre += mRe * cp - mIm * sp;
    Lim += mRe * sp + mIm * cp;
  }

  let NthRe = dot(Nre, d.thHat.xyz); let NthIm = dot(Nim, d.thHat.xyz);
  let NphRe = dot(Nre, d.phHat.xyz); let NphIm = dot(Nim, d.phHat.xyz);
  let LthRe = dot(Lre, d.thHat.xyz); let LthIm = dot(Lim, d.thHat.xyz);
  let LphRe = dot(Lre, d.phHat.xyz); let LphIm = dot(Lim, d.phHat.xyz);

  // Far-field normalized phasors:
  // Eth = -j * k / (4*pi) * (Lph + ETA0 * Nth)
  // Eph = +j * k / (4*pi) * (Lth - ETA0 * Nph)
  let ETA0 = 376.730313668;
  let fac = k / (4.0 * 3.141592653589793);
  let aRe = LphRe + ETA0 * NthRe; let aIm = LphIm + ETA0 * NthIm;
  let bRe = LthRe - ETA0 * NphRe; let bIm = LthIm - ETA0 * NphIm;
  // -j * (aRe + j aIm) = (aIm - j aRe)
  // +j * (bRe + j bIm) = (-bIm + j bRe)
  farOut[idx] = vec4f(fac * aIm, -fac * aRe, -fac * bIm, fac * bRe);
}
`;

async function getFDTDPipelines(device, cache) {
  if (cache.has(device)) return cache.get(device);
  const stepMod = device.createShaderModule({label: 'RF FDTD step', code: FDTD_STEP_WGSL});
  const portMod = device.createShaderModule({label: 'RF FDTD port', code: FDTD_PORT_WGSL});
  const dftMod  = device.createShaderModule({label: 'RF FDTD dft',  code: FDTD_DFT_WGSL});
  const ntffMod = device.createShaderModule({label: 'RF NTFF',      code: NTFF_WGSL});

  const stepLayout = device.createBindGroupLayout({
    entries: [
      {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
      {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
      {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
      {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
      {binding: 4, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 5, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 6, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
      {binding: 7, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
    ]
  });
  const dynLayout = device.createBindGroupLayout({
    entries: [{binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform', hasDynamicOffset: true}}]
  });
  const portLayout = device.createBindGroupLayout({
    entries: [
      {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
      {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
      {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 4, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 5, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 6, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
      {binding: 7, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}}
    ]
  });
  const dftLayout = device.createBindGroupLayout({
    entries: [
      {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
      {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
      {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 4, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 5, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
      {binding: 6, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
    ]
  });
  const ntffLayout = device.createBindGroupLayout({
    entries: [
      {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
      {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
      {binding: 4, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
    ]
  });

  const stepPL = device.createPipelineLayout({bindGroupLayouts: [stepLayout]});
  const portPL = device.createPipelineLayout({bindGroupLayouts: [portLayout, dynLayout]});
  const dftPL  = device.createPipelineLayout({bindGroupLayouts: [dftLayout, dynLayout]});
  const ntffPL = device.createPipelineLayout({bindGroupLayouts: [ntffLayout]});

  const [stepH, stepE, recordPortI, injectPortV, injectAdj, accumHuygens, accumVolume, evalNTFF] = await Promise.all([
    device.createComputePipelineAsync({layout: stepPL, compute: {module: stepMod, entryPoint: 'stepH'}}),
    device.createComputePipelineAsync({layout: stepPL, compute: {module: stepMod, entryPoint: 'stepE'}}),
    device.createComputePipelineAsync({layout: portPL, compute: {module: portMod, entryPoint: 'recordPortI'}}),
    device.createComputePipelineAsync({layout: portPL, compute: {module: portMod, entryPoint: 'injectAndRecordPortV'}}),
    device.createComputePipelineAsync({layout: portPL, compute: {module: portMod, entryPoint: 'injectAdjoint'}}),
    device.createComputePipelineAsync({layout: dftPL,  compute: {module: dftMod,  entryPoint: 'accumHuygens'}}),
    device.createComputePipelineAsync({layout: dftPL,  compute: {module: dftMod,  entryPoint: 'accumVolume'}}),
    device.createComputePipelineAsync({layout: ntffPL, compute: {module: ntffMod, entryPoint: 'evalNTFF'}})
  ]);

  const entry = {
    stepLayout, dynLayout, portLayout, dftLayout, ntffLayout,
    stepH, stepE, recordPortI, injectPortV, injectAdj, accumHuygens, accumVolume, evalNTFF
  };
  cache.set(device, entry);
  return entry;
}

// Compute modulated Gaussian source pulse V_s(t) with exact zero DC content covering [fMinHz, fMaxHz].
export function makePulseParams(fMinHz, fMaxHz, dt, domain) {
  const fc = 0.5 * (fMinHz + fMaxHz);
  const bw = Math.max(0.55 * (fMaxHz - fMinHz), 0.42 * fc);
  const tau = 0.55 / bw;
  const t0 = 3.8 * tau;
  const [Lx, Ly, Lz] = domain.lengthsM;
  const diagT = Math.hypot(Lx, Ly, Lz) / C0;
  // Enough steps for pulse completion + 4.5 diagonal transits (ring-down for resonant antennas)
  const totalTime = 2.0 * t0 + Math.max(4.5 * diagT, 8.0 / Math.max(1e7, fc));
  const maxSteps = clamp(Math.ceil(totalTime / dt), 480, 3200);
  return {fc, bw, tau, t0, maxSteps};
}

export function evalPulseVs(t, pulse) {
  const u = (t - pulse.t0) / pulse.tau;
  if (Math.abs(u) > 6.5) return 0;
  return Math.exp(-u * u) * Math.sin(2 * Math.PI * pulse.fc * (t - pulse.t0));
}

// Execute one complete broadband GPU FDTD excitation pass (port excitation OR adjoint distributed excitation).
async function runFDTDPassGPU(device, model, pipes, {
  Ca, Cb,
  excitedPort = 0,          // port index >= 0, or -1 for adjoint-only excitation
  adjSources = null,        // optional [{pi, pj, pk, jRe:[x,y,z], jIm:[x,y,z], omega}]
  ffGHz = null,             // array of GHz for Huygens DFT (or empty to skip)
  volGHz = null,            // array of GHz for 3D interior volume DFT (or empty to skip)
  maxSteps = null,
  checkCurrent = null,
  onProgress = null
} = {}) {
  const d = model.domain;
  const [nx, ny, nz] = d.cells, intCount = d.count;
  const [Nx, Ny, Nz] = d.paddedCells, Ntot = d.totalCells;
  const [dx, dy, dz] = d.spacingM, dt = model.dt;
  const pulse = makePulseParams(model.freqPlan.fMinHz, model.freqPlan.fMaxHz, dt, d);
  const steps = maxSteps ? Math.min(maxSteps, pulse.maxSteps) : pulse.maxSteps;
  const numPorts = Math.max(1, model.portSpecs.length);
  const nFf = ffGHz ? ffGHz.length : 0;
  const nVol = volGHz ? volGHz.length : 0;
  const nHuy = model.huyFaces.length;
  const nAdj = adjSources ? adjSources.length : 0;

  // Nyquist-safe DFT stride (>= 10 samples per period at fMax)
  const dftStride = Math.max(1, Math.min(4, Math.floor(1 / (12 * model.freqPlan.fMaxHz * dt))));
  const uboAlign = Math.max(256, device.limits.minUniformBufferOffsetAlignment || 256);

  // Build CPML slab offsets & tables
  const xSlab = 2 * PML * Ny * Nz;
  const ySlab = 2 * PML * Nx * Nz;
  const zSlab = 2 * PML * Nx * Ny;
  const pmlTotal = xSlab + ySlab + zSlab;
  const pxProf = computeCPMLProfile(PML, dx, dt, model.freqPlan.fCenterHz);
  const pyProf = computeCPMLProfile(PML, dy, dt, model.freqPlan.fCenterHz);
  const pzProf = computeCPMLProfile(PML, dz, dt, model.freqPlan.fCenterHz);

  const pmlTableData = new Float32Array(6 * 16 * 4);
  for (let s = 0; s < 2 * PML; s++) {
    pmlTableData.set([pxProf.eB[s], pyProf.eB[s], pzProf.eB[s], 0], (0*16 + s) * 4);
    pmlTableData.set([pxProf.eC[s], pyProf.eC[s], pzProf.eC[s], 0], (1*16 + s) * 4);
    pmlTableData.set([pxProf.eInvK[s], pyProf.eInvK[s], pzProf.eInvK[s], 0], (2*16 + s) * 4);
    pmlTableData.set([pxProf.hB[s], pyProf.hB[s], pzProf.hB[s], 0], (3*16 + s) * 4);
    pmlTableData.set([pxProf.hC[s], pyProf.hC[s], pzProf.hC[s], 0], (4*16 + s) * 4);
    pmlTableData.set([pxProf.hInvK[s], pyProf.hInvK[s], pzProf.hInvK[s], 0], (5*16 + s) * 4);
  }

  const gridCfgData = new ArrayBuffer(64);
  new Uint32Array(gridCfgData, 0, 4).set([Nx, Ny, Nz, PML]);
  new Float32Array(gridCfgData, 16, 4).set([1/dx, 1/dy, 1/dz, dt / MU0]);
  new Uint32Array(gridCfgData, 32, 4).set([xSlab, xSlab + ySlab, pmlTotal, Ntot]);
  new Uint32Array(gridCfgData, 48, 4).set([nx, ny, nz, nHuy]);

  // Pack port descriptors & edge lists
  const portDescData = new ArrayBuffer(numPorts * 32);
  const edgeList = [];
  for (let p = 0; p < model.portSpecs.length; p++) {
    const ps = model.portSpecs[p];
    const start = edgeList.length / 4;
    for (const e of ps.edges) edgeList.push(e.pi, e.pj, e.pk, e.axis);
    new Uint32Array(portDescData, p * 32, 4).set([start, ps.edges.length, ps.pAxis, 0]);
    new Float32Array(portDescData, p * 32 + 16, 4).set([ps.pSign, ps.dp / ps.Nw, (ps.du * ps.dv) / ps.Nl, 1 / (ps.Z0 * ps.Across)]);
  }
  const edgeData = new Uint32Array(Math.max(4, edgeList.length));
  if (edgeList.length) edgeData.set(edgeList);

  const adjData = new ArrayBuffer(Math.max(1, nAdj) * 48);
  if (nAdj > 0) {
    for (let i = 0; i < nAdj; i++) {
      const s = adjSources[i];
      new Uint32Array(adjData, i * 48, 4).set([s.pi, s.pj, s.pk, 0]);
      new Float32Array(adjData, i * 48 + 16, 4).set([s.jRe[0], s.jRe[1], s.jRe[2], s.omega]);
      new Float32Array(adjData, i * 48 + 32, 4).set([s.jIm[0], s.jIm[1], s.jIm[2], pulse.t0]);
    }
  }

  const dftCfgData = new ArrayBuffer(144);
  new Uint32Array(dftCfgData, 0, 4).set([nFf, nVol, dftStride, 0]);
  const ffOm = new Float32Array(dftCfgData, 16, 16);
  for (let i = 0; i < nFf; i++) ffOm[i] = 2 * Math.PI * ffGHz[i] * 1e9;
  const volOm = new Float32Array(dftCfgData, 80, 16);
  for (let i = 0; i < nVol; i++) volOm[i] = 2 * Math.PI * volGHz[i] * 1e9;

  const huyFaceData = new Uint32Array(Math.max(4, nHuy * 4));
  for (let i = 0; i < nHuy; i++) {
    const f = model.huyFaces[i];
    huyFaceData[4*i] = f.i; huyFaceData[4*i+1] = f.j; huyFaceData[4*i+2] = f.k; huyFaceData[4*i+3] = f.faceCode;
  }

  // Allocate GPU buffers (all destroyed cleanly in finally)
  const mkBuf = (label, size, usage) => device.createBuffer({label, size: Math.max(16, size), usage});
  const gridCfgBuf = mkBuf('RF gridCfg', 64, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST);
  const pmlTblBuf  = mkBuf('RF pmlTbl', pmlTableData.byteLength, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST);
  const dftCfgBuf  = mkBuf('RF dftCfg', 144, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST);
  const dynBuf     = mkBuf('RF stepDyn', BATCH_STEPS * uboAlign, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST);

  const EBuf     = mkBuf('RF E', Ntot * 16, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const HBuf     = mkBuf('RF H', Ntot * 16, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const CaBuf    = mkBuf('RF Ca', Ntot * 16, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const CbBuf    = mkBuf('RF Cb', Ntot * 16, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const psiHBuf  = mkBuf('RF psiH', pmlTotal * 8, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const psiEBuf  = mkBuf('RF psiE', pmlTotal * 8, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const portBuf  = mkBuf('RF ports', portDescData.byteLength, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const edgeBuf  = mkBuf('RF edges', edgeData.byteLength, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const adjBuf   = mkBuf('RF adjSrc', adjData.byteLength, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const viBytes  = steps * 2 * numPorts * 4;
  const portVIBuf = mkBuf('RF portVI', viBytes, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC);
  const portVIRead = mkBuf('RF portVI read', viBytes, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
  const huyFaceBuf = mkBuf('RF huyFaces', huyFaceData.byteLength, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
  const huyBytes = Math.max(16, nFf * nHuy * 32);
  const huyDFTBuf = mkBuf('RF huyDFT', huyBytes, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC);
  const huyDFTRead = nFf > 0 ? mkBuf('RF huyDFT read', huyBytes, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST) : null;
  const volBytes = Math.max(16, nVol * intCount * 64);
  const volDFTBuf = mkBuf('RF volDFT', volBytes, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC);
  const volDFTRead = nVol > 0 ? mkBuf('RF volDFT read', volBytes, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST) : null;

  try {
    device.queue.writeBuffer(gridCfgBuf, 0, gridCfgData);
    device.queue.writeBuffer(pmlTblBuf, 0, pmlTableData);
    device.queue.writeBuffer(dftCfgBuf, 0, dftCfgData);
    device.queue.writeBuffer(CaBuf, 0, Ca);
    device.queue.writeBuffer(CbBuf, 0, Cb);
    device.queue.writeBuffer(portBuf, 0, portDescData);
    device.queue.writeBuffer(edgeBuf, 0, edgeData);
    device.queue.writeBuffer(adjBuf, 0, adjData);
    device.queue.writeBuffer(huyFaceBuf, 0, huyFaceData);

    const stepBG = device.createBindGroup({
      layout: pipes.stepLayout,
      entries: [
        {binding: 0, resource: {buffer: gridCfgBuf}},
        {binding: 1, resource: {buffer: pmlTblBuf}},
        {binding: 2, resource: {buffer: EBuf}},
        {binding: 3, resource: {buffer: HBuf}},
        {binding: 4, resource: {buffer: CaBuf}},
        {binding: 5, resource: {buffer: CbBuf}},
        {binding: 6, resource: {buffer: psiHBuf}},
        {binding: 7, resource: {buffer: psiEBuf}}
      ]
    });
    const portBG = device.createBindGroup({
      layout: pipes.portLayout,
      entries: [
        {binding: 0, resource: {buffer: gridCfgBuf}},
        {binding: 1, resource: {buffer: EBuf}},
        {binding: 2, resource: {buffer: HBuf}},
        {binding: 3, resource: {buffer: CbBuf}},
        {binding: 4, resource: {buffer: portBuf}},
        {binding: 5, resource: {buffer: edgeBuf}},
        {binding: 6, resource: {buffer: portVIBuf}},
        {binding: 7, resource: {buffer: adjBuf}}
      ]
    });
    const dftBG = device.createBindGroup({
      layout: pipes.dftLayout,
      entries: [
        {binding: 0, resource: {buffer: gridCfgBuf}},
        {binding: 1, resource: {buffer: dftCfgBuf}},
        {binding: 2, resource: {buffer: EBuf}},
        {binding: 3, resource: {buffer: HBuf}},
        {binding: 4, resource: {buffer: huyFaceBuf}},
        {binding: 5, resource: {buffer: huyDFTBuf}},
        {binding: 6, resource: {buffer: volDFTBuf}}
      ]
    });
    const dynBG = device.createBindGroup({
      layout: pipes.dynLayout,
      entries: [{binding: 0, resource: {buffer: dynBuf, offset: 0, size: 32}}]
    });

    const wgTot = Math.ceil(Ntot / 64);
    const wgPorts = Math.ceil(numPorts / 64);
    const wgAdj = nAdj > 0 ? Math.ceil(nAdj / 64) : 0;
    const wgHuy = nFf > 0 ? Math.ceil(nHuy / 64) : 0;
    const wgVol = nVol > 0 ? Math.ceil(intCount / 64) : 0;

    const dynScratch = new ArrayBuffer(BATCH_STEPS * uboAlign);
    const excitedCode = excitedPort >= 0 ? excitedPort + 1 : 0;
    let actualSteps = 0;

    for (let base = 0; base < steps; base += BATCH_STEPS) {
      checkCurrent?.();
      const cnt = Math.min(BATCH_STEPS, steps - base);
      for (let s = 0; s < cnt; s++) {
        const n = base + s;
        const tH = (n + 0.5) * dt;
        const tE = (n + 1.0) * dt;
        const vs = excitedPort >= 0 ? evalPulseVs(tH, pulse) : 0;
        const u = (tH - pulse.t0) / pulse.tau;
        const adjEnv = nAdj > 0 && Math.abs(u) <= 6.5 ? Math.exp(-u * u) : 0;
        const off = s * uboAlign;
        new Uint32Array(dynScratch, off, 4).set([n, model.portSpecs.length, excitedCode, nAdj]);
        new Float32Array(dynScratch, off + 16, 4).set([vs, tE, tH, adjEnv]);
      }
      device.queue.writeBuffer(dynBuf, 0, dynScratch, 0, cnt * uboAlign);

      const enc = device.createCommandEncoder();
      const pass = enc.beginComputePass();
      for (let s = 0; s < cnt; s++) {
        const n = base + s;
        const dynOff = s * uboAlign;
        pass.setPipeline(pipes.stepH); pass.setBindGroup(0, stepBG); pass.dispatchWorkgroups(wgTot);
        if (model.portSpecs.length > 0) {
          pass.setPipeline(pipes.recordPortI); pass.setBindGroup(0, portBG); pass.setBindGroup(1, dynBG, [dynOff]); pass.dispatchWorkgroups(wgPorts);
        }
        pass.setPipeline(pipes.stepE); pass.setBindGroup(0, stepBG); pass.dispatchWorkgroups(wgTot);
        if (model.portSpecs.length > 0) {
          pass.setPipeline(pipes.injectPortV); pass.setBindGroup(0, portBG); pass.setBindGroup(1, dynBG, [dynOff]); pass.dispatchWorkgroups(wgPorts);
        }
        if (nAdj > 0) {
          pass.setPipeline(pipes.injectAdj); pass.setBindGroup(0, portBG); pass.setBindGroup(1, dynBG, [dynOff]); pass.dispatchWorkgroups(wgAdj);
        }
        if ((n % dftStride) === 0) {
          if (nFf > 0) {
            pass.setPipeline(pipes.accumHuygens); pass.setBindGroup(0, dftBG); pass.setBindGroup(1, dynBG, [dynOff]); pass.dispatchWorkgroups(wgHuy);
          }
          if (nVol > 0) {
            pass.setPipeline(pipes.accumVolume); pass.setBindGroup(0, dftBG); pass.setBindGroup(1, dynBG, [dynOff]); pass.dispatchWorkgroups(wgVol);
          }
        }
      }
      pass.end();
      device.queue.submit([enc.finish()]);
      actualSteps = base + cnt;
      if (onProgress) onProgress(actualSteps / steps);
      // Periodically yield so browser/editor UI stays 60fps responsive
      if ((base / BATCH_STEPS) % 3 === 2) {
        await device.queue.onSubmittedWorkDone();
        await new Promise(r => setTimeout(r, 0));
      }
    }

    checkCurrent?.();
    const copyEnc = device.createCommandEncoder();
    copyEnc.copyBufferToBuffer(portVIBuf, 0, portVIRead, 0, actualSteps * 2 * numPorts * 4);
    if (huyDFTRead) copyEnc.copyBufferToBuffer(huyDFTBuf, 0, huyDFTRead, 0, huyBytes);
    if (volDFTRead) copyEnc.copyBufferToBuffer(volDFTBuf, 0, volDFTRead, 0, volBytes);
    device.queue.submit([copyEnc.finish()]);

    const maps = [portVIRead.mapAsync(GPUMapMode.READ, 0, actualSteps * 2 * numPorts * 4)];
    if (huyDFTRead) maps.push(huyDFTRead.mapAsync(GPUMapMode.READ, 0, huyBytes));
    if (volDFTRead) maps.push(volDFTRead.mapAsync(GPUMapMode.READ, 0, volBytes));
    await Promise.all(maps);

    const portVI = new Float32Array(portVIRead.getMappedRange(0, actualSteps * 2 * numPorts * 4)).slice();
    portVIRead.unmap();
    let huyDFT = null, volDFT = null;
    if (huyDFTRead) {
      huyDFT = new Float32Array(huyDFTRead.getMappedRange(0, huyBytes)).slice();
      huyDFTRead.unmap();
    }
    if (volDFTRead) {
      volDFT = new Float32Array(volDFTRead.getMappedRange(0, volBytes)).slice();
      volDFTRead.unmap();
    }
    return {portVI, huyDFT, volDFT, steps: actualSteps, dt, pulse};
  } finally {
    gridCfgBuf.destroy(); pmlTblBuf.destroy(); dftCfgBuf.destroy(); dynBuf.destroy();
    EBuf.destroy(); HBuf.destroy(); CaBuf.destroy(); CbBuf.destroy();
    psiHBuf.destroy(); psiEBuf.destroy(); portBuf.destroy(); edgeBuf.destroy(); adjBuf.destroy();
    portVIBuf.destroy(); portVIRead.destroy(); huyFaceBuf.destroy();
    huyDFTBuf.destroy(); huyDFTRead?.destroy(); volDFTBuf.destroy(); volDFTRead?.destroy();
  }
}

// Run GPU NTFF on superposed complex Huygens surface DFT for sphere + extra target directions.
async function runNTFFGPU(device, model, pipes, superposedHuyDFT, ffGHz, dirs) {
  const nFaces = model.huyFaces.length, nDirs = dirs.length, nFreqs = ffGHz.length;
  if (!nFaces || !nDirs || !nFreqs) return new Float32Array(0);
  const cfgData = new ArrayBuffer(80);
  new Uint32Array(cfgData, 0, 4).set([nFaces, nDirs, nFreqs, 0]);
  const kv = new Float32Array(cfgData, 16, 16);
  for (let i = 0; i < nFreqs; i++) kv[i] = (2 * Math.PI * ffGHz[i] * 1e9) / C0;

  const geomData = new ArrayBuffer(nFaces * 32);
  for (let i = 0; i < nFaces; i++) {
    const f = model.huyFaces[i];
    new Float32Array(geomData, i * 32, 4).set([f.rx, f.ry, f.rz, f.area]);
    new Uint32Array(geomData, i * 32 + 16, 4).set([f.faceCode, 0, 0, 0]);
  }
  const dirData = new Float32Array(nDirs * 12);
  for (let i = 0; i < nDirs; i++) {
    const d = dirs[i];
    dirData.set([d.rHat[0], d.rHat[1], d.rHat[2], 0], i * 12);
    dirData.set([d.thHat[0], d.thHat[1], d.thHat[2], 0], i * 12 + 4);
    dirData.set([d.phHat[0], d.phHat[1], d.phHat[2], 0], i * 12 + 8);
  }

  const outBytes = nFreqs * nDirs * 16;
  const cfgBuf  = device.createBuffer({label: 'RF ntff cfg', size: 80, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
  const geomBuf = device.createBuffer({label: 'RF ntff geom', size: geomData.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
  const huyBuf  = device.createBuffer({label: 'RF ntff huy', size: superposedHuyDFT.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
  const dirBuf  = device.createBuffer({label: 'RF ntff dirs', size: dirData.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
  const outBuf  = device.createBuffer({label: 'RF ntff out', size: outBytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC});
  const readBuf = device.createBuffer({label: 'RF ntff read', size: outBytes, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});

  try {
    device.queue.writeBuffer(cfgBuf, 0, cfgData);
    device.queue.writeBuffer(geomBuf, 0, geomData);
    device.queue.writeBuffer(huyBuf, 0, superposedHuyDFT);
    device.queue.writeBuffer(dirBuf, 0, dirData);
    const bg = device.createBindGroup({
      layout: pipes.ntffLayout,
      entries: [
        {binding: 0, resource: {buffer: cfgBuf}},
        {binding: 1, resource: {buffer: geomBuf}},
        {binding: 2, resource: {buffer: huyBuf}},
        {binding: 3, resource: {buffer: dirBuf}},
        {binding: 4, resource: {buffer: outBuf}}
      ]
    });
    const enc = device.createCommandEncoder();
    const pass = enc.beginComputePass();
    pass.setPipeline(pipes.evalNTFF);
    pass.setBindGroup(0, bg);
    pass.dispatchWorkgroups(Math.ceil((nDirs * nFreqs) / 64));
    pass.end();
    enc.copyBufferToBuffer(outBuf, 0, readBuf, 0, outBytes);
    device.queue.submit([enc.finish()]);
    await readBuf.mapAsync(GPUMapMode.READ, 0, outBytes);
    const res = new Float32Array(readBuf.getMappedRange(0, outBytes)).slice();
    readBuf.unmap();
    return res;
  } finally {
    cfgBuf.destroy(); geomBuf.destroy(); huyBuf.destroy(); dirBuf.destroy(); outBuf.destroy(); readBuf.destroy();
  }
}

// ---------- Complex Arithmetic & Exact Microwave Network Post-Processing ----------

const cAdd = (a, b) => [a[0] + b[0], a[1] + b[1]];
const cSub = (a, b) => [a[0] - b[0], a[1] - b[1]];
const cMul = (a, b) => [a[0]*b[0] - a[1]*b[1], a[0]*b[1] + a[1]*b[0]];
const cDiv = (a, b) => {
  const d = b[0]*b[0] + b[1]*b[1];
  if (d < 1e-30) return [0, 0];
  return [(a[0]*b[0] + a[1]*b[1]) / d, (a[1]*b[0] - a[0]*b[1]) / d];
};
const cConj = a => [a[0], -a[1]];
const cAbs2 = a => a[0]*a[0] + a[1]*a[1];
const cAbs = a => Math.hypot(a[0], a[1]);
const cScale = (a, s) => [a[0]*s, a[1]*s];
const toDb = p => 10 * Math.log10(Math.max(1e-12, p));
const magToDb = m => 20 * Math.log10(Math.max(1e-6, m));

// Exact Float64 DFT of port V(n+1) and I(n+0.5) time series at arbitrary frequencies (GHz).
// Uses true timestamps tV = (n+1)*dt, tI = (n+0.5)*dt -> zero half-step phase skew!
export function dftPortTimeSeries(portVI, steps, numPorts, dt, freqsGHz) {
  const nF = freqsGHz.length;
  const V = Array.from({length: numPorts}, () => Array.from({length: nF}, () => [0, 0]));
  const I = Array.from({length: numPorts}, () => Array.from({length: nF}, () => [0, 0]));
  const omegas = freqsGHz.map(g => 2 * Math.PI * g * 1e9);
  for (let fk = 0; fk < nF; fk++) {
    const om = omegas[fk];
    const cosStep = Math.cos(om * dt), sinStep = Math.sin(om * dt);
    // Start at n=0: tV = dt, tI = 0.5*dt
    let cV = Math.cos(om * dt), sV = -Math.sin(om * dt);
    let cI = Math.cos(0.5 * om * dt), sI = -Math.sin(0.5 * om * dt);
    for (let n = 0; n < steps; n++) {
      const base = n * 2 * numPorts;
      for (let p = 0; p < numPorts; p++) {
        const vn = portVI[base + 2 * p];
        const in_ = portVI[base + 2 * p + 1];
        V[p][fk][0] += vn * cV; V[p][fk][1] += vn * sV;
        I[p][fk][0] += in_ * cI; I[p][fk][1] += in_ * sI;
      }
      // Advance exp(-j*om*t) by exp(-j*om*dt)
      const ncV = cV * cosStep + sV * sinStep;
      const nsV = sV * cosStep - cV * sinStep;
      cV = ncV; sV = nsV;
      const ncI = cI * cosStep + sI * sinStep;
      const nsI = sI * cosStep - cI * sinStep;
      cI = ncI; sI = nsI;
    }
    // Scale by dt for physical Fourier transform units (V*s, A*s)
    for (let p = 0; p < numPorts; p++) {
      V[p][fk][0] *= dt; V[p][fk][1] *= dt;
      I[p][fk][0] *= dt; I[p][fk][1] *= dt;
    }
  }
  return {V, I};
}

// Extract exact power-wave S-parameters and input impedance from per-TX-run port (V, I) DFTs.
// Convention:
//   a_i = (V_i + Z0_i * I_i) / (2 * sqrt(Z0_i))
//   b_i = (V_i - Z0_i * I_i) / (2 * sqrt(Z0_i))
// When port k is excited and all other ports j != k are passively terminated in Z0_j:
//   a_j = 0 for j != k (except numerical residual), S_jk = b_j / a_k, Z_in,k = V_k / I_k.
export function extractPortSParams(portSpecs, txRuns, freqsGHz, dftKey = 'dft') {
  const numPorts = portSpecs.length, nF = freqsGHz.length;
  // S[rowPort][colRun][fk] = [re, im]
  const S = Array.from({length: numPorts}, () => Array.from({length: txRuns.length}, () => Array.from({length: nF}, () => [0, 0])));
  const Z = Array.from({length: txRuns.length}, () => Array.from({length: nF}, () => [50, 0]));
  const aExc = Array.from({length: txRuns.length}, () => Array.from({length: nF}, () => [1, 0]));
  const s11Db = Array.from({length: txRuns.length}, () => new Float64Array(nF));
  const vswr = Array.from({length: txRuns.length}, () => new Float64Array(nF));

  for (let ri = 0; ri < txRuns.length; ri++) {
    const run = txRuns[ri], pk = run.portIndex;
    const dft = run[dftKey];
    const Zk = portSpecs[pk].Z0, inv2SqrtZk = 0.5 / Math.sqrt(Zk);
    for (let fk = 0; fk < nF; fk++) {
      const Vk = dft.V[pk][fk], Ik = dft.I[pk][fk];
      const ak = cScale(cAdd(Vk, cScale(Ik, Zk)), inv2SqrtZk);
      aExc[ri][fk] = ak;
      Z[ri][fk] = cAbs2(Ik) > 1e-30 ? cDiv(Vk, Ik) : [1e6, 0];
      for (let pi = 0; pi < numPorts; pi++) {
        const Zi = portSpecs[pi].Z0, inv2SqrtZi = 0.5 / Math.sqrt(Zi);
        const Vi = dft.V[pi][fk], Ii = dft.I[pi][fk];
        const bi = cScale(cSub(Vi, cScale(Ii, Zi)), inv2SqrtZi);
        // For passive RX port pi != pk, current Ii flows OUT of the port into the field,
        // so into the load is -Ii, hence outgoing wave into port pi is b_i = (V_i - Z0_i * I_i)/(2*sqrt(Z0_i))
        // wait: check passive port! In a passive port with load resistance Z0_i:
        // V_i = -Z0_i * I_i (since I_i is defined leaving port into space, so current into load is -I_i -> V = (-I_i)*Z0_i)!
        // Plug V_i = -Z0_i * I_i into a_i and b_i:
        //   a_i = (V_i + Z0_i * I_i) / (2*sqrt(Z0_i)) = 0!
        //   b_i = (V_i - Z0_i * I_i) / (2*sqrt(Z0_i)) = V_i / sqrt(Z0_i)!
        // And power delivered into passive load Z0_i is:
        //   P_load = 0.5 * |V_i|^2 / Z0_i = 0.5 * |b_i|^2!
        // EXACT!
        S[pi][ri][fk] = cAbs2(ak) > 1e-30 ? cDiv(bi, ak) : [0, 0];
      }
      const gMag = clamp(cAbs(S[pk][ri][fk]), 0, 0.999999);
      s11Db[ri][fk] = magToDb(gMag);
      vswr[ri][fk] = (1 + gMag) / Math.max(1e-6, 1 - gMag);
    }
  }
  return {S, Z, aExc, s11Db, vswr};
}

// Compute exact received power at a passive/loaded RX port given incident wave b_rx (with Z0 termination),
// self-reflection S_rr (if available, else 0), reference impedance Z0, and arbitrary complex load Z_L = R_L + j*X_L.
//   Gamma_L = (Z_L - Z0) / (Z_L + Z0)
//   Delivered load power: P_rx = 0.5 * (1 - |Gamma_L|^2) * |b_rx|^2 / |1 - S_rr * Gamma_L|^2
export function evaluateLoadedRxPower(bRx, Z0, matching, loadR, loadX, sRR = [0, 0]) {
  const b2 = cAbs2(bRx);
  if (matching) return 0.5 * b2; // Z_L = Z0 -> Gamma_L = 0
  const ZL = [Math.max(1e-6, loadR), loadX];
  const gammaL = cDiv(cSub(ZL, [Z0, 0]), cAdd(ZL, [Z0, 0]));
  const g2 = Math.min(1, cAbs2(gammaL));
  const denom = cSub([1, 0], cMul(sRR, gammaL));
  return (0.5 * (1 - g2) * b2) / Math.max(1e-18, cAbs2(denom));
}

// Compute exact total radiated power through the closed Huygens box via Poynting flux integral:
//   P_rad(f) = 0.5 * Re( sum_faces (E x H*) . nHat * dS )
export function computeHuygensRadiatedPower(huyFaces, superposedHuyDFT, nFreqs) {
  const nFaces = huyFaces.length;
  const pRad = new Float64Array(nFreqs);
  for (let fk = 0; fk < nFreqs; fk++) {
    let sum = 0;
    for (let fi = 0; fi < nFaces; fi++) {
      const f = huyFaces[fi];
      const base = (fk * nFaces + fi) * 8;
      // [Et1_re, Et1_im, Et2_re, Et2_im, Ht1_re, Ht1_im, Ht2_re, Ht2_im]
      const et1R = superposedHuyDFT[base],     et1I = superposedHuyDFT[base + 1];
      const et2R = superposedHuyDFT[base + 2], et2I = superposedHuyDFT[base + 3];
      const ht1R = superposedHuyDFT[base + 4], ht1I = superposedHuyDFT[base + 5];
      const ht2R = superposedHuyDFT[base + 6], ht2I = superposedHuyDFT[base + 7];
      // (E x H*) . (t1 x t2) = Et1 * Ht2* - Et2 * Ht1*
      // Re(Et1 * Ht2* - Et2 * Ht1*) = (et1R*ht2R + et1I*ht2I) - (et2R*ht1R + et2I*ht1I)
      const reFlux = (et1R * ht2R + et1I * ht2I) - (et2R * ht1R + et2I * ht1I);
      const s = (f.faceCode & 1) ? 1.0 : -1.0; // outward normal sign relative to (t1 x t2)
      sum += 0.5 * s * reFlux * f.area;
    }
    pRad[fk] = Math.max(0, sum);
  }
  return pRad;
}

// Generate spherical sampling grid (nTheta x nPhi) for 3D far-field radiation pattern in grid coordinates.
function makeSphereDirections(nTheta = 19, nPhi = 36) {
  const dirs = [];
  for (let it = 0; it < nTheta; it++) {
    const theta = (it / (nTheta - 1)) * Math.PI;
    const st = Math.sin(theta), ct = Math.cos(theta);
    for (let ip = 0; ip < nPhi; ip++) {
      const phi = (ip / nPhi) * 2 * Math.PI;
      const sp = Math.sin(phi), cp = Math.cos(phi);
      // Grid-space spherical basis (polar axis +Y so elevation is intuitive in Y-up Frame!)
      // rHat = (sin(th)*cos(ph), cos(th), sin(th)*sin(ph))
      // thHat = d(rHat)/d(th) = (cos(th)*cos(ph), -sin(th), cos(th)*sin(ph))
      // phHat = (-sin(ph), 0, cos(ph))
      // Verify right-handed: rHat x thHat = (sin(th)*sin(ph)*(-sin(th)) - cos(th)*cos(th)*sin(ph)... wait:
      // Let's check: rHat x thHat:
      //   x = ct*(ct*sp) - st*sp*(-st) = (ct^2 + st^2)*sp = +sp
      //   y = st*sp*(ct*cp) - st*cp*(ct*sp) = 0
      //   z = st*cp*(-st) - ct*(ct*cp) = -cp
      // So rHat x thHat = (+sin(ph), 0, -cos(ph))! Set phHat = (+sin(ph), 0, -cos(ph)) so (rHat, thHat, phHat) is EXACTLY right-handed!
      dirs.push({
        theta, phi,
        rHat:  [st * cp, ct, st * sp],
        thHat: [ct * cp, -st, ct * sp],
        phHat: [sp, 0, -cp]
      });
    }
  }
  return {dirs, nTheta, nPhi};
}

// Evaluate polarization power fraction from complex (Eth, Eph) in a given direction.
export function polarizationPower(eth, eph, pol, linAngleDeg = 0, localLinVec = null, dir = null) {
  const pTot = cAbs2(eth) + cAbs2(eph);
  if (pTot <= 1e-30) return {pMatch: 0, pTot: 0, ratio: 0};
  if (pol === 'Any') return {pMatch: pTot, pTot, ratio: 1};
  if (pol === 'RHCP') {
    // E_rhcp = (Eth + j * Eph) / sqrt(2)
    const re = (eth[0] - eph[1]) * Math.SQRT1_2;
    const im = (eth[1] + eph[0]) * Math.SQRT1_2;
    const pm = re * re + im * im;
    return {pMatch: pm, pTot, ratio: pm / pTot};
  }
  if (pol === 'LHCP') {
    // E_lhcp = (Eth - j * Eph) / sqrt(2)
    const re = (eth[0] + eph[1]) * Math.SQRT1_2;
    const im = (eth[1] - eph[0]) * Math.SQRT1_2;
    const pm = re * re + im * im;
    return {pMatch: pm, pTot, ratio: pm / pTot};
  }
  // Linear polarization at linAngleDeg (or projected Target local vector)
  let cA = Math.cos((linAngleDeg * Math.PI) / 180);
  let sA = Math.sin((linAngleDeg * Math.PI) / 180);
  if (localLinVec && dir) {
    const pTh = dot3(localLinVec, dir.thHat), pPh = dot3(localLinVec, dir.phHat);
    const pl = Math.hypot(pTh, pPh);
    if (pl > 1e-6) { cA = pTh / pl; sA = pPh / pl; }
  }
  const re = eth[0] * cA + eph[0] * sA;
  const im = eth[1] * cA + eph[1] * sA;
  const pm = re * re + im * im;
  return {pMatch: pm, pTot, ratio: pm / pTot};
}

// Superpose multi-TX runs into unified physical SI results (S-matrix, Z, VSWR, RX powers, NTFF 3D pattern,
// Target & Avoid metrics, and per-volume-frequency complex E/H + surface current |Js| + Poynting |S|).
async function evaluateFullRFResults(device, model, pipes, txRuns, checkCurrent) {
  const fp = model.freqPlan;
  const numPorts = model.portSpecs.length;
  const nSweep = fp.sweepGHz.length, nFf = fp.ffGHz.length, nVol = fp.volGHz.length;
  const nHuy = model.huyFaces.length, intCount = model.domain.count;

  // 1. High-resolution port DFTs (65+ freqs) + exact multi-port S-matrix & Z(f)
  for (const run of txRuns) {
    run.dft = dftPortTimeSeries(run.portVI, run.steps, numPorts, run.dt, fp.sweepGHz);
    run.dftFf = dftPortTimeSeries(run.portVI, run.steps, numPorts, run.dt, fp.ffGHz);
    run.dftVol = dftPortTimeSeries(run.portVI, run.steps, numPorts, run.dt, fp.volGHz);
  }
  const spSweep = extractPortSParams(model.portSpecs, txRuns, fp.sweepGHz, 'dft');
  const spFf = extractPortSParams(model.portSpecs, txRuns, fp.ffGHz, 'dftFf');
  const spVol = extractPortSParams(model.portSpecs, txRuns, fp.volGHz, 'dftVol');

  // Compute physical TX drive weights alpha_k(f) = sqrt(2 * P_k) * exp(j*phase_k) / a_k(f)
  let totalAvailPowerW = 0;
  const txWeights = (sp, nF) => {
    const W = Array.from({length: txRuns.length}, () => Array.from({length: nF}, () => [0, 0]));
    for (let ri = 0; ri < txRuns.length; ri++) {
      const ps = model.portSpecs[txRuns[ri].portIndex];
      const P = Math.max(0, ps.params.Power);
      const ph = (ps.params.Phase * Math.PI) / 180;
      const targetA = [Math.sqrt(2 * P) * Math.cos(ph), Math.sqrt(2 * P) * Math.sin(ph)];
      for (let fk = 0; fk < nF; fk++) {
        const ak = sp.aExc[ri][fk];
        W[ri][fk] = cAbs2(ak) > 1e-30 ? cDiv(targetA, ak) : [0, 0];
      }
    }
    return W;
  };
  for (const run of txRuns) totalAvailPowerW += Math.max(0, model.portSpecs[run.portIndex].params.Power);
  const effAvailPowerW = Math.max(1e-12, totalAvailPowerW);

  const wSweep = txWeights(spSweep, nSweep);
  const wFf = txWeights(spFf, nFf);
  const wVol = txWeights(spVol, nVol);

  // Active total accepted power & loaded RX powers across sweep frequencies
  const pAccSweep = new Float64Array(nSweep);
  const rxPowerSweep = Array.from({length: numPorts}, () => new Float64Array(nSweep));
  const s21DbSweep = new Float64Array(nSweep).fill(NaN);
  let primaryRxIdx = -1;
  for (let p = 0; p < numPorts; p++) {
    if (model.portSpecs[p].params.RX && (primaryRxIdx < 0 || !model.portSpecs[p].params.TX)) primaryRxIdx = p;
  }
  // If multiple ports exist and none marked RX, pick 2nd port for S21 display
  if (primaryRxIdx < 0 && numPorts >= 2) primaryRxIdx = 1;

  for (let fk = 0; fk < nSweep; fk++) {
    let pAcc = 0;
    for (let pi = 0; pi < numPorts; pi++) {
      const ps = model.portSpecs[pi];
      let bTot = [0, 0], vTot = [0, 0], iTot = [0, 0];
      for (let ri = 0; ri < txRuns.length; ri++) {
        const w = wSweep[ri][fk];
        const aTarget = cMul(w, spSweep.aExc[ri][fk]);
        bTot = cAdd(bTot, cMul(spSweep.S[pi][ri][fk], aTarget));
        vTot = cAdd(vTot, cMul(w, txRuns[ri].dft.V[pi][fk]));
        iTot = cAdd(iTot, cMul(w, txRuns[ri].dft.I[pi][fk]));
      }
      if (ps.params.TX) {
        pAcc += 0.5 * (vTot[0]*iTot[0] + vTot[1]*iTot[1]);
      }
      if (ps.params.RX) {
        // Find self S_pp if this port also ran as TX
        const selfRun = txRuns.findIndex(r => r.portIndex === pi);
        const sRR = selfRun >= 0 ? spSweep.S[pi][selfRun][fk] : [0, 0];
        rxPowerSweep[pi][fk] = evaluateLoadedRxPower(bTot, ps.Z0, ps.params.Matching, ps.params['Load resistance'], ps.params['Load reactance'], sRR);
      }
    }
    pAccSweep[fk] = Math.max(0, pAcc);
    if (primaryRxIdx >= 0 && txRuns.length > 0 && primaryRxIdx !== txRuns[0].portIndex) {
      s21DbSweep[fk] = magToDb(cAbs(spSweep.S[primaryRxIdx][0][fk]));
    }
  }

  // 2. Superpose Huygens DFT in physical SI units & evaluate NTFF on GPU
  const supHuy = new Float32Array(nFf * nHuy * 8);
  const pAccFf = new Float64Array(nFf);
  for (let fk = 0; fk < nFf; fk++) {
    let pAcc = 0;
    for (let ri = 0; ri < txRuns.length; ri++) {
      const w = wFf[ri][fk];
      const wR = w[0], wI = w[1];
      const src = txRuns[ri].huyDFT;
      const pk = txRuns[ri].portIndex;
      const v = cMul(w, txRuns[ri].dftFf.V[pk][fk]);
      const i_ = cMul(w, txRuns[ri].dftFf.I[pk][fk]);
      pAcc += 0.5 * (v[0]*i_[0] + v[1]*i_[1]);
      if (!src) continue;
      // Scale by dt because GPU DFT accumulated sum(E * exp(-j*om*t) * dftStride) without dt!
      const dtScale = txRuns[ri].dt;
      const aR = wR * dtScale, aI = wI * dtScale;
      const fOff = fk * nHuy * 8;
      for (let q = 0; q < nHuy * 8; q += 2) {
        const sr = src[fOff + q], si = src[fOff + q + 1];
        supHuy[fOff + q]     += aR * sr - aI * si;
        supHuy[fOff + q + 1] += aR * si + aI * sr;
      }
    }
    pAccFf[fk] = Math.max(0, pAcc);
  }

  const pRadFf = computeHuygensRadiatedPower(model.huyFaces, supHuy, nFf);
  const sphere = makeSphereDirections(19, 36);
  // Append far-field directions toward any Target objects located outside the near-field box
  const domCenterWorldMm = gridPointToWorldMm(model.domain, model.huyCenterGrid[0], model.huyCenterGrid[1], model.huyCenterGrid[2]);
  const targetDirIndices = [];
  const allDirs = sphere.dirs.slice();
  for (const tgt of model.targets) {
    if (tgt.insideDomain) { targetDirIndices.push(-1); continue; }
    const dvWorld = sub3(tgt.worldCenterMm, domCenterWorldMm);
    const dvGrid = worldVecToGrid(model.domain, dvWorld);
    const dist = len3(dvGrid);
    if (dist < 1e-6) { targetDirIndices.push(-1); continue; }
    const rHat = scale3(dvGrid, 1 / dist);
    const up = Math.abs(rHat[1]) < 0.95 ? [0, 1, 0] : [1, 0, 0];
    const phRaw = cross3(up, rHat), phLen = len3(phRaw) || 1;
    const phHat = scale3(phRaw, 1 / phLen);
    const thHat = cross3(phHat, rHat);
    targetDirIndices.push(allDirs.length);
    allDirs.push({rHat, thHat, phHat, distM: dist * MM_TO_M});
  }

  checkCurrent?.();
  const farRaw = await runNTFFGPU(device, model, pipes, supHuy, fp.ffGHz, allDirs);
  const nDirs = allDirs.length;
  const nSphere = sphere.dirs.length;

  // Per-frequency far-field summaries & 3D radiation pattern data
  const ffResults = [];
  for (let fk = 0; fk < nFf; fk++) {
    const U = new Float32Array(nSphere);
    const gainLin = new Float32Array(nSphere);
    const gainDbi = new Float32Array(nSphere);
    let maxU = 0, pRadSphere = 0;
    const dTh = Math.PI / (sphere.nTheta - 1);
    const dPh = (2 * Math.PI) / sphere.nPhi;
    for (let di = 0; di < nSphere; di++) {
      const off = (fk * nDirs + di) * 4;
      const e2 = farRaw[off]*farRaw[off] + farRaw[off+1]*farRaw[off+1] + farRaw[off+2]*farRaw[off+2] + farRaw[off+3]*farRaw[off+3];
      const uVal = e2 / (2 * ETA0); // Radiation intensity U(theta, phi) in W/sr
      U[di] = uVal;
      if (uVal > maxU) maxU = uVal;
      const st = Math.sin(sphere.dirs[di].theta);
      pRadSphere += uVal * st * dTh * dPh;
    }
    const pRad = pRadFf[fk] > 1e-18 ? pRadFf[fk] : pRadSphere;
    const pAcc = Math.max(pRad, pAccFf[fk]);
    const radEff = pAcc > 1e-18 ? clamp(pRad / pAcc, 0, 1) : 0;
    const totEff = clamp(pRad / effAvailPowerW, 0, 1);
    const peakDirectivity = pRad > 1e-18 ? (4 * Math.PI * maxU) / pRad : 0;
    const peakGainLin = (4 * Math.PI * maxU) / effAvailPowerW;
    const peakDirDbi = peakDirectivity > 1e-9 ? 10 * Math.log10(peakDirectivity) : -60;
    const peakGainDbi = peakGainLin > 1e-9 ? 10 * Math.log10(peakGainLin) : -60;
    for (let di = 0; di < nSphere; di++) {
      const g = (4 * Math.PI * U[di]) / effAvailPowerW;
      gainLin[di] = g;
      gainDbi[di] = g > 1e-6 ? 10 * Math.log10(g) : -60;
    }
    // Far-field target evaluation (for targets outside near-field box)
    const farTargets = [];
    for (let ti = 0; ti < model.targets.length; ti++) {
      const di = targetDirIndices[ti];
      if (di < 0) continue;
      const tgt = model.targets[ti];
      const off = (fk * nDirs + di) * 4;
      const eth = [farRaw[off], farRaw[off+1]], eph = [farRaw[off+2], farRaw[off+3]];
      const linVec = worldVecToGrid(model.domain, tgt.linAxisWorld);
      const pol = polarizationPower(eth, eph, tgt.params.Polarization, tgt.params['Linear angle'], linVec, allDirs[di]);
      const uTot = pol.pTot / (2 * ETA0);
      const uPol = pol.pMatch / (2 * ETA0);
      const gTotDbi = (4 * Math.PI * uTot / effAvailPowerW) > 1e-9 ? 10 * Math.log10(4 * Math.PI * uTot / effAvailPowerW) : -60;
      const gPolDbi = (4 * Math.PI * uPol / effAvailPowerW) > 1e-9 ? 10 * Math.log10(4 * Math.PI * uPol / effAvailPowerW) : -60;
      const distM = Math.max(0.01, allDirs[di].distM);
      const sDensityWm2 = uPol / (distM * distM);
      farTargets.push({
        hash: tgt.hash, name: tgt.name, mode: 'far-field',
        gainDbi: gTotDbi, polGainDbi: gPolDbi,
        polPurityPct: pol.ratio * 100,
        powerDensityWm2: sDensityWm2,
        avgEM: Math.sqrt(2 * ETA0 * sDensityWm2)
      });
    }
    ffResults.push({
      freqGHz: fp.ffGHz[fk], pRadW: pRad, pAccW: pAcc,
      radEffPct: radEff * 100, totEffPct: totEff * 100,
      peakDirectivityDbi: peakDirDbi, peakGainDbi, peakGainLin,
      U, gainLin, gainDbi, farTargets
    });
  }

  // 3. Superpose 3D Volume DFT in physical SI units & compute |E|, |H|, |S|, |Js|, Target/Avoid near-field metrics
  const volFields = [];
  const [nx, ny, nz] = model.domain.cells;
  const cellVol = model.domain.spacingM[0] * model.domain.spacingM[1] * model.domain.spacingM[2];
  const cellIdx = (x, y, z) => x + nx * (y + ny * z);

  for (let fk = 0; fk < nVol; fk++) {
    const Ere = new Float32Array(intCount * 3), Eim = new Float32Array(intCount * 3);
    const Hre = new Float32Array(intCount * 3), Him = new Float32Array(intCount * 3);
    for (let ri = 0; ri < txRuns.length; ri++) {
      const src = txRuns[ri].volDFT;
      if (!src) continue;
      const w = wVol[ri][fk];
      const dtScale = txRuns[ri].dt;
      const aR = w[0] * dtScale, aI = w[1] * dtScale;
      const fBase = fk * intCount * 16;
      for (let c = 0; c < intCount; c++) {
        const s0 = fBase + c * 16;
        const d0 = c * 3;
        for (let k = 0; k < 3; k++) {
          const er = src[s0 + k], ei = src[s0 + 4 + k];
          const hr = src[s0 + 8 + k], hi = src[s0 + 12 + k];
          Ere[d0 + k] += aR * er - aI * ei;
          Eim[d0 + k] += aR * ei + aI * er;
          Hre[d0 + k] += aR * hr - aI * hi;
          Him[d0 + k] += aR * hi + aI * hr;
        }
      }
    }

    const Emag = new Float32Array(intCount);
    const Hmag = new Float32Array(intCount);
    const Smag = new Float32Array(intCount);
    const Jsmag = new Float32Array(intCount);
    const EdomRe = new Float32Array(intCount);
    const EdomIm = new Float32Array(intCount);
    let maxE = 0, maxH = 0, maxS = 0, maxJs = 0;

    // Dominant polarization axis for signed instantaneous wave Re(E * exp(j*phi)) visualization
    const domAxis = model.portSpecs[0]?.pAxis ?? 0;

    for (let c = 0; c < intCount; c++) {
      const d0 = c * 3;
      const exR = Ere[d0], exI = Eim[d0], eyR = Ere[d0+1], eyI = Eim[d0+1], ezR = Ere[d0+2], ezI = Eim[d0+2];
      const hxR = Hre[d0], hxI = Him[d0], hyR = Hre[d0+1], hyI = Him[d0+1], hzR = Hre[d0+2], hzI = Him[d0+2];
      const em = Math.sqrt(exR*exR + exI*exI + eyR*eyR + eyI*eyI + ezR*ezR + ezI*ezI);
      const hm = Math.sqrt(hxR*hxR + hxI*hxI + hyR*hyR + hyI*hyI + hzR*hzR + hzI*hzI);
      // Time-averaged Poynting vector S = 0.5 * Re(E x H*)
      const sx = 0.5 * ((eyR*hzR + eyI*hzI) - (ezR*hyR + ezI*hyI));
      const sy = 0.5 * ((ezR*hxR + ezI*hxI) - (exR*hzR + exI*hzI));
      const sz = 0.5 * ((exR*hyR + exI*hyI) - (eyR*hxR + eyI*hxI));
      const sm = Math.hypot(sx, sy, sz);
      Emag[c] = em; Hmag[c] = hm; Smag[c] = sm;
      EdomRe[c] = Ere[d0 + domAxis]; EdomIm[c] = Eim[d0 + domAxis];
      if (!model.cellIsMetal[c]) {
        if (em > maxE) maxE = em;
        if (hm > maxH) maxH = hm;
        if (sm > maxS) maxS = sm;
      }
    }

    // Surface current density |Js| = |nHat x H| on metal boundary cells from adjacent non-metal H-field
    for (let iz = 0; iz < nz; iz++) for (let iy = 0; iy < ny; iy++) for (let ix = 0; ix < nx; ix++) {
      const c = cellIdx(ix, iy, iz);
      if (!model.cellIsMetal[c]) continue;
      let js = 0, nbrs = 0;
      const checkN = (x, y, z, ax) => {
        if (x < 0 || x >= nx || y < 0 || y >= ny || z < 0 || z >= nz) return;
        const nc = cellIdx(x, y, z);
        if (model.cellIsMetal[nc]) return;
        const d0 = nc * 3;
        // Tangential H components perpendicular to axis ax give |n x H|
        const a1 = (ax + 1) % 3, a2 = (ax + 2) % 3;
        const ht = Math.sqrt(
          Hre[d0+a1]*Hre[d0+a1] + Him[d0+a1]*Him[d0+a1] +
          Hre[d0+a2]*Hre[d0+a2] + Him[d0+a2]*Him[d0+a2]
        );
        js += ht; nbrs++;
      };
      checkN(ix-1, iy, iz, 0); checkN(ix+1, iy, iz, 0);
      checkN(ix, iy-1, iz, 1); checkN(ix, iy+1, iz, 1);
      checkN(ix, iy, iz-1, 2); checkN(ix, iy, iz+1, 2);
      if (nbrs > 0) {
        js /= nbrs;
        Jsmag[c] = js;
        if (js > maxJs) maxJs = js;
      }
    }

    // Near-field Target & Avoid metrics
    const nearTargets = [];
    for (let ti = 0; ti < model.targets.length; ti++) {
      const tgt = model.targets[ti];
      if (!tgt.insideDomain) continue;
      let sumE2 = 0, sumPolE2 = 0, sumS = 0, minE = Infinity, maxET = 0, cnt = 0;
      const linG = worldVecToGrid(model.domain, tgt.linAxisWorld);
      const linLen = len3(linG) || 1;
      const uLin = scale3(linG, 1 / linLen);
      const pol = tgt.params.Polarization;
      for (let c = 0; c < intCount; c++) {
        if (model.cellTargetIdx[c] !== ti) continue;
        const d0 = c * 3;
        const e2 = Emag[c] * Emag[c];
        sumE2 += e2; sumS += Smag[c];
        if (Emag[c] < minE) minE = Emag[c];
        if (Emag[c] > maxET) maxET = Emag[c];
        if (pol === 'Linear') {
          const re = Ere[d0]*uLin[0] + Ere[d0+1]*uLin[1] + Ere[d0+2]*uLin[2];
          const im = Eim[d0]*uLin[0] + Eim[d0+1]*uLin[1] + Eim[d0+2]*uLin[2];
          sumPolE2 += re*re + im*im;
        } else {
          sumPolE2 += e2;
        }
        cnt++;
      }
      if (cnt > 0) {
        const avgE = Math.sqrt(sumE2 / cnt);
        const avgS = sumS / cnt;
        nearTargets.push({
          hash: tgt.hash, name: tgt.name, mode: 'near-field',
          avgEM: avgE, minEM: minE, maxEM: maxET,
          uniformityPct: maxET > 1e-12 ? (minE / maxET) * 100 : 0,
          powerDensityWm2: avgS,
          polPurityPct: sumE2 > 1e-30 ? (sumPolE2 / sumE2) * 100 : 0,
          voxels: cnt
        });
      }
    }

    let avoidMaxE = 0, avoidSumE2 = 0, avoidCnt = 0;
    for (let c = 0; c < intCount; c++) {
      if (!model.cellAvoidMask[c]) continue;
      const e = Emag[c];
      if (e > avoidMaxE) avoidMaxE = e;
      avoidSumE2 += e * e;
      avoidCnt++;
    }
    const avoidSummary = avoidCnt > 0 ? {maxEM: avoidMaxE, rmsEM: Math.sqrt(avoidSumE2 / avoidCnt), voxels: avoidCnt} : null;

    volFields.push({
      freqGHz: fp.volGHz[fk],
      Ere, Eim, Hre, Him, Emag, Hmag, Smag, Jsmag, EdomRe, EdomIm,
      maxE, maxH, maxS, maxJs,
      nearTargets, avoidSummary
    });
  }

  // Pick best-matching default frequency (or band center)
  const bestS11Idx = (() => {
    if (!txRuns.length) return 0;
    let best = 0, bestVal = Infinity;
    for (let fk = 0; fk < nSweep; fk++) {
      if (spSweep.s11Db[0][fk] < bestVal) { bestVal = spSweep.s11Db[0][fk]; best = fk; }
    }
    return best;
  })();

  return {
    sweepGHz: fp.sweepGHz,
    sweepGap: fp.sweepGap,
    ffGHz: fp.ffGHz,
    volGHz: fp.volGHz,
    spSweep, spFf, spVol,
    txPortIndices: txRuns.map(r => r.portIndex),
    primaryRxIdx,
    totalAvailPowerW,
    pAccSweep, rxPowerSweep, s21DbSweep,
    bestResonanceGHz: fp.sweepGHz[bestS11Idx],
    bestS11Db: txRuns.length ? spSweep.s11Db[0][bestS11Idx] : null,
    sphere, ffResults, volFields,
    domCenterWorldMm,
    steps: txRuns[0]?.steps || 0
  };
}

// Helper: find nearest index in a sorted numeric array
function nearestIndex(arr, val) {
  if (!arr || !arr.length) return 0;
  let best = 0, bestD = Math.abs(arr[0] - val);
  for (let i = 1; i < arr.length; i++) {
    const d = Math.abs(arr[i] - val);
    if (d < bestD) { bestD = d; best = i; }
  }
  return best;
}

// ---------- RF Adjoint / Lorentz-Reciprocity Topology Optimization ----------

// Build cone sensitivity filter neighborhood (radius r = 1.5 voxels) over design cells.
function buildDesignFilter(domain, designCells, radius = 1.5) {
  const [nx, ny, nz] = domain.cells;
  const cellToDesign = new Int32Array(domain.count).fill(-1);
  for (let m = 0; m < designCells.length; m++) cellToDesign[designCells[m]] = m;
  const rInt = Math.ceil(radius);
  const nbrs = new Array(designCells.length);
  for (let m = 0; m < designCells.length; m++) {
    const c = designCells[m];
    const x = c % nx, y = Math.floor(c / nx) % ny, z = Math.floor(c / (nx * ny));
    const list = [];
    let wSum = 0;
    for (let dz = -rInt; dz <= rInt; dz++) {
      const nz1 = z + dz; if (nz1 < 0 || nz1 >= nz) continue;
      for (let dy = -rInt; dy <= rInt; dy++) {
        const ny1 = y + dy; if (ny1 < 0 || ny1 >= ny) continue;
        for (let dx = -rInt; dx <= rInt; dx++) {
          const nx1 = x + dx; if (nx1 < 0 || nx1 >= nx) continue;
          const dist = Math.hypot(dx, dy, dz);
          if (dist > radius) continue;
          const dm = cellToDesign[nx1 + nx * (ny1 + ny * nz1)];
          if (dm < 0) continue;
          const w = Math.max(0, radius - dist);
          list.push([dm, w]);
          wSum += w;
        }
      }
    }
    nbrs[m] = {list, invW: wSum > 0 ? 1 / wSum : 1};
  }
  return nbrs;
}

function applyDensityFilter(rho, nbrs) {
  const out = new Float32Array(rho.length);
  for (let m = 0; m < rho.length; m++) {
    let s = 0;
    for (const [j, w] of nbrs[m].list) s += w * rho[j];
    out[m] = s * nbrs[m].invW;
  }
  return out;
}

function projectHeaviside(rhoF, beta) {
  const out = new Float32Array(rhoF.length);
  const deriv = new Float32Array(rhoF.length);
  const th0 = Math.tanh(0.5 * beta);
  const inv2Th = 0.5 / Math.max(1e-9, th0);
  for (let m = 0; m < rhoF.length; m++) {
    const u = beta * (rhoF[m] - 0.5);
    const tu = Math.tanh(u);
    out[m] = (th0 + tu) * inv2Th;
    deriv[m] = beta * (1 - tu * tu) * inv2Th;
  }
  return {rhoP: out, deriv};
}

// Compute scalar RF optimization objective J (higher is better!) and exact Lorentz-reciprocity + adjoint sensitivities dJ/drhoP.
async function evaluateOptIteration(device, model, pipes, designCells, optMat, rhoP, optFreqsGHz, {checkCurrent, needGrad = true, maxSteps = 560}) {
  const {Ca, Cb} = assembleYeeCoefficients(
    model.domain, model.dt, model.cellEpsR, model.cellSigma, model.cellIsMetal, model.cellIsPec,
    model.portSpecs, designCells, rhoP, model.freqPlan.fCenterHz, optMat
  );
  const txIndices = [];
  for (let p = 0; p < model.portSpecs.length; p++) if (model.portSpecs[p].params.TX) txIndices.push(p);
  const rxIndices = [];
  for (let p = 0; p < model.portSpecs.length; p++) if (model.portSpecs[p].params.RX && !model.portSpecs[p].params.TX) rxIndices.push(p);

  const nOptF = optFreqsGHz.length;
  const intCount = model.domain.count;
  const cellVol = model.domain.spacingM[0] * model.domain.spacingM[1] * model.domain.spacingM[2];
  const isMetal = optMat.kind === 'metal';
  const pitchMin = Math.min(...model.domain.spacingM);
  const sigHi = isMetal ? (optMat.pec ? 2e5 : Math.min(2e5, conductorSheetSigma(optMat, model.freqPlan.fCenterHz, pitchMin))) : dielectricEffectiveSigma(optMat, model.freqPlan.fCenterHz);
  const sigLo = 0.05;
  const logRatio = Math.log(sigHi / sigLo);

  // Forward FDTD run for primary TX port(s)
  const fwdRuns = [];
  for (const pi of txIndices) {
    const r = await runFDTDPassGPU(device, model, pipes, {
      Ca, Cb, excitedPort: pi,
      ffGHz: null, volGHz: optFreqsGHz,
      maxSteps, checkCurrent
    });
    r.portIndex = pi;
    r.dft = dftPortTimeSeries(r.portVI, r.steps, model.portSpecs.length, r.dt, optFreqsGHz);
    fwdRuns.push(r);
  }
  const sp = extractPortSParams(model.portSpecs, fwdRuns, optFreqsGHz);

  // Evaluate objective J across optimization frequencies:
  //   - Maximize true radiated efficiency: (1 - |S11|^2) - P_loss_design / P_avail
  //     (prevents continuation from converging to a lossy 50-ohm absorber blob!)
  //   - If RX port exists: maximize |S21|^2 (transmission) -> weight 2.5 * |S21|^2
  //   - If near-field Target exists: maximize Target |E|^2
  //   - If Avoid exists: penalize Avoid |E|^2
  let J = 0;
  let meanS11Sq = 0, meanS21Sq = 0, targetScore = 0, avoidScore = 0;
  const hasNearTarget = model.targets.some(t => t.insideDomain);
  const hasAvoid = model.stats.avoidCount > 0;
  const dt1 = fwdRuns[0].dt;

  // Precompute per-design-cell conductivity at current rhoP for exact ohmic-loss evaluation
  const cellLossSig = new Float32Array(designCells.length);
  for (let m = 0; m < designCells.length; m++) {
    const r = clamp(rhoP[m], 0, 1);
    if (isMetal) {
      if (r >= 0.999) cellLossSig[m] = optMat.pec ? 0 : conductorSheetSigma(optMat, model.freqPlan.fCenterHz, pitchMin);
      else if (r <= 1e-4) cellLossSig[m] = 0;
      else cellLossSig[m] = sigLo * Math.pow(sigHi / sigLo, r) - sigLo;
    } else {
      cellLossSig[m] = sigHi * r;
    }
  }

  for (let fk = 0; fk < nOptF; fk++) {
    let s11Avg = 0;
    for (let ri = 0; ri < fwdRuns.length; ri++) s11Avg += cAbs2(sp.S[fwdRuns[ri].portIndex][ri][fk]);
    s11Avg /= Math.max(1, fwdRuns.length);
    meanS11Sq += s11Avg / nOptF;

    // Exact ohmic dissipation inside design space normalized by available TX power P_avail = 0.5*|a1|^2
    const src0 = fwdRuns[0].volDFT;
    const ak0 = sp.aExc[0][fk];
    const normInv2 = cAbs2(ak0) > 1e-30 ? (dt1 * dt1) / cAbs2(ak0) : 0;
    const fBase = fk * intCount * 16;
    let pLossFrac = 0;
    if (src0 && normInv2 > 0) {
      for (let m = 0; m < designCells.length; m++) {
        const sVal = cellLossSig[m];
        if (sVal <= 0) continue;
        const s0 = fBase + designCells[m] * 16;
        const e2 = src0[s0]*src0[s0] + src0[s0+1]*src0[s0+1] + src0[s0+2]*src0[s0+2] +
                   src0[s0+4]*src0[s0+4] + src0[s0+5]*src0[s0+5] + src0[s0+6]*src0[s0+6];
        pLossFrac += sVal * e2 * normInv2 * cellVol;
      }
    }
    const pAccFrac = Math.max(0, 1.0 - s11Avg);
    const pRadFrac = Math.max(0, pAccFrac - Math.min(pAccFrac, pLossFrac));
    J += pRadFrac / nOptF;

    if (rxIndices.length > 0) {
      let s21Avg = 0;
      for (const rx of rxIndices) s21Avg += cAbs2(sp.S[rx][0][fk]);
      s21Avg /= rxIndices.length;
      meanS21Sq += s21Avg / nOptF;
      J += (2.5 * s21Avg) / nOptF;
    }

    if (hasNearTarget || hasAvoid) {
      if (hasNearTarget) {
        let sumE2 = 0, cnt = 0;
        for (let c = 0; c < intCount; c++) {
          if (model.cellTargetIdx[c] < 0) continue;
          const s0 = fBase + c * 16;
          const e2 = (src0[s0]*src0[s0] + src0[s0+1]*src0[s0+1] + src0[s0+2]*src0[s0+2] +
                      src0[s0+4]*src0[s0+4] + src0[s0+5]*src0[s0+5] + src0[s0+6]*src0[s0+6]) * normInv2;
          sumE2 += e2; cnt++;
        }
        const tVal = cnt > 0 ? Math.log1p(sumE2 / cnt * 1e-3) : 0;
        targetScore += tVal / nOptF;
        J += (0.8 * tVal) / nOptF;
      }
      if (hasAvoid) {
        let sumA2 = 0, cnt = 0;
        for (let c = 0; c < intCount; c++) {
          if (!model.cellAvoidMask[c]) continue;
          const s0 = fBase + c * 16;
          const e2 = (src0[s0]*src0[s0] + src0[s0+1]*src0[s0+1] + src0[s0+2]*src0[s0+2] +
                      src0[s0+4]*src0[s0+4] + src0[s0+5]*src0[s0+5] + src0[s0+6]*src0[s0+6]) * normInv2;
          sumA2 += e2; cnt++;
        }
        const aVal = cnt > 0 ? Math.log1p(sumA2 / cnt * 1e-3) : 0;
        avoidScore += aVal / nOptF;
        J -= (0.6 * aVal) / nOptF;
      }
    }
  }

  if (!needGrad) return {J, meanS11Sq, meanS21Sq, targetScore, avoidScore};

  // Compute exact Lorentz-reciprocity + adjoint gradients dJ / d(rhoP[m])!
  const grad = new Float32Array(designCells.length);

  // Optional RX reciprocity pass for S21 sensitivity
  let rxRun = null;
  if (rxIndices.length > 0) {
    rxRun = await runFDTDPassGPU(device, model, pipes, {
      Ca, Cb, excitedPort: rxIndices[0],
      ffGHz: null, volGHz: optFreqsGHz,
      maxSteps, checkCurrent
    });
    rxRun.portIndex = rxIndices[0];
    rxRun.dft = dftPortTimeSeries(rxRun.portVI, rxRun.steps, model.portSpecs.length, rxRun.dt, optFreqsGHz);
  }

  // Optional Adjoint pass for near-field Target / Avoid distributed sources
  let adjRun = null;
  if (hasNearTarget || hasAvoid) {
    const adjSources = [];
    const fk0 = Math.floor(nOptF / 2);
    const omega0 = 2 * Math.PI * optFreqsGHz[fk0] * 1e9;
    const src = fwdRuns[0].volDFT;
    const fBase = fk0 * intCount * 16;
    const [nx, ny] = model.domain.cells;
    for (let c = 0; c < intCount; c++) {
      const isT = model.cellTargetIdx[c] >= 0;
      const isA = model.cellAvoidMask[c] !== 0;
      if (!isT && !isA) continue;
      const s0 = fBase + c * 16;
      // Adjoint source proportional to +E* for Target (maximize |E|^2), -E* for Avoid (minimize |E|^2)
      const w = isT ? 1.0 : -0.75;
      const ix = c % nx, iy = Math.floor(c / nx) % ny, iz = Math.floor(c / (nx * ny));
      adjSources.push({
        pi: ix + PML, pj: iy + PML, pk: iz + PML,
        jRe: [w * src[s0], w * src[s0+1], w * src[s0+2]],
        jIm: [-w * src[s0+4], -w * src[s0+5], -w * src[s0+6]],
        omega: omega0
      });
      if (adjSources.length >= 2048) break;
    }
    if (adjSources.length > 0) {
      adjRun = await runFDTDPassGPU(device, model, pipes, {
        Ca, Cb, excitedPort: -1, adjSources,
        ffGHz: null, volGHz: optFreqsGHz,
        maxSteps: Math.min(maxSteps, 480), checkCurrent
      });
    }
  }

  for (let fk = 0; fk < nOptF; fk++) {
    const om = 2 * Math.PI * optFreqsGHz[fk] * 1e9;
    const fBase = fk * intCount * 16;
    const e1Buf = fwdRuns[0].volDFT;
    const a1 = sp.aExc[0][fk];
    const a1Sq = cMul(a1, a1);
    const a1Abs2 = cAbs2(a1);
    const s11 = sp.S[fwdRuns[0].portIndex][0][fk];
    // For S11: dS11 / d(sigma + j*om*eps) = -1 / (2 * a1^2) * (E1 . E1) * dV
    // d(1 - |S11|^2) / d(sigma + j*om*eps) = Re( (conj(S11) / a1^2) * (E1 . E1) ) * dV
    const c11 = cAbs2(a1Sq) > 1e-30 ? cScale(cDiv(cConj(s11), a1Sq), (dt1 * dt1 * cellVol) / nOptF) : [0, 0];
    const lossScale = a1Abs2 > 1e-30 ? (dt1 * dt1 * cellVol) / (a1Abs2 * nOptF) : 0;

    let c21 = [0, 0], e2Buf = null;
    if (rxRun) {
      const rxP = rxIndices[0];
      const Zrx = model.portSpecs[rxP].Z0;
      const Vrx = rxRun.dft.V[rxP][fk], Irx = rxRun.dft.I[rxP][fk];
      const a2 = cScale(cAdd(Vrx, cScale(Irx, Zrx)), 0.5 / Math.sqrt(Zrx));
      const a12 = cMul(a1, a2);
      const s21 = sp.S[rxP][0][fk];
      // d(+2.5 * |S21|^2) / d(sigma + j*om*eps) = -2.5 * Re( (conj(S21) / (a1*a2)) * (E1 . E2) ) * dV
      if (cAbs2(a12) > 1e-30) {
        c21 = cScale(cDiv(cConj(s21), a12), (-2.5 * dt1 * rxRun.dt * cellVol) / nOptF);
        e2Buf = rxRun.volDFT;
      }
    }
    const eAdjBuf = adjRun?.volDFT || null;

    for (let m = 0; m < designCells.length; m++) {
      const c = designCells[m];
      const s0 = fBase + c * 16;
      const e1xR = e1Buf[s0], e1xI = e1Buf[s0+4];
      const e1yR = e1Buf[s0+1], e1yI = e1Buf[s0+5];
      const e1zR = e1Buf[s0+2], e1zI = e1Buf[s0+6];

      // E1 . E1 (bilinear complex dot without conjugation!)
      const dot11R = (e1xR*e1xR - e1xI*e1xI) + (e1yR*e1yR - e1yI*e1yI) + (e1zR*e1zR - e1zI*e1zI);
      const dot11I = 2 * (e1xR*e1xI + e1yR*e1yI + e1zR*e1zI);
      const e1Abs2 = e1xR*e1xR + e1xI*e1xI + e1yR*e1yR + e1yI*e1yI + e1zR*e1zR + e1zI*e1zI;

      // Material derivative d(sigma + j*om*eps) / d(rhoP)
      let dSig = 0, dOmEps = 0;
      if (isMetal) {
        const sigVal = sigLo * Math.pow(sigHi / sigLo, rhoP[m]);
        dSig = sigVal * logRatio;
      } else {
        dSig = sigHi;
        dOmEps = om * EPS0 * (optMat.epsR - 1.0);
      }

      // Accumulate Re( c11 * (E1.E1) * (dSig + j*dOmEps) ) - explicit grey ohmic-loss penalty
      const t11 = cMul(cMul(c11, [dot11R, dot11I]), [dSig, dOmEps]);
      let gVal = t11[0] - lossScale * dSig * e1Abs2;

      if (e2Buf) {
        const e2xR = e2Buf[s0], e2xI = e2Buf[s0+4];
        const e2yR = e2Buf[s0+1], e2yI = e2Buf[s0+5];
        const e2zR = e2Buf[s0+2], e2zI = e2Buf[s0+6];
        const dot12R = (e1xR*e2xR - e1xI*e2xI) + (e1yR*e2yR - e1yI*e2yI) + (e1zR*e2zR - e1zI*e2zI);
        const dot12I = (e1xR*e2xI + e1xI*e2xR) + (e1yR*e2yI + e1yI*e2yR) + (e1zR*e2zI + e1zI*e2zR);
        const t21 = cMul(cMul(c21, [dot12R, dot12I]), [dSig, dOmEps]);
        gVal += t21[0];
      }

      if (eAdjBuf) {
        const axR = eAdjBuf[s0], axI = eAdjBuf[s0+4];
        const ayR = eAdjBuf[s0+1], ayI = eAdjBuf[s0+5];
        const azR = eAdjBuf[s0+2], azI = eAdjBuf[s0+6];
        const dotAR = (e1xR*axR - e1xI*axI) + (e1yR*ayR - e1yI*ayI) + (e1zR*azR - e1zI*azI);
        const dotAI = (e1xR*axI + e1xI*axR) + (e1yR*ayI + e1yI*ayR) + (e1zR*azI + e1zI*azR);
        const tA = cMul([dotAR, dotAI], [dSig, dOmEps]);
        gVal -= (tA[0] * dt1 * adjRun.dt * cellVol * 1e-6) / nOptF;
      }

      grad[m] += gVal;
    }
  }

  return {J, meanS11Sq, meanS21Sq, targetScore, avoidScore, grad};
}

// Watertight Surface Nets + Taubin smoothing mesh extractor for RF optimized topology (publishes via createMesh).
export function extractOptimizedMesh(domain, solidMask, pinnedMask = null) {
  const [nx, ny, nz] = domain.cells;
  const gx = nx + 2, gy = ny + 2, gz = nz + 2; // 1-cell zero padding -> watertight closed manifold!
  const solid = new Uint8Array(gx * gy * gz);
  const pinned = new Uint8Array(gx * gy * gz);
  const gIdx = (x, y, z) => x + gx * (y + gy * z);
  const cIdx = (x, y, z) => x + nx * (y + ny * z);
  for (let z = 0; z < nz; z++) for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
    const c = cIdx(x, y, z);
    if (!solidMask[c]) continue;
    solid[gIdx(x + 1, y + 1, z + 1)] = 1;
    if (pinnedMask && pinnedMask[c]) pinned[gIdx(x + 1, y + 1, z + 1)] = 1;
  }

  const vMap = new Int32Array((gx - 1) * (gy - 1) * (gz - 1)).fill(-1);
  const vIdx = (x, y, z) => x + (gx - 1) * (y + (gy - 1) * z);
  const verts = [], vPinned = [];
  for (let z = 0; z < gz - 1; z++) for (let y = 0; y < gy - 1; y++) for (let x = 0; x < gx - 1; x++) {
    let sCount = 0, isPin = false;
    for (let dz = 0; dz < 2; dz++) for (let dy = 0; dy < 2; dy++) for (let dx = 0; dx < 2; dx++) {
      const id = gIdx(x + dx, y + dy, z + dz);
      if (solid[id]) { sCount++; if (pinned[id]) isPin = true; }
    }
    if (sCount === 0 || sCount === 8) continue;
    vMap[vIdx(x, y, z)] = verts.length / 3;
    verts.push(x, y, z);
    vPinned.push(isPin ? 1 : 0);
  }

  const quads = [];
  const addQuad = (a, b, c, d, flip) => {
    if (a < 0 || b < 0 || c < 0 || d < 0) return;
    if (flip) quads.push([a, d, c, b]); else quads.push([a, b, c, d]);
  };
  for (let z = 0; z < gz - 1; z++) for (let y = 0; y < gy - 1; y++) for (let x = 0; x < gx - 1; x++) {
    const s0 = solid[gIdx(x, y, z)];
    if (y >= 1 && z >= 1) {
      const s1 = solid[gIdx(x + 1, y, z)];
      if (s0 !== s1) addQuad(vMap[vIdx(x, y-1, z-1)], vMap[vIdx(x, y, z-1)], vMap[vIdx(x, y, z)], vMap[vIdx(x, y-1, z)], s0 === 0);
    }
    if (x >= 1 && z >= 1) {
      const s1 = solid[gIdx(x, y + 1, z)];
      if (s0 !== s1) addQuad(vMap[vIdx(x-1, y, z-1)], vMap[vIdx(x-1, y, z)], vMap[vIdx(x, y, z)], vMap[vIdx(x, y, z-1)], s0 === 0);
    }
    if (x >= 1 && y >= 1) {
      const s1 = solid[gIdx(x, y, z + 1)];
      if (s0 !== s1) addQuad(vMap[vIdx(x-1, y-1, z)], vMap[vIdx(x, y-1, z)], vMap[vIdx(x, y, z)], vMap[vIdx(x-1, y, z)], s0 === 0);
    }
  }
  if (!quads.length) throw fail('EMPTY_RESULT_MESH', 'Optimized RF topology produced no solid surface.');

  const vCount = verts.length / 3;
  const pos = Float64Array.from(verts);
  const adj = Array.from({length: vCount}, () => new Set());
  for (const [a, b, c, d] of quads) {
    adj[a].add(b); adj[a].add(d); adj[b].add(a); adj[b].add(c);
    adj[c].add(b); adj[c].add(d); adj[d].add(c); adj[d].add(a);
  }
  const tmp = new Float64Array(pos.length);
  for (let pass = 0; pass < 2; pass++) {
    for (const w of [0.28, -0.29]) {
      tmp.set(pos);
      for (let i = 0; i < vCount; i++) {
        if (vPinned[i] || !adj[i].size) continue;
        let ax = 0, ay = 0, az = 0;
        for (const j of adj[i]) { ax += pos[3*j]; ay += pos[3*j+1]; az += pos[3*j+2]; }
        const inv = 1 / adj[i].size;
        tmp[3*i] = pos[3*i] + w * (ax * inv - pos[3*i]);
        tmp[3*i+1] = pos[3*i+1] + w * (ay * inv - pos[3*i+1]);
        tmp[3*i+2] = pos[3*i+2] + w * (az * inv - pos[3*i+2]);
      }
      pos.set(tmp);
    }
  }

  const outVerts = new Float32Array(vCount * 3);
  for (let i = 0; i < vCount; i++) {
    const p = gridPointToWorldMm(domain, pos[3*i], pos[3*i+1], pos[3*i+2]);
    outVerts[3*i] = p[0]; outVerts[3*i+1] = p[1]; outVerts[3*i+2] = p[2];
  }
  const outIndices = new Uint32Array(quads.length * 6);
  for (let i = 0; i < quads.length; i++) {
    const [a, b, c, d] = quads[i];
    outIndices[6*i] = a; outIndices[6*i+1] = b; outIndices[6*i+2] = c;
    outIndices[6*i+3] = a; outIndices[6*i+4] = c; outIndices[6*i+5] = d;
  }
  let vol = 0;
  for (let i = 0; i < outIndices.length; i += 3) {
    const ia = 3*outIndices[i], ib = 3*outIndices[i+1], ic = 3*outIndices[i+2];
    vol += outVerts[ia]*(outVerts[ib+1]*outVerts[ic+2] - outVerts[ib+2]*outVerts[ic+1]) +
           outVerts[ia+1]*(outVerts[ib+2]*outVerts[ic] - outVerts[ib]*outVerts[ic+2]) +
           outVerts[ia+2]*(outVerts[ib]*outVerts[ic+1] - outVerts[ib+1]*outVerts[ic]);
  }
  if (vol < 0) {
    for (let i = 0; i < outIndices.length; i += 3) {
      const t = outIndices[i+1]; outIndices[i+1] = outIndices[i+2]; outIndices[i+2] = t;
    }
  }
  return {vertices: outVerts, indices: outIndices, vertexCount: vCount, triangleCount: outIndices.length / 3};
}

// ---------- Viewport Shaders (Colormaps, Voxels, Smooth Surfaces, Rotatable Sections, 3D Radiation Pattern) ----------

const COLORMAP_WGSL = `
fn emPalette(tIn: f32) -> vec3f {
  let t = clamp(tIn, 0.0, 1.0);
  // Scientific EM magnitude ramp (deep navy -> cyan -> emerald -> gold -> crimson -> white)
  let c0 = vec3f(0.06, 0.11, 0.28);
  let c1 = vec3f(0.08, 0.44, 0.68);
  let c2 = vec3f(0.16, 0.74, 0.56);
  let c3 = vec3f(0.95, 0.78, 0.18);
  let c4 = vec3f(0.92, 0.22, 0.16);
  let c5 = vec3f(1.00, 0.94, 0.88);
  if (t < 0.22) { return mix(c0, c1, t / 0.22); }
  if (t < 0.45) { return mix(c1, c2, (t - 0.22) / 0.23); }
  if (t < 0.70) { return mix(c2, c3, (t - 0.45) / 0.25); }
  if (t < 0.90) { return mix(c3, c4, (t - 0.70) / 0.20); }
  return mix(c4, c5, (t - 0.90) / 0.10);
}

fn phasePalette(vIn: f32) -> vec3f {
  // Diverging blue <-> neutral dark <-> coral-red for signed Re(E * exp(j*phi)) in [-1, 1]
  let v = clamp(vIn, -1.0, 1.0);
  let a = abs(v);
  let zero = vec3f(0.12, 0.14, 0.17);
  let neg1 = vec3f(0.14, 0.54, 0.92);
  let neg2 = vec3f(0.68, 0.90, 1.00);
  let pos1 = vec3f(0.95, 0.34, 0.20);
  let pos2 = vec3f(1.00, 0.86, 0.52);
  if (v < 0.0) {
    return select(mix(neg1, neg2, (a - 0.65) / 0.35), mix(zero, neg1, a / 0.65), a < 0.65);
  }
  return select(mix(pos1, pos2, (a - 0.65) / 0.35), mix(zero, pos1, a / 0.65), a < 0.65);
}
`;

const DISPLAY_WGSL = `
struct Camera { rotation: mat4x4f, centerScale: vec4f, viewport: vec4f, clip: vec4f, frame: vec4f, modes: vec4f };
@group(0) @binding(0) var<uniform> camera: Camera;
override orthographic: bool = false;
override alphaVal: f32 = 1.0;
struct VOut { @builtin(position) position: vec4f, @location(0) normal: vec3f, @location(1) color: vec3f };
@vertex fn vs(@location(0) world: vec3f, @location(1) normal: vec3f, @location(2) color: vec3f) -> VOut {
  let p = (frameCameraRelative(camera.rotation) * vec4f((world - camera.centerScale.xyz) * camera.centerScale.w, 1.0)).xyz;
  let xy = p.xy + camera.viewport.zw;
  let depth = -p.z;
  var out: VOut;
  if (orthographic) {
    out.position = vec4f(xy.x * camera.viewport.y / camera.viewport.x, xy.y * camera.viewport.y, (depth - camera.clip.x) / (camera.clip.y - camera.clip.x), 1.0);
  } else {
    out.position = vec4f(xy.x * camera.clip.w / camera.viewport.x, xy.y * camera.clip.w, (camera.clip.y * depth - camera.clip.x * camera.clip.y) / (camera.clip.y - camera.clip.x), depth);
  }
  out.normal = (camera.rotation * vec4f(normal, 0.0)).xyz;
  out.color = color;
  return out;
}
@fragment fn fs(input: VOut) -> @location(0) vec4f {
  let n = normalize(input.normal);
  let key = abs(dot(n, normalize(vec3f(0.35, 0.55, 0.76))));
  let shade = 0.44 + 0.56 * key;
  return vec4f(input.color * shade, alphaVal);
}
`;

function smoothSurfaceWGSL(storage) {
  const tex = storage === 'texture';
  const readHelpers = tex
    ? `fn scalar(t:texture_2d_array<u32>,i:u32)->u32{let d=textureDimensions(t);return textureLoad(t,vec2i(vec2u(i%d.x,(i/d.x)%d.y)),i32(i/(d.x*d.y)),0).x;}
       fn idx(i:u32)->u32{return scalar(indices,i);}
       fn val(i:u32)->f32{return bitcast<f32>(scalar(positions,i));}`
    : `fn idx(i:u32)->u32{return indices[i];}
       fn val(i:u32)->f32{return positions[i];}`;
  return COLORMAP_WGSL + `
struct Camera { rotation: mat4x4f, centerScale: vec4f, viewport: vec4f, clip: vec4f, frame: vec4f, modes: vec4f };
struct DomCfg { origin: vec4f, bx: vec4f, by: vec4f, bz: vec4f, params: vec4f }; // params: (mode 0=|E| 1=|H| 2=|Js| 3=|S| 4=Re(E), cosPhi, sinPhi, 0)
struct MeshCfg { matrix: mat4x4f, invT0: vec4f, invT1: vec4f, invT2: vec4f };
@group(0) @binding(0) var<uniform> camera: Camera;
@group(1) @binding(0) var fieldTex: texture_3d<f32>;
@group(1) @binding(1) var phaseTex: texture_3d<f32>;
@group(1) @binding(2) var fieldSamp: sampler;
@group(1) @binding(3) var<uniform> dom: DomCfg;
@group(2) @binding(0) var<uniform> mesh: MeshCfg;
@group(2) @binding(1) var ${tex ? 'positions: texture_2d_array<u32>' : '<storage,read> positions: array<f32>'};
@group(2) @binding(2) var ${tex ? 'indices: texture_2d_array<u32>' : '<storage,read> indices: array<u32>'};
${readHelpers}
override orthographic: bool = false;
struct VOut { @builtin(position) position: vec4f, @location(0) world: vec3f, @location(1) normal: vec3f };
fn pt(i: u32) -> vec3f { return vec3f(val(3u*i), val(3u*i+1u), val(3u*i+2u)); }
@vertex fn vs(@builtin(vertex_index) vid: u32) -> VOut {
  let tri = vid / 3u;
  let ia = idx(3u*tri); let ib = idx(3u*tri+1u); let ic = idx(3u*tri+2u);
  let pa = pt(ia); let pb = pt(ib); let pc = pt(ic);
  let pLocal = pt(idx(vid));
  let world = (mesh.matrix * vec4f(pLocal, 1.0)).xyz;
  let nLocal = cross(pb - pa, pc - pa);
  let nWorld = vec3f(dot(mesh.invT0.xyz, nLocal), dot(mesh.invT1.xyz, nLocal), dot(mesh.invT2.xyz, nLocal));
  let p = (frameCameraRelative(camera.rotation) * vec4f((world - camera.centerScale.xyz) * camera.centerScale.w, 1.0)).xyz;
  let xy = p.xy + camera.viewport.zw;
  let depth = -p.z;
  var out: VOut;
  if (orthographic) {
    out.position = vec4f(xy.x * camera.viewport.y / camera.viewport.x, xy.y * camera.viewport.y, (depth - camera.clip.x) / (camera.clip.y - camera.clip.x), 1.0);
  } else {
    out.position = vec4f(xy.x * camera.clip.w / camera.viewport.x, xy.y * camera.clip.w, (camera.clip.y * depth - camera.clip.x * camera.clip.y) / (camera.clip.y - camera.clip.x), depth);
  }
  out.world = world;
  out.normal = (camera.rotation * vec4f(nWorld, 0.0)).xyz;
  return out;
}
@fragment fn fs(input: VOut) -> @location(0) vec4f {
  let d = input.world - dom.origin.xyz;
  let u = dot(d, dom.bx.xyz) / dom.bx.w;
  let v = dot(d, dom.by.xyz) / dom.by.w;
  let w = dot(d, dom.bz.xyz) / dom.bz.w;
  if (u < -0.002 || u > 1.002 || v < -0.002 || v > 1.002 || w < -0.002 || w > 1.002) { discard; }
  let uvw = clamp(vec3f(u, v, w), vec3f(0.0), vec3f(1.0));
  let sf = textureSampleLevel(fieldTex, fieldSamp, uvw, 0.0);
  let sp = textureSampleLevel(phaseTex, fieldSamp, uvw, 0.0);
  let mode = i32(dom.params.x + 0.5);
  var col = vec3f(0.5);
  if (mode == 4) {
    let re = sp.x * dom.params.y - sp.y * dom.params.z;
    col = phasePalette(re);
  } else if (mode == 2) {
    col = emPalette(sp.z);
  } else if (mode == 1) {
    col = emPalette(sf.y);
  } else if (mode == 3) {
    col = emPalette(sf.z);
  } else {
    col = emPalette(select(sf.x, sp.z, sf.w > 0.75));
  }
  let n = normalize(input.normal);
  let key = abs(dot(n, normalize(vec3f(0.35, 0.55, 0.76))));
  let shade = 0.44 + 0.56 * key;
  return vec4f(col * shade, 1.0);
}
`;
}

// Arbitrary 3D-oriented live Section plane shader (moves/rotates at 60fps with ZERO re-solve!)
const SECTION_WGSL = COLORMAP_WGSL + `
struct Camera { rotation: mat4x4f, centerScale: vec4f, viewport: vec4f, clip: vec4f, frame: vec4f, modes: vec4f };
struct DomCfg { origin: vec4f, bx: vec4f, by: vec4f, bz: vec4f, params: vec4f };
struct SecCfg { matrix: mat4x4f, params: vec4f }; // params: (mode 0=|E| 1=|H| 2=|S| 3=Re(E), cosPhi, sinPhi, 0)
@group(0) @binding(0) var<uniform> camera: Camera;
@group(1) @binding(0) var fieldTex: texture_3d<f32>;
@group(1) @binding(1) var phaseTex: texture_3d<f32>;
@group(1) @binding(2) var fieldSamp: sampler;
@group(1) @binding(3) var<uniform> dom: DomCfg;
@group(2) @binding(0) var<uniform> sec: SecCfg;
override orthographic: bool = false;
struct VOut { @builtin(position) position: vec4f, @location(0) world: vec3f, @location(1) uv2: vec2f };
@vertex fn vs(@builtin(vertex_index) vid: u32) -> VOut {
  let quad = array<vec2f, 6>(vec2f(-50,-50), vec2f(50,-50), vec2f(50,50), vec2f(-50,-50), vec2f(50,50), vec2f(-50,50));
  let uvq  = array<vec2f, 6>(vec2f(0,0), vec2f(1,0), vec2f(1,1), vec2f(0,0), vec2f(1,1), vec2f(0,1));
  let local = vec4f(quad[vid], 0.0, 1.0);
  let world = (sec.matrix * local).xyz;
  let p = (frameCameraRelative(camera.rotation) * vec4f((world - camera.centerScale.xyz) * camera.centerScale.w, 1.0)).xyz;
  let xy = p.xy + camera.viewport.zw;
  let depth = -p.z;
  var out: VOut;
  if (orthographic) {
    out.position = vec4f(xy.x * camera.viewport.y / camera.viewport.x, xy.y * camera.viewport.y, (depth - camera.clip.x) / (camera.clip.y - camera.clip.x), 1.0);
  } else {
    out.position = vec4f(xy.x * camera.clip.w / camera.viewport.x, xy.y * camera.clip.w, (camera.clip.y * depth - camera.clip.x * camera.clip.y) / (camera.clip.y - camera.clip.x), depth);
  }
  out.world = world;
  out.uv2 = uvq[vid];
  return out;
}
@fragment fn fs(input: VOut) -> @location(0) vec4f {
  let d = input.world - dom.origin.xyz;
  let u = dot(d, dom.bx.xyz) / dom.bx.w;
  let v = dot(d, dom.by.xyz) / dom.by.w;
  let w = dot(d, dom.bz.xyz) / dom.bz.w;
  if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0 || w < 0.0 || w > 1.0) { discard; }
  let border = min(min(input.uv2.x, 1.0 - input.uv2.x), min(input.uv2.y, 1.0 - input.uv2.y));
  if (border < 0.008) { return vec4f(0.48, 0.78, 0.90, 0.88); }
  let uvw = vec3f(u, v, w);
  let sf = textureSampleLevel(fieldTex, fieldSamp, uvw, 0.0);
  let sp = textureSampleLevel(phaseTex, fieldSamp, uvw, 0.0);
  let mode = i32(sec.params.x + 0.5);
  var col = vec3f(0.0);
  var val = 0.0;
  if (mode == 3) {
    let re = sp.x * sec.params.y - sp.y * sec.params.z;
    col = phasePalette(re);
    val = abs(re);
  } else {
    val = select(select(sf.x, sf.y, mode == 1), sf.z, mode == 2);
    col = emPalette(val);
    let band = abs(fract(val * 10.0) - 0.5);
    let line = 1.0 - smoothstep(0.0, 0.06, band);
    col = mix(col, vec3f(1.0), 0.14 * line);
  }
  let isMetal = sf.w > 0.75;
  if (isMetal) { return vec4f(mix(col, vec3f(0.84, 0.76, 0.64), 0.35), 0.90); }
  let alpha = 0.22 + 0.60 * clamp(val, 0.0, 1.0);
  return vec4f(col, alpha);
}
`;

// ---------- Helper & Visual Geometry Builders ----------

const FACE_QUADS = Object.freeze([
  {axis: 0, sign: -1, corners: [[0,0,0],[0,0,1],[0,1,1],[0,1,0]], normal: [-1,0,0]},
  {axis: 0, sign:  1, corners: [[1,0,0],[1,1,0],[1,1,1],[1,0,1]], normal: [ 1,0,0]},
  {axis: 1, sign: -1, corners: [[0,0,0],[1,0,0],[1,0,1],[0,0,1]], normal: [0,-1,0]},
  {axis: 1, sign:  1, corners: [[0,1,0],[0,1,1],[1,1,1],[1,1,0]], normal: [0, 1,0]},
  {axis: 2, sign: -1, corners: [[0,0,0],[0,1,0],[1,1,0],[1,0,0]], normal: [0,0,-1]},
  {axis: 2, sign:  1, corners: [[0,0,1],[1,0,1],[1,1,1],[0,1,1]], normal: [0,0, 1]}
]);

function makeBoxLines(half = 50) {
  const lines = [];
  for (let axis = 0; axis < 3; axis++) for (let a = 0; a < 2; a++) for (let b = 0; b < 2; b++) {
    const p = [-half, -half, -half], q = [-half, -half, -half];
    p[(axis+1)%3] = q[(axis+1)%3] = a ? half : -half;
    p[(axis+2)%3] = q[(axis+2)%3] = b ? half : -half;
    q[axis] = half;
    lines.push(...p, ...q);
  }
  return new Float32Array(lines);
}

export function helperGeometry() {
  const box = {
    bounds: {min: [-50, -50, -50], max: [50, 50, 50]},
    pivot: [0, 0, 0],
    lines: makeBoxLines(50)
  };
  const section = {
    bounds: {min: [-50, -50, 0], max: [50, 50, 10]},
    pivot: [0, 0, 0],
    lines: new Float32Array([
      -50, -50, 0,  50, -50, 0,
       50, -50, 0,  50,  50, 0,
       50,  50, 0, -50,  50, 0,
      -50,  50, 0, -50, -50, 0,
      -10, 0, 0, 10, 0, 0,
       0, -10, 0, 0, 10, 0,
       0, 0, 0, 0, 0, 10,
       0, 0, 10, 2.5, 0, 7,
       0, 0, 10, -2.5, 0, 7
    ])
  };
  // Terminal: 2 mm cube [-1, 1]^3 + unmistakable +X excitation/polarity arrow
  const tLines = Array.from(makeBoxLines(1));
  tLines.push(
    -0.8, 0, 0,  2.2, 0, 0,
     2.2, 0, 0,  1.5, 0.45, 0,
     2.2, 0, 0,  1.5, -0.45, 0,
     2.2, 0, 0,  1.5, 0, 0.45,
     2.2, 0, 0,  1.5, 0, -0.45
  );
  const terminal = {
    bounds: {min: [-1, -1, -1], max: [2.2, 1, 1]},
    pivot: [0, 0, 0],
    lines: new Float32Array(tLines)
  };
  return {box, section, terminal};
}

// Pack log-compressed magnitude & complex phase into two RGBA16Float 3D textures (with 2-pass solid dilation).
function packFieldTextures3D(model, volField, optSolidMask = null) {
  const [nx, ny, nz] = model.domain.cells, count = model.domain.count;
  const isSolid = new Uint8Array(count);
  for (let c = 0; c < count; c++) {
    if (optSolidMask ? optSolidMask[c] : (model.cellIsMetal[c] || model.cellKind[c] === CELL_KIND.DIELECTRIC)) isSolid[c] = 1;
  }

  // Logarithmic 40 dB dynamic range mapping makes electromagnetic field distributions crisp across orders of magnitude!
  const logNorm = (v, peak, floorRatio = 1e-3) => {
    if (!(peak > 1e-18) || !(v > 0)) return 0;
    const r = Math.max(floorRatio, v / peak);
    return clamp((Math.log10(r) - Math.log10(floorRatio)) / (-Math.log10(floorRatio)), 0, 1);
  };
  const maxE = Math.max(1e-12, volField.maxE);
  const maxH = Math.max(1e-12, volField.maxH);
  const maxS = Math.max(1e-12, volField.maxS);
  const maxJs = Math.max(1e-12, volField.maxJs);

  const fRaw = new Float32Array(count * 4);
  const pRaw = new Float32Array(count * 4);
  const domScale = 1 / Math.max(1e-12, maxE * 0.45);

  for (let c = 0; c < count; c++) {
    const eN = logNorm(volField.Emag[c], maxE, 1e-2);
    const hN = logNorm(volField.Hmag[c], maxH, 1e-2);
    const sN = logNorm(volField.Smag[c], maxS, 1e-3);
    const jsN = logNorm(volField.Jsmag[c], maxJs, 1e-2);
    const isMet = optSolidMask ? (optSolidMask[c] && model.optSpaces[0]?.material.kind === 'metal') : (model.cellIsMetal[c] !== 0);
    fRaw[4*c] = eN; fRaw[4*c+1] = hN; fRaw[4*c+2] = sN; fRaw[4*c+3] = isMet ? 1.0 : (isSolid[c] ? 0.4 : 0.0);
    // Soft-compressed signed complex E_dom for wave phase animation
    const dr = volField.EdomRe[c] * domScale, di = volField.EdomIm[c] * domScale;
    const dm = Math.hypot(dr, di);
    const comp = dm > 1e-6 ? Math.tanh(dm) / dm : 1.0;
    pRaw[4*c] = dr * comp; pRaw[4*c+1] = di * comp; pRaw[4*c+2] = jsN; pRaw[4*c+3] = 1.0;
  }

  // 2-pass dilation of surface |Js| onto immediate air neighbors so trilinear surface sampling on borrowed canonical meshes never bleeds zero!
  const cIdx = (x, y, z) => x + nx * (y + ny * z);
  let jsSrc = new Float32Array(count), hasJs = new Uint8Array(count);
  for (let c = 0; c < count; c++) {
    if (model.cellIsMetal[c] && pRaw[4*c+2] > 0) { jsSrc[c] = pRaw[4*c+2]; hasJs[c] = 1; }
  }
  for (let pass = 0; pass < 2; pass++) {
    const nextJs = jsSrc.slice(), nextHas = hasJs.slice();
    for (let z = 0; z < nz; z++) for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
      const c = cIdx(x, y, z);
      if (hasJs[c]) continue;
      let sum = 0, cnt = 0;
      if (x > 0 && hasJs[c-1]) { sum += jsSrc[c-1]; cnt++; }
      if (x+1 < nx && hasJs[c+1]) { sum += jsSrc[c+1]; cnt++; }
      if (y > 0 && hasJs[c-nx]) { sum += jsSrc[c-nx]; cnt++; }
      if (y+1 < ny && hasJs[c+nx]) { sum += jsSrc[c+nx]; cnt++; }
      if (z > 0 && hasJs[c-nx*ny]) { sum += jsSrc[c-nx*ny]; cnt++; }
      if (z+1 < nz && hasJs[c+nx*ny]) { sum += jsSrc[c+nx*ny]; cnt++; }
      if (cnt > 0) { nextJs[c] = sum / cnt; nextHas[c] = 1; }
    }
    jsSrc = nextJs; hasJs = nextHas;
  }
  for (let c = 0; c < count; c++) if (hasJs[c]) pRaw[4*c+2] = jsSrc[c];

  const fieldF16 = new Uint16Array(count * 4);
  const phaseF16 = new Uint16Array(count * 4);
  for (let i = 0; i < count * 4; i++) {
    fieldF16[i] = f32ToF16(fRaw[i]);
    phaseF16[i] = f32ToF16(pRaw[i]);
  }
  return {fieldF16, phaseF16};
}

function buildVoxelShellVertices(model, optSolidMask = null) {
  const [nx, ny, nz] = model.domain.cells, count = model.domain.count;
  const cIdx = (x, y, z) => x + nx * (y + ny * z);
  const roleVis = c => {
    if (optSolidMask) return optSolidMask[c] !== 0 || model.cellIsMetal[c] !== 0 || model.cellKind[c] === CELL_KIND.DIELECTRIC;
    return model.cellKind[c] !== CELL_KIND.AIR;
  };
  let quads = 0;
  for (let z = 0; z < nz; z++) for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
    const c = cIdx(x, y, z);
    if (!roleVis(c)) continue;
    for (const fq of FACE_QUADS) {
      const nx1 = x + (fq.axis===0?fq.sign:0), ny1 = y + (fq.axis===1?fq.sign:0), nz1 = z + (fq.axis===2?fq.sign:0);
      const visN = (nx1>=0&&nx1<nx&&ny1>=0&&ny1<ny&&nz1>=0&&nz1<nz) && roleVis(cIdx(nx1, ny1, nz1));
      if (!visN) quads++;
    }
  }
  const verts = new Float32Array(quads * 6 * 9);
  let ptr = 0;
  const pushV = (p, n, col) => {
    verts[ptr++]=p[0]; verts[ptr++]=p[1]; verts[ptr++]=p[2];
    verts[ptr++]=n[0]; verts[ptr++]=n[1]; verts[ptr++]=n[2];
    verts[ptr++]=col[0]; verts[ptr++]=col[1]; verts[ptr++]=col[2];
  };
  const roleColors = [
    [0.5, 0.5, 0.5],
    [0.86, 0.50, 0.34],
    [0.28, 0.58, 0.42],
    [0.45, 0.72, 0.88],
    [0.24, 0.80, 0.46],
    [0.88, 0.28, 0.26]
  ];
  for (let z = 0; z < nz; z++) for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
    const c = cIdx(x, y, z);
    if (!roleVis(c)) continue;
    let col;
    if (optSolidMask && optSolidMask[c]) {
      col = model.optSpaces[0]?.material.color || [0.92, 0.62, 0.28];
    } else {
      const bi = model.cellBodyIdx[c];
      col = bi >= 0 ? model.bodies[bi].material.color : roleColors[model.cellKind[c]] || roleColors[1];
    }
    for (const fq of FACE_QUADS) {
      const nx1 = x + (fq.axis===0?fq.sign:0), ny1 = y + (fq.axis===1?fq.sign:0), nz1 = z + (fq.axis===2?fq.sign:0);
      const visN = (nx1>=0&&nx1<nx&&ny1>=0&&ny1<ny&&nz1>=0&&nz1<nz) && roleVis(cIdx(nx1, ny1, nz1));
      if (visN) continue;
      const pts = fq.corners.map(co => gridPointToWorldMm(model.domain, x + co[0], y + co[1], z + co[2]));
      const nrm = gridVecToWorld(model.domain, fq.normal);
      pushV(pts[0], nrm, col); pushV(pts[1], nrm, col); pushV(pts[2], nrm, col);
      pushV(pts[0], nrm, col); pushV(pts[2], nrm, col); pushV(pts[3], nrm, col);
    }
  }
  return {vertices: verts, vertexCount: quads * 6};
}

// Build translucent 3D Far-Field Radiation Pattern balloon mesh (vertex pos3, norm3, col3 in world mm).
function emPaletteCPU(t) {
  const u = clamp(t, 0, 1);
  const stops = [[0.06,0.11,0.28],[0.08,0.44,0.68],[0.16,0.74,0.56],[0.95,0.78,0.18],[0.92,0.22,0.16],[1.0,0.94,0.88]];
  const s = u * (stops.length - 1), i = Math.min(stops.length - 2, Math.floor(s)), f = s - i;
  return [0, 1, 2].map(k => stops[i][k] + (stops[i+1][k] - stops[i][k]) * f);
}

function buildRadiationPatternVertices(model, evalData, ffIdx) {
  const ff = evalData?.ffResults?.[ffIdx];
  if (!ff || !(ff.peakGainLin > 1e-12)) return {vertices: new Float32Array(0), vertexCount: 0};
  const {nTheta, nPhi, dirs} = evalData.sphere;
  const center = evalData.domCenterWorldMm;
  const maxSpanMm = Math.max(...model.domain.lengthsM) * M_TO_MM;
  const maxRadiusMm = Math.max(25, maxSpanMm * 0.62);
  const peakDbi = ff.peakGainDbi;
  const dynDb = 24.0; // 24 dB visual dynamic range on the 3D radiation balloon

  const gridPos = new Array(nTheta * nPhi);
  const gridCol = new Array(nTheta * nPhi);
  for (let i = 0; i < nTheta * nPhi; i++) {
    const gDb = ff.gainDbi[i];
    const t = clamp((gDb - (peakDbi - dynDb)) / dynDb, 0, 1);
    const rad = maxRadiusMm * (0.04 + 0.96 * t);
    const dirW = gridVecToWorld(model.domain, dirs[i].rHat);
    gridPos[i] = add3(center, scale3(dirW, rad));
    gridCol[i] = emPaletteCPU(t);
  }

  const quads = (nTheta - 1) * nPhi;
  const verts = new Float32Array(quads * 6 * 9);
  let ptr = 0;
  const pushTri = (a, b, c, ca, cb, cc) => {
    const cr = cross3(sub3(b, a), sub3(c, a)), cl = len3(cr) || 1, n = scale3(cr, 1 / cl);
    for (const [p, col] of [[a, ca], [b, cb], [c, cc]]) {
      verts[ptr++]=p[0]; verts[ptr++]=p[1]; verts[ptr++]=p[2];
      verts[ptr++]=n[0]; verts[ptr++]=n[1]; verts[ptr++]=n[2];
      verts[ptr++]=col[0]; verts[ptr++]=col[1]; verts[ptr++]=col[2];
    }
  };
  for (let it = 0; it < nTheta - 1; it++) {
    for (let ip = 0; ip < nPhi; ip++) {
      const ip2 = (ip + 1) % nPhi;
      const i00 = it * nPhi + ip, i01 = it * nPhi + ip2;
      const i10 = (it + 1) * nPhi + ip, i11 = (it + 1) * nPhi + ip2;
      pushTri(gridPos[i00], gridPos[i10], gridPos[i11], gridCol[i00], gridCol[i10], gridCol[i11]);
      pushTri(gridPos[i00], gridPos[i11], gridPos[i01], gridCol[i00], gridCol[i11], gridCol[i01]);
    }
  }
  return {vertices: verts, vertexCount: quads * 6};
}

// ---------- Plugin Activation ----------

export async function activate(context) {
  if (context.version !== 1) throw fail('API_VERSION', 'Unsupported Frame plugin API.');
  const D = context.document;
  const CAPTURE_KEYS = ['Auto size', 'Voxel size'];
  const rfTypes = new Set(['rf', 'rf_terminal', 'rf_section']);

  let nodeSrc = null, nodeCount = -1, nodeMap = null, byIdMap = null;
  const invalidateNodeIndex = () => { nodeSrc = null; nodeMap = null; byIdMap = null; nodeCount = -1; };
  const ensureIndex = () => {
    const nodes = D.nodes;
    if (!nodeMap || nodeSrc !== nodes || nodeCount !== nodes.length) {
      nodeSrc = nodes; nodeCount = nodes.length;
      nodeMap = new Map(nodes.map(n => [n.nativeHash, n]));
      byIdMap = new Map(nodes.map(n => [n.id, n]));
    }
  };
  const findNode = hash => { ensureIndex(); return nodeMap.get(hash); };
  const findAny = hash => {
    const n = findNode(hash);
    if (!n || !rfTypes.has(n.type)) throw fail('INVALID_OWNER', 'Select an RF object, Terminal or Section.');
    return n;
  };
  const owner = hash => {
    const n = findAny(hash);
    if (n.type !== 'rf') throw fail('INVALID_OWNER', 'Select an RF object.');
    return n;
  };
  const resolveOwnerHash = n => {
    if (!n) return null;
    if (n.type === 'rf') return n.nativeHash;
    if (n.params?.RF) {
      const target = findNode(n.params.RF);
      if (target?.type === 'rf') return target.nativeHash;
    }
    return null;
  };
  const diagnostic = n => {
    if (n.type === 'rf') {
      try { validateRFParameters(n.params); } catch (e) { return e.code; }
      return null;
    }
    if (n.type === 'rf_terminal') {
      try { validateTerminal(n.params, D.nodes); } catch (e) { return e.code; }
      if (!resolveOwnerHash(n)) return 'UNASSIGNED_TERMINAL';
      return null;
    }
    if (n.type === 'rf_section') {
      try { validateSection(n.params, D.nodes); } catch (e) { return e.code; }
      if (!resolveOwnerHash(n)) return 'UNASSIGNED_SECTION';
      return null;
    }
    return null;
  };

  const states = new Map();      // rfHash -> live state
  const archives = new Map();    // rfHash -> {version, frames: Map<frame, summary>, seriesCache}
  const viewCtrl = new Map();    // rfHash -> {freqGHz, phaseDeg, patternEnabled}
  const filterCache = new Map();
  const secUniforms = new Map(); // secHash -> {device, buf, bg, texTag}
  const voxPipeCache = new WeakMap();
  const fdtdPipeCache = new WeakMap();
  let renderState = {
    device: null, format: null, pipes: null, pending: null,
    camGroups: new WeakMap(), camLayout: null, fieldLayout: null,
    meshLayoutBuf: null, meshLayoutTex: null, secLayout: null, sampler: null
  };
  let jobSerial = 0;

  const getViewCtrl = hash => {
    let vc = viewCtrl.get(hash);
    if (!vc) viewCtrl.set(hash, vc = {freqGHz: null, phaseDeg: 0, patternEnabled: true});
    return vc;
  };
  const getArchive = hash => {
    let a = archives.get(hash);
    if (!a) archives.set(hash, a = {version: 0, frames: new Map(), seriesCache: new Map()});
    return a;
  };
  const refresh = () => { context.requestAttributes?.(); context.requestDraw?.(); };

  function destroyStateGPU(st) {
    if (!st) return;
    st.voxelBuf?.destroy(); st.voxelBuf = null; st.voxelVerts = 0;
    st.patternBuf?.destroy(); st.patternBuf = null; st.patternVerts = 0;
    st.fieldTex?.destroy(); st.fieldTex = null;
    st.phaseTex?.destroy(); st.phaseTex = null;
    st.domUniformBuf?.destroy(); st.domUniformBuf = null;
    st.fieldBG = null;
    if (st.meshEntries) {
      for (const me of st.meshEntries) me.uniformBuf?.destroy();
      st.meshEntries = null;
    }
  }

  function retireOwner(hash) {
    const st = states.get(hash);
    if (st) {
      if (st.job) st.job.cancelled = true;
      destroyStateGPU(st);
      states.delete(hash);
    }
    const flt = filterCache.get(hash);
    if (flt) { flt.uniformBuf?.destroy(); filterCache.delete(hash); }
    const su = secUniforms.get(hash);
    if (su) { su.buf?.destroy(); secUniforms.delete(hash); }
    archives.delete(hash);
    viewCtrl.delete(hash);
  }

  // ---------- Render Pipeline Preparation ----------

  function ensureRenderPipelines(device, format) {
    if (renderState.device !== device || renderState.format !== format) {
      for (const su of secUniforms.values()) su.buf?.destroy();
      secUniforms.clear();
      renderState = {
        device, format, pipes: null, pending: null, camGroups: new WeakMap(),
        camLayout: null, fieldLayout: null, meshLayoutBuf: null, meshLayoutTex: null, secLayout: null, sampler: null
      };
    }
    if (renderState.pipes) return renderState.pipes;
    if (renderState.pending) return null;

    const camWGSL = context.viewport?.cameraWGSL || '';
    const camLayout = device.createBindGroupLayout({
      entries: [{binding: 0, visibility: GPUShaderStage.VERTEX, buffer: {type: 'uniform'}}]
    });
    const fieldLayout = device.createBindGroupLayout({
      entries: [
        {binding: 0, visibility: GPUShaderStage.FRAGMENT, texture: {sampleType: 'float', viewDimension: '3d'}},
        {binding: 1, visibility: GPUShaderStage.FRAGMENT, texture: {sampleType: 'float', viewDimension: '3d'}},
        {binding: 2, visibility: GPUShaderStage.FRAGMENT, sampler: {type: 'filtering'}},
        {binding: 3, visibility: GPUShaderStage.VERTEX | GPUShaderStage.FRAGMENT, buffer: {type: 'uniform'}}
      ]
    });
    const mkMeshLayout = tex => device.createBindGroupLayout({
      entries: [
        {binding: 0, visibility: GPUShaderStage.VERTEX, buffer: {type: 'uniform'}},
        tex ? {binding: 1, visibility: GPUShaderStage.VERTEX, texture: {sampleType: 'uint', viewDimension: '2d-array'}}
            : {binding: 1, visibility: GPUShaderStage.VERTEX, buffer: {type: 'read-only-storage'}},
        tex ? {binding: 2, visibility: GPUShaderStage.VERTEX, texture: {sampleType: 'uint', viewDimension: '2d-array'}}
            : {binding: 2, visibility: GPUShaderStage.VERTEX, buffer: {type: 'read-only-storage'}}
      ]
    });
    const meshLayoutBuf = mkMeshLayout(false);
    const meshLayoutTex = mkMeshLayout(true);
    const secLayout = device.createBindGroupLayout({
      entries: [{binding: 0, visibility: GPUShaderStage.VERTEX | GPUShaderStage.FRAGMENT, buffer: {type: 'uniform'}}]
    });
    const sampler = device.createSampler({magFilter: 'linear', minFilter: 'linear', addressModeU: 'clamp-to-edge', addressModeV: 'clamp-to-edge', addressModeW: 'clamp-to-edge'});

    Object.assign(renderState, {camLayout, fieldLayout, meshLayoutBuf, meshLayoutTex, secLayout, sampler});

    const dispMod    = device.createShaderModule({label: 'RF display',  code: camWGSL + '\n' + DISPLAY_WGSL});
    const surfBufMod = device.createShaderModule({label: 'RF surf buf', code: camWGSL + '\n' + smoothSurfaceWGSL('buffer')});
    const surfTexMod = device.createShaderModule({label: 'RF surf tex', code: camWGSL + '\n' + smoothSurfaceWGSL('texture')});
    const secMod     = device.createShaderModule({label: 'RF section',  code: camWGSL + '\n' + SECTION_WGSL});

    const dispPL    = device.createPipelineLayout({bindGroupLayouts: [camLayout]});
    const surfBufPL = device.createPipelineLayout({bindGroupLayouts: [camLayout, fieldLayout, meshLayoutBuf]});
    const surfTexPL = device.createPipelineLayout({bindGroupLayouts: [camLayout, fieldLayout, meshLayoutTex]});
    const secPL     = device.createPipelineLayout({bindGroupLayouts: [camLayout, fieldLayout, secLayout]});

    const vbufLayout = [{
      arrayStride: 36,
      attributes: [
        {shaderLocation: 0, offset: 0, format: 'float32x3'},
        {shaderLocation: 1, offset: 12, format: 'float32x3'},
        {shaderLocation: 2, offset: 24, format: 'float32x3'}
      ]
    }];
    const blendState = {
      color: {srcFactor: 'src-alpha', dstFactor: 'one-minus-src-alpha'},
      alpha: {srcFactor: 'one', dstFactor: 'one-minus-src-alpha'}
    };

    renderState.pending = Promise.all([
      ...[false, true].map(orthographic => device.createRenderPipelineAsync({
        label: 'RF voxel ' + (orthographic ? 'ortho' : 'persp'),
        layout: dispPL,
        vertex: {module: dispMod, entryPoint: 'vs', constants: {orthographic}, buffers: vbufLayout},
        fragment: {module: dispMod, entryPoint: 'fs', constants: {alphaVal: 1.0}, targets: [{format}]},
        primitive: {topology: 'triangle-list', cullMode: 'none'},
        depthStencil: {format: 'depth24plus', depthWriteEnabled: true, depthCompare: 'less-equal'}
      })),
      ...[false, true].map(orthographic => device.createRenderPipelineAsync({
        label: 'RF pattern ' + (orthographic ? 'ortho' : 'persp'),
        layout: dispPL,
        vertex: {module: dispMod, entryPoint: 'vs', constants: {orthographic}, buffers: vbufLayout},
        fragment: {module: dispMod, entryPoint: 'fs', constants: {alphaVal: 0.56}, targets: [{format, blend: blendState}]},
        primitive: {topology: 'triangle-list', cullMode: 'none'},
        depthStencil: {format: 'depth24plus', depthWriteEnabled: false, depthCompare: 'less-equal'}
      })),
      ...[false, true].map(orthographic => device.createRenderPipelineAsync({
        label: 'RF smooth buf ' + (orthographic ? 'ortho' : 'persp'),
        layout: surfBufPL,
        vertex: {module: surfBufMod, entryPoint: 'vs', constants: {orthographic}},
        fragment: {module: surfBufMod, entryPoint: 'fs', targets: [{format}]},
        primitive: {topology: 'triangle-list', cullMode: 'none'},
        depthStencil: {format: 'depth24plus', depthWriteEnabled: true, depthCompare: 'less-equal'}
      })),
      ...[false, true].map(orthographic => device.createRenderPipelineAsync({
        label: 'RF smooth tex ' + (orthographic ? 'ortho' : 'persp'),
        layout: surfTexPL,
        vertex: {module: surfTexMod, entryPoint: 'vs', constants: {orthographic}},
        fragment: {module: surfTexMod, entryPoint: 'fs', targets: [{format}]},
        primitive: {topology: 'triangle-list', cullMode: 'none'},
        depthStencil: {format: 'depth24plus', depthWriteEnabled: true, depthCompare: 'less-equal'}
      })),
      ...[false, true].map(orthographic => device.createRenderPipelineAsync({
        label: 'RF section ' + (orthographic ? 'ortho' : 'persp'),
        layout: secPL,
        vertex: {module: secMod, entryPoint: 'vs', constants: {orthographic}},
        fragment: {module: secMod, entryPoint: 'fs', targets: [{format, blend: blendState}]},
        primitive: {topology: 'triangle-list', cullMode: 'none'},
        depthStencil: {format: 'depth24plus', depthWriteEnabled: false, depthCompare: 'less-equal'}
      }))
    ]).then(([d0, d1, p0, p1, sb0, sb1, st0, st1, sc0, sc1]) => {
      if (renderState.device === device) {
        renderState.pipes = {display: [d0, d1], pattern: [p0, p1], surfBuf: [sb0, sb1], surfTex: [st0, st1], section: [sc0, sc1]};
        renderState.pending = null;
        context.requestDraw?.();
      }
    }).catch(() => { renderState.pending = null; });
    return null;
  }

  function updateDomainUniforms(hash) {
    const st = states.get(hash), device = st?.device;
    if (!st?.model || !device) return;
    const d = st.model.domain, vc = getViewCtrl(hash);
    const modeIdx = st.mode === '|H|' ? 1 : st.mode === '|Js|' ? 2 : st.mode === '|S|' ? 3 : st.mode === 'Re(E)' ? 4 : 0;
    const rad = (vc.phaseDeg * Math.PI) / 180;
    const domData = new Float32Array(20);
    domData.set([d.originWorldM[0]*M_TO_MM, d.originWorldM[1]*M_TO_MM, d.originWorldM[2]*M_TO_MM, 0], 0);
    domData.set([d.basis[0][0], d.basis[0][1], d.basis[0][2], d.lengthsM[0]*M_TO_MM], 4);
    domData.set([d.basis[1][0], d.basis[1][1], d.basis[1][2], d.lengthsM[1]*M_TO_MM], 8);
    domData.set([d.basis[2][0], d.basis[2][1], d.basis[2][2], d.lengthsM[2]*M_TO_MM], 12);
    domData.set([modeIdx, Math.cos(rad), Math.sin(rad), 0], 16);
    if (!st.domUniformBuf) {
      st.domUniformBuf = device.createBuffer({label: 'RF dom uniform', size: 80, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
    }
    device.queue.writeBuffer(st.domUniformBuf, 0, domData);
  }

  function updateSurfaceFilter(hash) {
    const st = states.get(hash), device = st?.device;
    const hasVisual = !!(st?.model && (st.voxelVerts > 0 || (st.eval && st.meshEntries?.length > 0)));
    if (!hasVisual || !device) {
      const old = filterCache.get(hash);
      if (old) { old.uniformBuf?.destroy(); filterCache.delete(hash); }
      return;
    }
    const d = st.model.domain;
    const data = new Float32Array(16);
    data.set([d.originWorldM[0]*M_TO_MM, d.originWorldM[1]*M_TO_MM, d.originWorldM[2]*M_TO_MM, 0], 0);
    data.set([d.basis[0][0], d.basis[0][1], d.basis[0][2], d.lengthsM[0]*M_TO_MM], 4);
    data.set([d.basis[1][0], d.basis[1][1], d.basis[1][2], d.lengthsM[1]*M_TO_MM], 8);
    data.set([d.basis[2][0], d.basis[2][1], d.basis[2][2], d.lengthsM[2]*M_TO_MM], 12);
    let entry = filterCache.get(hash);
    if (!entry || entry.device !== device) {
      entry?.uniformBuf?.destroy();
      const uniformBuf = device.createBuffer({label: 'RF surface filter', size: 64, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
      const shader = `
        struct RfClip { origin: vec4f, bx: vec4f, by: vec4f, bz: vec4f };
        @group(3) @binding(0) var<uniform> rfClip: RfClip;
        fn pluginSurfaceKeep(world: vec3f) -> bool {
          let d = world - rfClip.origin.xyz;
          let u = dot(d, rfClip.bx.xyz);
          let v = dot(d, rfClip.by.xyz);
          let w = dot(d, rfClip.bz.xyz);
          let inside = u >= -0.05 && u <= rfClip.bx.w + 0.05 &&
                       v >= -0.05 && v <= rfClip.by.w + 0.05 &&
                       w >= -0.05 && w <= rfClip.bz.w + 0.05;
          return !inside;
        }
      `;
      entry = {owner: hash, device, uniformBuf, shader, buffers: [{buffer: uniformBuf, type: 'uniform'}], hashes: new Set()};
      filterCache.set(hash, entry);
    }
    entry.hashes = new Set(st.participatingHashes || []);
    device.queue.writeBuffer(entry.uniformBuf, 0, data);
  }

  function rebuildFrequencyVisuals(hash) {
    const st = states.get(hash), device = st?.device;
    if (!st?.model || !st.eval || !device) return;
    const vc = getViewCtrl(hash);
    const freqGHz = Number.isFinite(vc.freqGHz) ? vc.freqGHz : st.eval.bestResonanceGHz;
    vc.freqGHz = freqGHz;
    const volIdx = nearestIndex(st.eval.volGHz, freqGHz);
    const ffIdx = nearestIndex(st.eval.ffGHz, freqGHz);
    st.activeVolIdx = volIdx;
    st.activeFfIdx = ffIdx;
    st.activeSweepIdx = nearestIndex(st.eval.sweepGHz, freqGHz);

    // Upload 3D RGBA16Float textures for the selected frequency
    const [nx, ny, nz] = st.model.domain.cells;
    const {fieldF16, phaseF16} = packFieldTextures3D(st.model, st.eval.volFields[volIdx], st.optSolidMask || null);
    st.fieldTex?.destroy(); st.phaseTex?.destroy();
    st.fieldTex = device.createTexture({
      label: 'RF field 3D', size: [nx, ny, nz], dimension: '3d', format: 'rgba16float',
      usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST
    });
    st.phaseTex = device.createTexture({
      label: 'RF phase 3D', size: [nx, ny, nz], dimension: '3d', format: 'rgba16float',
      usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST
    });
    device.queue.writeTexture({texture: st.fieldTex}, fieldF16, {bytesPerRow: nx * 8, rowsPerImage: ny}, [nx, ny, nz]);
    device.queue.writeTexture({texture: st.phaseTex}, phaseF16, {bytesPerRow: nx * 8, rowsPerImage: ny}, [nx, ny, nz]);
    st.fieldBG = null;
    st.texVersion = (st.texVersion || 0) + 1;

    // Rebuild 3D Far-Field Radiation Pattern vertex buffer for active frequency
    st.patternBuf?.destroy(); st.patternBuf = null; st.patternVerts = 0;
    const pat = buildRadiationPatternVertices(st.model, st.eval, ffIdx);
    if (pat.vertexCount > 0) {
      st.patternBuf = device.createBuffer({label: 'RF pattern', size: Math.max(36, pat.vertices.byteLength), usage: GPUBufferUsage.VERTEX | GPUBufferUsage.COPY_DST});
      device.queue.writeBuffer(st.patternBuf, 0, pat.vertices);
      st.patternVerts = pat.vertexCount;
    }
    updateDomainUniforms(hash);
  }

  function rebuildVisualBuffers(hash) {
    const st = states.get(hash), device = st?.device;
    if (!st?.model || !device) { updateSurfaceFilter(hash); return; }

    st.voxelBuf?.destroy(); st.voxelBuf = null; st.voxelVerts = 0;
    const vox = buildVoxelShellVertices(st.model, st.optSolidMask || null);
    if (vox.vertexCount > 0) {
      st.voxelBuf = device.createBuffer({label: 'RF voxels', size: Math.max(36, vox.vertices.byteLength), usage: GPUBufferUsage.VERTEX | GPUBufferUsage.COPY_DST});
      device.queue.writeBuffer(st.voxelBuf, 0, vox.vertices);
      st.voxelVerts = vox.vertexCount;
    }

    if (st.meshEntries) {
      for (const me of st.meshEntries) me.uniformBuf?.destroy();
      st.meshEntries = null;
    }
    if (st.eval && st.participatingMeshes?.length) {
      st.meshEntries = [];
      for (const pm of st.participatingMeshes) {
        if (!pm || !pm.triangleCount || !pm.positions || !pm.indices) continue;
        const m = pm.worldMatrix;
        const a00 = m[0], a01 = m[4], a02 = m[8];
        const a10 = m[1], a11 = m[5], a12 = m[9];
        const a20 = m[2], a21 = m[6], a22 = m[10];
        const c00 = a11*a22 - a12*a21, c01 = -(a10*a22 - a12*a20), c02 = a10*a21 - a11*a20;
        const c10 = -(a01*a22 - a02*a21), c11 = a00*a22 - a02*a20, c12 = -(a00*a21 - a01*a20);
        const c20 = a01*a12 - a02*a11, c21 = -(a00*a12 - a02*a10), c22 = a00*a11 - a01*a10;
        const det = a00*c00 + a01*c01 + a02*c02;
        const invDet = Math.abs(det) > 1e-18 ? 1 / det : 1;
        const uData = new Float32Array(28);
        uData.set(m, 0);
        uData.set([c00*invDet, c01*invDet, c02*invDet, 0], 16);
        uData.set([c10*invDet, c11*invDet, c12*invDet, 0], 20);
        uData.set([c20*invDet, c21*invDet, c22*invDet, 0], 24);
        const uniformBuf = device.createBuffer({label: 'RF mesh cfg', size: 112, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
        device.queue.writeBuffer(uniformBuf, 0, uData);
        st.meshEntries.push({
          hash: pm.hash, storage: pm.storage, positions: pm.positions, indices: pm.indices,
          triangleCount: pm.triangleCount, uniformBuf, bg: null
        });
      }
      rebuildFrequencyVisuals(hash);
    } else {
      updateDomainUniforms(hash);
    }
    updateSurfaceFilter(hash);
  }

  // ---------- Scene Capture, Tag Resolution & GPU Voxelization ----------

  function gatherTerminalsForOwner(rfHash) {
    const out = [];
    for (const n of D.nodes) {
      if (n.type !== 'rf_terminal' || n.enabled === false) continue;
      if (resolveOwnerHash(n) !== rfHash) continue;
      out.push({hash: n.nativeHash, name: n.name, params: {...n.params}, worldMatrix: Array.from(D.world(n.nativeHash))});
    }
    return out;
  }

  function gatherSectionsForOwner(rfHash) {
    const out = [];
    for (const n of D.nodes) {
      if (n.type !== 'rf_section') continue;
      if (resolveOwnerHash(n) !== rfHash) continue;
      out.push(n);
    }
    return out;
  }

  function rfSignature(hash) {
    const captureOpts = {includeTags: true};
    const baseSig = context.scene.signature(hash, CAPTURE_KEYS, captureOpts);
    const wStr = Array.from(D.world(hash), v => Math.round(v * 1e6)).join(',');
    const terms = gatherTerminalsForOwner(hash).map(t => [t.hash, t.params, Array.from(t.worldMatrix, v => Math.round(v * 1e6))]);
    return context.hash.values.key([baseSig, wStr, terms]);
  }

  function nearestInheritedTag(m, kind) {
    return m.tags?.nearest?.[kind] || null;
  }

  function meshWorldBoundsMm(m, ownerWorld) {
    const b = m.bounds;
    if (!b || !b.min || !b.max) return null;
    let min = [Infinity, Infinity, Infinity], max = [-Infinity, -Infinity, -Infinity];
    for (let k = 0; k < 8; k++) {
      const cornerLocal = [
        k & 1 ? b.max[0] : b.min[0],
        k & 2 ? b.max[1] : b.min[1],
        k & 4 ? b.max[2] : b.min[2]
      ];
      const wp = context.math.point(ownerWorld, cornerLocal);
      if (wp[0] < min[0]) min[0] = wp[0]; if (wp[0] > max[0]) max[0] = wp[0];
      if (wp[1] < min[1]) min[1] = wp[1]; if (wp[1] > max[1]) max[1] = wp[1];
      if (wp[2] < min[2]) min[2] = wp[2]; if (wp[2] > max[2]) max[2] = wp[2];
    }
    return {min, max, center: [0.5*(min[0]+max[0]), 0.5*(min[1]+max[1]), 0.5*(min[2]+max[2])]};
  }

  async function captureAndVoxelize(hash, checkCurrent, {allowNoTerminal = false} = {}) {
    const n = owner(hash);
    validateRFParameters(n.params);
    const terminals = gatherTerminalsForOwner(hash);
    for (const t of terminals) validateTerminal(t.params, D.nodes);
    const activeTerms = terminals.filter(t => t.params.TX || t.params.RX);
    const freqPlan = activeTerms.length
      ? buildFrequencyPlan(activeTerms)
      : {bands: [{lowGHz: 2.4, highGHz: 2.5}], fMinHz: 2.4e9, fMaxHz: 2.5e9, fCenterHz: 2.45e9, sweepGHz: [2.45], sweepGap: [false], ffGHz: [2.45], volGHz: [2.45], optGHz: [2.45], defaultFreqGHz: 2.45};
    if (!allowNoTerminal && !activeTerms.some(t => t.params.TX)) {
      throw fail('NO_TX_TERMINAL', 'Add a Terminal with TX enabled to this RF object before solving.');
    }

    const ownerWorld = Array.from(D.world(hash));
    const cap = context.scene.capture(hash, CAPTURE_KEYS, {includeTags: true});
    const device = context.device;
    if (!device) throw fail('GPU_UNAVAILABLE', 'WebGPU device is unavailable.');
    const initialSig = rfSignature(hash);
    const assertFresh = () => {
      checkCurrent?.();
      if (rfSignature(hash) !== initialSig) throw fail('STALE_SCENE', 'Scene changed during RF preparation.');
    };

    const matOccs = [], targetOccs = [], avoidOccs = [], optOccs = [];
    const participatingHashes = new Set();
    const participatingMeshes = [];

    for (const m of cap.meshes || []) {
      const mTag = nearestInheritedTag(m, 'rf_material');
      const tTag = nearestInheritedTag(m, 'rf_target');
      const aTag = nearestInheritedTag(m, 'rf_avoid');
      const oTag = nearestInheritedTag(m, 'rf_optimize_space');
      if (!mTag && !tTag && !aTag && !oTag) continue;
      const wb = meshWorldBoundsMm(m, ownerWorld);
      if (mTag) {
        const material = resolveMaterialProps(mTag.params);
        matOccs.push({occ: m, material, wb});
        participatingHashes.add(m.hash);
        participatingMeshes.push(m);
      }
      if (tTag) targetOccs.push({occ: m, params: {...tTag.params}, wb});
      if (aTag) avoidOccs.push({occ: m, wb});
      if (oTag) {
        const material = resolveMaterialProps({Material: oTag.params.Material || 'Copper'});
        optOccs.push({occ: m, material, wb});
      }
    }

    // Compute domain (manual 100mm box or Auto size around RF bodies + Terminals + Optimize Space + Avoid)
    const voxelSizeMm = n.params['Voxel size'];
    const lambdaCenterMm = (C0 / freqPlan.fCenterHz) * M_TO_MM;
    let domain;
    if (n.params['Auto size']) {
      let min = [Infinity, Infinity, Infinity], max = [-Infinity, -Infinity, -Infinity];
      const grow = pt => { for (let k = 0; k < 3; k++) { if (pt[k] < min[k]) min[k] = pt[k]; if (pt[k] > max[k]) max[k] = pt[k]; } };
      for (const item of [...matOccs, ...optOccs, ...avoidOccs]) {
        if (item.wb) { grow(item.wb.min); grow(item.wb.max); }
      }
      for (const t of terminals) {
        const wm = t.worldMatrix;
        for (const sx of [-1, 1]) for (const sy of [-1, 1]) for (const sz of [-1, 1]) {
          grow([wm[12] + sx*wm[0] + sy*wm[4] + sz*wm[8], wm[13] + sx*wm[1] + sy*wm[5] + sz*wm[9], wm[14] + sx*wm[2] + sy*wm[6] + sz*wm[10]]);
        }
      }
      // Include nearby Targets inside auto-box only if within 2.0*lambda of antenna bbox; distant Targets evaluate via exact NTFF far-field!
      if (Number.isFinite(min[0])) {
        const ctr = [0.5*(min[0]+max[0]), 0.5*(min[1]+max[1]), 0.5*(min[2]+max[2])];
        const nearLimit = Math.max(250, 2.0 * lambdaCenterMm);
        for (const item of targetOccs) {
          if (item.wb && len3(sub3(item.wb.center, ctr)) <= nearLimit) { grow(item.wb.min); grow(item.wb.max); }
        }
      }
      const worldBoundsMm = Number.isFinite(min[0]) ? {min, max} : null;
      domain = computeAutoDomain(worldBoundsMm, voxelSizeMm, lambdaCenterMm);
    } else {
      domain = computeManualDomain(ownerWorld, voxelSizeMm);
    }

    // Recompute bounded maxVolFreqs based on actual interior cell count so volume DFT stays <= 32 MiB
    const maxVolFreqs = clamp(Math.floor(MAX_VOL_DFT_BYTES / Math.max(1, domain.count * 64)), 1, 7);
    const finalPlan = activeTerms.length ? buildFrequencyPlan(activeTerms, maxVolFreqs) : freqPlan;

    const voxPipes = await getVoxelizerPipelines(device, voxPipeCache);
    assertFresh();

    const voxOne = async m => {
      if (!m || !m.triangleCount) return {occupancy: new Uint32Array(Math.ceil(domain.count / 32)), activeCount: 0, volumeM3: 0};
      return voxelizeOccurrenceGPU(device, m, domain, voxPipes, assertFresh);
    };

    const bodies = [];
    for (const item of matOccs) {
      const v = await voxOne(item.occ);
      assertFresh();
      if (v.activeCount > 0) {
        bodies.push({hash: item.occ.hash, name: findNode(item.occ.hash)?.name || 'Body', material: item.material, ...v});
      }
    }
    const optSpaces = [];
    for (const item of optOccs) {
      const v = await voxOne(item.occ);
      assertFresh();
      if (v.activeCount > 0) optSpaces.push({hash: item.occ.hash, material: item.material, ...v});
    }
    const avoids = [];
    for (const item of avoidOccs) {
      const v = await voxOne(item.occ);
      assertFresh();
      if (v.activeCount > 0) avoids.push({hash: item.occ.hash, ...v});
    }
    const targets = [];
    for (const item of targetOccs) {
      const wb = item.wb;
      const gCtr = wb ? worldMmToGrid(domain, wb.center) : [-1, -1, -1];
      const [nx, ny, nz] = domain.cells;
      const insideDomain = wb && gCtr[0] >= 0 && gCtr[0] <= nx && gCtr[1] >= 0 && gCtr[1] <= ny && gCtr[2] >= 0 && gCtr[2] <= nz;
      let v = {occupancy: null, activeCount: 0};
      if (insideDomain) {
        v = await voxOne(item.occ);
        assertFresh();
      }
      // Compute Target's linear polarization axis in world space from its local XY plane + Linear angle
      const wm = item.occ.worldMatrix;
      const ang = ((item.params['Linear angle'] || 0) * Math.PI) / 180;
      const lx = Math.cos(ang), ly = Math.sin(ang);
      const linAxisWorld = [wm[0]*lx + wm[4]*ly, wm[1]*lx + wm[5]*ly, wm[2]*lx + wm[6]*ly];
      targets.push({
        hash: item.occ.hash, name: findNode(item.occ.hash)?.name || 'Target',
        params: item.params,
        worldCenterMm: wb?.center || [wm[12], wm[13], wm[14]],
        linAxisWorld,
        insideDomain: !!(insideDomain && v.activeCount > 0),
        occupancy: v.occupancy, activeCount: v.activeCount
      });
    }

    const model = buildYeeModel(domain, bodies, terminals, targets, avoids, optSpaces, finalPlan);
    return {device, model, signature: initialSig, frame: D.frame, participatingHashes, participatingMeshes, assertFresh};
  }

  // ---------- Async Job Runner & Core Operations ----------

  function startJob(hash, kind, fn) {
    const n = owner(hash);
    if (n.enabled === false) throw fail('DISABLED', 'Enable the RF object first.');
    let st = states.get(hash);
    if (!st) states.set(hash, st = {mode: '|E|', job: null});
    if (st.job && ['queued', 'solving'].includes(st.job.state)) {
      st.job.cancelled = true;
    }
    const id = 'rf-' + (++jobSerial);
    const job = {id, kind, state: 'solving', progress: 'Preparing', cancelled: false, error: null, result: null, done: null};
    st.job = job;
    st.error = null;
    const checkCurrent = () => {
      if (job.cancelled || states.get(hash)?.job !== job) throw fail('CANCELLED', 'RF calculation stopped.');
      if (!findNode(hash) || findNode(hash).type !== 'rf') throw fail('INVALID_OWNER', 'RF object was removed.');
    };
    refresh();

    job.done = (async () => {
      try {
        await Promise.resolve();
        const res = await fn(job, checkCurrent);
        checkCurrent();
        job.state = 'ready';
        job.progress = '';
        job.result = res;
        st.error = null;
        return res;
      } catch (err) {
        if (err?.code === 'CANCELLED' || job.cancelled) {
          job.state = 'stopped';
          job.progress = '';
        } else {
          job.state = 'failed';
          job.error = {code: err?.code || 'RF_ERROR', message: err?.message || String(err)};
          job.progress = '';
          st.error = job.error;
        }
        throw err;
      } finally {
        refresh();
      }
    })();
    job.done.catch(() => {});

    return {jobId: id, kind, state: job.state};
  }

  function recordArchiveFrame(hash, frame, ev) {
    const a = getArchive(hash);
    const fi = ev.activeSweepIdx ?? nearestIndex(ev.sweepGHz, ev.bestResonanceGHz);
    const ffI = nearestIndex(ev.ffGHz, ev.bestResonanceGHz);
    const ff = ev.ffResults[ffI];
    a.frames.set(frame, {
      frame,
      bestResonanceGHz: ev.bestResonanceGHz,
      bestS11Db: ev.bestS11Db,
      s11Db: ev.txPortIndices.length ? ev.spSweep.s11Db[0][fi] : null,
      vswr: ev.txPortIndices.length ? ev.spSweep.vswr[0][fi] : null,
      s21Db: Number.isFinite(ev.s21DbSweep[fi]) ? ev.s21DbSweep[fi] : null,
      peakGainDbi: ff?.peakGainDbi ?? null,
      radEffPct: ff?.radEffPct ?? null,
      totEffPct: ff?.totEffPct ?? null
    });
    a.version++;
    a.seriesCache.clear();
  }

  function runShowVoxels(hash) {
    return startJob(hash, 'show-voxels', async (job, checkCurrent) => {
      job.progress = 'Voxelizing'; refresh();
      const cap = await captureAndVoxelize(hash, checkCurrent, {allowNoTerminal: true});
      const st = states.get(hash);
      destroyStateGPU(st);
      Object.assign(st, {
        device: cap.device, model: cap.model, signature: cap.signature, frame: cap.frame,
        participatingHashes: cap.participatingHashes, participatingMeshes: cap.participatingMeshes,
        eval: null, optSolidMask: null, optimized: false, mode: 'Voxels'
      });
      rebuildVisualBuffers(hash);
      return {
        state: 'voxels', grid: cap.model.domain.cells,
        stats: cap.model.stats,
        ports: cap.model.portSpecs.map(p => ({hash: p.hash, name: p.name, connected: p.connected, edges: p.edges.length}))
      };
    });
  }

  async function executeFullSolveOnModel(cap, job, checkCurrent, {CaOverride = null, CbOverride = null, maxSteps = null, optSolidMask = null, optMaterial = null} = {}) {
    const fdtdPipes = await getFDTDPipelines(cap.device, fdtdPipeCache);
    const model = cap.model;
    const txPorts = [];
    for (let p = 0; p < model.portSpecs.length; p++) if (model.portSpecs[p].params.TX) txPorts.push(p);
    if (!txPorts.length) throw fail('NO_TX_TERMINAL', 'Enable TX on at least one Terminal.');

    const Ca = CaOverride || model.Ca;
    const Cb = CbOverride || model.Cb;
    const txRuns = [];
    for (let ti = 0; ti < txPorts.length; ti++) {
      const pk = txPorts[ti];
      const run = await runFDTDPassGPU(cap.device, model, fdtdPipes, {
        Ca, Cb, excitedPort: pk,
        ffGHz: model.freqPlan.ffGHz,
        volGHz: model.freqPlan.volGHz,
        maxSteps, checkCurrent,
        onProgress: frac => {
          const pct = Math.round(((ti + frac) / txPorts.length) * 92);
          job.progress = txPorts.length > 1 ? `P${ti+1}/${txPorts.length} ${pct}%` : `${pct}%`;
          refresh();
        }
      });
      run.portIndex = pk;
      txRuns.push(run);
    }

    job.progress = 'NTFF'; refresh();
    const ev = await evaluateFullRFResults(cap.device, model, fdtdPipes, txRuns, checkCurrent);
    return {ev, optSolidMask, optMaterial};
  }

  function runSolveFrame(hash, args = {}) {
    return startJob(hash, 'solve-frame', async (job, checkCurrent) => {
      job.progress = 'Voxelizing'; refresh();
      const cap = await captureAndVoxelize(hash, checkCurrent);
      const {ev} = await executeFullSolveOnModel(cap, job, checkCurrent, {maxSteps: args.maxSteps || null});
      cap.assertFresh();

      const st = states.get(hash);
      destroyStateGPU(st);
      const vc = getViewCtrl(hash);
      vc.freqGHz = cap.model.freqPlan.defaultFreqGHz;
      Object.assign(st, {
        device: cap.device, model: cap.model, signature: cap.signature, frame: cap.frame,
        participatingHashes: cap.participatingHashes, participatingMeshes: cap.participatingMeshes,
        eval: ev, optSolidMask: null, optMaterial: null, optimized: false,
        mode: st.mode === 'Voxels' || !st.mode ? '|E|' : st.mode
      });
      rebuildVisualBuffers(hash);
      recordArchiveFrame(hash, cap.frame, ev);
      return buildSolveSummary(hash);
    });
  }

  function runSolveAnimation(hash, {firstFrame = 0, lastFrame, maxSteps = null} = {}) {
    const tl = context.animation.timeline();
    lastFrame ??= tl.total;
    if (!Number.isSafeInteger(firstFrame) || !Number.isSafeInteger(lastFrame) || firstFrame < 0 || lastFrame < firstFrame || lastFrame > tl.total)
      throw fail('INVALID_ARGUMENT', 'Invalid animation frame interval.');
    D.pause();
    return startJob(hash, 'solve-animation', async (job, checkCurrent) => {
      const initialFrame = D.frame;
      const a = getArchive(hash);
      a.frames.clear(); a.version++; a.seriesCache.clear();
      const seekTo = async targetFrame => {
        if (D.frame === targetFrame) return;
        for (;;) {
          checkCurrent();
          try {
            await context.animation.seek(targetFrame, D.frame, () => { checkCurrent(); return true; });
            return;
          } catch (err) {
            if (err?.code !== 'BUSY') throw err;
            await new Promise(r => setTimeout(r, 30));
          }
        }
      };

      let lastCap = null, lastEv = null;
      try {
        for (let f = firstFrame; f <= lastFrame; f++) {
          checkCurrent();
          job.progress = `f${f}/${lastFrame}`; refresh();
          await seekTo(f);
          const cap = await captureAndVoxelize(hash, checkCurrent);
          const {ev} = await executeFullSolveOnModel(cap, job, checkCurrent, {maxSteps: maxSteps || 960});
          recordArchiveFrame(hash, f, ev);
          lastCap = cap; lastEv = ev;
          await new Promise(r => setTimeout(r, 0));
        }
        const st = states.get(hash);
        destroyStateGPU(st);
        const vc = getViewCtrl(hash);
        vc.freqGHz = lastCap.model.freqPlan.defaultFreqGHz;
        Object.assign(st, {
          device: lastCap.device, model: lastCap.model, signature: rfSignature(hash), frame: lastFrame,
          participatingHashes: lastCap.participatingHashes, participatingMeshes: lastCap.participatingMeshes,
          eval: lastEv, optSolidMask: null, optMaterial: null, optimized: false,
          mode: st.mode === 'Voxels' || !st.mode ? '|E|' : st.mode
        });
        rebuildVisualBuffers(hash);
        return {...buildSolveSummary(hash), kind: 'animation', firstFrame, lastFrame, archivedFrames: a.frames.size};
      } finally {
        if (D.frame !== initialFrame) {
          try { await context.animation.seek(initialFrame, D.frame); } catch {}
        }
      }
    });
  }

  function runOptimize(hash, {maxOptIterations = 10, maxSteps = 680} = {}) {
    return startJob(hash, 'optimize', async (job, checkCurrent) => {
      job.progress = 'Voxelizing'; refresh();
      const cap = await captureAndVoxelize(hash, checkCurrent);
      const model = cap.model;
      const designCells = model.designCells;
      if (!designCells.length) throw fail('NO_OPTIMIZE_SPACE', 'Tag an object with Optimize Space inside the RF domain before optimizing.');
      const optMat = model.optSpaces[0]?.material || resolveMaterialProps({Material: 'Copper'});
      const fdtdPipes = await getFDTDPipelines(cap.device, fdtdPipeCache);
      const optFreqsGHz = model.freqPlan.optGHz;
      const filterNbrs = buildDesignFilter(model.domain, designCells, 1.5);
      const nDesign = designCells.length;
      const pulseCheck = makePulseParams(model.freqPlan.fMinHz, model.freqPlan.fMaxHz, model.dt, model.domain);
      const effSteps = Math.max(maxSteps, Math.min(pulseCheck.maxSteps, Math.ceil((2.8 * pulseCheck.t0) / model.dt)));

      // Baseline evaluation with empty Optimize Space (rho = 0)
      const rhoZero = new Float32Array(nDesign);
      job.progress = 'Baseline'; refresh();
      const baseEval = await evaluateOptIteration(cap.device, model, fdtdPipes, designCells, optMat, rhoZero, optFreqsGHz, {checkCurrent, needGrad: false, maxSteps: effSteps});

      // Initialize continuous density near 0.5 and run continuation Heaviside adjoint ascent
      const rho = new Float32Array(nDesign).fill(0.5);
      let bestContJ = -Infinity, bestContRhoF = null;
      const nIter = clamp(Math.round(maxOptIterations), 3, 24);

      for (let it = 0; it < nIter; it++) {
        checkCurrent();
        const beta = it < 3 ? 1.5 : it < 6 ? 3.0 : it < 9 ? 5.5 : 8.0;
        const move = it < 4 ? 0.22 : it < 8 ? 0.14 : 0.09;
        job.progress = `Opt ${it + 1}/${nIter}`; refresh();

        const rhoF = applyDensityFilter(rho, filterNbrs);
        const {rhoP, deriv} = projectHeaviside(rhoF, beta);
        const res = await evaluateOptIteration(cap.device, model, fdtdPipes, designCells, optMat, rhoP, optFreqsGHz, {checkCurrent, needGrad: true, maxSteps: effSteps});
        if (res.J > bestContJ) {
          bestContJ = res.J;
          bestContRhoF = rhoF.slice();
        }

        // Chain rule through Heaviside projection & transpose cone filter
        const rawG = new Float32Array(nDesign);
        for (let m = 0; m < nDesign; m++) rawG[m] = res.grad[m] * deriv[m];
        const filtG = new Float32Array(nDesign);
        for (let m = 0; m < nDesign; m++) {
          const gVal = rawG[m] * filterNbrs[m].invW;
          for (const [j, w] of filterNbrs[m].list) filtG[j] += w * gVal;
        }
        // Normalize gradient by 90th-percentile magnitude for scale-independent move-limited ascent
        let maxAbsG = 0;
        for (let m = 0; m < nDesign; m++) maxAbsG = Math.max(maxAbsG, Math.abs(filtG[m]));
        if (maxAbsG > 1e-30) {
          const invG = 1 / maxAbsG;
          for (let m = 0; m < nDesign; m++) {
            rho[m] = clamp(rho[m] + move * clamp(filtG[m] * invG * 2.5, -1, 1), 0, 1);
          }
        }
        await new Promise(r => setTimeout(r, 0));
      }

      // Crisp binary threshold sweep (0/1 only — zero intermediate grey conductivity!)
      // Combine quantiles of the final adjoint density field with fixed mid-threshold so narrow
      // continuation ranges still evaluate genuinely distinct binary topologies.
      job.progress = 'Binarizing'; refresh();
      const finalRhoF = applyDensityFilter(rho, filterNbrs);
      const candFields = bestContRhoF ? [finalRhoF, bestContRhoF] : [finalRhoF];
      const seenMasks = new Set();
      let bestBinJ = -Infinity, bestBinRho = null;
      const evalBinCandidate = async bin => {
        let cnt = 0, h = 2166136261;
        for (let m = 0; m < nDesign; m++) {
          const b = bin[m] >= 0.5 ? 1 : 0;
          cnt += b;
          h = Math.imul(h ^ b, 16777619);
        }
        if (cnt === 0) return;
        const key = `${cnt}:${h >>> 0}`;
        if (seenMasks.has(key)) return;
        seenMasks.add(key);
        checkCurrent();
        const evB = await evaluateOptIteration(cap.device, model, fdtdPipes, designCells, optMat, bin, optFreqsGHz, {checkCurrent, needGrad: false, maxSteps: effSteps});
        if (evB.J > bestBinJ) { bestBinJ = evB.J; bestBinRho = bin; }
      };

      for (const cf of candFields) {
        const sorted = Array.from(cf).sort((a, b) => a - b);
        const taus = new Set([0.5]);
        for (const q of [0.15, 0.25, 0.35, 0.45, 0.55, 0.65, 0.75, 0.85]) {
          taus.add(sorted[clamp(Math.floor(q * (sorted.length - 1)), 0, sorted.length - 1)]);
        }
        for (const tau of taus) {
          const bin = new Float32Array(nDesign);
          for (let m = 0; m < nDesign; m++) if (cf[m] >= tau) bin[m] = 1;
          await evalBinCandidate(bin);
        }
      }
      // Also test full solid (rho = 1) as fallback candidate so optimizer never underperforms trivial fill
      await evalBinCandidate(new Float32Array(nDesign).fill(1));
      if (!bestBinRho) {
        bestBinRho = new Float32Array(nDesign);
        for (let m = 0; m < nDesign; m++) bestBinRho[m] = finalRhoF[m] >= 0.5 ? 1 : 0;
      }

      // Mandatory fresh full-band Solve verification on the exact crisp binary solid!
      job.progress = 'Verifying'; refresh();
      const {Ca: binCa, Cb: binCb} = assembleYeeCoefficients(
        model.domain, model.dt, model.cellEpsR, model.cellSigma, model.cellIsMetal, model.cellIsPec,
        model.portSpecs, designCells, bestBinRho, model.freqPlan.fCenterHz, optMat
      );
      const solidMask = new Uint8Array(model.domain.count);
      let keptVoxels = 0;
      for (let m = 0; m < nDesign; m++) {
        if (bestBinRho[m] >= 0.5) { solidMask[designCells[m]] = 1; keptVoxels++; }
      }
      // Update model cell flags on a cloned copy for accurate |Js| & surfaceProbe on the verified binary design
      const verifiedModel = {...model, cellIsMetal: model.cellIsMetal.slice(), cellKind: model.cellKind.slice()};
      for (let m = 0; m < nDesign; m++) {
        if (bestBinRho[m] >= 0.5) {
          const c = designCells[m];
          if (optMat.kind === 'metal') { verifiedModel.cellIsMetal[c] = 1; verifiedModel.cellKind[c] = CELL_KIND.METAL; }
          else { verifiedModel.cellKind[c] = CELL_KIND.DIELECTRIC; }
        }
      }
      const verifiedCap = {...cap, model: verifiedModel};
      const {ev} = await executeFullSolveOnModel(verifiedCap, job, checkCurrent, {CaOverride: binCa, CbOverride: binCb});
      cap.assertFresh();

      const st = states.get(hash);
      destroyStateGPU(st);
      const vc = getViewCtrl(hash);
      vc.freqGHz = model.freqPlan.defaultFreqGHz;
      Object.assign(st, {
        device: cap.device, model: verifiedModel, signature: cap.signature, frame: cap.frame,
        participatingHashes: cap.participatingHashes, participatingMeshes: cap.participatingMeshes,
        eval: ev, optSolidMask: solidMask, optMaterial: optMat, optimized: true,
        optSummary: {
          baselineObjective: baseEval.J,
          optimizedObjective: bestBinJ,
          improved: bestBinJ > baseEval.J + 1e-4,
          keptVoxels, totalDesignVoxels: nDesign,
          material: optMat.name
        },
        mode: 'Voxels'
      });
      rebuildVisualBuffers(hash);
      recordArchiveFrame(hash, cap.frame, ev);
      return {...buildSolveSummary(hash), state: 'optimized', optimization: st.optSummary};
    });
  }

  async function runResultToObject(hash) {
    owner(hash);
    const st = states.get(hash);
    if (!st?.optimized || !st.model || !st.optSolidMask)
      throw fail('NO_OPTIMIZED_RESULT', 'Run Optimize before creating a Result object.');
    const extracted = extractOptimizedMesh(st.model.domain, st.optSolidMask, st.model.portForbiddenOpt);
    const published = await context.document.createMesh({
      name: 'RF Result',
      vertices: extracted.vertices,
      indices: extracted.indices,
      creaseAngle: 44
    });
    st.signature = rfSignature(hash);
    return {created: published, vertexCount: extracted.vertexCount, triangleCount: extracted.triangleCount, material: st.optMaterial?.name || 'Copper'};
  }

  // ---------- Summaries, Status, Readouts & Frequency-Axis Curves ----------

  function activeReadings(hash) {
    const st = states.get(hash);
    if (!st?.eval) return null;
    const ev = st.eval, vc = getViewCtrl(hash);
    const freqGHz = Number.isFinite(vc.freqGHz) ? vc.freqGHz : ev.bestResonanceGHz;
    const si = nearestIndex(ev.sweepGHz, freqGHz);
    const fi = nearestIndex(ev.ffGHz, freqGHz);
    const vi = nearestIndex(ev.volGHz, freqGHz);
    const ff = ev.ffResults[fi];
    const vf = ev.volFields[vi];
    const hasTx = ev.txPortIndices.length > 0;
    const z0 = hasTx ? ev.spSweep.Z[0][si] : null;
    const allTargets = [...(vf?.nearTargets || []), ...(ff?.farTargets || [])];
    return {
      freqGHz: ev.sweepGHz[si],
      sweepIdx: si, ffIdx: fi, volIdx: vi,
      s11Db: hasTx ? ev.spSweep.s11Db[0][si] : null,
      vswr: hasTx ? ev.spSweep.vswr[0][si] : null,
      zRe: z0 ? z0[0] : null, zIm: z0 ? z0[1] : null,
      s21Db: Number.isFinite(ev.s21DbSweep[si]) ? ev.s21DbSweep[si] : null,
      peakGainDbi: ff?.peakGainDbi ?? null,
      peakDirectivityDbi: ff?.peakDirectivityDbi ?? null,
      radEffPct: ff?.radEffPct ?? null,
      totEffPct: ff?.totEffPct ?? null,
      pRadW: ff?.pRadW ?? null,
      pAccW: ff?.pAccW ?? null,
      maxEM: vf?.maxE ?? null,
      maxHAm: vf?.maxH ?? null,
      maxJsAm: vf?.maxJs ?? null,
      targets: allTargets,
      avoid: vf?.avoidSummary || null
    };
  }

  function buildSolveSummary(hash) {
    const st = states.get(hash);
    if (!st?.eval) return null;
    const ev = st.eval, r = activeReadings(hash);
    return {
      state: st.optimized ? 'optimized' : 'solved',
      frame: st.frame,
      steps: ev.steps,
      grid: st.model.domain.cells,
      stats: st.model.stats,
      activeFreqGHz: r.freqGHz,
      bestResonanceGHz: ev.bestResonanceGHz,
      bestS11Db: ev.bestS11Db,
      s11Db: r.s11Db, vswr: r.vswr, zOhm: r.zRe !== null ? [r.zRe, r.zIm] : null,
      s21Db: r.s21Db,
      peakGainDbi: r.peakGainDbi, peakDirectivityDbi: r.peakDirectivityDbi,
      radEffPct: r.radEffPct, totEffPct: r.totEffPct,
      pRadW: r.pRadW, pAccW: r.pAccW,
      maxEM: r.maxEM, maxHAm: r.maxHAm, maxJsAm: r.maxJsAm,
      targets: r.targets, avoid: r.avoid,
      ports: st.model.portSpecs.map((ps, pi) => {
        const txIdx = ev.txPortIndices.indexOf(pi);
        return {
          hash: ps.hash, name: ps.name, connected: ps.connected,
          tx: ps.params.TX, rx: ps.params.RX,
          s11Db: txIdx >= 0 ? ev.spSweep.s11Db[txIdx][r.sweepIdx] : null,
          vswr: txIdx >= 0 ? ev.spSweep.vswr[txIdx][r.sweepIdx] : null,
          zOhm: txIdx >= 0 ? ev.spSweep.Z[txIdx][r.sweepIdx] : null,
          rxPowerW: ps.params.RX ? ev.rxPowerSweep[pi][r.sweepIdx] : null
        };
      })
    };
  }

  // Frequency-domain Curves series cache (uses custom numeric X-axis xLabel:'Frequency', xUnit:'GHz'!)
  function freqSeries(hash, key, labels, unit, xArr, gapArr, valuesFn) {
    const st = states.get(hash);
    if (!st?.eval || !xArr?.length) return null;
    st.seriesCache ??= new Map();
    const vc = getViewCtrl(hash);
    const cursorX = Number.isFinite(vc.freqGHz) ? vc.freqGHz : st.eval.bestResonanceGHz;
    let entry = st.seriesCache.get(key);
    if (!entry) {
      const samples = [];
      for (let i = 0; i < xArr.length; i++) {
        const vals = valuesFn(i);
        if (!vals || vals.some(v => !Number.isFinite(v))) continue;
        samples.push({x: xArr[i], values: vals, ...(gapArr?.[i] ? {gap: true} : {})});
      }
      if (!samples.length) return null;
      entry = {labels, unit, xLabel: 'Frequency', xUnit: 'GHz', cursorX, samples};
      st.seriesCache.set(key, entry);
    } else {
      entry.cursorX = cursorX;
    }
    return entry;
  }

  // Sample peak |E| and |H| on a Section plane for compact readouts
  function sampleSectionPeaks(secNode, st) {
    if (!st?.eval || !st.model) return null;
    const vf = st.eval.volFields[st.activeVolIdx ?? 0];
    if (!vf) return null;
    const wm = D.world(secNode.nativeHash);
    const [nx, ny, nz] = st.model.domain.cells;
    const cIdx = (x, y, z) => x + nx * (y + ny * z);
    let maxE = 0, maxH = 0, hits = 0;
    const N = 16;
    for (let j = 0; j <= N; j++) {
      const ly = -50 + 100 * (j / N);
      for (let i = 0; i <= N; i++) {
        const lx = -50 + 100 * (i / N);
        const wp = [wm[0]*lx + wm[4]*ly + wm[12], wm[1]*lx + wm[5]*ly + wm[13], wm[2]*lx + wm[6]*ly + wm[14]];
        const g = worldMmToGrid(st.model.domain, wp);
        const ix = Math.floor(g[0]), iy = Math.floor(g[1]), iz = Math.floor(g[2]);
        if (ix < 0 || ix >= nx || iy < 0 || iy >= ny || iz < 0 || iz >= nz) continue;
        const c = cIdx(ix, iy, iz);
        if (vf.Emag[c] > maxE) maxE = vf.Emag[c];
        if (vf.Hmag[c] > maxH) maxH = vf.Hmag[c];
        hits++;
      }
    }
    return hits > 0 ? {maxEM: maxE, maxHAm: maxH, inside: true} : {maxEM: 0, maxHAm: 0, inside: false};
  }

  function statusOf(hash) {
    const n = findAny(hash);
    const ownerHash = resolveOwnerHash(n);
    const st = ownerHash ? states.get(ownerHash) : null;
    const vc = ownerHash ? getViewCtrl(ownerHash) : null;

    if (n.type === 'rf_terminal') {
      const ev = st?.eval;
      const pi = st?.model ? st.model.portSpecs.findIndex(p => p.hash === hash) : -1;
      const ps = pi >= 0 ? st.model.portSpecs[pi] : null;
      const txIdx = ev && pi >= 0 ? ev.txPortIndices.indexOf(pi) : -1;
      const si = ev ? (st.activeSweepIdx ?? 0) : 0;
      return {
        hash, type: n.type, owner: ownerHash, stage: 'ready', state: st?.job?.state || 'idle',
        authoringOnly: false, solverAvailable: true, resultsAvailable: !!ev,
        diagnostic: diagnostic(n), params: {...n.params},
        connected: ps?.connected ?? null,
        s11Db: txIdx >= 0 ? ev.spSweep.s11Db[txIdx][si] : null,
        vswr: txIdx >= 0 ? ev.spSweep.vswr[txIdx][si] : null,
        zOhm: txIdx >= 0 ? ev.spSweep.Z[txIdx][si] : null,
        rxPowerW: ev && pi >= 0 && n.params.RX ? ev.rxPowerSweep[pi][si] : null
      };
    }

    if (n.type === 'rf_section') {
      const pk = st?.eval ? sampleSectionPeaks(n, st) : null;
      return {
        hash, type: n.type, owner: ownerHash, stage: 'ready', state: st?.job?.state || 'idle',
        authoringOnly: false, solverAvailable: true, resultsAvailable: !!st?.eval,
        diagnostic: diagnostic(n), params: {...n.params},
        peakEM: pk?.maxEM ?? null, peakHAm: pk?.maxHAm ?? null, inside: pk?.inside ?? null
      };
    }

    const a = archives.get(hash);
    return {
      hash, type: n.type, owner: hash, stage: 'ready', state: st?.job?.state || 'idle',
      authoringOnly: false, solverAvailable: true, resultsAvailable: !!st?.eval,
      optimizationAvailable: true, materialPhysicsAvailable: true,
      optimized: !!st?.optimized, voxelsAvailable: !!st?.model,
      curvesAvailable: !!st?.eval,
      diagnostic: diagnostic(n), params: {...n.params},
      autoSize: !!n.params['Auto size'], voxelSizeMm: n.params['Voxel size'],
      displayMode: st?.mode || null,
      frequencyGHz: vc?.freqGHz ?? null,
      phaseDeg: vc?.phaseDeg ?? 0,
      patternEnabled: vc ? !!vc.patternEnabled : true,
      terminals: D.nodes.filter(q => q.type === 'rf_terminal' && resolveOwnerHash(q) === hash).map(q => q.nativeHash),
      sections: D.nodes.filter(q => q.type === 'rf_section' && resolveOwnerHash(q) === hash).map(q => q.nativeHash),
      job: st?.job ? {id: st.job.id, kind: st.job.kind, state: st.job.state, progress: st.job.progress, error: st.job.error} : null,
      error: st?.error || null,
      grid: st?.model?.domain.cells || null,
      stats: st?.model?.stats || null,
      result: st?.eval ? buildSolveSummary(hash) : null,
      optimization: st?.optSummary || null,
      archivedFrames: a ? a.frames.size : 0
    };
  }

  // ---------- Cursor Surface Probe ----------

  function surfaceProbe(hash, hit) {
    const st = states.get(hash);
    if (!hit) return !!st?.model;
    if (!st?.model) return null;
    const d = st.model.domain, [nx, ny, nz] = d.cells;
    const g = worldMmToGrid(d, hit.point);
    const ix = Math.floor(g[0]), iy = Math.floor(g[1]), iz = Math.floor(g[2]);
    if (ix < -1 || ix > nx || iy < -1 || iy > ny || iz < -1 || iz > nz) return null;
    const cIdx = (x, y, z) => x + nx * (y + ny * z);
    let bestC = -1, bestDist = Infinity;
    for (let dz = -1; dz <= 1; dz++) for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
      const cx = ix + dx, cy = iy + dy, cz = iz + dz;
      if (cx < 0 || cx >= nx || cy < 0 || cy >= ny || cz < 0 || cz >= nz) continue;
      const cand = cIdx(cx, cy, cz);
      if (st.model.cellKind[cand] === CELL_KIND.AIR && !st.optSolidMask?.[cand]) continue;
      const dist = Math.hypot(g[0] - (cx + 0.5), g[1] - (cy + 0.5), g[2] - (cz + 0.5));
      if (dist < bestDist) { bestDist = dist; bestC = cand; }
    }
    if (bestC < 0 || bestDist > 1.75) return null;
    const bi = st.model.cellBodyIdx[bestC];
    const body = bi >= 0 ? st.model.bodies[bi] : null;
    const matName = st.optSolidMask?.[bestC] ? (st.optMaterial?.name || 'Optimized') : (body?.material.name || ROLE_LABELS[st.model.cellKind[bestC]]);
    if (st.mode === 'Voxels' || !st.eval) {
      return {text: `${matName} · ${ROLE_LABELS[st.model.cellKind[bestC]]}`};
    }
    const vf = st.eval.volFields[st.activeVolIdx ?? 0];
    if (!vf) return {text: matName};
    if (st.model.cellIsMetal[bestC]) {
      return {text: `|Js| ${fmtNum(vf.Jsmag[bestC])} A/m · ${matName}`};
    }
    return {text: `|E| ${fmtNum(vf.Emag[bestC])} V/m · |H| ${fmtNum(vf.Hmag[bestC])} A/m · ${matName}`};
  }

  // ---------- Operations Registry ----------

  const createHelper = type => async hash => {
    owner(hash);
    let child;
    D.transaction(() => {
      child = D.create(type, hash, type === 'rf_terminal' ? 'Terminal' : 'Section');
      child.params.RF = hash;
      invalidateNodeIndex();
      D.select(child.nativeHash, 'objects');
    });
    await context.editor.selectOwner(child.nativeHash);
    return {hash: child.nativeHash, type, owner: hash};
  };

  const editTerminal = (hash, args) => {
    const n = findAny(hash);
    if (n.type !== 'rf_terminal') throw fail('INVALID_OWNER', 'Select a Terminal.');
    validateTerminal({...n.params, ...args}, D.nodes);
    context.update(hash, args);
    return statusOf(hash);
  };

  const setDisplayMode = mode => hash => {
    owner(hash);
    const st = states.get(hash);
    if (!st?.model) throw fail('NO_RESULT', 'Run Show Voxels or Solve first.');
    if (mode !== 'Voxels' && !st.eval) throw fail('NO_RESULT', 'Run Solve first.');
    st.mode = mode;
    updateDomainUniforms(hash);
    refresh();
    return {mode};
  };

  const togglePattern = hash => {
    owner(hash);
    const st = states.get(hash);
    if (!st?.eval) throw fail('NO_RESULT', 'Run Solve first.');
    const vc = getViewCtrl(hash);
    vc.patternEnabled = !vc.patternEnabled;
    refresh();
    return {patternEnabled: vc.patternEnabled};
  };

  const setFrequency = (hash, {frequencyGHz}) => {
    owner(hash);
    const st = states.get(hash);
    if (!st?.eval) throw fail('NO_RESULT', 'Run Solve first.');
    if (!Number.isFinite(frequencyGHz) || frequencyGHz <= 0) throw fail('INVALID_ARGUMENT', 'Frequency must be positive.');
    const vc = getViewCtrl(hash);
    const lo = st.eval.sweepGHz[0], hi = st.eval.sweepGHz.at(-1);
    vc.freqGHz = clamp(frequencyGHz, lo, hi);
    rebuildFrequencyVisuals(hash);
    refresh();
    return activeReadings(hash);
  };

  const setPhase = (hash, {phaseDeg}) => {
    owner(hash);
    if (!Number.isFinite(phaseDeg)) throw fail('INVALID_ARGUMENT', 'Phase must be finite.');
    const vc = getViewCtrl(hash);
    vc.phaseDeg = ((phaseDeg % 360) + 360) % 360;
    updateDomainUniforms(hash);
    context.requestDraw?.();
    return {phaseDeg: vc.phaseDeg};
  };

  const stopJob = hash => {
    owner(hash);
    const st = states.get(hash);
    if (st?.job && ['queued', 'solving'].includes(st.job.state)) {
      st.job.cancelled = true;
      return {stopped: true, jobId: st.job.id};
    }
    return {stopped: false};
  };

  const termSettingsSchema = {
    type: 'object',
    properties: {
      TX: {type: 'boolean'}, RX: {type: 'boolean'}, Bands: {type: 'string', maxLength: 2048},
      Power: {type: 'number', minimum: 0}, Phase: {type: 'number'}, Matching: {type: 'boolean'},
      'Load resistance': {type: 'number', exclusiveMinimum: 0}, 'Load reactance': {type: 'number'},
      'Reference impedance': {type: 'number', exclusiveMinimum: 0}
    },
    additionalProperties: false
  };

  context.operations.register([
    {id: 'status',           description: 'Inspect RF owner, Terminal or Section parameters, grid stats and numerical results.', inputSchema: emptySchema, readOnly: true, run: statusOf},
    {id: 'results',          description: 'Read computed S-parameters, impedance, VSWR, radiation efficiency, gain, Target/Avoid metrics and frequency sweep.', inputSchema: emptySchema, readOnly: true, run: hash => { owner(hash); const s = buildSolveSummary(hash); if (!s) throw fail('NO_RESULT', 'Run Solve first.'); const ev = states.get(hash).eval; return {...s, sweepGHz: ev.sweepGHz, s11DbSweep: ev.txPortIndices.length ? Array.from(ev.spSweep.s11Db[0]) : [], s21DbSweep: Array.from(ev.s21DbSweep), ffGHz: ev.ffGHz, gainDbiSweep: ev.ffResults.map(f => f.peakGainDbi), radEffSweep: ev.ffResults.map(f => f.radEffPct)}; }},
    {id: 'measure',          description: 'Read active-frequency RF measurements for an RF owner, Terminal or Section.', inputSchema: emptySchema, readOnly: true, run: hash => { const n = findAny(hash); const oh = resolveOwnerHash(n); if (!oh || !states.get(oh)?.eval) throw fail('NO_RESULT', 'Run Solve first.'); if (n.type === 'rf') return activeReadings(oh); return statusOf(hash); }},
    {id: 'show-voxels',      description: 'Voxelize RF geometry and ports on GPU to inspect mesh resolution and port connectivity.', inputSchema: emptySchema, readOnly: false, run: runShowVoxels},
    {id: 'solve',            description: 'Run GPU 3D Yee FDTD + CPML + NTFF simulation on the current frame.', inputSchema: {type: 'object', properties: {maxSteps: {type: 'integer', minimum: 64, maximum: 6000}}, additionalProperties: false}, readOnly: false, run: runSolveFrame},
    {id: 'solve-frame',      description: 'Run GPU 3D Yee FDTD + CPML + NTFF simulation on the current frame.', inputSchema: {type: 'object', properties: {maxSteps: {type: 'integer', minimum: 64, maximum: 6000}}, additionalProperties: false}, readOnly: false, run: runSolveFrame},
    {id: 'solve-animation',  description: 'Run GPU 3D FDTD sweep across timeline animation frames and record frame Curves.', inputSchema: {type: 'object', properties: {firstFrame: {type: 'integer', minimum: 0}, lastFrame: {type: 'integer', minimum: 0}, maxSteps: {type: 'integer', minimum: 64, maximum: 6000}}, additionalProperties: false}, readOnly: false, run: runSolveAnimation},
    {id: 'optimize',         description: 'Run GPU adjoint/reciprocity RF topology optimization inside Optimize Space and verify the crisp binary solid with a fresh full-band Solve.', inputSchema: {type: 'object', properties: {maxOptIterations: {type: 'integer', minimum: 3, maximum: 24}, maxSteps: {type: 'integer', minimum: 128, maximum: 2400}}, additionalProperties: false}, readOnly: false, run: runOptimize},
    {id: 'stop',             description: 'Cancel an active RF solve or optimization job.', inputSchema: emptySchema, readOnly: false, run: stopJob},
    {id: 'result-to-object', description: 'Convert verified optimized RF topology into a watertight native polygon mesh with Undo.', inputSchema: emptySchema, readOnly: false, run: runResultToObject},
    {id: 'add-terminal',     description: 'Create a native Terminal lumped port linked to this RF object.', inputSchema: emptySchema, readOnly: false, run: createHelper('rf_terminal')},
    {id: 'add-section',      description: 'Create a rotatable 3D Section plane linked to this RF object.', inputSchema: emptySchema, readOnly: false, run: createHelper('rf_section')},
    {id: 'settings',         description: 'Validate and update Terminal parameters.', inputSchema: termSettingsSchema, readOnly: false, run: editTerminal},
    ...['TX', 'RX', 'Matching'].map(key => ({id: 'toggle-' + key.toLowerCase(), description: 'Toggle Terminal ' + key + '.', inputSchema: emptySchema, readOnly: false, run: hash => { const n = findAny(hash); return editTerminal(hash, {[key]: !n.params[key]}); }})),
    {id: 'map-e',            description: 'Display |E| electric field magnitude.', inputSchema: emptySchema, readOnly: false, run: setDisplayMode('|E|')},
    {id: 'map-h',            description: 'Display |H| magnetic field magnitude.', inputSchema: emptySchema, readOnly: false, run: setDisplayMode('|H|')},
    {id: 'map-js',           description: 'Display |Js| surface current density on conductors.', inputSchema: emptySchema, readOnly: false, run: setDisplayMode('|Js|')},
    {id: 'map-s',            description: 'Display |S| Poynting power flux magnitude.', inputSchema: emptySchema, readOnly: false, run: setDisplayMode('|S|')},
    {id: 'map-re',           description: 'Display instantaneous Re(E*exp(j*phi)) wave phase.', inputSchema: emptySchema, readOnly: false, run: setDisplayMode('Re(E)')},
    {id: 'map-voxels',       description: 'Display voxelized RF geometry and roles.', inputSchema: emptySchema, readOnly: false, run: setDisplayMode('Voxels')},
    {id: 'toggle-pattern',   description: 'Toggle 3D far-field radiation pattern balloon.', inputSchema: emptySchema, readOnly: false, run: togglePattern},
    {id: 'set-frequency',    description: 'Set transient display frequency (GHz) without mutating HASH/Undo.', inputSchema: {type: 'object', properties: {frequencyGHz: {type: 'number', exclusiveMinimum: 0}}, required: ['frequencyGHz'], additionalProperties: false}, readOnly: false, run: setFrequency},
    {id: 'set-phase',        description: 'Set transient wave phase (deg) for Re(E) display without mutating HASH/Undo.', inputSchema: {type: 'object', properties: {phaseDeg: {type: 'number'}}, required: ['phaseDeg'], additionalProperties: false}, readOnly: false, run: setPhase}
  ]);

  // ---------- Editor Hooks ----------

  function syncLiveOwners() {
    invalidateNodeIndex();
    const liveRF = new Set(D.nodes.filter(n => n.type === 'rf').map(n => n.nativeHash));
    const liveSec = new Set(D.nodes.filter(n => n.type === 'rf_section').map(n => n.nativeHash));
    for (const hash of [...states.keys()]) if (!liveRF.has(hash)) retireOwner(hash);
    for (const hash of [...secUniforms.keys()]) {
      if (!liveSec.has(hash)) { secUniforms.get(hash)?.buf?.destroy(); secUniforms.delete(hash); }
    }
    for (const hash of liveRF) {
      const st = states.get(hash);
      const busy = st?.job && ['queued', 'solving'].includes(st.job.state);
      if (st?.model && !busy && st.signature) {
        try {
          if (rfSignature(hash) !== st.signature) {
            destroyStateGPU(st);
            st.model = null; st.eval = null; st.participatingMeshes = null; st.participatingHashes = null;
            st.optSolidMask = null; st.optimized = false;
            st.seriesCache?.clear();
            updateSurfaceFilter(hash);
          }
        } catch {}
      }
    }
  }

  context.editor.register({
    created: () => { invalidateNodeIndex(); },
    documentChanged: () => { syncLiveOwners(); refresh(); },
    restored: () => { syncLiveOwners(); refresh(); },
    parameters: (n, changes) => {
      if (!rfTypes.has(n.type)) return null;
      const merged = {...n.params, ...changes};
      if (n.type === 'rf') validateRFParameters(merged);
      else if (n.type === 'rf_terminal') validateTerminal(merged, D.nodes);
      else if (n.type === 'rf_section') validateSection(merged, D.nodes);
      return {};
    },
    rowColor: n => rfTypes.has(n.type) ? (diagnostic(n) ? '#ee554b' : '#7ab7cf') : null,
    surfaceStyle: hash => {
      const n = findNode(hash);
      if (!n) return null;
      // Resolve nearest inherited RF tag fallback material appearance (never mutates user Materials)
      for (let cur = n; cur; cur = byIdMap.get(cur.parent)) {
        const mTag = cur.tags?.findLast(t => t.kind === 'rf_material');
        if (mTag) {
          try {
            const p = resolveMaterialProps(mTag.params);
            return {color: p.color, metallic: p.kind === 'metal' ? 0.85 : 0.05, roughness: p.kind === 'metal' ? 0.28 : 0.45};
          } catch { return null; }
        }
        if (cur.tags?.some(t => t.kind === 'rf_optimize_space')) return {color: [0.42, 0.72, 0.88], opacity: 0.35};
        if (cur.tags?.some(t => t.kind === 'rf_target')) return {color: [0.24, 0.78, 0.48], opacity: 0.35};
        if (cur.tags?.some(t => t.kind === 'rf_avoid')) return {color: [0.88, 0.28, 0.26], opacity: 0.35};
      }
      return null;
    },
    surfaceFilter: hash => {
      for (const [ownerHash, entry] of filterCache) {
        const st = states.get(ownerHash);
        if (!st?.model || !entry.hashes.has(hash)) continue;
        if (!context.viewport.isVisible(ownerHash)) continue;
        return {owner: ownerHash, shader: entry.shader, buffers: entry.buffers};
      }
      return null;
    },
    flush: async ({output} = {}) => {
      if (!output) return;
      for (const st of states.values()) {
        if (st.job && ['queued', 'solving'].includes(st.job.state)) {
          try { await st.job.done; } catch {}
        }
      }
    }
  });

  // ---------- Attributes Panel & Frequency Curves ----------

  context.attributes.register(hash => {
    const n = findAny(hash);

    if (n.type === 'rf_terminal') {
      const p = n.params;
      const oh = resolveOwnerHash(n), st = oh ? states.get(oh) : null, ev = st?.eval;
      const pi = st?.model ? st.model.portSpecs.findIndex(ps => ps.hash === hash) : -1;
      const ps = pi >= 0 ? st.model.portSpecs[pi] : null;
      const txIdx = ev && pi >= 0 ? ev.txPortIndices.indexOf(pi) : -1;
      const si = ev ? (st.activeSweepIdx ?? 0) : 0;
      const z = txIdx >= 0 ? ev.spSweep.Z[txIdx][si] : null;
      const pMw = ev && pi >= 0 && p.RX ? ev.rxPowerSweep[pi][si] * 1000 : null;
      const termSeries = (suffix, labels, unit, pick) => {
        const curOh = resolveOwnerHash(n), curSt = curOh ? states.get(curOh) : null, curEv = curSt?.eval;
        const curPi = curSt?.model ? curSt.model.portSpecs.findIndex(ps => ps.hash === hash) : -1;
        const curTx = curEv && curPi >= 0 ? curEv.txPortIndices.indexOf(curPi) : -1;
        if (!curEv || curPi < 0) return null;
        return freqSeries(curOh, `t-${suffix}-${curPi}`, labels, unit, curEv.sweepGHz, curEv.sweepGap, i => pick(curEv, curPi, curTx, i));
      };
      const readouts = [
        {id: 'term-conn', label: 'Port contact', columns: [''], values: ps ? [ps.connected] : null},
        {id: 'term-s11', label: 'S11 (dB)', columns: [''], values: txIdx >= 0 ? [fmtNum(ev.spSweep.s11Db[txIdx][si])] : null,
          series: () => termSeries('s11', [`${n.name} S11`], 'dB', (e, _p, t, i) => t >= 0 ? [e.spSweep.s11Db[t][i]] : null)},
        {id: 'term-vswr', label: 'VSWR', columns: [''], values: txIdx >= 0 ? [fmtNum(ev.spSweep.vswr[txIdx][si])] : null,
          series: () => termSeries('vswr', [`${n.name} VSWR`], '', (e, _p, t, i) => t >= 0 ? [Math.min(20, e.spSweep.vswr[t][i])] : null)},
        {id: 'term-z', label: 'Z (Ω)', columns: ['Re', 'Im'], values: z ? [fmtNum(z[0]), fmtNum(z[1])] : null,
          series: () => termSeries('z', [`${n.name} Re(Z)`, `${n.name} Im(Z)`], 'Ω', (e, _p, t, i) => t >= 0 ? e.spSweep.Z[t][i] : null)},
        {id: 'term-rx', label: 'Received (mW)', columns: [''], values: pMw !== null ? [fmtNum(pMw)] : null,
          series: () => termSeries('rx', [`${n.name} RX`], 'mW', (e, portI, _t, i) => [e.rxPowerSweep[portI][i] * 1000])}
      ];
      return {
        hiddenFields: ['RF', 'TX', 'RX', 'Matching', ...p.TX ? [] : ['Power', 'Phase'], ...p.RX && !p.Matching ? [] : ['Load resistance', 'Load reactance'], ...p.TX || p.RX ? [] : ['Reference impedance']],
        actions: [
          {id: 'toggle-tx', label: 'TX', row: 'Mode', active: p.TX},
          {id: 'toggle-rx', label: 'RX', row: 'Mode', active: p.RX},
          ...p.RX ? [{id: 'toggle-matching', label: 'Matching', active: p.Matching}] : []
        ],
        units: {Bands: 'GHz', Power: 'W', Phase: 'deg', 'Load resistance': 'ohm', 'Load reactance': 'ohm', 'Reference impedance': 'ohm'},
        ranges: {Power: {min: 0}, 'Load resistance': {min: 0.000001}, 'Reference impedance': {min: 0.000001}},
        readouts
      };
    }

    if (n.type === 'rf_section') {
      const oh = resolveOwnerHash(n), st = oh ? states.get(oh) : null;
      const pk = st?.eval ? sampleSectionPeaks(n, st) : null;
      return {
        hiddenFields: ['RF'],
        readouts: [
          {id: 'sec-e', label: 'Peak |E| (V/m)', columns: [''], values: pk?.inside ? [fmtNum(pk.maxEM)] : null},
          {id: 'sec-h', label: 'Peak |H| (A/m)', columns: [''], values: pk?.inside ? [fmtNum(pk.maxHAm)] : null}
        ]
      };
    }

    const st = states.get(hash), job = st?.job, vc = getViewCtrl(hash);
    const busy = !!(job && ['queued', 'solving'].includes(job.state));
    const errCode = job?.state === 'failed' ? job.error?.code : null;
    const errText = errCode === 'GRID_CAPACITY' ? 'Grid too dense'
      : errCode === 'SHEARED_DOMAIN' ? 'Sheared box'
      : errCode === 'NO_TX_TERMINAL' ? 'Add TX port'
      : errCode === 'NO_OPTIMIZE_SPACE' ? 'Tag Opt Space'
      : errCode === 'TERMINAL_OUTSIDE_DOMAIN' ? 'Port outside box'
      : errCode ? 'Failed' : '';

    const hasModel = !!st?.model, hasEval = !!st?.eval, hasOpt = !!st?.optimized;
    const ev = st?.eval, r = hasEval ? activeReadings(hash) : null;
    const fMinGHz = hasEval ? ev.sweepGHz[0] : 2.4, fMaxGHz = hasEval ? ev.sweepGHz.at(-1) : 2.5;
    const multiFreq = hasEval && (fMaxGHz - fMinGHz) > 1e-6;

    const rfSeries = (sKey, labels, unit, xPick, gapPick, valPick) => {
      const curEv = states.get(hash)?.eval;
      if (!curEv) return null;
      return freqSeries(hash, sKey, labels, unit, xPick(curEv), gapPick ? gapPick(curEv) : null, i => valPick(curEv, i));
    };
    const animSeries = (sKey, labels, unit, pick) => {
      const arch = archives.get(hash);
      if (!arch || arch.frames.size < 2) return null;
      let s = arch.seriesCache.get(sKey);
      if (!s) {
        const samples = [...arch.frames.values()].sort((a, b) => a.frame - b.frame)
          .map(row => ({frame: row.frame, values: pick(row)}))
          .filter(row => row.values.every(Number.isFinite));
        if (!samples.length) return null;
        s = {labels, unit, samples};
        arch.seriesCache.set(sKey, s);
      }
      return s;
    };
    const arch = archives.get(hash);
    const t0 = hasEval && r?.targets?.length ? r.targets[0] : null;
    const readouts = [
      {id: 'rf-s11', label: 'S11 (dB)', columns: [''], values: hasEval && r && r.s11Db !== null ? [fmtNum(r.s11Db)] : null,
        series: () => rfSeries('rf-s11', ['S11'], 'dB', e => e.sweepGHz, e => e.sweepGap, (e, i) => [e.spSweep.s11Db[0][i]])},
      {id: 'rf-vswr', label: 'VSWR', columns: [''], values: hasEval && r && r.s11Db !== null ? [fmtNum(r.vswr)] : null,
        series: () => rfSeries('rf-vswr', ['VSWR'], '', e => e.sweepGHz, e => e.sweepGap, (e, i) => [Math.min(20, e.spSweep.vswr[0][i])])},
      {id: 'rf-z', label: 'Z (Ω)', columns: ['Re', 'Im'], values: hasEval && r && r.s11Db !== null ? [fmtNum(r.zRe), fmtNum(r.zIm)] : null,
        series: () => rfSeries('rf-z', ['Re(Z)', 'Im(Z)'], 'Ω', e => e.sweepGHz, e => e.sweepGap, (e, i) => e.spSweep.Z[0][i])},
      {id: 'rf-s21', label: 'S21 (dB)', columns: [''], values: hasEval && r && r.s21Db !== null ? [fmtNum(r.s21Db)] : null,
        series: () => rfSeries('rf-s21', ['S21'], 'dB', e => e.sweepGHz, e => e.sweepGap, (e, i) => [e.s21DbSweep[i]])},
      {id: 'rf-gain', label: 'Peak Gain (dBi)', columns: [''], values: hasEval && r ? [fmtNum(r.peakGainDbi)] : null,
        series: () => rfSeries('rf-gain', ['Peak Gain', 'Directivity'], 'dBi', e => e.ffGHz, null, (e, i) => [e.ffResults[i].peakGainDbi, e.ffResults[i].peakDirectivityDbi])},
      {id: 'rf-eff', label: 'Efficiency (%)', columns: ['Rad', 'Total'], values: hasEval && r ? [fmtNum(r.radEffPct), fmtNum(r.totEffPct)] : null,
        series: () => rfSeries('rf-eff', ['Radiation', 'Total'], '%', e => e.ffGHz, null, (e, i) => [e.ffResults[i].radEffPct, e.ffResults[i].totEffPct])},
      {id: 'rf-target', label: t0?.mode === 'far-field' ? 'Target (dBi / Pol%)' : 'Target (V/m / Pol%)', columns: ['', 'Pol'],
        values: t0 ? [fmtNum(t0.mode === 'far-field' ? t0.polGainDbi : t0.avgEM), `${fmtNum(t0.polPurityPct)}%`] : null},
      {id: 'rf-avoid', label: 'Avoid max |E| (V/m)', columns: [''], values: hasEval && r?.avoid ? [fmtNum(r.avoid.maxEM)] : null},
      {id: 'rf-anim-s11', label: 'Anim S11 (dB)', columns: [''], values: hasEval && r && arch && arch.frames.size > 1 && r.s11Db !== null ? [fmtNum(r.s11Db)] : null,
        series: () => animSeries('anim-s11', ['Best S11'], 'dB', row => [row.bestS11Db])},
      {id: 'rf-grid', label: 'Grid', columns: [''],
        values: hasModel ? [`${st.model.domain.cells.join('×')} (λ/${Math.max(1, Math.round(st.model.stats.cellsPerLambda))})`] : null}
    ];

    return {
      units: {'Voxel size': 'mm'},
      actions: [
        {id: 'show-voxels',      row: 'Grid',    label: 'Show Voxels',      cancel: 'stop', busy: busy && job.kind === 'show-voxels',     disabled: busy && job.kind !== 'show-voxels',     progress: job?.kind === 'show-voxels' ? (busy ? job.progress : errText) : ''},
        {id: 'solve-frame',      row: 'Solve',   label: 'Frame',            cancel: 'stop', busy: busy && job.kind === 'solve-frame',     disabled: busy && job.kind !== 'solve-frame',     progress: job?.kind === 'solve-frame' ? (busy ? job.progress : errText) : ''},
        {id: 'solve-animation',  row: 'Solve',   label: 'Animation',        cancel: 'stop', busy: busy && job.kind === 'solve-animation', disabled: busy && job.kind !== 'solve-animation', progress: job?.kind === 'solve-animation' ? (busy ? job.progress : errText) : ''},
        {id: 'optimize',         row: 'Solve',   label: 'Optimize',         cancel: 'stop', busy: busy && job.kind === 'optimize',        disabled: busy && job.kind !== 'optimize',        progress: job?.kind === 'optimize' ? (busy ? job.progress : errText) : ''},
        {id: 'result-to-object', row: 'Solve',   label: 'Result to Object', hidden: !hasOpt, disabled: busy},
        {id: 'add-terminal',     row: 'Add',     label: 'Terminal',         disabled: busy},
        {id: 'add-section',      row: 'Add',     label: 'Section',          disabled: busy},
        {id: 'map-e',            row: 'Display', label: '|E|',              hidden: !hasEval,  active: hasEval && st.mode === '|E|'},
        {id: 'map-h',            row: 'Display', label: '|H|',              hidden: !hasEval,  active: hasEval && st.mode === '|H|'},
        {id: 'map-js',           row: 'Display', label: '|Js|',             hidden: !hasEval,  active: hasEval && st.mode === '|Js|'},
        {id: 'map-s',            row: 'Display', label: '|S|',              hidden: !hasEval,  active: hasEval && st.mode === '|S|'},
        {id: 'map-re',           row: 'Display', label: 'Re(E)',            hidden: !hasEval,  active: hasEval && st.mode === 'Re(E)'},
        {id: 'map-voxels',       row: 'Display', label: 'Voxels',           hidden: !hasModel, active: hasModel && st.mode === 'Voxels'},
        {id: 'toggle-pattern',   row: 'Display', label: 'Pattern',          hidden: !hasEval,  active: hasEval && !!vc.patternEnabled}
      ],
      numbers: [
        {
          id: 'rf-freq', label: 'Frequency (GHz)', visible: multiFreq,
          value: Number.isFinite(vc.freqGHz) ? vc.freqGHz : fMinGHz,
          min: fMinGHz, max: fMaxGHz, step: Math.max(0.001, (fMaxGHz - fMinGHz) / 100),
          set: v => { vc.freqGHz = clamp(v, fMinGHz, fMaxGHz); rebuildFrequencyVisuals(hash); refresh(); }
        },
        {
          id: 'rf-phase', label: 'Phase (°)', visible: hasEval && (st.mode === 'Re(E)' || gatherSectionsForOwner(hash).some(s => s.params.Field === 'Re(E)')),
          value: vc.phaseDeg, min: 0, max: 360, step: 5,
          set: v => { vc.phaseDeg = ((v % 360) + 360) % 360; updateDomainUniforms(hash); context.requestDraw?.(); }
        }
      ],
      readouts
    };
  });

  // ---------- Viewport Registration ----------

  const {box, section, terminal} = helperGeometry();

  await context.viewport.register({
    ...box,
    helpers: {rf_terminal: terminal, rf_section: section},
    retire: retireOwner,
    renderKind: 'overlay',
    renderStage: 'opaque',
    enabledAffectsVisibility: false,
    surfaceWarnings: false,
    surfaceOrder: 'selected-smallest',
    color: [0.48, 0.72, 0.81, 1],
    selectedColor: [0.75, 0.90, 1.0, 1],
    colorFor: (hash, _p, selected) => {
      const n = findNode(hash);
      if (n && diagnostic(n)) return [0.93, 0.33, 0.29, 1];
      if (n?.type === 'rf_terminal') return selected ? [1.0, 0.82, 0.45, 1] : (n.params.TX ? [0.95, 0.52, 0.28, 1] : [0.32, 0.80, 0.62, 1]);
      return selected ? [0.75, 0.90, 1.0, 1] : [0.48, 0.72, 0.81, 1];
    },
    showHelper: (hash, params) => {
      const n = findNode(hash);
      if (n?.type === 'rf') return !params['Auto size'];
      return true;
    },
    surfaceProbe,
    settings: () => [0, 0, 0, 0],
    shader: 'fn pluginSurface(local:vec3f,normal:vec3f,build:vec3f,settings:vec4f)->vec4f{discard;return vec4f(0.0);}',
    render: ({pass, camera, orthographic, hash, device, format, shading}) => {
      const n = findNode(hash);
      if (!n || n.type !== 'rf') return;
      if (shading && !String(shading).startsWith('solid') && !String(shading).startsWith('render')) return;
      const st = states.get(hash);
      if (!st?.model || st.device !== device) return;
      const pipes = ensureRenderPipelines(device, format);
      if (!pipes) return;
      const pi = orthographic ? 1 : 0;

      let camBG = renderState.camGroups.get(camera);
      if (!camBG) {
        camBG = device.createBindGroup({layout: renderState.camLayout, entries: [{binding: 0, resource: {buffer: camera}}]});
        renderState.camGroups.set(camera, camBG);
      }

      // 1. Opaque geometry: Voxels shell OR smooth 3D-texture surface maps on borrowed canonical meshes
      if (st.mode === 'Voxels' || !st.eval || !st.fieldTex || !st.phaseTex || !st.domUniformBuf) {
        if (st.voxelBuf && st.voxelVerts > 0) {
          pass.setPipeline(pipes.display[pi]);
          pass.setBindGroup(0, camBG);
          pass.setVertexBuffer(0, st.voxelBuf);
          pass.draw(st.voxelVerts);
        }
      } else {
        if (!st.fieldBG) {
          st.fieldBG = device.createBindGroup({
            layout: renderState.fieldLayout,
            entries: [
              {binding: 0, resource: st.fieldTex.createView()},
              {binding: 1, resource: st.phaseTex.createView()},
              {binding: 2, resource: renderState.sampler},
              {binding: 3, resource: {buffer: st.domUniformBuf}}
            ]
          });
        }
        if (st.optimized && st.voxelBuf && st.voxelVerts > 0) {
          pass.setPipeline(pipes.display[pi]);
          pass.setBindGroup(0, camBG);
          pass.setVertexBuffer(0, st.voxelBuf);
          pass.draw(st.voxelVerts);
        }
        for (const me of st.meshEntries || []) {
          if (!me.triangleCount || !me.positions || !me.indices) continue;
          if (!me.bg) {
            const isTex = me.storage === 'texture';
            me.bg = device.createBindGroup({
              layout: isTex ? renderState.meshLayoutTex : renderState.meshLayoutBuf,
              entries: [
                {binding: 0, resource: {buffer: me.uniformBuf}},
                {binding: 1, resource: isTex ? me.positions.createView({dimension: '2d-array'}) : {buffer: me.positions}},
                {binding: 2, resource: isTex ? me.indices.createView({dimension: '2d-array'}) : {buffer: me.indices}}
              ]
            });
          }
          pass.setPipeline(me.storage === 'texture' ? pipes.surfTex[pi] : pipes.surfBuf[pi]);
          pass.setBindGroup(0, camBG);
          pass.setBindGroup(1, st.fieldBG);
          pass.setBindGroup(2, me.bg);
          pass.draw(me.triangleCount * 3);
        }
      }

      // 2. Translucent overlays (always depth-tested against opaque geometry above!):
      //    (a) Live arbitrary 3D-oriented Section planes
      if (st.eval && st.fieldTex && st.phaseTex && st.domUniformBuf) {
        if (!st.fieldBG) {
          st.fieldBG = device.createBindGroup({
            layout: renderState.fieldLayout,
            entries: [
              {binding: 0, resource: st.fieldTex.createView()},
              {binding: 1, resource: st.phaseTex.createView()},
              {binding: 2, resource: renderState.sampler},
              {binding: 3, resource: {buffer: st.domUniformBuf}}
            ]
          });
        }
        const vc = getViewCtrl(hash);
        const rad = (vc.phaseDeg * Math.PI) / 180;
        const cosP = Math.cos(rad), sinP = Math.sin(rad);
        const autoMode = st.mode === '|H|' ? 1 : st.mode === '|S|' ? 2 : st.mode === 'Re(E)' ? 3 : 0;

        for (const sec of gatherSectionsForOwner(hash)) {
          if (!context.viewport.isVisible(sec.nativeHash)) continue;
          const sf = sec.params.Field;
          const secMode = sf === '|E|' ? 0 : sf === '|H|' ? 1 : sf === '|S|' ? 2 : sf === 'Re(E)' ? 3 : autoMode;
          let su = secUniforms.get(sec.nativeHash);
          if (!su || su.device !== device) {
            su?.buf?.destroy();
            const buf = device.createBuffer({label: 'RF sec cfg', size: 80, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
            const bg = device.createBindGroup({layout: renderState.secLayout, entries: [{binding: 0, resource: {buffer: buf}}]});
            su = {device, buf, bg};
            secUniforms.set(sec.nativeHash, su);
          }
          const data = new Float32Array(20);
          data.set(D.world(sec.nativeHash), 0);
          data.set([secMode, cosP, sinP, 0], 16);
          device.queue.writeBuffer(su.buf, 0, data);

          pass.setPipeline(pipes.section[pi]);
          pass.setBindGroup(0, camBG);
          pass.setBindGroup(1, st.fieldBG);
          pass.setBindGroup(2, su.bg);
          pass.draw(6);
        }

        // (b) Translucent 3D Far-Field Radiation Pattern balloon
        if (vc.patternEnabled && st.patternBuf && st.patternVerts > 0) {
          pass.setPipeline(pipes.pattern[pi]);
          pass.setBindGroup(0, camBG);
          pass.setVertexBuffer(0, st.patternBuf);
          pass.draw(st.patternVerts);
        }
      }
    }
  });
}
